/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page d'état publique des points de montage, PROPRE AU HUB C (voir etat_public.h ;
 * ROUTES_C_SEUL de tools/routes_rust.py, le hub Rust répond 404).
 *
 *   GET /points-de-montage[?lang=fr|en|es|de|it]  sans compte : la page (404 tant qu'elle est éteinte) ;
 *                                        sans ?lang=, dans la langue préférée du navigateur
 *                                        (Accept-Language), sinon en français
 *   GET /api/v1/public-status/settings   personnel : réglage en vigueur
 *   PUT /api/v1/public-status/settings   administrateur : {enabled}
 *   GET /api/v1/public-status/consent    compte connecté : accord de ses bases (personnel : toutes)
 *   PUT /api/v1/public-status/consent    {mountpoint, enabled} : donner l'accord (propriétaire de la
 *                                        base SEULEMENT) ou le retirer (propriétaire ou
 *                                        administrateur) ; journalisé, cache oublié
 *
 * Seules les bases dont le propriétaire a donné son accord paraissent (etat_public.h) : une base
 * sans accord n'est ni nommée ni comptée. L'accord retiré, elle disparaît au calcul suivant (le
 * cache est oublié tout de suite ; un retrait fait en base hors du hub, au plus tard 30 s après).
 *
 * Résistance à la charge :
 *   - la page de chaque langue est calculée au plus une fois toutes les MH_ETAT_CACHE_S secondes
 *     (une requête SQL pour toutes les langues), puis servie depuis la mémoire ; pendant un
 *     calcul, les autres demandes reçoivent la page précédente (jamais d'attente à plusieurs) ;
 *   - au-delà de MH_ETAT_PAR_SECONDE demandes par seconde, tous visiteurs confondus : 429 avec
 *     Retry-After. Le compte est global : l'adresse du visiteur n'est ni lue ni gardée.
 *   - Cache-Control public de MH_ETAT_CACHE_S secondes : un relais ou le navigateur la garde aussi.
 *
 * Politique de sécurité de contenu : toujours BLOQUANTE sur cette page, quel que soit le mode du
 * back-office (la page n'a aucun script ; son seul bloc de style est permis par son empreinte :
 * profil MH_CSP_VIE_PRIVEE de csp.h, celui de l'autre page publique sans script).
 *
 * Allumer ou éteindre est journalisé (journal du hub, sans compte ; journal de modération, avec
 * le compte). Rien n'est journalisé par demande de la page.
 */
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "attente.h"
#include "castercfg.h"
#include "comptes.h"
#include "csp.h"
#include "db.h"
#include "etat_public.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_publiques.h"
#include "sql_rust.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ réglage en base */

/* 1 allumée ; 0 éteinte ; -1 absent (éteinte) ; -2 base en échec ; -3 illisible (éteinte). */
static int etat_reglage(mh_db *db)
{
	const char *v[1] = {MH_ETAT_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			bool a = false;
			out = mh_etat_reglage_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &a) ? (a ? 1 : 0)
														      : -3;
		}
	}
	PQclear(r);
	return out;
}

/* ------------------------------------------------------------------ cache */

typedef struct {
	bool allumee;
	char *page[MH_ETAT_NLANGUES];
	size_t len[MH_ETAT_NLANGUES];
	char *csp[MH_ETAT_NLANGUES];
} contenu;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static contenu g_c;         /* dernier contenu calculé */
static bool g_pret;         /* g_c est valable */
static double g_calcule_a;  /* horloge monotone du calcul */
static bool g_en_calcul;    /* un fil calcule */
static uint64_t g_epoque;   /* changée par le réglage : un calcul commencé avant est jeté */

static _Atomic int64_t g_seconde;
static _Atomic unsigned g_dans_seconde;

static double maintenant_mono(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void contenu_free(contenu *k)
{
	for (int l = 0; l < MH_ETAT_NLANGUES; l++) {
		free(k->page[l]);
		free(k->csp[l]);
		k->page[l] = k->csp[l] = nullptr;
		k->len[l] = 0;
	}
	k->allumee = false;
}

/* Le réglage a changé : le prochain appel recalcule. */
static void oublier(void)
{
	pthread_mutex_lock(&g_mu);
	contenu_free(&g_c);
	g_pret = false;
	g_epoque++;
	pthread_mutex_unlock(&g_mu);
	mh_publiques_oublier(); /* /couverture et son GeoJSON montrent aussi les bases avec accord */
}

/* Lit les bases et rend chaque page. 0, ou -1 (base, mémoire). */
static int calculer(mh_app *app, contenu *k)
{
	mh_db *db = mh_db_acquire(app->db, 2000);
	if (!db)
		return -1;
	int m = etat_reglage(db);
	if (m == -2) {
		mh_db_release(app->db, db);
		return -1;
	}
	k->allumee = m == 1;
	if (!k->allumee) {
		mh_db_release(app->db, db);
		return 0;
	}
	PGresult *r = mh_q(
	    db,
	    "SELECT b.mountpoint, b.identifier, b.country, b.network, b.lat, b.lon, b.str_line,"
	    " COALESCE(b.last_seen_at > now() - interval '2 minutes', false), b.last_seen_at IS NOT NULL,"
	    " extract(epoch FROM now() - b.last_seen_at)::float8, q.at IS NOT NULL, q.msg_counts::text, q.sats::text,"
	    " CASE WHEN q.window_s > 0 THEN q.bytes * 8.0 / q.window_s / 1000.0 END::float8"
	    " FROM bases b LEFT JOIN LATERAL (SELECT s.at, s.msg_counts, s.sats, s.bytes, s.window_s FROM stream_qc s"
	    " WHERE s.mountpoint = b.mountpoint AND s.at > now() - interval '1 hour' ORDER BY s.at DESC LIMIT 1) q ON true"
	    " WHERE b.origin = 'local'" MH_ATTENTE_HORS " AND b.state IN ('validation', 'active', 'degraded')"
	    " AND EXISTS (SELECT 1 FROM settings a WHERE a.key = '" MH_ETAT_CLE_ACCORD "' || b.mountpoint"
	    " AND a.value = '{\"enabled\": true}'::jsonb)"
	    " ORDER BY b.mountpoint LIMIT 5000",
	    0, nullptr, nullptr);
	mh_db_release(app->db, db);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int n = PQntuples(r);
	mh_etat_base *b = calloc(n > 0 ? (size_t)n : 1, sizeof *b);
	mh_buf *lignes = calloc(n > 0 ? (size_t)n : 1, sizeof *lignes);
	int rc = b && lignes ? 0 : -1;
	size_t nb = 0;
	for (int i = 0; rc == 0 && i < n; i++) {
		const char *mp = PQgetvalue(r, i, 0);
		/* Même choix que la table des sources (castercfg.c, mh_caster_render). */
		if (!mh_valid_mountpoint(mp, strlen(mp)))
			continue;
		mh_buf *l = &lignes[nb];
		mh_buf_init(l, 64 * 1024);
		char want[128];
		snprintf(want, sizeof want, "STR;%s;", mp);
		const char *sl = PQgetisnull(r, i, 6) ? nullptr : PQgetvalue(r, i, 6);
		if (sl && !strncmp(sl, want, strlen(want))) {
			mh_buf_puts(l, sl);
		} else {
			bool pos = !PQgetisnull(r, i, 4) && !PQgetisnull(r, i, 5);
			double la = pos ? strtod(PQgetvalue(r, i, 4), nullptr) : 0.0;
			double lo = pos ? strtod(PQgetvalue(r, i, 5), nullptr) : 0.0;
			mh_str_line(mp, PQgetvalue(r, i, 1), PQgetvalue(r, i, 3), PQgetvalue(r, i, 2), la, lo, l);
			/* Sans position connue, la table des sources écrit 0 ; la page n'en montre aucune :
			 * la ligne est coupée avant la latitude (champ 9). */
			if (!pos && l->data) {
				size_t pv = 0;
				for (size_t j = 0; j < l->len; j++)
					if (l->data[j] == ';' && ++pv == 9) {
						l->len = j;
						l->data[j] = '\0';
						break;
					}
			}
		}
		if (mh_buf_failed(l)) {
			rc = -1;
			mh_buf_free(l);
			break;
		}
		mh_etat_base *e = &b[nb++];
		e->ligne = l->data ? l->data : "";
		e->ligne_len = l->len;
		e->en_ligne = !strcmp(PQgetvalue(r, i, 7), "t");
		e->vue = !strcmp(PQgetvalue(r, i, 8), "t");
		e->age_s = e->vue && !PQgetisnull(r, i, 9) ? strtod(PQgetvalue(r, i, 9), nullptr) : -1.0;
		e->mesure = !strcmp(PQgetvalue(r, i, 10), "t");
		if (e->mesure) {
			e->messages = PQgetvalue(r, i, 11);
			e->messages_len = (size_t)PQgetlength(r, i, 11);
			e->sats = PQgetvalue(r, i, 12);
			e->sats_len = (size_t)PQgetlength(r, i, 12);
			e->kbits = PQgetisnull(r, i, 13) ? -1.0 : strtod(PQgetvalue(r, i, 13), nullptr);
		}
	}
	int64_t maj = (int64_t)time(nullptr);
	for (int lg = 0; rc == 0 && lg < MH_ETAT_NLANGUES; lg++) {
		mh_buf p;
		mh_buf_init(&p, (size_t)8 * 1024 * 1024);
		mh_etat_page((mh_etat_langue)lg, b, nb, maj, &p);
		if (mh_buf_failed(&p) || !p.data) {
			mh_buf_free(&p);
			rc = -1;
			break;
		}
		k->page[lg] = mh_buf_steal(&p, &k->len[lg]);
		mh_buf_free(&p);
		k->csp[lg] = k->page[lg] ? mh_csp_pour(MH_CSP_VIE_PRIVEE, k->page[lg], k->len[lg], nullptr, 0) : nullptr;
		if (!k->page[lg] || !k->csp[lg])
			rc = -1;
	}
	if (lignes)
		for (size_t i = 0; i < nb; i++)
			mh_buf_free(&lignes[i]);
	free(lignes);
	free(b);
	PQclear(r);
	return rc;
}

/* Vrai si cette demande tient dans le débit de la seconde en cours. */
static bool dans_le_debit(void)
{
	int64_t s = (int64_t)time(nullptr), vue = atomic_load(&g_seconde);
	if (vue != s && atomic_compare_exchange_strong(&g_seconde, &vue, s))
		atomic_store(&g_dans_seconde, 0);
	return atomic_fetch_add(&g_dans_seconde, 1) < MH_ETAT_PAR_SECONDE;
}

static void attendre(mh_ctx *c, int status, const char *msg)
{
	mh_resp_text(c, status, "text/plain; charset=utf-8", msg, strlen(msg));
	mh_resp_header(&c->resp, "retry-after", "1");
	mh_resp_header(&c->resp, "cache-control", "no-store");
}

/* Sert le contenu (verrou tenu). */
static void servir(mh_ctx *c, const contenu *k, mh_etat_langue l)
{
	if (!k->allumee || !k->page[l]) {
		c->resp.status = 404; /* éteinte : comme une adresse inconnue (et comme le hub Rust) */
		return;
	}
	mh_resp_text(c, 200, "text/html; charset=utf-8", k->page[l], k->len[l]);
	char cc[48];
	snprintf(cc, sizeof cc, "public, max-age=%d", MH_ETAT_CACHE_S);
	mh_resp_header(&c->resp, "cache-control", cc);
	mh_resp_header(&c->resp, "content-security-policy", k->csp[l]);
	mh_resp_header(&c->resp, "content-language", mh_etat_code(l));
	mh_resp_header(&c->resp, "vary", "Accept-Language");
}

/* GET /points-de-montage */
void mh_h_c_seul_etat_page(mh_ctx *c)
{
	if (!dans_le_debit()) {
		attendre(c, 429, "Trop de demandes : réessayez dans une seconde.\n");
		return;
	}
	mh_qfield q[1] = {{.name = "lang", .type = MH_Q_STR}};
	if (mh_query(c, q, 1) != 0)
		return;
	/* ?lang= d'abord ; sans lui, la langue préférée du navigateur (Accept-Language) ; sinon le français. */
	const mh_slice *al = mh_header_str(c, "accept-language");
	mh_etat_langue l = q[0].present ? mh_etat_langue_de(q[0].s, q[0].len)
					: mh_etat_langue_accept(al ? al->p : nullptr, al ? al->n : 0);
	mh_qfields_free(q, 1);

	pthread_mutex_lock(&g_mu);
	double t = maintenant_mono();
	if (g_pret && t - g_calcule_a < (double)MH_ETAT_CACHE_S && t >= g_calcule_a) {
		servir(c, &g_c, l);
		pthread_mutex_unlock(&g_mu);
		return;
	}
	if (g_en_calcul) {
		/* Un autre fil calcule : la page précédente, ou un nouvel essai dans une seconde. */
		if (g_pret)
			servir(c, &g_c, l);
		else
			attendre(c, 503, "Page en préparation : réessayez dans une seconde.\n");
		pthread_mutex_unlock(&g_mu);
		return;
	}
	g_en_calcul = true;
	uint64_t epoque = g_epoque;
	pthread_mutex_unlock(&g_mu);

	contenu k = {0};
	int rc = calculer(c->app, &k);

	pthread_mutex_lock(&g_mu);
	g_en_calcul = false;
	if (rc == 0 && epoque == g_epoque) {
		contenu_free(&g_c);
		g_c = k;
		g_pret = true;
		g_calcule_a = maintenant_mono();
		servir(c, &g_c, l);
	} else if (rc == 0) {
		/* Réglage changé pendant le calcul : servi une fois, pas gardé. */
		servir(c, &k, l);
		contenu_free(&k);
	} else {
		contenu_free(&k);
		if (g_pret)
			servir(c, &g_c, l); /* base en échec : la page précédente */
		else
			attendre(c, 503, "Page indisponible pour l’instant : réessayez plus tard.\n");
	}
	pthread_mutex_unlock(&g_mu);
}

/* ------------------------------------------------------------------ réglage */

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *cible, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, cible, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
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

/* {enabled, origin, default_enabled, setting_unreadable, path, languages, cache_s, per_second} */
static void repondre(mh_ctx *c, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *langs = json_array();
	for (int l = 0; langs && l < MH_ETAT_NLANGUES; l++)
		json_array_append_new(langs, json_string(mh_etat_code((mh_etat_langue)l)));
	json_t *doc = langs ? json_pack("{s:b, s:s, s:b, s:b, s:s, s:o, s:i, s:i}", "enabled", m == 1, "origin",
					m >= 0 ? "reglage" : "defaut", "default_enabled", 0, "setting_unreadable",
					m == -3, "path", "/points-de-montage", "languages", langs, "cache_s", MH_ETAT_CACHE_S,
					"per_second", MH_ETAT_PAR_SECONDE)
			    : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/public-status/settings */
void mh_h_c_seul_etat_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, etat_reglage(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/public-status/settings : {enabled}. */
void mh_h_c_seul_etat_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "PublicStatusSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = etat_reglage(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_ETAT_CLE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? "public_status_on" : "public_status_off", MH_ETAT_CLE,
			     on ? "{\"enabled\": true}" : "{\"enabled\": false}");
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	oublier();
	if ((avant == 1) != on)
		mh_info("page d'état publique : %s dans le back-office", on ? "allumée" : "éteinte");
	repondre(c, etat_reglage(db));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ accord des propriétaires */

/* GET /api/v1/public-status/consent : {grid_m, bases: [{mountpoint, enabled, mine}]} ; le
 * propriétaire voit ses bases, le personnel toutes les bases locales (non archivées). */
void mh_h_c_seul_etat_accord_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	char id[32];
	mh_i64s(u.id, id);
	const char *v[2] = {id, u.role >= MH_ROLE_OPERATOR ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "SELECT b.mountpoint, EXISTS (SELECT 1 FROM settings a WHERE a.key = '" MH_ETAT_CLE_ACCORD
			   "' || b.mountpoint AND a.value = '{\"enabled\": true}'::jsonb),"
			   " COALESCE(b.owner_id = $1::bigint, false)"
			   " FROM bases b WHERE b.origin = 'local'" MH_ATTENTE_HORS " AND b.state <> 'archived'"
			   " AND (b.owner_id = $1::bigint OR $2::boolean) ORDER BY b.mountpoint LIMIT 5000",
			   2, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	json_t *bases = json_array();
	for (int i = 0; bases && i < PQntuples(r); i++)
		json_array_append_new(bases, json_pack("{s:s, s:b, s:b}", "mountpoint", PQgetvalue(r, i, 0), "enabled",
						      !strcmp(PQgetvalue(r, i, 1), "t"), "mine",
						      !strcmp(PQgetvalue(r, i, 2), "t")));
	PQclear(r);
	json_t *doc = bases ? json_pack("{s:i, s:o}", "grid_m", MH_ETAT_GRILLE_M, "bases", bases) : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/public-status/consent : {mountpoint, enabled}. Donner l'accord : le propriétaire de
 * la base seul (pas même l'administrateur à sa place). Le retirer : le propriétaire ou un
 * administrateur. Réponse : {mountpoint, enabled}. */
void mh_h_c_seul_etat_accord_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	enum { MP, EN, NF };
	mh_field f[NF] = {[MP] = {.name = "mountpoint", .type = MH_T_STR}, [EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "PublicStatusConsent", f, NF) != 0)
		goto out;
	if (!mh_valid_mountpoint(f[MP].s, f[MP].len) || strlen(f[MP].s) != f[MP].len) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	bool on = f[EN].b;
	char cle[160];
	snprintf(cle, sizeof cle, "%s%s", MH_ETAT_CLE_ACCORD, f[MP].s);
	const char *v1[2] = {f[MP].s, cle};
	PGresult *r = mh_q(db,
			   "SELECT b.owner_id, EXISTS (SELECT 1 FROM settings a WHERE a.key = $2"
			   " AND a.value = '{\"enabled\": true}'::jsonb)"
			   " FROM bases b WHERE b.mountpoint = $1 AND b.origin = 'local'" MH_ATTENTE_HORS " AND b.state <> 'archived'",
			   2, v1, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	bool mine = !PQgetisnull(r, 0, 0) && mh_db_i64(r, 0, 0) == u.id;
	bool avant = !strcmp(PQgetvalue(r, 0, 1), "t");
	PQclear(r);
	if (!(mine || (!on && u.role >= MH_ROLE_ADMIN))) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v2[1] = {cle};
	r = on ? mh_q(db,
		      "INSERT INTO settings (key, value, updated_at) VALUES ($1, '{\"enabled\": true}'::jsonb, now())"
		      " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
		      1, v2, nullptr)
	       : mh_q(db, "DELETE FROM settings WHERE key = $1", 1, v2, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && avant != on)
		ok = journal(db, &u, on ? "public_status_consent_on" : "public_status_consent_off", f[MP].s,
			     on ? "{\"enabled\": true}" : "{\"enabled\": false}");
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	oublier();
	if (avant != on)
		mh_info("page d'état publique : accord %s pour %s", on ? "donné" : "retiré", f[MP].s);
	json_t *doc = json_pack("{s:s, s:b}", "mountpoint", f[MP].s, "enabled", on);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
