/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement, milieu et type deviné des rovers, PROPRE AU HUB C (voir rover_type.h ;
 * ROUTES_C_SEUL de tools/routes_rust.py). Écrans : Rovers, Carte des rovers, Modération.
 *
 *   GET /api/v1/rovers/motion            personnel : rovers en cours, vitesse, cap, altitude, milieu, type
 *   GET /api/v1/rovers/motion/settings   personnel : réglage « Deviner le type des rovers »
 *   PUT /api/v1/rovers/motion/settings   administrateur : {enabled}
 *   GET /api/v1/rovers/kinds/rules       personnel : règles du type deviné (en vigueur et par défaut)
 *   PUT /api/v1/rovers/kinds/rules       administrateur : {rules: [...]}
 *   GET /api/v1/rovers/export.csv        opérateur : sessions des rovers en CSV (position à 0,1°) ;
 *                                        réglage allumé seulement (éteint : 409)
 *   GET /api/v1/rovers/agl/settings      personnel : réglage « Hauteur au-dessus du sol (carte SRTM) »
 *   PUT /api/v1/rovers/agl/settings      administrateur : {enabled}
 *
 * Hauteur au-dessus du sol (`agl_m`) : altitude GGA du rover moins l'altitude du sol, d'après le
 * relief choisi dans le réglage de l'altimétrie (IGN, Copernicus GLO-30/GLO-90 ou tuiles SRTM du
 * dossier MH_SRTM_DIR ; relief.h), chacun dans sa référence d'altitude (altimetrie.h, alti_hub.h).
 * La GGA est une altitude au-dessus du niveau moyen de la mer selon la norme NMEA 0183, sur le
 * géoïde du récepteur. Réglage à part, ÉTEINT PAR DÉFAUT, qui ne vaut que si le mouvement est
 * allumé ; sans valeur sûre, `agl_m` est nul et `agl_reason` dit pourquoi.
 *
 * Réglage ÉTEINT PAR DÉFAUT. Rien n'est gardé par ces routes (tout est calculé à la lecture) :
 * l'éteindre n'a donc rien à effacer. Allumer, éteindre et changer les règles sont journalisés
 * (journal du hub, sans compte ; journal de modération, avec le compte). Le hub Rust ne connaît
 * pas ces routes (404, ou 400 pour /rovers/motion et /rovers/export.csv, pris pour /rovers/{id}).
 */
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "alti_hub.h"
#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "rover_type.h"
#include "rover_donnees.h"
#include "routes_bases_regles.h"
#include "routes.h"
#include "sql_rust.h"
#include "srtm.h"
#include "statics_carte.h"

#include "mh_common.h"

#define CLE_REGLAGE "rovers:mouvement"
#define CLE_REGLES "rovers:types:regles"
#define CLE_AGL "rovers:agl"

/* Cap : deux derniers points GGA de la session (un par minute) écartés de 180 s au plus, le plus
 * récent vieux de 180 s au plus, à 5 m l'un de l'autre au moins. */
enum { CAP_ECART_MAX_S = 180, CAP_AGE_MAX_S = 180, EXPORT_MAX = 20000 };
#define CAP_DIST_MIN_M 5.0

/* ------------------------------------------------------------------ réglages en base */

/* 1 : allumé ; 0 : éteint ; -1 : absent (éteint) ; -2 : base en échec ; -3 : illisible (éteint). */
static int reglage_de(mh_db *db, const char *cle)
{
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			json_error_t e;
			json_t *d = json_loads(PQgetvalue(r, 0, 0), 0, &e);
			const json_t *en = json_is_object(d) ? json_object_get(d, "enabled") : nullptr;
			out = json_is_boolean(en) ? (json_is_true(en) ? 1 : 0) : -3;
			json_decref(d);
		}
	}
	PQclear(r);
	return out;
}

static int reglage(mh_db *db)
{
	return reglage_de(db, CLE_REGLAGE);
}

/* Règles en vigueur. « reglage », « defaut » (absentes), « illisible » (défaut appliqué) ; nul : base en
 * échec. */
static const char *regles(mh_db *db, mh_type_regles *out)
{
	const char *v[1] = {CLE_REGLES};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	const char *origine = nullptr;
	char err[200];
	if (mh_db_ok(r)) {
		origine = "defaut";
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			const char *s = PQgetvalue(r, 0, 0);
			origine = mh_type_regles_lire(s, strlen(s), out, err, sizeof err) == 0 ? "reglage" : "illisible";
		}
	}
	PQclear(r);
	if (origine && strcmp(origine, "reglage") &&
	    mh_type_regles_lire(MH_TYPE_REGLES_DEFAUT, strlen(MH_TYPE_REGLES_DEFAUT), out, err, sizeof err) != 0)
		origine = nullptr; /* impossible : les règles par défaut sont vérifiées par l'essai */
	return origine;
}

bool mh_rd_regles(mh_db *db, mh_type_regles *out)
{
	return regles(db, out) != nullptr;
}

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *target, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, target, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

static mh_db *entree(mh_ctx *c, mh_user *u, mh_role min)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = min == MH_ROLE_VIEWER ? mh_staff(c, u) : mh_require(c, u, min);
	if (!ok) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* ------------------------------------------------------------------ fonds de carte (cache) */

/* Lus à la première demande depuis les fichiers geo/ déjà chargés et vérifiés par statics_carte.c
 * (contenu fixé pour la vie du programme), puis gardés. Un verrou : le calcul du milieu est court. */
static pthread_mutex_t geo_mu = PTHREAD_MUTEX_INITIALIZER;
static bool geo_monde_lu;
static mh_couche geo_monde;
static bool geo_monde_ok;
enum { GEO_PAYS_MAX = 400 };
static struct {
	char id[16];
	bool ok;
	mh_couche c;
} geo_pays[GEO_PAYS_MAX];
static size_t geo_npays;

static bool lire_couche(const char *nom, mh_couche *c)
{
	const mh_carte_file *f = mh_carte_find(MH_CARTE_GEO, nom, strlen(nom));
	return f && mh_couche_lire(f->data, f->len, c) == 0;
}

/* Appelée verrou tenu (depuis mh_milieu_sol). */
static const mh_couche *pays_fn(const char *id, void *arg)
{
	(void)arg;
	size_t n = strlen(id);
	if (n == 0 || n >= sizeof geo_pays[0].id || strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != n)
		return nullptr;
	for (size_t i = 0; i < geo_npays; i++)
		if (!strcmp(geo_pays[i].id, id))
			return geo_pays[i].ok ? &geo_pays[i].c : nullptr;
	if (geo_npays == GEO_PAYS_MAX)
		return nullptr;
	char nom[48];
	snprintf(nom, sizeof nom, "pays/%s.json", id);
	size_t k = geo_npays++;
	memcpy(geo_pays[k].id, id, n + 1);
	geo_pays[k].ok = lire_couche(nom, &geo_pays[k].c);
	return geo_pays[k].ok ? &geo_pays[k].c : nullptr;
}

/* Milieu au sol (terre, mer, inconnu) ; verrou pris ici. */
static mh_milieu milieu_sol(double lat, double lon, double *marge, const char **source)
{
	pthread_mutex_lock(&geo_mu);
	if (!geo_monde_lu) {
		geo_monde_lu = true;
		geo_monde_ok = lire_couche("monde.json", &geo_monde);
	}
	mh_milieu m = mh_milieu_sol(geo_monde_ok ? &geo_monde : nullptr, pays_fn, nullptr, lat, lon, marge, source);
	pthread_mutex_unlock(&geo_mu);
	return m;
}

/* Milieu au sol d'un point, pour la règle « mer » des bases (routes_bases_regles.h). */
bool mh_point_en_mer(double lat, double lon)
{
	double marge;
	const char *source;
	return milieu_sol(lat, lon, &marge, &source) == MH_MILIEU_MER;
}

/* Milieu au sol d'un point, pour la carte de couverture VBS (vbs_couverture.h) : 1 en mer, 0 terre
 * ou côte incertaine, -1 sans fond de carte. `arg` inutilisé. */
int mh_point_mer_ou_sans_fond(double lat, double lon, void *arg)
{
	(void)arg;
	double marge;
	const char *source;
	mh_milieu m = milieu_sol(lat, lon, &marge, &source);
	if (m == MH_MILIEU_INCONNU && !strcmp(source, "aucune"))
		return -1;
	return m == MH_MILIEU_MER ? 1 : 0;
}

/* ------------------------------------------------------------------ hauteur au-dessus du sol */

/* ------------------------------------------------------------------ calcul d'un rover */

typedef struct {
	bool has_v, has_alt, has_cap, has_q, has_pos;
	double v_kmh, alt, cap, marge;
	int q;
	mh_milieu milieu;
	const char *source;
	double lat, lon;
	int regle;
} mh_rmv_calc;

static bool reel(const PGresult *r, int i, int col, double *x)
{
	if (PQgetisnull(r, i, col))
		return false;
	char *fin;
	*x = strtod(PQgetvalue(r, i, col), &fin);
	return *fin == '\0' && isfinite(*x);
}

/* Arrondi à `dec` décimales (0 ou 1), au plus proche : 35,27 → 35,3 (et non 35,300000000000004). */
static double arrondi(double x, int dec)
{
	return dec ? round(x * 10.0) / 10.0 : round(x);
}

/* Colonnes de SQL_RMV_LIVE. */
enum { C_ID, C_SERVED, C_LAT, C_LON, C_CLASS, C_DOM, C_Q, C_V, C_ALT, C_LAT2, C_LON2, C_LAT1, C_LON1, C_DT, C_AGE };

#define SQL_RMV_LIVE                                                                                              \
	"SELECT s.id, COALESCE(s.virtual_mountpoint, s.mountpoint), s.lat, s.lon, r.class, r.dominant_class,"     \
	" r.last_quality, r.speed_ms, r.last_alt, g.p[1], g.p[2], g.p[3], g.p[4], g.dt, g.age"                    \
	" FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id"                                       \
	" LEFT JOIN LATERAL (SELECT ARRAY[(array_agg(p.lat ORDER BY p.at DESC))[1],"                              \
	" (array_agg(p.lon ORDER BY p.at DESC))[1], (array_agg(p.lat ORDER BY p.at DESC))[2],"                    \
	" (array_agg(p.lon ORDER BY p.at DESC))[2]] AS p,"                                                         \
	" CASE WHEN count(*) = 2 THEN extract(epoch FROM max(p.at) - min(p.at))::float8 END AS dt,"               \
	" extract(epoch FROM now() - max(p.at))::float8 AS age"                                                   \
	" FROM (SELECT lat, lon, at FROM gga_points WHERE session_id = s.id ORDER BY at DESC LIMIT 2) p) g ON true" \
	" WHERE s.ended_at IS NULL AND s.kind = 'client' ORDER BY s.started_at DESC, s.id DESC LIMIT 5000"

static void calculer(const PGresult *r, int i, const mh_type_regles *rg, mh_rmv_calc *o)
{
	memset(o, 0, sizeof *o);
	o->marge = INFINITY;
	o->source = "aucune";
	double v, lat, lon, la1, lo1, la2, lo2, dt, age, q;
	if (reel(r, i, C_V, &v) && v >= 0.0) {
		o->has_v = true;
		o->v_kmh = v * 3.6;
	}
	o->has_alt = reel(r, i, C_ALT, &o->alt);
	if (reel(r, i, C_Q, &q) && q >= 0.0 && q <= 9.0) {
		o->has_q = true;
		o->q = (int)q;
	}
	if (reel(r, i, C_LAT2, &la2) && reel(r, i, C_LON2, &lo2) && reel(r, i, C_LAT1, &la1) && reel(r, i, C_LON1, &lo1) &&
	    reel(r, i, C_DT, &dt) && reel(r, i, C_AGE, &age) && dt > 0.0 && dt <= (double)CAP_ECART_MAX_S && age <= (double)CAP_AGE_MAX_S) {
		double k = cos(la1 * 3.14159265358979323846 / 180.0);
		double dx = (lo2 - lo1) * k, dy = la2 - la1;
		double d_m = sqrt(dx * dx + dy * dy) * 111194.93;
		if (d_m >= CAP_DIST_MIN_M) {
			o->has_cap = true;
			o->cap = mh_cap_deg(la1, lo1, la2, lo2);
		}
	}
	int classe = PQgetisnull(r, i, C_CLASS) ? -1 : mh_type_classe(PQgetvalue(r, i, C_CLASS));
	int dom = PQgetisnull(r, i, C_DOM) ? -1 : mh_type_classe(PQgetvalue(r, i, C_DOM));
	o->milieu = MH_MILIEU_INCONNU;
	if (classe == mh_type_classe("drone")) {
		o->milieu = MH_MILIEU_AIR;
		o->source = "classe";
	} else if (reel(r, i, C_LAT, &lat) && reel(r, i, C_LON, &lon)) {
		o->has_pos = true;
		o->lat = lat;
		o->lon = lon;
		o->milieu = milieu_sol(lat, lon, &o->marge, &o->source);
	}
	mh_type_entree e = {.classe = classe, .dominante = dom, .has_q = o->has_q, .qualite = o->q, .has_v = o->has_v,
			    .v_kmh = o->v_kmh, .milieu = o->milieu};
	o->regle = mh_type_deviner(rg, &e);
}

/* Mer sous le point (geo/mers.json, Natural Earth, domaine public), en mer seulement ; nul sans
 * fond embarqué. */
static bool geo_mers_lu, geo_mers_ok;
static mh_rd_mers geo_mers;

static json_t *mer(const mh_rmv_calc *o)
{
	if (!o->has_pos || o->milieu != MH_MILIEU_MER)
		return json_null();
	pthread_mutex_lock(&geo_mu);
	if (!geo_mers_lu) {
		geo_mers_lu = true;
		const mh_carte_file *f = mh_carte_find(MH_CARTE_GEO, "mers.json", strlen("mers.json"));
		geo_mers_ok = f && mh_rd_mers_lire(f->data, f->len, &geo_mers) == 0;
	}
	int k = geo_mers_ok ? mh_rd_mer(&geo_mers, o->lat, o->lon) : -1;
	json_t *x = k >= 0 ? json_pack("{s:s, s:s}", "name", geo_mers.nom[k], "name_en", geo_mers.en[k]) : json_null();
	pthread_mutex_unlock(&geo_mu);
	return x ? x : json_null();
}

typedef struct {
	bool has;
	double agl, sol;
	const char *raison; /* nul si has */
	/* Relief et calcul (altimetrie.h) : source, système d'altitude, ondulation qui a servi. */
	bool a_source, a_n_sol;
	mh_rel_source source;
	mh_alt_datum datum;
	double n_sol;
	const char *base, *note;
	int manque; /* grille du géoïde qui manque, ou -1 */
} mh_rmv_agl;

/* Hauteur du rover `i` de SQL_RMV_LIVE au-dessus du sol (relief et géoïde : alti_hub.h, réglages
 * `ra`). Le milieu décide de la mer : en mer, le fond (valeurs négatives des tuiles Terrain Tiles)
 * compte pour la surface ; près d'une côte incertaine (milieu inconnu), un sol sous le niveau de la
 * mer ne donne pas de chiffre. Un drone (milieu « air ») prend le milieu du sol sous lui. La
 * séparation du géoïde (champ 11 de la GGA) n'est pas transmise par le caster : le calcul suit le
 * réglage « géoïde des récepteurs » et le dit (`agl_note` = « separation_absente »). */
static void hauteur(mh_ctx *c, const mh_alt_reglages *ra, const PGresult *r, int i, const mh_rmv_calc *o,
		    mh_rmv_agl *a)
{
	*a = (mh_rmv_agl){.raison = "pas_d_altitude", .manque = -1};
	double lat, lon;
	if (!o->has_alt)
		return;
	if (!reel(r, i, C_LAT, &lat) || !reel(r, i, C_LON, &lon)) {
		a->raison = "pas_de_position";
		return;
	}
	mh_milieu m = o->milieu;
	if (m == MH_MILIEU_AIR) {
		double marge;
		const char *src;
		m = milieu_sol(lat, lon, &marge, &src);
	}
	mh_alti_agl x;
	mh_alti_agl_calc(c->app, ra, lat, lon, m == MH_MILIEU_MER, o->alt, false, 0.0, &x);
	a->manque = x.manque;
	if (x.base) {
		a->a_source = true;
		a->source = x.source;
		a->datum = x.datum;
		a->base = x.base;
		a->note = x.note;
	}
	if (!x.ok) {
		a->raison = x.raison;
		return;
	}
	if (x.negatif && m != MH_MILIEU_MER && m != MH_MILIEU_TERRE) {
		a->raison = "cote_incertaine";
		return;
	}
	a->has = true;
	a->sol = x.sol;
	a->agl = x.agl;
	a->a_n_sol = x.a_n_sol;
	a->n_sol = x.n_sol;
	a->raison = nullptr;
}

/* Champs du calcul de la hauteur ajoutés à l'objet d'un rover. */
static bool champs_agl(json_t *x, const mh_rmv_agl *a)
{
	return json_object_set_new(x, "agl_source", a->a_source ? json_string(mh_rel_infos[a->source].id) : json_null()) == 0 &&
	       json_object_set_new(x, "agl_ground_datum",
				   a->a_source ? json_string(mh_alt_datum_str(a->datum)) : json_null()) == 0 &&
	       json_object_set_new(x, "agl_ground_geoid_m",
				   a->has && a->a_n_sol ? json_real(round(a->n_sol * 1000.0) / 1000.0) : json_null()) == 0 &&
	       json_object_set_new(x, "agl_basis", a->base ? json_string(a->base) : json_null()) == 0 &&
	       json_object_set_new(x, "agl_note", a->note ? json_string(a->note) : json_null()) == 0 &&
	       json_object_set_new(x, "agl_missing_grid",
				   a->manque >= 0 ? json_string(mh_gd_modeles[a->manque].id) : json_null()) == 0;
}

/* ------------------------------------------------------------------ GET /rovers/motion */

void mh_h_c_seul_rovers_mouvement(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_VIEWER);
	if (!db)
		return;
	int m = reglage(db);
	mh_type_regles rg;
	const char *origine = m == 1 ? regles(db, &rg) : "defaut";
	if (m == -2 || !origine) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	/* Hauteur au-dessus du sol : réglage à part, lu seulement si le mouvement est allumé. */
	int ma = m == 1 ? reglage_de(db, CLE_AGL) : 0;
	if (ma == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_alt_reglages ra;
	if (ma == 1 && mh_alti_reglages(db, &ra) == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_t *liste = json_array();
	if (m == 1 && liste) {
		/* Allumé seulement : éteint, la base n'est même pas lue. */
		PGresult *r = mh_q(db, SQL_RMV_LIVE, 0, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			PQclear(r);
			json_decref(liste);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		for (int i = 0; liste && i < PQntuples(r); i++) {
			mh_rmv_calc o;
			calculer(r, i, &rg, &o);
			mh_rmv_agl a = {.raison = "eteint", .manque = -1};
			if (ma == 1)
				hauteur(c, &ra, r, i, &o, &a);
			int k = o.regle;
			const mh_type_regle *g = k >= 0 ? &rg.r[k] : nullptr;
			json_t *x = json_pack(
			    "{s:I, s:s, s:o, s:o, s:o, s:o, s:o, s:o, s:s, s:s, s:o, s:s, s:s, s:o, s:o}", "session_id",
			    (json_int_t)strtoll(PQgetvalue(r, i, C_ID), nullptr, 10), "served", PQgetvalue(r, i, C_SERVED),
			    "speed_kmh", o.has_v ? json_real(arrondi(o.v_kmh, 1)) : json_null(), "heading_deg",
			    o.has_cap ? json_real(arrondi(o.cap, 0)) : json_null(), "alt_m",
			    o.has_alt ? json_real(arrondi(o.alt, 1)) : json_null(), "agl_m",
			    a.has ? json_real(arrondi(a.agl, 1)) : json_null(), "agl_ground_m",
			    a.has ? json_real(arrondi(a.sol, 1)) : json_null(), "agl_reason",
			    a.raison ? json_string(a.raison) : json_null(), "medium",
			    mh_milieu_str(o.milieu), "medium_source", o.source, "medium_margin_km",
			    isfinite(o.marge) ? json_real(o.marge) : json_null(), "kind", g ? g->kind : "inconnu",
			    "kind_label", g ? g->label : "Inconnu", "kind_rule",
			    g ? json_integer((json_int_t)o.regle + 1) : json_null(), "sea", mer(&o));
			if (x && !champs_agl(x, &a)) {
				json_decref(x);
				x = nullptr;
			}
			if (!x || json_array_append_new(liste, x) != 0) {
				json_decref(liste);
				liste = nullptr;
			}
		}
		PQclear(r);
	}
	json_t *doc = liste ? json_pack("{s:b, s:b, s:s, s:b, s:b, s:o}", "enabled", m == 1, "default_enabled", 0,
					"rules_origin", origine, "geo", mh_carte_count(MH_CARTE_GEO) > 0, "agl_enabled",
					m == 1 && ma == 1, "rovers", liste)
			    : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ réglage */

static void repondre_reglage(mh_ctx *c, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:i}", "enabled", m == 1, "origin", m >= 0 ? "reglage" : "defaut",
				"default_enabled", 0, "setting_unreadable", m == -3, "kept_days", 0);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/rovers/motion/settings */
void mh_h_c_seul_rovers_mouvement_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_VIEWER);
	if (!db)
		return;
	repondre_reglage(c, reglage(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rovers/motion/settings : {enabled}. Rien n'est gardé : éteindre n'efface rien. */
void mh_h_c_seul_rovers_mouvement_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_ADMIN);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "RoversMotionSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = reglage(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {CLE_REGLAGE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? "rovers_mouvement_on" : "rovers_mouvement_off", CLE_REGLAGE,
			     on ? "{\"enabled\": true}" : "{\"enabled\": false}");
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	mh_info("mouvement et type des rovers : réglage %s dans le back-office", on ? "allumé" : "éteint");
	repondre_reglage(c, reglage(db));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ réglage de la hauteur (SRTM) */

#define SRTM_SOURCE                                                                                         \
	"Tuiles SRTM (NASA/USGS, domaine public) ou tuiles « skadi » du jeu public Terrain Tiles d'AWS (SRTM," \
	" et EU-DEM en Europe), installées par l'administrateur ; altitudes au-dessus du géoïde EGM96"
#define SRTM_CREDIT                                                                                         \
	"SRTM data courtesy of the U.S. Geological Survey ; Europe : produced using Copernicus data and"     \
	" information funded by the European Union - EU-DEM layers ; Terrain Tiles : Mapzen, AWS Open Data"

static void repondre_agl(mh_ctx *c, const mh_user *u, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	const char *dir = c->app->cfg.srtm_dir;
	long n = dir ? mh_srtm_compter(dir) : -1;
	/* Le chemin du dossier n'est montré qu'aux administrateurs. */
	bool admin = u->role >= MH_ROLE_ADMIN;
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:i, s:b, s:o, s:o, s:s, s:s, s:i}", "enabled", m == 1, "origin",
				m >= 0 ? "reglage" : "defaut", "default_enabled", 0, "setting_unreadable", m == -3,
				"kept_days", 0, "dir_configured", dir != nullptr, "dir",
				dir && admin ? json_string(dir) : json_null(), "tiles",
				n >= 0 ? json_integer((json_int_t)n) : json_null(), "source", SRTM_SOURCE, "credit",
				SRTM_CREDIT, "cache_tiles_max", MH_SRTM_CACHE);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/rovers/agl/settings */
void mh_h_c_seul_rovers_agl_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_VIEWER);
	if (!db)
		return;
	repondre_agl(c, &u, reglage_de(db, CLE_AGL));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rovers/agl/settings : {enabled}. Rien n'est gardé ; éteindre ferme les tuiles ouvertes. */
void mh_h_c_seul_rovers_agl_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_ADMIN);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "RoversAglSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = reglage_de(db, CLE_AGL);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {CLE_AGL, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? "rovers_agl_on" : "rovers_agl_off", CLE_AGL,
			     on ? "{\"enabled\": true}" : "{\"enabled\": false}");
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (!on)
		mh_alti_vider();
	mh_info("hauteur des rovers au-dessus du sol (SRTM) : réglage %s dans le back-office%s", on ? "allumé" : "éteint",
		on && !c->app->cfg.srtm_dir ? " (MH_SRTM_DIR absent : aucune tuile)" : "");
	repondre_agl(c, &u, reglage_de(db, CLE_AGL));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ règles */

static json_t *regles_json(const mh_type_regles *rg)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	json_t *j = nullptr;
	if (mh_type_regles_json(rg, &b) == 0) {
		json_error_t e;
		j = json_loadb(b.data, b.len, 0, &e);
	}
	mh_buf_free(&b);
	json_t *rs = json_is_object(j) ? json_incref(json_object_get(j, "rules")) : nullptr;
	json_decref(j);
	return rs;
}

static void repondre_regles(mh_ctx *c, mh_db *db)
{
	mh_type_regles rg, def;
	char err[200];
	const char *origine = regles(db, &rg);
	if (!origine || mh_type_regles_lire(MH_TYPE_REGLES_DEFAUT, strlen(MH_TYPE_REGLES_DEFAUT), &def, err, sizeof err)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *a = regles_json(&rg), *d = regles_json(&def);
	json_t *doc = a && d ? json_pack("{s:s, s:o, s:o, s:i}", "origin", origine, "rules", a, "default_rules", d,
					 "max_rules", MH_TYPE_REGLES_MAX)
			     : nullptr;
	if (!doc) {
		if (!a || !d) {
			json_decref(a);
			json_decref(d);
		}
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	mh_resp_json(c, 200, doc);
}

/* GET /api/v1/rovers/kinds/rules */
void mh_h_c_seul_rovers_types_regles_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_VIEWER);
	if (!db)
		return;
	repondre_regles(c, db);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rovers/kinds/rules : {rules: [...]} → 200 et le document de GET ; 400 et la raison. */
void mh_h_c_seul_rovers_types_regles_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_ADMIN);
	if (!db)
		return;
	json_t *body = nullptr;
	char *txt = nullptr;
	if (mh_body_value(c, &body) != 0)
		goto out;
	mh_type_regles rg;
	char err[256];
	txt = json_dumps(body, JSON_COMPACT | JSON_PRESERVE_ORDER);
	if (!txt) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (mh_type_regles_lire(txt, strlen(txt), &rg, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err, 0);
		goto out;
	}
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_type_regles_json(&rg, &b) != 0 || mh_db_begin(db) != 0) {
		mh_buf_free(&b);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	const char *v[2] = {CLE_REGLES, b.data};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db,
			    "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())"
			    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			    2, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	char det[64];
	snprintf(det, sizeof det, "{\"rules\": %zu}", rg.n);
	ok = ok && journal(db, &u, "rovers_types_regles", CLE_REGLES, det);
	mh_buf_free(&b);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("type des rovers : %zu règle(s) enregistrée(s) dans le back-office", rg.n);
	repondre_regles(c, db);
out:
	free(txt);
	json_decref(body);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ GET /rovers/export.csv */

/* Sessions des rovers commencées depuis `days` jours (1 à la durée de conservation, 7 par défaut),
 * sans adresse IP ni logiciel ; position arrondie à 0,1°. Réglage allumé seulement (éteint : 409) ;
 * colonnes du mouvement remplies pour les sessions en cours. */
#define SQL_RMV_EXPORT                                                                                            \
	"SELECT s.id, to_char(s.started_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"                 \
	" to_char(s.ended_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), s.mountpoint,"                 \
	" COALESCE(s.virtual_mountpoint, s.mountpoint),"                                                           \
	" extract(epoch FROM COALESCE(s.ended_at, now()) - s.started_at)::bigint,"                                \
	" round(s.lat::numeric, 1)::float8, round(s.lon::numeric, 1)::float8, round(s.distance_km::numeric, 1),"    \
	" r.class, r.dominant_class, r.last_quality,"                                                              \
	" CASE WHEN (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s) > 0 THEN"                   \
	" round((100 * r.time_fix_s / (r.time_fix_s + r.time_float_s + r.time_dgnss_s + r.time_single_s))::numeric, 1)" \
	" END, s.ended_at IS NULL"                                                                                 \
	" FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id"                                       \
	" WHERE s.kind = 'client' AND s.started_at >= now() - make_interval(days => $1)"                          \
	" ORDER BY s.started_at DESC, s.id DESC LIMIT $2"

enum { E_ID, E_DEBUT, E_FIN, E_DEMANDE, E_SERVI, E_DUREE, E_LAT, E_LON, E_DIST, E_CLASS, E_DOM, E_Q, E_FIX, E_ENCOURS, E_N };

/* Nombres et dates écrits par PostgreSQL tels quels ; textes (points de montage, classes) protégés. */
static void champ(mh_buf *b, const PGresult *r, int i, int col)
{
	if (PQgetisnull(r, i, col))
		return;
	bool texte = col == E_DEMANDE || col == E_SERVI || col == E_CLASS || col == E_DOM;
	if (texte)
		mh_csv_champ(PQgetvalue(r, i, col), (size_t)PQgetlength(r, i, col), b);
	else
		mh_buf_put(b, PQgetvalue(r, i, col), (size_t)PQgetlength(r, i, col));
}

typedef struct {
	int64_t id;
	int ligne;
} mh_rmv_idx;

static int cmp_idx(const void *a, const void *b)
{
	int64_t x = ((const mh_rmv_idx *)a)->id, y = ((const mh_rmv_idx *)b)->id;
	return (x > y) - (x < y);
}

void mh_h_c_seul_rovers_export_csv(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_OPERATOR);
	if (!db)
		return;
	mh_buf csv;
	mh_buf_init(&csv, 0);
	PGresult *r = nullptr, *live = nullptr;
	mh_rmv_idx *idx = nullptr;
	size_t nidx = 0;
	mh_qfield q[1] = {{.name = "days", .type = MH_Q_I64}};
	if (mh_query(c, q, 1) != 0)
		goto out;
	mh_conservation cons;
	int32_t reg;
	bool ill;
	char err[256];
	int m = reglage(db);
	mh_type_regles rg;
	const char *origine = m == 1 ? regles(db, &rg) : "defaut";
	if (m == -2 || !origine ||
	    mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reg, &ill, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	/* Nouvelle sortie de données liées à une personne : derrière le réglage, éteint par défaut
	 * (règle du propriétaire : toute nouveauté est éteinte par défaut). Absent ou illisible = éteint. */
	if (m != 1) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "export des sessions des rovers éteint : à allumer dans Système › Serveur › Conservation"
			     " (« Deviner le type des rovers », administrateur)",
			     0);
		goto out;
	}
	int64_t jours = q[0].present ? q[0].i : 7;
	if (jours < 1 || jours > cons.plafond) {
		char msg[96];
		snprintf(msg, sizeof msg, "days : de 1 à %d", (int)cons.plafond);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, msg, 0);
		goto out;
	}
	char js[32], ls[32];
	mh_i64s(jours, js);
	mh_i64s(EXPORT_MAX, ls);
	const char *v[2] = {js, ls};
	static const unsigned t[2] = {MH_OID_INT4, MH_OID_INT8};
	r = mh_qt(db, SQL_RMV_EXPORT, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (m == 1) {
		live = mh_q(db, SQL_RMV_LIVE, 0, nullptr, nullptr);
		if (!mh_db_ok(live)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
	}
	if (live) {
		nidx = (size_t)PQntuples(live);
		idx = calloc(nidx + 1, sizeof *idx);
		if (!idx) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto out;
		}
		for (size_t l = 0; l < nidx; l++)
			idx[l] = (mh_rmv_idx){strtoll(PQgetvalue(live, (int)l, C_ID), nullptr, 10), (int)l};
		qsort(idx, nidx, sizeof *idx, cmp_idx);
	}
	mh_buf_puts(&csv, "session_id,started_at_utc,ended_at_utc,requested,served,duration_s,lat_0_1,lon_0_1,"
			  "distance_km,class,dominant_class,quality,fix_pct");
	if (m == 1)
		mh_buf_puts(&csv, ",speed_kmh,heading_deg,alt_m,medium,kind");
	mh_buf_puts(&csv, "\r\n");
	for (int i = 0; i < PQntuples(r); i++) {
		static const int cols[] = {E_ID, E_DEBUT, E_FIN, E_DEMANDE, E_SERVI, E_DUREE, E_LAT,
					   E_LON, E_DIST, E_CLASS, E_DOM, E_Q, E_FIX};
		for (size_t k = 0; k < sizeof cols / sizeof cols[0]; k++) {
			if (k)
				mh_buf_putc(&csv, ',');
			champ(&csv, r, i, cols[k]);
		}
		if (m == 1) {
			int j = -1;
			if (*PQgetvalue(r, i, E_ENCOURS) == 't' && idx) {
				mh_rmv_idx cle = {.id = strtoll(PQgetvalue(r, i, E_ID), nullptr, 10)};
				const mh_rmv_idx *t2 = bsearch(&cle, idx, nidx, sizeof *idx, cmp_idx);
				j = t2 ? t2->ligne : -1;
			}
			if (j >= 0) {
				mh_rmv_calc o;
				calculer(live, j, &rg, &o);
				if (o.has_v)
					mh_buf_putf(&csv, ",%.1f", arrondi(o.v_kmh, 1));
				else
					mh_buf_putc(&csv, ',');
				if (o.has_cap)
					mh_buf_putf(&csv, ",%.0f", arrondi(o.cap, 0));
				else
					mh_buf_putc(&csv, ',');
				if (o.has_alt)
					mh_buf_putf(&csv, ",%.1f", arrondi(o.alt, 1));
				else
					mh_buf_putc(&csv, ',');
				int k = o.regle;
				mh_buf_putf(&csv, ",%s,%s", mh_milieu_str(o.milieu), k >= 0 ? rg.r[k].kind : "inconnu");
			} else {
				mh_buf_puts(&csv, ",,,,,");
			}
		}
		mh_buf_puts(&csv, "\r\n");
	}
	if (mh_buf_failed(&csv)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	mh_resp_text(c, 200, "text/csv; charset=utf-8", csv.data, csv.len);
	mh_resp_header(&c->resp, "content-disposition", "attachment; filename=\"rovers.csv\"");
	mh_resp_header(&c->resp, "cache-control", "no-store");
out:
	mh_qfields_free(q, 1);
	free(idx);
	PQclear(r);
	PQclear(live);
	mh_buf_free(&csv);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
