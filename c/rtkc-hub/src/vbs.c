/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * VBS côté hub (crates/hub/src/vbs.rs) : voir vbs.h. Salle blanche : le seul modèle est le hub
 * Rust ; vbsd n'est qu'un programme externe dont le hub lit la sortie (`vbsd --decide`).
 */
/* posix_spawn_file_actions_addclosefrom_np (glibc ≥ 2.34) : P-11. */
#define _DEFAULT_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "castercfg.h"
#include "chrono.h"
#include "gnss_codec/gc_geo.h"
#include "json.h"
#include "http.h"
#include "log.h"
#include "prive.h"
#include "query.h"
#include "sql_rust.h"
#include "text.h"
#include "vbs.h"
#include "vbs_runtime.h"
#include <sys/file.h>

#include "mh_common.h"

extern char **environ;

#define OID_BOOL 16u
#define OID_INT4 23u
#define OID_INT8 20u
#define OID_TEXT 25u
#define OID_FLOAT8 701u
#define OID_JSONB 3802u

/* io::Error de Rust : « <strerror> (os error N) ». */
static void io_err(int e, char *err, size_t el)
{
	snprintf(err, el, "%s (os error %d)", strerror(e), e);
}

static void f64s(double v, char out[40])
{
	if (isnan(v))
		snprintf(out, 40, "NaN");
	else if (isinf(v))
		snprintf(out, 40, v > 0 ? "Infinity" : "-Infinity");
	else
		snprintf(out, 40, "%.17g", v);
}

/* json!(f64) : null si non fini. */
static json_t *jf64(double v)
{
	return isfinite(v) ? json_real(v) : json_null();
}

static json_t *jstr_or_null(const char *s)
{
	return s ? json_string(s) : json_null();
}

/* ------------------------------------------------------------------ texte (UTF-8 valide) */

/* Point de code à s[i] (UTF-8 valide) ; *w : sa largeur. */
static uint32_t cp_at(const char *s, size_t n, size_t i, size_t *w)
{
	unsigned char c = (unsigned char)s[i];
	if (c < 0x80 || i + 1 >= n) {
		*w = 1;
		return c;
	}
	if (c < 0xe0) {
		*w = 2;
		return ((uint32_t)(c & 0x1f) << 6) | ((unsigned char)s[i + 1] & 0x3fu);
	}
	if (c < 0xf0 && i + 2 < n) {
		*w = 3;
		return ((uint32_t)(c & 0x0f) << 12) | (((unsigned char)s[i + 1] & 0x3fu) << 6) | ((unsigned char)s[i + 2] & 0x3fu);
	}
	if (i + 3 < n) {
		*w = 4;
		return ((uint32_t)(c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3fu) << 12) |
		       (((unsigned char)s[i + 2] & 0x3fu) << 6) | ((unsigned char)s[i + 3] & 0x3fu);
	}
	*w = 1;
	return c;
}

typedef struct {
	const char *p;
	size_t n;
} word;

/* str::split_whitespace : au plus `max` mots. */
static size_t split_ws(const char *s, size_t n, word *w, size_t max)
{
	size_t k = 0, i = 0;
	while (i < n && k < max) {
		size_t cw;
		while (i < n && mh_uni_space(cp_at(s, n, i, &cw)))
			i += cw;
		if (i >= n)
			break;
		size_t a = i;
		while (i < n && !mh_uni_space(cp_at(s, n, i, &cw)))
			i += cw;
		w[k++] = (word){s + a, i - a};
	}
	return k;
}

static void trim_end(const char *s, size_t *n)
{
	while (*n > 0) {
		size_t j = *n - 1;
		while (j > 0 && ((unsigned char)s[j] & 0xc0) == 0x80)
			j--;
		size_t w;
		if (!mh_uni_space(cp_at(s, *n, j, &w)))
			break;
		*n = j;
	}
}

static size_t trim_start(const char *s, size_t n)
{
	size_t i = 0, w;
	while (i < n && mh_uni_space(cp_at(s, n, i, &w)))
		i += w;
	return i;
}

static bool eq_icase(word w, const char *lit)
{
	size_t l = strlen(lit);
	if (w.n != l)
		return false;
	for (size_t i = 0; i < l; i++) {
		char a = w.p[i], b = lit[i];
		if (a >= 'A' && a <= 'Z')
			a = (char)(a - 'A' + 'a');
		if (b >= 'A' && b <= 'Z')
			b = (char)(b - 'A' + 'a');
		if (a != b)
			return false;
	}
	return true;
}

/* replace('_', " ").to_ascii_uppercase() */
static void put_rec(mh_buf *out, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == '_')
			c = ' ';
		else if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
		mh_buf_putc(out, c);
	}
}

void mh_vbs_receiver_from_generator(const char *gen, size_t n, mh_buf *rec, mh_buf *fw)
{
	word w[256];
	size_t k = split_ws(gen, n, w, 256), a = 0;
	/* au-delà de 256 mots, le reste est sans effet (récepteur pris avant le premier chiffre) */
	if (a < k && eq_icase(w[a], "ntrip"))
		a++;
	bool rtkbase = a < k && eq_icase(w[a], "rtkbase");
	if (rtkbase)
		a++;
	if (a >= k)
		return;
	if (rtkbase) {
		put_rec(rec, w[a].p, w[a].n);
		if (a + 2 < k && !(w[a + 2].n == 1 && w[a + 2].p[0] == '?'))
			mh_buf_put(fw, w[a + 2].p, w[a + 2].n);
		return;
	}
	size_t e = a;
	while (e < k && !(w[e].p[0] >= '0' && w[e].p[0] <= '9'))
		e++;
	for (size_t i = a; i < e; i++) {
		if (i > a)
			mh_buf_putc(rec, ' ');
		put_rec(rec, w[i].p, w[i].n);
	}
	if (e < k)
		mh_buf_put(fw, w[e].p, w[e].n);
}

static bool contains(const char *s, size_t n, const char *lit)
{
	size_t l = strlen(lit);
	for (size_t i = 0; i + l <= n; i++)
		if (!memcmp(s + i, lit, l))
			return true;
	return false;
}

const char *mh_vbs_family(const char *rec, size_t n)
{
	char *u = malloc(n + 1);
	if (!u)
		return "OTHER";
	for (size_t i = 0; i < n; i++)
		u[i] = (rec[i] >= 'a' && rec[i] <= 'z') ? (char)(rec[i] - 'a' + 'A') : rec[i];
	const char *f = contains(u, n, "MOSAIC")				 ? "MOSAIC"
			: contains(u, n, "UM98") || contains(u, n, "UNICORE") ? "UM980"
			: contains(u, n, "F9P")				 ? "F9P"
										 : "OTHER";
	free(u);
	return f;
}

/* ------------------------------------------------------------------ vbs::bases */

void mh_vbs_views_free(mh_vbs_views *v)
{
	for (size_t i = 0; i < v->n; i++) {
		mh_vbs_view *x = &v->v[i];
		json_decref(x->json);
		free(x->mountpoint);
		free(x->identifier);
		free(x->rec);
		free(x->ant);
		free(x->fw);
		free(x->coord_frame);
		free(x->gps_bands);
	}
	free(v->v);
	v->v = nullptr;
	v->n = 0;
}

static const char *cell(const PGresult *r, int i, int c)
{
	return PQgetisnull(r, i, c) ? nullptr : PQgetvalue(r, i, c);
}

static bool cell_f64(const PGresult *r, int i, int c, double *out)
{
	const char *s = cell(r, i, c);
	if (!s)
		return false;
	if (!strcmp(s, "NaN"))
		*out = NAN;
	else if (!strcmp(s, "Infinity"))
		*out = HUGE_VAL;
	else if (!strcmp(s, "-Infinity"))
		*out = -HUGE_VAL;
	else
		*out = strtod(s, nullptr);
	return true;
}

/* Valeur JSON d'une cellule jsonb (nullptr si NULL). *bad si illisible. */
static json_t *cell_json(const PGresult *r, int i, int c, bool *bad)
{
	const char *s = cell(r, i, c);
	if (!s)
		return nullptr;
	json_t *v = mh_json_parse_serde(s, strlen(s));
	if (!v)
		*bad = true;
	return v;
}

/* info[k].as_str().unwrap_or("").trim() (index d'une valeur qui n'est pas un objet : Null). */
static void json_str_trim(const json_t *o, const char *k, mh_buf *out)
{
	const json_t *v = json_is_object(o) ? json_object_get(o, k) : nullptr;
	if (!json_is_string(v))
		return;
	const char *s = json_string_value(v);
	size_t n = json_string_length(v), a, l;
	mh_trim_unicode(s, n, &a, &l);
	mh_buf_put(out, s + a, l);
}

/* Tableau texte de PostgreSQL (« {L1,"a b"} ») : éléments ajoutés à `out` (chacun suivi d'un
 * octet nul) ; -1 si un élément est NULL (sqlx : erreur de décodage de Vec<String>). */
static int pg_text_array(const char *s, mh_buf *out, size_t *count)
{
	*count = 0;
	if (*s != '{')
		return -1;
	s++;
	if (*s == '}')
		return 0;
	for (;;) {
		if (*s == '"') {
			s++;
			while (*s && *s != '"') {
				if (*s == '\\' && s[1])
					s++;
				mh_buf_putc(out, *s++);
			}
			if (*s != '"')
				return -1;
			s++;
		} else {
			const char *a = s;
			while (*s && *s != ',' && *s != '}')
				s++;
			if (s - a == 4 && !strncasecmp(a, "NULL", 4))
				return -1;
			mh_buf_put(out, a, (size_t)(s - a));
		}
		mh_buf_putc(out, 0);
		(*count)++;
		if (*s == ',') {
			s++;
			continue;
		}
		return *s == '}' ? 0 : -1;
	}
}

static char *bufdup(mh_buf *b)
{
	char *s = malloc(b->len + 1);
	if (s) {
		if (b->len)
			memcpy(s, b->data, b->len);
		s[b->len] = 0;
	}
	return s;
}

static int64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

int mh_vbs_bases(mh_db *db, const mh_config *cfg, mh_vbs_views *out, char *err, size_t el)
{
	out->v = nullptr;
	out->n = 0;
	if (el)
		err[0] = 0;
	PGresult *r = mh_q(db, SQL_VBS_BASES, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		PQclear(r);
		return -1;
	}
	int rows = PQntuples(r);
	out->v = calloc(rows > 0 ? (size_t)rows : 1, sizeof *out->v);
	if (!out->v) {
		PQclear(r);
		snprintf(err, el, "mémoire");
		return -1;
	}
	/* Règle « base mobile (navire) » des bases (base_rules, migration 0164, propre au hub C ; sans
	 * ligne : éteinte, il faut l'allumer) : une base de situation « mobile » n'entre jamais dans le VBS. Lecture
	 * impossible (tables absentes) : aucune base écartée, comme le hub Rust. */
	PGresult *rmob = mh_q(db,
			      "SELECT s.mountpoint FROM base_situation s WHERE s.situation = 'mobile'\n"
			      "   AND EXISTS (SELECT 1 FROM base_rules WHERE code = 'mobile' AND enabled)",
			      0, nullptr, nullptr);
	int nmob = mh_db_ok(rmob) ? PQntuples(rmob) : 0;
	const char *bench_ref = cfg->bench_mounts_declared.n ? cfg->bench_mounts_declared.v[0] : nullptr;
	int64_t now = now_ns();
	int rc = -1;
	for (int i = 0; i < rows; i++) {
		mh_vbs_view *v = &out->v[out->n++];
		const char *mp = PQgetvalue(r, i, 0), *origin = PQgetvalue(r, i, 1), *state = PQgetvalue(r, i, 2);
		v->mountpoint = strdup(mp);
		v->identifier = strdup(PQgetvalue(r, i, 3));
		json_t *why = json_array();
		mh_buf rec, fw, ant, bands;
		mh_buf_init(&rec, 0);
		mh_buf_init(&fw, 0);
		mh_buf_init(&ant, 0);
		mh_buf_init(&bands, 0);
		bool bad = false;
		json_t *info = cell_json(r, i, 10, &bad), *declared = cell_json(r, i, 21, &bad);
		const char *rec_source = "aucun";
		if (!v->mountpoint || !v->identifier || !why)
			bad = true;
		if (!strcmp(origin, "remote"))
			json_array_append_new(why, json_string("flux lu directement sur un caster externe (non déclaré)"));
		if (!strcmp(state, "quarantine"))
			json_array_append_new(why, json_string("en quarantaine"));
		if (!strcmp(state, "validation"))
			json_array_append_new(why, json_string("en validation"));
		if (!strcmp(PQgetvalue(r, i, 14), "t"))
			json_array_append_new(why, json_string("relais corrigé (_C) : copie d'une base déjà présente"));
		bool excluded = !strcmp(PQgetvalue(r, i, 13), "t");
		if (excluded)
			json_array_append_new(why, json_string("exclue par un opérateur"));
		const char *bench = cell(r, i, 12);
		if (bench && bench_ref && strcmp(bench_ref, mp) != 0) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_putf(&m, "banc %s : même antenne que %s, seule la première déclarée est servie", bench,
				    bench_ref);
			if (mh_buf_failed(&m))
				bad = true;
			else
				json_array_append_new(why, json_string(m.data));
			mh_buf_free(&m);
		}
		if (!mh_valid_mountpoint(mp, strlen(mp)))
			json_array_append_new(why, json_string("nom de mountpoint invalide"));
		for (int k = 0; k < nmob; k++)
			if (!strcmp(PQgetvalue(rmob, k, 0), mp))
				json_array_append_new(why, json_string("base mobile (navire) : jamais dans le VBS (règle automatique)"));
		/* récepteur : 1033 vue par le QC, puis document 12, puis « generator » de la STR */
		if (info) {
			json_str_trim(info, "receiver", &rec);
			json_str_trim(info, "firmware", &fw);
			json_str_trim(info, "antenna", &ant);
			if (rec.len)
				rec_source = "rtcm1033";
		}
		if (!rec.len && declared) {
			const json_t *d = json_is_object(declared) ? json_object_get(declared, "receiver") : nullptr;
			mh_buf m;
			mh_buf_init(&m, 0);
			json_str_trim(d, "model", &m);
			if (m.len) {
				mh_buf_reset(&rec);
				for (size_t k = 0; k < m.len; k++) {
					char ch = m.data[k];
					mh_buf_putc(&rec, (ch >= 'a' && ch <= 'z') ? (char)(ch - 'a' + 'A') : ch);
				}
				rec_source = "declared";
				if (!fw.len)
					json_str_trim(d, "firmware", &fw);
			}
			mh_buf_free(&m);
		}
		const char *line = cell(r, i, 6);
		if (!rec.len && line) {
			/* ntrip::parse_str_line : trim, split(';'), « STR » et 12 champs au moins, générateur 13 */
			size_t a, l;
			mh_trim_unicode(line, strlen(line), &a, &l);
			const char *f0 = line + a, *f13 = nullptr;
			size_t fl0 = 0, fl13 = 0, nf = 0, s0 = a;
			for (size_t k = a; k <= a + l; k++)
				if (k == a + l || line[k] == ';') {
					if (nf == 0)
						fl0 = k - s0;
					else if (nf == 13) {
						f13 = line + s0;
						fl13 = k - s0;
					}
					nf++;
					s0 = k + 1;
				}
			const char *f[1] = {f0};
			size_t fl[1] = {fl0};
			if (nf >= 12 && fl[0] == 3 && !memcmp(f[0], "STR", 3)) {
				mh_buf gr, gf;
				mh_buf_init(&gr, 0);
				mh_buf_init(&gf, 0);
				if (f13)
					mh_vbs_receiver_from_generator(f13, fl13, &gr, &gf);
				if (gr.len) {
					mh_buf_reset(&rec);
					mh_buf_put(&rec, gr.data, gr.len);
					rec_source = "sourcetable";
					if (!fw.len)
						mh_buf_put(&fw, gf.data ? gf.data : "", gf.len);
				}
				mh_buf_free(&gr);
				mh_buf_free(&gf);
			}
		}
		/* coordonnées : document, référence du hub, sourcetable */
		double cx = 0, cy = 0, cz = 0, rx = 0, ry = 0, rz = 0, la = 0, lo = 0;
		bool hc = cell_f64(r, i, 16, &cx) && cell_f64(r, i, 17, &cy) && cell_f64(r, i, 18, &cz);
		bool hr = cell_f64(r, i, 7, &rx) && cell_f64(r, i, 8, &ry) && cell_f64(r, i, 9, &rz);
		bool hl = cell_f64(r, i, 4, &la) && cell_f64(r, i, 5, &lo);
		const char *xyz_source = "aucune";
		if (hc) {
			v->has_xyz = true;
			v->xyz[0] = cx, v->xyz[1] = cy, v->xyz[2] = cz;
			xyz_source = "document";
		} else if (hr) {
			v->has_xyz = true;
			v->xyz[0] = rx, v->xyz[1] = ry, v->xyz[2] = rz;
			xyz_source = "reference";
		} else if (hl && (la != 0.0 || lo != 0.0)) {
			gc_ecef e = gc_llh_to_ecef((gc_llh){la, lo, 0.0});
			v->has_xyz = true;
			v->xyz[0] = e.x, v->xyz[1] = e.y, v->xyz[2] = e.z;
			xyz_source = "sourcetable";
		}
		if (!v->has_xyz)
			json_array_append_new(why, json_string("aucune position connue"));
		json_t *shift = json_null();
		if (hc && hr) {
			double e, n, u;
			gc_enu_delta((gc_ecef){rx, ry, rz}, (gc_ecef){cx, cy, cz}, &e, &n, &u);
			json_decref(shift);
			shift = jf64(round(sqrt(e * e + n * n) * 1000.0) / 1000.0);
		}
		const char *seen = cell(r, i, 11);
		int64_t ts;
		int32_t tn;
		v->live = false;
		if (strcmp(state, "quarantine") != 0 && seen && mh_chrono_from_pg(seen, &ts, &tn)) {
			int64_t d = now - (ts * 1000000000 + tn);
			v->live = d / 1000000000 <= cfg->vbs_live_after_s;
		}
		v->trusted = hc;
		/* bandes GPS */
		const char *gb = cell(r, i, 15);
		if (gb) {
			mh_buf el_;
			mh_buf_init(&el_, 0);
			size_t cnt;
			if (pg_text_array(gb, &el_, &cnt) != 0) {
				snprintf(err, el, "error occurred while decoding column \"gps_bands\": unexpected null");
				mh_buf_free(&el_);
				bad = true;
			} else {
				bool d1 = false, d2 = false, d5 = false;
				const char *p = el_.data ? el_.data : "";
				for (size_t k = 0; k < cnt; k++) {
					d1 |= !strcmp(p, "L1");
					d2 |= !strcmp(p, "L2");
					d5 |= !strcmp(p, "L5");
					p += strlen(p) + 1;
				}
				mh_buf_puts(&bands, "");
				if (d1)
					mh_buf_putc(&bands, '1');
				if (d2)
					mh_buf_putc(&bands, '2');
				if (d5)
					mh_buf_putc(&bands, '5');
				v->gps_bands = bufdup(&bands);
				if (!v->gps_bands)
					bad = true;
				mh_buf_free(&el_);
			}
		}
		/* Une station témoin reste disponible pour la mesure indépendante, jamais pour la synthèse. */
		const char *list = getenv("VBS_WITNESSES");
		while (list && *list) {
			size_t size = strcspn(list, ",");
			if (strlen(mp) == size && !memcmp(list, mp, size)) {
				json_array_append_new(why, json_string("station témoin exclue du calcul VBS"));
				break;
			}
			list = list[size] ? list + size + 1 : nullptr;
		}
		v->included = json_array_size(why) == 0 && v->has_xyz;
		v->rec = bufdup(&rec);
		v->fw = bufdup(&fw);
		v->ant = bufdup(&ant);
		const char *cframe = cell(r, i, 19), *cq = cell(r, i, 20);
		if (cframe && !(v->coord_frame = strdup(cframe)))
			bad = true;
		if (mh_buf_failed(&rec) || mh_buf_failed(&fw) || mh_buf_failed(&ant) || mh_buf_failed(&bands) || !v->rec ||
		    !v->fw || !v->ant)
			bad = true;
		v->family = v->rec ? mh_vbs_family(v->rec, rec.len) : "OTHER";
		if (!bad)
			v->json = json_pack("{s:s, s:s, s:s, s:b, s:O, s:s, s:s, s:s, s:s, s:s, s:o, s:b, s:b, s:o, s:o, s:o, "
					    "s:s, s:o, s:b}",
					    "mountpoint", mp, "origin", origin, "state", state, "included", v->included,
					    "excluded_because", why, "rec", v->rec, "rec_source", rec_source, "family",
					    v->family, "fw", v->fw, "ant", v->ant, "gps_bands", jstr_or_null(v->gps_bands),
					    "live", v->live, "trusted", v->trusted, "coord_quality", jstr_or_null(cq),
					    "coord_frame", jstr_or_null(cframe), "coord_shift_m", json_incref(shift),
					    "xyz_source", xyz_source, "bench", jstr_or_null(bench), "vbs_excluded",
					    excluded);
		json_decref(shift);
		json_decref(why);
		json_decref(info);
		json_decref(declared);
		mh_buf_free(&rec);
		mh_buf_free(&fw);
		mh_buf_free(&ant);
		mh_buf_free(&bands);
		if (bad || !v->json) {
			if (!err[0] || !bad)
				snprintf(err, el, "mémoire ou valeur illisible (bases)");
			goto out;
		}
	}
	rc = 0;
out:
	PQclear(rmob);
	PQclear(r);
	if (rc != 0)
		mh_vbs_views_free(out);
	return rc;
}

json_t *mh_vbs_views_json(const mh_vbs_views *v)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < v->n; i++)
		if (json_array_append(a, v->v[i].json) != 0) {
			json_decref(a);
			return nullptr;
		}
	return a;
}

/* ------------------------------------------------------------------ render, sync */

static double round3(double v)
{
	return round(v * 1000.0) / 1000.0;
}

/* `cache` et `coords` : contenu des deux fichiers (to_string_pretty + "\n"). */
static int render(mh_db *db, const mh_config *cfg, mh_buf *cache, mh_buf *coords, char *err, size_t el)
{
	mh_vbs_views views;
	if (mh_vbs_bases(db, cfg, &views, err, el) != 0)
		return -1;
	int rc = -1;
	PGresult *r = nullptr;
	json_t *entries = json_array(), *sources = json_object(), *doc = nullptr, *cdoc = nullptr;
	if (!entries || !sources)
		goto mem;
	for (size_t i = 0; i < views.n; i++) {
		const mh_vbs_view *v = &views.v[i];
		if (!v->included)
			continue;
		/* identifier.chars().take(60) */
		size_t cut = 0, chars = 0, idl = strlen(v->identifier);
		while (cut < idl && chars < 60) {
			size_t w;
			cp_at(v->identifier, idl, cut, &w);
			cut += w;
			chars++;
		}
		const double *p = v->xyz;
		json_t *e = json_pack("{s:s, s:s%, s:s, s:s, s:s, s:[o,o,o], s:s, s:b}", "mp", v->mountpoint, "marker",
				      v->identifier, cut, "rec", v->rec, "ant", v->ant, "frame",
				      v->coord_frame ? v->coord_frame : (cfg->vbs_frame ? cfg->vbs_frame : "ETRF2000"), "xyz",
				      jf64(round3(p[0])), jf64(round3(p[1])), jf64(round3(p[2])), "fw", v->fw, "live",
				      v->live);
		if (!e || json_array_append_new(entries, e) != 0)
			goto mem;
		if (v->gps_bands && v->gps_bands[0] && json_object_set_new(e, "gps_bands", json_string(v->gps_bands)) != 0)
			goto mem;
	}
	r = mh_q(db, SQL_VBS_RENDER_COORDS, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
		goto out;
	}
	for (int i = 0; i < PQntuples(r); i++) {
		const char *mp = PQgetvalue(r, i, 0);
		bool inc = false;
		for (size_t k = 0; k < views.n && !inc; k++)
			inc = views.v[k].included && !strcmp(views.v[k].mountpoint, mp);
		if (!inc)
			continue;
		double x = 0, y = 0, z = 0;
		/* colonnes NOT NULL : toujours lues */
		if (!cell_f64(r, i, 1, &x) || !cell_f64(r, i, 2, &y) || !cell_f64(r, i, 3, &z))
			x = y = z = 0;
		json_t *o = json_pack("{s:o, s:o, s:o}", "x_m", jf64(x), "y_m", jf64(y), "z_m", jf64(z));
		if (!o || json_object_set_new(sources, mp, o) != 0)
			goto mem;
		/* Repère absent du document importé : celui du cache ci-dessus (VBS_FRAME). Sans lui, vbsd efface
		 * le repère de la base et la refuse partout. */
		const char *repere = cell(r, i, 4) ? cell(r, i, 4) : (cfg->vbs_frame ? cfg->vbs_frame : "ETRF2000");
		if (json_object_set_new(o, "reference_frame", json_string(repere)) != 0)
			goto mem;
		if (cell(r, i, 5) && json_object_set_new(o, "calculation_quality", json_string(cell(r, i, 5))) != 0)
			goto mem;
	}
	{
		char gen[32];
		time_t t = time(nullptr);
		struct tm tm;
		gmtime_r(&t, &tm);
		strftime(gen, sizeof gen, "%Y-%m-%dT%H:%M:%SZ", &tm);
		doc = json_pack("{s:i, s:s, s:s, s:O}", "version", 1, "generated", gen, "generator", "rtkc-hub", "bases",
				entries);
		cdoc = json_pack("{s:s, s:O}", "generated_by", "rtkc-hub", "sources", sources);
	}
	if (!doc || !cdoc || mh_json_dump_pretty(doc, cache) != 0 || mh_json_dump_pretty(cdoc, coords) != 0)
		goto mem;
	mh_buf_putc(cache, '\n');
	mh_buf_putc(coords, '\n');
	if (mh_buf_failed(cache) || mh_buf_failed(coords))
		goto mem;
	rc = 0;
	goto out;
mem:
	snprintf(err, el, "mémoire");
out:
	PQclear(r);
	json_decref(entries);
	json_decref(sources);
	json_decref(doc);
	json_decref(cdoc);
	mh_vbs_views_free(&views);
	return rc;
}

/* same_but_date : lignes (str::lines) sans celles qui commencent (après les blancs) par
 * « "generated" », jointes par \n. */
static void strip_date(const char *s, size_t n, mh_buf *out)
{
	size_t i = 0;
	bool first = true;
	while (i < n) {
		const char *e = memchr(s + i, '\n', n - i);
		size_t l = e ? (size_t)(e - (s + i)) : n - i;
		size_t ll = l;
		if (ll && s[i + ll - 1] == '\r')
			ll--;
		size_t a = trim_start(s + i, ll);
		if (!(ll - a >= 11 && !memcmp(s + i + a, "\"generated\"", 11))) {
			if (!first)
				mh_buf_putc(out, '\n');
			mh_buf_put(out, s + i, ll);
			first = false;
		}
		i += l + (e ? 1 : 0);
	}
}

/* Contenu d'un fichier (UTF-8 valide exigé, comme read_to_string) ; -1 sinon. */
static int read_text(const char *path, mh_buf *out)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	char b[8192];
	for (;;) {
		ssize_t k = read(fd, b, sizeof b);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			close(fd);
			return -1;
		}
		if (k == 0)
			break;
		mh_buf_put(out, b, (size_t)k);
	}
	close(fd);
	if (mh_buf_failed(out) || !mh_utf8_valid(out->data ? out->data : "", out->len))
		return -1;
	return 0;
}

static bool same_but_date(const mh_buf *old, const mh_buf *nw)
{
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	strip_date(old->data ? old->data : "", old->len, &a);
	strip_date(nw->data ? nw->data : "", nw->len, &b);
	bool same = !mh_buf_failed(&a) && !mh_buf_failed(&b) && a.len == b.len && (!a.len || !memcmp(a.data, b.data, a.len));
	mh_buf_free(&a);
	mh_buf_free(&b);
	return same;
}

/* write_if_changed : 1 écrit, 0 inchangé, -1 et l'erreur io. Écrit d'un seul coup
 * (mh_ecrire_atomique : fichier temporaire au nom tiré au hasard, fsync, renommage). */
static int write_if_changed(const char *dir, const char *name, const mh_buf *content, char *err, size_t el)
{
	char path[4200];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	mh_buf old;
	mh_buf_init(&old, 0);
	bool same = read_text(path, &old) == 0 && same_but_date(&old, content);
	mh_buf_free(&old);
	if (same)
		return 0;
	if (mh_ecrire_atomique(path, content->data ? content->data : "", content->len, 0666) != 0) {
		io_err(errno, err, el);
		return -1;
	}
	return 1;
}

/* std::fs::create_dir_all (même ordre d'appels, donc même erreur). */
static int create_dir_all(char *p, size_t n)
{
	if (n == 0)
		return 0;
	char c = p[n];
	p[n] = 0;
	int rc = mkdir(p, 0777) == 0 ? 0 : errno;
	if (rc == ENOENT) {
		size_t k = n;
		while (k > 0 && p[k - 1] != '/')
			k--;
		while (k > 1 && p[k - 1] == '/')
			k--;
		p[n] = c;
		if (k > 0 && k < n) {
			int e = create_dir_all(p, k > 1 || p[0] != '/' ? k : 1);
			if (e)
				return e;
		}
		p[n] = 0;
		rc = mkdir(p, 0777) == 0 ? 0 : errno;
	}
	if (rc) {
		struct stat st;
		if (stat(p, &st) == 0 && S_ISDIR(st.st_mode))
			rc = 0;
	}
	p[n] = c;
	return rc;
}

/* ------------------------------------------------------------------ interrupteur (propre au hub C) */

bool mh_vbs_reglage_texte(const char *s, size_t n, bool *enabled)
{
	json_error_t je;
	json_t *v = s ? json_loadb(s, n, 0, &je) : nullptr;
	const json_t *e = json_is_object(v) ? json_object_get(v, "enabled") : nullptr;
	bool ok = json_is_boolean(e);
	if (ok)
		*enabled = json_is_true(e);
	json_decref(v);
	return ok;
}

int mh_vbs_reglage_lire(mh_db *db, bool *enabled)
{
	const char *v[1] = {MH_VBSA_CLE};
	PGresult *q = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(q)) {
		out = 0;
		if (PQntuples(q) > 0 && !PQgetisnull(q, 0, 0)) {
			const char *s = PQgetvalue(q, 0, 0);
			out = mh_vbs_reglage_texte(s, strlen(s), enabled) ? 1 : -3;
		}
	}
	PQclear(q);
	return out;
}

/* Cache du programme : valeur, date de la dernière lecture réussie (horloge monotone). */
static pthread_mutex_t actif_mu = PTHREAD_MUTEX_INITIALIZER;
static bool actif_lu, actif_val;
static int64_t actif_quand;

static int64_t actif_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Valeur gardée encore fraîche : vrai et *v. */
static bool actif_frais(bool *v)
{
	pthread_mutex_lock(&actif_mu);
	bool f = actif_lu && actif_ms() - actif_quand < MH_VBSA_CACHE_MS;
	*v = actif_val;
	pthread_mutex_unlock(&actif_mu);
	return f;
}

static bool actif_garde(const mh_config *cfg)
{
	pthread_mutex_lock(&actif_mu);
	bool v = actif_lu ? actif_val : cfg->vbs_enabled;
	pthread_mutex_unlock(&actif_mu);
	return v;
}

bool mh_vbs_actif(mh_db *db, const mh_config *cfg)
{
	bool v;
	if (actif_frais(&v))
		return v;
	if (!db)
		return actif_garde(cfg);
	bool lu = false;
	int m = mh_vbs_reglage_lire(db, &lu);
	if (m == -2) /* base en échec : dernière valeur connue, relue au prochain appel */
		return actif_garde(cfg);
	v = m == 1 ? lu : cfg->vbs_enabled;
	pthread_mutex_lock(&actif_mu);
	bool avant = actif_lu ? actif_val : cfg->vbs_enabled;
	actif_lu = true;
	actif_val = v;
	actif_quand = actif_ms();
	pthread_mutex_unlock(&actif_mu);
	if (avant != v)
		mh_info("VBS %s (réglage %s)", v ? "allumé" : "éteint", m == 1 ? "de Vigie" : "VBS_ENABLE de départ");
	return v;
}

bool mh_vbs_actif_pool(struct mh_db_pool *pool, const mh_config *cfg)
{
	bool v;
	if (actif_frais(&v))
		return v;
	mh_db *db = pool ? mh_db_acquire(pool, 2000) : nullptr;
	v = mh_vbs_actif(db, cfg);
	if (db)
		mh_db_release(pool, db);
	return v;
}

void mh_vbs_actif_oublier(void)
{
	pthread_mutex_lock(&actif_mu);
	actif_quand = actif_ms() - MH_VBSA_CACHE_MS;
	pthread_mutex_unlock(&actif_mu);
}

/* Marqueur « actif.conf » du conteneur de vbsd : 1 réécrit, 0 inchangé (ou dossier absent, VBS
 * éteint), -1 et le message. */
static int marquer(const char *dir, bool actif, char *err, size_t el)
{
	struct stat st;
	if (!actif && stat(dir, &st) != 0 && errno == ENOENT)
		return 0;
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_puts(&m, actif ? "actif=1\n" : "actif=0\n");
	int r = write_if_changed(dir, MH_VBSA_MARQUEUR, &m, err, el);
	mh_buf_free(&m);
	if (r > 0)
		mh_info("vbsd %s : %s/%s écrit", actif ? "demandé" : "mis au repos", dir, MH_VBSA_MARQUEUR);
	return r;
}

int mh_vbs_sync(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	if (!mh_vbs_actif(db, cfg))
		return marquer(cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs", false, err, el) < 0 ? -1 : 0;
	mh_buf cache, coords;
	mh_buf_init(&cache, 0);
	mh_buf_init(&coords, 0);
	int rc = -1, lock = -1;
	mh_buf manifest;
	mh_buf_init(&manifest, 0);
	const char *dir = cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
	char d[4200];
	snprintf(d, sizeof d, "%s", dir);
	size_t dl = strlen(d);
	while (dl > 1 && d[dl - 1] == '/')
		d[--dl] = 0;
	int e = create_dir_all(d, dl);
	if (e) {
		io_err(e, err, el);
		goto out;
	}
	/* Sérialiser aussi le rendu pour éviter qu'un ancien rendu écrase le suivant. */
	lock = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (lock < 0 || flock(lock, LOCK_EX) != 0) {
		io_err(errno, err, el);
		goto out;
	}
	if (render(db, cfg, &cache, &coords, err, el) != 0)
		goto out;
	int a = write_if_changed(dir, "base_cache.json", &cache, err, el);
	if (a < 0)
		goto out;
	int b = write_if_changed(dir, "coordinates.json", &coords, err, el);
	if (b < 0)
		goto out;
	/* La date de génération du cache peut avoir été conservée. Empreinter les octets publiés. */
	char path[4200], text[512];
	mh_buf_free(&cache);
	mh_buf_free(&coords);
	mh_buf_init(&cache, 0);
	mh_buf_init(&coords, 0);
	if ((size_t)snprintf(path, sizeof path, "%s/base_cache.json", dir) >= sizeof path ||
	    read_text(path, &cache) != 0 ||
	    (size_t)snprintf(path, sizeof path, "%s/coordinates.json", dir) >= sizeof path ||
	    read_text(path, &coords) != 0 ||
	    mh_vbs_manifest(cache.data, cache.len, coords.data, coords.len, text) < 0) {
		snprintf(err, el, "impossible de contrôler la paire de fichiers VBS");
		goto out;
	}
	mh_buf_puts(&manifest, text);
	if (mh_buf_failed(&manifest)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	int published = write_if_changed(dir, "reference-manifest.json", &manifest, err, el);
	if (published < 0)
		goto out;
	if (a || b)
		mh_info("fichiers de vbsd régénérés (cache : %s, coordonnées : %s)", a ? "true" : "false",
			b ? "true" : "false");
	/* Marqueur après les fichiers : le conteneur démarre vbsd quand tout est là. */
	if (marquer(dir, true, err, el) < 0)
		goto out;
	rc = a || b || published ? 1 : 0;
out:
	if (lock >= 0)
		close(lock);
	mh_buf_free(&manifest);
	mh_buf_free(&cache);
	mh_buf_free(&coords);
	return rc;
}

/* sqlx::Error::Database affiché : « error returned from database: <message> at line <L> » (L :
 * ligne du source de PostgreSQL, champ « L » de l'erreur, quand il est donné). */
static void db_err(const PGresult *r, char *err, size_t el)
{
	const char *m = r ? PQresultErrorField(r, PG_DIAG_MESSAGE_PRIMARY) : nullptr;
	const char *l = r ? PQresultErrorField(r, PG_DIAG_SOURCE_LINE) : nullptr;
	if (!m)
		snprintf(err, el, "error returned from database: %s", r ? PQresultErrorMessage(r) : "base injoignable");
	else if (l)
		snprintf(err, el, "error returned from database: %s at line %s", m, l);
	else
		snprintf(err, el, "error returned from database: %s", m);
}

/* ------------------------------------------------------------------ import */

typedef struct {
	const char *k;
	size_t n;
	json_t *v;
} kv;

static int kv_cmp(const void *a, const void *b)
{
	const kv *x = a, *y = b;
	size_t m = x->n < y->n ? x->n : y->n;
	int c = m ? memcmp(x->k, y->k, m) : 0;
	return c ? c : (x->n > y->n) - (x->n < y->n);
}

/* Value::as_f64 */
static bool as_f64(const json_t *o, const char *k, double *out)
{
	const json_t *v = json_object_get(o, k);
	if (!json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static bool has_nul(const char *s, size_t n)
{
	return s && memchr(s, 0, n) != nullptr;
}

bool mh_vbs_source_ok(const json_t *m, double *x, double *y, double *z, const char **qs, size_t *ql, const char **fs,
		      size_t *fl)
{
	if (!json_is_object(m) || !as_f64(m, "x_m", x) || !as_f64(m, "y_m", y) || !as_f64(m, "z_m", z))
		return false;
	double r = sqrt(*x * *x + *y * *y + *z * *z);
	if (!(r >= 6300000.0 && r <= 6400000.0))
		return false;
	const json_t *q = json_object_get(m, "calculation_quality"), *fr = json_object_get(m, "reference_frame");
	*qs = json_is_string(q) ? json_string_value(q) : nullptr;
	*ql = *qs ? json_string_length(q) : 0;
	*fs = json_is_string(fr) ? json_string_value(fr) : nullptr;
	*fl = *fs ? json_string_length(fr) : 0;
	return !(*qs && *ql == 27 && !memcmp(*qs, "EXPLORATORY_GLOBAL_BASELINE", 27));
}

int mh_vbs_import(mh_db *db, const json_t *doc, const char *name, size_t name_len, int64_t by, int64_t *applied, json_t *unknown,
		  json_t *refused, char *err, size_t el)
{
	const json_t *src = json_is_object(doc) ? json_object_get(doc, "sources") : nullptr;
	*applied = 0;
	if (!json_is_object(src)) {
		snprintf(err, el, "le document n'a pas d'objet « sources »");
		return -1;
	}
	PGresult *known = mh_q(db, SQL_VBS_IMPORT_KNOWN, 0, nullptr, nullptr);
	if (!mh_db_ok(known)) {
		db_err(known, err, el);
		PQclear(known);
		return -1;
	}
	size_t n = json_object_size(src), i = 0;
	kv *a = calloc(n ? n : 1, sizeof *a);
	int rc = -1;
	bool tx = false;
	if (!a) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	{
		const char *key;
		size_t kl;
		json_t *val;
		json_object_keylen_foreach((json_t *)src, key, kl, val)
		{
			a[i++] = (kv){key, kl, val};
		}
	}
	qsort(a, n, sizeof *a, kv_cmp);
	if (mh_db_begin(db) != 0) {
		snprintf(err, el, "error returned from database: BEGIN");
		goto out;
	}
	tx = true;
	for (i = 0; i < n; i++) {
		const json_t *m = a[i].v;
		double x, y, z;
		json_t *ks = json_stringn(a[i].k, a[i].n);
		if (!ks) {
			snprintf(err, el, "mémoire");
			goto out;
		}
		const char *qs, *fs;
		size_t ql, fl;
		if (!mh_vbs_source_ok(m, &x, &y, &z, &qs, &ql, &fs, &fl)) {
			json_array_append_new(refused, ks);
			continue;
		}
		bool is_known = false;
		for (int k = 0; k < PQntuples(known) && !is_known; k++) {
			const char *km = PQgetvalue(known, k, 0);
			is_known = strlen(km) == a[i].n && !memcmp(km, a[i].k, a[i].n);
		}
		if (!is_known)
			json_array_append(unknown, ks);
		json_decref(ks);
		/* Texte lié par sqlx contenant un octet nul : PostgreSQL le refuse. */
		if (has_nul(a[i].k, a[i].n) || has_nul(qs, ql) || has_nul(fs, fl) ||
		    has_nul(name, name_len)) {
			/* sqlx lie le texte tel quel et PostgreSQL le refuse (report_invalid_encoding) ;
			 * libpq ne transmet pas d'octet nul : la même erreur est obtenue de PostgreSQL
			 * (même fonction, donc même message et même ligne « L »). */
			PGresult *e = mh_q(db, "SELECT convert_from('\\x00'::bytea, 'UTF8')", 0, nullptr, nullptr);
			db_err(e, err, el);
			PQclear(e);
			goto out;
		}
		char xs[40], ys[40], zs[40], bys[32];
		f64s(x, xs);
		f64s(y, ys);
		f64s(z, zs);
		snprintf(bys, sizeof bys, "%" PRId64, by);
		char *mp = strndup(a[i].k, a[i].n);
		if (!mp) {
			snprintf(err, el, "mémoire");
			goto out;
		}
		const char *v[8] = {mp, xs, ys, zs, fs, qs, name, bys};
		static const unsigned t[8] = {OID_TEXT, OID_FLOAT8, OID_FLOAT8, OID_FLOAT8, OID_TEXT, OID_TEXT, OID_TEXT, OID_INT8};
		PGresult *ins = mh_qt(db, SQL_VBS_IMPORT_UPSERT, 8, v, nullptr, t);
		free(mp);
		if (!mh_db_ok(ins)) {
			db_err(ins, err, el);
			PQclear(ins);
			goto out;
		}
		PQclear(ins);
		(*applied)++;
	}
	if (mh_db_commit(db) != 0) {
		snprintf(err, el, "error returned from database: COMMIT");
		goto out;
	}
	tx = false;
	rc = 0;
out:
	if (tx)
		mh_db_rollback(db);
	free(a);
	PQclear(known);
	return rc;
}

/* ------------------------------------------------------------------ vbsd --decide */

void mh_vbs_decision_free(mh_vbs_decision *d)
{
	free(d->tile);
	free(d->rule);
	free(d->reason);
	free(d->raw);
	free(d->master);
	free(d->recipe);
	free(d->backup);
	free(d->test);
	json_decref(d->bases);
	memset(d, 0, sizeof *d);
}

/* s.trim().parse::<f64>().ok() */
static bool num(word w, double *out)
{
	size_t a, l;
	mh_trim_unicode(w.p, w.n, &a, &l);
	return mh_parse_f64(w.p + a, l, out) == nullptr;
}

/* str::parse::<i64>() */
static bool parse_i64(word w, int64_t *out)
{
	const char *s = w.p;
	size_t n = w.n, i = 0;
	if (n == 0)
		return false;
	bool neg = false;
	if (s[0] == '+' || s[0] == '-') {
		neg = s[0] == '-';
		i = 1;
		if (n == 1)
			return false;
	}
	uint64_t v = 0, lim = neg ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		if (ckd_mul(&v, v, (uint64_t)10) || ckd_add(&v, v, (uint64_t)(s[i] - '0')) || v > lim)
			return false;
	}
	*out = neg ? (v == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)v) : (int64_t)v;
	return true;
}

static bool starts(const char *s, size_t n, const char *p)
{
	size_t l = strlen(p);
	return n >= l && !memcmp(s, p, l);
}

/* Première occurrence de `p` (pl octets) dans s[0..n) ; -1 si absente. */
static long find(const char *s, size_t n, const char *p, size_t pl)
{
	if (pl == 0)
		return 0;
	for (size_t i = 0; i + pl <= n; i++)
		if (!memcmp(s + i, p, pl))
			return (long)i;
	return -1;
}

static long rfind(const char *s, size_t n, const char *p)
{
	size_t pl = strlen(p);
	for (size_t i = n >= pl ? n - pl + 1 : 0; i-- > 0;)
		if (!memcmp(s + i, p, pl))
			return (long)i;
	return -1;
}

static json_t *jtrim(const char *s, size_t n)
{
	size_t a, l;
	mh_trim_unicode(s, n, &a, &l);
	return json_stringn(s + a, l);
}

/* split_rec_role */
static void split_rec_role(const char *t, size_t n, json_t **rec, json_t **role)
{
	static const char *const ROLES[] = {"master", "aux", "unused", "usable", "candidate"};
	long i = find(t, n, " GATED: ", 8);
	if (i < 0)
		i = find(t, n, " backup (", 9);
	if (i >= 0) {
		*rec = jtrim(t, (size_t)i);
		*role = jtrim(t + i, n - (size_t)i);
		return;
	}
	for (size_t k = 0; k < 5; k++) {
		size_t rl = strlen(ROLES[k]);
		if (n >= rl && !memcmp(t + n - rl, ROLES[k], rl)) {
			size_t hl = n - rl;
			if (hl > 0 && t[hl - 1] == ' ') {
				*rec = jtrim(t, hl);
				*role = json_string(ROLES[k]);
				return;
			}
		}
	}
	*rec = jtrim(t, n);
	*role = json_string("");
}

static void set_str(char **dst, const char *s, size_t n)
{
	free(*dst);
	*dst = strndup(s, n);
}

int mh_vbs_parse_decide(const char *out, size_t n, mh_vbs_decision *d)
{
	memset(d, 0, sizeof *d);
	d->raw = strndup(out, n);
	d->tile = strdup("");
	d->rule = strdup("");
	d->reason = strdup("");
	d->bases = json_array();
	if (!d->raw || !d->tile || !d->rule || !d->reason || !d->bases)
		return -1;
	size_t i = 0;
	while (i < n) {
		const char *e = memchr(out + i, '\n', n - i);
		size_t ll = e ? (size_t)(e - (out + i)) : n - i;
		const char *l = out + i;
		i += ll + (e ? 1 : 0);
		if (ll && l[ll - 1] == '\r')
			ll--;
		trim_end(l, &ll);
		word w[512];
		if (starts(l, ll, "tile ")) {
			size_t k = split_ws(l + 5, ll - 5, w, 512);
			set_str(&d->tile, k ? w[0].p : "", k ? w[0].n : 0);
			for (size_t j = 0; j < k; j++) {
				double v;
				if (w[j].n == 5 && !memcmp(w[j].p, "staid", 5)) {
					d->has_staid = j + 1 < k && parse_i64(w[j + 1], &d->staid);
				} else if (w[j].n == 6 && !memcmp(w[j].p, "centre", 6)) {
					d->has_clat = j + 1 < k && num(w[j + 1], &v);
					if (d->has_clat)
						d->centre_lat = v;
					d->has_clon = j + 2 < k && num(w[j + 2], &v);
					if (d->has_clon)
						d->centre_lon = v;
				} else if (w[j].n == 1 && w[j].p[0] == 'h') {
					d->has_h = j + 1 < k && num(w[j + 1], &v);
					if (d->has_h)
						d->h = v;
				}
			}
		} else if (starts(l, ll, "  ") && !(ll > 2 && l[2] == ' ')) {
			const char *rest = l + 2;
			size_t rl = ll - 2;
			size_t k = split_ws(rest, rl, w, 2);
			word mp = k > 0 ? w[0] : (word){"", 0}, fr = k > 1 ? w[1] : (word){"", 0};
			long at = find(rest, rl, fr.p, fr.n);
			size_t after = at >= 0 ? (size_t)at + fr.n : rl;
			size_t a, tl;
			mh_trim_unicode(rest + after, rl - after, &a, &tl);
			json_t *rec = nullptr, *role = nullptr;
			split_rec_role(rest + after + a, tl, &rec, &role);
			if (mp.n && fr.n) {
				json_t *b = json_pack("{s:s%, s:s%, s:o, s:o}", "mp", mp.p, mp.n, "frame", fr.p, fr.n, "rec", rec,
						      "role", role);
				if (!b || json_array_append_new(d->bases, b) != 0)
					return -1;
			} else {
				json_decref(rec);
				json_decref(role);
			}
		} else if (starts(l, ll, "cluster: master ")) {
			const char *rest = l + 16;
			size_t rl = ll - 16;
			word parts[4];
			size_t np = 0, s0 = 0;
			for (size_t j = 0; j <= rl && np < 4; j++) {
				if (j == rl || (j + 2 <= rl && rest[j] == ',' && rest[j + 1] == ' ')) {
					parts[np++] = (word){rest + s0, j - s0};
					s0 = j + 2;
					if (j < rl)
						j++;
				}
			}
			set_str(&d->master, parts[0].p, parts[0].n);
			d->has_naux = false;
			if (np > 1) {
				size_t k = split_ws(parts[1].p, parts[1].n, w, 1);
				d->has_naux = k == 1 && parse_i64(w[0], &d->naux);
			}
			d->has_longest = false;
			if (np > 2 && starts(parts[2].p, parts[2].n, "longest baseline ")) {
				size_t k = split_ws(parts[2].p + 17, parts[2].n - 17, w, 1);
				d->has_longest = k == 1 && num(w[0], &d->longest_km);
			}
			d->has_hull = np > 3;
			if (np > 3) {
				/* le 4ᵉ morceau s'arrête au ", " suivant (split) */
				size_t a, tl;
				mh_trim_unicode(parts[3].p, parts[3].n, &a, &tl);
				d->inside_hull = tl == 11 && !memcmp(parts[3].p + a, "inside hull", 11);
			}
		} else if (starts(l, ll, "distances: ")) {
			word fields[5];
			if (split_ws(l + 11, ll - 11, fields, 5) == 5 && num(fields[0], &d->rover_base_km) &&
			    num(fields[1], &d->rover_family_km) && num(fields[2], &d->rover_virtual_km) &&
			    num(fields[3], &d->cluster_radius_km) && fields[4].n < sizeof d->selected_family) {
				d->has_distances = true;
				snprintf(d->selected_family, sizeof d->selected_family, "%.*s", (int)fields[4].n, fields[4].p);
			}
		} else if (starts(l, ll, "recipe: ")) {
			set_str(&d->recipe, l + 8, ll - 8);
		} else if (starts(l, ll, "geometry: ")) {
			const char *rest = l + 10;
			size_t rl = ll - 10, s0 = 0;
			for (size_t j = 0; j <= rl; j++) {
				if (!(j == rl || (j + 2 <= rl && rest[j] == ',' && rest[j + 1] == ' ')))
					continue;
				size_t k = split_ws(rest + s0, j - s0, w, 2);
				double v;
				bool ok;
				if (k >= 1 && w[0].n == 13 && !memcmp(w[0].p, "extrapolation", 13)) {
					ok = k > 1 && num(w[1], &v);
					d->has_extra = ok;
					if (ok)
						d->extrapolation_km = v;
				} else if (k >= 1 && w[0].n == 8 && !memcmp(w[0].p, "leverage", 8)) {
					ok = k > 1 && num(w[1], &v);
					d->has_leverage = ok;
					if (ok)
						d->leverage = v;
				} else if (k >= 1 && w[0].n == 6 && !memcmp(w[0].p, "master", 6)) {
					ok = k > 1 && num(w[1], &v);
					d->has_master_km = ok;
					if (ok)
						d->master_km = v;
				}
				s0 = j + 2;
				if (j < rl)
					j++;
			}
		} else if (starts(l, ll, "backup: ")) {
			set_str(&d->backup, l + 8, ll - 8);
		} else if (starts(l, ll, "test: ")) {
			set_str(&d->test, l + 6, ll - 6);
		} else if (ll && l[0] == 'R' && (find(l, ll, " SERVE: ", 8) >= 0 || find(l, ll, " 404: ", 6) >= 0)) {
			const char *sp = memchr(l, ' ', ll);
			size_t rul = sp ? (size_t)(sp - l) : ll;
			const char *rest = sp ? sp + 1 : l + ll;
			size_t rl = sp ? ll - rul - 1 : 0;
			set_str(&d->rule, l, rul);
			d->served = starts(rest, rl, "SERVE");
			long c = find(rest, rl, ": ", 2);
			const char *reason = c >= 0 ? rest + c + 2 : "";
			size_t rsl = c >= 0 ? rl - (size_t)c - 2 : 0;
			long nb = rfind(reason, rsl, " (nearest base ");
			if (nb >= 0) {
				set_str(&d->reason, reason, (size_t)nb);
				size_t k = split_ws(reason + nb + 15, rsl - (size_t)nb - 15, w, 1);
				d->has_nearest = k == 1 && num(w[0], &d->nearest_km);
			} else {
				set_str(&d->reason, reason, rsl);
			}
			if (!d->reason)
				return -1;
			if (!strcmp(d->reason, "no bases in range") || (d->has_nearest && d->nearest_km == 0.0))
				d->has_nearest = false;
		}
		if (!d->tile || !d->rule)
			return -1;
	}
	return 0;
}

json_t *mh_vbs_decision_json(const mh_vbs_decision *d)
{
#define OPT_F(h, v) ((h) ? jf64(v) : json_null())
	return json_pack("{s:s, s:o, s:o, s:o, s:o, s:s, s:b, s:s, s:o, s:O, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, "
			 "s:o, s:o, s:s, s:o, s:o, s:o, s:o, s:o}",
			 "tile", d->tile, "staid", d->has_staid ? json_integer((json_int_t)d->staid) : json_null(),
			 "centre_lat", OPT_F(d->has_clat, d->centre_lat), "centre_lon", OPT_F(d->has_clon, d->centre_lon),
			 "h", OPT_F(d->has_h, d->h), "rule", d->rule, "served", d->served, "reason", d->reason,
			 "nearest_km", OPT_F(d->has_nearest, d->nearest_km), "bases", d->bases, "master",
			 jstr_or_null(d->master), "naux", d->has_naux ? json_integer((json_int_t)d->naux) : json_null(),
			 "longest_km", OPT_F(d->has_longest, d->longest_km), "inside_hull",
			 d->has_hull ? json_boolean(d->inside_hull) : json_null(), "recipe", jstr_or_null(d->recipe),
			 "extrapolation_km", OPT_F(d->has_extra, d->extrapolation_km), "leverage",
			 OPT_F(d->has_leverage, d->leverage), "master_km", OPT_F(d->has_master_km, d->master_km), "backup",
			 jstr_or_null(d->backup), "test", jstr_or_null(d->test), "raw", d->raw,
			 "rover_base_km", OPT_F(d->has_distances && d->rover_base_km >= 0, d->rover_base_km),
			 "rover_family_km", OPT_F(d->has_distances && d->rover_family_km >= 0, d->rover_family_km),
			 "rover_virtual_km", OPT_F(d->has_distances, d->rover_virtual_km),
			 "cluster_radius_km", OPT_F(d->has_distances && d->cluster_radius_km >= 0, d->cluster_radius_km),
			 "selected_family", d->has_distances && d->served ? json_string(d->selected_family) : json_null());
#undef OPT_F
}

bool mh_vbs_bin_ok(const mh_config *cfg)
{
	struct stat st;
	return cfg->vbsd_bin && stat(cfg->vbsd_bin, &st) == 0 && S_ISREG(st.st_mode) && access(cfg->vbsd_bin, X_OK) == 0;
}

/* String::from_utf8_lossy (U+FFFD par sous-suite invalide maximale). */
static void lossy(const unsigned char *s, size_t n, mh_buf *out)
{
	size_t i = 0;
	while (i < n) {
		unsigned char c = s[i];
		if (c < 0x80) {
			mh_buf_putc(out, (char)c);
			i++;
			continue;
		}
		size_t need = 0;
		unsigned char lo = 0x80, hi = 0xbf;
		if (c >= 0xc2 && c <= 0xdf)
			need = 1;
		else if (c >= 0xe0 && c <= 0xef) {
			need = 2;
			if (c == 0xe0)
				lo = 0xa0;
			if (c == 0xed)
				hi = 0x9f;
		} else if (c >= 0xf0 && c <= 0xf4) {
			need = 3;
			if (c == 0xf0)
				lo = 0x90;
			if (c == 0xf4)
				hi = 0x8f;
		} else {
			mh_buf_puts(out, "\xef\xbf\xbd");
			i++;
			continue;
		}
		size_t k = 1;
		for (; k <= need && i + k < n; k++) {
			unsigned char b = s[i + k], l = k == 1 ? lo : 0x80, h = k == 1 ? hi : 0xbf;
			if (b < l || b > h)
				break;
		}
		if (k == need + 1) {
			mh_buf_put(out, (const char *)s + i, need + 1);
			i += need + 1;
		} else {
			mh_buf_puts(out, "\xef\xbf\xbd");
			i += k;
		}
	}
}

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Sortie plafonnée (16 Mio par flux) : au-delà, le programme est arrêté (le Rust lit sans borne). */
#define DECIDE_MAX ((size_t)16 * 1024 * 1024)

/* tokio::process::Command::output() avec 20 s au plus (kill_on_drop) : 0 et les deux sorties,
 * ou -1 et l'erreur. *code : code de sortie, ou INT32_MIN (tué par un signal : code() == None). */
static int run(char *const argv[], mh_buf *o, mh_buf *e, int *code, char *err, size_t el)
{
	int po[2] = {-1, -1}, pe[2] = {-1, -1};
	int rc = -1;
	pid_t pid = -1;
	posix_spawn_file_actions_t fa;
	posix_spawnattr_t at;
	bool fa_ok = false, at_ok = false;
	if (pipe(po) != 0 || pipe(pe) != 0) {
		io_err(errno, err, el);
		goto out;
	}
	fcntl(po[0], F_SETFD, FD_CLOEXEC);
	fcntl(pe[0], F_SETFD, FD_CLOEXEC);
	fcntl(po[1], F_SETFD, FD_CLOEXEC);
	fcntl(pe[1], F_SETFD, FD_CLOEXEC);
	if (posix_spawn_file_actions_init(&fa) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	fa_ok = true;
	if (posix_spawnattr_init(&at) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	at_ok = true;
	/* Environnement réduit à la recherche des programmes et au fuseau. */
	char *env[3] = {nullptr};
	size_t ne = 0;
	for (char **v = environ; v && *v; v++)
		if (ne < 2 && (!strncmp(*v, "PATH=", 5) || !strncmp(*v, "TZ=", 3)))
			env[ne++] = *v;
	sigset_t none, def;
	sigemptyset(&none);
	sigemptyset(&def);
	sigaddset(&def, SIGPIPE);
	if (posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0) != 0 ||
	    posix_spawn_file_actions_adddup2(&fa, po[1], 1) != 0 || posix_spawn_file_actions_adddup2(&fa, pe[1], 2) != 0 ||
	    /* Rien d'autre n'est hérité par vbsd : sockets des clients, base, tubes des autres
	     * lancements en cours dans les autres fils (P-11). */
	    posix_spawn_file_actions_addclosefrom_np(&fa, 3) != 0 ||
	    posix_spawnattr_setsigmask(&at, &none) != 0 || posix_spawnattr_setsigdefault(&at, &def) != 0 ||
	    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	int sr = posix_spawn(&pid, argv[0], &fa, &at, argv, env);
	if (sr != 0) {
		pid = -1;
		io_err(sr, err, el);
		goto out;
	}
	close(po[1]);
	close(pe[1]);
	po[1] = pe[1] = -1;
	int64_t deadline = mono_ms() + 20000;
	bool oeof = false, eeof = false, done = false;
	int status = 0;
	while (!done) {
		int64_t left = deadline - mono_ms();
		if (left <= 0) {
			snprintf(err, el, "deadline has elapsed");
			goto out;
		}
		if (!oeof || !eeof) {
			struct pollfd pf[2] = {{.fd = oeof ? -1 : po[0], .events = POLLIN},
					       {.fd = eeof ? -1 : pe[0], .events = POLLIN}};
			int pr = poll(pf, 2, (int)(left > 1000 ? 1000 : left));
			if (pr < 0 && errno != EINTR) {
				io_err(errno, err, el);
				goto out;
			}
			for (int k = 0; k < 2 && pr > 0; k++) {
				if (!(pf[k].revents & (POLLIN | POLLHUP | POLLERR)))
					continue;
				char b[8192];
				ssize_t got = read(pf[k].fd, b, sizeof b);
				if (got < 0 && errno == EINTR)
					continue;
				mh_buf *dst = k == 0 ? o : e;
				if (got <= 0) {
					if (k == 0)
						oeof = true;
					else
						eeof = true;
				} else if (dst->len + (size_t)got > DECIDE_MAX) {
					snprintf(err, el, "sortie de vbsd de plus de 16 Mio");
					goto out;
				} else
					mh_buf_put(dst, b, (size_t)got);
			}
			continue;
		}
		pid_t w = waitpid(pid, &status, WNOHANG);
		if (w == pid) {
			done = true;
			pid = -1;
		} else if (w < 0 && errno != EINTR) {
			io_err(errno, err, el);
			goto out;
		} else {
			struct timespec ts = {0, 5000000};
			nanosleep(&ts, nullptr);
		}
	}
	*code = WIFEXITED(status) ? WEXITSTATUS(status) : INT32_MIN;
	rc = mh_buf_failed(o) || mh_buf_failed(e) ? -1 : 0;
	if (rc)
		snprintf(err, el, "mémoire");
out:
	if (pid > 0) {
		kill(pid, SIGKILL);
		while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR)
			;
	}
	for (int k = 0; k < 2; k++) {
		if (po[k] >= 0)
			close(po[k]);
		if (pe[k] >= 0)
			close(pe[k]);
	}
	if (fa_ok)
		posix_spawn_file_actions_destroy(&fa);
	if (at_ok)
		posix_spawnattr_destroy(&at);
	return rc;
}

bool mh_vbs_zones_en_service(const mh_config *cfg, char *chemin, size_t n)
{
	const char *b = cfg->vbsd_etat;
	if (!b || !*b)
		return false;
	const char *s = strrchr(b, '/');
	int dl = s ? (int)(s - b) : 1;
	if ((size_t)snprintf(chemin, n, "%.*s/zones-en-service.txt", dl, s ? b : ".") >= n)
		return false;
	struct stat st;
	return lstat(chemin, &st) == 0 && S_ISREG(st.st_mode);
}

int mh_vbs_decide(const mh_config *cfg, double lat, double lon, mh_vbs_decision *d, char *err, size_t el)
{
	memset(d, 0, sizeof *d);
	if (!cfg->vbsd_bin) {
		snprintf(err, el, "vbsd n'est pas disponible dans ce conteneur (VBSD_BIN)");
		return -1;
	}
	struct stat st;
	/* « absent » seulement si le chemin n'existe pas : un vbsd présent mais pas exécutable (ou un
	 * dossier) est lancé comme par le Rust, et l'échec dit pourquoi (Permission denied). */
	if (stat(cfg->vbsd_bin, &st) != 0) {
		snprintf(err, el, "vbsd absent : %s", cfg->vbsd_bin);
		return -1;
	}
	const char *dir = cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
	/* Le superviseur publie le lien après acquittement. Résoudre sa cible une seule
	 * fois pour garder les deux fichiers et la politique de la même génération. */
	const char *etat = cfg->vbsd_etat ? cfg->vbsd_etat : cfg->vbsd_bin;
	const char *slash = strrchr(etat, '/');
	int dl = slash ? (int)(slash - etat) : 1;
	const char *root = slash ? etat : ".";
	char link[4200], target[96], applied[4200], cache[4200], coords[4200], flag[4200];
	bool hull = false;
	if ((size_t)snprintf(link, sizeof link, "%.*s/applied", dl, root) >= sizeof link)
		goto bad_pair;
	ssize_t len = readlink(link, target, sizeof target - 1);
	if (len >= 0) {
		target[len] = 0;
		if (len != 68 || strncmp(target, "ref-", 4) || strspn(target + 4, "0123456789abcdef") != 64 ||
		    (size_t)snprintf(applied, sizeof applied, "%.*s/%s", dl, root, target) >= sizeof applied ||
		    (size_t)snprintf(flag, sizeof flag, "%s/inside-hull", applied) >= sizeof flag)
			goto bad_pair;
		dir = applied;
		hull = stat(flag, &st) == 0;
	} else if (errno != ENOENT ||
		   (size_t)snprintf(flag, sizeof flag, "%.*s/supervised", dl, root) >= sizeof flag ||
		   stat(flag, &st) == 0) {
		goto bad_pair;
	}
	if ((size_t)snprintf(cache, sizeof cache, "%s/base_cache.json", dir) >= sizeof cache ||
	    (size_t)snprintf(coords, sizeof coords, "%s/coordinates.json", dir) >= sizeof coords)
		goto bad_pair;
	if (stat(cache, &st) != 0 || stat(coords, &st) != 0) {
bad_pair:
		snprintf(err, el, "fichiers de vbsd non encore générés");
		return -1;
	}
	char la[64], lo[64];
	snprintf(la, sizeof la, "%.6f", lat);
	snprintf(lo, sizeof lo, "%.6f", lon);
	char *argv[] = {cfg->vbsd_bin, "--cache", cache, "--coords", coords, "--tiles",
			cfg->vbs_tiles ? cfg->vbs_tiles : "hex", "--decide", la, lo, nullptr, nullptr, nullptr};
	/* Propre au hub C : zones de vbsd en service (copie faite par son conteneur au démarrage,
	 * dans son dossier d'état ; vbs_zones.h) : le même fichier que le service, sinon la tuile diffère. */
	char zones[4200];
	if (hull)
		argv[10] = "--require-inside-hull";
	if (len < 0 && mh_vbs_zones_en_service(cfg, zones, sizeof zones)) {
		argv[7] = "--zones";
		argv[8] = zones;
		argv[9] = "--decide";
		argv[10] = la;
		argv[11] = lo;
	}
	mh_buf o, e, so;
	mh_buf_init(&o, 0);
	mh_buf_init(&e, 0);
	mh_buf_init(&so, 0);
	int code = 0, rc = -1;
	if (run(argv, &o, &e, &code, err, el) != 0)
		goto out;
	lossy((const unsigned char *)(o.data ? o.data : ""), o.len, &so);
	if (mh_buf_failed(&so)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	size_t a, tl;
	mh_trim_unicode(so.data ? so.data : "", so.len, &a, &tl);
	if (tl == 0) {
		mh_buf se, last;
		mh_buf_init(&se, 0);
		mh_buf_init(&last, 0);
		lossy((const unsigned char *)(e.data ? e.data : ""), e.len, &se);
		/* stderr.lines().last() */
		const char *s = se.data ? se.data : "";
		size_t n = se.len;
		if (n && s[n - 1] == '\n')
			n--;
		size_t b = n;
		while (b > 0 && s[b - 1] != '\n')
			b--;
		size_t ln = n - b;
		if (ln && s[b + ln - 1] == '\r')
			ln--;
		char cs[32];
		if (code == INT32_MIN)
			snprintf(cs, sizeof cs, "None");
		else
			snprintf(cs, sizeof cs, "Some(%d)", code);
		snprintf(err, el, "vbsd --decide sans réponse (code %s) : %.*s", cs, (int)ln, s + b);
		mh_buf_free(&se);
		mh_buf_free(&last);
		goto out;
	}
	if (mh_vbs_parse_decide(so.data, so.len, d) != 0) {
		mh_vbs_decision_free(d);
		snprintf(err, el, "mémoire");
		goto out;
	}
	rc = 0;
out:
	mh_buf_free(&o);
	mh_buf_free(&e);
	mh_buf_free(&so);
	return rc;
}

/* ------------------------------------------------------------------ couverture */

/* Intervalles de longitude couverts à la latitude courante. */
typedef struct { double debut, fin; } bande_vbs;
static int ordre_bandes(const void *p, const void *q)
{
	const bande_vbs *a = p, *b = q;
	return (a->debut > b->debut) - (a->debut < b->debut);
}

/* Les lignes de la grille sont ordonnées par latitude puis longitude. */
static bool dans_grille(const double *v, size_t n, double la, double lo, double rayon)
{
	size_t i = 0, fin = n;
	while (i < fin) {
		size_t m = i + (fin - i) / 2;
		if (v[2*m] < la - rayon)
			i = m + 1;
		else
			fin = m;
	}
	while (i < n && v[2*i] <= la + rayon) {
		double lat = v[2*i], dy = lat - la;
		double dx = sqrt(fmax(0, rayon*rayon - dy*dy)) / cos(gc_to_radians(lat));
		size_t debut = i;
		fin = n;
		/* Chercher le premier point à droite du bord gauche de cette bande. */
		while (debut < fin) {
			size_t m = debut + (fin - debut) / 2;
			if (v[2*m] == lat && v[2*m+1] < lo - dx)
				debut = m + 1;
			else
				fin = m;
		}
		if (debut < n && v[2*debut] == lat && v[2*debut+1] <= lo + dx)
			return true;
		i = debut;
		fin = n;
		while (i < fin) {
			size_t m = i + (fin - i) / 2;
			if (v[2*m] == lat)
				i = m + 1;
			else
				fin = m;
		}
	}
	return false;
}

static int ordre_centres(const void *p, const void *q)
{
	const bande_vbs *a = p, *b = q;
	int r = ordre_bandes(a, b);
	return r ? r : (a->fin > b->fin) - (a->fin < b->fin);
}

int mh_vbs_coverage_grid(const double *pts, size_t npts, double step_km, double margin_km, double **out, size_t *nout)
{
	*out = nullptr;
	*nout = 0;
	if (npts == 0)
		return 0;
	double lat0 = 90.0, lat1 = -90.0, lon0 = 180.0;
	for (size_t i = 0; i < npts; i++) {
		lat0 = fmin(lat0, pts[2 * i]);
		lat1 = fmax(lat1, pts[2 * i]);
		lon0 = fmin(lon0, pts[2 * i + 1]);
	}
	double dlat = margin_km / 111.2;
	lat0 = fmax(lat0 - dlat, -85.0);
	lat1 = fmin(lat1 + dlat, 85.0);
	if (!isfinite(step_km) || step_km <= 0 || !isfinite(margin_km) || margin_km < 0)
		return -2;
	double mid = fmax(cos(gc_to_radians((lat0 + lat1) / 2.0)), 0.1);
	lon0 -= margin_km / (111.2 * mid);
	double step_lat = step_km / 111.2;
	size_t cap = 0, n = 0;
	double *v = nullptr;
	bande_vbs *bandes = calloc(npts, sizeof *bandes);
	if (!bandes || 360.0 + step_lat == 360.0) {
		free(bandes);
		return 360.0 + step_lat == 360.0 ? -2 : -1;
	}
	for (double la = lat0; la <= lat1; la += step_lat) {
		double lat = round(la * 1e5) / 1e5;
		double coslat = cos(gc_to_radians(lat));
		double pas = step_km / (111.2 * fmax(coslat, 0.1));
		size_t nb = 0;
		for (size_t i = 0; i < npts; i++) {
			double dy = lat - pts[2*i];
			if (fabs(dy) > dlat)
				continue;
			double dx = sqrt(fmax(0, dlat*dlat - dy*dy)) / coslat;
			double centre = pts[2*i+1];
			bandes[nb++] = (bande_vbs){centre - dx, centre + dx};
		}
		qsort(bandes, nb, sizeof *bandes, ordre_bandes);
		double precedent = -INFINITY;
		for (size_t i = 0; i < nb; i++) {
			double debut = bandes[i].debut, fin = bandes[i].fin;
			while (i + 1 < nb && bandes[i+1].debut <= fin)
				fin = fmax(fin, bandes[++i].fin);
			double lo = lon0 + floor((debut - lon0) / pas) * pas;
			for (; lo <= fin + 0.000005; lo += pas) {
				double lon = round(lo * 1e5) / 1e5;
				if (lon < debut || lon > fin || lon <= precedent)
					continue;
				if (n == cap) {
					size_t nc = cap ? cap * 2 : 256;
					double *nv = nc <= 4000000 ? realloc(v, nc * 2 * sizeof *nv) : nullptr;
					if (!nv) {
						free(bandes);
						free(v);
						return nc > 4000000 ? -3 : -1;
					}
					v = nv;
					cap = nc;
				}
				v[2*n] = lat;
				v[2*n+1] = precedent = lon;
				n++;
			}
		}
	}
	/* Un pas supérieur au rayon peut laisser une base sans aucune tuile.
	 * Ne modifier que ces trous. Trier les centres arrondis avant de les dédupliquer. */
	size_t manquants = 0;
	for (size_t j = 0; j < npts; j++) {
		double la = pts[2*j], lo = pts[2*j+1];
		if (!dans_grille(v, n, la, lo, dlat))
			bandes[manquants++] = (bande_vbs){round(la*1e5)/1e5, round(lo*1e5)/1e5};
	}
	qsort(bandes, manquants, sizeof *bandes, ordre_centres);
	for (size_t j = 0; j < manquants; j++) {
		if (j && !ordre_centres(&bandes[j-1], &bandes[j]))
			continue;
		if (n == cap) {
			size_t nc = cap ? cap * 2 : 256;
			double *nv = nc <= 4000000 ? realloc(v, nc * 2 * sizeof *nv) : nullptr;
			if (!nv) {
				free(bandes);
				free(v);
				return nc > 4000000 ? -3 : -1;
			}
			v = nv;
			cap = nc;
		}
		v[2*n] = bandes[j].debut;
		v[2*n+1] = bandes[j].fin;
		n++;
	}
	free(bandes);
	*out = v;
	*nout = n;
	return 0;
}

/* Drapeau « vbsd à relancer » dans le dossier privé du hub (prive.h ; audit de décembre 2026,
 * P-08), pas dans celui du caster qu'un autre conteneur écrit. */
void mh_vbs_refresh_set(const mh_config *cfg)
{
	char p[4200];
	if (mh_prive_chemin(cfg, "vbs-refresh", p, sizeof p) != 0)
		return;
	int fd = open(p, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd >= 0)
		close(fd);
}

bool mh_vbs_refresh_take(const mh_config *cfg)
{
	char p[4200];
	return mh_prive_chemin(cfg, "vbs-refresh", p, sizeof p) == 0 && mh_prive_present(p) && unlink(p) == 0;
}

static atomic_bool aborted;

void mh_vbs_abort(void)
{
	atomic_store(&aborted, true);
}

void mh_vbs_loop_free(mh_vbs_loop *l)
{
	free(l->last_sig);
	l->last_sig = nullptr;
}

/* vbs::compute_coverage : (tuiles, servies), ou -1 et l'erreur. */
static int compute(mh_db *db, const mh_config *cfg, size_t *nt, size_t *ns, char *err, size_t el)
{
	mh_vbs_views views;
	if (mh_vbs_bases(db, cfg, &views, err, el) != 0)
		return -1;
	int rc = mh_vbs_calculer(db, cfg, &views, mh_vbs_decide, nt, ns, err, el);
	mh_vbs_views_free(&views);
	return rc;
}

int mh_vbs_calculer(mh_db *db, const mh_config *cfg, const mh_vbs_views *bases,
		    int (*decider)(const mh_config *, double, double, mh_vbs_decision *, char *, size_t),
		    size_t *nt, size_t *ns, char *err, size_t el)
{
	const mh_vbs_views views = *bases;
	bool transaction = false;
	double *pts = calloc(views.n ? views.n * 2 : 2, sizeof *pts), *grid = nullptr;
	size_t np = 0, ng = 0;
	int rc = -1;
	mh_vbs_decision *seen = nullptr;
	size_t nseen = 0;
	*nt = *ns = 0;
	if (!pts) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	for (size_t i = 0; i < views.n; i++) {
		const mh_vbs_view *v = &views.v[i];
		if (!(v->included && v->trusted && v->has_xyz))
			continue;
		gc_llh l = gc_ecef_to_llh((gc_ecef){v->xyz[0], v->xyz[1], v->xyz[2]});
		pts[2 * np] = l.lat;
		pts[2 * np + 1] = l.lon;
		np++;
	}
	int grille = mh_vbs_coverage_grid(pts, np, cfg->vbs_coverage_step_km, cfg->vbs_coverage_margin_km, &grid, &ng);
	if (grille != 0) {
		snprintf(err, el, "%s", grille == -3 ? "plafond de la grille de couverture atteint" :
			 grille == -2 ? "pas ou marge de couverture invalide" : "mémoire (grille de couverture)");
		goto out;
	}
	seen = calloc(ng ? ng : 1, sizeof *seen);
	if (!seen) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	for (size_t g = 0; g < ng; g++) {
		if (atomic_load(&aborted)) {
			snprintf(err, el, "arrêt demandé");
			goto out;
		}
		double lat = grid[2 * g], lon = grid[2 * g + 1];
		mh_vbs_decision d;
		char derr[1024];
		if (decider(cfg, lat, lon, &d, derr, sizeof derr) != 0) {
			snprintf(err, el, "calcul interrompu : %.900s", derr);
			goto out;
		}
		bool dup = !d.tile[0];
		for (size_t k = 0; k < nseen && !dup; k++)
			dup = !strcmp(seen[k].tile, d.tile);
		if (dup) {
			mh_vbs_decision_free(&d);
			continue;
		}
		if (!d.has_clat)
			d.centre_lat = lat;
		if (!d.has_clon)
			d.centre_lon = lon;
		seen[nseen++] = d; /* Transfert de propriété, y compris les bases. */
		struct timespec ts = {0, 15000000};
		nanosleep(&ts, nullptr);
	}
	/* Écriture et purge partagent la date de début de la transaction SQL. */
	if (mh_db_begin(db) != 0) {
		snprintf(err, el, "ouverture de la transaction de couverture impossible");
		goto out;
	}
	transaction = true;
	for (size_t i = 0; i < nseen; i++) {
		if (atomic_load(&aborted)) {
			snprintf(err, el, "arrêt demandé");
			goto out;
		}
		const mh_vbs_decision d = seen[i];
		(*nt)++;
		if (d.served)
			(*ns)++;
		const char *family = nullptr;
		for (size_t k = 0; k < json_array_size(d.bases) && !family; k++) {
			const json_t *b = json_array_get(d.bases, k);
			const json_t *role = json_object_get(b, "role"), *rec = json_object_get(b, "rec");
			if (!strcmp(json_string_value(role), "master"))
				family = mh_vbs_family(json_string_value(rec), json_string_length(rec));
		}
		char cl[40], co[40], hs[40], st[32], nk[40], na[32], lk[40];
		f64s(d.centre_lat, cl);
		f64s(d.centre_lon, co);
		f64s(d.h, hs);
		snprintf(st, sizeof st, "%" PRId32, (int32_t)(uint32_t)(uint64_t)d.staid);
		f64s(d.nearest_km, nk);
		snprintf(na, sizeof na, "%" PRId32, (int32_t)(uint32_t)(uint64_t)d.naux);
		f64s(d.longest_km, lk);
		mh_buf cj;
		mh_buf_init(&cj, 0);
		if (mh_json_dump(d.bases, &cj) != 0 || mh_buf_failed(&cj)) {
			mh_buf_free(&cj);
			snprintf(err, el, "mémoire");
			goto out;
		}
		const char *v[15] = {d.tile,
				     cl,
				     co,
				     d.has_h ? hs : nullptr,
				     d.has_staid ? st : nullptr,
				     d.served ? "true" : "false",
				     d.rule,
				     d.reason,
				     d.has_nearest ? nk : nullptr,
				     family,
				     d.master,
				     d.has_naux ? na : nullptr,
				     d.has_longest ? lk : nullptr,
				     d.has_hull ? (d.inside_hull ? "true" : "false") : nullptr,
				     cj.data};
		static const unsigned t[15] = {OID_TEXT,   OID_FLOAT8, OID_FLOAT8, OID_FLOAT8, OID_INT4,
					       OID_BOOL,   OID_TEXT,   OID_TEXT,   OID_FLOAT8, OID_TEXT,
					       OID_TEXT,   OID_INT4,   OID_FLOAT8, OID_BOOL,   OID_JSONB};
		PGresult *r = mh_qt(db, SQL_VBS_COVERAGE_UPSERT, 15, v, nullptr, t);
		mh_buf_free(&cj);
		if (!mh_db_ok(r)) {
			db_err(r, err, el);
			PQclear(r);
			goto out;
		}
		PQclear(r);
	}
	{
		PGresult *r = mh_q(db, "DELETE FROM vbs_coverage WHERE computed_at < now()", 0, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			db_err(r, err, el);
			PQclear(r);
			goto out;
		}
		PQclear(r);
	}
	{
		/* st.events.send : événement temps réel (NOTIFY hub_events, relayé aux WebSocket) */
		struct timespec t;
		clock_gettime(CLOCK_REALTIME, &t);
		char at[64];
		if (mh_chrono_ser((int64_t)t.tv_sec, (int32_t)t.tv_nsec, at)) {
			size_t l = strlen(at);
			if (l && at[l - 1] == 'Z' && l + 6 < sizeof at)
				memcpy(at + l - 1, "+00:00", 7);
			json_t *ev = json_pack("{s:s, s:I, s:I, s:s}", "type", "vbs_coverage", "tiles", (json_int_t)*nt,
					       "served", (json_int_t)*ns, "at", at);
			mh_buf b;
			mh_buf_init(&b, 7900);
			if (ev && mh_json_dump(ev, &b) == 0 && !mh_buf_failed(&b)) {
				const char *nv[2] = {"hub_events", b.data};
				PGresult *n = mh_q(db, "SELECT pg_notify($1, $2)", 2, nv, nullptr);
				bool notifie = mh_db_ok(n);
				PQclear(n);
				if (!notifie) {
					mh_buf_free(&b);
					json_decref(ev);
					snprintf(err, el, "notification de couverture impossible");
					goto out;
				}
			}
			mh_buf_free(&b);
			json_decref(ev);
		}
	}
	if (mh_db_commit(db) != 0) {
		snprintf(err, el, "validation de la couverture impossible");
		goto out;
	}
	transaction = false;
	rc = 0;
out:
	if (transaction)
		mh_db_rollback(db);
	for (size_t k = 0; k < nseen; k++)
		mh_vbs_decision_free(&seen[k]);
	free(seen);
	free(pts);
	free(grid);
	return rc;
}

/* Contenu d'un fichier, ou "" (read_to_string(..).unwrap_or_default()). */
static void read_or_empty(const char *dir, const char *name, mh_buf *out)
{
	char p[4200];
	snprintf(p, sizeof p, "%s/%s", dir, name);
	if (read_text(p, out) != 0)
		mh_buf_reset(out);
}

/* N'exposer ni texte SQL ni sortie brute du programme externe. */
static const char *cause_couverture(const char *err)
{
	if (strstr(err, "plafond de la grille"))
		return "grid_limit";
	if (strstr(err, "pas ou marge"))
		return "grid_parameters";
	if (strstr(err, "mémoire"))
		return "memory";
	if (strstr(err, "deadline has elapsed"))
		return "timeout";
	if (strstr(err, "fichiers de vbsd"))
		return "inputs";
	if (strstr(err, "calcul interrompu"))
		return "engine";
	if (!strcmp(err, "arrêt demandé"))
		return "stopped";
	return "storage";
}

static void etat_couverture(mh_db *db, const char *erreur)
{
	PGresult *r;
	if (erreur) {
		const char *v[] = {cause_couverture(erreur)};
		r = mh_q(db, "INSERT INTO settings (key,value,updated_at) VALUES "
			     "('vbs:coverage_error',jsonb_build_object('reason',$1::text),clock_timestamp()) "
			     "ON CONFLICT (key) DO UPDATE SET value=excluded.value,updated_at=excluded.updated_at",
			 1, v, nullptr);
	} else {
		r = mh_q(db, "DELETE FROM settings WHERE key='vbs:coverage_error'", 0, nullptr, nullptr);
	}
	if (!mh_db_ok(r))
		mh_warn("couverture VBS : impossible d'enregistrer l'état du dernier calcul");
	PQclear(r);
}

bool mh_vbs_coverage_tick(mh_vbs_loop *l, struct mh_db_pool *pool, const mh_config *cfg, int64_t now_ms)
{
	if (!mh_vbs_bin_ok(cfg))
		return false;
	const char *dir = cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
	mh_buf a, b, sig;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	mh_buf_init(&sig, 0);
	read_or_empty(dir, "base_cache.json", &a);
	read_or_empty(dir, "coordinates.json", &b);
	strip_date(a.data ? a.data : "", a.len, &sig);
	mh_buf_putc(&sig, '\n');
	strip_date(b.data ? b.data : "", b.len, &sig);
	mh_buf_putc(&sig, 0);
	mh_buf_free(&a);
	mh_buf_free(&b);
	/* Réessayer après acquittement même si les fichiers demandés ne bougent plus. */
	if (cfg->vbsd_etat) {
		const char *slash = strrchr(cfg->vbsd_etat, '/');
		char link[4200], target[96];
		if ((size_t)snprintf(link, sizeof link, "%.*s/applied", slash ? (int)(slash - cfg->vbsd_etat) : 1,
				     slash ? cfg->vbsd_etat : ".") < sizeof link) {
			ssize_t n = readlink(link, target, sizeof target);
			if (n > 0) {
				if (sig.len) sig.len--;
				mh_buf_put(&sig, target, (size_t)n);
				mh_buf_putc(&sig, 0);
			}
		}
	}
	bool asked = mh_vbs_refresh_take(cfg);
	bool stale = !l->ran || now_ms - l->last_run_ms >= (int64_t)6 * 3600 * 1000;
	bool same = !mh_buf_failed(&sig) && l->last_sig && !strcmp(l->last_sig, sig.data);
	if (!asked && !stale && same) {
		mh_buf_free(&sig);
		return false;
	}
	free(l->last_sig);
	l->last_sig = mh_buf_failed(&sig) ? nullptr : mh_buf_steal(&sig, nullptr);
	mh_buf_free(&sig);
	l->ran = true;
	l->last_run_ms = now_ms;
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db) {
		l->last_run_ms -= (6 * 60 - 15) * 60000;
		mh_warn("couverture VBS : base injoignable");
		return true;
	}
	char err[1024] = "";
	size_t nt, ns;
	if (compute(db, cfg, &nt, &ns, err, sizeof err) == 0) {
		etat_couverture(db, nullptr);
		mh_info("couverture VBS : %zu tuiles, %zu servies", nt, ns);
	} else {
		etat_couverture(db, err);
		l->last_run_ms -= (6 * 60 - 15) * 60000;
		mh_warn("couverture VBS : %s", err);
	}
	mh_db_release(pool, db);
	return true;
}

/* ------------------------------------------------------------------ bloc « vbs: » du caster */

static bool ligne_est(const char *l, size_t n, const char *texte)
{
	size_t t = strlen(texte);
	return n == t && memcmp(l, texte, t) == 0;
}

static bool montage_bloc_ok(const char *m)
{
	size_t n = m ? strlen(m) : 0;
	if (n < 1 || n > 100)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = m[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
		      c == '-'))
			return false;
	}
	return true;
}

int mh_vbs_bloc_caster(const char *yaml, size_t n, const char *frag, size_t fn, const char *mountpoint, mh_buf *out)
{
	/* Balises : une fois chacune, début avant fin, lignes entières (comme balises_ok de
	 * deploy/caster/entrypoint.sh pour les ports). */
	size_t nd = 0, nf = 0, apres_debut = 0, avant_fin = 0;
	for (size_t i = 0; i < n;) {
		const char *nl = memchr(yaml + i, '\n', n - i);
		size_t fin = nl ? (size_t)(nl - yaml) : n;
		if (ligne_est(yaml + i, fin - i, MH_VBS_BLOC_DEBUT)) {
			nd++;
			apres_debut = nl ? fin + 1 : n;
		} else if (ligne_est(yaml + i, fin - i, MH_VBS_BLOC_FIN)) {
			nf++;
			avant_fin = i;
		}
		i = nl ? fin + 1 : n;
	}
	if (nd != 1 || nf != 1 || apres_debut > avant_fin)
		return 1;
	if (frag && (!montage_bloc_ok(mountpoint) || memchr(frag, 0, fn)))
		return -1;
	mh_buf_reset(out);
	mh_buf_put(out, yaml, apres_debut);
	static const char cle[] = "    vbs_mountpoint:";
	for (size_t i = 0; frag && i < fn;) {
		const char *nl = memchr(frag + i, '\n', fn - i);
		size_t fin = nl ? (size_t)(nl - frag) : fn;
		const char *l = frag + i;
		size_t ll = fin - i;
		if (ligne_est(l, ll, MH_VBS_BLOC_DEBUT) || ligne_est(l, ll, MH_VBS_BLOC_FIN)) {
			mh_buf_reset(out);
			return -1;
		}
		if (ll >= sizeof cle - 1 && memcmp(l, cle, sizeof cle - 1) == 0) {
			size_t k = sizeof cle - 1;
			while (k < ll && l[k] == ' ')
				k++;
			mh_buf_put(out, l, k);
			mh_buf_puts(out, mountpoint);
		} else {
			mh_buf_put(out, l, ll);
		}
		mh_buf_putc(out, '\n');
		i = nl ? fin + 1 : fn;
	}
	mh_buf_put(out, yaml + avant_fin, n - avant_fin);
	return mh_buf_failed(out) ? -1 : 0;
}
