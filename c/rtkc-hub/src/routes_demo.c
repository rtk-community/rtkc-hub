/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mode démonstration du hub, PROPRE AU HUB C (décision du propriétaire du 21/12/2026 ; données
 * fictives : demo.h). Le hub Rust ne le connaît pas.
 *
 *   GET /api/v1/demo/settings   tout compte connecté : réglage, et si le mode montre quelque chose
 *   PUT /api/v1/demo/settings   administrateur : {enabled}
 *
 * Réglage ALLUMÉ PAR DÉFAUT (seule exception voulue par le propriétaire à la règle « nouveautés
 * éteintes par défaut »), clé « demo:mode » de la table settings. Éteindre (ou rallumer) est
 * journalisé : journal de modération, avec le compte ; journal du hub, sans compte.
 *
 * Le mode ne montre rien dès qu'il existe une vraie base (non archivée) ou un caster public
 * configuré : il s'éteint alors de lui-même dans les faits, le réglage restant tel quel. Il ne montre
 * rien non plus à un propriétaire de bases (il ne voit que ses bases), ni quand la variable
 * d'environnement MH_MODE_DEMO vaut « 0 » (essais qui partent d'un hub vide sans démonstration).
 *
 * Les objets fictifs sont ajoutés, en mémoire, aux réponses de quelques routes lues par Vigie, juste
 * après leur gestionnaire (mh_demo_apres, appelé par le routeur) : bases, état de diffusion, données
 * en plus des bases, aperçu, rovers connectés, mouvement des rovers, carte, sessions en cours,
 * statistiques des rovers, trafic du réseau, rovers simultanés, fiche d'une base ou d'un rover
 * fictif. Rien n'est écrit en base ; la sourcetable, la configuration du caster, les casters publics,
 * les Stations, les exports CSV et RINEX ne passent jamais par ici.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_lieux.h"
#include "comptes.h"
#include "db.h"
#include "demo.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

#define CLE "demo:mode"

/* Variable d'environnement : « 0 » éteint le mode quel que soit le réglage (essais). */
static bool force_eteint(void)
{
	const char *v = getenv("MH_MODE_DEMO");
	return v && !strcmp(v, "0");
}

/* Taille du jeu fictif (banc de charge, demo.h) : variable de développement MH_MODE_DEMO_TAILLE
 * « bases,rovers » (par exemple « 10000,100000 »), lue une fois au démarrage, avant tout service ;
 * bornée à 20 000 bases et 200 000 rovers. Absente : 12 bases et 20 rovers. Aucun bouton dans Vigie. */
void mh_demo_demarrer(void)
{
	const char *v = getenv("MH_MODE_DEMO_TAILLE");
	if (!v || !*v)
		return;
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	if (mh_demo_taille_texte(v) != 0) {
		mh_warn("MH_MODE_DEMO_TAILLE=%s illisible (attendu « bases,rovers ») ou mémoire insuffisante : jeu par défaut", v);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &b);
	if (atexit(mh_demo_liberer) != 0)
		mh_warn("atexit refusé : jeu de démonstration non libéré à la sortie");
	mh_info("mode démonstration : jeu de %d bases et %d rovers fictifs (banc de charge), tiré en %.0f ms",
		mh_demo_nb_bases(), mh_demo_nb_rovers(),
		(double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6);
}

typedef struct {
	bool enabled;     /* réglage en vigueur */
	int origine;      /* 1 enregistré ; 0 absent (défaut) ; -3 illisible (défaut) */
	bool vraie_base;  /* au moins une base non archivée */
	bool caster_pub;  /* au moins un caster public configuré */
} mh_demo_situ;

/* 0 et la situation, ou -2 (base en échec). */
static int situation(mh_db *db, mh_demo_situ *s)
{
	*s = (mh_demo_situ){.enabled = true};
	const char *v[1] = {CLE};
	PGresult *q = mh_q(db,
			   "SELECT (SELECT value::text FROM settings WHERE key = $1),"
			   " EXISTS (SELECT 1 FROM bases WHERE state <> 'archived'),"
			   " EXISTS (SELECT 1 FROM public_casters WHERE desired_state <> 'absent')",
			   1, v, nullptr);
	int rc = -2;
	if (mh_db_ok(q) && PQntuples(q) == 1) {
		rc = 0;
		if (!PQgetisnull(q, 0, 0)) {
			json_t *j = json_loadb(PQgetvalue(q, 0, 0), (size_t)PQgetlength(q, 0, 0), 0, nullptr);
			json_t *e = json_object_get(j, "enabled");
			if (json_is_boolean(e)) {
				s->enabled = json_is_true(e);
				s->origine = 1;
			} else {
				s->origine = -3;
			}
			json_decref(j);
		}
		s->vraie_base = PQgetvalue(q, 0, 1)[0] == 't';
		s->caster_pub = PQgetvalue(q, 0, 2)[0] == 't';
	}
	PQclear(q);
	return rc;
}

/* Pourquoi le mode ne montre rien, ou nullptr s'il montre les objets fictifs. */
static const char *raison(const mh_demo_situ *s, mh_role role)
{
	if (force_eteint())
		return "environnement";
	if (!s->enabled)
		return "reglage_eteint";
	if (s->vraie_base)
		return "vraie_base";
	if (s->caster_pub)
		return "caster_public";
	if (role == MH_ROLE_OWNER)
		return "proprietaire";
	return nullptr;
}

static void repondre(mh_ctx *c, int m, const mh_demo_situ *s, mh_role role)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	const char *r = raison(s, role);
	json_t *doc = json_pack("{s:b, s:b, s:s, s:b, s:b, s:o, s:i, s:i}", "enabled", s->enabled, "default_enabled", 1,
				"origin", s->origine == 1 ? "reglage" : "defaut", "setting_unreadable", s->origine == -3,
				"active", r == nullptr, "reason", r ? json_string(r) : json_null(), "bases", mh_demo_nb_bases(),
				"rovers", mh_demo_nb_rovers());
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/demo/settings */
void mh_h_c_seul_demo_reglage_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		mh_demo_situ s;
		int m = situation(db, &s);
		repondre(c, m, &s, u.role);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/demo/settings : {enabled} (administrateur). */
void mh_h_c_seul_demo_reglage_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto user;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "DemoSettings", f, NF) != 0)
		goto user;
	mh_demo_situ avant;
	if (situation(db, &avant) == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto champs;
	}
	bool change = avant.origine != 1 || avant.enabled != f[EN].b;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto champs;
	}
	const char *v[2] = {CLE, f[EN].b ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && change) {
		char id[32], det[96];
		mh_i64s(u.id, id);
		snprintf(det, sizeof det, "{\"enabled\": %s, \"previous_enabled\": %s}", f[EN].b ? "true" : "false",
			 avant.enabled ? "true" : "false");
		const char *lv[5] = {id, "demo_mode_settings", CLE, "", det};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		PGresult *lr = mh_qt(db, SQL_MODERATION_LOG, 5, lv, nullptr, t);
		ok = mh_db_ok(lr);
		PQclear(lr);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto champs;
	}
	if (change)
		mh_info("mode démonstration : %s dans le back-office", f[EN].b ? "rallumé" : "éteint");
	mh_demo_situ apres;
	repondre(c, situation(db, &apres), &apres, u.role);
champs:
	mh_fields_free(f, NF);
user:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ ajout aux réponses */

typedef enum {
	R_BASES,
	R_BASE_UNE,
	R_LIVE,
	R_EXTRAS,
	R_APERCU,
	R_ROVERS,
	R_ROVER_UN,
	R_MOUVEMENT,
	R_CARTE,
	R_SESSIONS,
	R_STATS_ROVERS,
	R_RESEAU,
	R_SIMULTANES,
	R_PICS,
	R_DISTINCTS,
	R_CORRECTIONS,
	R_AUCUNE
} mh_demo_route;

static mh_demo_route quelle(const mh_route *r)
{
	static const struct {
		const char *nom;
		mh_demo_route k;
	} T[] = {{"bases::list", R_BASES},
		 {"bases::get_one", R_BASE_UNE},
		 {"c_seul::bases_live", R_LIVE},
		 {"c_seul::bases_extras", R_EXTRAS},
		 {"core::overview", R_APERCU},
		 {"rovers::list", R_ROVERS},
		 {"rovers::get_one", R_ROVER_UN},
		 {"c_seul::rovers_mouvement", R_MOUVEMENT},
		 {"ops::rovers_map", R_CARTE},
		 {"ops::sessions", R_SESSIONS},
		 {"rovers::stats", R_STATS_ROVERS},
		 {"ops::stats_network", R_RESEAU},
		 {"c_seul::corrections", R_CORRECTIONS},
		 {"c_seul::stats_concurrent", R_SIMULTANES},
		 {"c_seul::stats_peaks", R_PICS},
		 {"c_seul::stats_rovers_distinct", R_DISTINCTS}};
	if (!r || !r->rust || strcmp(r->method, "GET"))
		return R_AUCUNE;
	for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
		if (!strcmp(T[i].nom, r->rust))
			return T[i].k;
	return R_AUCUNE;
}

static void lieu(double lat, double lon, json_t **pays, json_t **reg, json_t **dep, char rid[16])
{
	mh_lieux_localiser(lat, lon, pays, reg, dep, rid);
}

bool mh_demo_actif(mh_ctx *c)
{
	if (force_eteint())
		return false;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return false;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return false;
	}
	mh_demo_situ s;
	bool actif = situation(db, &s) == 0 && raison(&s, u.role) == nullptr;
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
	return actif;
}

/* Nombre du document, ou `defaut`. */
static double nombre(const json_t *doc, const char *k, double defaut)
{
	const json_t *v = json_object_get(doc, k);
	return json_is_number(v) ? json_number_value(v) : defaut;
}

/* Document modifié (à envoyer), ou nullptr (réponse d'origine gardée). La réponse du contexte est
 * une réponse de travail : tout ce qui y est écrit (erreurs) est jeté par l'appelant. */
static json_t *ajouter(mh_ctx *c, mh_demo_route k, const char *corps, size_t n, int statut)
{
	json_t *doc = nullptr, *neuf = nullptr;
	if (!mh_demo_actif(c))
		return nullptr;
	int64_t t = (int64_t)time(nullptr);
	if (k == R_ROVER_UN || k == R_BASE_UNE) {
		if (statut != 404)
			return nullptr;
		size_t l = 0;
		const char *p = mh_param_len(c, k == R_ROVER_UN ? "id" : "mp", &l);
		if (!p || c->params_bad)
			return nullptr;
		if (k == R_BASE_UNE) {
			int i = mh_demo_base_mp(p, l);
			return i >= 0 && mh_demo_base_une(&neuf, i, t) == 0 ? neuf : nullptr;
		}
		char b[24];
		if (l == 0 || l >= sizeof b)
			return nullptr;
		memcpy(b, p, l);
		b[l] = 0;
		char *fin = nullptr;
		long long id = strtoll(b, &fin, 10);
		int i = fin && !*fin ? mh_demo_rover_id((int64_t)id) : -1;
		return i >= 0 && mh_demo_rover_fiche(&neuf, i, t) == 0 ? neuf : nullptr;
	}
	if (statut != 200 || !(doc = mh_json_parse_serde(corps, n)))
		return nullptr;
	int rc = -1;
	mh_qfield q[7] = {0};
	size_t nq = 0;
	switch (k) {
	case R_BASES: {
		/* Les droits ne portent que sur les bases réelles. */
		if (json_object_get(doc, "rights"))
			break;
		q[0] = (mh_qfield){.name = "origin", .type = MH_Q_STR};
		q[1] = (mh_qfield){.name = "state", .type = MH_Q_STR};
		q[2] = (mh_qfield){.name = "q", .type = MH_Q_STR};
		q[3] = (mh_qfield){.name = "qc", .type = MH_Q_BOOL};
		q[4] = (mh_qfield){.name = "bench", .type = MH_Q_STR};
		q[5] = (mh_qfield){.name = "limit", .type = MH_Q_I64};
		q[6] = (mh_qfield){.name = "offset", .type = MH_Q_I64};
		nq = 7;
		if (mh_query(c, q, nq) != 0)
			break;
		int64_t l = q[5].present ? q[5].i : 200, o = q[6].present ? q[6].i : 0;
		mh_demo_filtre f = {.origin = q[0].present ? q[0].s : nullptr,
				    .state = q[1].present ? q[1].s : nullptr,
				    .q = q[2].present ? q[2].s : nullptr,
				    .q_len = q[2].present ? q[2].len : 0,
				    .qc = q[3].present ? (q[3].b ? 1 : 0) : -1,
				    .bench = q[4].present,
				    .limit = l < 1 ? 1 : l > 2000 ? 2000 : l,
				    .offset = o < 0 ? 0 : o};
		rc = mh_demo_bases_liste(doc, t, &f);
		break;
	}
	case R_LIVE:
		q[0] = (mh_qfield){.name = "live", .type = MH_Q_BOOL};
		q[1] = (mh_qfield){.name = "origin", .type = MH_Q_STR};
		nq = 2;
		if (mh_query(c, q, nq) == 0)
			rc = mh_demo_bases_live(doc, t, q[0].present ? (q[0].b ? 1 : 0) : -1, q[1].present ? q[1].s : nullptr);
		break;
	case R_EXTRAS:
		q[0] = (mh_qfield){.name = "origin", .type = MH_Q_STR};
		q[1] = (mh_qfield){.name = "situation", .type = MH_Q_STR};
		q[2] = (mh_qfield){.name = "alt_min", .type = MH_Q_F64};
		q[3] = (mh_qfield){.name = "alt_max", .type = MH_Q_F64};
		q[4] = (mh_qfield){.name = "region", .type = MH_Q_STR};
		nq = 5;
		/* Filtres de situation, de hauteur ou de région : réponse d'origine (aucune base fictive). */
		if (mh_query(c, q, nq) == 0 && !q[1].present && !q[2].present && !q[3].present && !q[4].present)
			rc = mh_demo_bases_extras(doc, q[0].present ? q[0].s : nullptr, lieu);
		break;
	case R_APERCU:
		rc = mh_demo_overview(doc, t);
		break;
	case R_ROVERS:
		rc = mh_demo_rovers_liste(doc, t);
		break;
	case R_MOUVEMENT:
		rc = mh_demo_rovers_mouvement(doc, t);
		break;
	case R_CARTE:
		q[0] = (mh_qfield){.name = "kind", .type = MH_Q_STR};
		nq = 1;
		if (mh_query(c, q, nq) == 0)
			rc = mh_demo_carte(doc, t, !(q[0].present && !strcmp(q[0].s, "base")));
		break;
	case R_SESSIONS:
		q[0] = (mh_qfield){.name = "active", .type = MH_Q_BOOL};
		q[1] = (mh_qfield){.name = "kind", .type = MH_Q_STR};
		q[2] = (mh_qfield){.name = "mountpoint", .type = MH_Q_STR};
		q[3] = (mh_qfield){.name = "limit", .type = MH_Q_I64};
		nq = 4;
		if (mh_query(c, q, nq) != 0)
			break;
		if ((q[0].present && !q[0].b) || (q[1].present && strcmp(q[1].s, "client"))) {
			rc = 1; /* sessions terminées ou d'un autre genre : aucune session fictive */
			break;
		}
		{
			int64_t l = q[3].present ? q[3].i : 500;
			rc = mh_demo_sessions(doc, t, q[2].present ? q[2].s : nullptr, q[2].present ? q[2].len : 0,
					      l < 1 ? 1 : l > 5000 ? 5000 : l);
		}
		break;
	case R_STATS_ROVERS:
		if (!json_is_null(json_object_get(doc, "mountpoint"))) {
			rc = 1;
			break;
		}
		{
			double j = nombre(doc, "days", 0.0), h = nombre(doc, "window_hours", 0.0);
			rc = mh_demo_rovers_stats(doc, t, j > 0 ? j * 24.0 : h > 0 ? h : 24.0);
		}
		break;
	case R_CORRECTIONS:
		rc = mh_demo_corrections(doc);
		break;
	case R_RESEAU:
		rc = mh_demo_reseau(doc, t, (int64_t)nombre(doc, "hours", 24.0));
		break;
	case R_SIMULTANES:
		if (!json_is_null(json_object_get(doc, "mountpoint"))) {
			rc = 1;
			break;
		}
		rc = mh_demo_simultanes(doc, t, (int64_t)nombre(doc, "hours", 24.0), (int64_t)nombre(doc, "step_min", 1.0));
		break;
	case R_PICS:
	case R_DISTINCTS:
		if (!json_is_null(json_object_get(doc, "mountpoint"))) {
			rc = 1;
			break;
		}
		{
			int64_t j = (int64_t)nombre(doc, "days", 30.0);
			rc = k == R_PICS ? mh_demo_pics(doc, t, j) : mh_demo_distincts(doc, t, j);
		}
		break;
	default:
		break;
	}
	mh_qfields_free(q, nq);
	if (rc != 0) {
		json_decref(doc);
		return nullptr;
	}
	return doc;
}

/* ------------------------------------------------------------------ réductions (grand réseau)
 *
 * Paramètres facultatifs PROPRES AU HUB C, pour qu'une page de Vigie ne lise que ce dont elle a besoin
 * sur un grand réseau (banc de charge, docs/hub-c/banc-demo-charge.md) ; absents, la réponse est la
 * même qu'avant, au caractère près (parité avec le Rust, qui les ignore) ; appliqués que le mode
 * démonstration montre quelque chose ou non :
 *   GET /api/v1/bases-live?mountpoints=A,B      seulement ces bases dans « items » (comptes inchangés)
 *   GET /api/v1/bases-extras?mountpoints=A,B    seulement ces bases dans « items »
 *   GET /api/v1/rovers/map?kind=base            seulement les bases (aucun rover)
 *   GET /api/v1/rovers/map?kind=base&max=N      au-delà de N bases : aucune, et « bases_total » (N <= 5000)
 */

/* Vrai si mp est dans la liste « A,B,C » (n octets). */
static bool dans_liste(const char *mp, const char *l, size_t n)
{
	size_t m = strlen(mp);
	for (size_t i = 0; i <= n;) {
		size_t j = i;
		while (j < n && l[j] != ',')
			j++;
		if (j - i == m && !memcmp(l + i, mp, m))
			return true;
		i = j + 1;
	}
	return false;
}

/* Réduit doc selon les paramètres ; 0 (rien à réduire), 1 (réduit), -1 (mémoire ou forme inattendue). */
static int reduire(mh_ctx *c, mh_demo_route k, json_t *doc)
{
	mh_qfield q[2] = {0};
	size_t nq = 0;
	int rc = 0;
	if (k == R_LIVE || k == R_EXTRAS) {
		q[0] = (mh_qfield){.name = "mountpoints", .type = MH_Q_STR};
		nq = 1;
		if (mh_query(c, q, nq) != 0 || !q[0].present)
			goto fin;
		json_t *items = json_object_get(doc, "items"), *garde = json_array();
		size_t i;
		json_t *x;
		rc = json_is_array(items) && garde ? 1 : -1;
		json_array_foreach(items, i, x)
		{
			const char *mp = json_string_value(json_object_get(x, "mountpoint"));
			if (rc == 1 && mp && dans_liste(mp, q[0].s, q[0].len) && json_array_append(garde, x) != 0)
				rc = -1;
		}
		if (rc == 1 && json_object_set_new(doc, "items", garde) != 0)
			rc = -1;
		else if (rc != 1)
			json_decref(garde);
	} else if (k == R_CARTE) {
		q[0] = (mh_qfield){.name = "kind", .type = MH_Q_STR};
		q[1] = (mh_qfield){.name = "max", .type = MH_Q_I64};
		nq = 2;
		if (mh_query(c, q, nq) != 0 || !q[0].present || strcmp(q[0].s, "base"))
			goto fin;
		json_t *f = json_object_get(doc, "features"), *garde = json_array();
		size_t i;
		json_t *x;
		rc = json_is_array(f) && garde ? 1 : -1;
		json_array_foreach(f, i, x)
		{
			const char *kd = json_string_value(json_object_get(json_object_get(x, "properties"), "kind"));
			if (rc == 1 && kd && !strcmp(kd, "base") && json_array_append(garde, x) != 0)
				rc = -1;
		}
		if (rc == 1 && q[1].present) {
			int64_t m = q[1].i < 0 ? 0 : q[1].i > 5000 ? 5000 : q[1].i;
			int64_t n = (int64_t)json_array_size(garde);
			if (json_object_set_new(doc, "bases_total", json_integer(n)) != 0 ||
			    json_object_set_new(doc, "truncated", json_boolean(n > m)) != 0 ||
			    (n > m && json_array_clear(garde) != 0))
				rc = -1;
		}
		if (rc == 1 && json_object_set_new(doc, "features", garde) != 0)
			rc = -1;
		else if (rc != 1)
			json_decref(garde);
	}
fin:
	mh_qfields_free(q, nq);
	return rc;
}

/* Appelé par le routeur après chaque gestionnaire. */
void mh_demo_apres(mh_ctx *c, const mh_route *r)
{
	mh_demo_route k = quelle(r);
	if (k == R_AUCUNE || c->resp.body_ref || c->wait_state || c->body_deferred)
		return;
	int statut = c->resp.status;
	if (statut != 200 && !(statut == 404 && (k == R_ROVER_UN || k == R_BASE_UNE)))
		return;
	/* Réponse de travail : l'originale est gardée telle quelle si rien n'est ajouté ni réduit. */
	mh_resp sauve = c->resp;
	c->resp = (mh_resp){0};
	mh_buf_init(&c->resp.headers, sauve.headers.max);
	mh_buf_init(&c->resp.body, sauve.body.max);
	json_t *neuf = force_eteint() ? nullptr : ajouter(c, k, sauve.body.data ? sauve.body.data : "", sauve.body.len, statut);
	if (k == R_LIVE || k == R_EXTRAS || k == R_CARTE) {
		json_t *doc = neuf ? neuf : statut == 200 ? mh_json_parse_serde(sauve.body.data ? sauve.body.data : "", sauve.body.len) : nullptr;
		int rr = doc ? reduire(c, k, doc) : 0;
		if (rr == 1 && !neuf)
			neuf = doc;
		else if (rr == -1) {
			/* Mémoire : réponse d'origine (sans ajout ni réduction). */
			json_decref(doc);
			neuf = nullptr;
		} else if (doc != neuf)
			json_decref(doc);
	}
	mh_buf_free(&c->resp.headers);
	mh_buf_free(&c->resp.body);
	c->resp = sauve;
	if (neuf)
		mh_resp_json(c, 200, neuf);
}

/* Le mode se montre-t-il à ce compte ? 1 oui, 0 non, -2 base en échec. Pour les routes du VBS
 * fictif (routes_demo_vbs.c). */
int mh_demo_montre(mh_db *db, const mh_user *u)
{
	mh_demo_situ s;
	if (situation(db, &s) != 0)
		return -2;
	return raison(&s, u->role) == nullptr ? 1 : 0;
}

/* Vigie précise qu’une action a été demandée depuis la vue d’exploitation. Le mode
 * peut changer entre le rendu et le clic (autre onglet, autre administrateur).
 * La condition est supplémentaire aux contrôles de droits usuels. Les outils qui
 * administrent explicitement le VBS hors de Vigie gardent le contrat de l’API. */
bool mh_vbs_exploitation(mh_ctx *c, mh_db *db, const mh_user *u)
{
	if (!mh_header_str(c, "x-vigie-vbs"))
		return true;
	int m = mh_demo_montre(db, u);
	if (m == 0)
		return true;
	if (m < 0)
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	else
		mh_api_error(c, MH_E_CONFLICT, nullptr, "Démonstration active. Actualisez la page VBS.", 0);
	return false;
}
