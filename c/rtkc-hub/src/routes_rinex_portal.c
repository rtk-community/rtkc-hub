/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Portail RINEX du back-office (api/rinex_portal.rs) : l'exploitant, ou le propriétaire pour ses
 * bases, télécharge les observations et la navigation d'une base (24 h au plus), décimées et
 * réduites aux systèmes choisis, depuis l'archive RTCM du hub : reçu (couverture, trous,
 * coordonnée diffusée, empreintes, conformité), fichiers gzip aux noms longs IGS, observations
 * en Hatanaka sur demande. Le produit d'une demande est gardé 10 min en mémoire (3 au plus).
 */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "archive.h"
#include "archive_reglage.h"
#include "chrono.h"
#include "comptes.h"
#include "gnss_engine/ge_crinex.h"
#include "gz.h"
#include "json.h"
#include "query.h"
#include "rinex_job.h"
#include "routes.h"
#include "routes_bases.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

#define MAX_SPAN_H 24
#define TOUR_ATTENTE_S 20 /* un autre calcul RINEX est en cours */
#define CACHE_TTL_S 600.0
#define CACHE_LEN 3

typedef struct {
	char *key;
	double at;
	mh_buf obs_gz, nav_gz;
	json_t *receipt;
	int refs;
} built_t;

static pthread_mutex_t cache_mu = PTHREAD_MUTEX_INITIALIZER;
static built_t *cache[CACHE_LEN + 1];
static size_t ncache;

static double mono(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void built_unref(built_t *b)
{
	if (!b)
		return;
	pthread_mutex_lock(&cache_mu);
	bool last = --b->refs == 0;
	pthread_mutex_unlock(&cache_mu);
	if (!last)
		return;
	free(b->key);
	mh_buf_free(&b->obs_gz);
	mh_buf_free(&b->nav_gz);
	json_decref(b->receipt);
	free(b);
}

/* Entrée du cache (référence prise), ou nullptr ; les entrées de plus de 10 min sont retirées. */
static built_t *cache_get(const char *key)
{
	built_t *found = nullptr, *drop[CACHE_LEN + 1];
	size_t nd = 0, k = 0;
	pthread_mutex_lock(&cache_mu);
	double now = mono();
	for (size_t i = 0; i < ncache; i++) {
		if (now - cache[i]->at < CACHE_TTL_S)
			cache[k++] = cache[i];
		else
			drop[nd++] = cache[i];
	}
	ncache = k;
	for (size_t i = 0; i < ncache && !found; i++)
		if (!strcmp(cache[i]->key, key)) {
			found = cache[i];
			found->refs++;
		}
	pthread_mutex_unlock(&cache_mu);
	for (size_t i = 0; i < nd; i++)
		built_unref(drop[i]);
	return found;
}

/* Rend la place en trop d'un tampon qui ne grandira plus (elle peut dépasser la moitié du fichier). */
static void ajuster(mh_buf *b)
{
	char *d = b->data ? realloc(b->data, b->len + 1) : nullptr;
	if (d) {
		b->data = d;
		b->cap = b->len + 1;
	}
}

/* Ajoute `b` (référence du cache en plus) ; garde les trois derniers. */
static void cache_put(built_t *b)
{
	ajuster(&b->obs_gz);
	ajuster(&b->nav_gz);
	built_t *drop = nullptr;
	pthread_mutex_lock(&cache_mu);
	b->refs++;
	cache[ncache++] = b;
	if (ncache > CACHE_LEN) {
		drop = cache[0];
		memmove(cache, cache + 1, (ncache - 1) * sizeof *cache);
		ncache--;
	}
	pthread_mutex_unlock(&cache_mu);
	built_unref(drop);
}

void mh_rinex_portail_oublier(void)
{
	built_t *drop[CACHE_LEN + 1];
	pthread_mutex_lock(&cache_mu);
	size_t n = ncache;
	memcpy(drop, cache, n * sizeof *drop);
	ncache = 0;
	pthread_mutex_unlock(&cache_mu);
	for (size_t i = 0; i < n; i++)
		built_unref(drop[i]);
}

/* marker9 : marqueur IGS à 9 caractères tiré du point de montage. */
static void marker9(const char *mp, char out[10])
{
	char up[65];
	size_t n = 0;
	for (const char *p = mp; *p && n < 64; p++) {
		char c = *p;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
			up[n++] = (char)((c >= 'a' && c <= 'z') ? c - 32 : c);
	}
	if (n >= 9) {
		memcpy(out, up, 9);
		out[9] = '\0';
		return;
	}
	size_t m = n < 4 ? n : 4;
	memcpy(out, up, m);
	while (m < 4)
		out[m++] = 'X';
	memcpy(out + 4, "00XXX", 6);
}

/* file_names : noms longs IGS des fichiers d'observations et de navigation. */
static void file_names(const char *mp, int64_t from, int64_t to, double interval, char obs[200], char nav[200])
{
	int64_t secs = to - from;
	int64_t span_min = ((secs > 60 ? secs : 60) + 59) / 60;
	char period[32], freq[32], m9[10];
	if (span_min % 1440 == 0)
		snprintf(period, sizeof period, "%02lldD", (long long)(span_min / 1440));
	else if (span_min % 60 == 0 || span_min > 99)
		snprintf(period, sizeof period, "%02lldH", (long long)((span_min + 59) / 60));
	else
		snprintf(period, sizeof period, "%02lldM", (long long)span_min);
	if (interval >= 60.0)
		snprintf(freq, sizeof freq, "%02lldM", (long long)round(interval / 60.0));
	else
		snprintf(freq, sizeof freq, "%02lldS", (long long)round(interval));
	marker9(mp, m9);
	int64_t days = from >= 0 ? from / 86400 : (from - 86399) / 86400;
	int64_t y, mo, d;
	mh_civil_from_days(days, &y, &mo, &d);
	int64_t doy = days - mh_days_from_civil(y, 1, 1) + 1;
	int64_t rem = from - days * 86400;
	char stem[128];
	snprintf(stem, sizeof stem, "%s_R_%04lld%03lld%02lld%02lld_%s", m9, (long long)y, (long long)doy,
		 (long long)(rem / 3600), (long long)(rem / 60 % 60), period);
	snprintf(obs, 200, "%s_%s_MO.rnx.gz", stem, freq);
	snprintf(nav, 200, "%s_MN.rnx.gz", stem);
}

static void bad_request(mh_ctx *c, const char *m)
{
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
}

/* Utc::now().format("%d-%b-%y %H:%M") */
static void crx_date(char out[32])
{
	static const char *MON[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
				      "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	int64_t s;
	int32_t ns;
	mh_now_utc(&s, &ns);
	int64_t days = s >= 0 ? s / 86400 : (s - 86399) / 86400;
	int64_t y, mo, d;
	mh_civil_from_days(days, &y, &mo, &d);
	int64_t rem = s - days * 86400;
	snprintf(out, 32, "%02lld-%s-%02lld %02lld:%02lld", (long long)d, MON[(mo - 1) % 12], (long long)((y % 100 + 100) % 100),
		 (long long)(rem / 3600), (long long)(rem / 60 % 60));
}

static void send_file(mh_ctx *c, const mh_buf *b, const char *name)
{
	mh_resp_text(c, 200, "application/gzip", b->data ? b->data : "", b->len);
	char cd[320];
	snprintf(cd, sizeof cd, "attachment; filename=\"%s\"", name);
	mh_resp_header(&c->resp, "content-disposition", cd);
	mh_resp_header(&c->resp, "cache-control", "no-store");
}

/* GET /api/v1/bases/{mp}/rinex */
void mh_h_rinex_portal_get(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	bool lecture = false;
	mh_user u;
	mh_qfield q[6] = {{.name = "from_utc", .type = MH_Q_STR},  {.name = "to_utc", .type = MH_Q_STR},
			  {.name = "interval_s", .type = MH_Q_F64}, {.name = "systems", .type = MH_Q_STR},
			  {.name = "kind", .type = MH_Q_STR},       {.name = "format", .type = MH_Q_STR}};
	char *systems[8] = {0};
	size_t nsys = 0;
	built_t *b = nullptr;
	mh_arch_product prod = {0};
	bool tour = false;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 6) != 0)
		goto out;
	if (!q[0].present || !q[1].present) {
		char m[96];
		snprintf(m, sizeof m, "Failed to deserialize query string: missing field `%s`", q[0].present ? "to_utc" : "from_utc");
		mh_resp_text(c, 400, "text/plain; charset=utf-8", m, strlen(m));
		goto out;
	}
	if (mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto out;
	if (!mh_archive_safe_mount(mp, mpl)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	int64_t fs, ts;
	int32_t fns, tns;
	for (int k = 0; k < 2; k++) {
		bool ok = k == 0 ? mh_rfc3339(q[0].s, q[0].len, &fs, &fns) : mh_rfc3339(q[1].s, q[1].len, &ts, &tns);
		if (!ok) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "date « ");
			mh_buf_put(&m, q[k].s, q[k].len);
			mh_buf_puts(&m, " » : RFC 3339 attendu (2026-11-06T10:00:00Z)");
			bad_request(c, mh_buf_failed(&m) ? "date illisible" : m.data);
			mh_buf_free(&m);
			goto out;
		}
	}
	/* to <= from, num_hours() > 24, num_seconds() > 24·3600 (Duration de chrono : tronqué vers
	 * zéro) */
	int64_t ds = ts - fs;
	int32_t dns = tns - fns;
	if (dns < 0) {
		dns += 1000000000;
		ds--;
	}
	int64_t secs_tz = ds < 0 && dns > 0 ? ds + 1 : ds; /* num_seconds() */
	if (ds < 0 || (ds == 0 && dns == 0) || secs_tz / 3600 > MAX_SPAN_H || secs_tz > (int64_t)MAX_SPAN_H * 3600) {
		bad_request(c, "période de 1 s à 24 h attendue");
		goto out;
	}
	double interval = q[2].present ? q[2].f : 30.0;
	if (!(interval >= 1.0 && interval <= 3600.0)) {
		bad_request(c, "pas de 1 à 3600 s");
		goto out;
	}
	char trop[400];
	if (mh_rinex_trop_grand((double)ds + (double)dns / 1e9, interval, trop, sizeof trop)) {
		bad_request(c, trop);
		goto out;
	}
	/* systèmes : séparés par des virgules, blancs retirés, en majuscules ASCII */
	const char *sl = q[3].present ? q[3].s : "GPS,GAL,GLO,BDS";
	size_t sll = q[3].present ? q[3].len : 15;
	for (size_t i = 0; i <= sll;) {
		size_t j = i;
		while (j < sll && sl[j] != ',')
			j++;
		size_t a, l;
		mh_trim_unicode(sl + i, j - i, &a, &l);
		if (l > 0) {
			/* Copie de toute la tranche, octets nuls compris (strndup s'arrêtait au premier,
			 * puis la tranche était relue avec sa longueur d'origine : lecture hors tampon,
			 * P-04). Le nom reste refusé (système inconnu), avec le même message que le Rust. */
			char *s = malloc(l + 1);
			if (!s) {
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
				goto out;
			}
			memcpy(s, sl + i + a, l);
			s[l] = '\0';
			for (size_t k = 0; k < l; k++)
				if (s[k] >= 'a' && s[k] <= 'z')
					s[k] = (char)(s[k] - 32);
			gc_constellation sy;
			if (!mh_rinex_sys_of(s, l, &sy)) {
				mh_buf m;
				mh_buf_init(&m, 0);
				mh_buf_puts(&m, "système inconnu : ");
				mh_buf_put(&m, s, l);
				mh_buf_puts(&m, " (GPS, GLO, GAL, BDS, QZS)");
				/* Longueur donnée : un octet nul du nom reste dans le message, comme le Rust. */
				if (mh_buf_failed(&m))
					bad_request(c, "système inconnu");
				else
					mh_api_error_n(c, MH_E_BAD_REQUEST, m.data, m.len);
				mh_buf_free(&m);
				free(s);
				goto out;
			}
			bool dup = false;
			for (size_t k = 0; k < nsys && !dup; k++)
				dup = !strcmp(systems[k], s);
			if (dup || nsys >= 8)
				free(s);
			else
				systems[nsys++] = s;
		}
		i = j + 1;
	}
	if (nsys == 0) {
		bad_request(c, "au moins un système");
		goto out;
	}
	bool hatanaka = false;
	if (q[5].present && !(q[5].len == 3 && !memcmp(q[5].s, "rnx", 3))) {
		if (q[5].len == 3 && !memcmp(q[5].s, "crx", 3)) {
			hatanaka = true;
		} else {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "format « ");
			mh_buf_put(&m, q[5].s, q[5].len);
			mh_buf_puts(&m, " » : rnx ou crx (Hatanaka)");
			bad_request(c, mh_buf_failed(&m) ? "format inconnu" : m.data);
			mh_buf_free(&m);
			goto out;
		}
	}
	char arret[200];
	if (mh_archive_lecture(db, mp, arret, sizeof arret) != 0) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, arret, 0);
		goto out;
	}
	lecture = true;
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_put(&key, mp, mpl);
	mh_buf_putf(&key, "|%lld|%lld|%.17g|", (long long)fs, (long long)ts, interval);
	for (size_t i = 0; i < nsys; i++)
		mh_buf_putf(&key, "%s%s", i ? "," : "", systems[i]);
	mh_buf_putf(&key, "|%s", hatanaka ? "true" : "false");
	if (mh_buf_failed(&key)) {
		mh_buf_free(&key);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	b = cache_get(key.data);
	if (!b) {
		tour = mh_rinex_tour_prendre();
		if (!tour) {
			mh_buf_free(&key);
			/* Attente sans fil de travail ni connexion à la base : rappel dans une seconde. */
			double *fin = c->wait_state;
			if (!fin && (fin = malloc(sizeof *fin)))
				*fin = mono() + TOUR_ATTENTE_S;
			if (fin && mono() < *fin) {
				mh_ctx_wait(c, fin, free, 1.0);
				goto out;
			}
			mh_station_error(c, 503, "rinex_busy",
					 "un autre RINEX est en préparation : réessayer dans une minute (another RINEX is "
					 "being prepared: try again in a minute)",
					 60);
			goto out;
		}
		b = cache_get(key.data); /* le même, préparé pendant l'attente */
	}
	if (!b) {
		char err[1024];
		json_t *receipt = nullptr;
		char *mpz = strndup(mp, mpl);
		if (!mpz || mh_rinex_produce(db, &c->app->cfg, mpz, fs, fns, ts, tns, interval, systems, nsys, &prod, &receipt,
					     err, sizeof err) != 0) {
			free(mpz);
			mh_buf_free(&key);
			mh_arch_reglage r;
			if (mh_archive_reglage(db, c->app->cfg.archive_days, &r) == 0 && r.reglage && r.jours <= 0) {
				size_t l = strlen(err);
				snprintf(err + l, sizeof err - l, " (enregistrement des mesures arrêté sur ce hub)");
			}
			bad_request(c, err);
			goto out;
		}
		char on[200], nn[200];
		file_names(mpz, fs, ts, prod.interval_s, on, nn);
		free(mpz);
		if (hatanaka) {
			char *p = strstr(on, "_MO.rnx.gz");
			if (p)
				memcpy(p, "_MO.crx.gz", 10);
		}
		json_t *conf = mh_rinex_conformity(prod.obs, prod.obs_len);
		b = calloc(1, sizeof *b);
		bool ok = conf && b;
		if (b) {
			b->key = key.data;
			key.data = nullptr;
			mh_buf_init(&b->obs_gz, MH_RESP_BODY_MAX); /* 4 h à 1 s dépassent les 16 Mio par défaut */
			mh_buf_init(&b->nav_gz, MH_RESP_BODY_MAX);
			b->refs = 1;
			b->at = mono();
			b->receipt = receipt;
			receipt = nullptr;
		}
		if (ok && hatanaka) {
			char date[32];
			crx_date(date);
			static const char PROG[] = "rtkc-hub " MH_VERSION;
			ge_string crx = {0};
			ge_crx_error ce = {0};
			if (ge_crx_compress(prod.obs, prod.obs_len, PROG, sizeof PROG - 1, date, strlen(date), &crx, &ce) != GC_OK) {
				char m[512];
				ge_crx_error_format(&ce, m, sizeof m);
				ge_crx_error_free(&ce);
				mh_api_error(c, MH_E_INTERNAL, nullptr, m, 0);
				json_decref(conf);
				json_decref(receipt);
				mh_buf_free(&key);
				built_unref(b);
				b = nullptr;
				goto out;
			}
			ok = mh_gzip_flate2(crx.s ? crx.s : "", crx.len, &b->obs_gz) == 0;
			ge_string_free(&crx);
		} else if (ok) {
			ok = mh_gzip_flate2(prod.obs, prod.obs_len, &b->obs_gz) == 0;
		}
		ok = ok && mh_gzip_flate2(prod.nav, prod.nav_len, &b->nav_gz) == 0;
		ok = ok && json_object_set_new(b->receipt, "files",
					       json_pack("{s:{s:s, s:I}, s:{s:s, s:I}}", "obs", "name", on, "bytes_gz",
							 (json_int_t)b->obs_gz.len, "nav", "name", nn, "bytes_gz",
							 (json_int_t)b->nav_gz.len)) == 0;
		ok = ok && json_object_set_new(b->receipt, "conformity", conf) == 0;
		if (!ok) {
			json_decref(receipt);
			mh_buf_free(&key);
			built_unref(b);
			b = nullptr;
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto out;
		}
		cache_put(b);
	}
	mh_buf_free(&key);
	const json_t *files = json_object_get(b->receipt, "files");
	if (!q[4].present || (q[4].len == 7 && !memcmp(q[4].s, "receipt", 7))) {
		mh_resp_json(c, 200, json_deep_copy(b->receipt));
	} else if (q[4].len == 3 && !memcmp(q[4].s, "obs", 3)) {
		const json_t *n = json_object_get(json_object_get(files, "obs"), "name");
		send_file(c, &b->obs_gz, json_is_string(n) ? json_string_value(n) : "obs.rnx.gz");
	} else if (q[4].len == 3 && !memcmp(q[4].s, "nav", 3)) {
		const json_t *n = json_object_get(json_object_get(files, "nav"), "name");
		send_file(c, &b->nav_gz, json_is_string(n) ? json_string_value(n) : "nav.rnx.gz");
	} else {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "kind « ");
		mh_buf_put(&m, q[4].s, q[4].len);
		mh_buf_puts(&m, " » : receipt, obs ou nav");
		bad_request(c, mh_buf_failed(&m) ? "kind inconnu" : m.data);
		mh_buf_free(&m);
	}
out:
	built_unref(b);
	mh_arch_product_free(&prod);
	if (tour)
		mh_rinex_tour_rendre();
	for (size_t i = 0; i < nsys; i++)
		free(systems[i]);
	mh_qfields_free(q, 6);
	if (lecture)
		mh_archive_lecture_fin();
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
