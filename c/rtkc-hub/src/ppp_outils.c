/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Commandes outils de `gnss-ppp` (port de crates/hub/src/bin/gnss_ppp.rs) : `convert` (RTCM vers
 * RINEX 3), `record` (enregistrement brut d'un point de montage) et `ppk` (ligne de base depuis
 * deux enregistrements RTCM ou deux fichiers RINEX 3, avec le chemin RINEX de
 * crates/hub/src/ppk.rs : read_rinex_pair, window, rinex_setup). Mêmes options, mêmes messages,
 * mêmes fichiers que le Rust.
 */
#include "ppp_outils.h"
#include "disque_reserve.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <jansson.h>

#include "json.h"
#include "ntrip.h"
#include "ppk.h"
#include "ppk_date.h"
#include "ppp_cli.h"
#include "ppp_post.h"
#include "text.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_stream.h"
#include "gnss_engine/ge_time.h"

#include "mh_common.h"

#ifndef MH_VERSION
#define MH_VERSION "0.1.0"
#endif

static double now_unix_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	int64_t ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	return (double)ms / 1000.0;
}

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ époques */

typedef struct {
	ge_epoch_obs *v;
	size_t n, cap;
} epochs;

static void epochs_free(epochs *e)
{
	for (size_t i = 0; i < e->n; i++)
		ge_epoch_obs_free(&e->v[i]);
	free(e->v);
	*e = (epochs){0};
}

static int keep(void *ctx, ge_epoch_obs *x, const ge_feeder *fd)
{
	(void)fd;
	epochs *e = ctx;
	if (e->n == e->cap) {
		size_t c = e->cap ? e->cap * 2 : 256;
		ge_epoch_obs *p = realloc(e->v, c * sizeof *p);
		if (!p)
			return -1;
		e->v = p;
		e->cap = c;
	}
	e->v[e->n++] = *x;
	return 1;
}

/* ------------------------------------------------------------------ convert */

/* convert_obs_types : code, phase et C/N0 (s'il est donné) de tous les signaux vus, triés. */
typedef struct {
	gc_constellation sys;
	char **t;
	size_t n, cap;
} sys_types;

static int types_add(sys_types **v, size_t *nv, gc_constellation sys, const char *name)
{
	sys_types *st = nullptr;
	for (size_t i = 0; i < *nv; i++)
		if ((*v)[i].sys == sys)
			st = &(*v)[i];
	if (!st) {
		sys_types *p = realloc(*v, (*nv + 1) * sizeof *p);
		if (!p)
			return -1;
		*v = p;
		st = &p[(*nv)++];
		*st = (sys_types){.sys = sys};
	}
	for (size_t i = 0; i < st->n; i++)
		if (!strcmp(st->t[i], name))
			return 0;
	if (st->n == st->cap) {
		size_t c = st->cap ? st->cap * 2 : 16;
		char **p = realloc(st->t, c * sizeof *p);
		if (!p)
			return -1;
		st->t = p;
		st->cap = c;
	}
	st->t[st->n] = strdup(name);
	if (!st->t[st->n])
		return -1;
	st->n++;
	return 0;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void types_free(sys_types *v, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		for (size_t k = 0; k < v[i].n; k++)
			free(v[i].t[k]);
		free(v[i].t);
	}
	free(v);
}

static int convert_obs_types(const epochs *eps, ge_rinex_obs_header *h)
{
	sys_types *v = nullptr;
	size_t nv = 0;
	int rc = 0;
	for (size_t i = 0; i < eps->n && rc == 0; i++) {
		const ge_epoch_obs *e = &eps->v[i];
		for (size_t s = 0; s < e->n_sats && rc == 0; s++) {
			const ge_sat_obs *so = &e->sats[s];
			/* `types.entry(sys).or_default()` : le système existe même sans signal */
			if (types_add(&v, &nv, so->sat.sys, "") != 0) {
				rc = -1;
				break;
			}
			for (size_t g = 0; g < so->n_signals && rc == 0; g++) {
				const ge_obs_signal *sg = &so->signals[g];
				char sig[16];
				size_t sl = gc_signal_format(sg->sig, sig, sizeof sig);
				if (sl >= sizeof sig)
					sl = sizeof sig - 1;
				sig[sl] = '\0';
				const char ks[3] = {'C', 'L', 'S'};
				bool present[3] = {true, true, sg->has_cnr};
				for (int k = 0; k < 3; k++) {
					if (!present[k])
						continue;
					char name[20];
					snprintf(name, sizeof name, "%c%s", ks[k], sig);
					if (types_add(&v, &nv, so->sat.sys, name) != 0) {
						rc = -1;
						break;
					}
				}
			}
		}
	}
	for (size_t i = 0; i < nv && rc == 0; i++) {
		/* la marque "" d'existence n'est pas un type */
		size_t w = 0;
		for (size_t k = 0; k < v[i].n; k++) {
			if (!v[i].t[k][0]) {
				free(v[i].t[k]);
				continue;
			}
			v[i].t[w++] = v[i].t[k];
		}
		v[i].n = w;
		if (w)
			qsort(v[i].t, w, sizeof *v[i].t, cmp_str);
		if (ge_rinex_obs_header_add_sys(h, v[i].sys) != GC_OK) {
			rc = -1;
			break;
		}
		for (size_t k = 0; k < w; k++)
			if (ge_rinex_obs_header_add_type(h, v[i].sys, v[i].t[k], strlen(v[i].t[k])) != GC_OK) {
				rc = -1;
				break;
			}
	}
	types_free(v, nv);
	return rc;
}

/* `chars().take(4)` d'un texte UTF-8 valide. */
static size_t take_chars(const char *s, size_t n)
{
	size_t i = 0, k = 0;
	while (i < strlen(s) && k < n) {
		unsigned char c = (unsigned char)s[i];
		i += c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		k++;
	}
	return i > strlen(s) ? strlen(s) : i;
}

static int set_str(ge_string *d, const char *s, size_t n)
{
	char *p = malloc(n + 1);
	if (!p)
		return -1;
	memcpy(p, s, n);
	p[n] = '\0';
	free(d->s);
	d->s = n ? p : (free(p), nullptr);
	d->len = n;
	return 0;
}

/* Date d'un enregistrement donnée par l'utilisateur : AAAA-MM-JJ (midi UTC), ou secondes Unix comme ailleurs. */
static int date_near(const char *v, ge_epoch *out, char *err, size_t el)
{
	double t;
	bool forme;
	if (mh_date_jour(v, out, &forme))
		return 0;
	if (forme) {
		snprintf(err, el, "--near : date « %s » impossible", v);
		return -1;
	}
	if (!v || mh_cli_f64(v, &t, err, el) != 0 || !isfinite(t)) {
		snprintf(err, el, "--near : une date AAAA-MM-JJ ou des secondes Unix sont attendues");
		return -1;
	}
	*out = ge_epoch_from_unix_utc(t, nullptr);
	return 0;
}

/* Un flux RTCM ne porte pas sa semaine : sans date donnée, c'est la plus proche d'aujourd'hui. Le dire. */
static void semaine_supposee(ge_epoch t)
{
	char date[40];
	mh_ppp_utc_string(t, date);
	fprintf(stderr,
		"attention : sans --near, la semaine est la plus proche d'aujourd'hui ; premières mesures datées du %.10s. "
		"Pour un enregistrement de plus de trois jours, donner sa date : --near AAAA-MM-JJ\n",
		date);
}

int mh_ppp_convert(int argc, char **a, char *err, size_t el)
{
	ge_epoch near = {0};
	bool has_near = false;
	const char *rtcm = nullptr, *obs_out = nullptr, *nav_out = nullptr, *marker = "RTCM";
	for (int i = 0; i < argc; i += 2) {
		const char *v = i + 1 < argc ? a[i + 1] : nullptr;
		if (!strcmp(a[i], "--rtcm"))
			rtcm = v;
		else if (!strcmp(a[i], "--obs"))
			obs_out = v;
		else if (!strcmp(a[i], "--nav"))
			nav_out = v;
		else if (!strcmp(a[i], "--marker"))
			marker = v ? v : "";
		else if (!strcmp(a[i], "--near")) {
			if (date_near(v, &near, err, el) != 0)
				return -1;
			has_near = true;
		} else {
			snprintf(err, el, "option inconnue : %s", a[i]);
			return -1;
		}
	}
	if (!rtcm) {
		snprintf(err, el, "--rtcm requis");
		return -1;
	}
	epochs eps = {0};
	ge_feeder fd;
	if (mh_ppp_read_rtcm(rtcm, has_near, near, keep, &eps, &fd, err, el) != 0) {
		epochs_free(&eps);
		return -1;
	}
	int rc = -1;
	ge_rinex_obs_header h;
	memset(&h, 0, sizeof h);
	ge_string text = {0};
	if (eps.n == 0) {
		snprintf(err, el, "aucune époque d'observation dans %s", rtcm);
		goto out;
	}
	if (!has_near)
		semaine_supposee(eps.v[0].t);
	if (obs_out) {
		h.version = 3.04;
		if (set_str(&h.marker, marker, take_chars(marker, 4)) != 0 || set_str(&h.receiver_type, "RTCM", 4) != 0 ||
		    convert_obs_types(&eps, &h) != 0) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto out;
		}
		size_t total = 0;
		(void)ge_nav_store_sats(&fd.nav, nullptr, 0, &total);
		gc_sat *sats = malloc((total ? total : 1) * sizeof *sats);
		if (!sats) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto out;
		}
		size_t ns = ge_nav_store_sats(&fd.nav, sats, total, &total);
		for (size_t i = 0; i < ns; i++) {
			int8_t k;
			if (ge_nav_store_glo_channel(&fd.nav, sats[i], &k) == GC_OK &&
			    ge_rinex_obs_header_set_glo(&h, sats[i], k) != GC_OK) {
				free(sats);
				mh_cli_ioerr(ENOMEM, err, el);
				goto out;
			}
		}
		free(sats);
		if (eps.n >= 2) {
			h.has_interval = true;
			h.interval = ge_epoch_diff(eps.v[1].t, eps.v[0].t);
		}
		if (ge_write_rinex_obs(&h, eps.v, eps.n, &text) != GC_OK) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto out;
		}
		if (mh_cli_write(obs_out, text.s ? text.s : "", text.len, err, el) != 0)
			goto out;
		fprintf(stderr, "%zu époques écrites dans %s\n", eps.n, obs_out);
		ge_string_free(&text);
	}
	if (nav_out) {
		if (ge_write_rinex_nav(&fd.nav, &text) != GC_OK) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto out;
		}
		if (mh_cli_write(nav_out, text.s ? text.s : "", text.len, err, el) != 0)
			goto out;
		fprintf(stderr, "%zu éphémérides écrites dans %s\n", ge_nav_store_len(&fd.nav), nav_out);
	}
	rc = 0;
out:
	ge_string_free(&text);
	ge_rinex_obs_header_free(&h);
	ge_feeder_free(&fd);
	epochs_free(&eps);
	return rc;
}

/* ------------------------------------------------------------------ record */

int mh_ppp_record(int argc, char **a, char *err, size_t el)
{
	if (argc < 5) {
		snprintf(err, el, "record <hôte> <port> <mountpoint> <minutes> <fichier> [utilisateur mot_de_passe]");
		return -1;
	}
	uint16_t port;
	double minutes;
	if (mh_cli_u16(a[1], &port, err, el) != 0 || mh_cli_f64(a[3], &minutes, err, el) != 0)
		return -1;
	const char *mp = a[2], *path = a[4];
	mh_ntrip_ep ep = {.host = a[0], .port = port, .agent = "NTRIP RtkcHub/" MH_VERSION};
	if (argc >= 7) {
		ep.user = a[5];
		ep.password = a[6];
	}
	mh_ntrip *c = mh_ntrip_connect(&ep, mp, err, el);
	if (!c)
		return -1;
	mh_garde_disque garde = {0};
	FILE *f = mh_garde_disque_ouverte(&garde, -1, path, mono_ms()) ? fopen(path, "wb") : nullptr;
	if (!f) {
		if (garde.suspendu)
			snprintf(err, el, "%s", MH_RESERVE_TEXTE);
		else
			mh_cli_ioerr(errno, err, el);
		mh_ntrip_close(c);
		return -1;
	}
	int rc = -1;
	uint8_t *buf = malloc(16 * 1024);
	gc_framer framer;
	gc_framer_init(&framer);
	if (!buf) {
		mh_cli_ioerr(ENOMEM, err, el);
		goto out;
	}
	/* Duration::from_secs_f64(minutes × 60) : panique du Rust hors de [0, 2⁶⁴ s[ */
	double secs = minutes * 60.0;
	if (!(secs >= 0.0) || secs >= 18446744073709551616.0) {
		fflush(stdout);
		fprintf(stderr, "thread 'main' panicked: %s\n",
			!isnan(secs) && secs < 0 ? "cannot convert float seconds to Duration: value is negative"
						 : "cannot convert float seconds to Duration: value is either too big or NaN");
		fclose(f);
		f = nullptr;
		mh_ntrip_close(c);
		free(buf);
		gc_framer_free(&framer);
		exit(101);
	}
	int64_t start = mono_ms();
	int64_t deadline = secs > 9.0e15 ? INT64_MAX : start + (int64_t)ceil(secs * 1000.0);
	uint64_t bytes = 0, frames = 0;
	{
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_f64_display(minutes, &m);
		fprintf(stderr, "enregistrement de %s pendant %s min dans %s\n", mp, m.data ? m.data : "", path);
		mh_buf_free(&m);
	}
	while (mono_ms() < deadline) {
		int64_t left = deadline - mono_ms();
		int64_t wait = left < 60000 ? left : 60000;
		size_t n = 0;
		int r = mh_ntrip_read(c, buf, 16 * 1024, mono_ms() + wait, &n, err, el);
		if (r == 0) {
			snprintf(err, el, "fin de flux après %" PRIu64 " octets", bytes);
			goto out;
		}
		if (r < 0)
			goto out;
		if (r == 2)
			continue;
		if (!mh_garde_disque_ouverte(&garde, fileno(f), path, mono_ms())) {
			snprintf(err, el, "%s : arrêt après %" PRIu64 " octets, le fichier est gardé", MH_RESERVE_TEXTE, bytes);
			goto out;
		}
		if (fwrite(buf, 1, n, f) != n) {
			mh_cli_ioerr(errno, err, el);
			goto out;
		}
		bytes += n;
		if (gc_framer_push(&framer, buf, n) != GC_OK) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto out;
		}
		gc_frame fr;
		while (gc_framer_next_frame(&framer, &fr) == GC_OK)
			frames++;
	}
	if (fflush(f) != 0) {
		mh_cli_ioerr(errno, err, el);
		goto out;
	}
	fprintf(stderr, "%" PRIu64 " octets, %" PRIu64 " trames RTCM\n", bytes, frames);
	rc = 0;
out:
	if (f)
		fclose(f);
	gc_framer_free(&framer);
	free(buf);
	mh_ntrip_close(c);
	return rc;
}

/* ------------------------------------------------------------------ ppk */

typedef struct {
	const char *base, *rover, *base_obs, *rover_obs, *atx, *systems, *csv, *json;
	const char **nav;
	size_t n_nav;
	bool has_base_pos, has_near, has_q, has_elev, has_start, has_end;
	double base_pos[3], near, q, elev, start, end;
} ppk_args;

static int parse_ppk_args(int argc, char **a, ppk_args *p, char *err, size_t el)
{
	memset(p, 0, sizeof *p);
	p->nav = calloc((size_t)argc + 1, sizeof *p->nav);
	if (!p->nav) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	for (int i = 0; i < argc; i += 2) {
		const char *o = a[i];
		static const char *const known[] = {"--base", "--rover", "--base-obs", "--rover-obs", "--nav",
						     "--atx",  "--base-pos", "--near", "--q", "--systems",
						     "--elev", "--start", "--end", "--csv", "--json"};
		bool k = false;
		for (size_t j = 0; j < sizeof known / sizeof *known; j++)
			if (!strcmp(o, known[j]))
				k = true;
		if (!k) {
			snprintf(err, el, "option inconnue : %s", o);
			return -1;
		}
		if (i + 1 >= argc) {
			snprintf(err, el, "valeur manquante après %s", o);
			return -1;
		}
		const char *v = a[i + 1];
		if (!strcmp(o, "--base"))
			p->base = v;
		else if (!strcmp(o, "--rover"))
			p->rover = v;
		else if (!strcmp(o, "--base-obs"))
			p->base_obs = v;
		else if (!strcmp(o, "--rover-obs"))
			p->rover_obs = v;
		else if (!strcmp(o, "--nav"))
			p->nav[p->n_nav++] = v;
		else if (!strcmp(o, "--atx"))
			p->atx = v;
		else if (!strcmp(o, "--base-pos")) {
			char e2[MH_CLI_ERR];
			if (mh_cli_xyz(v, p->base_pos, e2, sizeof e2) != 0) {
				snprintf(err, el, "--base-pos x,y,z");
				return -1;
			}
			p->has_base_pos = true;
		} else if (!strcmp(o, "--near")) {
			if (mh_cli_f64(v, &p->near, err, el) != 0)
				return -1;
			p->has_near = true;
		} else if (!strcmp(o, "--q")) {
			if (mh_cli_f64(v, &p->q, err, el) != 0)
				return -1;
			p->has_q = true;
		} else if (!strcmp(o, "--systems"))
			p->systems = v;
		else if (!strcmp(o, "--elev")) {
			if (mh_cli_f64(v, &p->elev, err, el) != 0)
				return -1;
			p->has_elev = true;
		} else if (!strcmp(o, "--start")) {
			if (mh_cli_f64(v, &p->start, err, el) != 0)
				return -1;
			p->has_start = true;
		} else if (!strcmp(o, "--end")) {
			if (mh_cli_f64(v, &p->end, err, el) != 0)
				return -1;
			p->has_end = true;
		} else if (!strcmp(o, "--csv"))
			p->csv = v;
		else
			p->json = v;
	}
	bool rtcm = p->base || p->rover, rinex = p->base_obs || p->rover_obs;
	if (rtcm && rinex) {
		snprintf(err, el, "--base/--rover (RTCM) ou --base-obs/--rover-obs (RINEX), pas les deux");
		return -1;
	}
	if (rinex) {
		if (!p->base_obs || !p->rover_obs) {
			snprintf(err, el, "--base-obs et --rover-obs vont ensemble");
			return -1;
		}
		if (!p->n_nav) {
			snprintf(err, el, "--nav requis avec des fichiers RINEX (éphémérides radiodiffusées)");
			return -1;
		}
	} else {
		if (!p->base) {
			snprintf(err, el, "--base requis");
			return -1;
		}
		if (!p->rover) {
			snprintf(err, el, "--rover requis");
			return -1;
		}
		if (p->n_nav || p->atx || p->systems || p->has_elev || p->has_start || p->has_end) {
			snprintf(err, el,
				 "--nav, --atx, --systems, --elev, --start et --end ne valent qu'avec --base-obs/--rover-obs");
			return -1;
		}
	}
	return 0;
}

/* Position 1005/1006 de la dernière trame qui en porte une (Decoded::position). */
static bool rtcm_position(const uint8_t *b, size_t n, double out[3])
{
	gc_framer fr;
	gc_framer_init(&fr);
	bool has = false;
	if (gc_framer_push(&fr, b, n) == GC_OK) {
		gc_frame f;
		while (gc_framer_next_frame(&fr, &f) == GC_OK) {
			uint16_t t = gc_frame_msg_type(f.raw, f.len);
			if (t != 1005 && t != 1006)
				continue;
			size_t off, pl;
			gc_frame_payload(f.raw, f.len, &off, &pl);
			gc_station_position p;
			if (gc_decode_1005(f.raw + off, pl, &p) == GC_OK) {
				out[0] = p.x;
				out[1] = p.y;
				out[2] = p.z;
				has = true;
			}
		}
	}
	gc_framer_free(&fr);
	return has;
}

/* Paire RINEX (ppk::read_rinex_pair). */
typedef struct {
	ge_rinex_obs base, rover;
	ge_nav_store nav;
} rinex_pair;

static int read_obs(const char *f, ge_rinex_obs *out, char *err, size_t el)
{
	mh_buf t;
	mh_buf_init(&t, SIZE_MAX / 2);
	if (mh_cli_read_lossy(f, &t, err, el) != 0) {
		mh_buf_free(&t);
		return -1;
	}
	ge_string e = {0};
	int pr = ge_parse_rinex_obs(t.data ? t.data : "", t.len, out, &e);
	mh_buf_free(&t);
	if (pr != GC_OK) {
		if (pr == GC_ERR_DOMAIN)
			snprintf(err, el, "%s : %s", f, e.s ? e.s : "");
		else
			mh_cli_ioerr(ENOMEM, err, el);
		ge_string_free(&e);
		return -1;
	}
	ge_string_free(&e);
	return 0;
}

static int read_rinex_pair(const ppk_args *p, rinex_pair *rp, char *err, size_t el)
{
	if (read_obs(p->base_obs, &rp->base, err, el) != 0 || read_obs(p->rover_obs, &rp->rover, err, el) != 0)
		return -1;
	for (size_t i = 0; i < p->n_nav; i++) {
		mh_buf t;
		mh_buf_init(&t, SIZE_MAX / 2);
		if (mh_cli_read_lossy(p->nav[i], &t, err, el) != 0) {
			mh_buf_free(&t);
			return -1;
		}
		ge_string e = {0};
		size_t added;
		int pr = ge_parse_rinex_nav(t.data ? t.data : "", t.len, &rp->nav, &added, &e);
		mh_buf_free(&t);
		if (pr != GC_OK) {
			if (pr == GC_ERR_DOMAIN)
				snprintf(err, el, "%s : %s", p->nav[i], e.s ? e.s : "");
			else
				mh_cli_ioerr(ENOMEM, err, el);
			ge_string_free(&e);
			return -1;
		}
		ge_string_free(&e);
	}
	return 0;
}

/* ppk::window : seconde GPS dans [start, end] (bornes absentes : pas de filtre). */
static void window(ge_rinex_obs *r, bool hs, double s, bool he, double e)
{
	size_t w = 0;
	for (size_t i = 0; i < r->n_epochs; i++) {
		int64_t wk;
		double tow;
		ge_epoch_to_gps(r->epochs[i].t, &wk, &tow);
		double g = (double)wk * 604800.0 + tow;
		if ((!hs || g >= s) && (!he || g <= e))
			r->epochs[w++] = r->epochs[i];
		else
			ge_epoch_obs_free(&r->epochs[i]);
	}
	r->n_epochs = w;
}

/* `trim()` (Unicode) d'un ge_string. */
static json_t *jtrim(const ge_string *s)
{
	size_t ts, tl;
	const char *p = s->s ? s->s : "";
	mh_trim_unicode(p, s->len, &ts, &tl);
	return json_stringn(p + ts, tl);
}

/* RinexStation (sérialisée). */
static json_t *rinex_station(const ge_rinex_obs_header *h, const ge_antenna_model *m, ge_antenna_match how)
{
	return json_pack("{s:o, s:o, s:o, s:o, s:b, s:o, s:o}", "marker", jtrim(&h->marker), "receiver",
			 jtrim(&h->receiver_type), "antenna", jtrim(&h->antenna_type), "antenna_delta_hen",
			 mh_cli_jv(h->antenna_delta_hen, 3), "antenna_in_antex", m != nullptr, "antenna_calibration",
			 m ? json_string(how == GE_ANTENNA_MATCH_NO_RADOME ? "no_radome" : "exact") : json_null(),
			 "antenna_model", m ? json_stringn(m->name.s ? m->name.s : "", m->name.len) : json_null());
}

static const ge_antenna_model *lookup(const ge_antex *atx, const ge_rinex_obs_header *h, ge_antenna_match *how)
{
	size_t ts, tl;
	const char *p = h->antenna_type.s ? h->antenna_type.s : "";
	mh_trim_unicode(p, h->antenna_type.len, &ts, &tl);
	if (!atx || tl == 0)
		return nullptr;
	return ge_antex_receiver_or_no_radome(atx, p + ts, tl, h->antenna_serial.s ? h->antenna_serial.s : "",
					      h->antenna_serial.len, how);
}

static int ppk_write(const ppk_args *p, const mh_ppk_epoch *ep, size_t nep, json_t *bilan, char *err, size_t el)
{
	if (p->csv) {
		mh_buf c;
		mh_buf_init(&c, 0);
		mh_ppk_csv(ep, nep, &c);
		if (mh_buf_failed(&c)) {
			mh_buf_free(&c);
			mh_cli_ioerr(ENOMEM, err, el);
			return -1;
		}
		int r = mh_cli_write(p->csv, c.data ? c.data : "", c.len, err, el);
		mh_buf_free(&c);
		if (r != 0)
			return -1;
	}
	if (p->json) {
		mh_buf t;
		mh_buf_init(&t, 0);
		if (mh_json_dump_pretty(bilan, &t) != 0 || mh_buf_failed(&t)) {
			mh_buf_free(&t);
			mh_cli_ioerr(ENOMEM, err, el);
			return -1;
		}
		int r = mh_cli_write(p->json, t.data ? t.data : "", t.len, err, el);
		mh_buf_free(&t);
		return r;
	}
	if (mh_cli_print_pretty(bilan) != 0) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	return 0;
}

static int read_file(const char *f, mh_buf *b, char *err, size_t el)
{
	mh_buf_init(b, SIZE_MAX / 2);
	return mh_cli_read(f, b, err, el);
}

int mh_ppp_ppk(int argc, char **a, char *err, size_t el)
{
	ppk_args p;
	int rc = -1;
	if (parse_ppk_args(argc, a, &p, err, el) != 0) {
		free(p.nav);
		return -1;
	}
	double q = p.has_q ? p.q : MH_PPK_DEFAULT_Q;
	mh_ppk_epoch *ep = nullptr;
	size_t nep = 0;
	mh_ppk_summary sum;
	memset(&sum, 0, sizeof sum);
	bool has_sum = false;
	json_t *bilan = nullptr, *setup = nullptr;
	char *signals = nullptr;
	if (p.base_obs && p.rover_obs) {
		rinex_pair rp;
		memset(&rp, 0, sizeof rp);
		ge_nav_store_new(&rp.nav);
		ge_antex atx;
		bool has_atx = false;
		gc_constellation sys[GE_PPP_MAX_SYS];
		size_t nsys = 0;
		if (read_rinex_pair(&p, &rp, err, el) != 0)
			goto rinex_out;
		window(&rp.base, p.has_start, p.start, p.has_end, p.end);
		window(&rp.rover, p.has_start, p.start, p.has_end, p.end);
		if (!rp.base.n_epochs || !rp.rover.n_epochs) {
			snprintf(err, el, "aucune époque dans la fenêtre (base : %zu, rover : %zu)", rp.base.n_epochs,
				 rp.rover.n_epochs);
			goto rinex_out;
		}
		double marker[3];
		if (p.has_base_pos)
			memcpy(marker, p.base_pos, sizeof marker);
		else if (rp.base.header.has_approx_xyz)
			memcpy(marker, rp.base.header.approx_xyz, sizeof marker);
		else {
			snprintf(err, el, "position de la base inconnue : --base-pos x,y,z");
			goto rinex_out;
		}
		if (p.atx) {
			mh_buf t;
			mh_buf_init(&t, SIZE_MAX / 2);
			if (mh_cli_read_lossy(p.atx, &t, err, el) != 0) {
				mh_buf_free(&t);
				goto rinex_out;
			}
			memset(&atx, 0, sizeof atx);
			int pr = ge_parse_antex(t.data ? t.data : "", t.len, &atx);
			mh_buf_free(&t);
			has_atx = true;
			if (pr != GC_OK) {
				mh_cli_ioerr(ENOMEM, err, el);
				goto rinex_out;
			}
		}
		if (p.systems && mh_ppp_parse_systems(p.systems, sys, GE_PPP_MAX_SYS, &nsys, err, el) != 0)
			goto rinex_out;
		/* rinex_setup */
		const ge_rinex_obs_header *hb = &rp.base.header, *hr = &rp.rover.header;
		ge_antenna_match how_b = GE_ANTENNA_MATCH_EXACT, how_r = GE_ANTENNA_MATCH_EXACT;
		const ge_antenna_model *mb = lookup(has_atx ? &atx : nullptr, hb, &how_b);
		const ge_antenna_model *mr = lookup(has_atx ? &atx : nullptr, hr, &how_r);
		bool applied = mb && mr;
		double enu_b[3] = {hb->antenna_delta_hen[1], hb->antenna_delta_hen[2], hb->antenna_delta_hen[0]};
		double enu_r[3] = {hr->antenna_delta_hen[1], hr->antenna_delta_hen[2], hr->antenna_delta_hen[0]};
		ge_geodetic g = ge_geodetic_from_ecef(marker);
		double d[3], base_arp[3];
		ge_geodetic_from_enu(&g, enu_b, d);
		ge_add(marker, d, base_arp);
		mh_ppk_options o = {.q = q,
				    .systems = p.systems ? sys : nullptr,
				    .n_systems = nsys,
				    .has_elevation_mask = p.has_elev,
				    .elevation_mask_deg = p.elev,
				    .base_antenna = applied ? mb : nullptr,
				    .rover_antenna = applied ? mr : nullptr};
		memcpy(o.rover_arp_offset_enu, enu_r, sizeof enu_r);
		const char *qui[2] = {"base", "rover"};
		const ge_antenna_model *ms[2] = {mb, mr};
		ge_antenna_match hows[2] = {how_b, how_r};
		const ge_rinex_obs_header *hs[2] = {hb, hr};
		for (int k = 0; k < 2; k++) {
			size_t ts, tl;
			const char *an = hs[k]->antenna_type.s ? hs[k]->antenna_type.s : "";
			mh_trim_unicode(an, hs[k]->antenna_type.len, &ts, &tl);
			if (has_atx && !ms[k])
				fprintf(stderr,
					"antenne du %s « %.*s » absente de l'ANTEX : aucune calibration appliquée, ni à la "
					"base ni au rover\n",
					qui[k], (int)tl, an + ts);
			if (ms[k] && hows[k] == GE_ANTENNA_MATCH_NO_RADOME) {
				char who[32];
				snprintf(who, sizeof who, "antenne du %s", qui[k]);
				mh_buf note;
				mh_buf_init(&note, 0);
				mh_ppp_no_radome_note(who, an + ts, tl, ms[k]->name.s ? ms[k]->name.s : "", ms[k]->name.len,
						      &note);
				fprintf(stderr, "%s\n", note.data ? note.data : "");
				mh_buf_free(&note);
			}
		}
		mh_ppk_decoded db = {.epochs = rp.base.epochs, .n = rp.base.n_epochs};
		mh_ppk_decoded dr = {.epochs = rp.rover.epochs, .n = rp.rover.n_epochs};
		if (mh_ppk_run(&db, &dr, &rp.nav, base_arp, &o, &ep, &nep, &sum, &signals) != 0) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto rinex_out;
		}
		has_sum = true;
		setup = json_pack("{s:o, s:o, s:o, s:b, s:o, s:b, s:s, s:s, s:o, s:f, s:s}", "base",
				  rinex_station(hb, mb, how_b), "rover", rinex_station(hr, mr, how_r), "base_arp",
				  mh_cli_jv(base_arp, 3), "antennas_applied", applied, "base_marker", mh_cli_jv(marker, 3),
				  "base_pos_given", p.has_base_pos, "signals", signals ? signals : "", "systems",
				  p.systems ? p.systems : "G,E", "elevation_mask_deg",
				  p.has_elev ? mh_cli_jf(p.elev) : json_null(), "q", q, "engine_version", MH_VERSION);
		if (!setup) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto rinex_out;
		}
		rc = 0;
	rinex_out:
		if (has_atx)
			ge_antex_free(&atx);
		ge_rinex_obs_free(&rp.base);
		ge_rinex_obs_free(&rp.rover);
		ge_nav_store_free(&rp.nav);
		if (rc != 0)
			goto out;
		rc = -1;
	} else {
		mh_buf bb, rb;
		if (read_file(p.base, &bb, err, el) != 0) {
			mh_buf_free(&bb);
			goto out;
		}
		if (read_file(p.rover, &rb, err, el) != 0) {
			mh_buf_free(&bb);
			mh_buf_free(&rb);
			goto out;
		}
		double near = p.has_near ? p.near : now_unix_s();
		mh_ppk_decoded b, r;
		int d1 = mh_ppk_decode((const uint8_t *)bb.data, bb.len, near, &b);
		int d2 = d1 == 0 ? mh_ppk_decode((const uint8_t *)rb.data, rb.len, near, &r) : -1;
		double pos[3];
		bool has_pos = p.has_base_pos;
		if (has_pos)
			memcpy(pos, p.base_pos, sizeof pos);
		else
			has_pos = rtcm_position((const uint8_t *)bb.data, bb.len, pos);
		mh_buf_free(&bb);
		mh_buf_free(&rb);
		if (d1 != 0 || d2 != 0) {
			if (d1 == 0)
				mh_ppk_decoded_free(&b);
			mh_cli_ioerr(ENOMEM, err, el);
			goto out;
		}
		if (!has_pos) {
			mh_ppk_decoded_free(&b);
			mh_ppk_decoded_free(&r);
			snprintf(err, el, "position de la base inconnue : --base-pos x,y,z");
			goto out;
		}
		int mr = ge_nav_store_merge(&b.nav, &r.nav);
		mh_ppk_options o = {.q = q};
		int run = mr == GC_OK ? mh_ppk_run(&b, &r, &b.nav, pos, &o, &ep, &nep, &sum, nullptr) : -1;
		mh_ppk_decoded_free(&b);
		mh_ppk_decoded_free(&r);
		if (run != 0) {
			mh_cli_ioerr(ENOMEM, err, el);
			goto out;
		}
		has_sum = true;
	}
	bilan = mh_ppk_summary_json(&sum);
	if (!bilan) {
		mh_cli_ioerr(ENOMEM, err, el);
		goto out;
	}
	if (setup) {
		json_object_set_new(bilan, "setup", setup);
		setup = nullptr;
	}
	rc = ppk_write(&p, ep, nep, bilan, err, el);
out:
	json_decref(bilan);
	json_decref(setup);
	free(signals);
	if (has_sum)
		mh_ppk_summary_free(&sum);
	free(ep);
	free(p.nav);
	return rc;
}
