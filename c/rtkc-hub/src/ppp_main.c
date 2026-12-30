/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-ppp : outils PPP du hub C, équivalent de crates/hub/src/bin/gnss_ppp.rs (fonctions main,
 * survey_cli, rinex_span, live). Commandes portées : `post` (ppp_post.c), `ppk`, `record` et
 * `convert` (ppp_outils.c), `survey` (ici, avec survey.c), `live` (ici, avec ppp_live.c). Comme le
 * Rust : baux de stockage lus d'abord ; une erreur s'écrit « Error: … » sur la sortie d'erreur,
 * code de sortie 1 ; commande inconnue : l'aide, code 2.
 */
#include <errno.h>
#include <locale.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "chrono.h"
#include "config.h"
#include "db.h"
#include "journal.h"
#include "json.h"
#include "log.h"
#include "alertes_directes.h"
#include "notify.h"
#include "ppp.h"
#include "ppp_cli.h"
#include "ppp_outils.h"
#include "ppp_live.h"
#include "ppp_post.h"
#include "query.h"
#include "storage_lease.h"
#include "survey.h"
#include "text.h"

#include "mh_common.h"

static const char USAGE[] =
    "usage : gnss-ppp record <hôte> <port> <mountpoint> <minutes> <fichier> [utilisateur mdp]\n"
    "        gnss-ppp convert --rtcm <f> --obs <f> [--nav <f>] [--near AAAA-MM-JJ]\n"
    "        gnss-ppp post --obs <rinex> [--nav <nav>] [--sp3 <f> --clk <f> --bia <f> --atx <f>] [--blq <f> "
    "[--blq-station NOM]] [--pole xp,yp] [--rtcm <f>] [--mode static|kinematic|fixed=x,y,z] [--ar|--no-ar] "
    "[--systems G,E] [--ref x,y,z] [--csv <f>] [--json <f>]\n"
    "        gnss-ppp ppk --base <rtcm> --rover <rtcm> [--base-pos x,y,z] [--near <unix>] [--q <m²/s>] [--csv "
    "<f>]\n"
    "        gnss-ppp ppk --base-obs <rinex> --rover-obs <rinex> --nav <nav> [--base-pos x,y,z] [--atx <f>] "
    "[--systems G,E] [--elev <deg>] [--start <s> --end <s>] [--q <m²/s>] [--csv <f>] [--json <f>]\n"
    "        gnss-ppp live\n";

/* ------------------------------------------------------------------ RFC 3339 stricte */

/* Horodate::parse_from_rfc3339 : nullptr et l'instant, ou le texte de l'erreur (chrono). */
static const char *rfc3339_strict(const char *s, mh_hdate *out)
{
	static const char *const HORS = "input is out of range", *const INV = "input contains invalid characters",
				 *const COURT = "premature end of input", *const LONG = "trailing input";
	size_t n = strlen(s);
	const unsigned char *o = (const unsigned char *)s;
	if (n < 19)
		return COURT;
#define C(i) (o[i] >= '0' && o[i] <= '9' ? (int)(o[i] - '0') : -1)
	int dg[19];
	for (int i = 0; i < 4; i++)
		if ((dg[i] = C(i)) < 0)
			return INV;
	int annee = dg[0] * 1000 + dg[1] * 100 + dg[2] * 10 + dg[3];
	if (o[4] != '-')
		return INV;
	if ((dg[5] = C(5)) < 0 || (dg[6] = C(6)) < 0)
		return INV;
	int mois = dg[5] * 10 + dg[6];
	if (o[7] != '-')
		return INV;
	if ((dg[8] = C(8)) < 0 || (dg[9] = C(9)) < 0)
		return INV;
	int jour = dg[8] * 10 + dg[9];
	static const int ML[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	bool bis = (annee % 4 == 0 && annee % 100 != 0) || annee % 400 == 0;
	if (mois < 1 || mois > 12 || jour < 1 || jour > ML[mois - 1] + (mois == 2 && bis))
		return HORS;
	if (!(o[10] == 't' || o[10] == 'T' || o[10] == ' '))
		return INV;
	if ((dg[11] = C(11)) < 0 || (dg[12] = C(12)) < 0)
		return INV;
	int h = dg[11] * 10 + dg[12];
	if (o[13] != ':')
		return INV;
	if ((dg[14] = C(14)) < 0 || (dg[15] = C(15)) < 0)
		return INV;
	int mi = dg[14] * 10 + dg[15];
	if (o[16] != ':')
		return INV;
	if ((dg[17] = C(17)) < 0 || (dg[18] = C(18)) < 0)
		return INV;
	int sec = dg[17] * 10 + dg[18];
#undef C
	bool inter = sec == 60;
	if (inter)
		sec = 59;
	size_t i = 19;
	int64_t ns = 0;
	if (n > 19 && o[19] == '.') {
		i = 20;
		if (i >= n)
			return COURT;
		size_t k = 0;
		int64_t v = 0;
		while (i < n && k < 9 && o[i] >= '0' && o[i] <= '9') {
			v = v * 10 + (o[i] - '0');
			i++;
			k++;
		}
		if (k == 0)
			return INV;
		static const int64_t SC[] = {0, 100000000, 10000000, 1000000, 100000, 10000, 1000, 100, 10, 1};
		ns = v * SC[k];
		while (i < n && o[i] >= '0' && o[i] <= '9')
			i++;
	}
	if (h > 23 || mi > 59 || sec > 59)
		return HORS;
	if (inter)
		ns = 999999999;
	/* décalage (zulu admis) */
	int dec = 0;
	if (i < n && (o[i] == 'Z' || o[i] == 'z'))
		i++;
	else {
		bool neg;
		if (i >= n)
			return COURT;
		if (o[i] == '+') {
			neg = false;
			i++;
		} else if (o[i] == '-') {
			neg = true;
			i++;
		} else if (n - i >= 3 && o[i] == 0xE2 && o[i + 1] == 0x88 && o[i + 2] == 0x92) {
			neg = true;
			i += 3;
		} else
			return INV;
		if (n - i < 2)
			return COURT;
		if (!(o[i] >= '0' && o[i] <= '9' && o[i + 1] >= '0' && o[i + 1] <= '9'))
			return INV;
		int hh = (o[i] - '0') * 10 + (o[i + 1] - '0');
		i += 2;
		if (i >= n)
			return COURT;
		if (o[i] != ':')
			return INV;
		i++;
		if (n - i < 2)
			return COURT;
		int mm;
		if (o[i] >= '0' && o[i] <= '5' && o[i + 1] >= '0' && o[i + 1] <= '9')
			mm = (o[i] - '0') * 10 + (o[i + 1] - '0');
		else if (o[i] >= '6' && o[i] <= '9' && o[i + 1] >= '0' && o[i + 1] <= '9')
			return HORS;
		else
			return INV;
		i += 2;
		dec = hh * 3600 + mm * 60;
		if (neg)
			dec = -dec;
	}
	if (i != n)
		return LONG;
	if (dec >= 86400 || dec <= -86400)
		return HORS;
	int64_t days = mh_days_from_civil(annee, mois, jour);
	out->secs = days * 86400 + h * 3600 + mi * 60 + sec - dec;
	out->nanos = (int32_t)ns;
	return nullptr;
}

/* ------------------------------------------------------------------ survey */

/* from_ymd_hms(y, m, d, h, mi, 0) : faux si la date ou l'heure n'existe pas. */
static bool ymd_hms(double fy, double fm, double fd, double fh, double fmi, mh_hdate *out)
{
	/* `x as i32` / `x as u32` : saturants, NaN → 0 */
	int64_t y = isnan(fy) ? 0 : fy >= 2147483647.0 ? 2147483647 : fy <= -2147483648.0 ? -2147483648LL : (int64_t)fy;
	double u[4] = {fm, fd, fh, fmi};
	int64_t v[4];
	for (int k = 0; k < 4; k++)
		v[k] = isnan(u[k]) || u[k] <= 0 ? 0 : u[k] >= 4294967295.0 ? 4294967295LL : (int64_t)u[k];
	if (y < MH_CHRONO_MIN_YEAR || y > MH_CHRONO_MAX_YEAR || v[0] < 1 || v[0] > 12)
		return false;
	static const int ML[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	bool bis = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
	if (v[1] < 1 || v[1] > ML[v[0] - 1] + (v[0] == 2 && bis))
		return false;
	if (v[2] > 23 || v[3] > 59)
		return false;
	out->secs = mh_days_from_civil(y, v[0], v[1]) * 86400 + v[2] * 3600 + v[3] * 60;
	out->nanos = 0;
	return true;
}

/* rinex_span : 0, la première et la dernière époque, ou -1 et le message. */
static int rinex_span(char *const *files, size_t nf, mh_hdate *a, mh_hdate *b, char *err, size_t el)
{
	bool have = false;
	for (size_t f = 0; f < nf; f++) {
		mh_buf t;
		mh_buf_init(&t, SIZE_MAX / 2);
		if (mh_cli_read_lossy(files[f], &t, err, el) != 0) {
			mh_buf_free(&t);
			return -1;
		}
		const char *s = t.data;
		size_t n = t.len, pos = 0;
		while (pos < n) {
			size_t e = pos;
			while (e < n && s[e] != '\n')
				e++;
			size_t ll = e - pos;
			if (ll && s[pos + ll - 1] == '\r')
				ll--;
			const char *l = s + pos;
			pos = e + 1;
			if (ll < 2 || l[0] != '>' || l[1] != ' ')
				continue;
			double v[6];
			size_t k = 0, wp = 2, ws, wl;
			while (k < 6 && mh_next_word(l, ll, &wp, &ws, &wl)) {
				double x;
				if (mh_parse_f64(l + ws, wl, &x))
					x = NAN;
				v[k++] = x;
			}
			if (k < 6)
				continue;
			mh_hdate h;
			if (!ymd_hms(v[0], v[1], v[2], v[3], v[4], &h))
				continue;
			/* Duration::milliseconds((s × 1000) as i64) */
			double ms_f = v[5] * 1000.0;
			int64_t ms = isnan(ms_f) ? 0 : ms_f >= 9.2233720368547758e18 ? INT64_MAX
					: ms_f <= -9.2233720368547758e18 ? INT64_MIN : (int64_t)ms_f;
			int64_t add_s = ms / 1000, add_ms = ms % 1000;
			h.secs += add_s;
			int64_t nn = (int64_t)h.nanos + add_ms * 1000000;
			if (nn < 0) {
				nn += 1000000000;
				h.secs--;
			}
			h.nanos = (int32_t)nn;
			if (!have) {
				*a = *b = h;
				have = true;
			} else {
				if (h.secs < a->secs || (h.secs == a->secs && h.nanos < a->nanos))
					*a = h;
				if (h.secs > b->secs || (h.secs == b->secs && h.nanos > b->nanos))
					*b = h;
			}
		}
		mh_buf_free(&t);
	}
	if (!have) {
		snprintf(err, el, "aucune époque RINEX 3 (« > … ») dans les fichiers donnés");
		return -1;
	}
	return 0;
}

static int survey_cli(int argc, char **a, char *err, size_t el)
{
	mh_paths obs = {0}, nav = {0};
	mh_survey_products pr;
	memset(&pr, 0, sizeof pr);
	const char *rtcm = nullptr, *antenna = nullptr, *json_out = nullptr, *start = nullptr, *end = nullptr;
	bool has_arp = false;
	double arp = 0.0;
	mh_paths src = {0};
	mh_survey_day *days = nullptr;
	json_t *result = nullptr, *primary = nullptr;
	int rc = -1;
	for (int i = 0; i < argc; i += 2) {
		if (i + 1 >= argc) {
			snprintf(err, el, "valeur manquante après %s", a[i]);
			goto out;
		}
		const char *o = a[i], *v = a[i + 1];
		bool oom = false;
		if (!strcmp(o, "--obs"))
			oom = mh_paths_push(&obs, v) != 0;
		else if (!strcmp(o, "--nav"))
			oom = mh_paths_push(&nav, v) != 0;
		else if (!strcmp(o, "--rtcm"))
			rtcm = v;
		else if (!strcmp(o, "--sp3"))
			oom = mh_paths_push(&pr.sp3, v) != 0;
		else if (!strcmp(o, "--clk"))
			oom = mh_paths_push(&pr.clk, v) != 0;
		else if (!strcmp(o, "--bia"))
			oom = mh_paths_push(&pr.bia, v) != 0;
		else if (!strcmp(o, "--atx"))
			oom = setenv("PPP_ANTEX", v, 1) != 0;
		else if (!strcmp(o, "--antenna"))
			antenna = v;
		else if (!strcmp(o, "--arp-height")) {
			if (mh_cli_f64(v, &arp, err, el) != 0)
				goto out;
			has_arp = true;
		} else if (!strcmp(o, "--json"))
			json_out = v;
		else if (!strcmp(o, "--start"))
			start = v;
		else if (!strcmp(o, "--end"))
			end = v;
		else {
			snprintf(err, el, "option inconnue %s", o);
			goto out;
		}
		if (oom) {
			mh_cli_ioerr(12, err, el);
			goto out;
		}
	}
	mh_hdate s, e;
	if (obs.n) {
		if (rinex_span(obs.v, obs.n, &s, &e, err, el) != 0)
			goto out;
		bool oom = false;
		for (size_t i = 0; i < obs.n; i++)
			oom |= mh_paths_push(&src, "--obs") != 0 || mh_paths_push(&src, obs.v[i]) != 0;
		for (size_t i = 0; i < nav.n; i++)
			oom |= mh_paths_push(&src, "--nav") != 0 || mh_paths_push(&src, nav.v[i]) != 0;
		if (oom) {
			mh_cli_ioerr(12, err, el);
			goto out;
		}
	} else if (rtcm) {
		const char *pe[2] = {start, end};
		mh_hdate *pt[2] = {&s, &e};
		for (int k = 0; k < 2; k++) {
			if (!pe[k]) {
				snprintf(err, el, "--rtcm demande --start et --end (RFC 3339)");
				goto out;
			}
			const char *m = rfc3339_strict(pe[k], pt[k]);
			if (m) {
				snprintf(err, el, "%s", m);
				goto out;
			}
		}
		char near[32];
		snprintf(near, sizeof near, "%lld", (long long)s.secs);
		if (mh_paths_push(&src, "--rtcm") != 0 || mh_paths_push(&src, rtcm) != 0 ||
		    mh_paths_push(&src, "--near") != 0 || mh_paths_push(&src, near) != 0) {
			mh_cli_ioerr(12, err, el);
			goto out;
		}
	} else {
		snprintf(err, el, "--obs <rinex> (répétable) ou --rtcm <fichier> requis");
		goto out;
	}
	if (pr.sp3.n && pr.clk.n) {
		pr.family = "fournis";
		pr.kind = "final";
	} else {
		mh_survey_products_free(&pr);
		size_t nd;
		days = mh_survey_days(s, e, &nd);
		if (!days) {
			mh_cli_ioerr(12, err, el);
			goto out;
		}
		int r = mh_survey_find_products(days, nd, false, &pr, err, el);
		if (r < 0)
			goto out;
		if (r == 0) {
			snprintf(err, el,
				 "produits IGS/CODE pas encore publiés pour ces jours (rapides : environ un jour après) ; "
				 "ou fournir --sp3 --clk [--bia]");
			goto out;
		}
	}
	{
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "levé ");
		mh_hdate_display(s, &m);
		mh_buf_puts(&m, " → ");
		mh_hdate_display(e, &m);
		mh_buf_puts(&m, " (");
		mh_fmt_fixed(&m, mh_survey_hours(s, e), 1, false);
		mh_buf_putf(&m, " h), produits %s (%s)", pr.family, pr.kind);
		if (!mh_buf_failed(&m))
			fprintf(stderr, "%s\n", m.data);
		mh_buf_free(&m);
	}
	char tag[48];
	snprintf(tag, sizeof tag, "cli-%ld", (long)getpid());
	mh_survey_input inp = {.tag = tag,
			       .source = (const char *const *)src.v,
			       .n_source = src.n,
			       .starts_at = s,
			       .ends_at = e,
			       .antenna = antenna,
			       .has_arp_height = has_arp,
			       .arp_height_m = arp};
	/* std::env::current_exe : lien /proc/self/exe lu (valgrind y rend le programme suivi) */
	char exe[4096];
	ssize_t xl = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (xl < 0) {
		mh_cli_ioerr(errno, err, el);
		goto out;
	}
	exe[xl] = '\0';
	if (mh_survey_compute(mh_survey_post_programme, exe, &inp, &pr, &result, &primary, err, el) != 0)
		goto out;
	/* Orbites au centre de masse : sans aucune antenne de satellite, la position est fausse de plusieurs centimètres. */
	if (json_integer_value(json_object_get(primary, "satellites_with_antenna")) <= 0) {
		snprintf(err, el, "levé refusé : la table d'antennes n'a l'antenne d'aucun satellite employé ; "
				  "donner igs20.atx avec --atx ou PPP_ANTEX");
		goto out;
	}
	/* Champs propres au C retirés de la sortie de la commande. */
	mh_survey_sans_propres(result);
	mh_buf t;
	mh_buf_init(&t, SIZE_MAX / 4);
	if (mh_json_dump_pretty(result, &t) != 0) {
		mh_buf_free(&t);
		mh_cli_ioerr(12, err, el);
		goto out;
	}
	if (json_out) {
		int w = mh_cli_write(json_out, t.data, t.len, err, el);
		mh_buf_free(&t);
		if (w != 0)
			goto out;
	} else {
		mh_buf_putc(&t, '\n');
		if (!mh_buf_failed(&t))
			fwrite(t.data, 1, t.len, stdout);
		mh_buf_free(&t);
	}
	rc = 0;
out:
	json_decref(result);
	json_decref(primary);
	free(days);
	mh_paths_free(&src);
	mh_paths_free(&obs);
	mh_paths_free(&nav);
	mh_survey_products_free(&pr);
	return rc;
}

/* ------------------------------------------------------------------ live */

static _Atomic bool stop_all;

static void on_signal(int s)
{
	(void)s;
	stop_all = true;
}

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Attente interrompue par l'arrêt ; faux si arrêté. */
static bool pause_ms(int64_t ms)
{
	int64_t end = mono_ms() + ms;
	while (!stop_all) {
		int64_t left = end - mono_ms();
		if (left <= 0)
			return true;
		if (left > 200)
			left = 200;
		struct timespec ts = {(time_t)(left / 1000), (long)(left % 1000) * 1000000};
		nanosleep(&ts, nullptr);
	}
	return false;
}

typedef struct {
	mh_live *l;
	int64_t period_ms;
	void (*step)(mh_live *);
} live_loop;

/* tokio::time::interval : premier tour immédiat, rattrapage en rafale. */
static void *live_loop_main(void *arg)
{
	const live_loop *lp = arg;
	int64_t next = mono_ms();
	while (!stop_all) {
		int64_t m = mono_ms();
		if (m < next) {
			if (!pause_ms(next - m))
				break;
			continue;
		}
		next += lp->period_ms;
		lp->step(lp->l);
	}
	return nullptr;
}

/* `gnss-ppp live` : PPP temps réel des bases (15 s), liaisons RTK (rtk_supervisor, 15 s), levés
 * absolus (survey::run, 30 s). */
static int live_cmd(char *err, size_t el)
{
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	mh_log_init();
	mh_config cfg;
	if (mh_config_from_env(&cfg, err, el) != 0)
		return 1;
	char agent[96];
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	mh_db_pool *pool = mh_db_pool_open(cfg.database_url, 5);
	if (!pool) {
		snprintf(err, el, "base de données injoignable après 30 tentatives");
		mh_config_free(&cfg);
		return 1;
	}
	mh_journal_set_reporter("gnss-ppp");
	mh_alertes_directes_regler(&cfg);
	if (mh_journal_start(cfg.database_url) != 0)
		mh_warn("journal des avertissements en base non lancé");
	for (;;) {
		mh_db *db = mh_db_acquire(pool, 30000);
		bool ok = false;
		if (db) {
			PGresult *r = mh_q(db, "SELECT 1 FROM base_ppp_state LIMIT 1", 0, nullptr, nullptr);
			ok = mh_db_ok(r);
			PQclear(r);
			mh_db_release(pool, db);
		}
		if (ok)
			break;
		mh_info("en attente du schéma (back-office)…");
		if (!pause_ms(5000))
			break;
	}
	/* std::env::current_exe : le levé relance ce programme (`post`). */
	char exe[4096];
	ssize_t xl = readlink("/proc/self/exe", exe, sizeof exe - 1);
	exe[xl < 0 ? 0 : xl] = '\0';
	mh_live_ctx x = {.pool = pool, .cfg = &cfg, .agent = agent, .stop = &stop_all, .exe = exe};
	mh_live *l = stop_all ? nullptr : mh_live_new(&x);
	int rc = 0;
	if (!l && !stop_all) {
		snprintf(err, el, "mémoire épuisée");
		rc = 1;
	}
	if (l) {
		live_loop rtk = {l, 15000, mh_live_rtk_step}, leve = {l, 30000, mh_live_survey_step},
			  ppp = {l, 15000, mh_live_ppp_step};
		pthread_t th_rtk, th_leve;
		bool has_rtk = pthread_create(&th_rtk, nullptr, live_loop_main, &rtk) == 0;
		bool has_leve = pthread_create(&th_leve, nullptr, live_loop_main, &leve) == 0;
		live_loop_main(&ppp);
		if (has_rtk)
			pthread_join(th_rtk, nullptr);
		if (has_leve)
			pthread_join(th_leve, nullptr);
		mh_live_free(l);
	}
	mh_journal_stop();
	mh_db_pool_close(pool);
	mh_config_free(&cfg);
	return rc;
}

int main(int argc, char **argv)
{
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	signal(SIGPIPE, SIG_IGN);
	/* Commandes en ligne : gnss-ppp n'y installe pas de journal (tracing), rien sur stderr. */
	mh_log_off();
	char err[MH_CLI_ERR] = "";
	mh_leases leases;
	if (mh_leases_from_env(&leases, err, sizeof err) < 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	int rc;
	const char *cmd = argc > 1 ? argv[1] : "";
	if (!strcmp(cmd, "post"))
		rc = mh_ppp_post(argc - 2, argv + 2, err, sizeof err);
	else if (!strcmp(cmd, "ppk"))
		rc = mh_ppp_ppk(argc - 2, argv + 2, err, sizeof err);
	else if (!strcmp(cmd, "record"))
		rc = mh_ppp_record(argc - 2, argv + 2, err, sizeof err);
	else if (!strcmp(cmd, "convert"))
		rc = mh_ppp_convert(argc - 2, argv + 2, err, sizeof err);
	else if (!strcmp(cmd, "mesures")) /* propre au C : lancée par le calcul d'un levé (leve_calcul.h) */
		rc = mh_leve_mesures_commande(argc - 2, argv + 2, err, sizeof err);
	else if (!strcmp(cmd, "survey"))
		rc = survey_cli(argc - 2, argv + 2, err, sizeof err);
	else if (!strcmp(cmd, "live"))
		rc = live_cmd(err, sizeof err);
	else {
		fputs(USAGE, stderr);
		mh_leases_release(&leases);
		return 2;
	}
	mh_leases_release(&leases);
	if (rc != 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	return 0;
}
