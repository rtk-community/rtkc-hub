/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Versions publiées du hub : bandeau de Vigie et Système › Mises à jour, PROPRE AU HUB C
 * (ROUTES_C_SEUL ; le hub Rust répond 404). Règles : versions_hub.c.
 *
 *   GET  /api/v1/host/release         tout compte connecté : {"banner": null} hors de l'équipe ;
 *                                     équipe : état complet ; « banner » rempli pour l'administrateur
 *   POST /api/v1/host/release/search  administrateur : demande à la machine d'interroger le dépôt
 *                                     (rien n'est installé) ; 409 si une autre demande attend
 *   GET  /api/v1/host/update-progress administrateur : mise à jour du hub en cours ou dernière faite
 *                                     (maj_suivi.h)
 *   PUT  /api/v1/host/release         administrateur humain : {"candidates": bool}, éteint d'origine
 *
 * L'installation passe par POST /api/v1/host/request, action « hub-update@vX.Y.Z » (routes_host.c).
 * Sans migration : table `settings`, clé « hote:versions » :
 *   {"candidates": bool, "searched_at": "…Z", "seen": ["v…"]}
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "host.h"
#include "log.h"
#include "maj_suivi.h"
#include "outils_routes.h"
#include "routes.h"
#include "versions_etiquette.h"
#include "versions_hub.h"
#include "versions_routes.h"

#include "mh_common.h"

/* Ajoute ou remplace des clés du réglage en une instruction : une recherche et un réglage faits au même
 * moment ne s'effacent pas l'un l'autre. */
#define GARDER                                                                                              \
	" ON CONFLICT (key) DO UPDATE SET updated_at = now(), value = CASE WHEN jsonb_typeof(settings.value)" \
	" = 'object' THEN settings.value || EXCLUDED.value ELSE EXCLUDED.value END"

/* Demande encore valable : de moins de 10 minutes, et pas datée du futur (horloge reculée depuis ; l'hôte
 * refuse aussi une demande datée à plus de 5 minutes d'avance). */
#define VALABLE " BETWEEN now() - interval '10 minutes' AND now() + interval '5 minutes'"

#define SQL_LIRE                                                                                         \
	"SELECT (h.updates->'hub_releases')::text, h.request,"                                             \
	" h.request IS NOT NULL AND h.requested_at" VALABLE ","                                           \
	" (SELECT value::text FROM settings WHERE key = 'hote:versions'),"                                \
	" (SELECT instance_id::text FROM hub_instance)"                                                   \
	" FROM host_state h WHERE h.id = 1"

#define SQL_CHERCHER                                                                                     \
	"WITH d AS (UPDATE host_state SET request = 'hub-check', requested_by = $1, requested_at = now(),"  \
	" request_sent_at = NULL WHERE id = 1 AND (request IS NULL OR requested_at IS NULL"               \
	" OR requested_at NOT" VALABLE ") RETURNING requested_at)"                                        \
	" INSERT INTO settings (key, value, updated_at) SELECT 'hote:versions', jsonb_build_object("       \
	"'searched_at', to_char(requested_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')), now() FROM d" GARDER

#define SQL_CLORE                                                                                        \
	"WITH d AS (UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1"             \
	" AND request = 'hub-check' AND (date_trunc('second', requested_at) <= $1::timestamptz"            \
	" OR requested_at NOT" VALABLE ") RETURNING 1)"                                                   \
	" INSERT INTO settings (key, value, updated_at) SELECT 'hote:versions',"                          \
	" jsonb_build_object('seen', $2::jsonb), now() FROM d" GARDER

#define SQL_REGLER                                                                                       \
	"INSERT INTO settings (key, value, updated_at)"                                                   \
	" VALUES ('hote:versions', jsonb_build_object('candidates', $1::boolean), now())" GARDER

typedef struct {
	json_t *vue;     /* décision (mh_vh_decider) */
	json_t *reglage; /* « hote:versions », ou nullptr */
	bool recherche;  /* une recherche attend la machine */
	char *autre;     /* autre demande en attente, ou nullptr */
} lecture;

static void lecture_libre(lecture *l)
{
	json_decref(l->vue);
	json_decref(l->reglage);
	free(l->autre);
	*l = (lecture){0};
}

static json_t *cellule(const PGresult *r, int col)
{
	json_t *v = PQgetisnull(r, 0, col) ? nullptr : json_loadb(PQgetvalue(r, 0, col), (size_t)PQgetlength(r, 0, col), 0, nullptr);
	if (v && !json_is_object(v)) {
		json_decref(v);
		v = nullptr;
	}
	return v;
}

/* 0, ou -1 (base ou mémoire). */
static int lire(mh_db *db, lecture *l)
{
	*l = (lecture){0};
	PGresult *r = mh_q(db, SQL_LIRE, 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		return -1;
	}
	json_t *rel = cellule(r, 0);
	l->reglage = cellule(r, 3);
	if (mh_db_bool(r, 0, 2)) {
		l->recherche = !strcmp(PQgetvalue(r, 0, 1), MH_VH_RECHERCHE);
		if (!l->recherche)
			l->autre = strdup(PQgetvalue(r, 0, 1));
	}
	l->vue = mh_vh_decider(rel, PQgetisnull(r, 0, 4) ? "" : PQgetvalue(r, 0, 4),
			       json_is_true(json_object_get(l->reglage, "candidates")), json_object_get(l->reglage, "seen"),
			       (int64_t)time(nullptr));
	json_decref(rel);
	PQclear(r);
	if (l->vue)
		return 0;
	lecture_libre(l);
	return -1;
}

/* Suite donnée à la dernière recherche demandée. */
static const char *suite(const lecture *l, const char *demandee)
{
	const char *faite = json_string_value(json_object_get(l->vue, "tried_at"));
	if (l->recherche)
		return "pending";
	if (!demandee)
		return "none";
	/* Même forme, à la seconde : l'ordre des textes est celui des dates. */
	if (!faite || strcmp(faite, demandee) < 0)
		return "unanswered";
	return json_is_true(json_object_get(l->vue, "last_ok")) ? "done" : "failed";
}

static void repondre(mh_ctx *c, mh_db *db, const mh_user *u)
{
	lecture l;
	if (lire(db, &l) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	const json_t *dj = json_object_get(l.reglage, "searched_at");
	const char *dem = json_string_value(dj);
	dem = dem && json_string_length(dj) == 20 ? dem : nullptr;
	json_t *s = json_pack("{s:s, s:o}", "state", suite(&l, dem), "at", dem ? json_string(dem) : json_null());
	bool ok = s && json_object_set_new(l.vue, "search", s) == 0 &&
		  json_object_set_new(l.vue, "candidates",
				      json_boolean(json_is_true(json_object_get(l.reglage, "candidates")))) == 0 &&
		  (u->role == MH_ROLE_ADMIN || json_object_set_new(l.vue, "banner", json_null()) == 0);
	if (ok) {
		mh_resp_json(c, 200, json_incref(l.vue));
		mh_no_store(c);
	} else {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	}
	lecture_libre(&l);
}

/* GET /api/v1/host/release */
void mh_h_c_seul_versions_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		if (u.role == MH_ROLE_ADMIN || u.role == MH_ROLE_OPERATOR || u.role == MH_ROLE_VIEWER) {
			repondre(c, db, &u);
		} else {
			mh_resp_json(c, 200, json_pack("{s:n}", "banner"));
			mh_no_store(c);
		}
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

static mh_db *administrateur(mh_ctx *c, bool humain, mh_user *u)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!mh_require(c, u, MH_ROLE_ADMIN) || (humain && mh_require_human(c, u) != 0)) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* POST /api/v1/host/release/search */
void mh_h_c_seul_versions_chercher(mh_ctx *c)
{
	mh_user u;
	mh_db *db = administrateur(c, false, &u);
	if (!db)
		return;
	if (!c->app->cfg.host_agent_token) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "agent serveur non configuré (HOST_AGENT_TOKEN)", 0);
		goto out;
	}
	if (mh_nul_500(c, u.name, u.name_len))
		goto out;
	const char *v[1] = {u.name};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_CHERCHER, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	bool pris = !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	if (pris) {
		mh_info("recherche des versions publiées demandée par le compte n°%" PRId64, u.id);
	} else {
		/* Une recherche attend déjà : même réponse. Une autre demande : elle n'est pas remplacée. */
		lecture l;
		if (lire(db, &l) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		bool autre = l.autre != nullptr;
		lecture_libre(&l);
		if (autre) {
			mh_api_error(c, MH_E_CONFLICT, nullptr,
				     "une autre demande attend la machine : attendre qu'elle soit faite, ou l'annuler", 0);
			goto out;
		}
	}
	repondre(c, db, &u);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/host/release {candidates} */
void mh_h_c_seul_versions_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = administrateur(c, true, &u);
	if (!db)
		return;
	json_t *corps = nullptr;
	if (mh_body_value(c, &corps) != 0)
		goto out;
	const json_t *e = json_object_get(corps, "candidates");
	if (!json_is_object(corps) || json_object_size(corps) != 1 || !json_is_boolean(e)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "corps attendu : {\"candidates\": true ou false}", 0);
		goto out;
	}
	lecture l;
	if (lire(db, &l) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	bool avant = json_is_true(json_object_get(l.reglage, "candidates")), actif = json_is_true(e);
	lecture_libre(&l);
	if (avant != actif) {
		const char *v[1] = {actif ? "true" : "false"};
		PGresult *r = mh_q(db, SQL_REGLER, 1, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto out;
		}
		PQclear(r);
		char id[32];
		mh_i64s(u.id, id);
		const char *n[2] = {id, actif ? "hub_candidates_on" : "hub_candidates_off"};
		r = mh_q(db,
			 "INSERT INTO moderation_log (actor, action, target, details)"
			 " VALUES ($1::bigint, $2, 'versions', '{}'::jsonb)",
			 2, n, nullptr);
		if (!mh_db_ok(r))
			mh_warn("versions candidates : changement non noté dans moderation_log");
		PQclear(r);
		mh_warn("versions candidates du hub %s par le compte n°%" PRId64, actif ? "proposées" : "écartées", u.id);
	}
	repondre(c, db, &u);
out:
	json_decref(corps);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

bool mh_maj_refuser(mh_ctx *c, const char *pourquoi)
{
	if (!mh_maj_en_cours())
		return false;
	mh_api_error(c, MH_E_CONFLICT, nullptr, pourquoi, 0);
	return true;
}

/* Demande de mise à jour qui attend encore le passage de la machine (10 minutes au plus, comme dans
 * routes_host.c), null s'il n'y en a pas ; nullptr : erreur de la base, réponse faite. */
static json_t *maj_demandee(mh_ctx *c, mh_db *db, const json_t *vue)
{
	const char *etat = json_string_value(json_object_get(vue, "etat"));
	const char *debut = json_string_value(json_object_get(vue, "debut"));
	json_t *demande = json_null();
	if (!etat || !strcmp(etat, "en_cours") || !strcmp(etat, "sans_nouvelles"))
		return demande;
	PGresult *r = mh_q(db,
			   "SELECT request, to_char(requested_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"
			   " FROM host_state WHERE id = 1 AND (request = 'hub-update' OR request LIKE 'hub-update@%')"
			   " AND requested_at" VALABLE,
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return nullptr;
	}
	/* Plus ancienne que le début du suivi : c'est celle qui a été faite. */
	if (PQntuples(r) == 1 && (!debut || strcmp(debut, PQgetvalue(r, 0, 1)) < 0))
		demande = json_pack("{s:s, s:s}", "action", PQgetvalue(r, 0, 0), "requested_at", PQgetvalue(r, 0, 1));
	PQclear(r);
	return demande;
}

bool mh_maj_refuser_action(mh_ctx *c, mh_db *db)
{
	if (mh_maj_refuser(c, MH_MAJ_REFUS))
		return true;
	json_t *vue = mh_maj_maintenant(), *demande = maj_demandee(c, db, vue);
	bool refus = !json_is_null(demande);
	if (json_is_object(demande))
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "refusé : une mise à jour du hub est demandée et va commencer. Pour autre chose, l'annuler d'abord.", 0);
	json_decref(demande);
	json_decref(vue);
	return refus;
}

/* GET /api/v1/host/update-progress : ce que dit la machine de la mise à jour du hub, et la demande qui
 * attend. */
void mh_h_c_seul_maj_suivi(mh_ctx *c)
{
	mh_user u;
	mh_db *db = administrateur(c, false, &u);
	if (!db)
		return;
	json_t *vue = mh_maj_maintenant(), *demande = maj_demandee(c, db, vue);
	if (demande) {
		json_object_set_new(vue, "demande", demande);
		mh_resp_json(c, 200, vue);
		mh_no_store(c);
	} else {
		json_decref(vue);
	}
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

int mh_versions_installable(mh_db *db, const char *etiquette)
{
	lecture l;
	if (lire(db, &l) != 0)
		return -1;
	bool oui = false;
	static const char *const CLES[] = {"version", "banner"};
	for (int k = 0; k < 2; k++) {
		const json_t *v = json_object_get(l.vue, CLES[k]);
		const char *t = json_is_true(json_object_get(v, "manual")) ? nullptr : json_string_value(json_object_get(v, "tag"));
		oui = oui || (t && !strcmp(t, etiquette));
	}
	lecture_libre(&l);
	return oui;
}

void mh_versions_revoir_demande(mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT request FROM host_state WHERE id = 1 AND request LIKE 'hub-update@%'", 0, nullptr, nullptr);
	char demande[64] = "";
	if (mh_db_ok(r) && PQntuples(r) == 1)
		snprintf(demande, sizeof demande, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	const char *version = mh_vh_demandee(demande);
	if (!version || mh_versions_installable(db, version) != 0)
		return;
	const char *v[1] = {demande};
	r = mh_q(db, "UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1 AND request = $1", 1, v, nullptr);
	if (mh_db_ok(r))
		mh_warn("demande d'action serveur (%s) retirée : cette version n'est plus proposée à ce hub", demande);
	PQclear(r);
}

void mh_versions_relevees(mh_db *db, const json_t *updates)
{
	const json_t *rel = json_object_get(updates, "hub_releases"), *e, *d = json_object_get(rel, "tried_at");
	const char *quand = json_string_value(d);
	int64_t s;
	int32_t ns;
	if (!quand || json_string_length(d) != 20 || quand[19] != 'Z' || !mh_rfc3339_strict(quand, 20, &s, &ns))
		return;
	json_t *vues = json_array();
	size_t i;
	json_array_foreach(json_object_get(rel, "items"), i, e) {
		const json_t *t = json_object_get(e, "tag");
		mh_vh_rang r;
		if (i < MH_VH_ENTREES_MAX && json_is_string(t) && mh_vh_etiquette(json_string_value(t), json_string_length(t), &r))
			json_array_append_new(vues, json_copy((json_t *)(uintptr_t)t));
	}
	char *texte = vues ? json_dumps(vues, JSON_COMPACT) : nullptr;
	json_decref(vues);
	if (!texte)
		return;
	const char *v[2] = {quand, texte};
	PGresult *r = mh_q(db, SQL_CLORE, 2, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("versions publiées : recherche non close, réessayé au prochain relevé");
	PQclear(r);
	free(texte);
}
