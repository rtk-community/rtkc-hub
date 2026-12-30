/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Archive RTCM et production de RINEX : voir archive.h (crates/hub/src/archive.rs). */
#include "archive.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

#include "chrono.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_stream.h"

#include "mh_common.h"

bool mh_archive_safe_mount(const char *mp, size_t n)
{
	if (n == 0 || n > 64)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = mp[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return false;
	}
	return true;
}

/* hour_path : <dir>/<mp>/AAAAMMJJ/HH.rtcm3 */
static bool hour_path(const char *dir, const char *mp, int64_t t, char *out, size_t n)
{
	int64_t days = t >= 0 ? t / 86400 : (t - 86399) / 86400;
	int64_t y, m, d;
	mh_civil_from_days(days, &y, &m, &d);
	int64_t h = (t - days * 86400) / 3600;
	int l = snprintf(out, n, "%s/%s/%04lld%02lld%02lld/%02lld.rtcm3", dir, mp, (long long)y, (long long)m, (long long)d,
			 (long long)h);
	return l > 0 && (size_t)l < n - 3;
}

static bool exists(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0;
}

int mh_archive_hours(const char *dir, const char *mp, int64_t from_s, int64_t to_s, mh_arch_hour **out, size_t *n)
{
	*out = nullptr;
	*n = 0;
	size_t cap = 0;
	/* from tronqué à l'heure (Utc.with_ymd_and_hms(…, from.hour(), 0, 0)) */
	int64_t h = from_s - (((from_s % 3600) + 3600) % 3600);
	for (; h <= to_s; h += 3600) {
		char p[4096];
		if (!hour_path(dir, mp, h, p, sizeof p))
			continue;
		char *keep = nullptr;
		if (exists(p)) {
			keep = strdup(p);
		} else {
			size_t l = strlen(p);
			memcpy(p + l, ".gz", 4);
			if (exists(p))
				keep = strdup(p);
			else
				continue;
		}
		if (!keep)
			goto fail;
		if (*n == cap) {
			size_t nc = cap ? cap * 2 : 8;
			mh_arch_hour *v = realloc(*out, nc * sizeof *v);
			if (!v) {
				free(keep);
				goto fail;
			}
			*out = v;
			cap = nc;
		}
		(*out)[*n].path = keep;
		(*out)[(*n)++].hour = h;
	}
	return 0;
fail:
	mh_archive_hours_free(*out, *n);
	*out = nullptr;
	*n = 0;
	return -1;
}

void mh_archive_hours_free(mh_arch_hour *h, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(h[i].path);
	free(h);
}

/* Erreur d'entrée-sortie du système, écrite comme io::Error de Rust. */
static void os_err(int e, char *err, size_t el)
{
	snprintf(err, el, "%s (os error %d)", strerror(e), e);
}

static int read_file(const char *p, mh_buf *out, int *e)
{
	FILE *f = fopen(p, "rbe");
	if (!f) {
		*e = errno;
		return -1;
	}
	char tmp[65536];
	size_t k;
	while ((k = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(out, tmp, k);
	int rc = ferror(f) ? -1 : 0;
	*e = rc ? EIO : 0;
	fclose(f);
	if (mh_buf_failed(out)) {
		*e = ENOMEM;
		rc = -1;
	}
	return rc;
}

/* GzDecoder de flate2 1.1 (bufread, premier membre seulement), avec les messages de flate2 :
 * en-tête lu comme GzHeaderParser (10 octets, FEXTRA, FNAME, FCOMMENT, FHCRC), flux deflate brut
 * par zlib, puis les 8 octets de fin (CRC-32 et taille) vérifiés. */
static int gunzip(const char *p, mh_buf *out, char *err, size_t el)
{
	mh_buf raw;
	mh_buf_init(&raw, MH_ARCHIVE_HOUR_MAX);
	int e;
	if (read_file(p, &raw, &e) != 0) {
		mh_buf_free(&raw);
		os_err(e, err, el);
		return -1;
	}
	int rc = -1;
	const unsigned char *d = (const unsigned char *)(raw.data ? raw.data : "");
	size_t n = raw.len, i = 10;
	static const char EOF_[] = "unexpected end of file", BAD[] = "invalid gzip header",
			  CORRUPT[] = "corrupt gzip stream does not have a matching checksum";
	if (n < 10) {
		snprintf(err, el, "%s", EOF_);
		goto out;
	}
	if (d[0] != 0x1f || d[1] != 0x8b || d[2] != 8 || (d[3] & 0xe0)) {
		snprintf(err, el, "%s", BAD);
		goto out;
	}
	unsigned flags = d[3];
	if (flags & 4) { /* FEXTRA */
		if (n < i + 2) {
			snprintf(err, el, "%s", EOF_);
			goto out;
		}
		size_t xlen = (size_t)d[i] | (size_t)d[i + 1] << 8;
		i += 2;
		if (n - i < xlen) {
			snprintf(err, el, "%s", EOF_);
			goto out;
		}
		i += xlen;
	}
	for (unsigned f = 8; f <= 16; f += 8) { /* FNAME, FCOMMENT : jusqu'au zéro */
		if (!(flags & f))
			continue;
		const unsigned char *z = i < n ? memchr(d + i, 0, n - i) : nullptr;
		if (!z) {
			snprintf(err, el, "%s", EOF_);
			goto out;
		}
		i = (size_t)(z - d) + 1;
	}
	if (flags & 2) { /* FHCRC : CRC-32 de l'en-tête, 16 bits de poids faible */
		if (n - i < 2) {
			snprintf(err, el, "%s", EOF_);
			goto out;
		}
		unsigned long hc = crc32(0L, d, (uInt)i);
		if ((unsigned)(d[i] | d[i + 1] << 8) != (hc & 0xffff)) {
			snprintf(err, el, "%s", CORRUPT);
			goto out;
		}
		i += 2;
	}
	z_stream z;
	memset(&z, 0, sizeof z);
	if (inflateInit2(&z, -MAX_WBITS) != Z_OK) {
		snprintf(err, el, "corrupt deflate stream");
		goto out;
	}
	z.next_in = (Bytef *)(uintptr_t)(d + i);
	z.avail_in = (uInt)(n - i);
	unsigned char buf[65536];
	int zr;
	unsigned long crc = crc32(0L, Z_NULL, 0);
	do {
		z.next_out = buf;
		z.avail_out = sizeof buf;
		zr = inflate(&z, Z_NO_FLUSH);
		size_t got = sizeof buf - z.avail_out;
		mh_buf_put(out, buf, got);
		crc = crc32(crc, buf, (uInt)got);
		/* plafond atteint : inutile de décompresser la suite d'un fichier refusé */
	} while (zr == Z_OK && !(z.avail_in == 0 && z.avail_out != 0) && !mh_buf_failed(out));
	size_t used = n - i - z.avail_in;
	uLong total = z.total_out;
	inflateEnd(&z);
	if (mh_buf_failed(out)) {
		os_err(ENOMEM, err, el);
		goto out;
	}
	if (zr == Z_DATA_ERROR || zr == Z_NEED_DICT) {
		snprintf(err, el, "corrupt deflate stream");
		goto out;
	}
	if (zr != Z_STREAM_END) {
		snprintf(err, el, "incomplete deflate stream");
		goto out;
	}
	i += used;
	if (n - i < 8) {
		snprintf(err, el, "%s", EOF_);
		goto out;
	}
	uint32_t want_crc = (uint32_t)d[i] | (uint32_t)d[i + 1] << 8 | (uint32_t)d[i + 2] << 16 | (uint32_t)d[i + 3] << 24;
	uint32_t want_len = (uint32_t)d[i + 4] | (uint32_t)d[i + 5] << 8 | (uint32_t)d[i + 6] << 16 | (uint32_t)d[i + 7] << 24;
	if (want_crc != (uint32_t)crc || want_len != (uint32_t)total) {
		snprintf(err, el, "%s", CORRUPT);
		goto out;
	}
	rc = mh_buf_failed(out) ? -1 : 0;
	if (rc)
		os_err(ENOMEM, err, el);
out:
	mh_buf_free(&raw);
	return rc;
}

int mh_archive_read_hour(const char *path, mh_buf *out, char *err, size_t el)
{
	size_t l = strlen(path);
	if (l >= 3 && !strcmp(path + l - 3, ".gz") && (l < 4 || path[l - 4] != '/'))
		return gunzip(path, out, err, el);
	int e;
	if (read_file(path, out, &e) == 0)
		return 0;
	if (e != ENOENT) {
		os_err(e, err, el);
		return -1;
	}
	/* Compressé entre la recherche et la lecture : relu dans le .gz. */
	char g[4100];
	if (snprintf(g, sizeof g, "%s.gz", path) >= (int)sizeof g) {
		os_err(ENAMETOOLONG, err, el);
		return -1;
	}
	mh_buf_reset(out);
	return gunzip(g, out, err, el);
}

int64_t mh_archive_epoch_ms(double unix_s)
{
	double v = round(unix_s * 1000.0);
	/* `as i64` : saturation, NaN → 0 */
	if (isnan(v))
		return 0;
	if (v >= 9223372036854775807.0)
		return INT64_MAX;
	if (v <= -9223372036854775808.0)
		return INT64_MIN;
	return (int64_t)v;
}

/* ------------------------------------------------------------------ build */

typedef struct {
	ge_epoch_obs *v;
	size_t n, cap;
} epochs_t;

static void epochs_free(epochs_t *e)
{
	for (size_t i = 0; i < e->n; i++)
		ge_epoch_obs_free(&e->v[i]);
	free(e->v);
}

static bool sys_in(const mh_arch_request *r, gc_constellation s)
{
	for (size_t i = 0; i < r->nsystems; i++)
		if (r->systems[i] == s)
			return true;
	return false;
}

/* e.sats.retain(|s| systems.contains(&s.sat.sys)) */
static void retain_systems(ge_epoch_obs *e, const mh_arch_request *r)
{
	size_t k = 0;
	for (size_t i = 0; i < e->n_sats; i++) {
		if (sys_in(r, e->sats[i].sat.sys))
			e->sats[k++] = e->sats[i];
		else
			ge_sat_obs_free(&e->sats[i]);
	}
	e->n_sats = k;
}

/* Mesures d'une époque gardées à leur taille exacte : les tableaux du décodeur ont de la place en
 * trop, qui ferait presque la moitié de la mémoire du calcul. Mémoire épuisée : laissées telles quelles. */
static void ajuster(ge_epoch_obs *e)
{
	for (size_t i = 0; i < e->n_sats; i++) {
		ge_sat_obs *s = &e->sats[i];
		if (!s->n_signals || s->cap_signals == s->n_signals)
			continue;
		ge_obs_signal *v = malloc(s->n_signals * sizeof *v); /* pas realloc : la place rendue resterait en miettes */
		if (!v)
			return;
		memcpy(v, s->signals, s->n_signals * sizeof *v);
		free(s->signals);
		s->signals = v;
		s->cap_signals = s->n_signals;
	}
}

/* Prend `e` (libérée si elle n'est pas gardée). */
static int keep(epochs_t *ep, ge_epoch_obs *e)
{
	if (ep->n == ep->cap) {
		size_t nc = ep->cap ? ep->cap * 2 : 256;
		ge_epoch_obs *v = realloc(ep->v, nc * sizeof *v);
		if (!v) {
			ge_epoch_obs_free(e);
			return -1;
		}
		ep->v = v;
		ep->cap = nc;
	}
	ajuster(e);
	ep->v[ep->n++] = *e;
	return 0;
}

/* Une époque rendue par le flux pendant la lecture (filtre de la boucle de build). */
static int take_epoch(epochs_t *ep, ge_epoch_obs *e, const mh_arch_request *r, ge_epoch from, ge_epoch to, double step)
{
	if (ge_epoch_diff(e->t, from) < -1e-3 || ge_epoch_diff(e->t, to) > 1e-3)
		goto drop;
	int64_t wk;
	double tow;
	ge_epoch_to_gps(e->t, &wk, &tow);
	/* tow.rem_euclid(step) */
	double rem = fmod(tow, step);
	if (rem < 0.0)
		rem += fabs(step);
	if (rem > 0.05 && step - rem > 0.05)
		goto drop;
	retain_systems(e, r);
	if (e->n_sats == 0)
		goto drop;
	if (ep->n && fabs(ge_epoch_diff(ep->v[ep->n - 1].t, e->t)) < 1e-3)
		goto drop;
	return keep(ep, e);
drop:
	ge_epoch_obs_free(e);
	return 0;
}

static int cmp_epoch(const void *a, const void *b)
{
	double d = ge_epoch_diff(((const ge_epoch_obs *)a)->t, ((const ge_epoch_obs *)b)->t);
	return d < 0.0 ? -1 : d > 0.0 ? 1 : 0;
}

/* Tri stable (sort_by de Rust) : tri par insertion fusionnée sur un tableau d'indices. */
static int stable_sort(epochs_t *ep)
{
	size_t n = ep->n;
	if (n < 2)
		return 0;
	bool sorted = true;
	for (size_t i = 1; i < n && sorted; i++)
		sorted = cmp_epoch(&ep->v[i - 1], &ep->v[i]) <= 0;
	if (sorted)
		return 0;
	ge_epoch_obs *tmp = malloc(n * sizeof *tmp);
	if (!tmp)
		return -1;
	for (size_t w = 1; w < n; w *= 2) {
		for (size_t lo = 0; lo < n; lo += 2 * w) {
			size_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
			size_t i = lo, j = mid, k = lo;
			while (i < mid && j < hi)
				tmp[k++] = cmp_epoch(&ep->v[j], &ep->v[i]) < 0 ? ep->v[j++] : ep->v[i++];
			while (i < mid)
				tmp[k++] = ep->v[i++];
			while (j < hi)
				tmp[k++] = ep->v[j++];
		}
		memcpy(ep->v, tmp, n * sizeof *tmp);
	}
	free(tmp);
	return 0;
}

static int push_gap(mh_arch_product *p, int64_t a, int64_t b, size_t *cap)
{
	if (p->ngaps == *cap) {
		size_t nc = *cap ? *cap * 2 : 8;
		int64_t(*g)[2] = realloc(p->gaps, nc * sizeof *g);
		if (!g)
			return -1;
		p->gaps = g;
		*cap = nc;
	}
	p->gaps[p->ngaps][0] = a;
	p->gaps[p->ngaps][1] = b;
	p->ngaps++;
	return 0;
}

static int str_cmp(const void *a, const void *b)
{
	const ge_string *x = a, *y = b;
	size_t n = x->len < y->len ? x->len : y->len;
	int c = memcmp(x->s, y->s, n);
	return c ? c : (x->len < y->len ? -1 : x->len > y->len ? 1 : 0);
}

/* La grille repart à zéro chaque dimanche GPS, comme dans take_epoch.
 * Les deux bornes sont incluses. Ne pas compter deux fois le dimanche. */
static size_t points_grille(ge_epoch from, ge_epoch to, double step)
{
	int64_t a, b;
	double x, y;
	ge_epoch_to_gps(from, &a, &x);
	ge_epoch_to_gps(to, &b, &y);
	double n = (double)(b - a) * ceil(604800.0 / step) + floor(y / step) - ceil(x / step) + 1;
	return n > 0 && n < (double)SIZE_MAX ? (size_t)n : 0;
}

/* Le plus petit écart de grille observé évite de prendre une lacune pour
 * le pas de la base. Les durées de verrouillage RTCM sont des minima. */
static double pas_et_sauts(epochs_t *ep, double step)
{
	/* La dernière durée connue survit aux absences du satellite. Une perte
	 * sans phase attend la prochaine phase de ce signal uniquement. */
	typedef struct suivi {
		gc_sat sat;
		gc_signal sig;
		uint64_t duree;
		bool perte;
		struct suivi *suite;
	} suivi;
	suivi *suivis[256] = {0};
	double pas = INFINITY;
	for (size_t i = 0; i < ep->n; i++) {
		ge_epoch_obs *e = &ep->v[i];
		if (i) {
			double k = round(ge_epoch_diff(e->t, ep->v[i - 1].t) / step);
			if (k >= 1)
				pas = fmin(pas, k * step);
		}
		for (size_t j = 0; j < e->n_sats; j++) {
			ge_sat_obs *s = &e->sats[j];
			for (size_t q = 0; q < s->n_signals; q++) {
				ge_obs_signal *v = &s->signals[q];
				suivi **tete = &suivis[s->sat.prn];
				suivi *a = *tete;
				while (a && (a->sat.sys != s->sat.sys || a->sig.band != v->sig.band ||
					     a->sig.attr != v->sig.attr))
					a = a->suite;
				if (!a) {
					if (!v->has_lock)
						continue;
					a = malloc(sizeof *a);
					if (!a) {
						pas = -1;
						goto fin;
					}
					*a = (suivi){.sat = s->sat, .sig = v->sig, .suite = *tete};
					*tete = a;
				}
				if (v->has_lock) {
					a->perte |= v->lock_ms < a->duree;
					a->duree = v->lock_ms;
				}
				if (a->perte && v->has_phase) {
					v->slip = true;
					a->perte = false;
				}
			}
		}
	}
fin:
	for (size_t i = 0; i < 256; i++)
		while (suivis[i]) {
			suivi *a = suivis[i];
			suivis[i] = a->suite;
			free(a);
		}
	return isfinite(pas) ? pas : step;
}

int mh_archive_build(const mh_arch_hour *files, size_t nfiles, const mh_arch_request *r, mh_arch_product *p, char *err,
		     size_t el)
{
	memset(p, 0, sizeof *p);
	ge_feeder fd;
	ge_feeder_replay(&fd);
	epochs_t ep = {0};
	ge_rinex_obs_header h;
	memset(&h, 0, sizeof h);
	mh_buf bytes;
	mh_buf_init(&bytes, MH_ARCHIVE_HOUR_MAX);
	int rc = -1;
	ge_epoch from = ge_epoch_from_unix_utc((double)r->from_ms / 1000.0, nullptr);
	ge_epoch to = ge_epoch_from_unix_utc((double)r->to_ms / 1000.0, nullptr);
	double step = fmax(r->interval_s, 1.0);
	for (size_t f = 0; f < nfiles; f++) {
		mh_buf_reset(&bytes);
		if (mh_archive_read_hour(files[f].path, &bytes, err, el) != 0)
			goto out;
		/* Date de référence : le début de l'heure du fichier, puis les époques elles-mêmes. */
		ge_epoch now = ge_epoch_from_unix_utc((double)files[f].hour + 1800.0, nullptr);
		for (size_t off = 0; off < bytes.len; off += 4096) {
			size_t n = bytes.len - off < 4096 ? bytes.len - off : 4096;
			ge_epoch_obs *got = nullptr;
			size_t ng = 0;
			if (ge_feeder_push(&fd, (const uint8_t *)bytes.data + off, n, now, &got, &ng) != GC_OK) {
				snprintf(err, el, "mémoire");
				goto out;
			}
			int krc = 0;
			for (size_t i = 0; i < ng; i++) {
				now = got[i].t;
				if (krc == 0)
					krc = take_epoch(&ep, &got[i], r, from, to, step);
				else
					ge_epoch_obs_free(&got[i]);
			}
			free(got);
			if (krc != 0) {
				snprintf(err, el, "mémoire");
				goto out;
			}
		}
	}
	ge_epoch_obs e;
	while (ge_feeder_flush(&fd, &e)) {
		if (take_epoch(&ep, &e, r, from, to, step) != 0) {
			snprintf(err, el, "mémoire");
			goto out;
		}
	}
	if (stable_sort(&ep) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	p->expected = points_grille(from, to, step);
	p->interval_s = pas_et_sauts(&ep, step);
	if (p->interval_s < 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	/* Trous : écarts de plus de deux pas, plus le début et la fin manquants. */
	size_t gcap = 0;
	bool gok = true;
	if (ep.n && ge_epoch_diff(ep.v[0].t, from) > 2.0 * step)
		gok = push_gap(p, r->from_ms, mh_archive_epoch_ms(ge_epoch_to_unix_utc(ep.v[0].t, nullptr)), &gcap) == 0;
	for (size_t i = 1; gok && i < ep.n; i++)
		if (ge_epoch_diff(ep.v[i].t, ep.v[i - 1].t) > 2.0 * step)
			gok = push_gap(p, mh_archive_epoch_ms(ge_epoch_to_unix_utc(ep.v[i - 1].t, nullptr)),
				       mh_archive_epoch_ms(ge_epoch_to_unix_utc(ep.v[i].t, nullptr)), &gcap) == 0;
	if (gok && ep.n) {
		if (ge_epoch_diff(to, ep.v[ep.n - 1].t) > 2.0 * step)
			gok = push_gap(p, mh_archive_epoch_ms(ge_epoch_to_unix_utc(ep.v[ep.n - 1].t, nullptr)), r->to_ms, &gcap) == 0;
	} else if (gok) {
		gok = push_gap(p, r->from_ms, r->to_ms, &gcap) == 0;
	}
	if (!gok) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	/* En-tête : types d'observation « C » et « L » de chaque signal vu, triés par système. */
	h.version = 3.04;
	bool ok = true;
	for (size_t i = 0; ok && i < ep.n; i++)
		for (size_t s = 0; ok && s < ep.v[i].n_sats; s++) {
			const ge_sat_obs *so = &ep.v[i].sats[s];
			ok = ge_rinex_obs_header_add_sys(&h, so->sat.sys) == GC_OK;
			for (size_t g = 0; ok && g < so->n_signals; g++) {
				char sig[16];
				size_t sl = gc_signal_format(so->signals[g].sig, sig, sizeof sig);
				for (int k = 0; ok && k < 2 && sl + 1 < sizeof sig; k++) {
					char name[20];
					name[0] = k == 0 ? 'C' : 'L';
					memcpy(name + 1, sig, sl);
					const ge_obs_types *t = ge_rinex_obs_types(&h, so->sat.sys);
					bool seen = false;
					for (size_t q = 0; t && q < t->n && !seen; q++)
						seen = t->types[q].len == sl + 1 && !memcmp(t->types[q].s, name, sl + 1);
					if (!seen)
						ok = ge_rinex_obs_header_add_type(&h, so->sat.sys, name, sl + 1) == GC_OK;
				}
			}
		}
	for (size_t i = 0; ok && i < h.n_obs_types; i++)
		qsort(h.obs_types[i].types, h.obs_types[i].n, sizeof *h.obs_types[i].types, str_cmp);
	/* marqueur : 60 premiers caractères du point de montage (ASCII sûr) */
	size_t ml = strlen(r->mountpoint);
	h.marker.s = strndup(r->mountpoint, ml > 60 ? 60 : ml);
	h.marker.len = ml > 60 ? 60 : ml;
	h.receiver_type.s = strdup(r->receiver_type);
	h.receiver_type.len = strlen(r->receiver_type);
	h.antenna_type.s = strdup(r->antenna_type);
	h.antenna_type.len = strlen(r->antenna_type);
	ok = ok && h.marker.s && h.receiver_type.s && h.antenna_type.s;
	if (h.marker.len == 0) {
		free(h.marker.s);
		h.marker.s = nullptr;
	}
	if (h.receiver_type.len == 0) {
		free(h.receiver_type.s);
		h.receiver_type.s = nullptr;
	}
	if (h.antenna_type.len == 0) {
		free(h.antenna_type.s);
		h.antenna_type.s = nullptr;
	}
	h.has_approx_xyz = r->has_xyz;
	memcpy(h.approx_xyz, r->xyz, sizeof h.approx_xyz);
	h.antenna_delta_hen[0] = r->antenna_height_m;
	h.has_interval = true;
	h.interval = p->interval_s;
	/* glo_channels : satellites de la navigation qui ont un canal GLONASS */
	size_t total = 0;
	(void)ge_nav_store_sats(&fd.nav, nullptr, 0, &total);
	gc_sat *sats = total ? malloc(total * sizeof *sats) : nullptr;
	if (total && !sats)
		ok = false;
	size_t ns = sats ? ge_nav_store_sats(&fd.nav, sats, total, &total) : 0;
	for (size_t i = 0; ok && i < ns; i++) {
		int8_t ch;
		if (ge_nav_store_glo_channel(&fd.nav, sats[i], &ch) == GC_OK)
			ok = ge_rinex_obs_header_set_glo(&h, sats[i], ch) == GC_OK;
	}
	free(sats);
	ge_string so = {0}, sn = {0};
	if (!ok || ge_write_rinex_obs(&h, ep.v, ep.n, &so) != GC_OK || ge_write_rinex_nav(&fd.nav, &sn) != GC_OK) {
		ge_string_free(&so);
		snprintf(err, el, "mémoire");
		goto out;
	}
	p->obs = so.s ? so.s : strdup("");
	p->obs_len = so.len;
	p->nav = sn.s ? sn.s : strdup("");
	p->nav_len = sn.len;
	p->epochs = ep.n;
	p->ephemerides = ge_nav_store_len(&fd.nav);
	if (!p->obs || !p->nav) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	rc = 0;
out:
	if (rc != 0)
		mh_arch_product_free(p);
	ge_rinex_obs_header_free(&h);
	epochs_free(&ep);
	ge_feeder_free(&fd);
	mh_buf_free(&bytes);
	return rc;
}

void mh_arch_product_free(mh_arch_product *p)
{
	free(p->obs);
	free(p->nav);
	free(p->gaps);
	memset(p, 0, sizeof *p);
}
