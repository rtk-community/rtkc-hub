/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de l'assistant IA (page « Assistant IA », propre au hub C) :
 *   GET    /api/v1/ai/reglages        l'équipe : état, fournisseur, dépense du mois
 *   PUT    /api/v1/ai/reglages        administrateur : essaie, puis enregistre fournisseur, adresse et clé
 *   PATCH  /api/v1/ai/reglages        administrateur : interrupteur, modèle, limites
 *   POST   /api/v1/ai/reglages/essai  administrateur : essaie le réglage enregistré
 *   DELETE /api/v1/ai/reglages/cle    administrateur : retire la clé et éteint
 *   GET    /api/v1/ai/requests/settings  l'équipe : durée gardée du texte des demandes
 *   PUT    /api/v1/ai/requests/settings  administrateur : {days: 1 à 182}
 * Tout ce qui demande un administrateur est une action sensible (mh_step_up : double authentification
 * activée quand la politique l'exige), l'essai compris : il se sert de la clé et sort du hub.
 * La clé n'est jamais rendue : seulement d'où elle vient et ses 4 derniers caractères, à un
 * administrateur. L'essai lit la liste des modèles, il n'envoie aucune donnée du hub.
 *
 * Durée gardée (conservation.h) : 30 jours sans réglage, jamais plus que le plafond de conservation.
 * Raccourcir la durée efface tout de suite ce qui dépasse, sans attendre la purge horaire ; le
 * changement est inscrit au journal de modération, et le journal du programme ne porte que les durées.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_apercus.h"
#include "ai_reglages.h"
#include "comptes.h"
#include "conservation_db.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

#define CONFLIT "le réglage a changé entre-temps : relisez la page"

static void memoire(mh_ctx *c)
{
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}

/* Réglage en vigueur, ou faux et l'erreur écrite. */
static bool lire(mh_ctx *c, mh_db *db, mh_ai_regl *r)
{
	char err[512];
	if (mh_ai_regl_lire(db, &c->app->cfg, r, err, sizeof err) == 0)
		return true;
	mh_api_error(c, MH_E_INTERNAL, nullptr, err, 0);
	return false;
}

static json_t *texte_ou_nul(const char *s)
{
	return s && *s ? json_string(s) : json_null();
}

static json_t *fournisseurs(void)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < MH_AI_NB_FOURNISSEURS; i++) {
		const mh_ai_fournisseur *f = &MH_AI_FOURNISSEURS[i];
		json_t *o = json_pack("{s:s, s:s, s:s?, s:b, s:s?, s:b}", "id", f->id, "nom", f->nom, "adresse", f->adresse,
				      "cle_requise", (int)f->cle_requise, "lien_cle", f->lien_cle, "reseau", (int)f->reseau);
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	return a;
}

/* Objet « reglages » ; nullptr si la mémoire manque. `admin` : adresse entière et fin de la clé. */
static json_t *en_json(const mh_ai_regl *r, const mh_ai_mois *m, bool admin)
{
	const char *manque = mh_ai_manque(r);
	bool montant = r->compte == MH_AI_EUROS || r->compte == MH_AI_DOLLARS;
	const char *devise = r->compte == MH_AI_EUROS ? "EUR" : r->compte == MH_AI_DOLLARS ? "USD" : nullptr;
	bool saisie = !r->cle_serveur && (r->cle || r->cle_illisible);
	json_t *cle = json_pack("{s:b, s:s, s:b, s:o, s:o}", "presente", (int)(r->cle != nullptr), "origine",
				r->cle_serveur ? "serveur" : saisie ? "page" : "aucune", "illisible", (int)r->cle_illisible,
				"fin", texte_ou_nul(admin && saisie ? r->cle_fin : nullptr), "saisie_le",
				texte_ou_nul(admin && saisie ? r->cle_le : nullptr));
	json_t *prix = montant ? json_pack("{s:b, s:s, s:f, s:f, s:s, s:s?}", "connu", 1, "devise", devise, "entree_mtok",
					   r->prix_in, "sortie_mtok", r->prix_out, "source",
					   r->compte == MH_AI_EUROS ? "serveur" : MH_AI_PRIX_SOURCE, "releve_le",
					   r->compte == MH_AI_EUROS ? nullptr : MH_AI_PRIX_DATE)
			       : json_pack("{s:b}", "connu", 0);
	json_t *mois = json_pack("{s:I, s:I, s:I, s:I, s:f, s:I}", "demandes", (json_int_t)m->demandes, "demandes_ia",
				 (json_int_t)m->demandes_ia, "jetons_entree", (json_int_t)m->jetons_in, "jetons_sortie", (json_int_t)m->jetons_out, "cout", m->cout,
				 "demandes_sans_prix", (json_int_t)m->sans_prix);
	json_t *lim = json_pack("{s:s, s:f, s:f}", "type", montant ? "montant" : "demandes", "valeur",
				montant ? r->plafond : (double)r->limite_demandes, "par_demande", r->par_demande);
	json_t *v = json_pack("{s:b, s:b, s:s?, s:s?, s:o, s:o, s:b, s:b, s:o, s:o, s:o, s:o, s:o, s:o, s:I}", "actif",
			      (int)(r->actif && r->f), "pret", (int)!manque, "manque", manque, "fournisseur",
			      r->f ? r->f->id : nullptr, "adresse", texte_ou_nul(admin ? r->adr.base : nullptr), "hote",
			      texte_ou_nul(r->adr.hote), "local", (int)(r->f && r->f->reseau), "en_clair",
			      (int)(r->f && r->adr.http), "modele", texte_ou_nul(r->f ? r->modele : nullptr), "cle", cle,
			      "fournisseurs", fournisseurs(), "prix", prix, "mois", mois, "limite", lim, "revision",
			      (json_int_t)r->revision);
	return v;
}

/* Relit et rend « reglages » ; nullptr et l'erreur écrite. */
static json_t *relire(mh_ctx *c, mh_db *db, bool admin)
{
	mh_ai_regl r;
	mh_ai_mois m;
	char err[512];
	if (!lire(c, db, &r))
		return nullptr;
	json_t *v = nullptr;
	if (mh_ai_mois_lire(db, &r, &m, err, sizeof err) != 0)
		mh_api_error(c, MH_E_INTERNAL, nullptr, err, 0);
	else if (!(v = en_json(&r, &m, admin)))
		memoire(c);
	mh_ai_regl_liberer(&r);
	return v;
}

static json_t *essai_json(mh_ai_essai e, const char *raison, json_t *modeles, const char *propose)
{
	return json_pack("{s:s, s:s?, s:o, s:o}", "code", mh_ai_essai_code(e), "raison", raison, "modeles",
			 modeles ? modeles : json_array(), "propose", texte_ou_nul(propose));
}

/* Compte administrateur, double authentification comprise : faux et l'erreur écrite. */
static bool admin_ok(mh_ctx *c, mh_db *db, const mh_user *u)
{
	return mh_require(c, u, MH_ROLE_ADMIN) && mh_step_up(c, db, u) == 0;
}

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *cible)
{
	char uid[32];
	mh_i64s(u->id, uid);
	const char *v[3] = {uid, action, cible};
	static const unsigned t[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	PGresult *q = mh_qt(db, "INSERT INTO moderation_log(actor, action, target, details) VALUES (NULLIF($1, 0), $2, $3, '{}')", 3,
			    v, nullptr, t);
	bool ok = mh_db_ok(q);
	PQclear(q);
	return ok;
}

/* GET /api/v1/ai/reglages */
void mh_h_c_seul_ai_reglages(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_staff(c, &u)) {
		json_t *v = relire(c, db, u.role >= MH_ROLE_ADMIN && !u.agent);
		if (v)
			mh_resp_json(c, 200, v);
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/ai/reglages/essai */
void mh_h_c_seul_ai_essai(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_ai_regl r = {0};
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	bool ok = admin_ok(c, db, &u) && lire(c, db, &r);
	mh_user_free(&u);
	/* rien n'est gardé de la base pendant l'appel */
	mh_db_release(c->app->db, db);
	if (!ok)
		return;
	const char *m = mh_ai_manque(&r);
	if (m && strcmp(m, "modele") != 0) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "rien à essayer : choisissez d'abord votre IA et sa clé", 0);
	} else {
		json_t *modeles;
		char propose[MH_AI_MODELE_MAX + 1];
		mh_ai_essai e = mh_ai_essayer(&c->app->cfg, r.f, &r.adr, r.cle, r.cle_serveur, &modeles, propose);
		mh_resp_json(c, 200, json_pack("{s:o}", "essai", essai_json(e, nullptr, modeles, propose)));
	}
	mh_ai_regl_liberer(&r);
}

typedef struct {
	const mh_ai_fournisseur *f;
	mh_ai_adresse adr;
	char *cle;	 /* à envoyer ; effacée par l'appelant */
	bool nouvelle;	 /* saisie dans cette demande */
	bool serveur;	 /* celle du serveur */
	bool meme_cible; /* même fournisseur, même adresse qu'avant */
	bool actif;
	char modele[MH_AI_MODELE_MAX + 1];
} choix;

/* Enregistre le choix essayé ; faux et l'erreur écrite. */
static bool enregistrer(mh_ctx *c, mh_db *db, const mh_user *u, const choix *x, const char *revision)
{
	mh_buf sc;
	mh_buf_init(&sc, 0);
	char fin[5] = "";
	size_t cl = x->nouvelle ? strlen(x->cle) : 0;
	bool ok = false;
	if (x->nouvelle && mh_ai_cle_sceller(c->app->cfg.jwt_secret, x->f->id, x->adr.origine, x->cle, &sc) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "coffre des clés indisponible", 0);
		goto out;
	}
	if (cl >= 16)
		snprintf(fin, sizeof fin, "%s", x->cle + cl - 4);
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	/* une clé gardée ne l'est que pour la même adresse : sinon elle disparaît ici */
	const char *v[8] = {revision,
			    x->f->id,
			    x->f->adresse ? "" : x->adr.base,
			    x->modele,
			    x->nouvelle ? sc.data : nullptr,
			    fin,
			    x->meme_cible && !x->nouvelle && !x->serveur ? "t" : "f",
			    x->actif ? "t" : "f"};
	static const unsigned t[8] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT,
				      MH_OID_TEXT, MH_OID_TEXT, MH_OID_BOOL, MH_OID_BOOL};
	PGresult *q = mh_qt(db,
			    "UPDATE ai_reglages SET fournisseur = $2, adresse = $3, modele = $4, "
			    "cle_scellee = CASE WHEN $7 THEN cle_scellee ELSE $5 END, "
			    "cle_fin = CASE WHEN $7 THEN cle_fin ELSE $6 END, "
			    "cle_saisie_le = CASE WHEN $7 THEN cle_saisie_le WHEN $5 IS NOT NULL THEN now() END, "
			    "actif = $8, revision = revision + 1, updated_at = now() WHERE id = 1 AND revision = $1",
			    8, v, nullptr, t);
	bool un = mh_db_ok(q) && !strcmp(PQcmdTuples(q), "1");
	if (!mh_db_ok(q))
		mh_db_error(c, q);
	else if (!un)
		mh_api_error(c, MH_E_CONFLICT, nullptr, CONFLIT, 0);
	PQclear(q);
	if (un && x->serveur && x->modele[0]) {
		/* clé du serveur : le modèle reste celui de /api/v1/ai/budget */
		const char *mv[1] = {x->modele};
		static const unsigned mt[1] = {MH_OID_TEXT};
		q = mh_qt(db, SQL_AI_MODEL, 1, mv, nullptr, mt);
		un = mh_db_ok(q);
		if (!un)
			mh_db_error(c, q);
		PQclear(q);
	}
	if (un && !journal(db, u, x->nouvelle ? "ai_cle_enregistree" : "ai_reglages", x->f->id)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "journal refusé", 0);
		un = false;
	}
	if (!un) {
		mh_db_rollback(db);
		goto out;
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	mh_ai_apercus_effacer(); /* préparés avec l'ancien réglage : ils ne partiront pas */
	ok = true;
out:
	mh_buf_free(&sc);
	return ok;
}

static bool dans_liste(const json_t *modeles, const char *id)
{
	size_t i;
	const json_t *m;
	json_array_foreach(modeles, i, m)
		if (!strcmp(json_string_value(json_object_get(m, "id")), id))
			return true;
	return false;
}

/* Lit le choix demandé : 0 ; 1 si l'adresse est refusée (`raison`) ; -1 et l'erreur écrite. */
static int lire_choix(mh_ctx *c, const mh_field *f, const mh_ai_regl *r, choix *x, const char **raison)
{
	x->f = strlen(f[0].s) == f[0].len ? mh_ai_fournisseur_de(f[0].s) : nullptr;
	if (!x->f) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "fournisseur d'IA inconnu", 0);
		return -1;
	}
	size_t a = 0, n = 0;
	if (f[2].present)
		mh_trim_unicode(f[2].s, f[2].len, &a, &n);
	if (n > 0 && !mh_ai_cle_valide(f[2].s + a, n)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "clé invalide : collez-la en entier, sans espace", 0);
		return -1;
	}
	x->nouvelle = n > 0;
	/* clé du serveur : reprise si rien n'est collé et qu'aucune clé n'est enregistrée pour ce fournisseur */
	const mh_config *cfg = &c->app->cfg;
	x->serveur = !x->nouvelle && !strcmp(x->f->id, "anthropic") && cfg->anthropic_api_key &&
		     (r->f != x->f || r->cle_serveur || (!r->cle && !r->cle_illisible));
	if (x->serveur) {
		if (!mh_ai_adresse_fixe(cfg->anthropic_api_url, &x->adr)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "adresse ANTHROPIC_API_URL illisible", 0);
			return -1;
		}
	} else if (x->f->adresse) {
		if (!mh_ai_adresse_connue(x->f, &x->adr)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "adresse du fournisseur illisible", 0);
			return -1;
		}
	} else if ((*raison = mh_ai_adresse_analyser(f[1].present ? f[1].s : "", f[1].present ? f[1].len : 0, x->f->reseau,
						     mh_ai_essai_base() != nullptr, &x->adr))) {
		return 1;
	}
	x->meme_cible = r->f == x->f && !strcmp(r->adr.origine, x->adr.origine);
	x->actif = r->actif && x->meme_cible;
	const char *cle = x->nouvelle		    ? f[2].s + a
			  : x->serveur		    ? cfg->anthropic_api_key
			  : x->meme_cible && !r->cle_serveur ? r->cle
						    : nullptr;
	if (cle && !(x->cle = strndup(cle, x->nouvelle ? n : strlen(cle)))) {
		memoire(c);
		return -1;
	}
	if (!x->cle && x->f->cle_requise) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "collez la clé de ce fournisseur", 0);
		return -1;
	}
	if (f[3].present && f[3].len) {
		if (!mh_ai_modele_valide(f[3].s, f[3].len)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "modèle invalide", 0);
			return -1;
		}
		snprintf(x->modele, sizeof x->modele, "%s", f[3].s);
	}
	return 0;
}

/* PUT /api/v1/ai/reglages : l'essai d'abord ; une clé ou une adresse refusée ne remplace rien. */
void mh_h_c_seul_ai_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[5] = {{.name = "fournisseur", .type = MH_T_STR},
			 {.name = "adresse", .type = MH_T_OPT_STR},
			 {.name = "cle", .type = MH_T_OPT_STR},
			 {.name = "modele", .type = MH_T_OPT_STR},
			 {.name = "revision", .type = MH_T_I64}};
	mh_ai_regl r = {0};
	choix x = {0};
	json_t *modeles = nullptr;
	char propose[MH_AI_MODELE_MAX + 1] = "", rev[32];
	const char *raison = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Reglages", f, 5) != 0 || !admin_ok(c, db, &u) || !lire(c, db, &r))
		goto done;
	if (f[4].i != r.revision) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, CONFLIT, 0);
		goto done;
	}
	mh_i64s(r.revision, rev);
	int l = lire_choix(c, f, &r, &x, &raison);
	if (l < 0)
		goto done;
	/* rien n'est gardé de la base pendant l'appel */
	mh_db_release(c->app->db, db);
	db = nullptr;
	mh_ai_essai e = l == 1 ? MH_AI_ESSAI_ADRESSE_REFUSEE
			       : mh_ai_essayer(&c->app->cfg, x.f, &x.adr, x.cle, x.serveur, &modeles, propose);
	if (!(db = mh_db_or_500(c)))
		goto done;
	bool garder = e != MH_AI_ESSAI_ADRESSE_REFUSEE && e != MH_AI_ESSAI_CLE_REFUSEE;
	if (garder) {
		/* modèle : celui demandé, sinon celui d'avant s'il existe encore, sinon le proposé */
		if (!x.modele[0] && x.meme_cible && (e != MH_AI_ESSAI_OK || dans_liste(modeles, r.modele)))
			snprintf(x.modele, sizeof x.modele, "%s", r.modele);
		if (!x.modele[0])
			snprintf(x.modele, sizeof x.modele, "%s", propose);
		x.actif = x.actif && x.modele[0];
		if (!enregistrer(c, db, &u, &x, rev))
			goto done;
	}
	json_t *v = relire(c, db, true);
	if (v) {
		mh_resp_json(c, 200, json_pack("{s:o, s:b, s:o}", "reglages", v, "enregistre", (int)garder, "essai",
					       essai_json(e, raison, modeles, propose)));
		modeles = nullptr;
	}
done:
	mh_user_free(&u);
out:
	json_decref(modeles);
	if (x.cle)
		mh_wipe(x.cle, strlen(x.cle));
	free(x.cle);
	mh_ai_regl_liberer(&r);
	if (f[2].s)
		mh_wipe(f[2].s, f[2].len);
	mh_fields_free(f, 5);
	if (db)
		mh_db_release(c->app->db, db);
}

/* Une requête d'écriture de la transaction : faux et l'erreur écrite. */
static bool ecrire(mh_ctx *c, PGresult *q)
{
	bool ok = mh_db_ok(q);
	if (!ok)
		mh_db_error(c, q);
	PQclear(q);
	return ok;
}

/* PATCH /api/v1/ai/reglages : interrupteur, modèle, limites. */
void mh_h_c_seul_ai_modifier(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { F_ACTIF, F_MODELE, F_LIMITE, F_PLAFOND, F_PAR, F_REV, NF };
	mh_field f[NF] = {{.name = "actif", .type = MH_T_OPT_BOOL},	   {.name = "modele", .type = MH_T_OPT_STR},
			  {.name = "limite_demandes", .type = MH_T_OPT_I32}, {.name = "plafond", .type = MH_T_OPT_F64},
			  {.name = "par_demande", .type = MH_T_OPT_F64},	   {.name = "revision", .type = MH_T_I64}};
	mh_ai_regl r = {0};
	bool tx = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_deny(c, "Modifier", f, NF) != 0 || !admin_ok(c, db, &u))
		goto done;
	if (f[F_MODELE].present && !mh_ai_modele_valide(f[F_MODELE].s, f[F_MODELE].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "modèle invalide", 0);
		goto done;
	}
	if ((f[F_LIMITE].present && (f[F_LIMITE].i < 1 || f[F_LIMITE].i > 100000)) ||
	    (f[F_PLAFOND].present && !(f[F_PLAFOND].d >= 0 && f[F_PLAFOND].d <= 10000)) ||
	    (f[F_PAR].present && !(f[F_PAR].d >= 0 && f[F_PAR].d <= 100))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "limite invalide", 0);
		goto done;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	tx = true;
	if (!ecrire(c, mh_q(db, "SELECT 1 FROM ai_reglages WHERE id = 1 FOR UPDATE", 0, nullptr, nullptr)) || !lire(c, db, &r))
		goto done;
	if (f[F_REV].i != r.revision) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, CONFLIT, 0);
		goto done;
	}
	if (f[F_MODELE].present)
		snprintf(r.modele, sizeof r.modele, "%s", f[F_MODELE].s);
	if (f[F_ACTIF].present && f[F_ACTIF].b && mh_ai_manque(&r)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "choisissez d'abord votre IA, sa clé et un modèle", 0);
		goto done;
	}
	/* ce qui était implicite (clé du serveur, jamais réglé) devient écrit au premier changement */
	bool actif = f[F_ACTIF].present ? f[F_ACTIF].b : r.actif;
	char lim[16], pl[40], pa[40];
	snprintf(lim, sizeof lim, "%d", (int)f[F_LIMITE].i);
	mh_f64s(f[F_PLAFOND].d, pl);
	mh_f64s(f[F_PAR].d, pa);
	bool euros = r.compte == MH_AI_EUROS;
	const char *v[5] = {actif ? "t" : "f", f[F_MODELE].present ? r.modele : nullptr, f[F_LIMITE].present ? lim : nullptr,
			    f[F_PLAFOND].present && !euros ? pl : nullptr, f[F_PAR].present && !euros ? pa : nullptr};
	static const unsigned t[5] = {MH_OID_BOOL, MH_OID_TEXT, MH_OID_INT4, MH_OID_FLOAT8, MH_OID_FLOAT8};
	if (!ecrire(c, mh_qt(db,
			     "UPDATE ai_reglages SET actif = $1, modele = COALESCE($2, modele), "
			     "limite_demandes = COALESCE($3, limite_demandes), plafond_usd = COALESCE($4, plafond_usd), "
			     "par_demande_usd = COALESCE($5, par_demande_usd), revision = revision + 1, updated_at = now() "
			     "WHERE id = 1",
			     5, v, nullptr, t)))
		goto done;
	static const unsigned tf[1] = {MH_OID_FLOAT8}, tt[1] = {MH_OID_TEXT};
	const char *vm[1] = {r.modele}, *vp[1] = {pl}, *va[1] = {pa};
	if ((r.cle_serveur && f[F_MODELE].present && !ecrire(c, mh_qt(db, SQL_AI_MODEL, 1, vm, nullptr, tt))) ||
	    (euros && f[F_PLAFOND].present && !ecrire(c, mh_qt(db, SQL_AI_MONTHLY, 1, vp, nullptr, tf))) ||
	    (euros && f[F_PAR].present && !ecrire(c, mh_qt(db, SQL_AI_PER_REQUEST, 1, va, nullptr, tf))))
		goto done;
	if (!journal(db, &u,
		     f[F_ACTIF].present ? actif ? "ai_allumee" : "ai_eteinte" : "ai_reglages", r.f ? r.f->id : "")) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "journal refusé", 0);
		goto done;
	}
	tx = false;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	mh_ai_apercus_effacer();
	json_t *j = relire(c, db, true);
	if (j)
		mh_resp_json(c, 200, json_pack("{s:o}", "reglages", j));
done:
	if (tx)
		mh_db_rollback(db);
	mh_user_free(&u);
out:
	mh_ai_regl_liberer(&r);
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/ai/reglages/cle : la clé saisie disparaît de la base et l'assistant s'éteint (sauf
 * une IA du réseau, qui peut s'en passer). La clé du serveur se retire sur le serveur. */
void mh_h_c_seul_ai_retirer_cle(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!admin_ok(c, db, &u))
		goto done;
	PGresult *q = mh_q(db,
			   "UPDATE ai_reglages SET cle_scellee = NULL, cle_fin = '', cle_saisie_le = NULL, "
			   "actif = CASE WHEN fournisseur = 'reseau' THEN actif ELSE false END, revision = revision + 1, "
			   "updated_at = now() WHERE id = 1 AND cle_scellee IS NOT NULL",
			   0, nullptr, nullptr);
	bool ok = mh_db_ok(q), une = ok && !strcmp(PQcmdTuples(q), "1");
	if (!ok)
		mh_db_error(c, q);
	PQclear(q);
	if (!ok)
		goto done;
	if (!une) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "aucune clé enregistrée ici ; celle du serveur se retire sur le serveur", 0);
		goto done;
	}
	mh_ai_apercus_effacer();
	if (!journal(db, &u, "ai_cle_retiree", "")) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "journal refusé", 0);
		goto done;
	}
	json_t *j = relire(c, db, true);
	if (j)
		mh_resp_json(c, 200, json_pack("{s:o}", "reglages", j));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ---------------------------------------------- durée gardée du texte des demandes (conservation.h) */

/* {days (en vigueur), setting_days (ou null), origin (« reglage » ou « defaut »), default_days,
 *  min_days, max_days, cap_days (plafond de conservation), capped, setting_unreadable,
 *  row_days (âge auquel la ligne entière part, chiffres compris), erased_texts, erased_rows} */
static void duree_repondre(mh_ctx *c, mh_db *db, uint64_t textes, uint64_t lignes)
{
	mh_conservation cons;
	int32_t plafond_reglage, reglage;
	bool ill1, illisible;
	char err[256];
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &plafond_reglage, &ill1, err, sizeof err) != 0 ||
	    mh_db_ia_demandes_reglage(db, &reglage, &illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	int32_t jours = mh_ia_demandes_jours(reglage, cons.plafond);
	json_t *doc = json_pack("{s:i, s:o, s:s, s:i, s:i, s:i, s:i, s:b, s:b, s:i, s:I, s:I}", "days", (int)jours,
				"setting_days", reglage > 0 ? json_integer(reglage) : json_null(), "origin",
				reglage > 0 ? "reglage" : "defaut", "default_days", MH_IA_DEMANDES_DEFAUT_JOURS, "min_days",
				MH_IA_DEMANDES_MIN_JOURS, "max_days", MH_IA_DEMANDES_MAX_JOURS, "cap_days", (int)cons.plafond,
				"capped", jours < (reglage > 0 ? reglage : MH_IA_DEMANDES_DEFAUT_JOURS), "setting_unreadable",
				illisible, "row_days", (int)mh_ia_demandes_ligne_jours(jours), "erased_texts",
				(json_int_t)textes, "erased_rows", (json_int_t)lignes);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		memoire(c);
}

/* GET /api/v1/ai/requests/settings */
void mh_h_c_seul_ai_duree_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_staff(c, &u))
		duree_repondre(c, db, 0, 0);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/ai/requests/settings : {days} de 1 à 182 → 200 et le même document que GET, avec ce qui
 * vient d'être effacé. */
void mh_h_c_seul_ai_duree_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	enum { DAYS, NF };
	mh_field f[NF] = {[DAYS] = {.name = "days", .type = MH_T_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!admin_ok(c, db, &u) || mh_body_deny(c, "AiRequestsSettings", f, NF) != 0)
		goto done;
	mh_conservation cons;
	int32_t plafond_reglage, avant;
	bool ill1, illisible;
	char err[256];
	if (!mh_ia_demandes_jours_valides(f[DAYS].i)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "demandes à l'assistant IA : de 1 à 182 jours (6 mois au plus, décision du propriétaire)", 0);
		goto champs;
	}
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &plafond_reglage, &ill1, err, sizeof err) != 0 ||
	    mh_db_ia_demandes_reglage(db, &avant, &illisible, err, sizeof err) != 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto champs;
	}
	char jours[16];
	snprintf(jours, sizeof jours, "%" PRId64, f[DAYS].i);
	const char *v[2] = {MH_IA_DEMANDES_CLE, jours};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('jours', $2::int), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* Durée raccourcie : ce qui dépasse part tout de suite, pas à la purge horaire. */
	uint64_t textes = 0, lignes = 0;
	ok = ok && mh_db_ia_demandes_purger(db, mh_ia_demandes_jours(f[DAYS].i, cons.plafond), &textes, &lignes, err,
					    sizeof err) == 0;
	if (ok && (illisible || avant != (int32_t)f[DAYS].i || textes > 0 || lignes > 0)) {
		char id[32], det[192];
		mh_i64s(u.id, id);
		snprintf(det, sizeof det,
			 "{\"days\": %" PRId64 ", \"previous_days\": %" PRId32 ", \"erased_texts\": %" PRIu64
			 ", \"erased_rows\": %" PRIu64 "}",
			 f[DAYS].i, avant > 0 ? avant : (int32_t)MH_IA_DEMANDES_DEFAUT_JOURS, textes, lignes);
		const char *lv[5] = {id, "ai_requests_settings", MH_IA_DEMANDES_CLE, "", det};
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
	/* Ni compte ni adresse : le journal du programme dit seulement les durées et ce qui a été effacé. */
	mh_info("assistant IA : texte des demandes gardé %s jours (réglage du back-office, avant : %s) ; texte de %" PRIu64
		" demande(s) et %" PRIu64 " ligne(s) effacés",
		jours, avant > 0 ? "réglage" : "30 jours par défaut", textes, lignes);
	duree_repondre(c, db, textes, lignes);
champs:
	mh_fields_free(f, NF);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
