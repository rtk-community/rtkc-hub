/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Sources météo (socle, décision du propriétaire du 16/12/2026), PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Partie pure : meteo_sources.h. Note de conception :
 * docs/conception/meteo-sources.md ; guide : docs/guides/fonction-meteo-gnss.md.
 *
 * TOUT EST ÉTEINT PAR DÉFAUT : interrupteur général éteint, aucun module actif, aucun accord de base.
 * L'adresse du serveur Open-Meteo inclus dans le hub est déjà remplie ; avec elle seule, aucun accord n'est
 * demandé. Avec toute autre adresse, l'accord du propriétaire de chaque base est exigé (accord_requis, SEUL endroit qui en décide), relu au moment de l'appel et du rangement.
 * Réglage de l'administrateur (settings « meteo:sources », jamais de clé dedans), état de chaque
 * module (« meteo:sources:etat:<id> » : compteur du jour, refus, attentes), accord par base
 * (« meteo:accord:<MP> »), valeurs reçues (table meteo_obs, migration 0153).
 *
 *   GET  /api/v1/meteo/sources/settings        personnel : réglages, modules disponibles
 *   PUT  /api/v1/meteo/sources/settings        administrateur
 *   GET  /api/v1/meteo/sources/status          personnel : état du module actif, compteur du jour, âge
 *   POST /api/v1/meteo/sources/{id}/essai      administrateur : UN appel à la demande (compté, journalisé)
 *   GET  /api/v1/bases/{mp}/meteo?days=1..31   personnel : valeurs de la cellule de la base
 *   PUT  /api/v1/bases/{mp}/meteo/accord       propriétaire de la base (donner), ou administrateur (retirer)
 *   GET  /api/v1/bases/{mp}/meteo/accord       propriétaire de la base, ou personnel : accord, et case qui partirait
 *   GET  /api/v1/meteo/accord/mes-bases        tout compte : ses propres bases locales, avec ou sans accord
 *
 * Quand le module est allumé, la lecture d'une base (GET .../meteo) rafraîchit sa cellule si la
 * dernière valeur a plus de « refresh_s » (même principe que l'indice Kp : à la première lecture qui
 * le demande ; un seul appel à la fois, borné). Un rafraîchissement en tâche de fond viendra avec le
 * premier consommateur des valeurs (étape 4 de la note).
 *
 * Règles : jamais de valeur inventée (échec = rien de rangé, valeur plus vieille que l'âge maximal =
 * « — »), arrêt au premier refus (401, 403), compteur du jour tenu AVANT la requête, une requête par
 * cellule, aucune clé ni adresse dans un journal ou une réponse.
 */
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "alti_hub.h"
#include "bases_hauteur.h"
#include "castercfg.h"
#include "comptes.h"
#include "db.h"
#include "gnss_codec/gc_geo.h"
#include "log.h"
#include "meteo_http.h"
#include "meteo_alt.h"
#include "meteo_sources.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_meteo_commun.h"
#include "accord_base.h"

#include "mh_common.h"

#define CLE "meteo:sources"
#define CLE_ETAT "meteo:sources:etat:"
#define CLE_ACCORD MH_METEO_CLE_ACCORD
#define CLE_ALT "meteo:sources:altitude" /* réglage de la correction d'altitude (meteo_alt.h) */
#define NOTE                                                                                                           \
	"Valeurs d'un modèle météo public rangées par cellule de grille (jamais la position exacte de la base) ; "     \
	"ce qui est vérifié par un appel réel est dit pour chaque source (« non vérifié » sinon) ; une pression « dérivée » est calculée par la source."

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER; /* réglage et état des modules ; jamais tenu pendant une requête */
static pthread_mutex_t g_appel = PTHREAD_MUTEX_INITIALIZER; /* appel sortant : un seul à la fois ; pris AVANT g_mu */

static void effacer(void *p, size_t n)
{
	volatile unsigned char *q = p;
	while (n--)
		*q++ = 0;
}

/* ------------------------------------------------------------------ accès, réglage, état */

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

/* Réglage gardé : 0 (g rempli ; `illisible` si le texte gardé est de travers : tout reste éteint) ou
 * -1 (base en échec). `brut` reçoit le JSON gardé (à libérer) ou nullptr. */
static int reglage_lire(mh_db *db, mh_meteo_reglage *g, bool *illisible, json_t **brut);

/* Correction d'altitude (src/meteo_alt.h) : réglage de l'administrateur, gardé à part ; défaut = plafond 0 (aucune
 * correction d'un écart non nul). 0 : lu (ou absent), 1 : illisible (défaut), -1 : base en échec. */
static int altitude_lire(mh_db *db, mh_malt_reglage *a)
{
	mh_malt_reglage_defaut(a);
	const char *v[1] = {CLE_ALT};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int out = 0;
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), 0, nullptr);
		if (!j || !mh_malt_reglage_de_json(j, a)) {
			mh_malt_reglage_defaut(a);
			out = 1;
		}
		json_decref(j);
	}
	PQclear(r);
	return out;
}

static int reglage_lire(mh_db *db, mh_meteo_reglage *g, bool *illisible, json_t **brut)
{
	const char *v[1] = {CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	json_t *j = nullptr;
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0))
		j = json_loads(PQgetvalue(r, 0, 0), 0, nullptr);
	bool present = PQntuples(r) == 1 && !PQgetisnull(r, 0, 0);
	PQclear(r);
	*illisible = false;
	if (present && (!j || !mh_meteo_reglage_de_json(j, g))) {
		mh_meteo_reglage_defaut(g);
		*illisible = true;
	} else if (!present) {
		mh_meteo_reglage_defaut(g);
	}
	if (brut)
		*brut = j;
	else
		json_decref(j);
	return 0;
}

/* Nom de l'état d'un module. Le serveur inclus a le sien : ses appels (gratuits, sans limite extérieure) ne
 * mangent pas le quota du jour d'une offre en ligne, et la pause ou la suspension d'une offre en ligne est
 * retrouvée si l'administrateur y revient. */
static const char *etat_id(const mh_meteo_reglage *g, int rang)
{
	const char *id = mh_meteo_registre(&(size_t){0})[rang]->id;
	mh_meteo_reglage x = {0};
	snprintf(x.module, sizeof x.module, "%s", id);
	x.m[rang] = g->m[rang];
	return mh_meteo_source_locale(&x) ? MH_METEO_LOCAL_MODULE ".hub" : id;
}

/* État d'un module : 0 (lu, ou absent = zéros), 1 (illisible), -1 (base en échec). */
static int etat_lire(mh_db *db, const char *id, mh_meteo_etat *e)
{
	char cle[80];
	snprintf(cle, sizeof cle, CLE_ETAT "%s", id);
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	json_t *j = PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
	bool present = PQntuples(r) == 1;
	PQclear(r);
	int rc = 0;
	if (present && !j)
		rc = 1;
	else if (!mh_meteo_etat_de_json(j, e))
		rc = 1;
	json_decref(j);
	if (rc)
		*e = (mh_meteo_etat){0};
	return rc;
}

/* État d'un module au moment d'une reprise : comme etat_lire, mais d'un état illisible on sauve ce qui peut
 * l'être (compteur du jour, pause demandée par la source) au lieu de tout remettre à zéro. */
static int etat_lire_reprise(mh_db *db, const char *id, mh_meteo_etat *e)
{
	int rc = etat_lire(db, id, e);
	if (rc != 1)
		return rc;
	char cle[80];
	snprintf(cle, sizeof cle, CLE_ETAT "%s", id);
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	json_t *j = PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
	PQclear(r);
	if (!mh_meteo_etat_sauver_compteurs(j, e))
		*e = (mh_meteo_etat){0};
	json_decref(j);
	return 1;
}

static bool etat_ecrire(mh_db *db, const char *id, const mh_meteo_etat *e)
{
	json_t *j = mh_meteo_etat_vers_json(e);
	char *txt = j ? json_dumps(j, JSON_COMPACT) : nullptr;
	json_decref(j);
	if (!txt)
		return false;
	char cle[80];
	snprintf(cle, sizeof cle, CLE_ETAT "%s", id);
	const char *v[2] = {cle, txt};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(txt);
	return ok;
}

/* Limites du module ; `hote` reçoit l'hôte de son adresse (vide si aucune) : la pause demandée par une
 * source ne vaut que pour l'hôte qui l'a demandée. */
static mh_meteo_limites limites_de(const mh_meteo_reglage *g, int rang, char hote[MH_METEO_HOTE_MAX + 1])
{
	if (!mh_meteo_url_hote(g->m[rang].url, hote, MH_METEO_HOTE_MAX + 1))
		hote[0] = 0;
	return (mh_meteo_limites){.par_min = mh_meteo_par_min(g, rang), .quota_jour = mh_meteo_quota_jour(g, rang),
				  .alerte_pct = g->alerte_pct, .hote = hote};
}

/* États de tous les modules à l'extinction, au changement de module ou de grille : chacun ne garde que son
 * compteur du jour, la pause demandée par sa source et sa suspension (jamais effacés : éteindre puis
 * rallumer ne doit pas faire oublier ce qui a déjà été envoyé aujourd'hui ni ce que la source a demandé).
 * Chaque état reste sous la clé de SON module (jamais un compteur d'une source rattaché à une autre). Un
 * état illisible reste tel quel : aucun appel sans compteur fiable, jusqu'à « Reprendre » (ou un changement
 * d'un réglage du module), qui sauve le compteur du jour et la pause quand ils sont encore lisibles. */
static bool etats_reduire(mh_db *db)
{
	const char *v[1] = {CLE_ETAT};
	PGresult *r = mh_q(db, "SELECT key, value::text FROM settings WHERE starts_with(key, $1)", 1, v, nullptr);
	bool ok = mh_db_ok(r);
	for (int i = 0; ok && i < PQntuples(r); i++) {
		json_t *j = PQgetisnull(r, i, 1) ? nullptr : json_loads(PQgetvalue(r, i, 1), 0, nullptr);
		mh_meteo_etat e;
		if (!j || !mh_meteo_etat_de_json(j, &e)) {
			json_decref(j);
			continue;
		}
		json_decref(j);
		mh_meteo_etat_garder_compteurs(&e);
		(void)mh_meteo_limite_borner(&e, (int64_t)time(nullptr)); /* pause finie retirée, jamais plus de 24 h */
		json_t *n = mh_meteo_etat_vers_json(&e);
		char *txt = n ? json_dumps(n, JSON_COMPACT) : nullptr;
		json_decref(n);
		if (!txt) {
			ok = false;
			break;
		}
		const char *w[2] = {PQgetvalue(r, i, 0), txt};
		PGresult *u = mh_q(db, "UPDATE settings SET value = $2::jsonb, updated_at = now() WHERE key = $1", 2, w, nullptr);
		ok = mh_db_ok(u);
		PQclear(u);
		free(txt);
	}
	PQclear(r);
	return ok;
}

/* Données : tout (module nul), ou tout sauf celles du module donné. Avec `etats`, l'état de chaque module
 * est réduit à ce qui doit survivre (etats_reduire). */
static bool donnees_effacer(mh_db *db, const char *sauf_module, bool etats)
{
	PGresult *r;
	if (sauf_module && *sauf_module) {
		const char *v[1] = {sauf_module};
		r = mh_q(db, "DELETE FROM meteo_obs WHERE source <> $1", 1, v, nullptr);
	} else {
		r = mh_q(db, "DELETE FROM meteo_obs", 0, nullptr, nullptr);
	}
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && etats)
		ok = etats_reduire(db);
	return ok;
}

static bool purger(mh_db *db, uint32_t jours)
{
	char j[16];
	snprintf(j, sizeof j, "%" PRIu32, jours);
	const char *v[1] = {j};
	PGresult *r = mh_q(db, "DELETE FROM meteo_obs WHERE t_fetch < now() - make_interval(days => $1::int)", 1, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* ------------------------------------------------------------------ un appel à la source */

typedef enum {
	APP_OK,
	APP_SANS_DONNEE,
	APP_REJETEE,
	APP_REFUS,     /* 401, 403 : source suspendue */
	APP_ECHEC,     /* autre statut, injoignable, délai */
	APP_DEBIT,
	APP_ATTENTE,
	APP_QUOTA,
	APP_SUSPENDUE,
	APP_OCCUPE,    /* un autre appel est en cours */
	APP_CLE,       /* clé illisible : rien n'est envoyé, rien n'est compté */
	APP_ERREUR,    /* base de données, adresse */
	APP_REJET_SOURCE, /* 400 : la source refuse la demande (réglage, position) ; pas une panne */
	APP_SANS_ACCORD,  /* accord effacé pendant l'appel : la réponse n'est ni gardée ni montrée */
	APP_CHANGE,	  /* réglage changé entre la demande et l'appel : rien n'est envoyé */
} app_res;

static const char *app_nom(app_res r)
{
	static const char *const n[] = {"ok",       "sans_donnee", "rejetee", "refus",   "echec",  "debit",
					"attente", "quota",       "suspendue", "occupe", "cle_illisible", "erreur",
					"rejet_source", "sans_accord", "reglage_change"};
	return n[r];
}

typedef struct {
	app_res res;
	int http;
	int64_t dans_s; /* attente avant le prochain appel permis */
	mh_meteo_obs obs;
	char motif[96];
} app_sortie;

/* Valeurs rangées avec leur cellule. `qualite` : 1 si le saut de pression est impossible. */
static bool obs_ranger(mh_db *db, const char *source, const char *kind, const mh_meteo_cellule *c, const mh_meteo_obs *o)
{
	char la[16], lo[16], tv[24], pre[40], te[40], rh[40], hr[40], ql[4], cd[40], ca[24], ce[40];
	mh_meteo_cd_texte(c->lat_cd, la);
	mh_meteo_cd_texte(c->lon_cd, lo);
	snprintf(tv, sizeof tv, "%" PRId64, o->t_valid);
	int qualite = 0;
	if (o->a_p) {
		/* saut impossible par rapport à la valeur d'avant dans la même cellule : douteux */
		const char *vp[4] = {source, la, lo, tv};
		PGresult *r = mh_q(db,
				   "SELECT p_hpa, extract(epoch FROM t_valid)::bigint FROM meteo_obs"
				   " WHERE source = $1 AND cell_lat = $2::numeric AND cell_lon = $3::numeric"
				   " AND t_valid < to_timestamp($4::bigint) AND p_hpa IS NOT NULL ORDER BY t_valid DESC LIMIT 1",
				   4, vp, nullptr);
		if (!mh_db_ok(r)) {
			PQclear(r);
			return false;
		}
		if (PQntuples(r) == 1 && mh_meteo_saut(strtod(PQgetvalue(r, 0, 0), nullptr), mh_db_i64(r, 0, 1), o->p_hpa, o->t_valid))
			qualite = 1;
		PQclear(r);
	}
	if (o->a_p)
		mh_f64s(o->p_hpa, pre);
	if (o->a_t)
		mh_f64s(o->t_c, te);
	if (o->a_rh)
		mh_f64s(o->rh_pct, rh);
	if (o->a_h)
		mh_f64s(o->h_ref_m, hr);
	snprintf(ql, sizeof ql, "%d", qualite);
	const mh_meteo_choix *ch = &o->choix;
	if (ch->present) {
		mh_f64s(ch->dist_km, cd);
		snprintf(ca, sizeof ca, "%" PRId64, ch->age_s);
		if (ch->a_ecart_alt)
			mh_f64s(ch->ecart_alt_m, ce);
	}
	const char *v[16] = {source, la, lo, tv, kind, o->a_p ? pre : nullptr, o->a_t ? te : nullptr,
			     o->a_rh ? rh : nullptr, o->a_h ? hr : nullptr, ql,
			     ch->present && ch->station[0] ? ch->station : nullptr, ch->present ? cd : nullptr,
			     ch->present ? ca : nullptr, ch->present && ch->a_ecart_alt ? ce : nullptr,
			     ch->present && ch->origine[0] ? ch->origine : nullptr,
			     o->a_p && o->p_derivee ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO meteo_obs (source, cell_lat, cell_lon, t_valid, t_fetch, kind, p_hpa, t_c, rh_pct,"
			   " h_ref_m, qualite, choix_station, choix_dist_km, choix_age_s, choix_ecart_alt_m, choix_origine, p_derivee)"
			   " VALUES ($1, $2::numeric, $3::numeric, to_timestamp($4::bigint), now(), $5,"
			   " $6::float8, $7::float8, $8::float8, $9::float8, $10::smallint, $11, $12::float8,"
			   " $13::int, $14::float8, $15, $16::boolean)"
			   " ON CONFLICT (source, cell_lat, cell_lon, t_valid) DO UPDATE SET t_fetch = now(),"
			   " kind = EXCLUDED.kind, p_hpa = EXCLUDED.p_hpa, t_c = EXCLUDED.t_c, rh_pct = EXCLUDED.rh_pct,"
			   " h_ref_m = EXCLUDED.h_ref_m, qualite = EXCLUDED.qualite, choix_station = EXCLUDED.choix_station,"
			   " choix_dist_km = EXCLUDED.choix_dist_km, choix_age_s = EXCLUDED.choix_age_s,"
			   " choix_ecart_alt_m = EXCLUDED.choix_ecart_alt_m, choix_origine = EXCLUDED.choix_origine,"
			   " p_derivee = EXCLUDED.p_derivee",
			   16, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

static bool accord_donne(mh_db *db, const char *mp);

/* L'accord du propriétaire est exigé dès que la position peut sortir du hub : toute source, sauf le serveur
 * inclus. Seul endroit du hub qui en décide. */
static bool accord_requis(const mh_meteo_reglage *g)
{
	return !mh_meteo_source_locale(g);
}

static bool base_en_service(mh_db *db, const char *mp)
{
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1 AND origin = 'local' AND state <> 'archived'", 1, v,
			   nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1;
	PQclear(r);
	return ok;
}

/* La météo de cette base peut-elle être demandée et montrée avec ce réglage ? */
static bool base_permise(mh_db *db, const mh_meteo_reglage *g, const char *mp)
{
	return accord_requis(g) ? accord_donne(db, mp) : base_en_service(db, mp);
}

/* Même question avec le réglage gardé À CET INSTANT ; faux si la base de données ne répond pas. */
static bool base_permise_maintenant(mh_db *db, const char *mp)
{
	mh_meteo_reglage g;
	bool ill;
	return reglage_lire(db, &g, &ill, nullptr) == 0 && base_permise(db, &g, mp);
}

/* Range la réponse obtenue pour la base `mp`, si elle est ENCORE permise. L'appel à la source dure plusieurs
 * secondes : réglage et accord sont relus et la valeur rangée sous le verrou des accords ; un accord effacé
 * entre-temps ne laisse rien derrière lui. */
static app_res obs_ranger_accord(mh_db *db, const char *mp, const mh_meteo_module *mod, const mh_meteo_cellule *c,
				 const mh_meteo_obs *o)
{
	if (mh_db_begin(db) != 0)
		return APP_ERREUR;
	app_res res = !mh_meteo_accords_verrouiller(db) ? APP_ERREUR
		      : !base_permise_maintenant(db, mp) ? APP_SANS_ACCORD
		      : obs_ranger(db, mod->id, mod->kind, c, o) ? APP_OK
								 : APP_ERREUR;
	if (res != APP_OK || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		return res == APP_OK ? APP_ERREUR : res;
	}
	return APP_OK;
}

/* Analyse d'une réponse : le crochet « par cellule » du module quand il existe, sinon l'analyseur. */
static mh_meteo_an analyser_reponse(const mh_meteo_module *mod, const mh_buf *corps, int64_t now,
				    const mh_meteo_cellule *c, mh_meteo_obs *obs, char *err, size_t el)
{
	const char *d = corps->data ? corps->data : "";
	return mod->analyser_cellule ? mod->analyser_cellule(d, corps->len, now, c, obs, err, el)
				     : mod->analyser(d, corps->len, now, obs, err, el);
}

/* Réponse PARTAGÉE : une adresse qui ne dépend d'aucune cellule ({date6} sans position) est téléchargée une
 * fois par cycle de 6 minutes et sert toutes les cellules (verrou g_mu tenu). */
static struct {
	char module[MH_METEO_ID_MAX + 1];
	char url[1100];
	int64_t t;
	char *corps;
	size_t n;
} g_part;

static void partage_vider(void)
{
	free(g_part.corps);
	g_part = (typeof(g_part)){0};
}

static void partage_garder(const char *module, const char *url, int64_t now, const mh_buf *b)
{
	partage_vider();
	if (!b->data || b->len == 0 || strlen(url) >= sizeof g_part.url)
		return;
	g_part.corps = malloc(b->len);
	if (!g_part.corps)
		return;
	memcpy(g_part.corps, b->data, b->len);
	g_part.n = b->len;
	g_part.t = now;
	snprintf(g_part.module, sizeof g_part.module, "%s", module);
	snprintf(g_part.url, sizeof g_part.url, "%s", url);
}

/* Binaires d'essai seulement (-DMH_METEO_MODULE_ESSAI, jamais en production) : le nom « open-meteo » n'existe que
 * dans le réseau Docker du hub. MH_ESSAI_METEO_LOCAL=« 127.0.0.1:port » donne où joindre à sa place le serveur
 * d'essai ; rien d'autre ne change (réglage, accord, limites, adresse demandée). */
static void adresse_essai(char *url, size_t n)
{
#ifdef MH_METEO_MODULE_ESSAI
	static const char inclus[] = "http://" MH_METEO_LOCAL_HOTE "/";
	const char *ou = getenv("MH_ESSAI_METEO_LOCAL");
	if (!ou || strncmp(url, inclus, sizeof inclus - 1) != 0)
		return;
	char suite[4096];
	snprintf(suite, sizeof suite, "%s", url + sizeof inclus - 1);
	int k = snprintf(url, n, "http://%s/%s", ou, suite);
	if (k < 0 || (size_t)k >= n)
		url[0] = 0;
#else
	(void)url;
	(void)n;
#endif
}

/* L'état du module `eid` après une requête faite sans g_mu (repris ici) : relu, un réglage enregistré entre-temps
 * a pu lever un arrêt ou effacer l'état. `change` : la source n'est plus celle de l'appel (éteinte, autre module,
 * autre adresse, autre grille), sa réponse ne vaut plus. Faux si la base de données ne répond pas. */
static bool reprendre_apres_requete(mh_db *db, const mh_meteo_reglage *g, int rang, const char *eid, mh_meteo_etat *e,
				    bool *change)
{
	mh_meteo_reglage a;
	bool ill;
	pthread_mutex_lock(&g_mu);
	if (reglage_lire(db, &a, &ill, nullptr) != 0 || etat_lire(db, eid, e) != 0)
		return false;
	*change = !a.actif || a.grille_cd != g->grille_cd || strcmp(a.module, g->module) != 0 ||
		  strcmp(a.m[rang].url, g->m[rang].url) != 0;
	return true;
}

static void dire_change(app_sortie *s)
{
	s->res = APP_CHANGE;
	s->obs = (mh_meteo_obs){0};
	snprintf(s->motif, sizeof s->motif, "réglage de la source changé : réponse ni gardée ni montrée");
}

/* Un appel à la source pour une cellule : limites, clé, requête bornée, analyse, état. g_appel : jamais deux
 * appels en même temps. g_mu garde le réglage et l'état, et il est RENDU pendant la requête : éteindre la source
 * n'attend jamais une source lente, et la réponse d'une source éteinte entre-temps est jetée. `mp` : la base dont l'accord permet cet appel,
 * relu avant de ranger la réponse ; nul (appel d'essai) : rien n'est rangé. */
static void appeler(mh_db *db, const mh_meteo_reglage *g, int rang, const mh_meteo_cellule *c, const char *mp,
		    app_sortie *s)
{
	*s = (app_sortie){.res = APP_ERREUR};
	const mh_meteo_module *mod = mh_meteo_registre(&(size_t){0})[rang];
	const mh_meteo_reglage_module *m = &g->m[rang];
	if (pthread_mutex_trylock(&g_appel) != 0) {
		s->res = APP_OCCUPE;
		return;
	}
	pthread_mutex_lock(&g_mu);
	mh_meteo_etat e;
	bool change = false;
	/* Le réglage ne change que sous g_mu : relu ici, il est celui de l'appel. Une source passée du serveur
	 * inclus à une adresse extérieure (ou l'inverse) depuis la demande n'est jamais interrogée. */
	mh_meteo_reglage actuel;
	bool ill_actuel;
	if (reglage_lire(db, &actuel, &ill_actuel, nullptr) != 0) {
		snprintf(s->motif, sizeof s->motif, "base de données en échec");
		goto fin;
	}
	if (!actuel.actif || strcmp(actuel.module, g->module) != 0 || strcmp(actuel.m[rang].url, m->url) != 0) {
		s->res = APP_CHANGE;
		snprintf(s->motif, sizeof s->motif, "réglage de la source changé : rien n'est envoyé");
		goto fin;
	}
	int delai = (int)mh_meteo_delai(g, rang);
	int64_t now = (int64_t)time(nullptr);
	char url0[1100] = "";
	if (mh_meteo_gabarit_partage(m->url) && mh_meteo_gabarit_remplir_t(m->url, c, now, url0, sizeof url0) == 0 &&
	    g_part.corps && !strcmp(g_part.module, mod->id) && !strcmp(g_part.url, url0) && now - g_part.t < MH_METEO_PARTAGE_S &&
	    now >= g_part.t) {
		/* la réponse de ce cycle est déjà là : aucune requête, aucun appel compté */
		mh_buf b = {.data = g_part.corps, .len = g_part.n};
		char err[96] = "";
		mh_meteo_an an = analyser_reponse(mod, &b, now, c, &s->obs, err, sizeof err);
		s->http = 200;
		s->res = an == MH_METEO_AN_OK ? APP_OK : an == MH_METEO_AN_SANS_DONNEE ? APP_SANS_DONNEE : APP_REJETEE;
		if (s->res == APP_OK && mp)
			s->res = obs_ranger_accord(db, mp, mod, c, &s->obs);
		if (s->res != APP_OK)
			s->obs = (mh_meteo_obs){0};
		snprintf(s->motif, sizeof s->motif, "%s", s->res == APP_OK ? "" : err[0] ? err : "pas de valeur pour cette cellule");
		goto fin;
	}
	const char *eid = etat_id(g, rang);
	int er = etat_lire(db, eid, &e);
	if (er != 0) {
		snprintf(s->motif, sizeof s->motif, er < 0 ? "base de données en échec" : "état du module illisible : reprise nécessaire");
		goto fin;
	}
	/* pause finie ou à l'échéance fausse (plus de 24 h) : rangée tout de suite, sinon la borne de 24 h
	 * repartirait de zéro à chaque passage et la pause ne finirait jamais */
	if (mh_meteo_limite_borner(&e, now) && !etat_ecrire(db, eid, &e)) {
		snprintf(s->motif, sizeof s->motif, "base de données en échec");
		goto fin;
	}
	char hote[MH_METEO_HOTE_MAX + 1];
	mh_meteo_limites lim = limites_de(g, rang, hote);
	if (m->exec_lire && mod->exec_adresse && mod->exec_analyser && mh_meteo_exec_due(&e, now, g->refresh_s) &&
	    mh_meteo_peut_appeler(&e, &lim, now, nullptr) == MH_METEO_PEUT) {
		/* serveur local : heure de la dernière exécution du modèle, même hôte, même délai, même débit et
		 * même quota que les valeurs (la requête est comptée) ; jamais de clé, jamais d'attente de panne */
		char xu[1200], xm[80], xe[96];
		if (mod->exec_adresse(m->url, xu, sizeof xu, xm, sizeof xm, xe, sizeof xe) && mh_meteo_url_ok(xu)) {
			mh_meteo_note_appel(&e, now);
			if (!etat_ecrire(db, eid, &e)) {
				snprintf(s->motif, sizeof s->motif, "base de données en échec");
				goto fin;
			}
			adresse_essai(xu, sizeof xu);
			mh_buf xc;
			mh_buf_init(&xc, mod->exec_max_reponse);
			int xs = 0, xr = -1;
			mh_meteo_quota xq = {0};
			mh_meteo_execution x;
			int64_t xf;
			pthread_mutex_unlock(&g_mu);
			if (mh_meteo_get_q(xu, nullptr, nullptr, delai, mod->exec_max_reponse, &xs, &xr, &xq, &xc) != 0)
				xs = 0;
			xf = (int64_t)time(nullptr);
			if (xs == 200 && !mod->exec_analyser(xc.data ? xc.data : "", xc.len, xf, &x, xe, sizeof xe))
				xs = -1;
			mh_buf_free(&xc);
			if (!reprendre_apres_requete(db, g, rang, eid, &e, &change)) {
				snprintf(s->motif, sizeof s->motif, "base de données en échec");
				goto fin;
			}
			if (change) {
				dire_change(s);
				goto fin;
			}
			mh_meteo_note_exec(&e, xf, xs, xs == 200 ? &x : nullptr);
			if (xs != 200)
				mh_warn("météo : module %s : exécution du modèle non lue (%d)", mod->id, xs);
		} else {
			mh_meteo_note_exec(&e, now, -1, nullptr); /* adresse impossible : réglage refusé avant, garde-fou */
		}
		if (!etat_ecrire(db, eid, &e)) {
			snprintf(s->motif, sizeof s->motif, "base de données en échec");
			goto fin;
		}
	}
	switch (mh_meteo_peut_appeler(&e, &lim, now, &s->dans_s)) {
	case MH_METEO_PEUT:
		break;
	case MH_METEO_ATTENTE_DEBIT:
		s->res = APP_DEBIT;
		goto fin;
	case MH_METEO_ATTENTE_ECHEC:
		s->res = APP_ATTENTE;
		goto fin;
	case MH_METEO_LIMITE:
		/* pause demandée par la source : même résultat « attente », rien n'est envoyé */
		s->res = APP_ATTENTE;
		snprintf(s->motif, sizeof s->motif, "pause demandée par la source (429) : aucun appel avant la fin");
		goto fin;
	case MH_METEO_QUOTA:
		s->res = APP_QUOTA;
		goto fin;
	case MH_METEO_SUSPENDUE:
		s->res = APP_SUSPENDUE;
		goto fin;
	}
	/* adresse et clé (jamais écrites ailleurs que dans ces tampons, effacés ensuite) */
	char url[4096], cle[MH_CLE_LONG_MAX + 1] = "", valeur[400] = "";
	const char *ent_nom = nullptr, *ent_val = nullptr;
	bool cle_posee = false;
	if (mh_meteo_gabarit_remplir_t(m->url, c, now, url, sizeof url) != 0) {
		snprintf(s->motif, sizeof s->motif, "adresse de la source trop longue");
		goto fin;
	}
	if (m->cle_mode != MH_CLE_AUCUNE && m->cle_fichier[0] && !mh_meteo_source_locale(g)) {
		if (mh_meteo_cle_lire(m->cle_fichier, m->cle_nom, cle, sizeof cle) != 0) {
			s->res = APP_CLE;
			snprintf(s->motif, sizeof s->motif, "clé d'API illisible dans le fichier de secrets : rien n'est envoyé");
			goto fin;
		}
		cle_posee = true;
		if (m->cle_mode == MH_CLE_ENTETE) {
			snprintf(valeur, sizeof valeur, "%s%s", m->cle_prefixe, cle);
			ent_nom = m->cle_champ;
			ent_val = valeur;
		} else {
			char avec[4096];
			if (mh_meteo_url_avec_cle(url, m->cle_champ, cle, avec, sizeof avec) != 0) {
				s->res = APP_CLE;
				snprintf(s->motif, sizeof s->motif, "adresse trop longue avec la clé : rien n'est envoyé");
				effacer(avec, sizeof avec);
				goto nettoyer;
			}
			memcpy(url, avec, strlen(avec) + 1);
			effacer(avec, sizeof avec);
		}
	}
	if (!mh_meteo_url_ok(url)) {
		snprintf(s->motif, sizeof s->motif, "adresse de la source refusée");
		goto nettoyer;
	}
	bool partage = url0[0] != 0; /* adresse sans cellule : la réponse sera gardée pour les autres cellules */
	/* le compteur est tenu AVANT la requête : il ne sous-compte jamais */
	mh_meteo_note_appel(&e, now);
	if (!etat_ecrire(db, eid, &e)) {
		snprintf(s->motif, sizeof s->motif, "base de données en échec");
		goto nettoyer;
	}
	adresse_essai(url, sizeof url);
	mh_buf corps;
	mh_buf_init(&corps, mod->max_reponse);
	int status = 0, retry = -1;
	mh_meteo_quota qt = {0};
	mh_meteo_issue issue;
	pthread_mutex_unlock(&g_mu);
	if (mh_meteo_get_q(url, ent_nom, ent_val, delai, mod->max_reponse, &status, &retry, &qt, &corps) != 0) {
		issue = MH_METEO_ISSUE_RESEAU;
		s->res = APP_ECHEC;
	} else if (status != 200) {
		issue = MH_METEO_ISSUE_HTTP;
		s->http = status;
		s->res = (status == 401 || status == 403) ? APP_REFUS : status == 400 ? APP_REJET_SOURCE : APP_ECHEC;
	} else {
		s->http = 200;
		char err[96] = "";
		mh_meteo_an an = analyser_reponse(mod, &corps, now, c, &s->obs, err, sizeof err);
		issue = an == MH_METEO_AN_OK ? MH_METEO_ISSUE_OK
			: an == MH_METEO_AN_SANS_DONNEE ? MH_METEO_ISSUE_SANS_DONNEE : MH_METEO_ISSUE_REJETEE;
		s->res = an == MH_METEO_AN_OK ? APP_OK : an == MH_METEO_AN_SANS_DONNEE ? APP_SANS_DONNEE : APP_REJETEE;
	}
	if (!reprendre_apres_requete(db, g, rang, eid, &e, &change)) {
		mh_buf_free(&corps);
		*s = (app_sortie){.res = APP_ERREUR};
		snprintf(s->motif, sizeof s->motif, "base de données en échec");
		goto nettoyer;
	}
	if (partage && status == 200 && !change)
		partage_garder(mod->id, url0, now, &corps);
	mh_buf_free(&corps);
	if (change) {
		/* seule la pause demandée par la source (429) est retenue : elle vaut pour son hôte */
		dire_change(s);
		if (status != 429)
			goto nettoyer;
	}
	if (s->res == APP_OK && mp) {
		s->res = obs_ranger_accord(db, mp, mod, c, &s->obs);
		if (s->res == APP_ERREUR)
			issue = MH_METEO_ISSUE_REJETEE; /* rien de rangé : on ne dit pas « ok » */
	}
	if (s->res != APP_OK)
		s->obs = (mh_meteo_obs){0}; /* jamais de valeur d'une réponse refusée */
	int64_t fin_req = (int64_t)time(nullptr);
	if (status == 429 && retry < 0 && qt.a_reset && qt.reset > fin_req) {
		/* pas de Retry-After : l'en-tête Reset dit quand on peut revenir ; au-delà de 24 h il compte pour
		 * 24 h, comme un Retry-After (l'ignorer ferait revenir le hub au bout de 60 s) */
		int64_t dr = qt.reset - fin_req;
		retry = dr > 86400 ? 86400 : (int)dr;
	}
	mh_meteo_note_issue_h(&e, fin_req, issue, status, retry, hote);
	mh_meteo_note_quota(&e, fin_req, &qt);
	if (!etat_ecrire(db, eid, &e))
		mh_warn("météo : état du module %s non rangé", mod->id);
	if (change)
		goto nettoyer;
	snprintf(s->motif, sizeof s->motif, "%s", e.motif);
	/* compté depuis la fin de la requête, comme la pause elle-même */
	s->dans_s = e.attente_jusqu > fin_req ? e.attente_jusqu - fin_req : 0;
	if (mh_meteo_limite_active(&e, hote, fin_req) && e.limite_jusqu - fin_req > s->dans_s)
		s->dans_s = e.limite_jusqu - fin_req;
	if (s->res == APP_SANS_ACCORD)
		mh_info("météo : accord effacé pendant un appel, réponse non gardée");
	else if (s->res != APP_OK)
		mh_warn("météo : module %s : %s", mod->id, e.motif[0] ? e.motif : "échec");
nettoyer:
	(void)cle_posee;
	effacer(cle, sizeof cle);
	effacer(valeur, sizeof valeur);
	effacer(url, sizeof url);
fin:
	pthread_mutex_unlock(&g_mu);
	pthread_mutex_unlock(&g_appel);
}

/* ------------------------------------------------------------------ vues JSON */

static bool cle_presente(const mh_meteo_reglage_module *m)
{
	char k[MH_CLE_LONG_MAX + 1];
	bool ok = m->cle_mode != MH_CLE_AUCUNE && m->cle_fichier[0] && mh_meteo_cle_lire(m->cle_fichier, m->cle_nom, k, sizeof k) == 0;
	effacer(k, sizeof k);
	return ok;
}

static const char *const NOM_MODE[] = {"none", "header", "param"};

static json_t *vue_module_reglage(const mh_meteo_reglage_module *m)
{
	return json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:I, s:I, s:b, s:I}", "url", m->url, "key_file", m->cle_fichier,
			 "key_name", m->cle_nom, "key_mode", NOM_MODE[m->cle_mode], "key_field", m->cle_champ, "key_prefix",
			 m->cle_prefixe, "rate_per_min", (json_int_t)m->par_min, "daily_quota", (json_int_t)m->quota_jour,
			 "local_run_check", m->exec_lire, "max_run_age_s", (json_int_t)m->exec_age_max_s);
}

/* Mention d'origine de la source choisie : connue pour Open-Meteo seulement, null sinon. `modified` est toujours
 * null ici : une valeur ramenée à l'altitude de l'antenne porte sa propre mention. `model` : le service dont
 * viennent les données du modèle, quand l'adresse nomme un modèle du centre européen ; ses conditions
 * (https://apps.ecmwf.int/datasets/licences/general/, lues le 27/12/2026) demandent cette phrase. */
static json_t *vue_attribution(const mh_meteo_reglage *g)
{
	if (strcmp(g->module, "open-meteo") != 0)
		return json_null();
	int rang = mh_meteo_module_rang(g->module);
	json_t *modele = rang >= 0 && strstr(g->m[rang].url, "ecmwf_")
				 ? json_pack("{s:s, s:s, s:s}", "name", "ECMWF", "text",
					     "Based on data and products of the European Centre for Medium-Range Weather "
					     "Forecasts (ECMWF)",
					     "url", "https://www.ecmwf.int/")
				 : json_null();
	return json_pack("{s:s, s:s, s:s, s:s, s:n, s:o}", "text", "Weather data by Open-Meteo.com", "url", "https://open-meteo.com/",
			 "license", "CC BY 4.0", "license_url", "https://creativecommons.org/licenses/by/4.0/", "modified", "model",
			 modele);
}

static json_t *vue_reglage(const mh_meteo_reglage *g, bool illisible)
{
	size_t n;
	const mh_meteo_module *const *reg = mh_meteo_registre(&n);
	json_t *mods = json_array(), *act = json_array();
	for (size_t i = 0; mods && i < n; i++) {
		bool actif = g->module[0] && !strcmp(g->module, reg[i]->id);
		json_t *o = json_pack("{s:s, s:s, s:s, s:s, s:s, s:b, s:o, s:b}", "id", reg[i]->id, "name", reg[i]->nom, "license",
				      reg[i]->licence, "kind", reg[i]->kind, "address_help", reg[i]->aide_adresse, "active", actif,
				      "settings", vue_module_reglage(&g->m[i]), "key_present", cle_presente(&g->m[i]));
		if (o && reg[i]->limites_publiees)
			(void)json_object_set_new(o, "published_limits", json_string(reg[i]->limites_publiees));
		if (o && reg[i]->verification)
			(void)json_object_set_new(o, "verification", json_string(reg[i]->verification));
		if (o)
			(void)json_object_set_new(o, "included_server", json_boolean(mh_meteo_module_local(g, (int)i)));
		if (o)
			(void)json_object_set_new(o, "run_check_available", json_boolean(reg[i]->exec_adresse && reg[i]->exec_analyser));
		if (o)
			(void)json_array_append_new(mods, o);
	}
	if (act && g->module[0])
		(void)json_array_append_new(act, json_string(g->module));
	mh_meteo_reglage d;
	mh_meteo_reglage_defaut(&d);
	return json_pack("{s:o, s:b, s:b, s:b, s:o, s:i, s:f, s:f, s:f, s:I, s:I, s:I, s:I, s:I, s:b, s:o, s:{s:f, s:I, s:I, s:I, s:I, s:I, s:I, s:I}}",
			 "attribution", vue_attribution(g),
			 "enabled", g->actif, "local", mh_meteo_source_locale(g), "consent_required", accord_requis(g), "active_modules", act, "max_active_modules", MH_METEO_ACTIFS_MAX, "grid_deg",
			 (double)g->grille_cd / 100.0, "min_grid_deg", (double)MH_METEO_GRILLE_CD_MIN / 100.0, "max_grid_deg",
			 (double)MH_METEO_GRILLE_CD_MAX / 100.0, "refresh_s", (json_int_t)g->refresh_s, "max_age_s",
			 (json_int_t)g->age_max_s, "retention_days", (json_int_t)g->conservation_j, "timeout_s",
			 (json_int_t)g->delai_s, "quota_alert_pct", (json_int_t)g->alerte_pct, "setting_unreadable", illisible,
			 "modules", mods, "defaults", "grid_deg", (double)d.grille_cd / 100.0, "refresh_s", (json_int_t)d.refresh_s,
			 "max_age_s", (json_int_t)d.age_max_s, "retention_days", (json_int_t)d.conservation_j, "timeout_s",
			 (json_int_t)d.delai_s, "quota_alert_pct", (json_int_t)d.alerte_pct, "rate_per_min",
			 (json_int_t)MH_METEO_DEBIT_DEFAUT, "daily_quota", (json_int_t)MH_METEO_QUOTA_DEFAUT);
}

static void repondre_reglage(mh_ctx *c, mh_db *db)
{
	mh_meteo_reglage g;
	bool ill;
	if (reglage_lire(db, &g, &ill, nullptr) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = vue_reglage(&g, ill);
	mh_malt_reglage alt;
	int ea = altitude_lire(db, &alt);
	if (doc && ea >= 0) {
		/* correction d'altitude des valeurs (meteo_alt.h) : plafond d'écart et méthode, réglage de l'administrateur */
		json_t *a = mh_malt_reglage_vers_json(&alt);
		if (a) {
			(void)json_object_set_new(a, "max_ceiling_m", json_real(MH_MALT_PLAFOND_MAX));
			(void)json_object_set_new(a, "unreadable", json_boolean(ea == 1));
			(void)json_object_set_new(doc, "altitude_correction", a);
		}
	}
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/meteo/sources/settings */
void mh_h_c_seul_meteo_sources_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre_reglage(c, db);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ PUT réglages */

static bool module_egal(const mh_meteo_reglage_module *a, const mh_meteo_reglage_module *b)
{
	return a->exec_lire == b->exec_lire && a->exec_age_max_s == b->exec_age_max_s && !strcmp(a->url, b->url) && !strcmp(a->cle_fichier, b->cle_fichier) && !strcmp(a->cle_nom, b->cle_nom) &&
	       a->cle_mode == b->cle_mode && !strcmp(a->cle_champ, b->cle_champ) && !strcmp(a->cle_prefixe, b->cle_prefixe) &&
	       a->par_min == b->par_min && a->quota_jour == b->quota_jour;
}

static bool copier(char *dst, size_t n, const json_t *v)
{
	if (!json_is_string(v) || json_string_length(v) >= n || strlen(json_string_value(v)) != json_string_length(v))
		return false;
	snprintf(dst, n, "%s", json_string_value(v));
	return true;
}

/* Applique « modules » du corps (sous-ensemble de champs par module) : faux et motif si de travers. */
static bool modules_appliquer(const json_t *mods, mh_meteo_reglage *g, char *err, size_t el)
{
	if (!json_is_object(mods)) {
		snprintf(err, el, "modules : objet attendu");
		return false;
	}
	const char *id;
	json_t *o;
	json_object_foreach((json_t *)mods, id, o)
	{
		int rang = mh_meteo_module_rang(id);
		if (rang < 0 || !json_is_object(o)) {
			snprintf(err, el, "modules : module inconnu de ce hub ou réglages mal formés");
			return false;
		}
		mh_meteo_reglage_module *m = &g->m[rang];
		const char *k;
		json_t *v;
		json_object_foreach(o, k, v)
		{
			bool ok = false;
			if (!strcmp(k, "url"))
				ok = copier(m->url, sizeof m->url, v);
			else if (!strcmp(k, "key_file"))
				ok = copier(m->cle_fichier, sizeof m->cle_fichier, v);
			else if (!strcmp(k, "key_name"))
				ok = copier(m->cle_nom, sizeof m->cle_nom, v);
			else if (!strcmp(k, "key_field"))
				ok = copier(m->cle_champ, sizeof m->cle_champ, v);
			else if (!strcmp(k, "key_prefix"))
				ok = copier(m->cle_prefixe, sizeof m->cle_prefixe, v);
			else if (!strcmp(k, "key_mode")) {
				for (int i = 0; i < 3; i++)
					if (json_is_string(v) && !strcmp(json_string_value(v), NOM_MODE[i])) {
						m->cle_mode = (mh_cle_mode)i;
						ok = true;
					}
			} else if (!strcmp(k, "rate_per_min") && json_is_integer(v) && json_integer_value(v) >= 1 &&
				   json_integer_value(v) <= (json_int_t)MH_METEO_PAR_MIN_MAX) {
				m->par_min = (uint32_t)json_integer_value(v);
				ok = true;
			} else if (!strcmp(k, "daily_quota") && json_is_integer(v) && json_integer_value(v) >= 1 &&
				   json_integer_value(v) <= (json_int_t)MH_METEO_QUOTA_MAX) {
				m->quota_jour = (uint32_t)json_integer_value(v);
				ok = true;
			} else if (!strcmp(k, "local_run_check") && json_is_boolean(v)) {
				m->exec_lire = json_is_true(v);
				ok = true;
			} else if (!strcmp(k, "max_run_age_s") && json_is_integer(v) && json_integer_value(v) >= 0 &&
				   json_integer_value(v) <= (json_int_t)MH_METEO_EXEC_AGE_MAX) {
				m->exec_age_max_s = (uint32_t)json_integer_value(v);
				ok = true;
			}
			if (!ok) {
				snprintf(err, el, "modules : champ inconnu ou valeur de travers");
				return false;
			}
		}
	}
	return true;
}

static bool journaliser(mh_db *db, int64_t acteur, const char *action, const char *cible, const char *details)
{
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, acteur);
	const char *v[4] = {ids, action, cible, details};
	PGresult *r = mh_q(db,
			   "INSERT INTO moderation_log (actor, action, target, details) VALUES (NULLIF($1::bigint, 0), $2, $3,"
			   " $4::jsonb)",
			   4, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* PUT /api/v1/meteo/sources/settings : corps partiel ; voir l'en-tête du fichier. */
void mh_h_c_seul_meteo_sources_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, ACT, GRID, REF, AGE, RET, TMO, ALR, MODS, REPRISE, ALT, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_OPT_BOOL},
			  [ACT] = {.name = "active_modules", .type = MH_T_OPT_STRVEC},
			  [GRID] = {.name = "grid_deg", .type = MH_T_OPT_F64},
			  [REF] = {.name = "refresh_s", .type = MH_T_OPT_I64},
			  [AGE] = {.name = "max_age_s", .type = MH_T_OPT_I64},
			  [RET] = {.name = "retention_days", .type = MH_T_OPT_I64},
			  [TMO] = {.name = "timeout_s", .type = MH_T_OPT_I64},
			  [ALR] = {.name = "quota_alert_pct", .type = MH_T_OPT_I64},
			  [MODS] = {.name = "modules", .type = MH_T_OPT_VALUE},
			  [REPRISE] = {.name = "resume_module", .type = MH_T_OPT_STR},
			  [ALT] = {.name = "altitude_correction", .type = MH_T_OPT_VALUE}};
	if (mh_body_deny(c, "MeteoSourcesSettings", f, NF) != 0) {
		mh_user_free(&u);
		mh_db_release(c->app->db, db);
		return;
	}
	mh_meteo_reglage ancien, g;
	bool ill;
	json_t *brut = nullptr;
	json_t *vers = nullptr;
	char *txt = nullptr, err[200] = "";
	bool tx = false;
	if (reglage_lire(db, &ancien, &ill, &brut) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	g = ancien;
	if (f[EN].present)
		g.actif = f[EN].b;
	if (f[ACT].present) {
		if (f[ACT].nsv > MH_METEO_ACTIFS_MAX) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "active_modules : un seul module actif à la fois pour l'instant", 0);
			goto out;
		}
		g.module[0] = 0;
		if (f[ACT].nsv == 1) {
			if (f[ACT].svl[0] > MH_METEO_ID_MAX || strlen(f[ACT].sv[0]) != f[ACT].svl[0] ||
			    mh_meteo_module_rang(f[ACT].sv[0]) < 0) {
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "active_modules : module inconnu de ce hub", 0);
				goto out;
			}
			snprintf(g.module, sizeof g.module, "%s", f[ACT].sv[0]);
		}
	}
	if (f[GRID].present) {
		double cd = f[GRID].d * 100.0;
		if (!isfinite(cd) || fabs(cd - round(cd)) > 1e-6 || round(cd) < MH_METEO_GRILLE_CD_MIN ||
		    round(cd) > MH_METEO_GRILLE_CD_MAX) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "grid_deg : multiple de 0,01°, de 0,01° à 1°", 0);
			goto out;
		}
		g.grille_cd = (int32_t)round(cd);
	}
	struct {
		int idx;
		uint32_t *cible;
		int64_t lo, hi;
		const char *msg;
	} ent[] = {{REF, &g.refresh_s, 900, 86400, "refresh_s : de 900 à 86 400 secondes"},
		   {AGE, &g.age_max_s, 1800, 86400, "max_age_s : de 1 800 à 86 400 secondes"},
		   {RET, &g.conservation_j, 1, 365, "retention_days : de 1 à 365 jours"},
		   {TMO, &g.delai_s, 5, 60, "timeout_s : de 5 à 60 secondes"},
		   {ALR, &g.alerte_pct, 1, 100, "quota_alert_pct : de 1 à 100"}};
	for (size_t i = 0; i < sizeof ent / sizeof *ent; i++)
		if (f[ent[i].idx].present) {
			if (f[ent[i].idx].i < ent[i].lo || f[ent[i].idx].i > ent[i].hi) {
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr, ent[i].msg, 0);
				goto out;
			}
			*ent[i].cible = (uint32_t)f[ent[i].idx].i;
		}
	if (f[MODS].present && !modules_appliquer(f[MODS].j, &g, err, sizeof err)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err, 0);
		goto out;
	}
	mh_meteo_reglage_completer(&g); /* Open-Meteo sans adresse : le serveur inclus */
	if (!mh_meteo_reglage_ok(&g, err, sizeof err)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err, 0);
		goto out;
	}
	mh_malt_reglage alt_ancien, alt_nouveau;
	if (altitude_lire(db, &alt_ancien) < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	alt_nouveau = alt_ancien;
	if (f[ALT].present) {
		/* lecture stricte (champ inconnu, type faux, hors bornes : refusé) ; les champs absents gardent leur valeur */
		json_t *base = mh_malt_reglage_vers_json(&alt_ancien);
		bool bon = base && json_is_object(f[ALT].j) && json_object_update(base, f[ALT].j) == 0 &&
			   mh_malt_reglage_de_json(base, &alt_nouveau);
		json_decref(base);
		if (!bon) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "altitude_correction : {ecart_max_m de 0 à 5000, methode auto, standard ou temperature}", 0);
			goto out;
		}
	}
	int rep = -1;
	if (f[REPRISE].present) {
		rep = f[REPRISE].len <= MH_METEO_ID_MAX && strlen(f[REPRISE].s) == f[REPRISE].len ? mh_meteo_module_rang(f[REPRISE].s) : -1;
		if (rep < 0) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "resume_module : module inconnu de ce hub", 0);
			goto out;
		}
	}
	vers = mh_meteo_reglage_vers_json(&g, brut);
	txt = vers ? json_dumps(vers, JSON_COMPACT) : nullptr;
	if (!txt) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, u.id);
	/* effets : éteindre, changer de module ou de grille efface les valeurs et réduit l'état de chaque module
	 * à son compteur du jour, sa pause demandée par la source et sa suspension ; un changement des réglages
	 * du module actif ou une reprise lève l'arrêt au premier refus et l'attente de panne, JAMAIS le compteur
	 * du jour ni la pause demandée par la source (elle reste rattachée à l'hôte qui l'a demandée) */
	bool eteint = ancien.actif && !g.actif;
	bool module_change = strcmp(ancien.module, g.module) != 0;
	bool grille_change = ancien.grille_cd != g.grille_cd;
	int ra = g.module[0] ? mh_meteo_module_rang(g.module) : -1;
	bool reglage_module_change = ra >= 0 && !module_egal(&ancien.m[ra], &g.m[ra]);
	pthread_mutex_lock(&g_mu);
	partage_vider(); /* tout changement de réglage repart d'une réponse neuve */
	if (mh_db_begin(db) != 0) {
		pthread_mutex_unlock(&g_mu);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	tx = true;
	const char *v[3] = {CLE, txt, ids};
	PGresult *r = mh_q(db,
			   "WITH n AS (SELECT $2::jsonb AS v),"
			   " o AS (SELECT value FROM settings WHERE key = $1),"
			   " w AS (INSERT INTO settings (key, value, updated_at) SELECT $1, v, now() FROM n"
			   "       ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()"
			   "       RETURNING 1)"
			   " INSERT INTO moderation_log (actor, action, target, details)"
			   " SELECT NULLIF($3::bigint, 0), 'meteo_sources', 'sources', n.v FROM n, w"
			   " WHERE (SELECT value FROM o) IS DISTINCT FROM n.v",
			   3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && (eteint || module_change || grille_change))
		ok = donnees_effacer(db, eteint || grille_change ? nullptr : g.module, true);
	if (ok && module_change) {
		char det[160];
		snprintf(det, sizeof det, "{\"from\": \"%s\", \"to\": \"%s\"}", ancien.module, g.module);
		ok = journaliser(db, u.id, "meteo_sources_module", "sources", det);
	}
	if (ok && !eteint && !module_change && !grille_change && (reglage_module_change || rep == ra) && ra >= 0) {
		/* levée de l'arrêt : le compteur du jour et la pause demandée par la source sont gardés, seules
		 * l'attente de panne et la suspension tombent */
		mh_meteo_etat e;
		if (etat_lire_reprise(db, etat_id(&g, ra), &e) >= 0) {
			mh_meteo_etat_reprendre(&e);
			if (reglage_module_change) {
				/* adresse, modèle ou lecture de l'exécution changés : l'exécution se relit au prochain appel */
				e.exec_lu = 0;
				e.exec_vu = 0;
				e.exec_statut = 0;
				e.exec = (mh_meteo_execution){0};
			}
			ok = etat_ecrire(db, etat_id(&g, ra), &e);
		}
	}
	if (ok && rep >= 0) {
		size_t nn;
		char det[96];
		snprintf(det, sizeof det, "{\"module\": \"%s\"}", mh_meteo_registre(&nn)[rep]->id);
		ok = journaliser(db, u.id, "meteo_sources_reprise", "sources", det);
		if (ok && rep != ra) {
			mh_meteo_etat e;
			if (etat_lire_reprise(db, etat_id(&g, rep), &e) >= 0) {
				mh_meteo_etat_reprendre(&e);
				ok = etat_ecrire(db, etat_id(&g, rep), &e);
			}
		}
	}
	if (ok && (alt_nouveau.ecart_max_m != alt_ancien.ecart_max_m || alt_nouveau.methode != alt_ancien.methode)) {
		json_t *aj = mh_malt_reglage_vers_json(&alt_nouveau);
		char *at = aj ? json_dumps(aj, JSON_COMPACT) : nullptr;
		json_decref(aj);
		const char *va[2] = {CLE_ALT, at};
		PGresult *ra2 = at ? mh_q(db,
					  "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
					  " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
					  2, va, nullptr)
				   : nullptr;
		ok = at && mh_db_ok(ra2) && journaliser(db, u.id, "meteo_sources_altitude", "sources", at);
		PQclear(ra2);
		free(at);
	}
	if (ok && g.actif)
		ok = purger(db, g.conservation_j);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		pthread_mutex_unlock(&g_mu);
		tx = false;
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	tx = false;
	pthread_mutex_unlock(&g_mu);
	mh_info("météo : sources %s (module %s)", g.actif ? "allumées" : "éteintes", g.module[0] ? g.module : "aucun");
	repondre_reglage(c, db);
out:
	if (tx)
		mh_db_rollback(db);
	free(txt);
	json_decref(vers);
	json_decref(brut);
	mh_fields_free(f, NF);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ état */

static const char *etat_nom(const mh_meteo_reglage *g, int rang, const mh_meteo_etat *e, const mh_meteo_limites *l, int64_t now)
{
	if (!g->actif)
		return "eteint";
	if (!g->module[0] || mh_meteo_module_rang(g->module) != rang)
		return "inactif";
	if (e->suspendue)
		return "suspendue";
	if (e->appels_jour >= l->quota_jour)
		return "quota";
	if (mh_meteo_limite_active(e, l->hote, now))
		return "limite"; /* pause demandée par la source (429) : aucun appel avant la fin */
	if (e->echecs > 0)
		return "panne";
	if (e->dernier_statut == 400)
		return "rejet_source"; /* la dernière réponse est un refus de la demande, pas une panne */
	if (e->derniere_ok == 0)
		return "en_attente";
	if (now - e->derniere_ok > (int64_t)g->age_max_s)
		return "perimee";
	/* serveur local : valeurs lues, mais exécution du modèle trop vieille ou illisible (synchronisation arrêtée ?) */
	return mh_meteo_exec_alerte(&g->m[rang], e, now) ? "execution_ancienne" : "ok";
}

static const char *exec_statut_nom(int32_t st)
{
	return st == 200 ? "ok" : st == 0 ? "injoignable" : st < 0 ? "illisible" : "http";
}

/* Dernière exécution du modèle (réglage « local_run_check ») : heures en secondes Unix UTC, âges en
 * secondes, seuil, alerte ; rien de la réponse du serveur n'est recopié. */
static json_t *vue_execution(const mh_meteo_module *mod, const mh_meteo_reglage_module *m, const mh_meteo_etat *e,
			     int64_t now)
{
	char u[1200], mo[80] = "";
	if (!mod->exec_adresse || !mod->exec_adresse(m->url, u, sizeof u, mo, sizeof mo, nullptr, 0))
		mo[0] = 0;
	bool vu = e->exec_vu > 0;
	int64_t seuil = mh_meteo_exec_seuil(m, e);
	json_t *x = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:s, s:b, s:b}", "model",
			      mo[0] ? json_string(mo) : json_null(), "run_time", vu ? json_integer(e->exec.init) : json_null(),
			      "available_time", vu ? json_integer(e->exec.dispo) : json_null(), "age_s",
			      vu ? json_integer(now - e->exec.dispo) : json_null(), "update_interval_s",
			      vu && e->exec.intervalle ? json_integer(e->exec.intervalle) : json_null(), "max_age_s",
			      seuil ? json_integer(seuil) : json_null(), "checked_age_s",
			      e->exec_lu ? json_integer(now - e->exec_lu) : json_null(), "http_status",
			      e->exec_lu && e->exec_statut > 0 && e->exec_statut != 200 ? json_integer(e->exec_statut) : json_null(),
			      "status", e->exec_lu ? exec_statut_nom(e->exec_statut) : "pas_encore_lue", "automatic_max_age",
			      m->exec_age_max_s == 0, "alert", mh_meteo_exec_alerte(m, e, now));
	return x ? x : json_null();
}

/* GET /api/v1/meteo/sources/status */
void mh_h_c_seul_meteo_sources_etat(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	mh_meteo_reglage g;
	bool ill;
	if (reglage_lire(db, &g, &ill, nullptr) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	int64_t now = (int64_t)time(nullptr);
	size_t n;
	const mh_meteo_module *const *reg = mh_meteo_registre(&n);
	json_t *mods = json_array();
	for (size_t i = 0; mods && i < n; i++) {
		bool actif = g.actif && g.module[0] && !strcmp(g.module, reg[i]->id);
		mh_meteo_etat e = {0};
		int er = actif ? etat_lire(db, etat_id(&g, (int)i), &e) : 0;
		char hote[MH_METEO_HOTE_MAX + 1];
		mh_meteo_limites lim = limites_de(&g, (int)i, hote);
		int64_t attente = 0;
		if (actif && er == 0)
			(void)mh_meteo_peut_appeler(&e, &lim, now, &attente); /* sur une copie du compteur : remise à zéro du jour */
		json_t *o = json_pack("{s:s, s:s, s:b, s:s}", "id", reg[i]->id, "name", reg[i]->nom, "active", actif, "state",
				      er > 0 ? "illisible" : etat_nom(&g, (int)i, &e, &lim, now));
		if (o && actif) {
			json_object_set_new(o, "calls_today", json_integer(e.appels_jour));
			json_object_set_new(o, "refusals_today", json_integer(e.refus_jour));
			json_object_set_new(o, "daily_quota", json_integer(lim.quota_jour));
			json_object_set_new(o, "quota_remaining",
					    json_integer(e.appels_jour >= lim.quota_jour ? 0 : lim.quota_jour - e.appels_jour));
			json_object_set_new(o, "quota_alert", json_boolean(mh_meteo_alerte_quota(&e, &lim)));
			json_object_set_new(o, "quota_alert_pct", json_integer(lim.alerte_pct));
			json_object_set_new(o, "quota_reset_in_s", json_integer(mh_meteo_remise_a_zero_s(now)));
			json_object_set_new(o, "last_data_age_s",
					    e.derniere_ok ? json_integer(now - e.derniere_ok) : json_null());
			/* ce que la source annonce elle-même (en-têtes X-RateLimit-*), null tant qu'elle n'a rien dit */
			bool rl = e.rl_vu > 0 && e.rl_restant >= 0; /* état neuf : rien n'a été annoncé */
			json_object_set_new(o, "source_limit", rl && e.rl_limite > 0 ? json_integer(e.rl_limite) : json_null());
			json_object_set_new(o, "source_remaining", rl ? json_integer(e.rl_restant) : json_null());
			json_object_set_new(o, "source_reset_in_s",
					    rl && e.rl_reset > now ? json_integer(e.rl_reset - now) : json_null());
			json_object_set_new(o, "consecutive_failures", json_integer(e.echecs));
			json_object_set_new(o, "rejected_responses", json_integer(e.rejets));
			json_object_set_new(o, "responses_without_data", json_integer(e.sans_donnee));
			json_object_set_new(o, "source_rejections", json_integer(e.rejets_source));
			if (g.m[i].exec_lire)
				json_object_set_new(o, "model_run", vue_execution(reg[i], &g.m[i], &e, now));
			json_object_set_new(o, "last_http_status", e.dernier_statut ? json_integer(e.dernier_statut) : json_null());
			json_object_set_new(o, "last_error", e.motif[0] ? json_string(e.motif) : json_null());
			json_object_set_new(o, "next_call_in_s", json_integer(attente));
			/* fin de la pause demandée par la source (secondes Unix), null s'il n'y en a pas pour cet hôte */
			json_object_set_new(o, "limit_until",
					    mh_meteo_limite_active(&e, hote, now) ? json_integer(e.limite_jusqu) : json_null());
			json_object_set_new(o, "suspended", json_boolean(e.suspendue));
			json_object_set_new(o, "key_present", json_boolean(cle_presente(&g.m[i])));
		}
		if (o)
			(void)json_array_append_new(mods, o);
	}
	const char *vn[1] = {g.module};
	PGresult *r = mh_q(db, "SELECT count(*) FROM meteo_obs WHERE source = $1", 1, vn, nullptr);
	int64_t nobs = mh_db_ok(r) && PQntuples(r) == 1 ? mh_db_i64(r, 0, 0) : 0;
	PQclear(r);
	json_t *doc = mods ? json_pack("{s:b, s:b, s:b, s:o, s:I, s:s}", "enabled", g.actif, "local", mh_meteo_source_locale(&g),
				       "consent_required", accord_requis(&g), "modules", mods, "stored_observations",
				       (json_int_t)nobs, "note", NOTE)
			   : nullptr;
	if (doc) {
		if (g.module[0])
			json_object_set_new(doc, "module", json_string(g.module));
		else
			json_object_set_new(doc, "module", json_null());
		mh_resp_json(c, 200, doc);
	} else {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	}
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ appel d'essai */

static json_t *vue_obs(const mh_meteo_obs *o)
{
	json_t *d = json_object();
	if (!d)
		return nullptr;
	(void)json_object_set_new(d, "t_valid", json_integer(o->t_valid));
	(void)json_object_set_new(d, "p_hpa", o->a_p ? json_real(o->p_hpa) : json_null());
	(void)json_object_set_new(d, "t_c", o->a_t ? json_real(o->t_c) : json_null());
	(void)json_object_set_new(d, "rh_pct", o->a_rh ? json_real(o->rh_pct) : json_null());
	(void)json_object_set_new(d, "h_ref_m", o->a_h ? json_real(o->h_ref_m) : json_null());
	return d;
}

static json_t *vue_cellule(const mh_meteo_cellule *c)
{
	return json_pack("{s:f, s:f, s:f}", "lat", (double)c->lat_cd / 100.0, "lon", (double)c->lon_cd / 100.0, "grid_deg",
			 (double)c->pas_cd / 100.0);
}

/* Valeur à l'altitude de l'ANTENNE de la base (meteo_alt.h) : la valeur de la source reste telle quelle dans
 * « latest » ; « altitude » dit si elle a pu être ramenée à l'antenne (pression et température), comment, de
 * combien, et pourquoi sinon. Aucune altitude devinée : hauteur de la base inconnue, géoïde éteint ou absent,
 * relief non installé, écart au-dessus du plafond : refus avec sa raison. */
static void altitude_ajouter(mh_ctx *c, mh_db *db, const char *mp, const mh_meteo_cellule *cel, json_t *latest)
{
	mh_malt_reglage reg;
	mh_alt_reglages ra;
	(void)altitude_lire(db, &reg);
	(void)mh_alti_reglages(db, &ra);
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT ref_x, ref_y, ref_z FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	double h = NAN, lat = NAN, lon = NAN;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2)) {
		double x = strtod(PQgetvalue(r, 0, 0), nullptr), y = strtod(PQgetvalue(r, 0, 1), nullptr),
		       z = strtod(PQgetvalue(r, 0, 2), nullptr);
		if (mh_base_hauteur(x, y, z, &h)) {
			gc_llh p = gc_ecef_to_llh((gc_ecef){x, y, z});
			lat = p.lat;
			lon = p.lon;
		}
	}
	PQclear(r);
	json_t *a = json_object();
	if (!a)
		return;
	if (!isfinite(h)) {
		(void)json_object_set_new(a, "status", json_string("hauteur_base_inconnue"));
		(void)json_object_set_new(latest, "altitude", a);
		return;
	}
	const json_t *jp = json_object_get(latest, "p_hpa"), *jt = json_object_get(latest, "t_c"),
		     *jr = json_object_get(latest, "rh_pct"), *jh = json_object_get(latest, "h_ref_m");
	mh_meteo_obs in = {.a_p = json_is_number(jp), .a_t = json_is_number(jt), .a_rh = json_is_number(jr),
			   .a_h = json_is_number(jh), .p_hpa = json_number_value(jp), .t_c = json_number_value(jt),
			   .rh_pct = json_number_value(jr), .h_ref_m = json_number_value(jh)};
	mh_meteo_obs out;
	mh_malt_corr qp, qt;
	mh_alti_meteo(c->app, &ra, &reg, &in, (double)cel->lat_cd / 100.0, (double)cel->lon_cd / 100.0, lat, lon, h, &out,
		      &qp, &qt);
	(void)json_object_set_new(a, "status", json_string(qp.corrigee || qt.corrigee ? "corrigee" : "refusee"));
	(void)json_object_set_new(a, "pressure", mh_malt_corr_json(&qp));
	(void)json_object_set_new(a, "temperature", mh_malt_corr_json(&qt));
	(void)json_object_set_new(a, "setting", mh_malt_reglage_vers_json(&reg));
	if (qp.corrigee || qt.corrigee) {
		json_t *o = json_object();
		(void)json_object_set_new(o, "p_hpa", out.a_p ? json_real(out.p_hpa) : json_null());
		(void)json_object_set_new(o, "t_c", out.a_t ? json_real(out.t_c) : json_null());
		(void)json_object_set_new(o, "rh_pct", json_null()); /* l'humidité ne se corrige pas par ce calcul */
		(void)json_object_set_new(o, "h_ref_m", out.a_h ? json_real(out.h_ref_m) : json_null());
		(void)json_object_set_new(a, "corrected", o);
	}
	(void)json_object_set_new(latest, "altitude", a);
}

/* Accord des bases locales (non archivées) de cette case : 0 (aucune base dans la case), 1 (au moins une
 * base de la case a donné son accord), 2 (des bases, aucune avec accord), -1 (base de données en échec). */
static int cellule_accord(mh_db *db, const mh_meteo_cellule *cel)
{
	PGresult *r = mh_q(db,
			   "SELECT mountpoint, lat, lon FROM bases WHERE origin = 'local' AND state <> 'archived'"
			   " AND lat IS NOT NULL AND lon IS NOT NULL",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int rc = 0;
	for (int i = 0; i < PQntuples(r) && rc != 1; i++) {
		mh_meteo_cellule x;
		if (!mh_meteo_cellule_de(strtod(PQgetvalue(r, i, 1), nullptr), strtod(PQgetvalue(r, i, 2), nullptr), cel->pas_cd, &x) ||
		    !mh_meteo_cellule_egale(&x, cel))
			continue;
		rc = accord_donne(db, PQgetvalue(r, i, 0)) ? 1 : 2;
	}
	PQclear(r);
	return rc;
}

/* POST /api/v1/meteo/sources/{id}/essai : {lat, lon} — UN appel à la demande, sur la cellule de ce point,
 * rien n'est rangé. Le module doit être le module actif, allumé, avec une adresse. L'essai ne contourne pas
 * l'accord par base : la case d'une base locale dont aucune n'a donné son accord est refusée (409), sans
 * aucun appel ; une case sans base, ou avec une base d'accord, passe. Avec le serveur inclus, aucun accord
 * n'est requis. */
void mh_h_c_seul_meteo_sources_essai(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { LAT, LON, NF };
	mh_field f[NF] = {[LAT] = {.name = "lat", .type = MH_T_F64}, [LON] = {.name = "lon", .type = MH_T_F64}};
	size_t il = 0;
	const char *id = mh_param_len(c, "id", &il);
	mh_meteo_reglage g;
	bool ill;
	int rang = id && !c->params_bad && il <= MH_METEO_ID_MAX && strlen(id) == il ? mh_meteo_module_rang(id) : -1;
	if (rang < 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, "module inconnu de ce hub", 0);
		goto done;
	}
	if (mh_body_deny(c, "MeteoSourcesEssai", f, NF) != 0)
		goto done;
	mh_meteo_cellule cel;
	if (reglage_lire(db, &g, &ill, nullptr) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto corps;
	}
	if (!g.actif || strcmp(g.module, id) != 0 || !g.m[rang].url[0]) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "essai refusé : allumez les sources météo et choisissez ce module, avec son adresse", 0);
		goto corps;
	}
	if (!mh_meteo_cellule_de(f[LAT].d, f[LON].d, g.grille_cd, &cel)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "lat, lon : position en degrés", 0);
		goto corps;
	}
	int acc = accord_requis(&g) ? cellule_accord(db, &cel) : 1;
	if (acc < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto corps;
	}
	if (acc == 2) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "essai refusé : cette case contient une base qui n'a pas donné son accord ; rien n'est envoyé", 0);
		goto corps;
	}
	app_sortie s;
	appeler(db, &g, rang, &cel, nullptr, &s);
	char det[96];
	snprintf(det, sizeof det, "{\"module\": \"%s\", \"result\": \"%s\"}", id, app_nom(s.res));
	if (s.res != APP_OCCUPE && !journaliser(db, u.id, "meteo_sources_essai", "sources", det)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto corps;
	}
	json_t *doc = json_pack("{s:s, s:s, s:o, s:o, s:s, s:I, s:o}", "module", id, "result", app_nom(s.res), "cell",
				vue_cellule(&cel), "observation", s.res == APP_OK ? vue_obs(&s.obs) : json_null(), "message",
				s.motif, "retry_in_s", (json_int_t)s.dans_s, "http_status",
				s.http ? json_integer(s.http) : json_null());
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
corps:
	mh_fields_free(f, NF);
done:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ accord par base, valeurs d'une base */

/* Position de la base (lat, lon des réglages de la base, jamais sa hauteur) : 1 (connue), 0 (inconnue),
 * -1 (base en échec), -2 (base absente). */
static int base_position(mh_db *db, const char *mp, double *lat, double *lon)
{
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT lat, lon FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	int rc = -1;
	if (mh_db_ok(r)) {
		if (PQntuples(r) != 1)
			rc = -2;
		else if (PQgetisnull(r, 0, 0) || PQgetisnull(r, 0, 1))
			rc = 0;
		else {
			*lat = strtod(PQgetvalue(r, 0, 0), nullptr);
			*lon = strtod(PQgetvalue(r, 0, 1), nullptr);
			rc = 1;
		}
	}
	PQclear(r);
	return rc;
}

static bool accord_donne(mh_db *db, const char *mp)
{
	return mh_accord_base(db, mp, false);
}

bool mh_meteo_accords_verrouiller(mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT pg_advisory_xact_lock(hashtextextended('meteo:accord', 0))", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* Une AUTRE base avec accord est-elle dans la même cellule ? (-1 : base en échec) */
static int cellule_partagee(mh_db *db, const char *mp, const mh_meteo_cellule *cel, int pas)
{
	const char *v[2] = {CLE_ACCORD, mp};
	PGresult *r = mh_q(db,
			   "SELECT b.lat, b.lon FROM settings s JOIN bases b ON s.key = $1 || b.mountpoint"
			   " WHERE s.value = '{\"enabled\": true}'::jsonb AND b.mountpoint <> $2 AND b.state <> 'archived'"
			   " AND b.lat IS NOT NULL AND b.lon IS NOT NULL LIMIT 20000",
			   2, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int partage = 0;
	for (int i = 0; i < PQntuples(r) && !partage; i++) {
		mh_meteo_cellule x;
		if (mh_meteo_cellule_de(strtod(PQgetvalue(r, i, 0), nullptr), strtod(PQgetvalue(r, i, 1), nullptr), pas, &x) &&
		    mh_meteo_cellule_egale(&x, cel))
			partage = 1;
	}
	PQclear(r);
	return partage;
}

/* Valeurs de la case où se trouve la base `mp`, dont l'accord vient d'être effacé : effacées elles aussi, sauf si
 * une autre base avec accord est dans cette case, ou si la source est le serveur inclus. Vrai si tout s'est bien passé (position inconnue comprise). */
static bool cellule_oublier(mh_db *db, const char *mp, const mh_meteo_reglage *g)
{
	double lat, lon;
	mh_meteo_cellule cel;
	if (!accord_requis(g))
		return true; /* serveur inclus : ces valeurs ne dépendent d'aucun accord */
	int p = base_position(db, mp, &lat, &lon);
	if (p != 1 || !mh_meteo_cellule_de(lat, lon, g->grille_cd, &cel))
		return p != -1;
	int part = cellule_partagee(db, mp, &cel, g->grille_cd);
	if (part != 0)
		return part > 0;
	char la[16], lo[16];
	mh_meteo_cd_texte(cel.lat_cd, la);
	mh_meteo_cd_texte(cel.lon_cd, lo);
	const char *v[2] = {la, lo};
	PGresult *r = mh_q(db, "DELETE FROM meteo_obs WHERE cell_lat = $1::numeric AND cell_lon = $2::numeric", 2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

bool mh_meteo_accord_oublier(mh_db *db, const char *mp, int64_t acteur)
{
	bool donne = mh_accord_base(db, mp, true);
	char cle[160];
	snprintf(cle, sizeof cle, CLE_ACCORD "%s", mp);
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "DELETE FROM settings WHERE key = $1", 1, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok || !donne)
		return ok;
	mh_meteo_reglage g;
	bool ill;
	return journaliser(db, acteur, "meteo_accord_off", mp, "{\"enabled\": false, \"reason\": \"owner_changed\"}") &&
	       reglage_lire(db, &g, &ill, nullptr) == 0 && cellule_oublier(db, mp, &g);
}

/* La base est-elle encore à ce compte ? Dans la transaction, ligne de la base verrouillée : un
 * changement de propriétaire en cours est attendu, et l'accord de l'ancien ne revient pas après lui.
 * 1 (oui), 0 (la base n'est plus à lui), -1 (base en échec). */
static int encore_a_lui(mh_db *db, const char *mp, int64_t id, bool on)
{
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, id);
	const char *v[] = {mp, ids, on ? "t" : "f"};
	PGresult *r = mh_q(db, "SELECT owner_id IS NOT DISTINCT FROM $2::bigint FROM bases WHERE mountpoint = $1"
			      " AND (NOT $3::bool OR state <> 'archived') FOR SHARE", 3, v, nullptr);
	int rc = !mh_db_ok(r) ? -1 : PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	return rc;
}

/* PUT /api/v1/bases/{mp}/meteo/accord : {enabled}. Donner l'accord : le propriétaire de la base seul.
 * Le retirer : le propriétaire ou un administrateur ; les valeurs de la cellule sont effacées si aucune
 * autre base avec accord n'y est. Réponse : {mountpoint, enabled}. */
void mh_h_c_seul_bases_meteo_accord(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body_deny(c, "MeteoAccord", f, NF) != 0)
		goto out;
	if (!mh_valid_mountpoint(mp, mpl) || strlen(mp) != mpl) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto corps;
	}
	PGresult *r = mh_proprietaire_accord(db, mp, f[EN].b);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto corps;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto corps;
	}
	bool mine = !PQgetisnull(r, 0, 0) && mh_db_i64(r, 0, 0) == u.id;
	PQclear(r);
	bool on = f[EN].b;
	if (!(mine || (!on && u.role >= MH_ROLE_ADMIN))) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto corps;
	}
	mh_meteo_reglage g;
	bool ill;
	if (reglage_lire(db, &g, &ill, nullptr) != 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto corps;
	}
	int lui = !mh_meteo_accords_verrouiller(db) ? -1 : on || u.role < MH_ROLE_ADMIN ? encore_a_lui(db, mp, u.id, on) : 1;
	if (lui != 1) {
		mh_db_rollback(db);
		mh_api_error(c, lui < 0 ? MH_E_INTERNAL : MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto corps;
	}
	bool avant = mh_accord_base(db, mp, true);
	char cle[160];
	snprintf(cle, sizeof cle, CLE_ACCORD "%s", mp);
	const char *v2[1] = {cle};
	r = on ? mh_q(db,
		      "INSERT INTO settings (key, value, updated_at) VALUES ($1, '{\"enabled\": true}'::jsonb, now())"
		      " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
		      1, v2, nullptr)
	       : mh_q(db, "DELETE FROM settings WHERE key = $1", 1, v2, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && avant != on) {
		char det[96];
		snprintf(det, sizeof det, "{\"enabled\": %s}", on ? "true" : "false");
		ok = journaliser(db, u.id, on ? "meteo_accord_on" : "meteo_accord_off", mp, det);
	}
	if (ok && avant && !on)
		ok = cellule_oublier(db, mp, &g);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto corps;
	}
	if (avant != on)
		mh_info("météo : accord %s pour une base", on ? "donné" : "retiré");
	json_t *doc = json_pack("{s:s, s:b}", "mountpoint", mp, "enabled", on);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
corps:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ lecture des accords (aucun appel sortant, aucune écriture) */

/* Pourquoi la météo n'est pas proposée sur ce hub, ou nullptr si elle l'est (source allumée, module choisi,
 * adresse réglée : le même ordre que la lecture des valeurs d'une base). */
static const char *source_absente(const mh_meteo_reglage *g)
{
	if (!g->actif)
		return "sources météo éteintes";
	int rang = g->module[0] ? mh_meteo_module_rang(g->module) : -1;
	if (rang < 0)
		return "aucun module choisi";
	return g->m[rang].url[0] ? nullptr : "adresse du module non réglée";
}

/* Source choisie (identifiant du module, jamais son adresse) ; null si aucune. */
static json_t *vue_source(const mh_meteo_reglage *g)
{
	return g->module[0] ? json_string(g->module) : json_null();
}

/* {lat, lon} du centre de la case de la base (colonnes `clat`, `clat` + 1 de la ligne) : ce qui partirait vers
 * la source, jamais la position exacte. null si la base n'a pas de position. */
static json_t *vue_case(const PGresult *r, int ligne, int clat, int pas_cd)
{
	mh_meteo_cellule cel;
	if (PQgetisnull(r, ligne, clat) || PQgetisnull(r, ligne, clat + 1) ||
	    !mh_meteo_cellule_de(strtod(PQgetvalue(r, ligne, clat), nullptr), strtod(PQgetvalue(r, ligne, clat + 1), nullptr), pas_cd, &cel))
		return json_null();
	return json_pack("{s:f, s:f}", "lat", (double)cel.lat_cd / 100.0, "lon", (double)cel.lon_cd / 100.0);
}


/* GET /api/v1/bases/{mp}/meteo/accord : le propriétaire de la base, ou le personnel. `enabled` : accord donné
 * (comme la réponse du PUT) ; `available` : la météo est proposée sur ce hub ; `reason` : ce qui empêche de
 * demander la météo de cette base, null si rien ; `can_give`, `can_withdraw` : ce que CE compte peut faire
 * maintenant (mêmes règles que le PUT) ; `consent_required` faux : la source est le serveur inclus, il n'y a
 * rien à demander et un accord déjà donné est gardé tel quel ; `cell` est rendue même sans accord : c'est ce qui partirait. */
void mh_h_c_seul_bases_meteo_accord_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	size_t mpl;
	PGresult *r = nullptr;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto out;
	if (!mh_valid_mountpoint(mp, mpl) || strlen(mp) != mpl) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	const char *v[2] = {mp, CLE_ACCORD};
	r = mh_q(db,
		 "SELECT b.owner_id, b.lat, b.lon, s.key IS NOT NULL FROM bases b"
		 " LEFT JOIN settings s ON s.key = $2 || b.mountpoint AND s.value = '{\"enabled\": true}'::jsonb"
		 " WHERE b.mountpoint = $1 AND b.origin = 'local' AND b.state <> 'archived'",
		 2, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto out;
	}
	if (PQntuples(r) != 1) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	bool proprietaire = !PQgetisnull(r, 0, 0);
	bool mienne = proprietaire && mh_db_i64(r, 0, 0) == u.id;
	if (!mienne && !mh_staff(c, &u))
		goto out;
	mh_meteo_reglage g;
	bool ill;
	if (reglage_lire(db, &g, &ill, nullptr) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	bool accord = PQgetvalue(r, 0, 3)[0] == 't', requis = accord_requis(&g);
	const char *absente = source_absente(&g), *raison = absente;
	json_t *cel = vue_case(r, 0, 1, g.grille_cd);
	if (!raison && requis && !accord)
		raison = proprietaire ? "pas d'accord pour cette base" : "base sans propriétaire : personne ne peut donner l'accord";
	else if (!raison && json_is_null(cel))
		raison = "position de la base inconnue";
	json_t *doc = json_pack("{s:s, s:b, s:b, s:b, s:b, s:s?, s:b, s:b, s:b, s:o, s:f, s:o, s:o}", "mountpoint", mp, "enabled",
				accord, "local", !requis, "consent_required", requis, "available", absente == nullptr, "reason",
				raison, "can_give", requis && mienne && !accord, "can_withdraw",
				accord && (mienne || u.role >= MH_ROLE_ADMIN), "has_owner", proprietaire, "cell", cel, "grid_deg",
				(double)g.grille_cd / 100.0, "source", vue_source(&g), "attribution", vue_attribution(&g));
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	PQclear(r);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/meteo/accord/mes-bases : tout compte connecté, SES bases locales non archivées seulement (jamais
 * celles d'un autre, même pour un administrateur). `enabled` : la météo est proposée sur ce hub. */
void mh_h_c_seul_meteo_accord_mes_bases(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	PGresult *r = nullptr;
	mh_meteo_reglage g;
	bool ill;
	if (reglage_lire(db, &g, &ill, nullptr) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	char moi[24];
	snprintf(moi, sizeof moi, "%" PRId64, (int64_t)u.id);
	const char *v[2] = {moi, CLE_ACCORD};
	r = mh_q(db,
		 "SELECT b.mountpoint, b.lat, b.lon, s.key IS NOT NULL FROM bases b"
		 " LEFT JOIN settings s ON s.key = $2 || b.mountpoint AND s.value = '{\"enabled\": true}'::jsonb"
		 " WHERE b.owner_id = $1::bigint AND b.origin = 'local' AND b.state <> 'archived' ORDER BY b.mountpoint",
		 2, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto out;
	}
	json_t *bases = json_array();
	json_int_t sans = 0;
	for (int i = 0; bases && i < PQntuples(r); i++) {
		bool accord = PQgetvalue(r, i, 3)[0] == 't';
		sans += accord_requis(&g) && !accord;
		json_t *b = json_pack("{s:s, s:b, s:o}", "mountpoint", PQgetvalue(r, i, 0), "consent", accord, "cell",
				      vue_case(r, i, 1, g.grille_cd));
		if (!b || json_array_append_new(bases, b) != 0) {
			json_decref(bases);
			bases = nullptr;
		}
	}
	json_t *doc = bases ? json_pack("{s:b, s:b, s:b, s:o, s:I, s:f, s:o}", "enabled", source_absente(&g) == nullptr, "local",
					!accord_requis(&g), "consent_required", accord_requis(&g), "bases", bases,
					"without_consent", sans, "grid_deg", (double)g.grille_cd / 100.0, "source", vue_source(&g))
			    : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	PQclear(r);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/meteo?days=1..31 */
void mh_h_c_seul_bases_meteo(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "days", .type = MH_Q_I64}};
	size_t mpl;
	PGresult *r = nullptr;
	json_t *serie = nullptr;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 1) != 0 || mh_nul_500(c, mp, mpl))
		goto out;
	int64_t jours = q[0].present ? q[0].i : 1;
	if (jours < 1 || jours > 31) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "days : de 1 à 31", 0);
		goto out;
	}
	double lat = 0, lon = 0;
	int pos = base_position(db, mp, &lat, &lon);
	if (pos == -2) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	mh_meteo_reglage g;
	bool ill;
	if (pos == -1 || reglage_lire(db, &g, &ill, nullptr) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	bool accord = accord_donne(db, mp), requis = accord_requis(&g), permise = base_permise(db, &g, mp);
	int rang = g.module[0] ? mh_meteo_module_rang(g.module) : -1;
	const char *raison = nullptr;
	mh_meteo_cellule cel = {0};
	bool actif = g.actif && rang >= 0;
	if (!g.actif)
		raison = "sources météo éteintes";
	else if (rang < 0)
		raison = "aucun module choisi";
	else if (!permise)
		raison = requis ? "pas d'accord pour cette base" : "base d'un autre réseau ou archivée : pas de météo";
	else if (pos != 1 || !mh_meteo_cellule_de(lat, lon, g.grille_cd, &cel))
		raison = "position de la base inconnue";
	else if (!g.m[rang].url[0])
		raison = "adresse du module non réglée";
	serie = json_array();
	json_t *dernier = json_null();
	int64_t now = (int64_t)time(nullptr);
	char la[16] = "", lo[16] = "";
	if (!raison) {
		/* données gardées trop longtemps : purge au passage */
		if (!purger(db, g.conservation_j)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		char rs[16];
		mh_meteo_cd_texte(cel.lat_cd, la);
		mh_meteo_cd_texte(cel.lon_cd, lo);
		snprintf(rs, sizeof rs, "%" PRIu32, g.refresh_s);
		const char *vf[4] = {g.module, la, lo, rs};
		r = mh_q(db,
			 "SELECT 1 FROM meteo_obs WHERE source = $1 AND cell_lat = $2::numeric AND cell_lon = $3::numeric"
			 " AND t_fetch > now() - make_interval(secs => $4::int) LIMIT 1",
			 4, vf, nullptr);
		bool frais = mh_db_ok(r) && PQntuples(r) == 1;
		PQclear(r);
		r = nullptr;
		if (!frais) {
			app_sortie s;
			appeler(db, &g, rang, &cel, mp, &s);
			if (s.res == APP_CHANGE) {
				raison = "réglage de la source changé pendant la demande : demandez de nouveau";
				cel = (mh_meteo_cellule){0};
			} else if (!base_permise_maintenant(db, mp)) {
				/* accord effacé, ou source devenue extérieure, pendant l'appel : même réponse que sans
				 * accord, aucune valeur, pas de case */
				accord = false;
				requis = true;
				raison = "pas d'accord pour cette base";
				cel = (mh_meteo_cellule){0};
			}
		}
	}
	if (!raison) {
		char js[16];
		snprintf(js, sizeof js, "%" PRId64, jours);
		const char *vs[4] = {g.module, la, lo, js};
		r = mh_q(db,
			 "SELECT source, kind, extract(epoch FROM t_valid)::bigint, extract(epoch FROM t_fetch)::bigint,"
			 " p_hpa, t_c, rh_pct, h_ref_m, qualite, choix_station, choix_dist_km, choix_age_s, choix_ecart_alt_m,"
			 " choix_origine, p_derivee FROM meteo_obs"
			 " WHERE source = $1 AND cell_lat = $2::numeric AND cell_lon = $3::numeric"
			 " AND t_valid >= now() - make_interval(days => $4::int) ORDER BY t_valid LIMIT 5000",
			 4, vs, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			r = nullptr;
			goto out;
		}
		const mh_meteo_module *mod = mh_meteo_registre(&(size_t){0})[rang];
		for (int i = 0; i < PQntuples(r); i++) {
			int64_t tv = mh_db_i64(r, i, 2), tf = mh_db_i64(r, i, 3);
			json_t *e = json_pack("{s:s, s:s, s:s, s:I, s:I, s:I, s:o, s:o, s:o, s:o, s:i}", "source", PQgetvalue(r, i, 0),
					      "kind", PQgetvalue(r, i, 1), "license", mod->licence, "t_valid", (json_int_t)tv, "t_fetch",
					      (json_int_t)tf, "age_s", (json_int_t)(now - tv),
					      "p_hpa", PQgetisnull(r, i, 4) ? json_null() : json_real(strtod(PQgetvalue(r, i, 4), nullptr)),
					      "t_c", PQgetisnull(r, i, 5) ? json_null() : json_real(strtod(PQgetvalue(r, i, 5), nullptr)),
					      "rh_pct", PQgetisnull(r, i, 6) ? json_null() : json_real(strtod(PQgetvalue(r, i, 6), nullptr)),
					      "h_ref_m", PQgetisnull(r, i, 7) ? json_null() : json_real(strtod(PQgetvalue(r, i, 7), nullptr)),
					      "quality", (int)mh_db_i64(r, i, 8));
			/* pression calculée par la source (et non mesurée) : dit tel quel, à côté de la valeur */
			if (e)
				(void)json_object_set_new(e, "pressure_derived",
							  json_boolean(!PQgetisnull(r, i, 4) && PQgetvalue(r, i, 14)[0] == 't'));
			if (e && !PQgetisnull(r, i, 10)) {
				/* qualité du choix du module (station voisine) : distance, âge, écart d'altitude, origine */
				json_t *qc = json_pack("{s:o, s:f, s:I, s:o, s:o}", "station",
						      PQgetisnull(r, i, 9) ? json_null() : json_string(PQgetvalue(r, i, 9)), "dist_km",
						      strtod(PQgetvalue(r, i, 10), nullptr), "age_s", PQgetisnull(r, i, 11) ? 0 : mh_db_i64(r, i, 11),
						      "alt_gap_m",
						      PQgetisnull(r, i, 12) ? json_null() : json_real(strtod(PQgetvalue(r, i, 12), nullptr)),
						      "alt_origin",
						      PQgetisnull(r, i, 13) ? json_null() : json_string(PQgetvalue(r, i, 13)));
				if (qc)
					(void)json_object_set_new(e, "choice", qc);
			}
			if (e)
				(void)json_array_append_new(serie, e);
		}
		/* « dernière valeur » : la plus récente, jamais plus vieille que l'âge maximal, jamais rejetée */
		for (int i = PQntuples(r) - 1; i >= 0; i--) {
			int64_t tv = mh_db_i64(r, i, 2);
			if (mh_db_i64(r, i, 8) < 2 && now - tv <= (int64_t)g.age_max_s) {
				dernier = json_incref(json_array_get(serie, (size_t)i));
				break;
			}
			if (now - tv > (int64_t)g.age_max_s)
				break; /* les autres sont encore plus vieilles */
		}
		if (dernier == nullptr || json_is_null(dernier))
			raison = PQntuples(r) ? "valeur plus vieille que l'âge maximal" : "aucune valeur reçue";
	}
	if (dernier && json_is_object(dernier))
		altitude_ajouter(c, db, mp, &cel, dernier);
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:b, s:s, s:I, s:o, s:o, s:o, s:o, s:s}", "enabled", actif, "mountpoint", mp,
				"consent", accord, "consent_required", requis, "local", !requis, "module", g.module, "max_age_s", (json_int_t)g.age_max_s,
				"attribution", vue_attribution(&g), "cell",
				raison && !cel.pas_cd ? json_null() : vue_cellule(&cel), "latest", dernier ? dernier : json_null(),
				"series", serie, "note", NOTE);
	serie = nullptr;
	if (doc) {
		(void)json_object_set_new(doc, "reason", raison ? json_string(raison) : json_null());
		mh_resp_json(c, 200, doc);
	} else {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	}
out:
	PQclear(r);
	json_decref(serie);
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ prêté aux autres routes météo (routes_meteo_commun.h) */

mh_db *mh_meteo_entree(mh_ctx *c, mh_user *u, bool admin)
{
	return entree(c, u, admin);
}

int mh_meteo_reglage_charger(mh_db *db, mh_meteo_reglage *g)
{
	bool illisible;
	return reglage_lire(db, g, &illisible, nullptr);
}

const char *mh_meteo_absente(const mh_meteo_reglage *g)
{
	return source_absente(g);
}

bool mh_meteo_accord_requis(const mh_meteo_reglage *g)
{
	return accord_requis(g);
}

json_t *mh_meteo_attribution(const mh_meteo_reglage *g)
{
	return vue_attribution(g);
}
