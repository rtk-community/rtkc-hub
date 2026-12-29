/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * « Bases couvertes » (Réseau › Météo et ionosphère), PROPRE AU HUB C (routes « c_seul:: » ; le hub Rust
 * répond 404). Partie pure : meteo_bases.h.
 *
 *   GET  /api/v1/meteo/bases?limit=1..500&after=MP&without_consent=true
 *        équipe : combien de bases sont couvertes, lesquelles, et la dernière valeur DÉJÀ GARDÉE de chacune.
 *        LECTURE PURE : aucun appel sortant, aucune purge, aucune écriture (au contraire de
 *        GET /api/v1/bases/{mp}/meteo, qui peut interroger la source). Une base sans accord sort avec
 *        « latest » nul, même si sa case a des valeurs grâce à une voisine. Avec le serveur météo inclus dans
 *        le hub, aucun accord n'est requis (« consent_required » faux) : toute base avec une position est
 *        couverte. Aucune position ni case n'est
 *        rendue. Les comptes portent toujours sur tout le hub ; la liste est rendue par pages de 500 bases
 *        au plus (« next » : valeur de « after » pour la suite, nul à la fin).
 *   POST /api/v1/meteo/accord/rappel
 *        administrateur : UN courriel par propriétaire qui a au moins une base sans accord, quel que soit le
 *        nombre de ses bases. Ce n'est pas un accord, et la route n'en crée aucun : le courriel mène à la page
 *        Bases. Sans objet (409) avec le serveur météo inclus. Respecte le réglage « Prévenir le propriétaire » (éteint d'origine : 403). Un rappel au plus par
 *        propriétaire tous les 7 jours. L'envoi continue après la réponse (202), un seul à la fois.
 *
 * Trace d'un rappel : une ligne du journal des actions (moderation_log, « meteo_accord_rappel ») avec les
 * numéros de compte et le nombre de bases, jamais d'adresse. Elle est écrite AVANT l'envoi, sous un verrou
 * propre au propriétaire (deux demandes simultanées n'envoient pas deux courriels), et retirée si l'envoi
 * échoue. Arrêt du hub pendant un envoi : le courriel en cours se termine, aucun autre ne part, et ceux qui
 * restent sont toujours dus. Cette trace porte la limite des 7 jours : si l'administrateur garde le journal moins longtemps,
 * la limite ne pourrait plus être tenue et le rappel est refusé.
 */
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_journal.h"
#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "fond.h"
#include "log.h"
#include "mail.h"
#include "meteo_bases.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_meteo_commun.h"

#include "mh_common.h"

enum { PAGE_MAX = 500, ECHECS_DE_SUITE_MAX = 3 };

/* Bases locales en service, avec leur accord (s.key non nul) : $1 est le préfixe des accords. */
#define SQL_LOCALES                                                                                                    \
	" FROM bases b LEFT JOIN settings s ON s.key = $1 || b.mountpoint AND s.value = '{\"enabled\": true}'::jsonb"  \
	" WHERE b.origin = 'local' AND b.state <> 'archived'"
/* Propriétaires à qui la page Bases aurait quelque chose à proposer : une base sans accord et avec une
 * position (sans position, l'accord ne servirait à rien et la page ne le propose pas). */
#define SQL_SANS_ACCORD SQL_LOCALES " AND s.key IS NULL AND b.lat IS NOT NULL AND b.lon IS NOT NULL"
#define SQL_JOIGNABLE "u.kind = 'human' AND NOT u.disabled AND position('@' in coalesce(u.email, '')) > 1"

/* ------------------------------------------------------------------ rappel : état de l'envoi en cours */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
typedef struct {
	bool en_cours, fait;
	int64_t t; /* fin du dernier envoi */
	uint32_t envoyes, echecs;
} envoi_etat;
static envoi_etat g_envoi; /* depuis le démarrage du hub seulement */

static bool envoi_reserver(void)
{
	pthread_mutex_lock(&g_mu);
	bool libre = !g_envoi.en_cours;
	g_envoi.en_cours = true;
	pthread_mutex_unlock(&g_mu);
	return libre;
}

static void envoi_abandonner(void)
{
	pthread_mutex_lock(&g_mu);
	g_envoi.en_cours = false;
	pthread_mutex_unlock(&g_mu);
}

typedef struct {
	int64_t proprietaires; /* avec au moins une base à proposer */
	int64_t joignables;    /* compte actif, avec une adresse */
	int64_t dus;	       /* joignables, sans rappel depuis 7 jours */
	int64_t attente_s;     /* avant que le premier redevienne dû, si aucun ne l'est */
	const char *bloque;    /* ce qui empêche l'envoi maintenant, ou nul */
	const char *texte;     /* le même en clair, pour le refus */
	envoi_etat envoi;      /* relevé AVANT les comptes : un envoi qui finit entre les deux reste dit « en cours » */
	mh_api_err err;
} rappel_etat;

/* Peut-on prévenir les propriétaires maintenant ? 0, ou -1 (base en échec). */
static int rappel_lire(mh_ctx *c, mh_db *db, const mh_meteo_reglage *g, rappel_etat *e)
{
	*e = (rappel_etat){.err = MH_E_CONFLICT};
	pthread_mutex_lock(&g_mu);
	e->envoi = g_envoi;
	pthread_mutex_unlock(&g_mu);
	mh_bases_reglages reg;
	bool ill1, ill2;
	mh_conservation cons;
	int32_t plafond;
	char err[256], js[16];
	if (mh_bases_reglages_charger(db, &reg, &ill1) != 0 ||
	    mh_db_conservation(db, c->app->cfg.retention_days, &cons, &plafond, &ill2, err, sizeof err) != 0)
		return -1;
	snprintf(js, sizeof js, "%d", MH_MBASES_RAPPEL_JOURS);
	const char *v[2] = {MH_METEO_CLE_ACCORD, js};
	PGresult *r = mh_q(db,
			   /* Le journal des actions est regroupé UNE fois, pas parcouru pour chaque propriétaire. */
			   "WITH d AS MATERIALIZED (SELECT m.target, max(m.at) AS dernier FROM moderation_log m"
			   "   WHERE m.action = 'meteo_accord_rappel' AND m.at > now() - make_interval(days => $2::int)"
			   "   GROUP BY m.target)"
			   " SELECT count(*), count(*) FILTER (WHERE p.joignable),"
			   " count(*) FILTER (WHERE p.joignable AND p.dernier IS NULL),"
			   " coalesce(ceil(extract(epoch FROM min(p.dernier) FILTER (WHERE p.joignable)"
			   "   + make_interval(days => $2::int) - now())), 0)::bigint"
			   " FROM (SELECT " SQL_JOIGNABLE " AS joignable, d.dernier"
			   "  FROM users u LEFT JOIN d ON d.target = u.id::text WHERE EXISTS (SELECT 1" SQL_SANS_ACCORD " AND b.owner_id = u.id)) p",
			   2, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		return -1;
	}
	e->proprietaires = mh_db_i64(r, 0, 0);
	e->joignables = mh_db_i64(r, 0, 1);
	e->dus = mh_db_i64(r, 0, 2);
	e->attente_s = e->dus ? 0 : mh_db_i64(r, 0, 3);
	PQclear(r);
	const char *absente = mh_meteo_absente(g);
	if (absente) {
		e->bloque = "source";
		e->texte = absente;
	} else if (!mh_meteo_accord_requis(g)) {
		e->bloque = "local";
		e->texte = "rien à demander : la météo vient du serveur inclus dans le hub, aucune position ne sort";
	} else if (!reg.notify_owner) {
		e->bloque = "notify_off";
		e->err = MH_E_DISABLED;
		e->texte = "« Prévenir le propriétaire » est désactivé sur ce hub (Système › Données)";
	} else if (!c->app->cfg.smtp_url || !c->app->cfg.smtp_from) {
		e->bloque = "mail";
		e->texte = "le courriel du hub n'est pas réglé (SMTP_URL, SMTP_FROM)";
	} else if (cons.plafond < MH_MBASES_RAPPEL_JOURS) {
		e->bloque = "retention";
		e->texte = "le journal des actions est gardé moins de 7 jours : la limite d'un rappel tous les 7 jours ne pourrait pas être tenue";
	} else if (e->envoi.en_cours) {
		e->bloque = "sending";
		e->texte = "un envoi de rappels est déjà en cours";
	} else if (e->joignables == 0) {
		e->bloque = "nobody";
		e->texte = "aucun propriétaire à prévenir (aucune base sans accord dont le propriétaire a une adresse de courriel)";
	} else if (e->dus == 0) {
		e->bloque = "recent";
		e->err = MH_E_TOO_MANY;
	}
	return 0;
}

static json_t *rappel_vue(const rappel_etat *e)
{
	const envoi_etat *s = &e->envoi;
	json_t *dernier = s->fait ? json_pack("{s:I, s:i, s:i}", "at", (json_int_t)s->t, "sent", (int)s->envoyes, "failed", (int)s->echecs)
				  : json_null();
	return json_pack("{s:I, s:I, s:I, s:I, s:i, s:s?, s:b, s:o}", "owners", (json_int_t)e->proprietaires, "reachable",
			 (json_int_t)e->joignables, "due", (json_int_t)e->dus, "next_in_s", (json_int_t)e->attente_s,
			 "interval_days", MH_MBASES_RAPPEL_JOURS, "blocked", e->bloque, "sending", s->en_cours, "last", dernier);
}

/* ------------------------------------------------------------------ GET /api/v1/meteo/bases */

typedef struct {
	const char *mp; /* dans le résultat gardé */
	bool accord, proprietaire, position;
	bool permise; /* accord donné, ou source incluse dans le hub */
	mh_meteo_cellule c;
} ligne;

/* Dernière valeur gardée (jamais rejetée) des bases permises de la page. */
static PGresult *valeurs(mh_db *db, const char *module, const ligne *v, const size_t *page, size_t n)
{
	mh_buf la, lo, ix;
	mh_buf_init(&la, 0);
	mh_buf_init(&lo, 0);
	mh_buf_init(&ix, 0);
	mh_buf_putc(&la, '{');
	mh_buf_putc(&lo, '{');
	mh_buf_putc(&ix, '{');
	bool un = false;
	for (size_t i = 0; i < n; i++) {
		const ligne *l = &v[page[i]];
		if (!l->permise || !l->position)
			continue;
		char a[16], o[16], k[24];
		mh_meteo_cd_texte(l->c.lat_cd, a);
		mh_meteo_cd_texte(l->c.lon_cd, o);
		snprintf(k, sizeof k, "%zu", i);
		if (un) {
			mh_buf_putc(&la, ',');
			mh_buf_putc(&lo, ',');
			mh_buf_putc(&ix, ',');
		}
		un = true;
		mh_buf_puts(&la, a);
		mh_buf_puts(&lo, o);
		mh_buf_puts(&ix, k);
	}
	mh_buf_puts(&la, "}");
	mh_buf_puts(&lo, "}");
	mh_buf_puts(&ix, "}");
	mh_buf_putc(&la, 0);
	mh_buf_putc(&lo, 0);
	mh_buf_putc(&ix, 0);
	PGresult *r = nullptr;
	if (!mh_buf_failed(&la) && !mh_buf_failed(&lo) && !mh_buf_failed(&ix)) {
		const char *p[4] = {module, la.data, lo.data, ix.data};
		r = mh_q(db,
			 "SELECT d.i, o.t, o.p_hpa, o.t_c, o.rh_pct"
			 " FROM unnest($2::numeric[], $3::numeric[], $4::int[]) AS d(la, lo, i)"
			 " CROSS JOIN LATERAL (SELECT extract(epoch FROM m.t_valid)::bigint AS t, m.p_hpa, m.t_c, m.rh_pct"
			 "  FROM meteo_obs m WHERE m.source = $1 AND m.cell_lat = d.la AND m.cell_lon = d.lo AND m.qualite < 2"
			 "  ORDER BY m.t_valid DESC LIMIT 1) o ORDER BY d.i",
			 4, p, nullptr);
	}
	mh_buf_free(&la);
	mh_buf_free(&lo);
	mh_buf_free(&ix);
	return r;
}

static json_t *reel(const PGresult *r, int i, int col)
{
	return PQgetisnull(r, i, col) ? json_null() : json_real(strtod(PQgetvalue(r, i, col), nullptr));
}

void mh_h_c_seul_meteo_bases(mh_ctx *c)
{
	mh_user u;
	mh_db *db = mh_meteo_entree(c, &u, false);
	if (!db)
		return;
	enum { LIMITE, APRES, SANS, NQ };
	mh_qfield q[NQ] = {[LIMITE] = {.name = "limit", .type = MH_Q_I64},
			   [APRES] = {.name = "after", .type = MH_Q_STR},
			   [SANS] = {.name = "without_consent", .type = MH_Q_BOOL}};
	PGresult *r = nullptr, *val = nullptr;
	ligne *v = nullptr;
	mh_meteo_cellule *cel = nullptr;
	mh_mbases_case *cases = nullptr;
	size_t *page = nullptr;
	json_t *liste = nullptr;
	if (mh_query_deny(c, q, NQ) != 0)
		goto out;
	if (q[LIMITE].present && (q[LIMITE].i < 1 || q[LIMITE].i > PAGE_MAX)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "limit : de 1 à 500", 0);
		goto out;
	}
	size_t limite = q[LIMITE].present ? (size_t)q[LIMITE].i : PAGE_MAX;
	bool filtre = q[SANS].present && q[SANS].b;
	mh_meteo_reglage g;
	rappel_etat rap;
	if (mh_meteo_reglage_charger(db, &g) != 0 || rappel_lire(c, db, &g, &rap) != 0)
		goto interne;
	const char *absente = mh_meteo_absente(&g);
	int rang = g.module[0] ? mh_meteo_module_rang(g.module) : -1;
	bool requis = mh_meteo_accord_requis(&g);
	uint32_t quota = rang >= 0 ? mh_meteo_quota_jour(&g, rang) : 0;
	uint32_t cases_max = rang >= 0 ? mh_mbases_cases_max(quota) : 0;

	const char *p[1] = {MH_METEO_CLE_ACCORD};
	r = mh_q(db, "SELECT count(*) FROM bases WHERE origin <> 'local' AND state <> 'archived'", 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		goto interne;
	int64_t distantes = mh_db_i64(r, 0, 0);
	PQclear(r);
	/* Ordre des octets : celui de strcmp, pour la pagination. */
	r = mh_q(db,
		 "SELECT b.mountpoint, b.lat, b.lon, b.owner_id IS NOT NULL, s.key IS NOT NULL" SQL_LOCALES
		 " ORDER BY b.mountpoint COLLATE \"C\"",
		 1, p, nullptr);
	if (!mh_db_ok(r))
		goto interne;
	size_t n = (size_t)PQntuples(r);
	v = calloc(n + 1, sizeof *v);
	cel = calloc(n + 1, sizeof *cel);
	page = calloc(limite, sizeof *page);
	if (!v || !cel || !page)
		goto interne;
	size_t accords = 0, sans_proprio = 0, couvertes = 0;
	for (size_t i = 0; i < n; i++) {
		int k = (int)i;
		v[i].mp = PQgetvalue(r, k, 0);
		v[i].proprietaire = mh_db_bool(r, k, 3);
		v[i].accord = mh_db_bool(r, k, 4);
		v[i].position = !PQgetisnull(r, k, 1) && !PQgetisnull(r, k, 2) &&
				mh_meteo_cellule_de(strtod(PQgetvalue(r, k, 1), nullptr), strtod(PQgetvalue(r, k, 2), nullptr),
						    g.grille_cd, &v[i].c);
		accords += v[i].accord;
		sans_proprio += !v[i].proprietaire;
		v[i].permise = v[i].accord || !requis;
		if (v[i].permise && v[i].position)
			cel[couvertes++] = v[i].c;
	}
	size_t ncases = 0, servies = 0;
	if (mh_mbases_cases(cel, couvertes, absente ? 0 : cases_max, &cases, &ncases) != 0)
		goto interne;
	for (size_t i = 0; i < ncases; i++)
		servies += cases[i].servie;

	size_t np = 0, total = 0;
	bool suite = false;
	for (size_t i = 0; i < n; i++) {
		if (filtre && v[i].permise)
			continue;
		total++;
		if (q[APRES].present && strcmp(v[i].mp, q[APRES].s) <= 0)
			continue;
		if (np < limite)
			page[np++] = i;
		else
			suite = true;
	}
	if (!absente) {
		val = valeurs(db, g.module, v, page, np);
		if (!mh_db_ok(val))
			goto interne;
	}
	int64_t now = (int64_t)time(nullptr);
	liste = json_array();
	int kv = 0;
	for (size_t i = 0; liste && i < np; i++) {
		const ligne *l = &v[page[i]];
		const mh_mbases_case *cs = l->permise && l->position ? mh_mbases_trouver(cases, ncases, &l->c) : nullptr;
		json_t *dernier = json_null(), *vieux = json_null();
		const char *raison = absente;
		if (!raison && !l->permise)
			raison = l->proprietaire ? "pas d'accord pour cette base" : "base sans propriétaire : personne ne peut donner l'accord";
		else if (!raison && !l->position)
			raison = "position de la base inconnue";
		else if (!raison) {
			raison = "aucune valeur reçue";
			if (kv < PQntuples(val) && mh_db_i64(val, kv, 0) == (int64_t)i) {
				int64_t t = mh_db_i64(val, kv, 1);
				if (now - t <= (int64_t)g.age_max_s) {
					raison = nullptr;
					dernier = json_pack("{s:I, s:I, s:o, s:o, s:o}", "t_valid", (json_int_t)t, "age_s",
							    (json_int_t)(now - t), "p_hpa", reel(val, kv, 2), "t_c", reel(val, kv, 3),
							    "rh_pct", reel(val, kv, 4));
				} else {
					raison = "valeur plus vieille que l'âge maximal";
					vieux = json_integer((json_int_t)(now - t));
				}
				kv++;
			}
		}
		json_t *b = json_pack("{s:s, s:b, s:b, s:b, s:b, s:o, s:o, s:s?}", "mountpoint", l->mp, "consent", l->accord,
				      "has_owner", l->proprietaire, "has_position", l->position, "served", cs && cs->servie, "latest",
				      dernier, "stale_age_s", vieux, "reason", raison);
		if (!b || json_array_append_new(liste, b) != 0) {
			json_decref(liste);
			liste = nullptr;
		}
	}
	if (!liste)
		goto interne;
	json_t *comptes = json_pack("{s:I, s:I, s:I, s:I, s:I, s:I, s:I}", "local", (json_int_t)n, "remote", (json_int_t)distantes,
				    "consent", (json_int_t)accords, "covered", (json_int_t)couvertes, "no_owner",
				    (json_int_t)sans_proprio, "cells", (json_int_t)ncases, "cells_served", (json_int_t)servies);
	json_t *doc = json_pack("{s:b, s:b, s:b, s:o, s:f, s:o, s:I, s:o, s:o, s:i, s:o, s:I, s:o, s:o, s:o}", "enabled",
				absente == nullptr, "local", !requis, "consent_required", requis, "module", g.module[0] ? json_string(g.module) : json_null(), "grid_deg", (double)g.grille_cd / 100.0,
				"counts", comptes, "calls_per_day_needed", (json_int_t)mh_mbases_appels_jour(ncases), "daily_quota",
				rang >= 0 ? json_integer(quota) : json_null(), "cells_max",
				rang >= 0 ? json_integer(cases_max) : json_null(), "cadence_s", MH_MBASES_CADENCE_S, "bases", liste,
				"total", (json_int_t)total, "next", suite ? json_string(v[page[np - 1]].mp) : json_null(), "reminder",
				rappel_vue(&rap), "attribution", mh_meteo_attribution(&g));
	liste = nullptr;
	if (!doc)
		goto interne;
	mh_resp_json(c, 200, doc);
	goto out;
interne:
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	json_decref(liste);
	free(page);
	free(cases);
	free(cel);
	free(v);
	PQclear(val);
	PQclear(r);
	mh_qfields_free(q, NQ);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ POST /api/v1/meteo/accord/rappel */

typedef struct {
	int64_t acteur;
	size_t n;
	int64_t ids[]; /* comptes des propriétaires ; leur adresse n'est lue qu'au moment d'écrire à chacun */
} travail;

typedef enum { UN_ENVOYE, UN_PASSE, UN_ECHEC, UN_ARRET } un_res;

/* Un propriétaire : trace réservée (s'il est toujours concerné et sans rappel depuis 7 jours), puis envoi. */
static un_res prevenir(mh_app *app, int64_t acteur, int64_t id)
{
	mh_db *db = mh_db_acquire(app->db, 10000);
	if (!db)
		return UN_ECHEC;
	un_res res = UN_ECHEC;
	char as[32], ids[32], js[16], trace[32] = "", *email = nullptr;
	uint64_t bases = 0;
	mh_buf objet, corps;
	mh_buf_init(&objet, 0);
	mh_buf_init(&corps, 0);
	mh_i64s(acteur, as);
	mh_i64s(id, ids);
	snprintf(js, sizeof js, "%d", MH_MBASES_RAPPEL_JOURS);
	mh_bases_reglages reg;
	bool illisible;
	mh_meteo_reglage g;
	/* Réglage éteint pendant l'envoi, ou accord devenu sans objet : on s'arrête là. */
	if (mh_bases_reglages_charger(db, &reg, &illisible) != 0 || mh_meteo_reglage_charger(db, &g) != 0)
		goto out;
	if (!reg.notify_owner || mh_meteo_absente(&g) || !mh_meteo_accord_requis(&g)) {
		res = UN_ARRET;
		goto out;
	}
	if (mh_db_begin(db) != 0)
		goto out;
	const char *vk[1] = {ids};
	PGresult *k = mh_q(db, "SELECT pg_advisory_xact_lock(hashtextextended('meteo_accord_rappel:' || $1, 0))", 1, vk, nullptr);
	bool ok = mh_db_ok(k);
	PQclear(k);
	const char *v[4] = {MH_METEO_CLE_ACCORD, as, ids, js};
	PGresult *r = ok ? mh_q(db,
				"WITH p AS (SELECT u.id, u.email, (SELECT count(*)" SQL_SANS_ACCORD " AND b.owner_id = u.id) AS n"
				"   FROM users u WHERE u.id = $3::bigint AND " SQL_JOIGNABLE "),"
				" l AS (INSERT INTO moderation_log (actor, action, target, details)"
				"   SELECT NULLIF($2::bigint, 0), 'meteo_accord_rappel', p.id::text, jsonb_build_object('bases', p.n) FROM p"
				"   WHERE p.n > 0 AND NOT EXISTS (SELECT 1 FROM moderation_log m WHERE m.action = 'meteo_accord_rappel'"
				"     AND m.target = p.id::text AND m.at > now() - make_interval(days => $4::int))"
				"   RETURNING id)"
				" SELECT l.id, p.n, p.email FROM l, p",
				4, v, nullptr)
			 : nullptr;
	if (!mh_db_ok(r) || mh_db_commit(db) != 0) {
		PQclear(r);
		mh_db_rollback(db);
		goto out;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		res = UN_PASSE; /* accord donné entre-temps, compte fermé, ou déjà prévenu */
		goto out;
	}
	snprintf(trace, sizeof trace, "%s", PQgetvalue(r, 0, 0));
	bases = (uint64_t)mh_db_i64(r, 0, 1);
	email = strdup(PQgetvalue(r, 0, 2));
	PQclear(r);
	/* La connexion à la base n'est pas gardée pendant le dialogue SMTP. */
	mh_db_release(app->db, db);
	db = nullptr;
	if (email && mh_mbases_courriel(bases, app->cfg.public_url, &objet, &corps) == 0 &&
	    mh_mail_send(&app->cfg, email, objet.data, corps.data) == 0) {
		res = UN_ENVOYE;
		goto out;
	}
	db = mh_db_acquire(app->db, 10000);
	const char *vd[1] = {trace};
	PGresult *d = db ? mh_q(db, "DELETE FROM moderation_log WHERE id = $1::bigint AND action = 'meteo_accord_rappel'", 1, vd, nullptr)
			 : nullptr;
	if (!mh_db_ok(d))
		mh_warn("météo : rappel non envoyé au compte n° %s, trace réservée non retirée", ids);
	PQclear(d);
out:
	free(email);
	mh_buf_free(&objet);
	mh_buf_free(&corps);
	if (db)
		mh_db_release(app->db, db);
	return res;
}

static void envoyer(mh_app *app, void *arg)
{
	const travail *t = arg;
	uint32_t envoyes = 0, echecs = 0, de_suite = 0;
	size_t i = 0;
	/* Arrêt du hub : on s'arrête entre deux propriétaires, jamais entre une trace et son courriel. */
	for (; i < t->n && !mh_fond_arret_demande(); i++) {
		un_res r = prevenir(app, t->acteur, t->ids[i]);
		if (r == UN_ARRET)
			break;
		if (r == UN_ENVOYE) {
			envoyes++;
			de_suite = 0;
		} else if (r == UN_ECHEC) {
			echecs++;
			/* Serveur de courriel en panne : on n'insiste pas ; ceux qui restent sont toujours dus. */
			if (++de_suite >= ECHECS_DE_SUITE_MAX)
				break;
		}
	}
	mh_info("météo : rappel d'accord demandé par le compte n° %" PRId64 " : %" PRIu32 " propriétaire(s) prévenu(s), %" PRIu32 " échec(s)",
		t->acteur, envoyes, echecs);
	if (i < t->n && mh_fond_arret_demande())
		mh_info("météo : rappel d'accord interrompu par l'arrêt du hub, %zu propriétaire(s) pas encore prévenu(s)", t->n - i);
	pthread_mutex_lock(&g_mu);
	g_envoi = (envoi_etat){.fait = true, .t = (int64_t)time(nullptr), .envoyes = envoyes, .echecs = echecs};
	pthread_mutex_unlock(&g_mu);
}

void mh_h_c_seul_meteo_accord_rappel(mh_ctx *c)
{
	mh_user u;
	mh_db *db = mh_meteo_entree(c, &u, true);
	if (!db)
		return;
	mh_meteo_reglage g;
	rappel_etat e;
	PGresult *r = nullptr;
	travail *t = nullptr;
	if (mh_meteo_reglage_charger(db, &g) != 0 || rappel_lire(c, db, &g, &e) != 0)
		goto interne;
	if (e.bloque) {
		mh_api_error(c, e.err, nullptr, e.texte, e.err == MH_E_TOO_MANY ? (long)(e.attente_s > 0 ? e.attente_s : 1) : 0);
		goto out;
	}
	char js[16];
	snprintf(js, sizeof js, "%d", MH_MBASES_RAPPEL_JOURS);
	const char *v[2] = {MH_METEO_CLE_ACCORD, js};
	r = mh_q(db,
		 "SELECT u.id FROM users u WHERE " SQL_JOIGNABLE " AND EXISTS (SELECT 1" SQL_SANS_ACCORD " AND b.owner_id = u.id)"
		 " AND NOT EXISTS (SELECT 1 FROM moderation_log m WHERE m.action = 'meteo_accord_rappel'"
		 "   AND m.target = u.id::text AND m.at > now() - make_interval(days => $2::int)) ORDER BY u.id",
		 2, v, nullptr);
	if (!mh_db_ok(r))
		goto interne;
	size_t n = (size_t)PQntuples(r);
	t = calloc(1, sizeof *t + n * sizeof t->ids[0]);
	if (!t)
		goto interne;
	t->acteur = u.id;
	t->n = n;
	for (size_t i = 0; i < n; i++)
		t->ids[i] = mh_db_i64(r, (int)i, 0);
	if (!envoi_reserver()) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "un envoi de rappels est déjà en cours", 0);
		goto out;
	}
	travail *donne = t;
	t = nullptr; /* rendu par le travail de fond, même s'il ne démarre pas */
	if (mh_fond_lancer(c->app, envoyer, donne, free) != 0) {
		envoi_abandonner();
		goto interne;
	}
	mh_resp_json(c, 202, json_pack("{s:I}", "owners", (json_int_t)n));
	goto out;
interne:
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	free(t);
	PQclear(r);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
