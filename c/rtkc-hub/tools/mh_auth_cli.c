/*
 * mh-auth-cli : même protocole ligne à ligne que l'oracle Rust (oracle/src/main.rs), pour que
 * tools/compare.py envoie les mêmes entrées aux deux versions et compare les réponses.
 *
 *   verify <mdp hex> <phc hex>        → 1 | 0
 *   hash <mdp hex>                    → chaîne PHC
 *   check <secret hex> <jeton hex>    → ok <sub> <nom hex> <rôle> <exp> <gen|-> | none
 *   issue <secret hex> <id> <nom hex> <rôle> <ttl h> <gen|->   → jeton
 *   role <hex> | priv <hex> | st1 <hex> | thash <hex> | rand <n>
 *
 * « issue » lit l'horloge comme le Rust (maintenant + ttl heures) ; compare.py rejoue la même
 * échéance en passant par MH_NOW. « check » prend l'heure de MH_NOW si elle est définie.
 * Une entrée qui n'est pas de l'UTF-8 valide reçoit « skip », comme l'oracle.
 */
#include "mh_auth.h"
#include "castercfg.h"
#include "json.h"
#include "mail.h"
#include "mfa.h"
#include "qr.h"
#include "rovers.h"
#include "chrono.h"
#include "updates.h"
#include "reports.h"
#include "fleet.h"
#include "watch.h"

#include <openssl/evp.h>

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mh_common.h"

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* Décode en place ; -1 si invalide. */
static long unhex(char *s)
{
	size_t n = strlen(s);
	if (n % 2)
		return -1;
	for (size_t i = 0; i < n; i += 2) {
		int a = hexval((unsigned char)s[i]), b = hexval((unsigned char)s[i + 1]);
		if (a < 0 || b < 0)
			return -1;
		s[i / 2] = (char)(a * 16 + b);
	}
	return (long)(n / 2);
}

static void puthex(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		printf("%02x", (unsigned char)s[i]);
}

/* UTF-8 valide au sens de Rust (pas de surrogats, pas de formes trop longues, ≤ U+10FFFF). */
static int utf8_ok(const unsigned char *s, size_t n)
{
	size_t i = 0;
	while (i < n) {
		unsigned char c = s[i];
		size_t k;
		unsigned cp;
		if (c < 0x80) {
			i++;
			continue;
		} else if (c >= 0xc2 && c <= 0xdf) {
			k = 1;
			cp = c & 0x1f;
		} else if (c >= 0xe0 && c <= 0xef) {
			k = 2;
			cp = c & 0x0f;
		} else if (c >= 0xf0 && c <= 0xf4) {
			k = 3;
			cp = c & 0x07;
		} else {
			return 0;
		}
		for (size_t j = 1; j <= k; j++) {
			if (i + j >= n || (s[i + j] & 0xc0) != 0x80)
				return 0;
			cp = (cp << 6) | (s[i + j] & 0x3f);
		}
		if ((k == 2 && cp < 0x800) || (k == 3 && cp < 0x10000) || cp > 0x10ffff ||
		    (cp >= 0xd800 && cp <= 0xdfff))
			return 0;
		i += k + 1;
	}
	return 1;
}

static int text(char *s, size_t *len)
{
	long n = unhex(s);
	if (n < 0 || !utf8_ok((const unsigned char *)s, (size_t)n))
		return 0;
	*len = (size_t)n;
	return 1;
}

static uint64_t now_s(void)
{
	const char *e = getenv("MH_NOW");
	if (e && *e)
		return (uint64_t)strtoull(e, nullptr, 10);
	return (uint64_t)time(nullptr);
}


/* ---- évaluation des rovers (rovers.rs) : piste gardée d'une ligne à l'autre ---- */

static mh_rv_track g_track;

static void pbits(double v)
{
	uint64_t u;
	memcpy(&u, &v, 8);
	printf("%016" PRIx64, u);
}

static void obits(bool has, double v)
{
	if (has)
		pbits(v);
	else
		putchar('-');
}

/* « - » : None ; sinon 16 chiffres hexadécimaux (bits du f64). 0 si illisible. */
static int pfb(const char *s, bool *has, double *v)
{
	if (!strcmp(s, "-")) {
		*has = false;
		return 1;
	}
	char *e;
	errno = 0;
	unsigned long long u = strtoull(s, &e, 16);
	if (!*s || *e || errno || strlen(s) > 16)
		return 0;
	uint64_t b = (uint64_t)u;
	memcpy(v, &b, 8);
	*has = true;
	return 1;
}

static int pint(const char *s, int64_t *v)
{
	char *e;
	errno = 0;
	long long x = strtoll(s, &e, 10);
	if (!*s || *e || errno)
		return 0;
	*v = (int64_t)x;
	return 1;
}

static mh_rv_class phint(const char *s)
{
	return !strcmp(s, "agricole") ? MH_RV_AGRICOLE : !strcmp(s, "drone") ? MH_RV_DRONE : MH_RV_INCONNU;
}

static void rv_state(void)
{
	const mh_rv_track *t = &g_track;
	mh_rv_motion m;
	if (mh_rv_motion_of(t, &m) != 0) {
		puts("err");
		return;
	}
	size_t nj;
	double vmax, cur = 0, tt = 0, span;
	int64_t ok, bad;
	mh_rv_recent_jumps(t, &nj, &vmax);
	mh_rv_window_counts(t, &ok, &bad, &span);
	bool hc = mh_rv_current_speed(t, &cur), ht = mh_rv_ttff(t, &tt);
	printf("%" PRId64 " %" PRId64 " ", t->gga_count, t->gga_bad);
	if (t->has_first_gga)
		printf("%" PRId64, t->first_gga_ms);
	else
		putchar('-');
	putchar(' ');
	if (t->has_first_fix)
		printf("%" PRId64, t->first_fix_ms);
	else
		putchar('-');
	putchar(' ');
	pbits(t->time_fix_s), putchar(' '), pbits(t->time_float_s), putchar(' '), pbits(t->time_dgnss_s), putchar(' ');
	pbits(t->time_single_s);
	printf(" %u ", t->fix_losses);
	pbits(t->travelled_m), putchar(' '), obits(t->has_alt_min, t->alt_min), putchar(' ');
	obits(t->has_alt_max, t->alt_max);
	printf(" %u %zu ", t->jumps, nj);
	pbits(vmax), putchar(' '), obits(hc, cur), putchar(' '), obits(ht, tt);
	printf(" %" PRId64 " %" PRId64 " ", ok, bad);
	pbits(span);
	printf(" %zu | %zu ", t->sn, m.samples);
	pbits(m.span_s), putchar(' '), pbits(m.spread_m), putchar(' ');
	obits(m.has_speed_median, m.speed_median_ms), putchar(' '), obits(m.has_speed_p90, m.speed_p90_ms), putchar(' ');
	obits(m.has_vertical_p90, m.vertical_p90_ms), putchar(' '), obits(m.has_alt_range, m.alt_range_m);
	printf(" %u %s %s | %s ", m.u_turns, m.frozen_utc ? "true" : "false", m.identical_positions ? "true" : "false",
	       mh_rv_class_str(t->class_));
	pbits(t->confidence);
	bool tie;
	mh_rv_class d = mh_rv_dominant(t, &tie);
	printf(" %s | ", tie ? "tie" : mh_rv_class_str(d));
	/* class_seconds triées par « nom=bits » */
	char items[MH_RV_NCLASS][64];
	int ni = 0;
	for (int k = 0; k < MH_RV_NCLASS; k++)
		if (t->cs_has[k]) {
			uint64_t u;
			memcpy(&u, &t->cs[k], 8);
			snprintf(items[ni++], sizeof items[0], "%s=%016" PRIx64, mh_rv_class_str((mh_rv_class)k), u);
		}
	for (int a = 1; a < ni; a++)
		for (int b = a; b > 0 && strcmp(items[b - 1], items[b]) > 0; b--) {
			char x[64];
			memcpy(x, items[b], 64);
			memcpy(items[b], items[b - 1], 64);
			memcpy(items[b - 1], x, 64);
		}
	for (int k = 0; k < ni; k++)
		printf("%s%s", k ? "," : "", items[k]);
	printf(" | ");
	const mh_rv_sample *l = mh_rv_last(t);
	if (l) {
		printf("%" PRId64 " ", l->t_ms);
		pbits(l->lat), putchar(' '), pbits(l->lon), putchar(' '), obits(l->has_alt, l->alt);
		printf(" %d ", l->quality);
		if (l->has_nsats)
			printf("%d", l->nsats);
		else
			putchar('-');
		putchar(' ');
		obits(l->has_hdop, l->hdop), putchar(' '), obits(l->has_diff_age, l->diff_age), putchar(' ');
		obits(l->has_utc, l->utc_s);
	} else {
		printf("- - - - - - - - -");
	}
	putchar('\n');
}

static void rovers_cmd(char *line)
{
	char *f[16] = {0};
	int nf = 0;
	for (char *p = line; nf < 16;) {
		f[nf++] = p;
		char *sp = strchr(p, ' ');
		if (!sp)
			break;
		*sp = '\0';
		p = sp + 1;
	}
	int64_t a, b, c;
	size_t n;
	if (!strcmp(f[0], "rvnew") && nf >= 2 && pint(f[1], &a)) {
		mh_rv_track_free(&g_track);
		mh_rv_track_init(&g_track, a);
		puts("ok");
	} else if (!strcmp(f[0], "rvcount") && nf >= 4 && pint(f[1], &a) && pint(f[2], &b) && pint(f[3], &c)) {
		mh_rv_counts(&g_track, a, b, c);
		puts("ok");
	} else if (!strcmp(f[0], "rvpush") && nf >= 10) {
		mh_rv_sample s = {0};
		bool hl, hn;
		int64_t q, ns = 0;
		if (!pint(f[1], &s.t_ms) || !pfb(f[2], &hl, &s.lat) || !hl || !pfb(f[3], &hn, &s.lon) || !hn ||
		    !pfb(f[4], &s.has_alt, &s.alt) || !pint(f[5], &q) || q < INT32_MIN || q > INT32_MAX ||
		    (strcmp(f[6], "-") && (!pint(f[6], &ns) || ns < INT32_MIN || ns > INT32_MAX)) ||
		    !pfb(f[7], &s.has_hdop, &s.hdop) || !pfb(f[8], &s.has_diff_age, &s.diff_age) ||
		    !pfb(f[9], &s.has_utc, &s.utc_s)) {
			puts("skip");
			return;
		}
		s.quality = (int32_t)q;
		s.has_nsats = strcmp(f[6], "-") != 0;
		s.nsats = (int32_t)ns;
		double v;
		bool j = mh_rv_push(&g_track, &s, &v);
		obits(j, v);
		putchar('\n');
	} else if (!strcmp(f[0], "rvclass") && nf >= 2 && pint(f[1], &a)) {
		mh_rv_class k;
		double conf;
		if (mh_rv_classify(&g_track, a, nf >= 3 ? phint(f[2]) : MH_RV_INCONNU, &k, &conf) != 0) {
			puts("err");
			return;
		}
		printf("%s ", mh_rv_class_str(k));
		pbits(conf);
		putchar('\n');
	} else if (!strcmp(f[0], "rvstate")) {
		rv_state();
	} else if (!strcmp(f[0], "rvflags") && nf >= 5 && pint(f[1], &a)) {
		mh_rv_ctx ctx = {.now_ms = a, .source_virtual = !strcmp(f[2], "1")};
		char *e;
		if (!pfb(f[3], &ctx.has_distance, &ctx.distance_km)) {
			puts("skip");
			return;
		}
		ctx.max_distance_km = strtod(f[4], &e);
		mh_rv_flag fl[6];
		if (mh_rv_session_flags(&g_track, &ctx, fl, &n) != 0) {
			puts("err");
			return;
		}
		if (!n)
			puts("none");
		for (size_t i = 0; i < n; i++) {
			printf("%s%s,%s,", i ? ";" : "", fl[i].code, fl[i].level);
			puthex(fl[i].message, strlen(fl[i].message));
			putchar(',');
			mh_buf d;
			mh_buf_init(&d, 0);
			if (fl[i].details) {
				if (mh_json_dump(fl[i].details, &d) != 0)
					d.failed = true;
			} else {
				mh_buf_puts(&d, "null");
			}
			puthex(d.data ? d.data : "", d.len);
			mh_buf_free(&d);
			if (i + 1 == n)
				putchar('\n');
		}
		mh_rv_flags_free(fl, n);
	} else if (!strcmp(f[0], "rvsoft") && nf >= 2) {
		size_t l = 0;
		bool none = !strcmp(f[1], "-");
		if (!none && !text(f[1], &l)) {
			puts("skip");
			return;
		}
		mh_buf lab;
		mh_buf_init(&lab, 0);
		mh_rv_class h;
		mh_rv_software(none ? nullptr : f[1], l, &lab, &h);
		puthex(lab.data ? lab.data : "", lab.len);
		printf(" %s\n", h == MH_RV_INCONNU ? "-" : mh_rv_class_str(h));
		mh_buf_free(&lab);
	} else if (!strcmp(f[0], "rvutc") && nf >= 2) {
		size_t l;
		if (!text(f[1], &l)) {
			puts("skip");
			return;
		}
		double v;
		bool ok = mh_rv_parse_utc(f[1], l, &v);
		obits(ok, v);
		putchar('\n');
	} else {
		puts("skip");
	}
}

/* Étape 3c : dates de chrono, versions, plan par lots, signature (oracle : mêmes commandes). */
static bool upd_cmd(char **f, int nf)
{
	size_t a, b;
	if (!strcmp(f[0], "chrono") && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return true;
		}
		int64_t s;
		int32_t ns;
		const char *e = mh_chrono_parse(f[1], a, &s, &ns);
		if (e) {
			printf("err ");
			puthex(e, strlen(e));
			putchar('\n');
			return true;
		}
		char ser[64], secs[64], dm[32], q[70];
		if (!mh_chrono_ser(s, ns, ser) || !mh_chrono_secs(s, ns, secs)) {
			puts("range");
			return true;
		}
		mh_chrono_dm_hm(s, ns, true, dm);
		snprintf(q, sizeof q, "\"%s\"", ser);
		printf("ok ");
		puthex(q, strlen(q));
		putchar(' ');
		puthex(secs, strlen(secs));
		putchar(' ');
		puthex(dm, strlen(dm));
		printf(" %" PRId64 "\n", s - (ns >= 1000000000 ? 0 : 0));
		return true;
	}
	if (!strcmp(f[0], "verok") && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return true;
		}
		puts(mh_upd_version_ok(f[1], a) ? "1" : "0");
		return true;
	}
	if (!strcmp(f[0], "assign") && nf == 4) {
		if (!text(f[1], &a) || !text(f[2], &b)) {
			puts("skip");
			return true;
		}
		uint64_t salt = strtoull(f[3], nullptr, 10);
		json_t *v = mh_json_parse_serde(f[1], a);
		if (!json_is_object(v)) {
			json_decref(v);
			puts("plan -");
			return true;
		}
		json_t *pairs = json_array();
		const char *k;
		json_t *x;
		json_object_foreach(v, k, x)
		{
			json_t *pr = json_pack("[s, O]", k, x);
			if (json_array_append_new(pairs, pr) != 0)
				break;
		}
		mh_plan p;
		mh_buf err;
		mh_buf_init(&err, 0);
		if (mh_plan_from_pairs(pairs, &p, &err) != 0) {
			printf("plan ");
			puthex(err.data ? err.data : "", err.len);
			putchar('\n');
			mh_buf_free(&err);
			json_decref(pairs);
			json_decref(v);
			return true;
		}
		json_decref(pairs);
		json_decref(v);
		/* liste séparée par des retours à la ligne */
		char *mps[512];
		size_t mpl[512], n = 0;
		if (b > 0) {
			char *q = f[2];
			for (;;) {
				char *nl = memchr(q, '\n', b - (size_t)(q - f[2]));
				size_t l = nl ? (size_t)(nl - q) : b - (size_t)(q - f[2]);
				if (n < 512) {
					mps[n] = q;
					mpl[n++] = l;
				}
				if (!nl)
					break;
				q = nl + 1;
			}
		}
		mh_slot *sl = nullptr;
		size_t ns = 0;
		int rc = mh_upd_assign(&p, mps, mpl, n, salt, &sl, &ns, &err);
		if (rc == -2) {
			puts("panic");
		} else if (rc != 0) {
			printf("err ");
			puthex(err.data ? err.data : "", err.len);
			putchar('\n');
		} else {
			printf("ok %zu", ns);
			for (size_t i = 0; i < ns; i++) {
				char t1[64], t2[64], q1[70], q2[70];
				if (!mh_chrono_ser(sl[i].nb_s, sl[i].nb_ns, t1) || !mh_chrono_ser(sl[i].na_s, sl[i].na_ns, t2))
					break;
				snprintf(q1, sizeof q1, "\"%s\"", t1);
				snprintf(q2, sizeof q2, "\"%s\"", t2);
				putchar(' ');
				puthex(sl[i].mp, sl[i].mpl);
				printf(":%zu:", sl[i].batch);
				puthex(q1, strlen(q1));
				putchar(':');
				puthex(q2, strlen(q2));
			}
			putchar('\n');
		}
		free(sl);
		mh_plan_free(&p);
		mh_buf_free(&err);
		return true;
	}
	if (!strcmp(f[0], "scrub") && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return true;
		}
		mh_buf o;
		mh_buf_init(&o, 0);
		mh_report_scrub(f[1], a, &o);
		puthex(o.data ? o.data : "", o.len);
		putchar('\n');
		mh_buf_free(&o);
		return true;
	}
	if (!strcmp(f[0], "scrubctx") && nf == 2) {
		json_t *v = text(f[1], &a) ? mh_json_parse_serde(f[1], a) : nullptr;
		if (!v) {
			puts("skip");
			return true;
		}
		json_t *w = mh_report_scrub_context(v, 0);
		mh_buf o;
		mh_buf_init(&o, 0);
		if (w && mh_json_dump(w, &o) == 0)
			puthex(o.data ? o.data : "", o.len);
		else
			printf("err");
		putchar('\n');
		mh_buf_free(&o);
		json_decref(v);
		json_decref(w);
		return true;
	}
	if (!strcmp(f[0], "diag") && nf == 2) {
		json_t *v = text(f[1], &a) ? mh_json_parse_serde(f[1], a) : nullptr;
		if (!v) {
			puts("skip");
			return true;
		}
		const json_t *e = json_object_get(v, "e"), *c = json_object_get(v, "c");
#define OF(k) (json_is_number(json_object_get(e, k)) ? (mh_optf){true, json_number_value(json_object_get(e, k))} : (mh_optf){0})
#define OS(k) (json_is_string(json_object_get(e, k)) ? json_string_value(json_object_get(e, k)) : "")
#define OI(k) (json_is_integer(json_object_get(e, k)) ? (int64_t)json_integer_value(json_object_get(e, k)) : 0)
		mh_evidence ev = {
			.ppp_n = OI("ppp_n"), .ppp_dh_med = OF("ppp_dh_med"), .ppp_du_med = OF("ppp_du_med"),
			.ppp_off_ratio = OF("ppp_off_ratio"), .ppp_dh_prev = OF("ppp_dh_prev"), .pos_source = OS("pos_source"),
			.pos1005_dev_m = OF("pos1005_dev_m"), .reconnects_1h = OI("reconnects_1h"),
			.latency_ms = OF("latency_ms"), .latency_ms_24h = OF("latency_ms_24h"), .crc_ratio = OF("crc_ratio"),
			.epoch_gap_ratio = OF("epoch_gap_ratio"), .sats = OF("sats"), .sats_24h = OF("sats_24h"),
			.silent_s = OF("silent_s"), .state = OS("state"), .origin = OS("origin"),
		};
#undef OF
#undef OS
#undef OI
#define CB(k) json_is_true(json_object_get(c, k))
#define CF(k) json_number_value(json_object_get(c, k))
		mh_watch_config cfg = {
			.enabled = CB("enabled"), .move_warn_m = CF("move_warn_m"), .move_crit_m = CF("move_crit_m"),
			.sustain_min = (int32_t)json_integer_value(json_object_get(c, "sustain_min")),
			.auto_degrade = CB("auto_degrade"), .auto_quarantine = CB("auto_quarantine"),
			.auto_restore = CB("auto_restore"), .notify_owner = CB("notify_owner"), .auto_correct = CB("auto_correct"),
			.correct_after_h = CF("correct_after_h"),
		};
#undef CB
#undef CF
		double sa = json_is_number(json_object_get(v, "s")) ? json_number_value(json_object_get(v, "s")) : 0.0;
		double conf = 0;
		mh_buf sum, ej, cj;
		mh_buf_init(&sum, 0);
		mh_buf_init(&ej, 0);
		mh_buf_init(&cj, 0);
		mh_verdict d = mh_diagnose(&ev, &cfg, sa, &conf, &sum);
		mh_evidence_json(&ev, &ej);
		mh_json_put_f64(conf, &cj);
		printf("%s %.*s ", mh_verdict_str(d), (int)cj.len, cj.data ? cj.data : "");
		puthex(sum.data ? sum.data : "", sum.len);
		putchar(' ');
		puthex(ej.data ? ej.data : "", ej.len);
		putchar('\n');
		mh_buf_free(&sum);
		mh_buf_free(&ej);
		mh_buf_free(&cj);
		json_decref(v);
		return true;
	}
	if (!strcmp(f[0], "fleet") && nf == 2) {
		json_t *v = text(f[1], &a) ? mh_json_parse_serde(f[1], a) : nullptr;
		if (!v) {
			puts("skip");
			return true;
		}
		const json_t *jw = json_object_get(v, "w"), *js = json_object_get(v, "s");
		size_t nw = json_array_size(jw), ns = json_array_size(js);
		mh_fleet_watch *w = calloc(nw + 1, sizeof *w);
		mh_fleet_station *st = calloc(ns + 1, sizeof *st);
		for (size_t i = 0; w && i < nw; i++) {
			const json_t *x = json_array_get(jw, i);
			const json_t *e2 = json_array_get(x, 2);
			w[i] = (mh_fleet_watch){json_string_value(json_array_get(x, 0)), json_string_value(json_array_get(x, 1)),
						 json_is_null(e2) ? nullptr : e2};
		}
		for (size_t i = 0; st && i < ns; i++) {
			const json_t *x = json_array_get(js, i);
			const json_t *ag = json_array_get(x, 1);
			st[i] = (mh_fleet_station){json_string_value(json_array_get(x, 0)), json_is_null(ag) ? nullptr : ag, nullptr};
		}
		json_t *ev = nullptr, *per = nullptr;
		if (w && st && mh_fleet_correlate(w, nw, st, ns, &ev, &per) == 0) {
			json_t *o = json_pack("{s:o, s:o}", "events", ev, "stations", per);
			mh_buf ob;
			mh_buf_init(&ob, 0);
			if (o && mh_json_dump(o, &ob) == 0)
				puthex(ob.data ? ob.data : "", ob.len);
			else
				printf("err");
			putchar('\n');
			mh_buf_free(&ob);
			json_decref(o);
		} else {
			puts("err");
		}
		free(w);
		free(st);
		json_decref(v);
		return true;
	}
	if (!strcmp(f[0], "fp") && nf == 5) {
		size_t c3, c4;
		if (!text(f[1], &a) || !text(f[2], &b) || !text(f[3], &c3) || !text(f[4], &c4) || memchr(f[1], 0, a) ||
		    memchr(f[2], 0, b) || memchr(f[3], 0, c3) || memchr(f[4], 0, c4)) {
			puts("skip");
			return true;
		}
		char fp[25];
		f[1][a] = f[2][b] = f[3][c3] = f[4][c4] = '\0';
		mh_report_fingerprint(f[1], f[2], f[3], f[4], fp);
		puts(fp);
		return true;
	}
	if (!strcmp(f[0], "uuid") && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return true;
		}
		char u[37];
		if (mh_uuid_canon(f[1], a, u)) {
			printf("ok %s\n", u);
		} else {
			mh_buf o;
			mh_buf_init(&o, 0);
			mh_uuid_error(f[1], a, &o);
			printf("err ");
			puthex(o.data ? o.data : "", o.len);
			putchar('\n');
			mh_buf_free(&o);
		}
		return true;
	}
	if (!strcmp(f[0], "sign") && nf == 3) {
		long sl = unhex(f[1]);
		if (sl != 32 || !text(f[2], &b)) {
			puts("skip");
			return true;
		}
		json_t *v = mh_json_parse_serde(f[2], b);
		unsigned char seed[32], pub[32];
		memcpy(seed, f[1], 32);
		EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed, 32);
		size_t pl = 32;
		char sig[100], ks[64];
		if (!v || !k || EVP_PKEY_get_raw_public_key(k, pub, &pl) != 1 || mh_upd_sign(seed, v, sig) != 0) {
			puts("skip");
		} else {
			mh_upd_key_string(pub, ks);
			puthex(sig, strlen(sig));
			putchar(' ');
			puthex(ks, strlen(ks));
			putchar('\n');
		}
		EVP_PKEY_free(k);
		json_decref(v);
		return true;
	}
	return false;
}

static void answer(char *line)
{
	if (!strncmp(line, "rv", 2)) {
		rovers_cmd(line);
		return;
	}
	char *f[8] = {0};
	int nf = 0;
	/* Comme str::split(' ') : les champs vides comptent (un argument hexadécimal vide). */
	for (char *p = line; nf < 8;) {
		f[nf++] = p;
		char *sp = strchr(p, ' ');
		if (!sp)
			break;
		*sp = '\0';
		p = sp + 1;
	}
	if (nf == 0) {
		puts("skip");
		return;
	}
	if (upd_cmd(f, nf))
		return;
	size_t a, b;
	if (!strcmp(f[0], "verify") && nf == 3) {
		if (!text(f[1], &a) || !text(f[2], &b)) {
			puts("skip");
			return;
		}
		puts(mh_password_verify(f[1], a, f[2], b, 0) ? "1" : "0");
	} else if (!strcmp(f[0], "hash") && nf == 2) {
		char out[MH_PHC_MAX];
		if (!text(f[1], &a)) {
			puts("skip");
			return;
		}
		puts(mh_password_hash(f[1], a, out) == 0 ? out : "err");
	} else if (!strcmp(f[0], "check") && nf == 3) {
		mh_claims c;
		if (!text(f[1], &a) || !text(f[2], &b)) {
			puts("skip");
			return;
		}
		if (!mh_jwt_check(f[1], a, f[2], b, now_s(), &c)) {
			puts("none");
			return;
		}
		printf("ok %" PRId64 " ", c.sub);
		puthex(c.name, c.name_len);
		printf(" %s %" PRIu64 " ", mh_role_str(c.role), c.exp);
		if (c.has_gen)
			printf("%" PRId64 "\n", c.gen);
		else
			puts("-");
		mh_claims_free(&c);
	} else if (!strcmp(f[0], "issue") && nf == 7) {
		char *end;
		if (!text(f[1], &a) || !text(f[3], &b)) {
			puts("skip");
			return;
		}
		long long id = strtoll(f[2], &end, 10);
		mh_role r = mh_role_parse(f[4], strlen(f[4]));
		long long ttl = strtoll(f[5], nullptr, 10);
		int has_gen = strcmp(f[6], "-") != 0;
		long long gen = has_gen ? strtoll(f[6], nullptr, 10) : 0;
		if (r == MH_ROLE_NONE) {
			puts("skip");
			return;
		}
		uint64_t exp = (uint64_t)((long long)now_s() + ttl * 3600);
		char *tok = mh_jwt_issue(f[1], a, id, f[3], b, r, exp, has_gen, gen);
		puts(tok ? tok : "err");
		free(tok);
	} else if (!strcmp(f[0], "role") && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return;
		}
		const char *s = mh_role_str(mh_role_parse(f[1], a));
		puts(s ? s : "none");
	} else if (!strcmp(f[0], "priv") && nf == 2) {
		long n = unhex(f[1]);
		if (n != 4 && n != 16) {
			puts("skip");
			return;
		}
		puts(mh_is_private_ip((const unsigned char *)f[1], (size_t)n) ? "1" : "0");
	} else if (!strcmp(f[0], "st1") && nf == 2) {
		const char *id, *sec;
		if (!text(f[1], &a)) {
			puts("skip");
			return;
		}
		if (mh_station_token_parse(f[1], a, &id, &sec))
			printf("ok %.12s %.32s\n", id, sec);
		else
			puts("none");
	} else if (!strcmp(f[0], "thash") && nf == 2) {
		char out[65];
		if (!text(f[1], &a)) {
			puts("skip");
			return;
		}
		puts(mh_reset_token_hash(f[1], a, out) == 0 ? out : "err");
	} else if (!strcmp(f[0], "rand") && nf == 2) {
		long n = strtol(f[1], nullptr, 10);
		if (n < 0 || n > 4096) {
			puts("skip");
			return;
		}
		char *out = malloc((size_t)n + 1);
		if (!out || mh_random_token(out, (size_t)n) != 0)
			puts("err");
		else
			puts(out);
		free(out);
	} else if (!strcmp(f[0], "qr") && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return;
		}
		mh_buf svg;
		mh_buf_init(&svg, 0);
		if (mh_qr_svg(f[1], a, &svg) != 0)
			puts("err");
		else {
			puthex(svg.data, svg.len);
			putchar('\n');
		}
		mh_buf_free(&svg);
	} else if (!strcmp(f[0], "otpauth") && nf == 4) {
		size_t b2;
		long b3;
		if (!text(f[1], &a) || !text(f[2], &b2) || (b3 = unhex(f[3])) < 0) {
			puts("skip");
			return;
		}
		mh_buf uri;
		mh_buf_init(&uri, 0);
		mh_otpauth_uri(f[1], a, f[2], b2, (const unsigned char *)f[3], (size_t)b3, &uri);
		if (mh_buf_failed(&uri))
			puts("err");
		else {
			puthex(uri.data ? uri.data : "", uri.len);
			putchar('\n');
		}
		mh_buf_free(&uri);
	} else if (!strcmp(f[0], "authsecret") && nf == 5) {
		size_t b2, b3;
		if (!text(f[2], &a) || !text(f[3], &b2) || !text(f[4], &b3) || memchr(f[2], 0, a) ||
		    memchr(f[3], 0, b2) || memchr(f[4], 0, b3)) {
			puts("skip");
			return;
		}
		f[2][a] = f[3][b2] = f[4][b3] = 0; /* décodé sur place : terminer chaque texte */
		mh_buf o;
		mh_buf_init(&o, 0);
		mh_auth_secret(!strcmp(f[1], "1"), f[2], f[3], f[4], &o);
		puthex(o.data ? o.data : "", o.len);
		putchar('\n');
		mh_buf_free(&o);
	} else if (!strcmp(f[0], "strline") && nf == 7) {
		size_t l2, l3, l4;
		if (!text(f[1], &a) || !text(f[2], &l2) || !text(f[3], &l3) || !text(f[4], &l4) ||
		    memchr(f[1], 0, a) || memchr(f[2], 0, l2) || memchr(f[3], 0, l3) || memchr(f[4], 0, l4)) {
			puts("skip");
			return;
		}
		f[1][a] = f[2][l2] = f[3][l3] = f[4][l4] = 0;
		mh_buf o;
		mh_buf_init(&o, 0);
		mh_str_line(f[1], f[2], f[3], f[4], strtod(f[5], nullptr), strtod(f[6], nullptr), &o);
		puthex(o.data ? o.data : "", o.len);
		putchar('\n');
		mh_buf_free(&o);
	} else if ((!strcmp(f[0], "markssr") || !strcmp(f[0], "marknonear") || !strcmp(f[0], "prefix") ||
		    !strcmp(f[0], "mountpoint")) && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return;
		}
		mh_buf o;
		mh_buf_init(&o, 0);
		if (!strcmp(f[0], "mountpoint")) {
			puts(mh_valid_mountpoint(f[1], a) ? "1" : "0");
		} else if (!strcmp(f[0], "prefix") && !mh_normalize_prefix(f[1], a, &o)) {
			puts("none");
		} else {
			if (!strcmp(f[0], "markssr"))
				mh_mark_ssr(f[1], a, &o);
			else if (!strcmp(f[0], "marknonear"))
				mh_mark_no_near(f[1], a, &o);
			puthex(o.data ? o.data : "", o.len);
			putchar('\n');
		}
		mh_buf_free(&o);
	} else if (!strcmp(f[0], "setaside") && nf == 3) {
		size_t list_len;
		if (!text(f[1], &a) || !text(f[2], &list_len)) {
			puts("skip");
			return;
		}
		mh_buf o;
		mh_buf_init(&o, 0);
		mh_mark_set_aside(f[1], a, f[2], list_len, &o);
		puthex(o.data ? o.data : "", o.len);
		putchar('\n');
		mh_buf_free(&o);
	} else if (!strcmp(f[0], "json") && nf == 2) {
		if (!text(f[1], &a)) {
			puts("skip");
			return;
		}
		json_t *v = mh_json_parse_serde(f[1], a);
		mh_buf o;
		mh_buf_init(&o, 0);
		if (!v || mh_json_dump(v, &o) != 0)
			puts("err");
		else {
			puthex(o.data ? o.data : "", o.len);
			putchar('\n');
		}
		json_decref(v);
		mh_buf_free(&o);
	} else if (!strcmp(f[0], "mail") && nf == 6) {
		size_t fl, tl, sl, bl;
		if (!text(f[1], &fl) || !text(f[2], &tl) || !text(f[3], &sl) || !text(f[4], &bl)) {
			puts("skip");
			return;
		}
		mh_mailbox from, to;
		if (mh_mailbox_parse(f[1], fl, &from) != 0) {
			puts("errfrom");
			return;
		}
		if (mh_mailbox_parse(f[2], tl, &to) != 0) {
			mh_mailbox_free(&from);
			puts("errto");
			return;
		}
		mh_buf m;
		mh_buf_init(&m, 0);
		if (mh_mail_build(&from, &to, f[3], sl, f[4], bl, (time_t)strtoll(f[5], nullptr, 10), &m) != 0) {
			puts("errbuild");
		} else {
			printf("ok ");
			puthex(from.email, strlen(from.email));
			putchar(' ');
			puthex(to.email, strlen(to.email));
			putchar(' ');
			puthex(m.data, m.len);
			putchar('\n');
		}
		mh_buf_free(&m);
		mh_mailbox_free(&from);
		mh_mailbox_free(&to);
	} else {
		puts("skip");
	}
}

int main(void)
{
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) >= 0) {
		while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = '\0';
		answer(line);
		if (getenv("ORACLE_FLUSH"))
			fflush(stdout);
	}
	free(line);
	mh_rv_track_free(&g_track);
	return 0;
}
