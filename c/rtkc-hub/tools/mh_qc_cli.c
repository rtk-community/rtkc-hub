/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Côté C de la comparaison du contrôle qualité avec l'oracle Rust (oracle-qc) : même protocole,
 * une commande par ligne (voir oracle-qc/src/main.rs), avec src/qc.c.
 *
 *   mh-qc-cli < commandes > réponses
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "archive.h"
#include "ephstream.h"
#include "json.h"
#include "qc.h"
#include "service_probe.h"
#include "sky.h"

#include "gnss_codec/gc_frame.h"

#include "mh_common.h"

static int hexv(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

static int unhex(const char *s, size_t n, mh_buf *out)
{
	if (n == 1 && s[0] == '-')
		return 0;
	if (n % 2)
		return -1;
	for (size_t i = 0; i < n; i += 2) {
		int a = hexv(s[i]), b = hexv(s[i + 1]);
		if (a < 0 || b < 0)
			return -1;
		mh_buf_putc(out, (char)(a * 16 + b));
	}
	return mh_buf_failed(out) ? -1 : 0;
}

static void hex(const void *p, size_t n, mh_buf *out)
{
	if (!n) {
		mh_buf_putc(out, '-');
		return;
	}
	/* Deux chiffres par octet par une table : mh_buf_putf("%02x") coûtait les deux tiers du temps
	 * de l'outil (callgrind, 15/12/2026). Sortie identique, octet pour octet. */
	static const char chiffres[] = "0123456789abcdef";
	const unsigned char *b = p;
	for (size_t i = 0; i < n; i++) {
		const char t[2] = {chiffres[b[i] >> 4], chiffres[b[i] & 15]};
		mh_buf_put(out, t, 2);
	}
}

static bool ecef(const char *s, gc_ecef *e)
{
	return strcmp(s, "-") &&
	       (sscanf(s, "%lf,%lf,%lf", &e->x, &e->y, &e->z) == 3 || sscanf(s, "%lf/%lf/%lf", &e->x, &e->y, &e->z) == 3);
}

static void flux(char **a, int na, mh_buf *o)
{
	if (na < 3) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	mh_buf mp;
	mh_buf_init(&mp, 0);
	if (unhex(a[0], strlen(a[0]), &mp) != 0) {
		mh_buf_puts(o, "commande illisible");
		mh_buf_free(&mp);
		return;
	}
	mh_buf_putc(&mp, 0);
	gc_ecef r;
	bool hr = ecef(a[1], &r);
	static mh_qc_analyzer an;
	mh_qc_init(&an, mp.data ? mp.data : "", hr ? &r : nullptr);
	mh_buf_free(&mp);
	mh_buf fen, tr;
	mh_buf_init(&fen, 0);
	mh_buf_init(&tr, 0);
	bool ff = true, tf = true;
	if (strcmp(a[2], "-")) {
		char *save = nullptr;
		for (char *ev = strtok_r(a[2], ",", &save); ev; ev = strtok_r(nullptr, ",", &save)) {
			char *c1 = strchr(ev, ':');
			if (!c1)
				break;
			*c1 = 0;
			char *arg = c1 + 1;
			if (!strcmp(ev, "r")) {
				gc_ecef e;
				bool h = ecef(arg, &e);
				mh_qc_set_reference(&an, h ? &e : nullptr);
				continue;
			}
			char *c2 = strchr(arg, ':');
			if (!c2)
				break;
			*c2 = 0;
			long long ms = strtoll(arg, nullptr, 10);
			if (!strcmp(ev, "p")) {
				mh_buf b;
				mh_buf_init(&b, 0);
				if (unhex(c2 + 1, strlen(c2 + 1), &b) != 0) {
					mh_buf_free(&b);
					break;
				}
				size_t k = mh_qc_push(&an, (const uint8_t *)(b.data ? b.data : ""), b.len, ms);
				mh_buf_putf(&tr, "%s%zu", tf ? "" : ",", k);
				tf = false;
				mh_buf_free(&b);
			} else if (!strcmp(ev, "w")) {
				mh_qc_window w;
				if (mh_qc_close_window(&an, (uint32_t)strtoul(c2 + 1, nullptr, 10), ms, &w) != 0)
					break;
				if (!ff)
					mh_buf_putc(&fen, ',');
				ff = false;
				hex(w.json.data, w.json.len, &fen);
				mh_qc_window_free(&w);
			}
		}
	}
	mh_buf_puts(o, "fenetres ");
	if (ff)
		mh_buf_putc(o, '-');
	else
		mh_buf_put(o, fen.data, fen.len);
	mh_buf_puts(o, " trames ");
	if (tf)
		mh_buf_putc(o, '-');
	else
		mh_buf_put(o, tr.data, tr.len);
	mh_buf_free(&fen);
	mh_buf_free(&tr);
	mh_qc_free(&an);
}

static void banc(char **a, int na, mh_buf *o)
{
	mh_buf t;
	mh_buf_init(&t, 0);
	/* lu comme serde_json::from_slice (sans float_roundtrip), comme l'oracle */
	json_t *v = na >= 1 && unhex(a[0], strlen(a[0]), &t) == 0 ? mh_json_parse_serde(t.data ? t.data : "", t.len) : nullptr;
	mh_buf_free(&t);
	if (!json_is_array(v)) {
		json_decref(v);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	size_t n = json_array_size(v);
	mh_bench_input *m = calloc(n ? n : 1, sizeof *m);
	gc_station_position *p = calloc(n ? n : 1, sizeof *p);
	for (size_t i = 0; m && p && i < n; i++) {
		json_t *e = json_array_get(v, i);
		m[i].mountpoint = json_string_value(json_array_get(e, 0));
		json_t *s = json_array_get(e, 1);
		m[i].score = json_is_integer(s) ? json_integer_value(s) : -1;
		m[i].sats = (uint32_t)json_integer_value(json_array_get(e, 2));
		json_t *q = json_array_get(e, 3);
		if (json_is_object(q)) {
			p[i].msg_type = (uint16_t)json_integer_value(json_object_get(q, "msg_type"));
			p[i].x = json_number_value(json_object_get(q, "x"));
			p[i].y = json_number_value(json_object_get(q, "y"));
			p[i].z = json_number_value(json_object_get(q, "z"));
			json_t *h = json_object_get(q, "antenna_height");
			p[i].has_antenna_height = json_is_number(h);
			p[i].antenna_height = json_number_value(h);
			m[i].position = &p[i];
		}
		json_t *rx = json_array_get(e, 4);
		if (json_is_string(rx)) {
			m[i].receiver = json_string_value(rx);
			m[i].receiver_len = json_string_length(rx);
		}
		if (!m[i].mountpoint)
			m[i].mountpoint = "";
	}
	mh_buf out;
	mh_buf_init(&out, 0);
	if (m && p)
		mh_qc_compare_bench(m, n, &out, nullptr, nullptr, nullptr, nullptr);
	hex(out.data, out.len, o);
	mh_buf_free(&out);
	free(m);
	free(p);
	json_decref(v);
}

static bool station3(const char *s, double p[3])
{
	gc_ecef e;
	if (!ecef(s, &e))
		return false;
	p[0] = e.x;
	p[1] = e.y;
	p[2] = e.z;
	return true;
}

static void ciel(char **a, int na, mh_buf *o)
{
	if (na < 4) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	static mh_shared_nav shared;
	mh_shared_nav_init(&shared);
	static mh_sky an[2];
	for (int i = 0; i < 2; i++) {
		double p[3];
		bool h = station3(a[1 + i], p);
		if (mh_sky_init(&an[i], h ? p : nullptr) != 0) {
			mh_buf_puts(o, "mémoire");
			return;
		}
		if (!strcmp(a[0], "1"))
			mh_sky_set_shared(&an[i], &shared);
	}
	mh_buf fen;
	mh_buf_init(&fen, 0);
	bool ff = true;
	if (strcmp(a[3], "-")) {
		char *save = nullptr;
		for (char *ev = strtok_r(a[3], ",", &save); ev; ev = strtok_r(nullptr, ",", &save)) {
			char *c1 = strchr(ev, ':');
			if (!c1 || (ev[1] != '0' && ev[1] != '1'))
				break;
			*c1 = 0;
			mh_sky *s = &an[ev[1] - '0'];
			char *arg = c1 + 1;
			if (ev[0] == 's') {
				double p[3];
				bool h = station3(arg, p);
				mh_sky_set_station(s, h ? p : nullptr);
			} else if (ev[0] == 'w') {
				mh_sky_window w;
				if (mh_sky_close_window(s, strtoll(arg, nullptr, 10), &w) != 0)
					break;
				if (!ff)
					mh_buf_putc(&fen, ',');
				ff = false;
				hex(w.sats_json.data, w.sats_json.len, &fen);
				mh_buf_putc(&fen, '/');
				hex(w.suite_json.data, w.suite_json.len, &fen);
				mh_sky_window_free(&w);
			} else if (ev[0] == 'p') {
				char *c2 = strchr(arg, ':');
				if (!c2)
					break;
				*c2 = 0;
				mh_buf b;
				mh_buf_init(&b, 0);
				if (unhex(c2 + 1, strlen(c2 + 1), &b) != 0) {
					mh_buf_free(&b);
					break;
				}
				mh_sky_push(s, (const uint8_t *)(b.data ? b.data : ""), b.len, strtoll(arg, nullptr, 10));
				mh_buf_free(&b);
			}
		}
	}
	mh_buf_puts(o, "fenetres ");
	if (ff)
		mh_buf_putc(o, '-');
	else
		mh_buf_put(o, fen.data, fen.len);
	mh_buf_free(&fen);
	mh_sky_free(&an[0]);
	mh_sky_free(&an[1]);
	mh_shared_nav_free(&shared);
}

static void doublons(char **a, int na, mh_buf *o)
{
	mh_buf t;
	mh_buf_init(&t, 0);
	json_t *v = na >= 2 && unhex(a[1], strlen(a[1]), &t) == 0 ? mh_json_parse_serde(t.data ? t.data : "", t.len) : nullptr;
	mh_buf_free(&t);
	if (!json_is_array(v)) {
		json_decref(v);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	int64_t age = strtoll(a[0], nullptr, 10);
	mh_dup_watch w;
	mh_dup_init(&w);
	size_t i;
	json_t *ob;
	bool first = true;
	json_array_foreach(v, i, ob)
	{
		json_t *ss = json_array_get(ob, 3);
		size_t n = json_array_size(ss);
		mh_sat_snap *sn = calloc(n ? n : 1, sizeof *sn);
		for (size_t k = 0; sn && k < n; k++) {
			json_t *e = json_array_get(ss, k);
			snprintf(sn[k].sat, sizeof sn[k].sat, "%s", json_string_value(json_array_get(e, 0)));
			json_t *c = json_array_get(e, 1);
			size_t m = json_object_size(c), j = 0;
			sn[k].cnr_key = calloc(m ? m : 1, sizeof *sn[k].cnr_key);
			sn[k].cnr_val = calloc(m ? m : 1, sizeof *sn[k].cnr_val);
			const char *key;
			json_t *val;
			json_object_foreach(c, key, val)
			{
				snprintf(sn[k].cnr_key[j], sizeof sn[k].cnr_key[0], "%s", key);
				sn[k].cnr_val[j++] = json_number_value(val);
			}
			sn[k].ncnr = j;
		}
		json_t *g = json_array_get(ob, 2);
		mh_dup_verdict r;
		int rc = sn ? mh_dup_observe(&w, json_string_value(json_array_get(ob, 0)),
					     (int64_t)json_integer_value(json_array_get(ob, 1)), sn, n, age,
					     json_is_string(g) ? json_string_value(g) : nullptr, &r)
			    : -1;
		for (size_t k = 0; sn && k < n; k++) {
			free(sn[k].cnr_key);
			free(sn[k].cnr_val);
		}
		free(sn);
		if (!first)
			mh_buf_putc(o, ',');
		first = false;
		if (rc != 0)
			mh_buf_puts(o, "mémoire");
		else if (r.kind == MH_DUP_DISTINCT)
			mh_buf_puts(o, "distinct");
		else if (r.kind == MH_DUP_PENDING)
			mh_buf_puts(o, "pending");
		else if (r.kind == MH_DUP_CLEARED)
			mh_buf_puts(o, "cleared");
		else {
			mh_buf_puts(o, "duplicate:");
			hex(r.other, strlen(r.other), o);
			mh_buf_putf(o, ":%zu:%zu", r.common, r.equal);
		}
	}
	if (first)
		mh_buf_putc(o, '-');
	mh_dup_free(&w);
	json_decref(v);
}

/* ------------------------------------------------------------------ lot C */

static mh_buf avert_buf;

static void avert_cb(void *ctx, const char *msg)
{
	(void)ctx;
	mh_buf_puts(&avert_buf, msg);
	mh_buf_putc(&avert_buf, '\n');
}

static void avert(mh_buf *o)
{
	mh_buf_puts(o, "avert ");
	hex(avert_buf.data, avert_buf.len, o);
	mh_buf_reset(&avert_buf);
}

static void eph(char **a, int na, mh_buf *o)
{
	if (na < 1) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	mh_eph_store s;
	mh_eph_init(&s);
	gc_framer fr;
	gc_framer_init(&fr);
	bool first = true, any = false;
	char *save = nullptr;
	if (strcmp(a[0], "-"))
		for (char *e = strtok_r(a[0], ",", &save); e; e = strtok_r(nullptr, ",", &save)) {
			if (!first)
				mh_buf_putc(o, ';');
			first = false;
			any = true;
			char *s2 = nullptr, *k = strtok_r(e, ":", &s2), *ms = strtok_r(nullptr, ":", &s2);
			int64_t t = ms ? strtoll(ms, nullptr, 10) : 0;
			if (k && !strcmp(k, "p")) {
				char *h = strtok_r(nullptr, ":", &s2);
				mh_buf b;
				mh_buf_init(&b, 0);
				if (h)
					(void)unhex(h, strlen(h), &b);
				(void)gc_framer_push(&fr, (const uint8_t *)(b.data ? b.data : ""), b.len);
				mh_buf_free(&b);
				gc_frame f;
				bool one = false;
				while (gc_framer_next_frame(&fr, &f) == GC_OK) {
					if (one)
						mh_buf_putc(o, '.');
					one = true;
					gc_eph_id id;
					int r = mh_eph_push(&s, f.raw, f.len, t, &id);
					if (r == 1)
						mh_buf_putf(o, "%u/%c/%u/%u", id.msg_type, id.sys, id.prn, id.issue);
					else
						mh_buf_puts(o, r == 0 ? "n" : "mémoire");
				}
				if (!one)
					mh_buf_putc(o, '-');
			} else {
				mh_eph_frames d;
				if (mh_eph_due(&s, t, &d) != 0) {
					mh_buf_puts(o, "mémoire");
					continue;
				}
				for (size_t i = 0; i < d.n; i++) {
					if (i)
						mh_buf_putc(o, '.');
					hex(d.raw[i], d.len[i], o);
				}
				if (!d.n)
					mh_buf_putc(o, '-');
				mh_eph_frames_free(&d);
			}
		}
	if (!any)
		mh_buf_putc(o, '-');
	char sys[16];
	size_t cnt[16];
	size_t m = mh_eph_summary(&s, sys, cnt, 16);
	mh_buf_putf(o, " | %zu %llu %llu %llu ", s.n, (unsigned long long)s.received, (unsigned long long)s.published,
		    (unsigned long long)s.duplicates);
	for (size_t i = 0; i < m; i++)
		mh_buf_putf(o, "%s%c=%zu", i ? "/" : "", sys[i], cnt[i]);
	if (!m)
		mh_buf_putc(o, '-');
	gc_framer_free(&fr);
	mh_eph_free(&s);
}

/* dossier en hexadécimal (octets quelconques) : texte alloué */
static char *dossier(const char *h)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (unhex(h, strlen(h), &b) != 0) {
		mh_buf_free(&b);
		return nullptr;
	}
	mh_buf_putc(&b, 0);
	return mh_buf_steal(&b, nullptr);
}

static void arch(char **a, int na, mh_buf *o)
{
	char *dir = na >= 3 ? dossier(a[0]) : nullptr, *mp = na >= 3 ? dossier(a[1]) : nullptr;
	if (!dir || !mp) {
		free(dir);
		free(mp);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	mh_archiver ar;
	if (!mh_archiver_new(&ar, dir, mp)) {
		mh_buf_puts(o, "none");
	} else {
		char *save = nullptr;
		if (strcmp(a[2], "-"))
			for (char *e = strtok_r(a[2], ",", &save); e; e = strtok_r(nullptr, ",", &save)) {
				char *c = strchr(e, ':');
				if (!c)
					continue;
				*c = 0;
				mh_buf b;
				mh_buf_init(&b, 0);
				(void)unhex(c + 1, strlen(c + 1), &b);
				mh_archiver_push(&ar, b.data ? b.data : "", b.len, strtoll(e, nullptr, 10), avert_cb, nullptr);
				mh_buf_free(&b);
			}
		mh_buf_putf(o, "%llu %llu ", (unsigned long long)ar.bytes, (unsigned long long)ar.errors);
		avert(o);
		mh_archiver_free(&ar);
	}
	free(dir);
	free(mp);
}

static void purge(char **a, int na, mh_buf *o)
{
	char *dir = na >= 3 ? dossier(a[0]) : nullptr;
	if (!dir) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	size_t n;
	if (mh_archive_purge(dir, strtoll(a[1], nullptr, 10), strtoll(a[2], nullptr, 10), &n) == MH_ARCH_PANIC)
		mh_buf_puts(o, "panique");
	else
		mh_buf_putf(o, "%zu", n);
	free(dir);
}

static void compresse(char **a, int na, mh_buf *o)
{
	char *dir = na >= 3 ? dossier(a[0]) : nullptr;
	if (!dir) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	size_t n;
	uint64_t sv;
	int r = mh_archive_compress_closed(dir, strtoll(a[1], nullptr, 10), &n, &sv, avert_cb, nullptr);
	if (r == MH_ARCH_PANIC)
		mh_buf_puts(o, "panique ");
	else if (r != 0)
		mh_buf_puts(o, "mémoire ");
	else
		mh_buf_putf(o, "%zu %llu ", n, (unsigned long long)sv);
	avert(o);
	free(dir);
}

/* ------------------------------------------------------------------ lot D */

static json_t *json_arg(const char *h)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	json_t *v = unhex(h, strlen(h), &b) == 0 ? mh_json_parse_serde(b.data ? b.data : "", b.len) : nullptr;
	mh_buf_free(&b);
	return v;
}

static const char *env_get(void *ctx, const char *k)
{
	return json_string_value(json_object_get((json_t *)ctx, k));
}

static int settings_of(json_t *env, mh_probe_settings *s, char *err, size_t el)
{
	return mh_probe_settings_from_lookup(s, env_get, env, err, el);
}

static void hex_or_dash(const char *s, mh_buf *o)
{
	if (s)
		hex(s, strlen(s), o);
	else
		mh_buf_putc(o, '-');
}

static void reglages(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 1 ? json_arg(a[0]) : nullptr;
	if (!v) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	mh_probe_settings s;
	char err[512];
	if (settings_of(v, &s, err, sizeof err) != 0) {
		mh_buf_puts(o, "erreur ");
		hex(err, strlen(err), o);
	} else {
		mh_buf_putf(o, "%lld %lld %u %u ", (long long)s.connect_timeout_ms, (long long)s.measure_ms, s.enough_epochs,
			    s.first_frame_warn_ms);
		mh_json_put_f64(s.latency_warn_ms, o);
		mh_buf_putf(o, " %u ", s.min_sats);
		mh_json_put_f64(s.crc_ratio_warn, o);
		mh_buf_putf(o, " %u %u %s ", s.raise_after, s.resolve_after,
			    s.tls == MH_PROBE_TLS_AUTO ? "Auto" : s.tls == MH_PROBE_TLS_ON ? "On" : "Off");
		hex_or_dash(s.user, o);
		mh_buf_putc(o, ' ');
		hex_or_dash(s.password, o);
		mh_probe_settings_free(&s);
	}
	json_decref(v);
}

static char *jstr_dup(json_t *v, const char *k)
{
	const char *s = json_string_value(json_object_get(v, k));
	return s ? strdup(s) : nullptr;
}

static void route_text(const mh_probe_route *r, mh_buf *o)
{
	char agent[64];
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	mh_buf_putf(o, "%s ", r->public_ ? "true" : "false");
	hex_or_dash(r->host, o);
	mh_buf_putf(o, " %u %s ", r->port, r->tls ? "true" : "false");
	hex_or_dash(r->user, o);
	mh_buf_putc(o, ' ');
	hex_or_dash(r->password, o);
	mh_buf_putc(o, ' ');
	hex_or_dash(agent, o);
	mh_buf_putc(o, ' ');
	mh_buf l;
	mh_buf_init(&l, 0);
	mh_probe_route_label(r, &l);
	hex(l.data, l.len, o);
	mh_buf_free(&l);
}

static void chemin(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 1 ? json_arg(a[0]) : nullptr;
	if (!v) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	mh_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.caster_host = jstr_dup(v, "caster_host");
	if (!cfg.caster_host)
		cfg.caster_host = strdup("");
	json_t *cp = json_object_get(v, "caster_port");
	cfg.caster_port = cp ? (uint16_t)json_integer_value(cp) : 2101;
	cfg.public_url = jstr_dup(v, "public_url");
	cfg.public_caster_host = jstr_dup(v, "public_caster_host");
	json_t *pp = json_object_get(v, "public_caster_port");
	if (json_is_integer(pp)) {
		cfg.has_public_caster_port = true;
		cfg.public_caster_port = (uint16_t)json_integer_value(pp);
	}
	mh_probe_settings s;
	char err[512];
	if (settings_of(json_object_get(v, "env"), &s, err, sizeof err) != 0) {
		mh_buf_puts(o, "erreur ");
		hex(err, strlen(err), o);
	} else {
		char *ph = mh_probe_public_host(&cfg);
		hex_or_dash(ph, o);
		free(ph);
		mh_buf_puts(o, " | ");
		mh_probe_route r;
		if (mh_probe_route_make(&cfg, json_is_true(json_object_get(v, "via_public")), &s, &r) == 0) {
			route_text(&r, o);
			mh_probe_route_free(&r);
		}
		mh_probe_settings_free(&s);
	}
	free(cfg.caster_host);
	free(cfg.public_url);
	free(cfg.public_caster_host);
	json_decref(v);
}

static void gga_cmd(char **a, int na, mh_buf *o)
{
	if (na < 4) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	char g[256];
	if (mh_probe_gga(strtod(a[0], nullptr), strtod(a[1], nullptr), strtod(a[2], nullptr), strtoll(a[3], nullptr, 10),
			 g, sizeof g) != 0)
		mh_buf_puts(o, "commande illisible");
	else
		hex(g, strlen(g), o);
}

static void collecte(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 2 ? json_arg(a[0]) : nullptr;
	mh_probe_settings s;
	char err[512];
	if (!v || settings_of(v, &s, err, sizeof err) != 0) {
		json_decref(v);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	mh_probe_collector c;
	mh_probe_collector_init(&c, "NEAR");
	bool live = true, first = true;
	char *save = nullptr;
	for (char *e = strtok_r(a[1], ",", &save); e; e = strtok_r(nullptr, ",", &save)) {
		char *f[6] = {0};
		int nf = 0;
		char *s2 = nullptr;
		for (char *t = strtok_r(e, ":", &s2); t && nf < 6; t = strtok_r(nullptr, ":", &s2))
			f[nf++] = t;
		if (nf >= 4 && !strcmp(f[0], "p") && live) {
			mh_buf b;
			mh_buf_init(&b, 0);
			(void)unhex(f[3], strlen(f[3]), &b);
			mh_probe_collector_push(&c, (const uint8_t *)(b.data ? b.data : ""), b.len, (uint32_t)strtoul(f[1], nullptr, 10),
						strtoll(f[2], nullptr, 10));
			mh_buf_free(&b);
		} else if (!strcmp(f[0], "e") && live) {
			mh_buf_puts(o, first ? "" : ",");
			first = false;
			mh_buf_puts(o, mh_probe_collector_enough(&c, &s) ? "1" : "0");
		} else if (nf >= 5 && !strcmp(f[0], "f") && live) {
			char *er = nullptr;
			if (strcmp(f[4], "-")) {
				mh_buf b;
				mh_buf_init(&b, 0);
				(void)unhex(f[4], strlen(f[4]), &b);
				mh_buf_putc(&b, 0);
				er = mh_buf_steal(&b, nullptr);
				mh_buf_free(&b);
			}
			mh_probe_measurement m;
			mh_buf_puts(o, first ? "" : ",");
			first = false;
			if (mh_probe_collector_finish(&c, (uint32_t)strtoul(f[1], nullptr, 10), (uint32_t)strtoul(f[2], nullptr, 10),
						      strtoll(f[3], nullptr, 10), er, &m) == 0) {
				mh_buf j;
				mh_buf_init(&j, 0);
				mh_probe_measurement_json(&m, &j);
				hex(j.data, j.len, o);
				mh_buf_free(&j);
				mh_probe_measurement_free(&m);
			} else
				mh_buf_puts(o, "mémoire");
			free(er);
			live = false;
		}
	}
	mh_probe_collector_free(&c);
	mh_probe_settings_free(&s);
	json_decref(v);
}

static bool measurement_of(json_t *v, mh_probe_measurement *m)
{
	*m = (mh_probe_measurement){0};
	if (!json_is_object(v))
		return false;
	json_t *x;
	if (json_is_integer(x = json_object_get(v, "connect_ms"))) {
		m->has_connect = true;
		m->connect_ms = (uint32_t)json_integer_value(x);
	}
	if (json_is_integer(x = json_object_get(v, "first_frame_ms"))) {
		m->has_first_frame = true;
		m->first_frame_ms = (uint32_t)json_integer_value(x);
	}
	m->frames = (uint32_t)json_integer_value(json_object_get(v, "frames"));
	m->bytes = (uint64_t)json_integer_value(json_object_get(v, "bytes"));
	m->crc_errors = (uint32_t)json_integer_value(json_object_get(v, "crc_errors"));
	m->epochs = (uint32_t)json_integer_value(json_object_get(v, "epochs"));
	json_t *la = json_object_get(v, "latency_ms_avg"), *lm = json_object_get(v, "latency_ms_max");
	if (json_is_number(la) && json_is_number(lm)) {
		m->has_latency = true;
		m->latency_ms_avg = json_number_value(la);
		m->latency_ms_max = json_number_value(lm);
	}
	const char *k;
	json_object_foreach(json_object_get(v, "sats"), k, x)
	{
		if (m->nsats < MH_QC_CONST) {
			snprintf(m->sats[m->nsats].code, sizeof m->sats[0].code, "%s", k);
			m->sats[m->nsats++].n = (uint32_t)json_integer_value(x);
		}
	}
	m->has_1005 = json_is_true(json_object_get(v, "has_1005"));
	if (json_is_integer(x = json_object_get(v, "station_id"))) {
		m->has_station_id = true;
		m->station_id = (int32_t)json_integer_value(x);
	}
	m->duration_ms = (uint32_t)json_integer_value(json_object_get(v, "duration_ms"));
	const char *e = json_string_value(json_object_get(v, "error"));
	m->error = e ? strdup(e) : nullptr;
	return true;
}

static void classe(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 1 ? json_arg(a[0]) : nullptr;
	mh_probe_settings s;
	char err[512];
	mh_probe_measurement m;
	if (!v || !measurement_of(json_object_get(v, "m"), &m)) {
		json_decref(v);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	if (settings_of(json_object_get(v, "env"), &s, err, sizeof err) == 0) {
		mh_probe_verdict vd;
		if (mh_probe_classify(&m, &s, &vd) == 0) {
			mh_buf j;
			mh_buf_init(&j, 0);
			mh_probe_verdict_json(&vd, &j);
			hex(j.data, j.len, o);
			mh_buf_free(&j);
			mh_probe_verdict_free(&vd);
		}
		mh_probe_settings_free(&s);
	} else
		mh_buf_puts(o, "commande illisible");
	mh_probe_measurement_free(&m);
	json_decref(v);
}

static bool etat(char c, mh_probe_state *s)
{
	*s = c == 'o' ? MH_PROBE_OK : c == 'g' ? MH_PROBE_DEGRADED : MH_PROBE_DOWN;
	return c == 'o' || c == 'g' || c == 'd';
}

static void hyst(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 3 ? json_arg(a[0]) : nullptr;
	mh_probe_settings s;
	char err[512];
	if (!v || settings_of(v, &s, err, sizeof err) != 0) {
		json_decref(v);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	mh_probe_hysteresis h;
	mh_probe_hysteresis_resumed(&h, !strcmp(a[1], "1"));
	for (const char *p = a[2]; *p; p++) {
		mh_probe_state st;
		if (!etat(*p, &st))
			break;
		mh_probe_action ac = mh_probe_hysteresis_observe(&h, st, &s);
		if (p != a[2])
			mh_buf_putc(o, ',');
		if (ac.kind == MH_PROBE_NONE)
			mh_buf_puts(o, "n");
		else if (ac.kind == MH_PROBE_RAISE)
			mh_buf_putf(o, "r%s", mh_probe_state_str(ac.level));
		else
			mh_buf_puts(o, ac.kind == MH_PROBE_ESCALATE ? "e" : "s");
	}
	mh_probe_settings_free(&s);
	json_decref(v);
}

static bool route_of(json_t *v, mh_probe_route *r)
{
	*r = (mh_probe_route){0};
	const char *h = json_string_value(json_object_get(v, "host"));
	if (!h)
		return false;
	r->host = strdup(h);
	r->port = (uint16_t)json_integer_value(json_object_get(v, "port"));
	r->tls = json_is_true(json_object_get(v, "tls"));
	r->public_ = json_is_true(json_object_get(v, "public"));
	const char *pw = json_string_value(json_object_get(v, "password"));
	if (pw) {
		const char *u = json_string_value(json_object_get(v, "user"));
		r->user = strdup(u ? u : "");
		r->password = strdup(pw);
	}
	return r->host != nullptr;
}

static void alerte(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 1 ? json_arg(a[0]) : nullptr;
	mh_probe_route r;
	mh_probe_state st;
	const char *ss = json_string_value(json_object_get(v, "state"));
	if (!v || !ss || !etat(ss[0], &st) || !route_of(json_object_get(v, "route"), &r)) {
		json_decref(v);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	json_t *rs = json_object_get(v, "reasons");
	mh_probe_verdict vd = {.state = st, .nreasons = json_array_size(rs)};
	vd.reasons = calloc(vd.nreasons ? vd.nreasons : 1, sizeof *vd.reasons);
	for (size_t i = 0; vd.reasons && i < vd.nreasons; i++)
		vd.reasons[i] = (char *)(uintptr_t)json_string_value(json_array_get(rs, i));
	mh_buf k, m;
	mh_buf_init(&k, 0);
	mh_buf_init(&m, 0);
	mh_probe_alert_key(json_string_value(json_object_get(v, "name")), &k);
	mh_probe_alert_message(st, json_string_value(json_object_get(v, "mountpoint")), &vd, &r,
			       json_is_true(json_object_get(v, "via_public")), &m);
	hex(k.data, k.len, o);
	mh_buf_putc(o, ' ');
	hex(m.data, m.len, o);
	mh_buf_free(&k);
	mh_buf_free(&m);
	free(vd.reasons);
	mh_probe_route_free(&r);
	json_decref(v);
}

static void mesure(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 1 ? json_arg(a[0]) : nullptr;
	mh_probe_route r;
	mh_probe_settings s;
	char err[512];
	if (!v || !route_of(json_object_get(v, "route"), &r)) {
		json_decref(v);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	if (settings_of(json_object_get(v, "env"), &s, err, sizeof err) == 0) {
		mh_probe_measurement m;
		mh_probe_measure(&r, json_string_value(json_object_get(v, "mountpoint")),
				 json_string_value(json_object_get(v, "gga")), &s,
				 json_string_value(json_object_get(v, "ca_file")), &m);
		mh_buf j;
		mh_buf_init(&j, 0);
		mh_probe_measurement_json(&m, &j);
		hex(j.data, j.len, o);
		mh_buf_free(&j);
		mh_probe_measurement_free(&m);
		mh_probe_settings_free(&s);
	} else
		mh_buf_puts(o, "commande illisible");
	mh_probe_route_free(&r);
	json_decref(v);
}

static void vbs_cmd(char **a, int na, mh_buf *o)
{
	json_t *v = na >= 1 ? json_arg(a[0]) : nullptr;
	if (!v) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	static mh_qc_analyzer an;
	mh_qc_init(&an, "VBS", nullptr);
	size_t i;
	json_t *e;
	json_array_foreach(json_object_get(v, "chunks"), i, e)
	{
		mh_buf b;
		mh_buf_init(&b, 0);
		const char *h = json_string_value(json_array_get(e, 1));
		if (h)
			(void)unhex(h, strlen(h), &b);
		(void)mh_qc_push(&an, (const uint8_t *)(b.data ? b.data : ""), b.len,
				 (int64_t)json_integer_value(json_array_get(e, 0)));
		mh_buf_free(&b);
	}
	mh_qc_window w;
	if (mh_qc_close_window(&an, 10, (int64_t)json_integer_value(json_object_get(v, "now")), &w) != 0) {
		mh_qc_free(&an);
		json_decref(v);
		mh_buf_puts(o, "mémoire");
		return;
	}
	json_t *bj = json_object_get(v, "bases");
	size_t nb = json_array_size(bj);
	mh_vbs_known_base *bases = calloc(nb ? nb : 1, sizeof *bases);
	json_array_foreach(bj, i, e)
	{
		bases[i] = (mh_vbs_known_base){json_string_value(json_array_get(e, 0)),
					      json_number_value(json_array_get(e, 1)),
					      json_number_value(json_array_get(e, 2)),
					      json_number_value(json_array_get(e, 3))};
	}
	mh_vbs_probe_assessment as;
	mh_vbs_probe_assess(&w, json_number_value(json_object_get(v, "lat")), json_number_value(json_object_get(v, "lon")),
			    bases, nb, &as);
	const char *probe = json_string_value(json_object_get(v, "probe"));
	mh_buf_puts(o, as.kind ? as.kind : "-");
	mh_buf_putc(o, ' ');
	hex_or_dash(as.served_by, o);
	if (as.has_station_id)
		mh_buf_putf(o, " %d ", as.station_id);
	else
		mh_buf_puts(o, " - ");
	if (as.has_pos) {
		mh_json_put_f64(as.pos_lat, o);
		mh_buf_putc(o, '/');
		mh_json_put_f64(as.pos_lon, o);
		mh_buf_putc(o, ' ');
		mh_json_put_f64(as.pos_dist_km, o);
	} else
		mh_buf_puts(o, "- -");
	mh_buf j;
	mh_buf_init(&j, 0);
	mh_buf_putc(o, ' ');
	if (mh_vbs_probe_detail_json(&w, &j) == 0)
		hex(j.data, j.len, o);
	mh_buf_reset(&j);
	mh_buf_putc(o, ' ');
	if (mh_vbs_probe_event_json(probe, &w, &as, &j) == 0)
		hex(j.data, j.len, o);
	mh_buf_reset(&j);
	mh_buf_putc(o, ' ');
	mh_vbs_probe_silent_key(probe, &j);
	hex(j.data, j.len, o);
	mh_buf_reset(&j);
	mh_buf_putc(o, ' ');
	mh_vbs_probe_silent_message(probe, json_string_value(json_object_get(v, "vbs_mountpoint")), &j);
	hex(j.data, j.len, o);
	mh_buf_free(&j);
	double pos[3] = {json_number_value(json_object_get(v, "nx")), json_number_value(json_object_get(v, "ny")),
			 json_number_value(json_object_get(v, "nz"))};
	double km = 0;
	ptrdiff_t k = mh_vbs_nearest_known_base(pos, bases, nb, &km);
	mh_buf_putc(o, ' ');
	if (k >= 0) {
		hex(bases[k].mountpoint, strlen(bases[k].mountpoint), o);
		mh_buf_putc(o, '/');
		mh_json_put_f64(km, o);
	} else
		mh_buf_putc(o, '-');
	free(bases);
	mh_qc_window_free(&w);
	mh_qc_free(&an);
	json_decref(v);
}

int main(void)
{
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		if (line[n - 1] == '\n')
			line[--n] = 0;
		char *a[8];
		int na = 0;
		char *save = nullptr;
		for (char *p = strtok_r(line, " ", &save); p && na < 8; p = strtok_r(nullptr, " ", &save))
			a[na++] = p;
		mh_buf o;
		mh_buf_init(&o, 0);
		if (na >= 1 && !strcmp(a[0], "flux"))
			flux(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "banc"))
			banc(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "ciel"))
			ciel(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "doublons"))
			doublons(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "eph"))
			eph(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "arch"))
			arch(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "purge"))
			purge(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "compresse"))
			compresse(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "reglages"))
			reglages(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "chemin"))
			chemin(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "gga"))
			gga_cmd(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "collecte"))
			collecte(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "classe"))
			classe(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "hyst"))
			hyst(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "alerte"))
			alerte(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "mesure"))
			mesure(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "vbs"))
			vbs_cmd(a + 1, na - 1, &o);
		else
			mh_buf_puts(&o, "commande illisible");
		printf("%.*s\n", (int)o.len, o.data ? o.data : "");
		fflush(stdout);
		mh_buf_free(&o);
	}
	free(line);
	mh_buf_free(&avert_buf);
	return 0;
}
