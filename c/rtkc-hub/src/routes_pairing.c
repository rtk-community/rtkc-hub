/*
 * Appairage d'une Station (crates/hub/src/api/pairing.rs et pairing_auto.rs, contrat 20) :
 * demande de la Station (HTTPS, requêtes signées), code comparé par un humain, acceptation par un
 * opérateur ou validation automatique, remise du bloc [hub], refus, annulation, réglage.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <openssl/evp.h>
#include <openssl/rand.h>

#include "b64.h"
#include "gnss_codec/gc_geo.h"
#include "castercfg.h"
#include "noms_montages.h"
#include "attente.h"
#include "appairage_places.h"
#include "liaison_sql.h"
#include "liaison_coupure.h"
#include "query.h"
#include "routes_near.h"
#include "garde.h"
#include "json.h"
#include "log.h"
#include "near.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "suivi_stations.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

/* Plafonds de la validation automatique, en 24 h. */
#define MAX_JOUR 500
#define MAX_JOUR_ADRESSE 10
#define PLAFONDS_CHOISIS "plafonds_choisis"
#define TTL_MIN "10"
#define REVEAL_MIN "2"
#define OID_TSTZ 1184u
#define OID_FLOAT8_ 701u

static const char *const DEFAULT_SCOPES[5] = {"status:read", "telemetry:write", "reference:declare", "metadata:write",
					      "operations:read"};

/* ------------------------------------------------------------------ outils */

/* pairing::err : {"error": code, "message": msg} */
static void perr(mh_ctx *c, int status, const char *code, const char *msg)
{
	mh_resp_json(c, status, json_pack("{s:s, s:s}", "error", code, "message", msg));
}

static bool is_null(const PGresult *r, int i, int k)
{
	return PQgetisnull(r, i, k) != 0;
}

static json_t *jstr(const PGresult *r, int i, int k)
{
	return is_null(r, i, k) ? json_null() : json_stringn(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
}

static json_t *jutc(const PGresult *r, int i, int k)
{
	int64_t s;
	int32_t ns;
	char t[48];
	if (is_null(r, i, k) || !mh_pg_ts(PQgetvalue(r, i, k), &s, &ns) || !mh_utc_fmt(s, ns, t))
		return json_null();
	return json_string(t);
}

static bool after_now(const char *pg)
{
	int64_t s, n;
	int32_t ns, n2;
	if (!mh_pg_ts(pg, &s, &ns))
		return false;
	mh_now_utc(&n, &n2);
	return s > n || (s == n && ns > n2);
}

/* pairing::clean : sans caractères de contrôle, `max` caractères, puis trim ; alloué. */
static char *clean(const char *s, size_t n, size_t max)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_strip_control(s ? s : "", s ? n : 0, max, &b);
	size_t a, l;
	mh_trim_unicode(b.data ? b.data : "", b.len, &a, &l);
	char *o = malloc(l + 1);
	if (o) {
		memcpy(o, (b.data ? b.data : "") + a, l);
		o[l] = '\0';
	}
	mh_buf_free(&b);
	return o;
}

/* pairing_auto::clean_reason : contrôles → espaces, 300 caractères, trim ; nullptr si vide. */
static char *clean_reason(const char *s, size_t n)
{
	if (!s)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, 0);
	const unsigned char *u = (const unsigned char *)s;
	size_t kept = 0;
	for (size_t i = 0; i < n && kept < 300;) {
		size_t w = u[i] < 0x80 ? 1 : u[i] < 0xE0 ? 2 : u[i] < 0xF0 ? 3 : 4;
		if (w > n - i)
			w = n - i;
		bool cc = u[i] < 0x20 || u[i] == 0x7F || (u[i] == 0xC2 && w == 2 && u[i + 1] <= 0x9F);
		if (cc)
			mh_buf_putc(&b, ' ');
		else
			mh_buf_put(&b, s + i, w);
		kept++;
		i += w;
	}
	size_t a, l;
	mh_trim_unicode(b.data ? b.data : "", b.len, &a, &l);
	char *o = nullptr;
	if (l && !mh_buf_failed(&b) && (o = malloc(l + 1))) {
		memcpy(o, b.data + a, l);
		o[l] = '\0';
	}
	mh_buf_free(&b);
	return o;
}

/* pairing_auto::station_message ; alloué. */
static char *station_message(const char *state, const char *how, const char *reason)
{
	char b[1024];
	if (!strcmp(state, "opened"))
		return strdup("demande reçue : en attente du code");
	if (!strcmp(state, "pending"))
		return strdup("en attente de validation par l'administrateur");
	if (!strcmp(state, "accepted") || !strcmp(state, "done"))
		return strdup(how && !strcmp(how, "auto") ? "validée automatiquement" : "validée par l'administrateur");
	if (!strcmp(state, "refused")) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "refusée : ");
		mh_buf_puts(&m, reason ? reason : "sans motif donné");
		size_t l;
		char *o = mh_buf_failed(&m) ? nullptr : mh_buf_steal(&m, &l);
		mh_buf_free(&m);
		return o;
	}
	if (!strcmp(state, "expired"))
		return strdup("expirée : relancer la demande");
	snprintf(b, sizeof b, "%s", state);
	return strdup(b);
}

/* Tableau text[] de PostgreSQL (éléments éventuellement entre guillemets) en JSON. */
static json_t *pg_text_array_json(const char *t)
{
	json_t *a = json_array();
	size_t n = strlen(t);
	if (!a || n < 2 || t[0] != '{')
		return a;
	size_t i = 1;
	if (n == 2)
		return a;
	while (i < n - 1) {
		mh_buf e;
		mh_buf_init(&e, 0);
		bool quoted = t[i] == '"';
		if (quoted) {
			for (i++; i < n - 1 && t[i] != '"'; i++) {
				if (t[i] == '\\' && i + 1 < n - 1)
					i++;
				mh_buf_putc(&e, t[i]);
			}
			i++;
		} else {
			for (; i < n - 1 && t[i] != ','; i++)
				mh_buf_putc(&e, t[i]);
		}
		json_array_append_new(a, json_stringn(e.data ? e.data : "", e.len));
		mh_buf_free(&e);
		if (i < n - 1 && t[i] == ',')
			i++;
	}
	return a;
}

static void text_array(json_t *a, mh_buf *out)
{
	size_t n = json_array_size(a);
	char **v = calloc(n ? n : 1, sizeof *v);
	size_t *l = calloc(n ? n : 1, sizeof *l);
	if (!v || !l) {
		free(v);
		free(l);
		mh_buf_puts(out, "{}");
		out->failed = true;
		return;
	}
	for (size_t i = 0; i < n; i++) {
		v[i] = (char *)json_string_value(json_array_get(a, i));
		l[i] = json_string_length(json_array_get(a, i));
	}
	mh_pg_text_array(v, l, n, out);
	free(v);
	free(l);
}

/* Texte JSON de `v` (pris) ; alloué. */
static char *dump(json_t *v)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	char *o = nullptr;
	size_t l;
	if (v && mh_json_dump(v, &b) == 0)
		o = mh_buf_steal(&b, &l);
	mh_buf_free(&b);
	json_decref(v);
	return o;
}

/* pairing::expire : 0, ou -1 si la base refuse. */
static int expire(mh_db *db)
{
	PGresult *r = mh_q(db, SQL_INV_FIN_RECU, 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok)
		return -1;
	r = mh_q(db, SQL_LIAISON_FIN_OUVERTURE, 0, nullptr, nullptr);
	ok = mh_db_ok(r);
	PQclear(r);
	if (!ok)
		return -1;
	r = mh_q(db, SQL_PAIRING_EXPIRE, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	for (int i = 0; i < PQntuples(r); i++) {
		char key[160];
		snprintf(key, sizeof key, "pairing:%s", PQgetvalue(r, i, 0));
		(void)mh_alert_resolve(db, key);
	}
	PQclear(r);
	return 0;
}

/* Colonnes de pairing::COLS */
enum { C_ID, C_STATE, C_PUB, C_COMMIT, C_SNONCE, C_HNONCE, C_CAFP, C_CODE, C_EXP, C_REVEAL, C_MP, C_TOKEN, C_SCOPES, C_NAME };

/* pairing::load : la ligne (à libérer), ou nullptr et l'erreur écrite. */
static PGresult *load(mh_ctx *c, mh_db *db, const char *id, size_t idl)
{
	if (expire(db) != 0) {
		perr(c, 500, "internal", "erreur interne");
		return nullptr;
	}
	if (memchr(id, 0, idl)) {
		perr(c, 500, "internal", "erreur interne");
		return nullptr;
	}
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_PAIRING_LOAD, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		PQclear(r);
		perr(c, 500, "internal", "erreur interne");
		return nullptr;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		perr(c, 404, "not_found", "demande inconnue");
		return nullptr;
	}
	return r;
}

/* pairing::authed : vrai si la requête est signée par la clé de la demande. */
static bool authed(mh_ctx *c, const PGresult *r, const char *method, const char *path, const char *body, size_t bl)
{
	unsigned char pk[32];
	if (!mh_pairing_parse_pub(PQgetvalue(r, 0, C_PUB), (size_t)PQgetlength(r, 0, C_PUB), pk)) {
		perr(c, 400, "invalid_key", "clé de la demande illisible");
		return false;
	}
	const char *m = mh_pairing_verify(c, pk, method, path, body, bl);
	if (m) {
		perr(c, 401, "bad_signature", m);
		return false;
	}
	return true;
}

/* Chemin signé « /api/v1/pairing/<id><suffixe> » ; alloué. */
static char *signed_path(const char *id, size_t idl, const char *suffix)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_puts(&b, "/api/v1/pairing/");
	mh_buf_put(&b, id, idl);
	mh_buf_puts(&b, suffix);
	size_t l;
	char *o = mh_buf_failed(&b) ? nullptr : mh_buf_steal(&b, &l);
	mh_buf_free(&b);
	return o;
}

/* ------------------------------------------------------------------ réglage automatique */

typedef struct {
	bool enabled;
	int64_t max_per_day, max_per_ip_per_day;
	int64_t max_pending, max_pending_per_ip, max_observed; /* propres au hub C */
	bool has_zone;
	double zlat, zlon, zr;
	json_t *exclusions; /* tableau de chaînes */
} policy_t;

static void policy_default(policy_t *p)
{
	*p = (policy_t){.enabled = false, .max_per_day = 10, .max_per_ip_per_day = 3, .max_pending = 100, .max_pending_per_ip = 3,
			.max_observed = MH_ATTENTE_PLACES, .exclusions = json_array()};
}

static void policy_free(policy_t *p)
{
	json_decref(p->exclusions);
	p->exclusions = nullptr;
}

/* Réglages du nombre de places, propres au hub C : nom, bornes et texte du refus. */
enum { N_PLACES = 3 };
static const struct {
	const char *nom, *refus;
	long min, max;
} PLACES[N_PLACES] = {
	{"max_pending", "demandes en attente : de 10 à 1 000", 10, 1000},
	{"max_pending_per_ip", "demandes en attente par adresse : de 1 à 50", 1, 50},
	{"max_observed", "bases en observation : de 1 à 500", 1, MH_ATTENTE_PLACES_MAX},
};

static int64_t *place_reglage(policy_t *p, size_t i)
{
	return i == 0 ? &p->max_pending : i == 1 ? &p->max_pending_per_ip : &p->max_observed;
}

/* serde_json::from_value::<AutoPolicy> : faux si la valeur ne se lit pas. */
static bool policy_from_value(json_t *v, policy_t *p)
{
	policy_default(p);
	if (!json_is_object(v))
		return false;
	json_t *x;
	if ((x = json_object_get(v, "enabled"))) {
		if (!json_is_boolean(x))
			return false;
		p->enabled = json_is_true(x);
	}
	if ((x = json_object_get(v, "max_per_day"))) {
		if (!json_is_integer(x))
			return false;
		p->max_per_day = (int64_t)json_integer_value(x);
	}
	if ((x = json_object_get(v, "max_per_ip_per_day"))) {
		if (!json_is_integer(x))
			return false;
		p->max_per_ip_per_day = (int64_t)json_integer_value(x);
	}
	if ((x = json_object_get(v, "zone")) && !json_is_null(x)) {
		json_t *a = json_object_get(x, "lat"), *o = json_object_get(x, "lon"), *r = json_object_get(x, "radius_km");
		if (!json_is_object(x) || !json_is_number(a) || !json_is_number(o) || !json_is_number(r))
			return false;
		p->has_zone = true;
		p->zlat = json_number_value(a);
		p->zlon = json_number_value(o);
		p->zr = json_number_value(r);
	}
	if ((x = json_object_get(v, "exclusions"))) {
		if (!json_is_array(x))
			return false;
		size_t i;
		json_t *e;
		json_array_foreach(x, i, e)
		{
			if (!json_is_string(e))
				return false;
		}
		json_decref(p->exclusions);
		p->exclusions = json_incref(x);
	}
	return true;
}

/* pairing_auto::policy */
static void policy_load(mh_db *db, policy_t *p)
{
	PGresult *r = mh_q(db, SQL_PAIRING_POLICY, 1, (const char *const[]){"pairing:auto"}, nullptr);
	json_t *v = mh_db_ok(r) && PQntuples(r) == 1 && !is_null(r, 0, 0)
			    ? mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0))
			    : nullptr;
	PQclear(r);
	if (!policy_from_value(v, p)) {
		policy_free(p);
		policy_default(p);
	}
	/* Une installation conserve ses plafonds plus bas. Des plafonds plus hauts ne valent que s'ils ont été choisis avec
	 * cette version : un ancien réglage, ramené jusqu'ici à 10 et 3, ne monte pas tout seul. */
	bool choisis = json_is_true(json_object_get(v, PLAFONDS_CHOISIS));
	if (p->max_per_day > (choisis ? MAX_JOUR : 10))
		p->max_per_day = choisis ? MAX_JOUR : 10;
	if (p->max_per_ip_per_day > (choisis ? MAX_JOUR_ADRESSE : 3))
		p->max_per_ip_per_day = choisis ? MAX_JOUR_ADRESSE : 3;
	for (size_t i = 0; i < N_PLACES; i++) {
		json_t *x = json_object_get(v, PLACES[i].nom);
		if (json_is_integer(x) && json_integer_value(x) >= PLACES[i].min && json_integer_value(x) <= PLACES[i].max)
			*place_reglage(p, i) = json_integer_value(x);
	}
	json_decref(v);
}

static json_t *policy_commun(const policy_t *p)
{
	return json_pack("{s:b, s:I, s:I, s:o, s:O}", "enabled", p->enabled, "max_per_day", (json_int_t)p->max_per_day,
			 "max_per_ip_per_day", (json_int_t)p->max_per_ip_per_day, "zone",
			 p->has_zone ? json_pack("{s:f, s:f, s:f}", "lat", p->zlat, "lon", p->zlon, "radius_km", p->zr)
				     : json_null(),
			 "exclusions", p->exclusions ? p->exclusions : json_array());
}

/* Réglage rendu par l'API : complet. */
static json_t *policy_json(const policy_t *p)
{
	policy_t q = *p;
	json_t *o = policy_commun(p);
	for (size_t i = 0; i < N_PLACES; i++)
		json_object_set_new(o, PLACES[i].nom, json_integer(*place_reglage(&q, i)));
	return o;
}

/* Réglage gardé en base : ce que la version précédente ne connaît pas n'y est que s'il a été changé. */
static json_t *policy_garde(const policy_t *p)
{
	policy_t q = *p, d;
	policy_default(&d);
	json_t *o = policy_commun(p);
	for (size_t i = 0; i < N_PLACES; i++)
		if (*place_reglage(&q, i) != *place_reglage(&d, i))
			json_object_set_new(o, PLACES[i].nom, json_integer(*place_reglage(&q, i)));
	if (p->max_per_day > 10 || p->max_per_ip_per_day > 3)
		json_object_set_new(o, PLAFONDS_CHOISIS, json_true());
	policy_free(&d);
	return o;
}

/* distance_km (sphère de 6 371 km) */
static double distance_km(double lat1, double lon1, double lat2, double lon2)
{
	double p1 = gc_to_radians(lat1), p2 = gc_to_radians(lat2), dp = gc_to_radians(lat2 - lat1),
	       dl = gc_to_radians(lon2 - lon1);
	double s1 = sin(dp / 2.0), s2 = sin(dl / 2.0);
	double a = s1 * s1 + cos(p1) * cos(p2) * s2 * s2;
	double q = sqrt(a);
	return 2.0 * 6371.0 * asin(q < 1.0 ? q : 1.0);
}

/* pairing_auto::decide : 0 et rien dans `why` si accepté ; sinon les raisons. */
static void decide(const policy_t *p, const char *ip, const char *name, const char *mp, bool free_, bool has_pos,
		   double lat, double lon, mh_places jour, json_t *why)
{
	if (!p->enabled) {
		json_array_append_new(why, json_string("validation automatique désactivée"));
		return;
	}
	char m[1024];
	size_t mpl = 0, mpa = 0;
	bool mp_ok = false;
	if (mp) {
		mh_trim_unicode(mp, strlen(mp), &mpa, &mpl);
		mp_ok = mh_valid_mountpoint(mp + mpa, mpl);
	}
	if (!mp_ok)
		json_array_append_new(why, json_string("la Station ne propose pas de nom de base valable"));
	else if (!free_) {
		snprintf(m, sizeof m,
			 "le nom « %.*s » est déjà pris : une base existante ne se relie qu'avec l'accord de l'administrateur",
			 (int)mpl, mp + mpa);
		json_array_append_new(why, json_string(m));
	}
	mh_buf lname, lip;
	mh_buf_init(&lname, 0);
	mh_buf_init(&lip, 0);
	mh_trim_lower(name, strlen(name), &lname);
	mh_trim_lower(ip, strlen(ip), &lip);
	size_t i;
	json_t *e;
	json_array_foreach(p->exclusions, i, e)
	{
		const char *rs = json_string_value(e);
		size_t rl = json_string_length(e), ra, rtl;
		mh_buf r;
		mh_buf_init(&r, 0);
		mh_trim_lower(rs, rl, &r);
		if (r.len) {
			bool hit = (lip.len >= r.len && !memcmp(lip.data, r.data, r.len));
			for (size_t k = 0; !hit && lname.len >= r.len && k + r.len <= lname.len; k++)
				hit = !memcmp(lname.data + k, r.data, r.len);
			if (!hit && mp_ok && mpl == r.len) {
				hit = true;
				for (size_t k = 0; hit && k < mpl; k++) {
					char x = mp[mpa + k], y = r.data[k];
					if (x >= 'A' && x <= 'Z')
						x = (char)(x - 'A' + 'a');
					if (y >= 'A' && y <= 'Z')
						y = (char)(y - 'A' + 'a');
					hit = x == y;
				}
			}
			if (hit) {
				mh_trim_unicode(rs, rl, &ra, &rtl);
				snprintf(m, sizeof m, "exclue par la règle « %.*s »", (int)rtl, rs + ra);
				json_array_append_new(why, json_string(m));
			}
		}
		mh_buf_free(&r);
	}
	mh_buf_free(&lname);
	mh_buf_free(&lip);
	if (p->has_zone) {
		if (has_pos && isfinite(lat) && isfinite(lon)) {
			double d = distance_km(p->zlat, p->zlon, lat, lon);
			if (d > p->zr) {
				snprintf(m, sizeof m, "hors de la zone autorisée (%.0f km du centre, rayon %.0f km)", d, p->zr);
				json_array_append_new(why, json_string(m));
			}
		} else {
			json_array_append_new(why,
					      json_string("position approchée absente : la zone autorisée ne peut pas être vérifiée"));
		}
	}
	if (jour.tout >= p->max_per_day) {
		snprintf(m, sizeof m, "plafond du jour atteint (%" PRId64 " base(s) validée(s) automatiquement en 24 h)", jour.tout);
		json_array_append_new(why, json_string(m));
	}
	if (jour.adresse >= p->max_per_ip_per_day) {
		snprintf(m, sizeof m, "plafond par adresse atteint (%" PRId64 " en 24 h)", jour.adresse);
		json_array_append_new(why, json_string(m));
	} else if (jour.reseau >= mh_places_reseau(p->max_per_day, p->max_per_ip_per_day)) {
		snprintf(m, sizeof m, "plafond par réseau d'adresses atteint (%" PRId64 " en 24 h)", jour.reseau);
		json_array_append_new(why, json_string(m));
	}
}

/* ------------------------------------------------------------------ liaison des bases */

/* Les noms sont résolus sous le verrou des acceptations. Une clé en observation
 * peut retrouver sa première attribution, y compris si la remise a expiré. */
static bool reserve_dans_lot(json_t *noms, size_t i, const char *nom)
{
	for (size_t j = 0; j < i; ++j)
		if (!strcasecmp(nom, json_string_value(json_array_get(noms, j))))
			return true;
	return false;
}

/* Mêmes bases dans le même ordre : « exa » désigne la base EXA, que l'accord écrit avec sa casse. */
static bool memes_noms(const json_t *a, const json_t *b)
{
	size_t n = json_array_size(a);
	if (n != json_array_size(b))
		return false;
	for (size_t i = 0; i < n; ++i) {
		const json_t *x = json_array_get(a, i), *y = json_array_get(b, i);
		if (json_string_length(x) != json_string_length(y) ||
		    strcasecmp(json_string_value(x), json_string_value(y)))
			return false;
	}
	return true;
}

static int attribuer(mh_ctx *c, mh_db *db, const char *id, json_t *pipes, json_t *noms,
		     bool creer, bool remplacer, bool automatique, size_t *connues)
{
	*connues = 0;
	for (size_t i = 0; i < json_array_size(noms); ++i) {
		const char *pipe = json_string_value(json_array_get(pipes, i));
		const char *nom = json_string_value(json_array_get(noms, i));
		const char *v[] = {id, pipe ? pipe : "", nom ? nom : ""};
		PGresult *r = mh_q(db, SQL_LIAISON_IDENTITE, 3, v, nullptr);
		if (!mh_db_ok(r)) {
			PQclear(r);
			return 500;
		}
		if (PQntuples(r) == 1) {
			bool retiree = mh_db_bool(r, 0, 1);
			if (mh_db_bool(r, 0, 3) || (retiree && (automatique || (!creer && !remplacer)))) {
				PQclear(r);
				return automatique ? 403 : 409;
			}
			/* Un retrait explicite exige un nouvel accord. Ne jamais rendre
			 * automatiquement l'ancien nom ni reprendre une base réattribuée. */
			bool retour = !automatique && creer && mh_db_bool(r, 0, 2);
			if ((!retiree || retour) && !remplacer) {
				json_array_set_new(noms, i, json_string(PQgetvalue(r, 0, 0)));
				++*connues;
				PQclear(r);
				continue;
			}
		}
		PQclear(r);
		if (!nom || !mh_valid_mountpoint(nom, json_string_length(json_array_get(noms, i))))
			return 400;
		enum mh_nom pris = mh_nom_montage(db, &c->app->cfg, nom, false, false, true);
		if (pris == MH_NOM_ERREUR)
			return 500;
		if (pris == MH_NOM_LIBRE)
			continue;
		if (pris != MH_NOM_BASE)
			return 409;
		if (remplacer) {
			const char *cherche[] = {nom};
			r = mh_q(db, "SELECT mountpoint FROM bases WHERE lower(mountpoint)=lower($1) AND origin='local'",
				 1, cherche, nullptr);
			bool unique = mh_db_ok(r) && PQntuples(r) == 1;
			if (unique)
				json_array_set_new(noms, i, json_string(PQgetvalue(r, 0, 0)));
			PQclear(r);
			if (!unique)
				return 409;
			continue;
		}
		if (!creer)
			return 409;
		/* Une seule lecture, y compris pour un réseau possédant plusieurs homonymes. */
		const char *base[] = {nom};
		r = mh_q(db, "WITH occupes AS (SELECT lower(mountpoint) nom FROM bases UNION"
			 " SELECT lower(target_mount) FROM transform_rules), candidats AS ("
			 " SELECT n,left($1::text,99-length(n::text))||'-'||n::text nom"
			 " FROM generate_series(2, (SELECT count(*)::int+24 FROM occupes)) n)"
			 " SELECT c.nom FROM candidats c LEFT JOIN occupes o ON lower(c.nom)=o.nom"
			 " WHERE o.nom IS NULL ORDER BY c.n LIMIT 21", 1, base, nullptr);
		if (!mh_db_ok(r)) {
			PQclear(r);
			return 500;
		}
		bool trouve = false;
		for (int k = 0; k < PQntuples(r) && !trouve; ++k) {
			const char *proposition = PQgetvalue(r, k, 0);
			if (reserve_dans_lot(noms, i, proposition))
				continue;
			pris = mh_nom_montage(db, &c->app->cfg, proposition, false, false, true);
			if (pris == MH_NOM_ERREUR)
				break;
			if (pris == MH_NOM_LIBRE)
				trouve = json_array_set_new(noms, i, json_string(proposition)) == 0;
		}
		PQclear(r);
		if (!trouve)
			return 409;
	}
	return 0;
}

static bool remise(mh_db *db, const char *id, bool creation)
{
	const char *v[] = {id, creation ? "true" : "false"};
	PGresult *r = mh_q(db, SQL_LIAISON_HEURE, 2, v, nullptr);
	bool ok = mh_db_ok(r) && !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	return ok;
}

static bool liens_valides(mh_db *db, const char *id)
{
	const char *v[] = {id};
	PGresult *r = mh_q(db, SQL_LIAISON_LIENS, 1, v, nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	return ok;
}

/* pairing::link_bases : 0 et `links` (tableau), ou -1, transaction annulée, ApiError écrite. */
static int link_bases(mh_ctx *c, mh_db *db, json_t *pairs, bool create, bool has_pos, double lat, double lon,
		      json_t *scopes, int64_t actor, json_t *links, bool remplacer, bool manuel)
{
	size_t ns = json_array_size(scopes);
	char **sv = calloc(ns ? ns : 1, sizeof *sv);
	size_t *sl = calloc(ns ? ns : 1, sizeof *sl);
	int rc = -1;
	if (!sv || !sl) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	for (size_t i = 0; i < ns; i++) {
		sv[i] = (char *)json_string_value(json_array_get(scopes, i));
		sl[i] = json_string_length(json_array_get(scopes, i));
	}
	size_t i;
	json_t *pr;
	json_array_foreach(pairs, i, pr)
	{
		json_t *pipe = json_array_get(pr, 0);
		const char *mp = json_string_value(json_array_get(pr, 1));
		size_t mpl = json_string_length(json_array_get(pr, 1));
		char m[512];
		for (size_t k = 0; k < i; k++) {
			json_t *o = json_array_get(json_array_get(pairs, k), 1);
			if (json_string_length(o) == mpl && !strncasecmp(json_string_value(o), mp, mpl)) {
				mh_db_rollback(db);
				snprintf(m, sizeof m, "le nom « %s » est donné deux fois : un nom de base par récepteur", mp);
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
				goto out;
			}
		}
		if (mh_nul_500(c, mp, mpl)) {
			mh_db_rollback(db);
			goto out;
		}
		const char *v[1] = {mp};
		PGresult *r = mh_q(db, "SELECT state, origin FROM bases WHERE mountpoint=$1 FOR UPDATE", 1, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_rollback(db);
			mh_db_error(c, r);
			PQclear(r);
			goto out;
		}
		bool exists = PQntuples(r) > 0;
		const char *etat = exists ? PQgetvalue(r, 0, 0) : "";
		bool archivee = !strcmp(etat, "archived"), quarantaine = !strcmp(etat, "quarantine");
		bool indisponible = exists && (strcmp(PQgetvalue(r, 0, 1), "local") ||
					      (strcmp(etat, "validation") && strcmp(etat, "active") && strcmp(etat, "degraded")));
		PQclear(r);
		if (archivee || quarantaine) {
			mh_db_rollback(db);
			snprintf(m, sizeof m, "la base %s est %s : changez son état dans sa fiche, puis acceptez",
				 mp, archivee ? "archivée" : "en quarantaine");
			mh_api_error(c, MH_E_CONFLICT, nullptr, m, 0);
			goto out;
		}
		if (indisponible) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_CONFLICT, nullptr, "base indisponible pour la liaison", 0);
			goto out;
		}
		enum mh_nom pris = mh_nom_montage(db, &c->app->cfg, mp, exists, false, true);
		if (pris != MH_NOM_LIBRE) {
			mh_db_rollback(db);
			if (pris == MH_NOM_ERREUR)
				mh_api_error(c, MH_E_INTERNAL, nullptr, "vérification du nom impossible", 0);
			else {
				snprintf(m, sizeof m, "le nom « %s » est déjà pris", mp);
				mh_api_error(c, MH_E_CONFLICT, nullptr, m, 0);
			}
			goto out;
		}
		bool created = !exists && create;
		if (created) {
			int place = manuel ? 1 : mh_attente_place(db);
			if (place != 1) {
				mh_db_rollback(db);
				mh_api_error(c, place ? MH_E_INTERNAL : MH_E_TOO_MANY, nullptr, "bases en attente", place ? 0 : 600);
				goto out;
			}
			/* create_base_tx */
			if (!mh_valid_mountpoint(mp, mpl)) {
				mh_db_rollback(db);
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
					     "nom de base invalide (lettres, chiffres, _ - . ; 100 car. max)", 0);
				goto out;
			}
			char pw[17], la[40], lo[40];
			if (mh_random_token(pw, 16) != 0) {
				mh_db_rollback(db);
				mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
				goto out;
			}
			mh_f64s(lat, la);
			mh_f64s(lon, lo);
			const char *v2[4] = {mp, has_pos ? la : nullptr, has_pos ? lo : nullptr, pw};
			static const unsigned t2[4] = {MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_TEXT};
			int st = mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_BASE_INSERT, 4, v2, nullptr, t2));
			mh_wipe(pw, sizeof pw);
			if (st != 0)
				goto out;
			const char *attente[] = {mp, manuel ? "true" : "false"};
			if (mh_tx_step(c, db, mh_q(db, MH_ATTENTE_AJOUT, 2, attente, nullptr)))
				goto out;
		} else if (!exists) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto out;
		}
		char pw[17];
		if (mh_random_token(pw, 16) != 0) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
			goto out;
		}
		const char *v3[2] = {mp, pw};
		static const unsigned t3[2] = {MH_OID_TEXT, MH_OID_TEXT};
		PGresult *publication = exists && remplacer ? mh_qt(db, SQL_LIAISON_RENOUVELER, 2, v3, nullptr, t3) :
							     mh_qt(db, SQL_PAIRING_SOURCE_IDS, 2, v3, nullptr, t3);
		int st = mh_tx_step(c, db, publication);
		mh_wipe(pw, sizeof pw);
		if (st != 0)
			goto out;
		char token[64], tid[13];
		if (mh_station_mint_tx(c, db, mp, mpl, sv, sl, ns, true, 365, actor, token, tid) != 0)
			goto out;
		json_array_append_new(links, json_pack("{s:O, s:s, s:s, s:s, s:b}", "pipeline", pipe, "mountpoint", mp, "token",
						       token, "token_id", tid, "created", created));
		mh_wipe(token, sizeof token);
	}
	rc = 0;
out:
	free(sv);
	free(sl);
	return rc;
}

/* ------------------------------------------------------------------ validation automatique */

/* pairing_auto::accept_inner : 1 et le nom de la base (alloué), 0 si laissée à l'administrateur,
 * -1 en cas d'erreur (journalisée, demande laissée à l'administrateur). */
static int accept_inner(mh_ctx *c, mh_db *db, const char *id, const policy_t *p, char **mp_out)
{
	*mp_out = nullptr;
	if (mh_db_begin(db) != 0)
		return -1;
	const char *vl[1] = {"2047110821"};
	static const unsigned tl[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_PAIRING_AUTO_LOCK, 1, vl, nullptr, tl);
	bool ok = mh_db_ok(r);
	PQclear(r);
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *row = ok ? mh_qt(db, SQL_PAIRING_AUTO_PENDING, 1, v, nullptr, t) : nullptr;
	if (!mh_db_ok(row)) {
		PQclear(row);
		mh_db_rollback(db);
		return -1;
	}
	if (PQntuples(row) != 1) {
		PQclear(row);
		mh_db_rollback(db);
		return 0;
	}
	/* name, peer_ip, proposed, pipelines, lat, lon */
	const char *ip = PQgetvalue(row, 0, 1);
	r = mh_q(db, SQL_LIAISON_JOUR_IP, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		PQclear(row);
		mh_db_rollback(db);
		return -1;
	}
	mh_places jour = mh_places_compter(r, ip);
	int64_t all = jour.tout, mine = jour.adresse;
	PQclear(r);
	json_t *proposed = pg_text_array_json(PQgetvalue(row, 0, 2)), *pipes = pg_text_array_json(PQgetvalue(row, 0, 3));
	json_t *names = json_array(), *why = json_array(), *links = json_array(), *pairs = json_array();
	int rc = -1;
	size_t take = json_array_size(pipes) > 1 ? json_array_size(pipes) : 1;
	for (size_t i = 0; i < json_array_size(proposed) && i < take; i++) {
		const char *m = json_string_value(json_array_get(proposed, i));
		size_t a, l;
		mh_trim_unicode(m, json_string_length(json_array_get(proposed, i)), &a, &l);
		json_array_append_new(names, json_stringn(m + a, l));
	}
	/* Le nom est une suggestion. Une Station déjà connue peut avoir perdu
	 * cette suggestion sans perdre la clé ni le numéro du récepteur. */
	for (size_t i = json_array_size(names); i < take; ++i)
		if (json_array_append_new(names, json_string("")))
			goto fail;
	size_t connues;
	int attribution = attribuer(c, db, id, pipes, names, true, false, true, &connues);
	if (attribution == 500)
		goto fail;
	/* Une Station dont une clé a été retirée peut redemander avec un autre
	 * identifiant de récepteur. Ce changement ne vaut pas nouvel accord de
	 * l'équipe. La marque deliee ne suffit pas : elle s'efface quand la base
	 * est confiée à un autre équipement. Une clé renommée par un accord, donc
	 * active sur la même base, ne compte pas. 403 : liaison retirée ou base
	 * arrêtée, même si le nom demandé est libre. 409 : nom déjà pris. */
	if (attribution != 403 && connues < take) {
		PGresult *retrait = mh_q(db, "SELECT FROM station_cles c JOIN pairing_requests p USING(station_pub)"
					" WHERE p.id=$1 AND c.revoked_at IS NOT NULL AND NOT EXISTS (SELECT FROM station_cles a"
					" WHERE a.station_pub=c.station_pub AND a.mountpoint=c.mountpoint"
					" AND a.revoked_at IS NULL) LIMIT 1", 1, v, nullptr);
		if (!mh_db_ok(retrait)) {
			PQclear(retrait);
			goto fail;
		}
		if (PQntuples(retrait))
			attribution = 403;
		PQclear(retrait);
	}
	bool reprise = !attribution && connues && connues == take;
	bool libre = !attribution && json_array_size(names) == take;
	bool has_pos = !is_null(row, 0, 4) && !is_null(row, 0, 5);
	double lat = has_pos ? strtod(PQgetvalue(row, 0, 4), nullptr) : 0, lon = has_pos ? strtod(PQgetvalue(row, 0, 5), nullptr) : 0;
	const char *first = json_string_value(json_array_get(names, 0));
	if (!reprise) {
		if (!p->enabled) {
			mh_db_rollback(db);
			rc = 0;
			goto out;
		}
		if (attribution == 403)
			json_array_append_new(why, json_string("un accès de cette Station a été retiré, ou sa base est arrêtée :"
							       " l'accord d'un opérateur est nécessaire"));
		for (size_t i = 0; i < (take ? take : 1); ++i) {
			const char *demande = json_string_value(json_array_get(proposed, i));
			decide(p, ip, PQgetvalue(row, 0, 0), demande, attribution != 409, has_pos, lat, lon, jour, why);
			if (json_array_size(why))
				break;
		}
		/* decide indique déjà les plafonds atteints avant le lot. */
		int64_t reseau = mh_places_reseau(p->max_per_day, p->max_per_ip_per_day), neuves = (int64_t)(take - connues);
		if (all < p->max_per_day && mine < p->max_per_ip_per_day && jour.reseau < reseau &&
		    (all + neuves > p->max_per_day || mine + neuves > p->max_per_ip_per_day || jour.reseau + neuves > reseau))
			json_array_append_new(why, json_string("plafond quotidien de bases atteint"));
	}
	if (json_array_size(why)) {
		char *ac = dump(json_pack("{s:b, s:O}", "accepted", false, "reasons", why));
		const char *v3[2] = {id, ac};
		static const unsigned t3[2] = {MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, SQL_PAIRING_AUTO_CHECKS, 2, v3, nullptr, t3);
		free(ac);
		ok = mh_db_ok(r);
		PQclear(r);
		if (!ok || mh_db_commit(db) != 0)
			goto fail;
		rc = 0;
		goto out;
	}
	if (!libre || !first)
		goto fail;
	size_t fa, fl;
	mh_trim_unicode(first, strlen(first), &fa, &fl);
	char *mp = strndup(first + fa, fl);
	json_t *scopes = json_pack("[s, s, s, s, s]", DEFAULT_SCOPES[0], DEFAULT_SCOPES[1], DEFAULT_SCOPES[2],
				   DEFAULT_SCOPES[3], DEFAULT_SCOPES[4]);
	for (size_t i = 0; i < json_array_size(names); i++) {
		json_t *pp = json_array_get(pipes, i);
		json_array_append_new(pairs, json_pack("[O, O]", pp ? pp : json_null(), json_array_get(names, i)));
	}
	/* Erreur de link_bases : réponse d'erreur écrite dans c->resp, effacée (la demande reste à
	 * l'administrateur ; seul le journal le dit). */
	mh_resp saved = c->resp;
	mh_resp_init(&c->resp);
	int lr = link_bases(c, db, pairs, true, has_pos, lat, lon, scopes, 0, links, false, false);
	mh_resp_free(&c->resp);
	c->resp = saved;
	if (lr != 0) {
		free(mp);
		json_decref(scopes);
		goto fail_norb;
	}
	json_t *l0 = json_array_get(links, 0);
	const char *token = json_string_value(json_object_get(l0, "token"));
	const char *tid = json_string_value(json_object_get(l0, "token_id"));
	char *checks = dump(json_pack("{s:b, s:{s:b, s:I, s:I, s:I, s:I, s:I}}", "accepted", true, "checks", "zone",
				      p->has_zone, "exclusions", (json_int_t)json_array_size(p->exclusions), "auto_today",
				      (json_int_t)all, "auto_today_ip", (json_int_t)mine, "max_per_day",
				      (json_int_t)p->max_per_day, "max_per_ip_per_day", (json_int_t)p->max_per_ip_per_day));
	char *lj = dump(json_incref(links));
	mh_buf sa;
	mh_buf_init(&sa, 0);
	text_array(scopes, &sa);
	const char *v4[7] = {id, mp, token, tid, sa.data, checks, lj};
	static const unsigned t4[7] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT_ARRAY, MH_OID_JSONB,
				       MH_OID_JSONB};
	r = mh_qt(db, SQL_PAIRING_AUTO_ACCEPT, 7, v4, nullptr, t4);
	ok = mh_db_ok(r) && !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	free(checks);
	free(lj);
	mh_buf_free(&sa);
	json_decref(scopes);
	if (!ok || !remise(db, id, !reprise)) {
		free(mp);
		mh_db_rollback(db);
		rc = 0;
		goto out;
	}
	char *det = dump(json_pack("{s:s, s:s, s:s, s:s}", "id", id, "ip", ip, "name", PQgetvalue(row, 0, 0), "token_id", tid));
	const char *v5[2] = {mp, det};
	static const unsigned t5[2] = {MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_PAIRING_AUTO_LOG, 2, v5, nullptr, t5);
	free(det);
	ok = mh_db_ok(r);
	PQclear(r);
	if (!ok || mh_db_commit(db) != 0) {
		free(mp);
		goto fail;
	}
	*mp_out = mp;
	/* Une reprise ne crée aucune base et ne peut pas s'annuler comme une création. */
	rc = reprise ? 2 : 1;
	goto out;
fail:
	mh_db_rollback(db);
fail_norb:
	mh_warn("appairage automatique %s : laissé à l'administrateur", id);
	rc = -1;
out:
	PQclear(row);
	json_decref(proposed);
	json_decref(pipes);
	json_decref(names);
	json_decref(why);
	json_decref(links);
	json_decref(pairs);
	return rc;
}

/* pairing_auto::try_accept : vrai si la demande est acceptée. */
static bool try_accept(mh_ctx *c, mh_db *db, const char *id)
{
	policy_t p;
	policy_load(db, &p);
	if (!mh_near_acces_rovers(&c->app->cfg)) {
		policy_free(&p);
		return false;
	}
	char *mp = nullptr;
	int r = accept_inner(c, db, id, &p, &mp);
	policy_free(&p);
	if (r == 2) {
		char reprise[160];
		snprintf(reprise, sizeof reprise, "pairing:%s", id);
		(void)mh_alert_resolve(db, reprise);
		free(mp);
		return true;
	}
	if (r != 1)
		return false;
	char err[256] = "";
	if (mh_caster_sync(db, &c->app->cfg, err, sizeof err) < 0)
		mh_warn("appairage automatique %s : caster non rechargé : %s", id, err);
	char key[160];
	snprintf(key, sizeof key, "pairing:%s", id);
	(void)mh_alert_resolve(db, key);
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *q = mh_qt(db, SQL_PAIRING_AUTO_NAME_IP, 1, v, nullptr, t);
	bool got = mh_db_ok(q) && PQntuples(q) == 1;
	const char *name = got ? PQgetvalue(q, 0, 0) : "", *ip = got ? PQgetvalue(q, 0, 1) : "";
	/* L'adresse entière reste dans la demande d'appairage ; dans l'alerte, abrégée (D4). */
	char abr[MH_IP_TRONQUEE_MAX];
	mh_ip_tronquee(ip, strlen(ip), abr);
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_putf(&m,
		    "validée automatiquement : Station « %s » (%s) reliée à la nouvelle base %s, en validation ; annulable dans Bases › Appairages",
		    *name ? name : "sans nom", abr, mp);
	char *data = dump(json_pack("{s:s, s:s}", "id", id, "mountpoint", mp));
	snprintf(key, sizeof key, "pairing-auto:%s", id);
	if (!mh_buf_failed(&m))
		(void)mh_alert_raise_data(db, key, "warning", "pairing", mp, m.data, data);
	free(data);
	mh_buf_free(&m);
	PQclear(q);
	free(mp);
	return true;
}

/* ------------------------------------------------------------------ routes de la Station */

/* NewRequest */
enum { F_PUB, F_COMMIT, F_NAME, F_EDITION, F_VERSION, F_MPS, F_LAT, F_LON, F_RECV, F_PIPES, F_WAIT, NF_OPEN };

static void open_req(mh_ctx *c);

/* POST /api/v1/pairing (public, HTTPS) */
void mh_h_pairing_open(mh_ctx *c)
{
	if (!mh_pairing_tls_only(c))
		return;
	open_req(c);
	mh_pairing_no_store(c);
}

/* Demandes révélées (`file`) ou seulement ouvertes : 1 s'il n'y a pas de place pour une de plus, 0 s'il y en a une, -1 en cas
 * d'erreur. */
static int place_refusee(mh_db *db, bool file, const char *ip, const char *cle)
{
	const char *v[1] = {cle};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = file ? mh_q(db, SQL_LIAISON_FILE, 0, nullptr, nullptr) : mh_q(db, SQL_LIAISON_OUVERTES, 0, nullptr, nullptr);
	PGresult *k = mh_db_ok(r) ? mh_qt(db, SQL_LIAISON_CONNUE, 1, v, nullptr, t) : nullptr;
	int rc = -1;
	if (mh_db_ok(k) && PQntuples(k) == 1) {
		policy_t p;
		policy_load(db, &p);
		mh_places places = mh_places_compter(r, ip);
		/* Dans la file, la clé est prouvée et n'a qu'une demande (SQL_LIAISON_REMPLACER). */
		places.cle = file ? 0 : strtoll(PQgetvalue(k, 0, 1), nullptr, 10);
		mh_place_refus x = mh_place_libre(places, p.max_pending, p.max_pending_per_ip, mh_db_bool(k, 0, 0));
		policy_free(&p);
		rc = x != MH_PLACE_LIBRE;
	}
	PQclear(k);
	PQclear(r);
	return rc;
}

static void open_req(mh_ctx *c)
{
	mh_field f[NF_OPEN] = {
		{.name = "station_pub", .type = MH_T_STR},     {.name = "commit", .type = MH_T_STR},
		{.name = "name", .type = MH_T_OPT_STR},	      {.name = "edition", .type = MH_T_OPT_STR},
		{.name = "version", .type = MH_T_OPT_STR},     {.name = "mountpoints", .type = MH_T_OPT_STRVEC},
		{.name = "lat", .type = MH_T_OPT_F64},	      {.name = "lon", .type = MH_T_OPT_F64},
		{.name = "receivers", .type = MH_T_OPT_VALUEVEC}, {.name = "pipelines", .type = MH_T_OPT_STRVEC},
		{.name = "wait", .type = MH_T_OPT_BOOL},
	};
	mh_db *db = nullptr;
	char *ca = nullptr, *name = nullptr, *edition = nullptr, *version = nullptr;
	json_t *mps = json_array(), *pipes = json_array(), *recv = json_array();
	mh_buf amps, apipes, arecv;
	mh_buf_init(&amps, 0);
	mh_buf_init(&apipes, 0);
	mh_buf_init(&arecv, 0);
	bool tx = false;
	if (mh_body_axum(c, "NewRequest", f, NF_OPEN) != 0)
		goto out;
	size_t cal;
	char fp[100];
	if (!mh_tls_public_info(&c->app->cfg, &ca, &cal, fp)) {
		perr(c, 503, "tls_disabled", "HTTPS des stations non activé sur ce hub");
		goto out;
	}
	unsigned char pk[32];
	if (!mh_pairing_parse_pub(f[F_PUB].s, f[F_PUB].len, pk)) {
		perr(c, 400, "invalid_key", "station_pub : ed25519:<base64 de 32 octets>");
		goto out;
	}
	size_t ca0, cl;
	mh_trim_unicode(f[F_COMMIT].s, f[F_COMMIT].len, &ca0, &cl);
	char commit[65];
	bool cok = cl == 64;
	for (size_t i = 0; cok && i < 64; i++) {
		char ch = f[F_COMMIT].s[ca0 + i];
		if (ch >= 'A' && ch <= 'Z')
			ch = (char)(ch - 'A' + 'a');
		cok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
		commit[i] = ch;
	}
	if (!cok) {
		perr(c, 400, "invalid_commit", "commit : SHA-256 hexadécimal");
		goto out;
	}
	commit[64] = '\0';
	if (!(db = mh_db_or_500(c)))
		goto out;
	if (expire(db) != 0 || mh_db_begin(db) != 0) {
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	tx = true;
	PGresult *r = mh_q(db, SQL_PAIRING_OPEN_LOCK, 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok) {
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	size_t pa, pl;
	mh_trim_unicode(f[F_PUB].s, f[F_PUB].len, &pa, &pl);
	char *cle = strndup(f[F_PUB].s + pa, pl);
	int refus = cle ? place_refusee(db, false, c->peer_ip, cle) : -1;
	free(cle);
	if (refus < 0) {
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	if (refus) {
		mh_resp_header(&c->resp, "retry-after", "120");
		perr(c, 429, "too_many_requests", "trop de demandes d'appairage en attente : réessayer dans quelques minutes");
		goto out;
	}
	char tok[13], id[17];
	unsigned char rn[16];
	char nonce[32];
	if (mh_random_token(tok, 12) != 0 || RAND_bytes(rn, 16) != 1) {
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	snprintf(id, sizeof id, "pr1.%s", tok);
	size_t nl = mh_b64_encode(MH_B64_STD, rn, 16, nonce);
	while (nl % 4)
		nonce[nl++] = '=';
	nonce[nl] = '\0';
	bool longue = f[F_WAIT].present && f[F_WAIT].b, nom_utile = false;
	for (size_t i = 0; i < f[F_MPS].nsv && json_array_size(mps) < 16; i++) {
		char *m = clean(f[F_MPS].sv[i], f[F_MPS].svl[i], 100);
		if (m && mh_valid_mountpoint(m, strlen(m))) {
			json_array_append_new(mps, json_string(m));
			nom_utile = true;
		} else if (longue) {
			/* Le nom n'est qu'une suggestion : place gardée vide, un nom par récepteur. */
			json_array_append_new(mps, json_string(""));
		}
		free(m);
	}
	for (size_t i = 0; i < f[F_PIPES].nsv && i < 16; i++) {
		char *m = clean(f[F_PIPES].sv[i], f[F_PIPES].svl[i], 64);
		json_array_append_new(pipes, json_string(m ? m : ""));
		free(m);
	}
	bool sans_nom = longue && !nom_utile;
	if (sans_nom)
		json_array_clear(mps);
	bool bad = (!sans_nom && json_array_size(pipes) > json_array_size(mps)) ||
		   (longue && (f[F_PIPES].nsv > 16 || f[F_MPS].nsv > 16));
	for (size_t i = 0; !bad && i < json_array_size(pipes); i++) {
		const char *p = json_string_value(json_array_get(pipes, i));
		bad = !*p;
		for (size_t j = 0; j < i; ++j)
			if (!strcmp(p, json_string_value(json_array_get(pipes, j))))
				bad = true;
		for (; !bad && *p; p++)
			bad = !((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_' ||
				*p == '-' || *p == '.');
	}
	if (bad) {
		perr(c, 400, "invalid_pipelines", "pipelines : un identifiant de récepteur par nom de base proposé");
		goto out;
	}
	bool has_pos = f[F_LAT].present && f[F_LON].present && isfinite(f[F_LAT].d) && isfinite(f[F_LON].d) &&
		       f[F_LAT].d >= -90.0 && f[F_LAT].d <= 90.0 && f[F_LON].d >= -180.0 && f[F_LON].d <= 180.0;
	char la[40], lo[40];
	if (has_pos) {
		mh_f64s(round(f[F_LAT].d * 100.0) / 100.0, la);
		mh_f64s(round(f[F_LON].d * 100.0) / 100.0, lo);
	}
	if (f[F_RECV].present) {
		size_t i;
		json_t *x;
		json_array_foreach(f[F_RECV].j, i, x)
		{
			json_t *t = json_is_string(x) ? x : nullptr;
			if (!t && json_is_string(json_object_get(x, "model")))
				t = json_object_get(x, "model");
			if (!t && json_is_string(json_object_get(x, "id")))
				t = json_object_get(x, "id");
			char *m = clean(t ? json_string_value(t) : nullptr, t ? json_string_length(t) : 0, 64);
			if (m && *m && json_array_size(recv) < 16)
				json_array_append_new(recv, json_string(m));
			free(m);
		}
	}
	name = clean(f[F_NAME].present ? f[F_NAME].s : nullptr, f[F_NAME].len, 64);
	edition = clean(f[F_EDITION].present ? f[F_EDITION].s : nullptr, f[F_EDITION].len, 16);
	version = clean(f[F_VERSION].present ? f[F_VERSION].s : nullptr, f[F_VERSION].len, 32);
	char *pub = strndup(f[F_PUB].s + pa, pl);
	text_array(mps, &amps);
	text_array(recv, &arecv);
	text_array(pipes, &apipes);
	if (!name || !edition || !version || !pub || mh_buf_failed(&amps) || mh_buf_failed(&arecv) ||
	    mh_buf_failed(&apipes) || memchr(name, 0, strlen(name) + 1) != name + strlen(name)) {
		free(pub);
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	const char *v[16] = {id,	  pub,	       commit,	     nonce,	   fp,	  name,
			     edition,	  version,     amps.data,    c->peer_ip,   longue ? "10080" : TTL_MIN, REVEAL_MIN,
			     has_pos ? la : nullptr, has_pos ? lo : nullptr, arecv.data, apipes.data};
	static const unsigned t[16] = {MH_OID_TEXT,	  MH_OID_TEXT,	     MH_OID_TEXT, MH_OID_TEXT,
				       MH_OID_TEXT,	  MH_OID_TEXT,	     MH_OID_TEXT, MH_OID_TEXT,
				       MH_OID_TEXT_ARRAY, MH_OID_TEXT,	     MH_OID_INT4, MH_OID_INT4,
				       MH_OID_FLOAT8,	  MH_OID_FLOAT8,     MH_OID_TEXT_ARRAY, MH_OID_TEXT_ARRAY};
	r = mh_qt(db, SQL_PAIRING_OPEN_INSERT, 16, v, nullptr, t);
	free(pub);
	if (longue && mh_db_ok(r)) {
		const char *identifiant[] = {id};
		PGresult *a = mh_q(db, "UPDATE pairing_requests SET attente_longue=true WHERE id=$1",
				   1, identifiant, nullptr);
		ok = mh_db_ok(a) && !strcmp(PQcmdTuples(a), "1");
		PQclear(a);
	}
	if (!ok || !mh_db_ok(r) || PQntuples(r) != 1 || mh_db_commit(db) != 0) {
		PQclear(r);
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	tx = false;
	mh_resp_json(c, 201,
		     json_pack("{s:s, s:s, s:s%, s:s, s:o, s:o, s:i}", "id", id, "hub_nonce", nonce, "ca_pem", ca, cal,
			       "ca_fingerprint_sha256", fp, "expires_at", jutc(r, 0, 0), "reveal_before", jutc(r, 0, 1),
			       "poll_s", 3));
	PQclear(r);
out:
	if (tx)
		mh_db_rollback(db);
	free(ca);
	free(name);
	free(edition);
	free(version);
	json_decref(mps);
	json_decref(pipes);
	json_decref(recv);
	mh_buf_free(&amps);
	mh_buf_free(&apipes);
	mh_buf_free(&arecv);
	mh_fields_free(f, NF_OPEN);
	if (db)
		mh_db_release(c->app->db, db);
}

/* Début commun des routes signées : chemin, connexion, demande chargée et signature vérifiée. */
static PGresult *begin_signed(mh_ctx *c, mh_db **db, const char **id, size_t *idl, const char *method,
			      const char *suffix, const char *body, size_t bl)
{
	*db = nullptr;
	*id = mh_bases_path(c, "id", idl);
	if (!*id || !(*db = mh_db_or_500(c)))
		return nullptr;
	PGresult *r = load(c, *db, *id, *idl);
	if (!r)
		return nullptr;
	char *path = signed_path(*id, *idl, suffix);
	bool ok = path && authed(c, r, method, path, body, bl);
	free(path);
	if (!ok) {
		PQclear(r);
		return nullptr;
	}
	return r;
}

static void reveal(mh_ctx *c);

/* POST /api/v1/pairing/{id}/reveal (signée) */
void mh_h_pairing_reveal(mh_ctx *c)
{
	if (!mh_pairing_tls_only(c))
		return;
	reveal(c);
	mh_pairing_no_store(c);
}

static void reveal(mh_ctx *c)
{
	mh_db *db;
	const char *id;
	size_t idl;
	const char *body = c->body ? c->body : "";
	PGresult *r = begin_signed(c, &db, &id, &idl, "POST", "/reveal", body, c->body_len);
	mh_field f[1] = {{.name = "station_nonce", .type = MH_T_STR}};
	mh_buf err, nb;
	mh_buf_init(&err, 0);
	mh_buf_init(&nb, 64);
	char *msg = nullptr;
	if (!r)
		goto out;
	/* Jamais révélée et délai passé : la même réponse, que la demande soit encore ouverte ou déjà
	 * close par « expire ». */
	bool ouverte = !strcmp(PQgetvalue(r, 0, C_STATE), "opened");
	bool manquee = !strcmp(PQgetvalue(r, 0, C_STATE), "expired") && is_null(r, 0, C_SNONCE);
	if (!ouverte && !manquee) {
		perr(c, 409, "bad_state", "demande déjà révélée, close ou expirée");
		goto out;
	}
	if (manquee || !after_now(PQgetvalue(r, 0, C_REVEAL))) {
		perr(c, 409, "too_late", "révélation trop tardive : relancer la demande");
		goto out;
	}
	if (mh_serde_struct(body, c->body_len, "Reveal", f, 1, &err) != 0) {
		perr(c, 400, "invalid_body", "station_nonce attendu");
		goto out;
	}
	size_t na, nl;
	mh_trim_unicode(f[0].s, f[0].len, &na, &nl);
	if (mh_b64_std_decode(f[0].s + na, nl, &nb) != 0 || mh_buf_failed(&nb)) {
		perr(c, 400, "invalid_nonce", "station_nonce : base64");
		goto out;
	}
	char h[65];
	mh_sha256_hex(nb.data ? nb.data : "", nb.len, h);
	if (nb.len != 16 || strcmp(h, PQgetvalue(r, 0, C_COMMIT)) != 0) {
		perr(c, 400, "commit_mismatch", "aléa différent de l'engagement");
		goto out;
	}
	char *sn = strndup(f[0].s + na, nl), code[10];
	if (!sn || memchr(f[0].s + na, 0, nl) ||
	    mh_pairing_code(PQgetvalue(r, 0, C_CAFP), PQgetvalue(r, 0, C_PUB), sn, PQgetvalue(r, 0, C_HNONCE), code) != 0) {
		free(sn);
		perr(c, 400, "invalid_proof", "preuve invalide");
		goto out;
	}
	const char *v[3] = {id, sn, code};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	/* Après signature uniquement. Le remplacement et le passage dans la file sont indivisibles. */
	const char *meme[] = {id, PQgetvalue(r, 0, C_PUB)};
	if (mh_db_begin(db)) {
		free(sn);
		perr(c, 500, "internal", "transaction indisponible");
		goto out;
	}
	PGresult *u = mh_q(db, SQL_PAIRING_OPEN_LOCK, 0, nullptr, nullptr);
	bool verrou = mh_db_ok(u);
	PQclear(u);
	PGresult *anciennes = verrou ? mh_q(db, SQL_LIAISON_REMPLACER, 2, meme, nullptr) : nullptr;
	u = mh_db_ok(anciennes) ? mh_q(db, "SELECT coalesce(peer_ip,'') FROM pairing_requests WHERE id=$1", 1, meme, nullptr) : nullptr;
	int refus = mh_db_ok(u) && PQntuples(u) == 1 ? place_refusee(db, true, PQgetvalue(u, 0, 0), meme[1]) : -1;
	bool lisible = refus >= 0, plein = refus > 0;
	PQclear(u);
	if (!lisible || plein) {
		free(sn);
		mh_db_rollback(db);
		PQclear(anciennes);
		if (plein) {
			mh_resp_header(&c->resp, "retry-after", "60");
			perr(c, 429, "too_many_requests", "file de demandes pleine");
		} else {
			perr(c, 500, "internal", "file indisponible");
		}
		goto out;
	}
	u = mh_qt(db, SQL_PAIRING_REVEAL, 3, v, nullptr, t);
	bool ok = mh_db_ok(u) && !strcmp(PQcmdTuples(u), "1");
	PQclear(u);
	free(sn);
	if (!ok || mh_db_commit(db)) {
		mh_db_rollback(db);
		PQclear(anciennes);
		perr(c, 409, "bad_state", "demande déjà révélée");
		goto out;
	}
	for (int i = 0; i < PQntuples(anciennes); ++i) {
		char precedente[160];
		snprintf(precedente, sizeof precedente, "pairing:%s", PQgetvalue(anciennes, i, 0));
		(void)mh_alert_resolve(db, precedente);
	}
	PQclear(anciennes);
	if (try_accept(c, db, id)) {
		msg = station_message("accepted", "auto", nullptr);
		mh_resp_json(c, 200,
			     json_pack("{s:s, s:s, s:s, s:s}", "code", code, "state", "accepted", "decided_by", "auto", "message",
				       msg ? msg : ""));
		goto out;
	}
	const char *v2[1] = {id};
	static const unsigned t2[1] = {MH_OID_TEXT};
	u = mh_qt(db, SQL_PAIRING_REVEAL_IP, 1, v2, nullptr, t2);
	const char *ip = mh_db_ok(u) && PQntuples(u) == 1 ? PQgetvalue(u, 0, 0) : "";
	const char *name = PQgetvalue(r, 0, C_NAME);
	char abr[MH_IP_TRONQUEE_MAX];
	mh_ip_tronquee(ip, strlen(ip), abr); /* adresse abrégée dans l'alerte (D4) */
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_putf(&m,
		    "demande d'appairage : Station « %s » (%s) : à accepter ou refuser dans Bases › Appairages",
		    *name ? name : "sans nom", abr);
	char key[160];
	snprintf(key, sizeof key, "pairing:%s", id);
	char *data = dump(json_pack("{s:s}", "id", id));
	if (!mh_buf_failed(&m))
		(void)mh_alert_raise_data(db, key, "warning", "pairing", nullptr, m.data, data);
	free(data);
	mh_buf_free(&m);
	PQclear(u);
	msg = station_message("pending", nullptr, nullptr);
	mh_resp_json(c, 200, json_pack("{s:s, s:s, s:s}", "code", code, "state", "pending", "message", msg ? msg : ""));
out:
	free(msg);
	PQclear(r);
	mh_buf_free(&err);
	mh_buf_free(&nb);
	mh_fields_free(f, 1);
	if (db)
		mh_db_release(c->app->db, db);
}

static void poll_req(mh_ctx *c);

/* GET /api/v1/pairing/{id} (signée) */
void mh_h_pairing_poll(mh_ctx *c)
{
	if (!mh_pairing_tls_only(c))
		return;
	poll_req(c);
	mh_pairing_no_store(c);
}

/* pairing::station_bases */
static json_t *station_bases(mh_db *db, const char *id, const char *mp, const char *tk)
{
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_PAIRING_LINKS, 1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		return nullptr;
	}
	json_t *links = is_null(r, 0, 0) ? nullptr : mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
	PQclear(r);
	if (!json_is_array(links) || !json_array_size(links)) {
		json_decref(links);
		links = json_pack("[{s:n, s:s, s:s}]", "pipeline", "mountpoint", mp, "token", tk);
	}
	json_t *out = json_array();
	size_t i;
	json_t *l;
	json_array_foreach(links, i, l)
	{
		json_t *mv = json_object_get(l, "mountpoint");
		const char *m = json_is_string(mv) ? json_string_value(mv) : "";
		const char *v2[1] = {m};
		r = mh_qt(db, SQL_PAIRING_SOURCE, 1, v2, nullptr, t);
		if (!mh_db_ok(r)) {
			PQclear(r);
			json_decref(out);
			json_decref(links);
			return nullptr;
		}
		bool has = PQntuples(r) == 1;
		json_t *pv = json_object_get(l, "pipeline"), *tv = json_object_get(l, "token");
		json_array_append_new(out, json_pack("{s:O, s:s, s:O, s:o, s:o}", "pipeline", pv ? pv : json_null(), "mountpoint",
						     m, "token", tv ? tv : json_null(), "source_user",
						     has ? jstr(r, 0, 0) : json_null(), "source_password",
						     has ? jstr(r, 0, 1) : json_null()));
		PQclear(r);
	}
	json_decref(links);
	return out;
}

static void poll_req(mh_ctx *c)
{
	mh_db *db;
	const char *id;
	size_t idl;
	PGresult *r = begin_signed(c, &db, &id, &idl, "GET", "", "", 0), *d = nullptr;
	char *msg = nullptr, *ca = nullptr, *key = nullptr;
	json_t *v = nullptr;
	if (!r)
		goto out;
	const char *vi[1] = {id};
	static const unsigned ti[1] = {MH_OID_TEXT};
	if (!strcmp(PQgetvalue(r, 0, C_STATE), "pending")) {
		PGresult *a = mh_q(db, SQL_LIAISON_PROLONGER, 1, vi, nullptr);
		bool ok = mh_db_ok(a);
		bool revoir = ok && PQntuples(a) == 1 && mh_db_bool(a, 0, 0);
		PQclear(a);
		if (!ok) {
			perr(c, 500, "internal", "attente indisponible");
			goto out;
		}
		if (revoir)
			(void)try_accept(c, db, id);
		PQclear(r);
		r = load(c, db, id, idl);
		if (!r)
			goto out;
	}
	d = mh_qt(db, SQL_PAIRING_POLL_DECISION, 1, vi, nullptr, ti);
	bool dk = mh_db_ok(d) && PQntuples(d) == 1;
	const char *how = dk && !is_null(d, 0, 0) ? PQgetvalue(d, 0, 0) : nullptr;
	const char *reason = dk && !is_null(d, 0, 1) ? PQgetvalue(d, 0, 1) : nullptr;
	const char *state = PQgetvalue(r, 0, C_STATE);
	msg = station_message(state, how, reason);
	v = json_pack("{s:s, s:o, s:o, s:o, s:o, s:o, s:s}", "state", state, "code", jstr(r, 0, C_CODE), "expires_at",
		      jutc(r, 0, C_EXP), "decided_by", how ? json_string(how) : json_null(), "reason",
		      reason ? json_string(reason) : json_null(), "decided_at", dk ? jutc(d, 0, 2) : json_null(), "message",
		      msg ? msg : "");
	if (!strcmp(state, "accepted") && !is_null(r, 0, C_MP) && !is_null(r, 0, C_TOKEN)) {
		if (!liens_valides(db, id)) {
			perr(c, 409, "unavailable", "liaison indisponible");
			goto out;
		}
		size_t cal;
		char fp[100];
		if (!mh_tls_public_info(&c->app->cfg, &ca, &cal, fp)) {
			perr(c, 409, "ca_changed", "AC indisponible");
			goto out;
		}
		if (strcmp(fp, PQgetvalue(r, 0, C_CAFP)) != 0) {
			perr(c, 409, "ca_changed", "AC modifiée : recommencer");
			goto out;
		}
		if (!(key = mh_updates_public_key(c, db))) {
			perr(c, 503, "key_unavailable", "clé indisponible");
			goto out;
		}
		json_t *bases = station_bases(db, id, PQgetvalue(r, 0, C_MP), PQgetvalue(r, 0, C_TOKEN));
		if (!bases) {
			perr(c, 500, "internal", "erreur interne");
			goto out;
		}
		int64_t port = c->app->cfg.has_public_caster_port ? c->app->cfg.public_caster_port : 2101;
		json_object_set_new(v, "hub",
				    json_pack("{s:o, s:o, s:o, s:s%, s:s, s:I, s:o}", "mountpoint", jstr(r, 0, C_MP), "token",
					      jstr(r, 0, C_TOKEN), "scopes",
					      is_null(r, 0, C_SCOPES) ? json_null() : pg_text_array_json(PQgetvalue(r, 0, C_SCOPES)),
					      "ca_pem", ca, cal, "update_signing_key", key, "caster_port", (json_int_t)port, "bases",
					      bases));
	}
	mh_resp_json(c, 200, v);
	v = nullptr;
out:
	json_decref(v);
	free(msg);
	free(ca);
	free(key);
	PQclear(d);
	PQclear(r);
	if (db)
		mh_db_release(c->app->db, db);
}

static void confirm_req(mh_ctx *c);

/* POST /api/v1/pairing/{id}/confirm (signée) */
void mh_h_pairing_confirm(mh_ctx *c)
{
	if (!mh_pairing_tls_only(c))
		return;
	confirm_req(c);
	mh_pairing_no_store(c);
}

static void confirm_req(mh_ctx *c)
{
	mh_db *db;
	const char *id;
	size_t idl;
	PGresult *r = begin_signed(c, &db, &id, &idl, "POST", "/confirm", c->body ? c->body : "", c->body_len);
	if (!r)
		goto out;
	const char *state = PQgetvalue(r, 0, C_STATE);
	if (!strcmp(state, "done")) {
		mh_resp_json(c, 200, json_pack("{s:s}", "state", "done"));
		goto out;
	}
	if (strcmp(state, "accepted") != 0) {
		perr(c, 409, "bad_state", "demande non acceptée");
		goto out;
	}
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	if (mh_db_begin(db)) {
		perr(c, 500, "internal", "transaction indisponible");
		goto out;
	}
	if (mh_attente_place(db) < 0 || !liens_valides(db, id)) {
		mh_db_rollback(db);
		perr(c, 409, "bad_state", "liaison indisponible");
		goto out;
	}
	PGresult *u = mh_qt(db, SQL_PAIRING_CONFIRM, 1, v, nullptr, t);
	bool ok = mh_db_ok(u) && !strcmp(PQcmdTuples(u), "1");
	PQclear(u);
	if (!ok) {
		mh_db_rollback(db);
		perr(c, 409, "bad_state", "demande close ou expirée");
		goto out;
	}
	u = mh_q(db, SQL_LIAISON_CONFIRMER, 1, v, nullptr);
	ok = mh_db_ok(u) && strcmp(PQcmdTuples(u), "0");
	PQclear(u);
	if (!ok || mh_db_commit(db)) {
		mh_db_rollback(db);
		perr(c, 500, "internal", "liaison non enregistrée");
	} else {
		mh_resp_json(c, 200, json_pack("{s:s}", "state", "done"));
	}
out:
	PQclear(r);
	if (db)
		mh_db_release(c->app->db, db);
}

static void withdraw(mh_ctx *c);

/* POST /api/v1/pairing/{id}/withdraw (signée) */
void mh_h_pairing_cancel(mh_ctx *c)
{
	if (!mh_pairing_tls_only(c))
		return;
	withdraw(c);
	mh_pairing_no_store(c);
}

static void withdraw(mh_ctx *c)
{
	mh_db *db;
	const char *id;
	size_t idl;
	PGresult *r = begin_signed(c, &db, &id, &idl, "POST", "/withdraw", c->body ? c->body : "", c->body_len);
	if (!r)
		goto out;
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *u = mh_qt(db, SQL_PAIRING_WITHDRAW, 1, v, nullptr, t);
	if (!mh_db_ok(u)) {
		PQclear(u);
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	bool closed = PQntuples(u) == 1;
	PQclear(u);
	if (closed) {
		char key[160];
		snprintf(key, sizeof key, "pairing:%s", id);
		(void)mh_alert_resolve(db, key);
		mh_resp_json(c, 200, json_pack("{s:s}", "state", "cancelled"));
		goto out;
	}
	u = mh_qt(db, SQL_PAIRING_WITHDRAW_STATE, 1, v, nullptr, t);
	if (!mh_db_ok(u)) {
		PQclear(u);
		perr(c, 500, "internal", "erreur interne");
		goto out;
	}
	const char *s = PQntuples(u) == 1 ? PQgetvalue(u, 0, 0) : "";
	if (!strcmp(s, "refused") || !strcmp(s, "expired") || !strcmp(s, "cancelled"))
		mh_resp_json(c, 200, json_pack("{s:s}", "state", s));
	else if (!strcmp(s, "accepted") || !strcmp(s, "done"))
		perr(c, 409, "already_accepted", "demande déjà acceptée : la liaison a peut-être été remise, ne pas annuler");
	else
		perr(c, 409, "bad_state", "état inattendu");
	PQclear(u);
out:
	PQclear(r);
	if (db)
		mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ routes de l'opérateur */

/* Une entrée par clé confirmée. Pour une base sans clé, les accès réels
 * font foi, même si les anciennes demandes ne sont plus disponibles.
 * Un mot de passe seul ne publie que dans les états servis par le caster.
 * La confirmation doit toujours désigner la même installation. */
#define LIEES \
	"WITH groupes AS (" \
	" SELECT c.station_pub,(array_agg(c.station_name ORDER BY c.last_at DESC,c.pipeline))[1] AS nom," \
	" array_agg(DISTINCT c.mountpoint ORDER BY c.mountpoint) AS noms," \
	" encode(sha256(convert_to(jsonb_agg(jsonb_build_array(c.station_pub,c.pipeline,c.mountpoint," \
	" extract(epoch FROM c.last_at)) ORDER BY c.pipeline)::text,'UTF8')),'hex') AS identifiant,'paired' AS genre" \
	" FROM station_cles c JOIN bases b USING(mountpoint)" \
	" WHERE c.revoked_at IS NULL AND b.origin='local'" \
	" GROUP BY c.station_pub HAVING $1::text IS NULL OR bool_or(c.mountpoint=$1)" \
	" UNION ALL SELECT ''::text,b.mountpoint,ARRAY[b.mountpoint]," \
	" encode(sha256(convert_to(jsonb_build_array(b.mountpoint,b.source_password,b.api_token_hash," \
	" t.jetons,i.invitations)::text,'UTF8')),'hex')," \
	" CASE WHEN t.jetons IS NULL AND i.invitations IS NULL AND b.api_token_hash IS NULL" \
	" THEN 'password' ELSE 'legacy' END FROM bases b" \
	" LEFT JOIN (SELECT mountpoint,array_agg(token_id ORDER BY token_id) jetons FROM station_tokens" \
	" WHERE revoked_at IS NULL AND (expires_at IS NULL OR expires_at>now()) GROUP BY mountpoint) t USING(mountpoint)" \
	" LEFT JOIN (SELECT mountpoint,array_agg(id ORDER BY id) invitations FROM station_invitations" \
	" WHERE revoked_at IS NULL AND (state='confirmed' OR (state IN ('issued','claimed') AND expires_at>now()))" \
	" GROUP BY mountpoint) i USING(mountpoint)" \
	" WHERE b.origin='local' AND ($1 IS NULL OR b.mountpoint=$1)" \
	" AND (t.jetons IS NOT NULL OR i.invitations IS NOT NULL OR b.api_token_hash IS NOT NULL" \
	" OR (nullif(b.source_password,'') IS NOT NULL AND b.state IN ('validation','active','degraded')))" \
	" AND NOT EXISTS (SELECT FROM station_cles c WHERE c.mountpoint=b.mountpoint AND c.revoked_at IS NULL)) "

void mh_h_c_seul_stations_liees(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q = {.name = "mountpoint", .type = MH_Q_STR};
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR) || mh_require_human(c, &u) || mh_query_deny(c, &q, 1))
		goto fait;
	if (q.present && !mh_valid_mountpoint(q.s, q.len)) {
		perr(c, 400, "invalid_mountpoint", "nom de base incorrect");
		goto fait;
	}
	const char *v[] = {q.present ? q.s : nullptr};
	json_t *liste = mh_json_cell(c, mh_q(db, LIEES
		"SELECT coalesce(json_agg(json_build_object('station_id',g.identifiant,'name',"
		" coalesce(nullif(g.nom,''),g.noms[1]),'mountpoints',g.noms,'kind',g.genre) ORDER BY g.noms),'[]'::json)"
		" FROM groupes g",
		1, v, nullptr));
	if (liste)
		mh_resp_json(c, 200, json_pack("{s:o}", "stations", liste));
fait:
	mh_qfields_free(&q, 1);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}

/* Recharger les droits avant de couper les sources déjà connectées. Même si
 * le rechargement échoue, tenter la coupure de chaque source. Jamais un rover. */
static bool arreter_publication(mh_db *db, const mh_config *cfg, PGresult *bases)
{
	char err[256];
	bool ok = mh_caster_sync_forced(db, cfg, err, sizeof err) >= 0;
	mh_cnet net;
	if (mh_mapi_net(cfg, &net, err, sizeof err) != 0)
		return false;
	if (!mh_couper_sources(cfg, &net, bases))
		ok = false;
	mh_cnet_free(&net);
	return ok;
}

/* POST /api/v1/bases/{mp}/unlink-station. Les autorisations de publication,
 * les jetons (y compris les renouvellements) et les remises non terminées
 * sont retirés ensemble. Aucune transition d'état ni suppression de base. */
void mh_h_c_seul_station_delier(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	json_t *body = nullptr;
	PGresult *bases = nullptr;
	bool tx = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto fin;
	size_t n;
	const char *mp = mh_bases_path(c, "mp", &n);
	if (!mp || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_require_human(c, &u) ||
	    mh_step_up(c, db, &u) || mh_body_value(c, &body))
		goto fait;
	json_t *id = json_object_get(body, "station_id");
	const char *identifiant = json_string_value(id);
	if (!mh_valid_mountpoint(mp, n) || json_object_size(body) != 1 || !identifiant ||
	    json_string_length(id) != 64 || strspn(identifiant, "0123456789abcdef") != 64) {
		perr(c, 400, "invalid_request", "liaison à préciser");
		goto fait;
	}
	if (mh_db_begin(db)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto fait;
	}
	tx = true;
	if (mh_attente_place(db) < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "verrou des liaisons indisponible", 0);
		goto fait;
	}
	const char *selection[] = {mp, identifiant};
	bases = mh_q(db, LIEES "SELECT b.mountpoint,g.station_pub FROM groupes g"
		     " JOIN bases b ON b.mountpoint=ANY(g.noms) WHERE g.identifiant=$2"
		     " ORDER BY b.mountpoint FOR UPDATE OF b", 2, selection, nullptr);
	if (!mh_db_ok(bases)) {
		mh_db_error(c, bases);
		goto fait;
	}
	if (!PQntuples(bases)) {
		perr(c, 409, "station_changed", "la liaison a changé, actualiser la liste");
		goto fait;
	}
	char acteur[32];
	mh_i64s(u.id, acteur);
	for (int k = 0; k < PQntuples(bases); ++k) {
		const char *v[] = {PQgetvalue(bases, k, 0), PQgetvalue(bases, k, 1), acteur};
		if ((!*v[1] && mh_tx_step(c, db, mh_q(db, SQL_LIAISON_MEMOIRE, 1, v, nullptr))) ||
		    mh_tx_step(c, db, mh_q(db, SQL_LIAISON_ARRETER_BASE, 1, v, nullptr)) ||
		    mh_tx_step(c, db, mh_q(db,
			"WITH cles AS (UPDATE station_cles SET revoked_at=now(),deliee=(station_pub=$2)"
			" WHERE mountpoint=$1 AND revoked_at IS NULL),"
			" jetons AS (UPDATE station_tokens SET revoked_at=now() WHERE mountpoint=$1 AND revoked_at IS NULL),"
			" invitations AS (UPDATE station_invitations SET state='revoked',revoked_at=now(),"
			" receipt_token=NULL,receipt_until=NULL WHERE mountpoint=$1 AND state IN ('issued','claimed','confirmed')),"
			" retirer AS (UPDATE bases SET source_password=NULL,api_token_hash=NULL,updated_at=now()"
			" WHERE mountpoint=$1 AND origin='local')"
			" INSERT INTO moderation_log (actor,action,target,details)"
			" VALUES (NULLIF($3::bigint,0),'station_unlinked',$1,'{}'::jsonb)", 3, v, nullptr))) {
			tx = false; /* mh_tx_step a déjà annulé la transaction */
			goto fait;
		}
	}
	tx = false;
	if (mh_db_commit(db)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto fait;
	}
	if (!arreter_publication(db, &c->app->cfg, bases)) {
		mh_warn("Station déliée : arrêt de la publication à vérifier");
		mh_resp_json(c, 502, json_pack("{s:s,s:s}", "code", "publication_pending", "error",
					      "accès retirés, arrêt de la publication à vérifier"));
	} else {
		mh_resp_json(c, 200, json_pack("{s:b}", "ok", true));
	}
fait:
	if (tx)
		mh_db_rollback(db);
	PQclear(bases);
	json_decref(body);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}

/* Un nom pris par un tiers peut recevoir un suffixe. Montrer le résultat
 * du même calcul que lors de l'accord, sans réserver ni créer de base. */
static void annoncer_noms(mh_ctx *c, mh_db *db, const char *id, json_t *demande)
{
	json_t *existantes = json_object_get(demande, "existing_bases");
	json_t *propositions = json_object_get(demande, "proposed");
	json_t *pipes = json_object_get(demande, "pipelines");
	size_t n = json_array_size(pipes);
	if (!n)
		n = 1;
	bool conflit = false;
	json_t *noms = json_array();
	for (size_t i = 0; i < n; ++i) {
		json_t *base = json_array_get(existantes, i);
		json_t *nom = json_array_get(propositions, i);
		if (json_is_object(base)) {
			if (json_is_true(json_object_get(base, "linked")))
				nom = json_object_get(base, "mountpoint");
			else
				conflit = true;
		}
		if (!json_is_string(nom) || json_array_append(noms, nom)) {
			json_decref(noms);
			return;
		}
	}
	size_t connues;
	if (conflit && !attribuer(c, db, id, pipes, noms, true, false, false, &connues))
		json_object_set(demande, "suggested_mountpoints", noms);
	json_decref(noms);
}

/* GET /api/v1/pairing (opérateur) */
void mh_h_pairing_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	if (expire(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "base de données", 0);
		goto done;
	}
	json_t *v = mh_json_cell(c, mh_q(db, SQL_PAIRING_LIST, 0, nullptr, nullptr));
	if (!v)
		goto done;
	policy_t p;
	policy_load(db, &p);
	json_t *observations = mh_attente_liste(db);
	if (!observations) {
		policy_free(&p);
		json_decref(v);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "liste des observations indisponible", 0);
		goto done;
	}
	PGresult *demandes = mh_q(db, SQL_LIAISON_DEMANDES, 0, nullptr, nullptr);
	if (!mh_db_ok(demandes)) {
		PQclear(demandes);
		json_decref(v);
		json_decref(observations);
		policy_free(&p);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "demande indisponible", 0);
		goto done;
	}
	size_t i;
	json_t *demande;
	json_array_foreach(v, i, demande) {
		const char *ip = json_string_value(json_object_get(demande, "peer_ip"));
		if (ip) {
			char abr[MH_IP_TRONQUEE_MAX];
			mh_ip_tronquee(ip, strlen(ip), abr);
			json_object_set_new(demande, "peer_ip", json_string(abr));
		}
		const char *identifiant = json_string_value(json_object_get(demande, "id"));
		for (int k = 0; identifiant && k < PQntuples(demandes); ++k) {
			if (strcmp(identifiant, PQgetvalue(demandes, k, 0)))
				continue;
			json_object_set_new(demande, "wait", json_boolean(mh_db_bool(demandes, k, 1)));
			json_object_set_new(demande, "existing_bases", json_loads(PQgetvalue(demandes, k, 4), 0, nullptr));
			annoncer_noms(c, db, identifiant, demande);
			if (!PQgetisnull(demandes, k, 2)) {
				json_object_set_new(demande, "existing_mountpoint", jstr(demandes, k, 2));
				json_object_set_new(demande, "existing_base", jstr(demandes, k, 3));
			}
			break;
		}
	}
	PQclear(demandes);
	json_t *service = mh_json_cell(c, mh_q(db,
		/* near_pending : pas encore données par NEAR, position à contrôler (near.h). */
		"SELECT json_build_object('in_service',coalesce(json_agg(b.mountpoint ORDER BY b.mountpoint),'[]'::json),"
		"'near_pending',coalesce(json_agg(b.mountpoint ORDER BY b.mountpoint) FILTER (WHERE n.mountpoint IS NOT NULL),'[]'::json))"
		" FROM bases b LEFT JOIN base_near n ON n.mountpoint=b.mountpoint AND n.excluded AND n.reason IN " MH_NEAR_SQL_ATTENTES
		" JOIN (SELECT DISTINCT target FROM moderation_log WHERE action='base_service'"
		" AND at>now()-interval '1 day') a ON a.target=b.mountpoint WHERE b.state IN ('active','degraded')"
		" AND b.updated_at>now()-interval '1 day'", 0, nullptr, nullptr));
	if (!service) {
		policy_free(&p);
		json_decref(v);
		json_decref(observations);
		goto done;
	}
	char *adresse = c->app->cfg.tls_bind ? mh_station_base_url(&c->app->cfg) : nullptr;
	mh_resp_json(c, 200,
		     json_pack("{s:o, s:[s, s, s, s, s], s:b, s:s?, s:o, s:O, s:O, s:b}", "requests", v, "default_scopes", DEFAULT_SCOPES[0],
			       DEFAULT_SCOPES[1], DEFAULT_SCOPES[2], DEFAULT_SCOPES[3], DEFAULT_SCOPES[4], "auto_enabled",
			       p.enabled, "station_url", adresse, "observations", observations,
			       "in_service", json_object_get(service, "in_service"), "near_pending",
			       json_object_get(service, "near_pending"), "rover_access", mh_near_acces_rovers(&c->app->cfg)));
	json_decref(service);
	free(adresse);
	policy_free(&p);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* typed_code : blancs et tirets retirés, majuscules ASCII, O → 0, I/L → 1 ; alloué. */
static char *typed_code(const char *s, size_t n)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	const unsigned char *u = (const unsigned char *)s;
	for (size_t i = 0; i < n;) {
		size_t w = u[i] < 0x80 ? 1 : u[i] < 0xE0 ? 2 : u[i] < 0xF0 ? 3 : 4;
		if (w > n - i)
			w = n - i;
		uint32_t cp = u[i];
		if (w > 1) {
			cp = u[i] & (w == 2 ? 0x1F : w == 3 ? 0x0F : 0x07);
			for (size_t k = 1; k < w; k++)
				cp = (cp << 6) | (u[i + k] & 0x3F);
		}
		if (!mh_uni_space(cp) && cp != '-') {
			if (w == 1) {
				char ch = (char)(cp >= 'a' && cp <= 'z' ? cp - 'a' + 'A' : cp);
				ch = ch == 'O' ? '0' : (ch == 'I' || ch == 'L') ? '1' : ch;
				mh_buf_putc(&b, ch);
			} else {
				mh_buf_put(&b, s + i, w);
			}
		}
		i += w;
	}
	size_t l;
	char *o = mh_buf_failed(&b) ? nullptr : mh_buf_steal(&b, &l);
	mh_buf_free(&b);
	return o ? o : strdup("");
}

/* POST /api/v1/pairing/{id}/accept (opérateur, double authentification) */
void mh_h_pairing_accept(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { A_MP, A_MPS, A_SCOPES, A_CODE, A_CREATE, A_REPLACE, A_EXACT, NA };
	mh_field f[NA] = {{.name = "mountpoint", .type = MH_T_OPT_STR, .dflt = true},
			  {.name = "mountpoints", .type = MH_T_OPT_STRVEC, .dflt = true},
			  {.name = "scopes", .type = MH_T_OPT_STRVEC},
			  {.name = "code", .type = MH_T_OPT_STR},
			  {.name = "create", .type = MH_T_OPT_BOOL},
			  {.name = "replace_existing", .type = MH_T_OPT_BOOL},
			  {.name = "exact_mountpoints", .type = MH_T_OPT_BOOL}};
	json_t *scopes = nullptr, *pipes = nullptr, *names = nullptr, *pairs = nullptr, *links = nullptr;
	PGresult *row = nullptr;
	bool tx = false;
	char *t1 = nullptr, *t2 = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out0;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_body(c, "Accept", f, NA) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_step_up(c, db, &u) != 0)
		goto out;
	if (expire(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "base de données", 0);
		goto out;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	tx = true;
	if (mh_nul_500(c, id, idl))
		goto out;
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	if (mh_attente_place(db) < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "lecture des places indisponible", 0);
		goto out;
	}
	row = mh_qt(db, "SELECT state,expires_at,code,attente_longue FROM pairing_requests WHERE id=$1 FOR UPDATE",
		    1, v, nullptr, t);
	if (!mh_db_ok(row)) {
		mh_db_error(c, row);
		goto out;
	}
	if (PQntuples(row) != 1) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	PGresult *ll = mh_qt(db, SQL_PAIRING_ACCEPT_POS, 1, v, nullptr, t);
	if (!mh_db_ok(ll) || PQntuples(ll) != 1) {
		mh_db_error(c, ll);
		PQclear(ll);
		goto out;
	}
	bool has_pos = !is_null(ll, 0, 0) && !is_null(ll, 0, 1);
	double lat = has_pos ? strtod(PQgetvalue(ll, 0, 0), nullptr) : 0, lon = has_pos ? strtod(PQgetvalue(ll, 0, 1), nullptr) : 0;
	PQclear(ll);
	if (strcmp(PQgetvalue(row, 0, 0), "pending") != 0 || !after_now(PQgetvalue(row, 0, 1))) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "demande close, déjà acceptée ou expirée", 0);
		goto out;
	}
	bool creer = f[A_CREATE].present && f[A_CREATE].b;
	bool remplacer = f[A_REPLACE].present && f[A_REPLACE].b;
	if (f[A_CODE].present) {
		t1 = typed_code(f[A_CODE].s, f[A_CODE].len);
		t2 = is_null(row, 0, 2) ? nullptr : typed_code(PQgetvalue(row, 0, 2), (size_t)PQgetlength(row, 0, 2));
		if (!t2 || !t1 || !*t1 || strcmp(t1, t2) != 0) {
			mh_api_error(c, MH_E_CONFLICT, nullptr,
				     "le code saisi n'est pas celui de cette demande : le relire sur la page de la Station", 0);
			goto out;
		}
		if (!mh_db_bool(row, 0, 3))
			remplacer = true;
	}
	if (!creer && !remplacer) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "remplacement à confirmer", 0);
		goto out;
	}
	scopes = json_array();
	if (f[A_SCOPES].present)
		for (size_t i = 0; i < f[A_SCOPES].nsv; i++)
			json_array_append_new(scopes, json_stringn(f[A_SCOPES].sv[i], f[A_SCOPES].svl[i]));
	else
		for (size_t i = 0; i < 5; i++)
			json_array_append_new(scopes, json_string(DEFAULT_SCOPES[i]));
	PGresult *pr = mh_qt(db, SQL_PAIRING_ACCEPT_PIPES, 1, v, nullptr, t);
	if (!mh_db_ok(pr) || PQntuples(pr) != 1) {
		mh_db_error(c, pr);
		PQclear(pr);
		goto out;
	}
	pipes = pg_text_array_json(PQgetvalue(pr, 0, 0));
	PQclear(pr);
	names = json_array();
	if (f[A_MPS].present && f[A_MPS].nsv > 0) {
		for (size_t i = 0; i < f[A_MPS].nsv; i++) {
			size_t a, l;
			mh_trim_unicode(f[A_MPS].sv[i], f[A_MPS].svl[i], &a, &l);
			json_array_append_new(names, json_stringn(f[A_MPS].sv[i] + a, l));
		}
	} else if (f[A_MP].present) {
		size_t a, l;
		mh_trim_unicode(f[A_MP].s, f[A_MP].len, &a, &l);
		json_array_append_new(names, json_stringn(f[A_MP].s + a, l));
	} else {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint ou mountpoints : nom de la base attendu", 0);
		goto out;
	}
	size_t np = json_array_size(pipes) > 1 ? json_array_size(pipes) : 1;
	if (json_array_size(names) > np) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "plus de noms de base que de récepteurs dans la demande", 0);
		goto out;
	}
	/* Le nom a pu être pris depuis l'affichage de la carte. Ne pas accepter
	 * sous un autre nom que celui que l'opérateur vient de confirmer. */
	bool exact = f[A_EXACT].present && f[A_EXACT].b;
	json_t *attendus = exact ? json_copy(names) : nullptr;
	size_t connues;
	int attribution = attribuer(c, db, id, pipes, names, creer, remplacer, false, &connues);
	bool changement = exact && !memes_noms(names, attendus);
	json_decref(attendus);
	if (!attribution && changement) {
		mh_api_error(c, MH_E_CONFLICT, "mountpoints_changed",
			     "nom modifié, vérifiez les noms avant d'accepter", 0);
		goto out;
	}
	if (attribution) {
		mh_api_error(c, attribution == 400 ? MH_E_BAD_REQUEST : attribution == 409 ? MH_E_CONFLICT : MH_E_INTERNAL,
			     nullptr, attribution == 400 ? "nom de base invalide (lettres, chiffres, _ - . ; 100 car. max)"
						 : "nom indisponible pour la liaison", 0);
		goto out;
	}
	pairs = json_array();
	for (size_t i = 0; i < json_array_size(names); i++) {
		json_t *pp = json_array_get(pipes, i);
		json_array_append_new(pairs, json_pack("[O, O]", pp ? pp : json_null(), json_array_get(names, i)));
	}
	links = json_array();
	if (link_bases(c, db, pairs, creer, has_pos, lat, lon, scopes, u.id, links, remplacer, true) != 0) {
		tx = false;
		goto out;
	}
	bool created = false;
	size_t i;
	json_t *l;
	json_array_foreach(links, i, l)
	{
		if (json_is_true(json_object_get(l, "created")))
			created = true;
	}
	const char *mp = json_string_value(json_array_get(names, 0));
	json_t *l0 = json_array_get(links, 0);
	const char *token = json_string_value(json_object_get(l0, "token")), *tid = json_string_value(json_object_get(l0, "token_id"));
	mh_buf sa;
	mh_buf_init(&sa, 0);
	text_array(scopes, &sa);
	char *lj = dump(json_incref(links));
	char *uname = strndup(u.name, u.name_len);
	const char *v2[8] = {id, mp, token, tid, sa.data, uname, created ? "true" : "false", lj};
	static const unsigned t2_[8] = {MH_OID_TEXT,	   MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT,
					MH_OID_TEXT_ARRAY, MH_OID_TEXT, MH_OID_BOOL, MH_OID_JSONB};
	PGresult *up = mh_qt(db, SQL_PAIRING_ACCEPT_UPDATE, 8, v2, nullptr, t2_);
	free(lj);
	free(uname);
	mh_buf_free(&sa);
	if (!mh_db_ok(up)) {
		mh_db_error(c, up);
		PQclear(up);
		goto out;
	}
	bool one = !strcmp(PQcmdTuples(up), "1");
	PQclear(up);
	if (!one || !remise(db, id, created)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "demande expirée", 0);
		goto out;
	}
	tx = false;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	if (created || remplacer || connues) {
		char err[256];
		(void)mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	}
	char key[160];
	snprintf(key, sizeof key, "pairing:%.*s", (int)idl, id);
	(void)mh_alert_resolve(db, key);
	mh_resp_json(c, 200,
		     json_pack("{s:b, s:s, s:O, s:s, s:b}", "accepted", true, "mountpoint", mp, "mountpoints", names,
			       "token_id", tid ? tid : "", "created_base", created));
out:
	if (tx)
		mh_db_rollback(db);
	mh_user_free(&u);
out0:
	free(t1);
	free(t2);
	PQclear(row);
	json_decref(scopes);
	json_decref(pipes);
	json_decref(names);
	json_decref(pairs);
	json_decref(links);
	mh_fields_free(f, NA);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/pairing/{id}/refuse (opérateur), corps facultatif {"reason": "…"} */
void mh_h_pairing_refuse(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	char *reason = nullptr;
	json_t *bv = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	if (c->body_len) {
		mh_buf err;
		mh_buf_init(&err, 0);
		int rc = mh_serde_value(c->body, c->body_len, &bv, &err);
		mh_buf_free(&err);
		if (rc != 0) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "corps attendu : {\"reason\": \"…\"}", 0);
			goto done;
		}
		json_t *r = json_is_object(bv) ? json_object_get(bv, "reason") : nullptr;
		if (json_is_string(r))
			reason = clean_reason(json_string_value(r), json_string_length(r));
	}
	if (mh_nul_500(c, id, idl) || (reason && mh_nul_500(c, reason, strlen(reason) + 0)))
		goto done;
	char *uname = strndup(u.name, u.name_len);
	const char *v[3] = {id, uname, reason};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_PAIRING_REFUSE, 3, v, nullptr, t);
	free(uname);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool zero = !strcmp(PQcmdTuples(r), "0");
	PQclear(r);
	if (zero) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char key[160];
	snprintf(key, sizeof key, "pairing:%.*s", (int)idl, id);
	(void)mh_alert_resolve(db, key);
	mh_resp_json(c, 200, json_pack("{s:b, s:o}", "refused", true, "reason", reason ? json_string(reason) : json_null()));
done:
	mh_user_free(&u);
out:
	free(reason);
	json_decref(bv);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/pairing/{id}/cancel (opérateur) : annule une validation automatique */
void mh_h_pairing_auto_cancel(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "reason", .type = MH_T_OPT_STR}};
	char *reason = nullptr;
	PGresult *row = nullptr;
	bool tx = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out0;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto out;
	if (c->body_len) {
		mh_buf err;
		mh_buf_init(&err, 0);
		int rc = mh_serde_struct(c->body, c->body_len, "Cancel", f, 1, &err);
		mh_buf_free(&err);
		if (rc != 0) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "corps attendu : {\"reason\": \"…\"}", 0);
			goto out;
		}
	}
	reason = f[0].present ? clean_reason(f[0].s, f[0].len) : nullptr;
	if (!reason)
		reason = strdup("validation automatique annulée par l'administrateur");
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	tx = true;
	if (mh_nul_500(c, id, idl))
		goto out;
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	if (mh_attente_place(db) < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "verrou des liaisons indisponible", 0);
		goto out;
	}
	row = mh_qt(db, SQL_PAIRING_CANCEL_ROW, 1, v, nullptr, t);
	if (!mh_db_ok(row)) {
		mh_db_error(c, row);
		goto out;
	}
	if (PQntuples(row) != 1) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	const char *state = PQgetvalue(row, 0, 0);
	if (is_null(row, 0, 1) || strcmp(PQgetvalue(row, 0, 1), "auto") != 0 ||
	    (strcmp(state, "accepted") != 0 && strcmp(state, "done") != 0 && strcmp(state, "expired") != 0)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "seule une validation automatique encore en place s'annule ici", 0);
		goto out;
	}
	const char *tid = is_null(row, 0, 2) ? nullptr : PQgetvalue(row, 0, 2);
	const char *mp = is_null(row, 0, 3) ? nullptr : PQgetvalue(row, 0, 3);
	bool created = mh_db_bool(row, 0, 4);
	if (tid) {
		const char *vt[1] = {tid};
		if (mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_CANCEL_TOKEN, 1, vt, nullptr, t)) != 0) {
			tx = false;
			goto out;
		}
	}
	if (mh_tx_step(c, db, mh_q(db, SQL_LIAISON_RETIRER_CLES, 1, v, nullptr)) != 0 ||
	    mh_tx_step(c, db, mh_q(db, SQL_LIAISON_ARRETER_REPRISES, 1, v, nullptr)) != 0 ||
	    mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_CANCEL_LINK_TOKENS, 1, v, nullptr, t)) != 0 ||
	    mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_CANCEL_LINK_BASES SQL_BASE_SANS_STATION, 1, v, nullptr, t)) != 0) {
		tx = false;
		goto out;
	}
	if (created && mp) {
		const char *vm[1] = {mp};
		if (mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_CANCEL_BASE SQL_BASE_SANS_STATION, 1, vm, nullptr, t)) != 0) {
			tx = false;
			goto out;
		}
	}
	char *uname = strndup(u.name, u.name_len);
	const char *v2[3] = {id, reason, uname};
	static const unsigned t2[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	int st = mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_CANCEL_UPDATE, 3, v2, nullptr, t2));
	free(uname);
	if (st != 0) {
		tx = false;
		goto out;
	}
	char by[32];
	mh_i64s(u.id, by);
	char *det = dump(json_pack("{s:s%, s:o, s:s}", "id", id, idl, "token_id", tid ? json_string(tid) : json_null(),
				   "reason", reason));
	const char *v3[3] = {by, mp ? mp : "", det};
	static const unsigned t3[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	st = mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_CANCEL_LOG, 3, v3, nullptr, t3));
	free(det);
	if (st != 0) {
		tx = false;
		goto out;
	}
	tx = false;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	char err[256];
	(void)mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	char key[160];
	snprintf(key, sizeof key, "pairing-auto:%.*s", (int)idl, id);
	(void)mh_alert_resolve(db, key);
	mh_resp_json(c, 200, json_pack("{s:b, s:s}", "cancelled", true, "reason", reason));
out:
	if (tx)
		mh_db_rollback(db);
	mh_user_free(&u);
out0:
	free(reason);
	PQclear(row);
	mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/pairing/auto (opérateur) */
void mh_h_pairing_auto_get_policy(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	policy_t p;
	policy_load(db, &p);
	PGresult *r = mh_q(db, SQL_LIAISON_JOUR, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		policy_free(&p);
		goto done;
	}
	mh_resp_json(c, 200,
		     json_pack("{s:o, s:I, s:b}", "policy", policy_json(&p), "auto_today", (json_int_t)mh_db_i64(r, 0, 0),
			       "can_edit", u.role >= MH_ROLE_ADMIN));
	PQclear(r);
	policy_free(&p);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/pairing/auto (administrateur) */
void mh_h_pairing_auto_put_policy(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field zone[3] = {{.name = "lat", .type = MH_T_F64}, {.name = "lon", .type = MH_T_F64},
			    {.name = "radius_km", .type = MH_T_F64}};
	enum { N_CHAMPS = 5 + N_PLACES };
	mh_field f[N_CHAMPS] = {{.name = "enabled", .type = MH_T_BOOL, .dflt = true},
			 {.name = "max_per_day", .type = MH_T_I64, .dflt = true},
			 {.name = "max_per_ip_per_day", .type = MH_T_I64, .dflt = true},
			 {.name = "zone", .type = MH_T_OPT_STRUCT, .dflt = true, .sub = zone, .nsub = 3, .sub_name = "Zone"},
			 {.name = "exclusions", .type = MH_T_STRVEC, .dflt = true}};
	for (size_t i = 0; i < N_PLACES; i++)
		f[5 + i] = (mh_field){.name = PLACES[i].nom, .type = MH_T_I64, .dflt = true};
	policy_t p;
	policy_default(&p);
	char *vj = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "AutoPolicy", f, N_CHAMPS) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	/* Nombre de places : absent de la demande (page ou outil d'avant), il garde sa valeur. */
	policy_t actuel;
	policy_load(db, &actuel);
	for (size_t i = 0; i < N_PLACES; i++)
		*place_reglage(&p, i) = f[5 + i].present ? f[5 + i].i : *place_reglage(&actuel, i);
	policy_free(&actuel);
	if (f[0].present)
		p.enabled = f[0].b;
	if (f[1].present)
		p.max_per_day = f[1].i;
	if (f[2].present)
		p.max_per_ip_per_day = f[2].i;
	if (f[3].present) {
		p.has_zone = true;
		p.zlat = zone[0].d;
		p.zlon = zone[1].d;
		p.zr = zone[2].d;
	}
	json_t *ex = json_array();
	for (size_t i = 0; f[4].present && i < f[4].nsv; i++) {
		size_t a, l;
		mh_trim_unicode(f[4].sv[i], f[4].svl[i], &a, &l);
		if (l)
			json_array_append_new(ex, json_stringn(f[4].sv[i] + a, l));
	}
	json_decref(p.exclusions);
	p.exclusions = ex;
	const char *bad = nullptr;
	for (size_t i = N_PLACES; i-- > 0;)
		if (*place_reglage(&p, i) < PLACES[i].min || *place_reglage(&p, i) > PLACES[i].max)
			bad = PLACES[i].refus;
	if (p.max_per_day < 1 || p.max_per_day > MAX_JOUR)
		bad = "plafond du jour : de 1 à 500 bases";
	else if (p.max_per_ip_per_day < 1 || p.max_per_ip_per_day > MAX_JOUR_ADRESSE)
		bad = "plafond par adresse : de 1 à 10 bases";
	else if (bad)
		;
	else if (p.has_zone && !(p.zlat >= -90.0 && p.zlat <= 90.0 && p.zlon >= -180.0 && p.zlon <= 180.0 &&
				 p.zr >= 1.0 && p.zr <= 5000.0))
		bad = "zone : latitude, longitude en degrés, rayon de 1 à 5 000 km";
	else {
		size_t i;
		json_t *e;
		bool over = json_array_size(p.exclusions) > 100;
		json_array_foreach(p.exclusions, i, e)
		{
			if (mh_utf8_chars(json_string_value(e), json_string_length(e)) > 100)
				over = true;
		}
		if (over)
			bad = "exclusions : 100 règles de 100 caractères au plus";
	}
	if (bad) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, bad, 0);
		goto done;
	}
	vj = dump(policy_garde(&p));
	if (!vj) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	char by[32];
	mh_i64s(u.id, by);
	const char *v1[2] = {"pairing:auto", vj};
	static const unsigned t1[2] = {MH_OID_TEXT, MH_OID_JSONB};
	const char *v2[2] = {by, vj};
	static const unsigned t2[2] = {MH_OID_INT8, MH_OID_JSONB};
	if (mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_POLICY_SAVE, 2, v1, nullptr, t1)) != 0 ||
	    mh_tx_step(c, db, mh_qt(db, SQL_PAIRING_POLICY_LOG, 2, v2, nullptr, t2)) != 0)
		goto done;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:o}", "policy", policy_json(&p)));
done:
	mh_user_free(&u);
out:
	free(vj);
	policy_free(&p);
	mh_fields_free(zone, 3);
	mh_fields_free(f, N_CHAMPS);
	mh_db_release(c->app->db, db);
}
