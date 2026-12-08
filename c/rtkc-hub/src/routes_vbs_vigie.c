/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Vigie du VBS, PROPRE AU HUB C (voir vbs_vigie.h ; ROUTES_C_SEUL de tools/routes_rust.py, le hub
 * Rust répond 404). Écrit en salle blanche à partir de la fiche d'interface de vbsd, sans lecture
 * du code de vbsd ; vbsd n'est pas modifié.
 *
 *   GET /api/v1/vbs/vigie/settings  personnel : réglage en vigueur
 *   PUT /api/v1/vbs/vigie/settings  administrateur : {enabled} ; éteindre vide le cache
 *   GET /api/v1/vbs/vigie/cells     personnel : décision de vbsd par cellule et rovers présents
 *   GET /api/v1/vbs/vigie/rovers    personnel : cellule de chaque rover du VBS, distance à son centre
 *                                   et cause du repli de ceux que vbsd ne sert pas
 *
 * Réglage éteint : les routes de données répondent 403 feature_disabled (après le contrôle du
 * compte) et aucun programme vbsd n'est lancé. Allumer ou éteindre est journalisé (journal du hub,
 * sans compte ; journal de modération, avec le compte).
 *
 * Décision par cellule : celles de la couverture (table vbs_coverage, déjà calculée par
 * `vbsd --decide` dans mh-poller) et celles des rovers présents sur le point de montage du VBS
 * (`vbsd --decide` à la position de leur dernière GGA, gardée en cache). vbsd décide au centre de
 * la cellule : deux positions d'une même cellule reçoivent la même décision. AUCUN état « en
 * marche » (base virtuelle servie ou relais, convergence) : vbsd ne l'écrit que dans son journal,
 * que le hub ne lit pas ; le champ `running` reste null avec sa raison.
 *
 * Distance du rover au centre de sa cellule : position de sa dernière GGA (déjà connue du hub) et
 * centre donné par `vbsd --decide` pour cette position. Réserve : à cause de l'hystérésis de vbsd
 * (MH_VBSV_RESERVE_M, 300 m par défaut), un rover servi près d'une frontière peut être encore servi
 * par la cellule voisine, jusqu'à 300 m au-delà ; la distance est alors celle au centre de la
 * cellule où il se trouve, pas de celle qui le sert. Pendant le relais (convergence), le rover reçoit
 * une base physique : la distance au centre ne dit alors rien de sa ligne de base.
 *
 * Cause du repli (rover sur le point de montage du VBS, non servi par vbsd) : les en-têtes
 * X-VBS-Rule et X-VBS-Reason de la réponse 404 de vbsd vont au caster, qui ne les transmet pas au
 * hub ; le hub ne lit pas non plus le journal de vbsd (format non garanti, rapprochement fragile
 * des sessions). Il déduit donc la cause, dans cet ordre (mh_vbsv_repli_cause) : pas de position ;
 * fenêtre du caster (distance à la base servie hors de [vbs_min_km, vbs_max_km], lue dans le bloc
 * « vbs: » que le caster lit, VBS_CASTER_VBS_FILE, par défaut /etc/rtkc/caster-vbs.yaml) ;
 * vbsd injoignable (connexion « GET / » du hub vers l'hôte et le port de ce bloc, 1 s au plus,
 * résultat gardé 30 s) ; règle de vbsd --decide pour la position du rover (même chemin de décision
 * que le service, au centre de la cellule). Limites, dites dans la réponse : --decide juge une base
 * vivante d'après le cache, le service d'après son flux ; un refus lors d'un changement de cellule,
 * le plafond de 64 cellules et une adresse refusée ne se voient que dans le journal de vbsd.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"
#include "vbs.h"
#include "vbs_vigie.h"
#include "vbs_zones.h"

#include "mh_common.h"

/* Au plus tant d'appels de vbsd par requête, et tant de millisecondes en tout : au-delà, les
 * rovers restants sont comptés « non décidés » (jamais de chiffre deviné). */
enum { DECIDE_MAX_REQ = 32, DECIDE_BUDGET_MS = 8000, SESSIONS_MAX = 512 };

static const char RUNNING_WHY[] =
	"état en marche (base virtuelle servie ou relais, convergence) : vbsd ne l'écrit que dans son journal, "
	"que le hub ne lit pas";

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Réglage en vigueur : 1 allumé ; 0 éteint ; -1 absent (éteint) ; -2 base en échec ; -3 illisible. */
static int etat(mh_db *db)
{
	const char *v[1] = {MH_VBSV_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			const char *s = PQgetvalue(r, 0, 0);
			bool a = false;
			out = mh_vbsv_reglage_lire(s, strlen(s), &a) ? (a ? 1 : 0) : -3;
		}
	}
	PQclear(r);
	return out;
}

static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!(admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* Entrée d'une route de données : personnel, réglage allumé (sinon 403 feature_disabled). L'époque du
 * cache est lue avant le réglage : une extinction validée après cette lecture la fait changer (le PUT
 * vide le cache après sa validation), et les décisions de cette requête ne sont alors pas rangées. */
static mh_db *entree_donnees(mh_ctx *c, mh_user *u, uint64_t *ep)
{
	mh_db *db = entree(c, u, false);
	if (!db)
		return nullptr;
	*ep = mh_vbsv_cache_epoque();
	int m = etat(db);
	if (m == 1)
		return db;
	if (m == -2)
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	else
		mh_api_error(c, MH_E_DISABLED, nullptr,
			     "Vigie du VBS éteinte : réglage dans Système › Serveur › Conservation (éteint par défaut)", 0);
	mh_user_free(u);
	mh_db_release(c->app->db, db);
	return nullptr;
}

/* ------------------------------------------------------------------ décisions de vbsd */

static void gen_now(const mh_config *cfg, mh_vbsv_gen *g)
{
	memset(g, 0, sizeof *g);
	const char *dir = cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
	static const char *const F[2] = {"base_cache.json", "coordinates.json"};
	for (size_t i = 0; i < 2; i++) {
		char p[4200];
		snprintf(p, sizeof p, "%s/%s", dir, F[i]);
		struct stat st;
		if (stat(p, &st) == 0) {
			g->v[4 * i] = (int64_t)st.st_mtim.tv_sec;
			g->v[4 * i + 1] = (int64_t)st.st_mtim.tv_nsec;
			g->v[4 * i + 2] = (int64_t)st.st_size;
			g->v[4 * i + 3] = (int64_t)st.st_ino;
		}
	}
	uint64_t h = 1469598103934665603u; /* FNV-1a de la forme des cellules (--tiles) */
	for (const char *s = cfg->vbs_tiles ? cfg->vbs_tiles : "hex"; *s; s++)
		h = (h ^ (unsigned char)*s) * 1099511628211u;
	/* et des zones en service (--zones) : date, taille et inœud de la copie, s'il y en a une */
	char zp[4200];
	struct stat zs;
	if (mh_vbs_zones_en_service(cfg, zp, sizeof zp) && stat(zp, &zs) == 0) {
		int64_t z[4] = {(int64_t)zs.st_mtim.tv_sec, (int64_t)zs.st_mtim.tv_nsec, (int64_t)zs.st_size,
				(int64_t)zs.st_ino};
		const unsigned char *b = (const unsigned char *)z;
		for (size_t i = 0; i < sizeof z; i++)
			h = (h ^ b[i]) * 1099511628211u;
	}
	g->v[8] = (int64_t)(h >> 1);
}

/* Session ouverte sur le point de montage du VBS, et sa cellule. */
typedef struct {
	int64_t id, caster_id;
	bool active, has_pos, has_near;
	double lat, lon, near_km;
	/* 0 placé ; 1 sans position ; 2 vbsd indisponible ; 3 limite de calcul atteinte */
	int state;
	mh_vbsv_cell cell;
} sess;

typedef struct {
	sess *v;
	size_t n;
	size_t decided, from_cache;
	char err[512]; /* première erreur de vbsd, ou vide */
} placement;

static void placement_free(placement *p)
{
	for (size_t i = 0; i < p->n; i++)
		mh_vbsv_cell_free(&p->v[i].cell);
	free(p->v);
	memset(p, 0, sizeof *p);
}

static bool cell_f64(const PGresult *r, int i, int c, double *out)
{
	if (PQgetisnull(r, i, c))
		return false;
	char *e;
	*out = strtod(PQgetvalue(r, i, c), &e);
	return e != PQgetvalue(r, i, c) && isfinite(*out);
}

/* Sessions des rovers du VBS, placées dans leur cellule par vbsd (cache, puis appel borné). */
static int placer(mh_db *db, const mh_config *cfg, uint64_t ep, placement *p)
{
	memset(p, 0, sizeof *p);
	const char *v[1] = {cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS"};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db,
			    "SELECT id, vbs_active, lat, lon, caster_id, distance_km FROM sessions"
			    " WHERE ended_at IS NULL AND kind = 'client' AND mountpoint = $1 ORDER BY id LIMIT 512",
			    1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int n = PQntuples(r);
	p->v = calloc(n > 0 ? (size_t)n : 1, sizeof *p->v);
	if (!p->v) {
		PQclear(r);
		return -1;
	}
	for (int i = 0; i < n; i++) {
		sess *s = &p->v[p->n++];
		s->id = mh_db_i64(r, i, 0);
		s->active = !strcmp(PQgetvalue(r, i, 1), "t");
		s->caster_id = mh_db_i64(r, i, 4);
		s->has_near = cell_f64(r, i, 5, &s->near_km) && s->near_km >= 0;
		s->has_pos = cell_f64(r, i, 2, &s->lat) && cell_f64(r, i, 3, &s->lon) && fabs(s->lat) <= 90.0 &&
			     fabs(s->lon) <= 180.0 && !(s->lat == 0.0 && s->lon == 0.0);
	}
	PQclear(r);
	mh_vbsv_gen g;
	gen_now(cfg, &g);
	int64_t t0 = mono_ms();
	size_t calls = 0;
	bool down = false;
	for (size_t i = 0; i < p->n; i++) {
		sess *s = &p->v[i];
		if (!s->has_pos) {
			s->state = 1;
			continue;
		}
		int64_t now = mono_ms();
		if (mh_vbsv_cache_get(s->lat, s->lon, &g, now, &s->cell)) {
			p->from_cache++;
			continue;
		}
		if (down) {
			s->state = 2;
			continue;
		}
		if (calls >= DECIDE_MAX_REQ || now - t0 > DECIDE_BUDGET_MS) {
			s->state = 3;
			continue;
		}
		calls++;
		mh_vbs_decision d;
		char err[512];
		if (mh_vbs_decide(cfg, s->lat, s->lon, &d, err, sizeof err) != 0) {
			/* vbsd absent, fichiers manquants, sortie vide : inutile de relancer pour les autres */
			if (!p->err[0])
				snprintf(p->err, sizeof p->err, "%s", err);
			s->state = 2;
			down = true;
			continue;
		}
		int rc = mh_vbsv_cell_from_decision(&d, &s->cell);
		mh_vbs_decision_free(&d);
		if (rc != 0) {
			if (!p->err[0])
				snprintf(p->err, sizeof p->err, "vbsd --decide : sortie sans nom de cellule");
			s->state = 2;
			continue;
		}
		p->decided++;
		if (mh_vbsv_cache_put(ep, s->lat, s->lon, &g, mono_ms(), &s->cell) < 0)
			return -1;
	}
	return 0;
}

static json_t *opt_f(bool has, double v, double scale)
{
	return has ? json_real(round(v * scale) / scale) : json_null();
}

static json_t *rule_label(const char *rule)
{
	const char *t = mh_vbsv_regle_texte(rule);
	return t ? json_string(t) : json_null();
}

/* ------------------------------------------------------------------ réglage */

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, MH_VBSV_CLE, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* {enabled, origin, default_enabled, setting_unreadable, cache_entries, cache_max, cache_ttl_s} */
static void repondre(mh_ctx *c, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:I, s:i, s:i}", "enabled", m == 1, "origin",
				m >= 0 ? "reglage" : "defaut", "default_enabled", 0, "setting_unreadable", m == -3,
				"cache_entries", (json_int_t)mh_vbsv_cache_count(), "cache_max", (int)MH_VBSV_CACHE_MAX,
				"cache_ttl_s", (int)MH_VBSV_TTL_S);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/vbs/vigie/settings */
void mh_h_c_seul_vbs_vigie_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, etat(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/vbs/vigie/settings : {enabled}. Éteindre vide le cache des décisions. */
void mh_h_c_seul_vbs_vigie_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "VbsVigieSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = etat(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_VBSV_CLE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* Effacé dès l'extinction, avant même la validation : rien ne doit survivre au réglage éteint. */
	size_t effaces = on ? 0 : mh_vbsv_cache_clear();
	char det[96];
	snprintf(det, sizeof det, "{\"enabled\": %s, \"erased_cache_entries\": %zu}", on ? "true" : "false", effaces);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? "vbs_vigie_on" : "vbs_vigie_off", det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	/* Vidé encore une fois après la validation : une requête qui a lu l'ancien réglage (allumé) entre
	 * les deux trouve une époque changée et ne range rien (mh_vbsv_cache_put). */
	if (!on)
		(void)mh_vbsv_cache_clear();
	mh_info("vigie du VBS : réglage %s dans le back-office%s", on ? "allumé" : "éteint",
		on ? "" : ", décisions gardées en mémoire effacées");
	repondre(c, etat(db));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ décision par cellule */

/* Zone de vbsd d'une tuile (--zones) d'après son nom, ou null (grille par défaut). */
static json_t *zone_de(const char *tile)
{
	mh_vbsz_tuile t;
	if (!tile || !mh_vbsz_tuile_lire(tile, &t))
		return json_null();
	return json_pack("{s:s, s:s, s:i}", "name", t.nom, "shape", t.carre ? "square" : "hex", "area_km2", t.surface);
}

/* Cellule de la réponse, créée à la première rencontre (clé : nom de la cellule). */
static json_t *cell_obj(json_t *cells, const char *tile)
{
	json_t *o = json_object_get(cells, tile);
	if (o)
		return o;
	o = json_pack("{s:s, s:n, s:n, s:n, s:n, s:n, s:n, s:n, s:n, s:[], s:i, s:i, s:b, s:n, s:s}", "tile", tile, "staid",
		      "centre_lat", "centre_lon", "served", "rule", "rule_label", "reason", "nearest_km", "sources",
		      "rovers_served", 0, "rovers_fallback", 0, "occupied", 0, "running", "running_reason", RUNNING_WHY);
	if (!o)
		return nullptr;
	/* json_object_set_new libère la valeur passée s'il échoue (la zone au premier appel, « o » au
	 * second) : « o » n'est donc libéré ici qu'après l'échec du premier. */
	if (json_object_set_new(o, "zone", zone_de(tile)) != 0) {
		json_decref(o);
		return nullptr;
	}
	if (json_object_set_new(cells, tile, o) != 0)
		return nullptr;
	return o;
}

static int set_decision(json_t *o, bool has_staid, int64_t staid, bool has_c, double clat, double clon, bool served,
			const char *rule, const char *reason, bool has_near, double near, const char *source)
{
	json_t *src = json_object_get(o, "sources");
	if (json_array_append_new(src, json_string(source)) != 0)
		return -1;
	/* La couverture (rangée en premier) et la décision d'un rover viennent du même calcul de vbsd ;
	 * la plus récente (rover) l'emporte si les fichiers ont changé entre-temps. */
	int e = 0;
	e |= json_object_set_new(o, "staid", has_staid ? json_integer((json_int_t)staid) : json_null());
	e |= json_object_set_new(o, "centre_lat", has_c ? json_real(clat) : json_null());
	e |= json_object_set_new(o, "centre_lon", has_c ? json_real(clon) : json_null());
	e |= json_object_set_new(o, "served", json_boolean(served));
	e |= json_object_set_new(o, "rule", rule[0] ? json_string(rule) : json_null());
	e |= json_object_set_new(o, "rule_label", rule_label(rule));
	e |= json_object_set_new(o, "reason", json_string(reason));
	e |= json_object_set_new(o, "nearest_km", opt_f(has_near, near, 10.0));
	return e ? -1 : 0;
}

/* GET /api/v1/vbs/vigie/cells */
void mh_h_c_seul_vbs_vigie_cellules(mh_ctx *c)
{
	mh_user u;
	uint64_t ep = 0;
	mh_db *db = entree_donnees(c, &u, &ep);
	if (!db)
		return;
	const mh_config *cfg = &c->app->cfg;
	placement p = {0};
	json_t *cells = json_object(), *out = nullptr, *arr = nullptr, *computed = json_null();
	PGresult *r = nullptr;
	if (!cells)
		goto mem;
	r = mh_q(db,
		 "SELECT tile, staid, clat, clon, served, rule, reason, nearest_km,"
		 " to_char(computed_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"
		 " FROM vbs_coverage ORDER BY tile",
		 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	for (int i = 0; i < PQntuples(r); i++) {
		const char *tile = PQgetvalue(r, i, 0);
		if (!tile[0])
			continue;
		json_t *o = cell_obj(cells, tile);
		double clat = 0, clon = 0, near = 0;
		bool hc = cell_f64(r, i, 2, &clat) && cell_f64(r, i, 3, &clon), hn = cell_f64(r, i, 7, &near);
		if (!o || set_decision(o, !PQgetisnull(r, i, 1), strtoll(PQgetvalue(r, i, 1), nullptr, 10), hc, clat, clon,
				       !strcmp(PQgetvalue(r, i, 4), "t"), PQgetvalue(r, i, 5), PQgetvalue(r, i, 6), hn,
				       near, "coverage") != 0)
			goto mem;
		if (!PQgetisnull(r, i, 8) &&
		    (json_is_null(computed) || strcmp(PQgetvalue(r, i, 8), json_string_value(computed)) > 0)) {
			json_t *nv = json_string(PQgetvalue(r, i, 8));
			if (!nv)
				goto mem;
			json_decref(computed);
			computed = nv;
		}
	}
	PQclear(r);
	r = nullptr;
	if (placer(db, cfg, ep, &p) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	size_t placed = 0, nopos = 0, nodec = 0, budget = 0;
	for (size_t i = 0; i < p.n; i++) {
		const sess *s = &p.v[i];
		if (s->state == 1) {
			nopos++;
			continue;
		}
		if (s->state == 2) {
			nodec++;
			continue;
		}
		if (s->state == 3) {
			budget++;
			continue;
		}
		placed++;
		json_t *o = cell_obj(cells, s->cell.tile);
		if (!o || set_decision(o, s->cell.has_staid, s->cell.staid, s->cell.has_centre, s->cell.clat, s->cell.clon,
				       s->cell.served, s->cell.rule, s->cell.reason, s->cell.has_nearest, s->cell.nearest_km,
				       "rovers") != 0) {
			goto mem;
		}
		const char *k = s->active ? "rovers_served" : "rovers_fallback";
		json_int_t was = json_integer_value(json_object_get(o, k));
		if (json_object_set_new(o, k, json_integer(was + 1)) != 0 ||
		    json_object_set_new(o, "occupied", json_true()) != 0) {
			goto mem;
		}
	}
	arr = json_array();
	if (!arr) {
		goto mem;
	}
	const char *key;
	json_t *val;
	json_object_foreach (cells, key, val) {
		/* une cellule vue deux fois (couverture et rovers) ne porte chaque source qu'une fois */
		json_t *src = json_object_get(val, "sources");
		if (json_array_size(src) > 1) {
			json_t *uniq = json_array();
			for (size_t a = 0; uniq && a < json_array_size(src); a++) {
				bool dup = false;
				for (size_t b = 0; b < json_array_size(uniq) && !dup; b++)
					dup = json_equal(json_array_get(src, a), json_array_get(uniq, b));
				if (!dup && json_array_append(uniq, json_array_get(src, a)) != 0) {
					json_decref(uniq);
					uniq = nullptr;
				}
			}
			if (!uniq || json_object_set_new(val, "sources", uniq) != 0) {
				goto mem;
			}
		}
		if (json_array_append(arr, val) != 0) {
			goto mem;
		}
	}
	out = json_pack("{s:b, s:s, s:s, s:b, s:O, s:O, s:n, s:s, s:i, s:{s:I, s:I, s:I, s:I, s:I}, s:o, s:{s:I, s:I, s:I, s:i, s:i}}",
			"enabled", 1, "mountpoint", cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS", "tiles",
			cfg->vbs_tiles ? cfg->vbs_tiles : "hex", "decide_available", mh_vbs_bin_ok(cfg),
			"coverage_computed_at", computed, "cells", arr, "running", "running_reason", RUNNING_WHY,
			"boundary_reserve_m", (int)MH_VBSV_RESERVE_M, "rovers", "total", (json_int_t)p.n, "placed",
			(json_int_t)placed, "no_position", (json_int_t)nopos, "decide_unavailable", (json_int_t)nodec,
			"not_decided_limit", (json_int_t)budget, "decide_error", p.err[0] ? json_string(p.err) : json_null(),
			"cache", "entries", (json_int_t)mh_vbsv_cache_count(), "decided_now", (json_int_t)p.decided,
			"from_cache", (json_int_t)p.from_cache, "max", (int)MH_VBSV_CACHE_MAX, "ttl_s", (int)MH_VBSV_TTL_S);
	if (!out)
		goto mem;
	mh_resp_json(c, 200, out);
	goto done;
mem:
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	PQclear(r);
	json_decref(computed);
	json_decref(arr);
	json_decref(cells);
	placement_free(&p);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ distance au centre */

static const char *const STATE_WHY[4] = {
	nullptr,
	"pas de position : le rover n'a pas encore envoyé de GGA valide",
	"vbsd --decide indisponible (voir decide_error)",
	"limite de calcul de la requête atteinte : redemander dans un instant",
};

static int cmp_d(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

/* ------------------------------------------------------------------ causes de repli */

/* Fenêtre du caster : 1 lue, 0 fichier absent ou illisible (raison dans why). */
static int fenetre(mh_vbsv_fenetre *f, char *why, size_t wl)
{
	const char *p = getenv("VBS_CASTER_VBS_FILE");
	if (!p || !p[0])
		p = "/etc/rtkc/caster-vbs.yaml";
	FILE *fp = fopen(p, "rb");
	if (!fp) {
		snprintf(why, wl, "bloc « vbs: » du caster introuvable (%s) : fenêtre de distance inconnue", p);
		return 0;
	}
	char *b = malloc(MH_VBSV_FENETRE_MAX + 1);
	size_t n = b ? fread(b, 1, MH_VBSV_FENETRE_MAX + 1, fp) : 0;
	fclose(fp);
	bool ok = b && n <= MH_VBSV_FENETRE_MAX && mh_vbsv_fenetre_lire(b, n, f);
	free(b);
	if (!ok)
		snprintf(why, wl, "bloc « vbs: » du caster illisible (%s) : fenêtre de distance inconnue", p);
	return ok ? 1 : 0;
}

static pthread_mutex_t sonde_verrou = PTHREAD_MUTEX_INITIALIZER;
static int64_t sonde_ms = -1;
static int sonde_res = -1;
static char sonde_cle[300];

/* Connexion « GET / » vers vbsd : 1 réponse NTRIP, 0 rien (refus, délai d'une seconde, autre). */
static int sonder(const char *host, int64_t port)
{
	char ps[16];
	snprintf(ps, sizeof ps, "%" PRId64, port);
	struct addrinfo hints = {.ai_socktype = SOCK_STREAM, .ai_flags = AI_NUMERICSERV}, *res = nullptr;
	if (getaddrinfo(host, ps, &hints, &res) != 0 || !res)
		return 0;
	int ok = 0;
	for (struct addrinfo *a = res; a && !ok; a = a->ai_next) {
		int fd = socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
		if (fd < 0)
			continue;
		int rc = connect(fd, a->ai_addr, a->ai_addrlen);
		struct pollfd pf = {.fd = fd, .events = POLLOUT};
		if (rc != 0 && errno == EINPROGRESS && poll(&pf, 1, 1000) == 1) {
			int e = 0;
			socklen_t el = sizeof e;
			rc = getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) == 0 && e == 0 ? 0 : -1;
		}
		static const char req[] = "GET / HTTP/1.0\r\nUser-Agent: NTRIP RtkcHub-vigie\r\n\r\n";
		if (rc == 0 && send(fd, req, sizeof req - 1, MSG_NOSIGNAL) == (ssize_t)(sizeof req - 1)) {
			char buf[64];
			size_t got = 0;
			pf.events = POLLIN;
			while (got < 16 && poll(&pf, 1, 1000) == 1) {
				ssize_t k = recv(fd, buf + got, sizeof buf - got, 0);
				if (k <= 0)
					break;
				got += (size_t)k;
			}
			ok = mh_vbsv_reponse_ntrip(buf, got);
		}
		close(fd);
	}
	freeaddrinfo(res);
	return ok;
}

/* Résultat gardé 30 s. Un seul fil sonde à la fois, verrou tenu pendant la sonde : un autre fil qui
 * arrive alors attend la fin de cette sonde (une seconde pour la connexion, une seconde par lecture
 * de la réponse, plus la résolution du nom de vbsd), puis prend son résultat s'il vise le même vbsd. */
static int joignable(const mh_vbsv_fenetre *f, bool *de_memoire)
{
	*de_memoire = false;
	if (!f->host[0] || !f->has_port)
		return -1;
	char cle[300];
	snprintf(cle, sizeof cle, "%s:%" PRId64, f->host, f->port);
	int64_t now = mono_ms();
	pthread_mutex_lock(&sonde_verrou);
	if (sonde_ms >= 0 && now - sonde_ms < 30000 && !strcmp(cle, sonde_cle)) {
		int r = sonde_res;
		pthread_mutex_unlock(&sonde_verrou);
		*de_memoire = true;
		return r;
	}
	int r = sonder(f->host, f->port);
	sonde_ms = mono_ms();
	sonde_res = r;
	snprintf(sonde_cle, sizeof sonde_cle, "%s", cle);
	pthread_mutex_unlock(&sonde_verrou);
	return r;
}

/* GET /api/v1/vbs/vigie/rovers */
void mh_h_c_seul_vbs_vigie_rovers(mh_ctx *c)
{
	mh_user u;
	uint64_t ep = 0;
	mh_db *db = entree_donnees(c, &u, &ep);
	if (!db)
		return;
	const mh_config *cfg = &c->app->cfg;
	placement p = {0};
	json_t *arr = nullptr, *out = nullptr, *counts = nullptr, *by_rule = nullptr;
	double *dist = nullptr;
	size_t nd = 0;
	if (placer(db, cfg, ep, &p) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	arr = json_array();
	dist = calloc(p.n ? p.n : 1, sizeof *dist);
	counts = json_object();
	by_rule = json_object();
	if (!arr || !dist || !counts || !by_rule)
		goto mem;
	for (int k = 0; k < MH_VBSV_REPLI_N; k++)
		if (json_object_set_new(counts, mh_vbsv_repli_code((mh_vbsv_repli)k), json_integer(0)) != 0)
			goto mem;
	mh_vbsv_fenetre fen;
	char fwhy[512] = "";
	bool has_fen = fenetre(&fen, fwhy, sizeof fwhy) == 1;
	bool any_fallback = false;
	for (size_t i = 0; i < p.n && !any_fallback; i++)
		any_fallback = !p.v[i].active;
	/* la sonde ne part que s'il y a un rover replié à expliquer */
	bool sonde_mem = false;
	int join = has_fen && any_fallback ? joignable(&fen, &sonde_mem) : -1;
	for (size_t i = 0; i < p.n; i++) {
		const sess *s = &p.v[i];
		json_t *o = json_pack("{s:I, s:I, s:b}", "session_id", (json_int_t)s->id, "caster_id",
				      (json_int_t)s->caster_id, "vbs_active", s->active);
		if (!o || json_array_append_new(arr, o) != 0)
			goto mem;
		const mh_vbsv_cell *cl = &s->cell;
		bool placed = s->state == 0;
		double d = placed && cl->has_centre ? mh_vbsv_distance_km(s->lat, s->lon, cl->clat, cl->clon) : NAN;
		const char *why = !placed ? STATE_WHY[s->state]
				  : cl->has_centre ? (isfinite(d) ? nullptr : "distance incalculable")
						   : "vbsd n'a pas donné le centre de la cellule";
		int e = 0;
		e |= json_object_set_new(o, "tile", placed ? json_string(cl->tile) : json_null());
		e |= json_object_set_new(o, "zone", placed ? zone_de(cl->tile) : json_null());
		e |= json_object_set_new(o, "staid", placed && cl->has_staid ? json_integer((json_int_t)cl->staid) : json_null());
		e |= json_object_set_new(o, "cell_served", placed ? json_boolean(cl->served) : json_null());
		e |= json_object_set_new(o, "rule", placed && cl->rule[0] ? json_string(cl->rule) : json_null());
		e |= json_object_set_new(o, "centre_distance_km", isfinite(d) ? json_real(mh_vbsv_arrondi_km(d)) : json_null());
		e |= json_object_set_new(o, "centre_distance_reason", why ? json_string(why) : json_null());
		if (e)
			goto mem;
		if (s->active && isfinite(d))
			dist[nd++] = d;
		if (s->active) {
			if (json_object_set_new(o, "fallback", json_null()) != 0)
				goto mem;
			continue;
		}
		int dec = !placed ? -1 : cl->served ? 1 : 0;
		mh_vbsv_repli cause = mh_vbsv_repli_cause(s->has_pos, s->has_near, s->near_km, has_fen ? &fen : nullptr, join, dec);
		const char *code = mh_vbsv_repli_code(cause);
		bool regle = cause == MH_VBSV_REPLI_REGLE;
		json_t *fb = json_pack("{s:s, s:s, s:o, s:o, s:o, s:o}", "cause", code, "label", mh_vbsv_repli_texte(cause),
				       "rule", regle && cl->rule[0] ? json_string(cl->rule) : json_null(), "rule_label",
				       regle ? rule_label(cl->rule) : json_null(), "reason",
				       regle ? json_string(cl->reason) : json_null(), "nearest_base_km",
				       s->has_near ? json_real(round(s->near_km * 10.0) / 10.0) : json_null());
		if (!fb || json_object_set_new(o, "fallback", fb) != 0)
			goto mem;
		json_int_t was = json_integer_value(json_object_get(counts, code));
		if (json_object_set_new(counts, code, json_integer(was + 1)) != 0)
			goto mem;
		if (regle) {
			const char *rk = cl->rule[0] ? cl->rule : "?";
			json_int_t rw = json_integer_value(json_object_get(by_rule, rk));
			if (json_object_set_new(by_rule, rk, json_integer(rw + 1)) != 0)
				goto mem;
		}
	}
	qsort(dist, nd, sizeof *dist, cmp_d);
	double med = nd == 0 ? NAN : nd % 2 ? dist[nd / 2] : (dist[nd / 2 - 1] + dist[nd / 2]) / 2.0;
	out = json_pack("{s:b, s:s, s:s, s:O, s:{s:I, s:o, s:o}, s:i, s:s, s:o}", "enabled", 1, "mountpoint",
			cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS", "tiles", cfg->vbs_tiles ? cfg->vbs_tiles : "hex",
			"rovers", arr, "served_centre_distance", "rovers", (json_int_t)nd, "median_km",
			nd ? json_real(mh_vbsv_arrondi_km(med)) : json_null(), "max_km",
			nd ? json_real(mh_vbsv_arrondi_km(dist[nd - 1])) : json_null(), "boundary_reserve_m",
			(int)MH_VBSV_RESERVE_M, "boundary_reserve_note",
			"près d'une frontière, un rover servi peut l'être encore par la cellule voisine jusqu'à 300 m au-delà "
			"(hystérésis de vbsd, valeur par défaut) : la distance donnée est celle au centre de la cellule où il "
			"se trouve",
			"decide_error", p.err[0] ? json_string(p.err) : json_null());
	if (!out)
		goto mem;
	{
		json_t *w = has_fen ? json_pack("{s:f, s:f, s:o}", "min_km", fen.min_km, "max_km", fen.max_km, "hysteresis_m",
						 fen.has_hyst ? json_real(fen.hysteresis_m) : json_null())
				    : json_null();
		int e = 0;
		e |= json_object_set_new(out, "window", w);
		e |= json_object_set_new(out, "window_reason", has_fen ? json_null() : json_string(fwhy));
		e |= json_object_set_new(out, "vbsd_reachable", join < 0 ? json_null() : json_boolean(join == 1));
		e |= json_object_set_new(out, "vbsd_reachable_reason",
					 join >= 0 ? json_string(sonde_mem ? "connexion « GET / » du hub, résultat de moins de 30 s"
									  : "connexion « GET / » du hub, à l'instant")
					 : json_string(!any_fallback ? "aucun rover replié : pas de connexion d'essai"
						       : "hôte ou port de vbsd inconnus (bloc « vbs: » du caster)"));
		e |= json_object_set_new(out, "fallback_counts", json_incref(counts));
		e |= json_object_set_new(out, "fallback_by_rule", json_incref(by_rule));
		e |= json_object_set_new(out, "fallback_limits",
					 json_string("déduit par le hub : X-VBS-Rule n'arrive pas au hub et le journal de vbsd n'est "
						     "pas lu ; vbsd --decide juge une base vivante d'après son cache, le service d'après "
						     "son flux ; refus lors d'un changement de cellule, plafond de 64 cellules et adresse "
						     "refusée invisibles ici ; la vue de vbsd par le hub peut différer de celle du caster"));
		if (e) {
			json_decref(out);
			goto mem;
		}
	}
	mh_resp_json(c, 200, out);
	goto done;
mem:
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	json_decref(counts);
	json_decref(by_rule);
	free(dist);
	json_decref(arr);
	placement_free(&p);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
