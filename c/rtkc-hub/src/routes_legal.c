/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Éditeur des textes légaux (Système › Textes légaux), PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Modèles, cases et contrôles : legal.c.
 *
 *   GET  /api/v1/legal                        personnel : cases et état de chaque document
 *   PUT  /api/v1/legal/fields                 administrateur : {cle: valeur | null, …}
 *   GET  /api/v1/legal/{kind}?lang=fr|en      personnel : brouillon, aperçu, cases manquantes
 *   PUT  /api/v1/legal/{kind}?lang=fr|en      administrateur : {draft_md: texte | null (modèle)}
 *   POST /api/v1/legal/{kind}/publish?lang=   administrateur : publie le texte rempli (409 s'il
 *                                             reste une case à remplir)
 *   GET  /api/v1/legal/{kind}/public?lang=    sans compte : version publiée (HTML), 404 sinon
 *
 * Sans migration : table `settings`, clés « legal:fields » ({cle: valeur}) et
 * « legal:text:<kind>:<lang> » ({draft, published, published_at}). Rien de personnel n'est
 * collecté ; chaque changement est noté dans moderation_log (legal_fields, legal_draft,
 * legal_published), purgé avec les identifiants. Le journal du hub ne porte que des numéros de
 * compte.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "conservation_db.h"
#include "json.h"
#include "legal.h"
#include "log.h"
#include "markdown.h"
#include "nom_hub.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_publiques.h"

#include "mh_common.h"

#define CLE_CASES "legal:fields"

/* Valeur JSON de la clé de `settings` : 0 et `*out` (nullptr si absente), ou -1. */
static int lire(mh_db *db, const char *cle, json_t **out)
{
	*out = nullptr;
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int rc = 0;
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		*out = json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, nullptr);
		if (!*out)
			rc = -1;
	}
	PQclear(r);
	return rc;
}

static int ecrire(mh_db *db, const char *cle, const json_t *val)
{
	char *t = json_dumps(val, JSON_COMPACT);
	if (!t)
		return -1;
	const char *v[2] = {cle, t};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(t);
	return ok ? 0 : -1;
}

static void noter(mh_db *db, int64_t acteur, const char *action, const char *cible)
{
	char as[32];
	mh_i64s(acteur, as);
	const char *v[3] = {as, action, cible};
	PGresult *r = mh_q(db,
			   "INSERT INTO moderation_log (actor, action, target, details)"
			   " VALUES (NULLIF($1::bigint, 0), $2, $3, '{}'::jsonb)",
			   3, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("textes légaux : action %s non notée dans moderation_log", action);
	PQclear(r);
}

/* Valeurs des cases pour le remplissage. */
typedef struct {
	const json_t *cases;
	char jours[16];
	const char *nom_hub;
	char nom_hub_buf[4 * MH_NOM_HUB_MAX + 1];
} valeurs;

/* Nom du hub réglé par l'administrateur (réglage « hub:name », Système › Serveur, titre affiché),
 * revérifié comme à la lecture de GET /api/v1/branding/name ; sans réglage valable : le nom par
 * défaut (MH_NOM_HUB_DEFAUT). Décision du 17/12/2026 (recette de l'interface) : les textes légaux
 * portent ce nom, plus celui de HUB_TOTP_ISSUER. 0, ou -1 si la base refuse. */
static int nom_hub_lu(mh_db *db, char *out, size_t n)
{
	const char *v[1] = {MH_NOM_HUB_CLE};
	PGresult *r = mh_q(db, "SELECT value FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	snprintf(out, n, "%s", MH_NOM_HUB_DEFAUT);
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), JSON_DECODE_ANY, nullptr);
		char *nom = nullptr;
		if (j && json_is_string(j) && mh_nom_hub_nettoyer(json_string_value(j), json_string_length(j), &nom) == MH_NOM_OK &&
		    strlen(nom) < n)
			snprintf(out, n, "%s", nom);
		free(nom);
		json_decref(j);
	}
	PQclear(r);
	return 0;
}

static const char *valeur(void *ctx, const mh_legal_case *c)
{
	const valeurs *v = ctx;
	if (!strcmp(c->cle, "conservation_jours"))
		return v->jours;
	if (!strcmp(c->cle, "nom_du_hub"))
		return v->nom_hub;
	return json_string_value(json_object_get(v->cases, c->cle));
}

/* Contexte d'une requête : cases saisies, valeurs automatiques. 0, ou -1 et 500 écrit. */
static int charger(mh_ctx *c, mh_db *db, json_t **cases, valeurs *v)
{
	if (lire(db, CLE_CASES, cases) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "réglage legal:fields illisible", 0);
		return -1;
	}
	if (!*cases)
		*cases = json_object();
	mh_conservation cons;
	int32_t reglage;
	bool illisible;
	char err[256];
	if (!*cases || mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0) {
		json_decref(*cases);
		*cases = nullptr;
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return -1;
	}
	v->cases = *cases;
	snprintf(v->jours, sizeof v->jours, "%d", (int)cons.plafond);
	if (nom_hub_lu(db, v->nom_hub_buf, sizeof v->nom_hub_buf) != 0) {
		json_decref(*cases);
		*cases = nullptr;
		mh_api_error(c, MH_E_INTERNAL, nullptr, "lecture du nom du hub", 0);
		return -1;
	}
	v->nom_hub = v->nom_hub_buf;
	return 0;
}

static void cle_texte(const mh_legal_doc *d, const char *langue, char out[96])
{
	snprintf(out, 96, "legal:text:%s:%s", d->genre, langue);
}

/* État d'un document dans une langue. */
typedef struct {
	json_t *stock;   /* {draft, published, published_at} ou nullptr */
	const char *md;  /* brouillon, ou le modèle */
	mh_buf rempli;   /* texte rempli */
	mh_legal_bilan bilan;
	bool publie_a_jour;
} etat;

static int etat_lire(mh_db *db, const mh_legal_doc *d, const char *langue, valeurs *v, etat *e)
{
	memset(e, 0, sizeof *e);
	mh_buf_init(&e->rempli, (size_t)1024 * 1024);
	char cle[96];
	cle_texte(d, langue, cle);
	if (lire(db, cle, &e->stock) != 0)
		return -1;
	const char *brouillon = json_string_value(json_object_get(e->stock, "draft"));
	e->md = brouillon ? brouillon : mh_legal_modele(d, langue);
	if (mh_legal_remplir(e->md, strlen(e->md), langue, valeur, v, &e->rempli, &e->bilan) != 0)
		return -1;
	const char *pub = json_string_value(json_object_get(e->stock, "published"));
	e->publie_a_jour = pub && e->rempli.data && !strcmp(pub, e->rempli.data);
	return 0;
}

static void etat_free(etat *e)
{
	json_decref(e->stock);
	mh_buf_free(&e->rempli);
}

static json_t *cles_json(const char tab[][MH_LEGAL_CLE_MAX + 1], size_t n)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < n; i++)
		if (json_array_append_new(a, json_string(tab[i])) != 0) {
			json_decref(a);
			return nullptr;
		}
	return a;
}

static const char *nom_etat(const etat *e)
{
	if (e->publie_a_jour && e->bilan.n_manquantes == 0 && e->bilan.n_inconnues == 0)
		return "publie";
	if (e->bilan.n_manquantes || e->bilan.n_inconnues || e->bilan.en_trop)
		return "a_remplir";
	return "pret";
}

static json_t *opt_str(const json_t *o, const char *k)
{
	const char *s = json_string_value(json_object_get(o, k));
	return s ? json_string(s) : json_null();
}

/* Résumé d'un document dans une langue (liste). */
static json_t *resume(const etat *e)
{
	return json_pack("{s:s, s:I, s:o, s:o, s:o, s:b}", "state", nom_etat(e), "missing_n",
			 (json_int_t)(e->bilan.n_manquantes + e->bilan.en_trop), "missing",
			 cles_json(e->bilan.manquantes, e->bilan.n_manquantes), "unknown",
			 cles_json(e->bilan.inconnues, e->bilan.n_inconnues), "published_at",
			 opt_str(e->stock, "published_at"), "draft_saved",
			 json_is_string(json_object_get(e->stock, "draft")));
}

/* Compte vérifié : personnel (lecture) ou administrateur (écriture). Rend la connexion, ou
 * nullptr et la réponse écrite. `u` rempli (à libérer) si rendu non nul. */
static mh_db *entree(mh_ctx *c, bool admin, mh_user *u)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = admin ? mh_require(c, u, MH_ROLE_ADMIN) && mh_require_human(c, u) == 0 : mh_staff(c, u);
	if (!ok) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* Document et langue de la requête ; nullptr et 404/400 écrits sinon. */
static const mh_legal_doc *doc_de(mh_ctx *c, const char **langue, mh_qfield *q)
{
	size_t gl;
	const char *g = mh_param_len(c, "kind", &gl);
	const mh_legal_doc *d = g ? mh_legal_doc_trouver(g, gl) : nullptr;
	if (!d) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return nullptr;
	}
	if (mh_query(c, q, 1) != 0)
		return nullptr;
	*langue = !q->present ? "fr" : q->len == 2 && !memcmp(q->s, "fr", 2) ? "fr" : q->len == 2 && !memcmp(q->s, "en", 2) ? "en" : nullptr;
	if (!*langue) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "langue : fr ou en", 0);
		return nullptr;
	}
	return d;
}

/* GET /api/v1/legal */
void mh_h_c_seul_legal_list(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, false, &u);
	if (!db)
		return;
	json_t *cases = nullptr, *lc = json_array(), *ld = json_array();
	valeurs v;
	if (!lc || !ld || charger(c, db, &cases, &v) != 0)
		goto out;
	for (size_t i = 0; i < mh_legal_cases_n; i++) {
		const mh_legal_case *k = &mh_legal_cases[i];
		json_t *opts = json_null();
		if (k->type == MH_LEGAL_CHOIX) {
			opts = json_array();
			for (const mh_legal_option *o = k->options; opts && o->code; o++)
				json_array_append_new(opts, json_pack("{s:s, s:s, s:s}", "code", o->code, "fr", o->fr, "en", o->en));
		}
		const char *val = valeur(&v, k);
		json_t *o = json_pack("{s:s, s:s, s:s, s:o, s:o, s:s, s:o, s:o, s:b, s:b, s:o, s:o}", "key", k->cle, "label", k->libelle,
				      "label_en", k->label, "help", k->aide ? json_string(k->aide) : json_null(), "help_en",
				      k->aide_en ? json_string(k->aide_en) : json_null(), "type",
				      k->type == MH_LEGAL_CHOIX ? "choice" : k->type == MH_LEGAL_AUTO ? "auto" : "text",
				      "options", opts ? opts : json_null(), "value", val ? json_string(val) : json_null(),
				      "filled", val && *val, "optional", k->vide_fr != nullptr, "empty_text",
				      k->vide_fr ? json_string(k->vide_fr) : json_null(), "empty_text_en",
				      k->vide_en ? json_string(k->vide_en) : json_null());
		if (!o || json_array_append_new(lc, o) != 0)
			goto fail;
	}
	for (size_t i = 0; i < mh_legal_docs_n; i++) {
		const mh_legal_doc *d = &mh_legal_docs[i];
		etat fr, en;
		int a = etat_lire(db, d, "fr", &v, &fr), b = etat_lire(db, d, "en", &v, &en);
		json_t *o = a == 0 && b == 0 ? json_pack("{s:s, s:s, s:s, s:o, s:o}", "kind", d->genre, "title", d->titre,
							 "title_en", d->title, "fr", resume(&fr), "en", resume(&en))
					     : nullptr;
		etat_free(&fr);
		etat_free(&en);
		if (!o || json_array_append_new(ld, o) != 0)
			goto fail;
	}
	mh_resp_json(c, 200, json_pack("{s:o, s:o, s:[s,s]}", "fields", lc, "documents", ld, "langs", "fr", "en"));
	lc = ld = nullptr;
	goto out;
fail:
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	json_decref(lc);
	json_decref(ld);
	json_decref(cases);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* Document complet d'un texte (GET, PUT, publish). */
static void repondre_doc(mh_ctx *c, mh_db *db, const mh_legal_doc *d, const char *langue, valeurs *v)
{
	etat e;
	mh_buf html;
	mh_buf_init(&html, (size_t)4 * 1024 * 1024);
	if (etat_lire(db, d, langue, v, &e) != 0 || mh_markdown_html(e.rempli.data ? e.rempli.data : "", e.rempli.len, &html) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_t *brouillon = json_object_get(e.stock, "draft");
	/* L'aperçu passe le même contrôle que la publication : une case changée après coup (adresse
	 * « javascript: » par exemple) ne doit pas donner de lien dangereux à l'écran du personnel.
	 * Refusé : pas d'aperçu, la raison à la place, et le texte n'est pas publiable. */
	const char *refus = mh_legal_html_refus(html.data ? html.data : "", html.len);
	mh_resp_json(c, 200,
		     json_pack("{s:s, s:s, s:s, s:o, s:s, s:s, s:s, s:o, s:o, s:o, s:o, s:o, s:o, s:s, s:b}", "kind",
			       d->genre, "lang", langue, "title", !strcmp(langue, "en") ? d->title : d->titre, "draft_md",
			       json_is_string(brouillon) ? json_copy(brouillon) : json_null(), "template_md",
			       mh_legal_modele(d, langue), "text_md", e.md, "filled_md", e.rempli.data ? e.rempli.data : "",
			       "html", refus ? json_null() : json_stringn(html.data ? html.data : "", html.len),
			       "html_refused", refus ? json_string(refus) : json_null(), "missing",
			       cles_json(e.bilan.manquantes, e.bilan.n_manquantes), "unknown",
			       cles_json(e.bilan.inconnues, e.bilan.n_inconnues), "published_md",
			       opt_str(e.stock, "published"), "published_at", opt_str(e.stock, "published_at"), "state",
			       nom_etat(&e), "publishable",
			       !refus && !e.bilan.n_manquantes && !e.bilan.n_inconnues && !e.bilan.en_trop));
out:
	etat_free(&e);
	mh_buf_free(&html);
}

/* GET /api/v1/legal/{kind}?lang= */
void mh_h_c_seul_legal_get(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, false, &u);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "lang", .type = MH_Q_STR}};
	json_t *cases = nullptr;
	valeurs v;
	const char *langue;
	const mh_legal_doc *d = doc_de(c, &langue, q);
	if (d && charger(c, db, &cases, &v) == 0)
		repondre_doc(c, db, d, langue, &v);
	json_decref(cases);
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/legal/{kind}?lang= {draft_md} */
void mh_h_c_seul_legal_put(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, &u);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "lang", .type = MH_Q_STR}};
	json_t *cases = nullptr, *corps = nullptr, *stock = nullptr;
	mh_buf rempli, html;
	mh_buf_init(&rempli, (size_t)1024 * 1024);
	mh_buf_init(&html, (size_t)4 * 1024 * 1024);
	valeurs v;
	const char *langue;
	const mh_legal_doc *d = doc_de(c, &langue, q);
	if (!d || mh_body_value(c, &corps) != 0)
		goto out;
	const json_t *b = json_object_get(corps, "draft_md");
	if (!json_is_object(corps) || json_object_size(corps) != 1 || !b || !(json_is_string(b) || json_is_null(b))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "corps attendu : {\"draft_md\": texte, ou null pour le modèle}", 0);
		goto out;
	}
	if (charger(c, db, &cases, &v) != 0)
		goto out;
	if (json_is_string(b)) {
		const char *t = json_string_value(b);
		size_t n = json_string_length(b);
		const char *refus = mh_legal_texte_refus(t, n);
		mh_legal_bilan bilan;
		if (!refus && (mh_legal_remplir(t, n, langue, valeur, &v, &rempli, &bilan) != 0 ||
			       mh_markdown_html(rempli.data ? rempli.data : "", rempli.len, &html) != 0))
			refus = "texte trop long une fois rempli";
		if (!refus)
			refus = mh_legal_html_refus(html.data ? html.data : "", html.len);
		if (refus) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, refus, 0);
			goto out;
		}
	}
	char cle[96];
	cle_texte(d, langue, cle);
	if (lire(db, cle, &stock) != 0 || (!stock && !(stock = json_object())) ||
	    json_object_set_new(stock, "draft", json_deep_copy(b)) != 0 || ecrire(db, cle, stock) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	noter(db, u.id, "legal_draft", cle + 11);
	mh_info("textes légaux : brouillon %s enregistré par le compte %" PRId64, cle + 11, u.id);
	repondre_doc(c, db, d, langue, &v);
out:
	json_decref(corps);
	json_decref(stock);
	json_decref(cases);
	mh_buf_free(&rempli);
	mh_buf_free(&html);
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/legal/fields {cle: valeur | null} */
void mh_h_c_seul_legal_fields(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, &u);
	if (!db)
		return;
	json_t *corps = nullptr, *cases = nullptr;
	if (mh_body_value(c, &corps) != 0)
		goto out;
	if (!json_is_object(corps) || json_object_size(corps) == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "corps attendu : {\"cle\": valeur, ou null pour vider}", 0);
		goto out;
	}
	const char *k;
	json_t *val;
	json_object_foreach(corps, k, val) {
		const mh_legal_case *lc = mh_legal_case_trouver(k, strlen(k));
		const char *refus = !lc ? "case inconnue"
				    : json_is_null(val) ? (lc->type == MH_LEGAL_AUTO ? "case remplie par le hub" : nullptr)
				    : !json_is_string(val) ? "valeur attendue : texte ou null"
							   : mh_legal_valeur_refus(lc, json_string_value(val), json_string_length(val));
		if (refus) {
			mh_buf m;
			mh_buf_init(&m, 1024);
			mh_buf_putf(&m, "%s : %s", lc ? lc->cle : "case", refus);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? refus : m.data, 0);
			mh_buf_free(&m);
			goto out;
		}
	}
	if (lire(db, CLE_CASES, &cases) != 0 || (!cases && !(cases = json_object()))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_object_foreach(corps, k, val) {
		int rc = json_is_null(val) || !json_string_length(val) ? (json_object_del(cases, k), 0)
								       : json_object_set(cases, k, val);
		if (rc != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
	}
	if (ecrire(db, CLE_CASES, cases) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	noter(db, u.id, "legal_fields", "fields");
	mh_publiques_oublier(); /* la case « contact » paraît dans la page Aide publique */
	mh_info("textes légaux : %zu case(s) changée(s) par le compte %" PRId64, json_object_size(corps), u.id);
	json_decref(cases);
	cases = nullptr;
	mh_db_release(c->app->db, db);
	db = nullptr;
	mh_user_free(&u);
	json_decref(corps);
	mh_h_c_seul_legal_list(c);
	return;
out:
	json_decref(corps);
	json_decref(cases);
	mh_user_free(&u);
	if (db)
		mh_db_release(c->app->db, db);
}

static bool heure_utc(char out[32])
{
	time_t t = time(nullptr);
	struct tm tm;
	return gmtime_r(&t, &tm) && strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm) > 0;
}

/* POST /api/v1/legal/{kind}/publish?lang= */
void mh_h_c_seul_legal_publish(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, &u);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "lang", .type = MH_Q_STR}};
	json_t *cases = nullptr;
	valeurs v;
	etat e = {0};
	mh_buf html;
	mh_buf_init(&html, (size_t)4 * 1024 * 1024);
	const char *langue;
	const mh_legal_doc *d = doc_de(c, &langue, q);
	if (!d || mh_step_up(c, db, &u) != 0 || charger(c, db, &cases, &v) != 0)
		goto out;
	if (etat_lire(db, d, langue, &v, &e) != 0 ||
	    mh_markdown_html(e.rempli.data ? e.rempli.data : "", e.rempli.len, &html) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (e.bilan.n_manquantes || e.bilan.n_inconnues || e.bilan.en_trop) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "il reste des cases à remplir : rien n’a été publié", 0);
		goto out;
	}
	const char *refus = mh_legal_html_refus(html.data ? html.data : "", html.len);
	if (refus) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, refus, 0);
		goto out;
	}
	char at[32], cle[96];
	cle_texte(d, langue, cle);
	if (!e.stock)
		e.stock = json_object();
	if (!heure_utc(at) || !e.stock || json_object_set_new(e.stock, "published", json_string(e.rempli.data ? e.rempli.data : "")) != 0 ||
	    json_object_set_new(e.stock, "published_at", json_string(at)) != 0 || ecrire(db, cle, e.stock) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	noter(db, u.id, "legal_published", cle + 11);
	mh_publiques_oublier(); /* les mentions publiées paraissent dans la page Vie privée publique */
	mh_info("textes légaux : %s publié par le compte %" PRId64, cle + 11, u.id);
	repondre_doc(c, db, d, langue, &v);
out:
	etat_free(&e);
	mh_buf_free(&html);
	json_decref(cases);
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/legal/{kind}/public?lang= (sans compte) */
void mh_h_c_seul_legal_public(mh_ctx *c)
{
	mh_qfield q[1] = {{.name = "lang", .type = MH_Q_STR}};
	const char *langue;
	const mh_legal_doc *d = doc_de(c, &langue, q);
	if (!d) {
		mh_qfields_free(q, 1);
		return;
	}
	mh_db *db = mh_db_or_500(c);
	if (!db) {
		mh_qfields_free(q, 1);
		return;
	}
	char cle[96];
	cle_texte(d, langue, cle);
	json_t *stock = nullptr;
	mh_buf html;
	mh_buf_init(&html, (size_t)4 * 1024 * 1024);
	int rc = lire(db, cle, &stock);
	mh_db_release(c->app->db, db);
	const json_t *pub = json_object_get(stock, "published");
	if (rc != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else if (!json_is_string(pub)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else if (mh_markdown_html(json_string_value(pub), json_string_length(pub), &html) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		mh_resp_json(c, 200,
			     json_pack("{s:s, s:s, s:s, s:o, s:s%}", "kind", d->genre, "lang", langue, "title",
				       !strcmp(langue, "en") ? d->title : d->titre, "published_at",
				       opt_str(stock, "published_at"), "html", html.data ? html.data : "", html.len));
	}
	json_decref(stock);
	mh_buf_free(&html);
	mh_qfields_free(q, 1);
}
