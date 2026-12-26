/*
 * API des rovers v1, niveau public (crates/hub/src/api/rover.rs : bases, base_one, et
 * rover_devices::rate_limit, quota par adresse de toutes les routes /api/v1/rover/…). Aucune
 * donnée personnelle ; positions des bases arrondies à 0,01°. Erreurs au format des stations.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gnss_codec/gc_geo.h"
#include "json.h"
#include "outils_routes.h"
#include "query.h"
#include "quotas.h"
#include "routes.h"
#include "routes_bases.h"
#include "rover.h"
#include "sql_rust.h"
#include "text.h"
#include "vbs.h"

#include "near.h"
#include "mh_common.h"

#define FRESH_S 30.0
#define MAX_BASES 500

/* rover_devices::rate_limit : 60 requêtes par minute et par adresse. Vrai si permis. */
bool mh_rover_rate_limit(mh_ctx *c)
{
	char ip[64], key[80];
	mh_client_ip_text(c, ip);
	snprintf(key, sizeof key, "ip:%s", ip);
	uint64_t wait = mh_limiter_check(mh_limiter(), key, 60.0, mh_now_s());
	if (!wait)
		return true;
	mh_station_error(c, 429, "quota_exceeded", "quota de 60 requêtes par minute atteint pour cette adresse",
			 (long)wait);
	return false;
}

/* SQuery : paramètres de requête, rejet au format des stations (400 invalid_query). */
int mh_squery(mh_ctx *c, mh_qfield *f, size_t nf)
{
	if (mh_query(c, f, nf) == 0)
		return 0;
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_puts(&m, "paramètres invalides : ");
	mh_buf_put(&m, c->resp.body.data ? c->resp.body.data : "", c->resp.body.len);
	mh_resp_free(&c->resp);
	mh_resp_init(&c->resp);
	mh_station_error(c, 400, "invalid_query", mh_buf_failed(&m) ? "paramètres invalides" : m.data, -1);
	mh_buf_free(&m);
	return -1;
}

/* rover::reply : JSON public gardé `max_age` secondes. */
static void reply(mh_ctx *c, json_t *v, int max_age)
{
	char cc[48];
	mh_station_reply(c, 200, v);
	if (c->resp.status != 200)
		return;
	/* mh_station_reply pose « no-store » : remplacé par la durée publique (ordre sans importance) */
	mh_resp *r = &c->resp;
	mh_buf h;
	mh_buf_init(&h, 256 * 1024);
	const char *p = r->headers.data ? r->headers.data : "";
	const char *e = p + r->headers.len;
	while (p < e) {
		const char *nl = memchr(p, '\n', (size_t)(e - p));
		size_t ln = nl ? (size_t)(nl - p) + 1 : (size_t)(e - p);
		if (!(ln >= 14 && !strncmp(p, "cache-control:", 14)))
			mh_buf_put(&h, p, ln);
		p += ln;
	}
	mh_buf_free(&r->headers);
	r->headers = h;
	snprintf(cc, sizeof cc, "public, max-age=%d", max_age);
	mh_resp_header(r, "cache-control", cc);
}

/* PublicBase::healthy */
static bool healthy(const pub_base *b)
{
	return b->fresh && (!strcmp(b->state, "active") || !strcmp(b->state, "validation")) &&
	       (!strcmp(b->health, "good") || !strcmp(b->health, "fair") || !strcmp(b->health, "unknown")) &&
	       strcmp(b->verdict, "moved");
}

/* rover::public_bases : 0 et les bases, ou -1 et l'erreur écrite (503 unavailable). */
int mh_public_bases(mh_ctx *c, mh_db *db, pub_base **out, size_t *nout)
{
	PGresult *err = nullptr;
	if (mh_public_bases_db(db, out, nout, &err) == 0)
		return 0;
	if (err)
		mh_station_unavailable(c, err);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return -1;
}

/* station::instance_id : 0, ou -1 et l'erreur écrite */
static int instance_id(mh_ctx *c, mh_db *db, char out[64])
{
	PGresult *r = mh_q(db, SQL_INSTANCE_ID, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		return -1;
	}
	snprintf(out, 64, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	return 0;
}

/* rover::envelope */
static json_t *envelope(const char *instance, int stale)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	struct tm tm;
	gmtime_r(&ts.tv_sec, &tm);
	char at[96];
	snprintf(at, sizeof at, "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		 tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000);
	return json_pack("{s:s, s:s, s:s, s:s, s:i}", "api_version", "1.0", "hub_instance_id", instance, "time_scale",
			 "UTC", "observed_at_utc", at, "stale_after_s", stale);
}

/* rover::parse_bbox */
static bool parse_bbox(const char *s, size_t n, double v[4])
{
	size_t k = 0, i = 0;
	while (true) {
		size_t j = i;
		while (j < n && s[j] != ',')
			j++;
		if (k == 4)
			return false;
		size_t a, l;
		mh_trim_unicode(s + i, j - i, &a, &l);
		if (mh_parse_f64(s + i + a, l, &v[k]))
			return false;
		k++;
		if (j == n)
			break;
		i = j + 1;
	}
	if (k != 4)
		return false;
	return v[0] >= -180.0 && v[0] <= 180.0 && v[2] >= -180.0 && v[2] <= 180.0 && v[1] >= -90.0 && v[1] <= 90.0 &&
	       v[3] >= -90.0 && v[3] <= 90.0 && v[0] <= v[2] && v[1] <= v[3];
}

/* GET /api/v1/rover/bases?bbox=&after= */
void mh_h_rover_bases(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_qfield q[2] = {{.name = "bbox", .type = MH_Q_STR}, {.name = "after", .type = MH_Q_STR}};
	mh_db *db = nullptr;
	pub_base *b = nullptr;
	size_t nb = 0;
	if (mh_squery(c, q, 2) != 0)
		goto out;
	double bb[4];
	if (q[0].present && !parse_bbox(q[0].s, q[0].len, bb)) {
		mh_station_error(c, 400, "invalid_query", "bbox : lon_min,lat_min,lon_max,lat_max attendus", -1);
		goto out;
	}
	if (!(db = mh_db_or_500(c)))
		goto out;
	char inst[64];
	if (instance_id(c, db, inst) != 0 || mh_public_bases(c, db, &b, &nb) != 0)
		goto out;
	json_t *arr = json_array();
	size_t sel = 0;
	const char *next = nullptr;
	for (size_t i = 0; arr && i < nb; i++) {
		if (q[0].present && !(b[i].lon >= bb[0] && b[i].lon <= bb[2] && b[i].lat >= bb[1] && b[i].lat <= bb[3]))
			continue;
		if (q[1].present) {
			/* String > String : ordre des octets */
			size_t ml = strlen(b[i].mp), m = ml < q[1].len ? ml : q[1].len;
			int o = memcmp(b[i].mp, q[1].s, m);
			if (!(o > 0 || (o == 0 && ml > q[1].len)))
				continue;
		}
		sel++;
		if (sel <= MAX_BASES) {
			json_array_append(arr, b[i].json);
			if (sel == MAX_BASES)
				next = b[i].mp;
		}
	}
	json_t *env = envelope(inst, 60);
	if (!arr || !env || json_object_set_new(env, "bases", arr) != 0 ||
	    json_object_set_new(env, "next", sel > MAX_BASES && next ? json_string(next) : json_null()) != 0) {
		json_decref(env);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	reply(c, env, 15);
out:
	mh_pub_free(b, nb);
	mh_qfields_free(q, 2);
	if (db)
		mh_db_release(c->app->db, db);
}

/* GET /api/v1/rover/bases/{mp} */
void mh_h_rover_base_one(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	size_t mpl;
	mh_db *db = nullptr;
	pub_base *b = nullptr;
	size_t nb = 0;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto out;
	if (!(db = mh_db_or_500(c)))
		goto out;
	char inst[64];
	if (instance_id(c, db, inst) != 0 || mh_public_bases(c, db, &b, &nb) != 0)
		goto out;
	for (size_t i = 0; i < nb; i++)
		if (strlen(b[i].mp) == mpl && !memcmp(b[i].mp, mp, mpl)) {
			json_t *env = envelope(inst, 60);
			if (!env || json_object_set(env, "base", b[i].json) != 0) {
				json_decref(env);
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			} else {
				reply(c, env, 15);
			}
			goto out;
		}
	mh_station_error(c, 404, "mountpoint_unknown", "base inconnue ou non publique", -1);
out:
	mh_pub_free(b, nb);
	if (db)
		mh_db_release(c->app->db, db);
}

/* rover::check_point */
static bool check_point(mh_ctx *c, double lat, double lon)
{
	if (!isfinite(lat) || !isfinite(lon) || fabs(lat) > 90.0 || fabs(lon) > 180.0) {
		mh_station_error(c, 400, "invalid_query", "lat et lon en degrés décimaux attendus", -1);
		return false;
	}
	return true;
}

/* rover::vbs_available : tuile servie la plus proche à moins d'un pas de grille. -1 : erreur écrite. */
static int vbs_available(mh_ctx *c, mh_db *db, double lat, double lon)
{
	const mh_config *cfg = &c->app->cfg;
	if (!mh_vbs_actif(db, cfg))
		return 0;
	char la[40], lo[40];
	mh_f64s(lat, la);
	mh_f64s(lon, lo);
	const char *v[2] = {la, lo};
	static const unsigned t[2] = {MH_OID_FLOAT8, MH_OID_FLOAT8};
	PGresult *r = mh_qt(db, SQL_RV_VBS_TILES, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return -1;
	}
	double step = fmax(cfg->vbs_coverage_step_km, 1.0), best = 0.0;
	bool have = false, served = false;
	for (int i = 0; i < PQntuples(r); i++) {
		double d = gc_haversine_km(lat, lon, strtod(PQgetvalue(r, i, 0), nullptr), strtod(PQgetvalue(r, i, 1), nullptr));
		if (!(d <= step))
			continue;
		/* min_by(total_cmp) : la première des plus proches */
		if (!have || d < best) {
			have = true;
			best = d;
			served = mh_db_bool(r, i, 2);
		}
	}
	PQclear(r);
	return have && served;
}

typedef struct {
	double d;
	size_t i; /* rang d'origine : tri stable comme sort_by */
} cand;

static int cmp_cand(const void *a, const void *b)
{
	const cand *x = a, *y = b;
	if (x->d < y->d)
		return -1;
	if (x->d > y->d)
		return 1;
	return (x->i > y->i) - (x->i < y->i);
}

static double r1(double v)
{
	return round(v * 10.0) / 10.0;
}

/* rover::advise_point */
static json_t *advise_point(const pub_base *b, size_t nb, double lat, double lon, bool vbs, const char *vbs_mount,
			    double max_km, bool near_actif)
{
	cand *cs = calloc(nb + 1, sizeof *cs);
	if (!cs)
		return nullptr;
	size_t nc = 0;
	for (size_t i = 0; i < nb; i++)
		if (b[i].near_eligible)
			cs[nc++] = (cand){gc_haversine_km(lat, lon, b[i].lat, b[i].lon), i};
	qsort(cs, nc, sizeof *cs, cmp_cand);
	json_t *reasons = json_array(), *warnings = json_array(), *alts = json_array(), *rec = json_null();
	const cand *nearest = nc ? &cs[0] : nullptr, *best = nullptr;
	for (size_t k = 0; k < nc && !best; k++)
		if (healthy(&b[cs[k].i]))
			best = &cs[k];
	bool skipped = false;
	if (best && !strcmp(b[best->i].signal_quality, "degraded")) {
		for (size_t k = 0; k < nc; k++) {
			const pub_base *x = &b[cs[k].i];
			if (healthy(x) && !strcmp(x->signal_quality, "good") && cs[k].d - best->d <= 5.0) {
				best = &cs[k];
				skipped = true;
				break;
			}
		}
	}
	if (nearest && best) {
		const pub_base *x = &b[best->i];
		json_decref(rec);
		if (!strcmp(b[nearest->i].mp, x->mp)) {
			json_array_append_new(reasons, json_string("nearest_healthy"));
			rec = json_pack("{s:s, s:s, s:f, s:s, s:s, s:s}", "mountpoint", near_actif ? "NEAR" : x->mp, "resolves_to", x->mp,
					"baseline_km", r1(best->d), "kind", near_actif ? "near" : x->kind, "reference_frame", x->reference_frame,
					"reference_point", x->reference_point);
		} else {
			json_array_append_new(reasons, json_string(skipped ? "nearest_signal_degraded_skipped"
									   : "nearest_degraded_skipped"));
			rec = json_pack("{s:s, s:s, s:f, s:s, s:s, s:s}", "mountpoint", x->mp, "resolves_to", x->mp,
					"baseline_km", r1(best->d), "kind", x->kind, "reference_frame", x->reference_frame,
					"reference_point", x->reference_point);
		}
	}
	if (vbs)
		json_array_append_new(reasons, json_string("vbs_available"));
	if (!best || best->d > max_km)
		json_array_append_new(warnings, json_string("out_of_coverage"));
	else if (best->d > 20.0)
		json_array_append_new(warnings, json_string("long_baseline"));
	for (size_t k = 0; k < nc && k < 5; k++) {
		const pub_base *x = &b[cs[k].i];
		json_array_append_new(alts, json_pack("{s:s, s:f, s:s, s:s, s:s, s:b, s:s, s:b, s:s, s:s}", "mountpoint",
						      x->mp, "baseline_km", r1(cs[k].d), "kind", x->kind, "health",
						      x->health, "state", x->state, "fresh", x->fresh, "signal_quality",
						      x->signal_quality, "usable", healthy(x), "reference_frame",
						      x->reference_frame, "reference_point", x->reference_point));
	}
	if (vbs)
		json_array_append_new(alts, json_pack("{s:s, s:f, s:s, s:b}", "mountpoint", vbs_mount, "baseline_km", 0.0,
						      "kind", "virtual", "available", 1));
	free(cs);
	return json_pack("{s:o, s:o, s:o, s:o}", "recommended", rec ? rec : json_null(), "alternatives", alts,
			 "reasons", reasons, "warnings", warnings);
}

/* GET /api/v1/rover/advice?lat=&lon= */
void mh_h_rover_advice_get(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_qfield q[2] = {{.name = "lat", .type = MH_Q_F64}, {.name = "lon", .type = MH_Q_F64}};
	mh_db *db = nullptr;
	pub_base *b = nullptr;
	size_t nb = 0;
	if (mh_squery(c, q, 2) != 0)
		goto out;
	if (!q[0].present || !q[1].present) {
		/* serde_urlencoded : champ f64 obligatoire */
		mh_station_error(c, 400, "invalid_query",
				 !q[0].present ? "paramètres invalides : Failed to deserialize query string: missing field `lat`"
					       : "paramètres invalides : Failed to deserialize query string: missing field `lon`",
				 -1);
		goto out;
	}
	if (!check_point(c, q[0].f, q[1].f) || !(db = mh_db_or_500(c)))
		goto out;
	char inst[64];
	if (instance_id(c, db, inst) != 0 || mh_public_bases(c, db, &b, &nb) != 0)
		goto out;
	int vbs = vbs_available(c, db, q[0].f, q[1].f);
	if (vbs < 0)
		goto out;
	const mh_config *cfg = &c->app->cfg;
	mh_near_reglage reglage;
	if (mh_near_lire(db, cfg->rover_max_distance_km, &reglage))
		reglage.actif = false;
	json_t *a = advise_point(b, nb, q[0].f, q[1].f, vbs == 1, cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS",
				 reglage.km, reglage.actif);
	json_t *env = envelope(inst, 120);
	if (!a || !env || json_object_update(env, a) != 0) {
		json_decref(a);
		json_decref(env);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	json_decref(a);
	mh_station_reply(c, 200, env);
out:
	mh_pub_free(b, nb);
	mh_qfields_free(q, 2);
	if (db)
		mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ conseil sur une zone */

typedef struct {
	double lat, lon;
} pt;

/* rover::parse_polygon : nullptr et les sommets, ou le message. */
static const char *parse_polygon(const json_t *v, pt **out, size_t *n)
{
	*out = nullptr;
	*n = 0;
	const json_t *ty = json_is_object(v) ? json_object_get(v, "type") : nullptr;
	if (!json_is_string(ty) || strcmp(json_string_value(ty), "Polygon") != 0 ||
	    json_string_length(ty) != 7)
		return "zone : polygone GeoJSON attendu";
	const json_t *co = json_object_get(v, "coordinates");
	const json_t *ring = json_is_array(co) ? json_array_get(co, 0) : nullptr;
	if (!json_is_array(ring))
		return "zone : coordonnées absentes";
	size_t m = json_array_size(ring);
	pt *p = calloc(m + 1, sizeof *p);
	if (!p)
		return "zone : coordonnées absentes";
	size_t k = 0;
	for (size_t i = 0; i < m; i++) {
		const json_t *e = json_array_get(ring, i);
		const json_t *x = json_is_array(e) ? json_array_get(e, 0) : nullptr;
		const json_t *y = json_is_array(e) ? json_array_get(e, 1) : nullptr;
		if (!json_is_number(x) || !json_is_number(y)) {
			free(p);
			return "zone : sommet invalide";
		}
		double lon = json_number_value(x), lat = json_number_value(y);
		if (fabs(lat) > 90.0 || fabs(lon) > 180.0) {
			free(p);
			return "zone : sommet hors domaine";
		}
		p[k++] = (pt){lat, lon};
	}
	if (k > 1 && p[0].lat == p[k - 1].lat && p[0].lon == p[k - 1].lon)
		k--;
	if (k < 3) {
		free(p);
		return "zone : au moins trois sommets";
	}
	if (k > 200) {
		free(p);
		return "zone : au plus 200 sommets";
	}
	*out = p;
	*n = k;
	return nullptr;
}

static double area_km2(const pt *p, size_t n)
{
	double s = 0.0;
	for (size_t i = 0; i < n; i++)
		s += p[i].lat;
	double lat0 = s / (double)n;
	double kx = 111.32 * cos(lat0 * (3.14159265358979323846 / 180.0)), ky = 110.57, a = 0.0;
	for (size_t i = 0; i < n; i++) {
		pt p1 = p[i], p2 = p[(i + 1) % n];
		a += (p1.lon * kx) * (p2.lat * ky) - (p2.lon * kx) * (p1.lat * ky);
	}
	return fabs(a / 2.0);
}

static bool inside(const pt *p, size_t n, double lat, double lon)
{
	bool c = false;
	size_t j = n - 1;
	for (size_t i = 0; i < n; i++) {
		double yi = p[i].lat, xi = p[i].lon, yj = p[j].lat, xj = p[j].lon;
		if ((yi > lat) != (yj > lat) && lon < (xj - xi) * (lat - yi) / (yj - yi) + xi)
			c = !c;
		j = i;
	}
	return c;
}

static int cmp_cstr(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* rover::advise_zone (échantillons : sommets puis grille intérieure, sample_zone) */
static json_t *advise_zone(const pub_base *b, size_t nb, const pt *p, size_t n)
{
	double la0 = 90.0, la1 = -90.0, lo0 = 180.0, lo1 = -180.0;
	for (size_t i = 0; i < n; i++) {
		la0 = fmin(la0, p[i].lat);
		la1 = fmax(la1, p[i].lat);
		lo0 = fmin(lo0, p[i].lon);
		lo1 = fmax(lo1, p[i].lon);
	}
	double step = fmax(fmax(la1 - la0, lo1 - lo0) / 50.0, 0.009);
	size_t nh = 0;
	for (size_t k = 0; k < nb; k++)
		nh += b[k].near_eligible && healthy(&b[k]);
	/* sample_zone : sommets, puis grille intérieure (au plus ~2 500 points) */
	size_t cap = n + 64, ns = 0;
	pt *smp = malloc(cap * sizeof *smp);
	char **used = calloc(nb + 1, sizeof *used);
	if (!smp || !used) {
		free(smp);
		free(used);
		return nullptr;
	}
	for (size_t i = 0; i < n; i++)
		smp[ns++] = p[i];
	for (double a = la0; a <= la1; a += step)
		for (double o = lo0; o <= lo1; o += step) {
			if (!inside(p, n, a, o))
				continue;
			if (ns == cap) {
				pt *g = cap < 1000000 ? realloc(smp, cap * 2 * sizeof *smp) : nullptr;
				if (!g) {
					free(smp);
					free(used);
					return nullptr;
				}
				smp = g;
				cap *= 2;
			}
			smp[ns++] = (pt){a, o};
		}
	size_t nu = 0;
	double worst = 0.0;
	for (size_t s = 0; s < ns; s++) {
		double lat = smp[s].lat, lon = smp[s].lon;
		const pub_base *best = nullptr;
		double bd = 0.0;
		for (size_t k = 0; k < nb; k++) {
			if (!(b[k].near_eligible && healthy(&b[k])))
				continue;
			double d = gc_haversine_km(lat, lon, b[k].lat, b[k].lon);
			/* min_by(total_cmp) : le premier des plus petits */
			if (!best || d < bd) {
				best = &b[k];
				bd = d;
			}
		}
		if (best) {
			worst = fmax(worst, bd);
			bool seen = false;
			for (size_t k = 0; k < nu && !seen; k++)
				seen = !strcmp(used[k], best->mp);
			if (!seen)
				used[nu++] = best->mp;
		}
	}
	free(smp);
	qsort(used, nu, sizeof *used, cmp_cstr);
	json_t *ua = json_array();
	for (size_t k = 0; ua && k < nu; k++)
		if (json_array_append_new(ua, json_string(used[k])) != 0) {
			json_decref(ua);
			ua = nullptr;
		}
	free(used);
	if (!ua)
		return nullptr;
	return json_pack("{s:o, s:o}", "max_baseline_km", nh ? json_real(round(worst * 10.0) / 10.0) : json_null(),
			 "bases_used", ua);
}

static bool has_warning(json_t *w, const char *s)
{
	size_t i;
	json_t *x;
	json_array_foreach(w, i, x)
	{
		if (json_is_string(x) && !strcmp(json_string_value(x), s))
			return true;
	}
	return false;
}

/* POST /api/v1/rover/advice : {lat, lon} ou {zone: polygone GeoJSON}. */
void mh_h_rover_advice_post(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_field f[3] = {{.name = "lat", .type = MH_T_OPT_F64, .dflt = true},
			 {.name = "lon", .type = MH_T_OPT_F64, .dflt = true},
			 {.name = "zone", .type = MH_T_OPT_VALUE, .dflt = true}};
	mh_buf err;
	mh_buf_init(&err, 0);
	mh_db *db = nullptr;
	pub_base *b = nullptr;
	size_t nb = 0, np = 0;
	pt *p = nullptr;
	bool parsed = false;
	if (mh_serde_struct(c->body, c->body_len, "ZoneBody", f, 3, &err) != 0) {
		mh_station_error(c, 400, "invalid_body", "JSON attendu : {\"lat\",\"lon\"} ou {\"zone\": polygone GeoJSON}", -1);
		goto out;
	}
	parsed = true;
	if (!(db = mh_db_or_500(c)))
		goto out;
	char inst[64];
	if (instance_id(c, db, inst) != 0 || mh_public_bases(c, db, &b, &nb) != 0)
		goto out;
	const mh_config *cfg = &c->app->cfg;
	mh_near_reglage reglage;
	if (mh_near_lire(db, cfg->rover_max_distance_km, &reglage))
		reglage.actif = false;
	const char *vm = cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS";
	json_t *env = envelope(inst, 120);
	if (f[0].present && f[1].present && !f[2].present) {
		if (!check_point(c, f[0].d, f[1].d)) {
			json_decref(env);
			goto out;
		}
		int vbs = vbs_available(c, db, f[0].d, f[1].d);
		if (vbs < 0) {
			json_decref(env);
			goto out;
		}
		json_t *a = advise_point(b, nb, f[0].d, f[1].d, vbs == 1, vm, reglage.km, reglage.actif);
		if (!a || !env || json_object_update(env, a) != 0) {
			json_decref(a);
			json_decref(env);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto out;
		}
		json_decref(a);
	} else if (!f[0].present && !f[1].present && f[2].present) {
		const char *e = parse_polygon(f[2].j, &p, &np);
		if (e) {
			json_decref(env);
			mh_station_error(c, 422, "invalid_zone", e, -1);
			goto out;
		}
		double area = area_km2(p, np);
		if (area > 2500.0) {
			json_decref(env);
			char m[128];
			snprintf(m, sizeof m, "zone de %.0f km² (2 500 km² au plus)", area);
			mh_station_error(c, 422, "zone_too_large", m, -1);
			goto out;
		}
		double sl = 0.0, so = 0.0;
		for (size_t k = 0; k < np; k++)
			sl += p[k].lat;
		for (size_t k = 0; k < np; k++)
			so += p[k].lon;
		double clat = sl / (double)np, clon = so / (double)np;
		int vbs = vbs_available(c, db, clat, clon);
		if (vbs < 0) {
			json_decref(env);
			goto out;
		}
		json_t *a = advise_point(b, nb, clat, clon, vbs == 1, vm, reglage.km, reglage.actif);
		json_t *z = advise_zone(b, nb, p, np);
		if (!a || !z || !env) {
			json_decref(a);
			json_decref(z);
			json_decref(env);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto out;
		}
		json_t *w = json_object_get(a, "warnings");
		if (json_array_size(json_object_get(z, "bases_used")) > 1)
			json_array_append_new(w, json_string("zone_split"));
		json_t *mb = json_object_get(z, "max_baseline_km");
		if (json_is_real(mb) && json_real_value(mb) > 20.0 && !has_warning(w, "long_baseline"))
			json_array_append_new(w, json_string("long_baseline"));
		json_object_update(env, a);
		json_decref(a);
		json_object_set_new(env, "zone", z);
		json_object_set_new(env, "zone_area_km2", json_real(round(area)));
	} else {
		json_decref(env);
		mh_station_error(c, 400, "invalid_body", "donner soit lat et lon, soit zone", -1);
		goto out;
	}
	mh_station_reply(c, 200, env);
out:
	free(p);
	mh_pub_free(b, nb);
	if (parsed)
		mh_fields_free(f, 3);
	mh_buf_free(&err);
	if (db)
		mh_db_release(c->app->db, db);
}
