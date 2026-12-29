/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Réglage de l'assistant IA : voir ai_reglages.h. */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_reglages.h"
#include "conservation.h"
#include "dns.h"
#include "log.h"
#include "mh_common.h"
#include "notify.h"
#include "outils_routes.h"

#define ESSAI_TIMEOUT_S 15
#define DEMANDE_TIMEOUT_S 180
#define LISTE_MAX ((size_t)4 << 20)
#define REPONSE_MAX ((size_t)16 << 20)

/* ------------------------------------------------------------------ adresses */

const char *mh_ai_essai_base(void)
{
	static _Atomic bool dit;
	static const char DEBUT[] = "http://127.0.0.1:";
	const char *v = getenv("MH_IA_ESSAI_BASE");
	if (!v || !*v)
		return nullptr;
	const char *p = v + sizeof DEBUT - 1;
	bool ok = !strncmp(v, DEBUT, sizeof DEBUT - 1) && *p && strlen(p) <= 5 && strspn(p, "0123456789") == strlen(p);
	if (!atomic_exchange(&dit, true))
		mh_warn(ok ? "assistant IA : MH_IA_ESSAI_BASE est posée, les demandes vont à un faux serveur local (essais seulement)"
			   : "assistant IA : MH_IA_ESSAI_BASE ignorée, elle ne peut désigner que 127.0.0.1");
	return ok ? v : nullptr;
}

bool mh_ai_adresse_connue(const mh_ai_fournisseur *f, mh_ai_adresse *out)
{
	const char *essai = mh_ai_essai_base();
	if (!f->adresse)
		return false;
	if (!essai)
		return mh_ai_adresse_fixe(f->adresse, out);
	char url[128];
	const char *v1 = strstr(f->adresse, "/v1");
	snprintf(url, sizeof url, "%s/%s%s", essai, f->id, v1 ? v1 : "");
	return mh_ai_adresse_fixe(url, out);
}

/* ------------------------------------------------------------------ clé */

bool mh_ai_cle_valide(const char *s, size_t n)
{
	if (n < 8 || n > 512)
		return false;
	for (size_t i = 0; i < n; i++)
		if (s[i] <= 0x20 || s[i] >= 0x7f)
			return false;
	return true;
}

static int identite(const char *fournisseur, const char *origine, char out[400])
{
	int n = snprintf(out, 400, "ia:%s:%s", fournisseur, origine);
	return n > 0 && n < 400 ? 0 : -1;
}

int mh_ai_cle_sceller(const char *secret, const char *fournisseur, const char *origine, const char *cle, mh_buf *out)
{
	char id[400];
	if (!secret || !*secret || identite(fournisseur, origine, id) != 0)
		return -1;
	return mh_dns_seal(secret, id, (const unsigned char *)cle, strlen(cle), out);
}

char *mh_ai_cle_ouvrir(const char *secret, const char *fournisseur, const char *origine, const char *scellee)
{
	char id[400];
	mh_buf b;
	mh_buf_init(&b, 0);
	char *cle = nullptr;
	if (secret && *secret && identite(fournisseur, origine, id) == 0 &&
	    mh_dns_open(secret, id, scellee, strlen(scellee), &b) == 0 && b.data && mh_ai_cle_valide(b.data, b.len))
		cle = strndup(b.data, b.len);
	if (b.data)
		mh_wipe(b.data, b.len);
	mh_buf_free(&b);
	return cle;
}

/* ------------------------------------------------------------------ lecture */

void mh_ai_regl_liberer(mh_ai_regl *r)
{
	if (r->cle)
		mh_wipe(r->cle, strlen(r->cle));
	free(r->cle);
	*r = (mh_ai_regl){0};
}

const char *mh_ai_manque(const mh_ai_regl *r)
{
	if (!r->f)
		return "fournisseur";
	if (!r->adr.base[0])
		return "adresse";
	if (r->cle_illisible)
		return "cle_illisible";
	if (r->f->cle_requise && !r->cle)
		return "cle";
	return r->modele[0] ? nullptr : "modele";
}

static int echec_sql(PGresult *q, char *err, size_t el)
{
	snprintf(err, el, "%s", q && !mh_db_ok(q) ? PQresultErrorMessage(q) : "réglage de l'assistant IA absent de la base");
	PQclear(q);
	return -1;
}

int mh_ai_regl_lire(mh_db *db, const mh_config *cfg, mh_ai_regl *r, char *err, size_t el)
{
	*r = (mh_ai_regl){0};
	PGresult *q = mh_q(db,
			   "SELECT r.actif, r.fournisseur, r.adresse, r.modele, r.cle_scellee, r.cle_fin, "
			   "to_char(r.cle_saisie_le AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), r.limite_demandes, "
			   "r.plafond_usd, r.par_demande_usd, r.revision, b.model, b.monthly_eur, b.per_request_max_eur "
			   "FROM ai_reglages r LEFT JOIN ai_budget b ON b.id = 1 WHERE r.id = 1",
			   0, nullptr, nullptr);
	if (!mh_db_ok(q) || PQntuples(q) != 1)
		return echec_sql(q, err, el);
	r->jamais_regle = PQgetisnull(q, 0, 0) && PQgetisnull(q, 0, 1);
	r->actif = !PQgetisnull(q, 0, 0) && mh_db_bool(q, 0, 0);
	r->f = PQgetisnull(q, 0, 1) ? nullptr : mh_ai_fournisseur_de(PQgetvalue(q, 0, 1));
	r->limite_demandes = (int)mh_db_i64(q, 0, 7);
	r->plafond = strtod(PQgetvalue(q, 0, 8), nullptr);
	r->par_demande = strtod(PQgetvalue(q, 0, 9), nullptr);
	r->revision = mh_db_i64(q, 0, 10);
	snprintf(r->modele, sizeof r->modele, "%s", PQgetvalue(q, 0, r->f ? 3 : 11));
	const char *scellee = PQgetisnull(q, 0, 4) ? nullptr : PQgetvalue(q, 0, 4);
	/* Clé posée sur le serveur : elle marche sans rien régler, et reste celle de ce fournisseur tant que
	 * la page n'en a pas reçu une autre. */
	if (cfg->anthropic_api_key && !scellee && (PQgetisnull(q, 0, 1) || (r->f && !strcmp(r->f->id, "anthropic")))) {
		r->f = mh_ai_fournisseur_de("anthropic");
		r->cle_serveur = true;
		if (PQgetisnull(q, 0, 0))
			r->actif = true;
		if (!PQgetisnull(q, 0, 11))
			snprintf(r->modele, sizeof r->modele, "%s", PQgetvalue(q, 0, 11));
		(void)!mh_ai_adresse_fixe(cfg->anthropic_api_url, &r->adr);
		r->cle = strdup(cfg->anthropic_api_key);
		if (!r->cle)
			goto mem;
	} else if (r->f) {
		bool ok = r->f->adresse ? mh_ai_adresse_connue(r->f, &r->adr)
					: !mh_ai_adresse_analyser(PQgetvalue(q, 0, 2), (size_t)PQgetlength(q, 0, 2), r->f->reseau,
								  mh_ai_essai_base() != nullptr, &r->adr);
		if (!ok)
			r->adr = (mh_ai_adresse){0};
		if (scellee && ok) {
			r->cle = mh_ai_cle_ouvrir(cfg->jwt_secret, r->f->id, r->adr.origine, scellee);
			r->cle_illisible = !r->cle;
			snprintf(r->cle_fin, sizeof r->cle_fin, "%s", PQgetvalue(q, 0, 5));
			snprintf(r->cle_le, sizeof r->cle_le, "%s", PQgetisnull(q, 0, 6) ? "" : PQgetvalue(q, 0, 6));
		}
	}
	if (r->f && r->f->reseau) {
		r->compte = MH_AI_GRATUIT;
	} else if (r->cle_serveur && cfg->ai_prix_poses) {
		r->compte = MH_AI_EUROS;
		r->prix_in = cfg->ai_price_in_eur_per_mtok;
		r->prix_out = cfg->ai_price_out_eur_per_mtok;
		if (!PQgetisnull(q, 0, 12)) {
			r->plafond = strtod(PQgetvalue(q, 0, 12), nullptr);
			r->par_demande = strtod(PQgetvalue(q, 0, 13), nullptr);
		}
	} else if (r->f && mh_ai_prix(r->f->id, r->modele, 0, &r->prix_in, &r->prix_out)) {
		r->compte = MH_AI_DOLLARS;
	} else {
		r->compte = MH_AI_DEMANDES;
	}
	PQclear(q);
	return 0;
mem:
	PQclear(q);
	mh_ai_regl_liberer(r);
	snprintf(err, el, "mémoire");
	return -1;
}

/* Une demande restée « en cours » trop longtemps (conservation.h) n'a plus de réponse à attendre : elle
 * ne compte pas, même avant que la purge ou la demande suivante ne l'ait passée en échec. */
int mh_ai_mois_lire(mh_db *db, const mh_ai_regl *r, mh_ai_mois *m, char *err, size_t el)
{
	const char *v[1] = {r->f ? r->f->id : ""};
	static const unsigned t[1] = {MH_OID_TEXT};
	/* fournisseur vide en base : clé du serveur, donc Anthropic */
	PGresult *q = mh_qt(db,
			   "SELECT count(*), count(*) FILTER (WHERE cost_usd IS NULL AND cost_eur IS NULL), "
			   "COALESCE(sum(input_tokens), 0), COALESCE(sum(output_tokens), 0), "
			   "COALESCE(sum(COALESCE(cost_usd, cost_eur)), 0), "
			   "count(*) FILTER (WHERE COALESCE(provider, 'anthropic') = $1) FROM ai_requests "
			   "WHERE created_at >= date_trunc('month', now()) AND " MH_IA_SQL_COMPTEE
			   " AND NOT " MH_IA_SQL_ABANDONNEE,
			   1, v, nullptr, t);
	if (!mh_db_ok(q) || PQntuples(q) != 1)
		return echec_sql(q, err, el);
	*m = (mh_ai_mois){.demandes = mh_db_i64(q, 0, 0),
			  .sans_prix = mh_db_i64(q, 0, 1),
			  .jetons_in = mh_db_i64(q, 0, 2),
			  .jetons_out = mh_db_i64(q, 0, 3),
			  .cout = strtod(PQgetvalue(q, 0, 4), nullptr),
			  .demandes_ia = mh_db_i64(q, 0, 5)};
	PQclear(q);
	return 0;
}

/* ------------------------------------------------------------------ appels */

int mh_ai_max_sortie(const mh_ai_regl *r)
{
	return r->cle_serveur ? 2000 : 8000;
}

bool mh_ai_cout(const mh_ai_regl *r, uint32_t in, uint32_t out, double *cout)
{
	double pi = r->prix_in, po = r->prix_out;
	*cout = 0.0;
	if (r->compte == MH_AI_GRATUIT)
		return true;
	if (r->compte == MH_AI_DEMANDES || (r->compte == MH_AI_DOLLARS && !mh_ai_prix(r->f->id, r->modele, in, &pi, &po)))
		return false;
	*cout = (double)in / 1e6 * pi + (double)out / 1e6 * po;
	return true;
}

/* En-têtes d'une demande ; `aut` reçoit « Bearer … » (à effacer). Rend le nombre de paires. */
static size_t entetes(mh_ai_format f, const char *cle, mh_buf *aut, const char *ua, const char *h[8])
{
	size_t k = 0;
	if (f == MH_AI_MESSAGES) {
		h[k++] = "x-api-key";
		h[k++] = cle ? cle : "";
		h[k++] = "anthropic-version";
		h[k++] = "2023-06-01";
	} else if (cle) {
		mh_buf_puts(aut, "Bearer ");
		mh_buf_puts(aut, cle);
		mh_buf_putc(aut, '\0');
		h[k++] = "Authorization";
		h[k++] = aut->data;
	}
	h[k++] = "User-Agent";
	h[k++] = ua;
	return k / 2;
}

/* Un appel, adresse contrôlée à la connexion. La clé du serveur garde l'adresse réglée sur le serveur,
 * choisie par celui qui l'installe : elle n'est pas filtrée (un relais local y est permis). */
static mh_http_issue appel(const mh_config *cfg, const mh_ai_fournisseur *f, const mh_ai_adresse *a, const char *cle,
			   bool serveur, bool get, const char *corps, size_t n, int *status, mh_buf *resp)
{
	mh_buf url, aut;
	mh_buf_init(&url, 0);
	mh_buf_init(&aut, 1024);
	mh_ai_filtre fi = {.reseau = f->reseau, .essai = mh_ai_essai_base() != nullptr};
	mh_http_issue rc = MH_HTTP_PANNE;
	char ua[64];
	const char *h[8] = {nullptr};
	snprintf(ua, sizeof ua, "RtkcHub/%s", MH_VERSION);
	mh_buf_puts(&url, a->base);
	mh_buf_puts(&url, get ? mh_ai_chemin_modeles(f->format) : mh_ai_chemin_demande(f->format));
	mh_buf_putc(&url, '\0');
	size_t nh = entetes(f->format, cle, &aut, ua, h);
	if (mh_buf_failed(&url) || mh_buf_failed(&aut))
		goto out;
	if (!serveur && mh_ai_reseaux_du_hub(cfg, &fi) != 0) {
		rc = MH_HTTP_IP_REFUSEE;
		goto out;
	}
	mh_http_demande d = {.url = url.data,
			     .get = get,
			     .filtre = serveur ? nullptr : mh_ai_ip_permise,
			     .arg = &fi,
			     .hdrs = h,
			     .nh = nh,
			     .body = corps,
			     .n = n,
			     .timeout_s = get ? ESSAI_TIMEOUT_S : DEMANDE_TIMEOUT_S,
			     .max_body = get ? LISTE_MAX : REPONSE_MAX};
	rc = mh_http_demander(&d, status, resp);
	if (rc == MH_HTTP_REPONSE && mh_buf_failed(resp))
		rc = MH_HTTP_SANS_REPONSE;
out:
	if (aut.data)
		mh_wipe(aut.data, aut.len);
	mh_buf_free(&aut);
	mh_buf_free(&url);
	mh_netlist_free(&fi.hub);
	return rc;
}

mh_ai_essai mh_ai_essayer(const mh_config *cfg, const mh_ai_fournisseur *f, const mh_ai_adresse *a, const char *cle,
			  bool cle_serveur, json_t **modeles, char propose[MH_AI_MODELE_MAX + 1])
{
	*modeles = nullptr;
	propose[0] = '\0';
	int st = 0;
	mh_buf resp;
	mh_buf_init(&resp, LISTE_MAX);
	mh_http_issue i = appel(cfg, f, a, cle, cle_serveur, true, nullptr, 0, &st, &resp);
	mh_ai_essai e = i == MH_HTTP_REPONSE
				? mh_ai_lire_modeles(f, st, resp.data ? resp.data : "", resp.len, modeles, propose)
			: i == MH_HTTP_IP_REFUSEE ? MH_AI_ESSAI_ADRESSE_REFUSEE
						  : MH_AI_ESSAI_INJOIGNABLE;
	mh_buf_free(&resp);
	mh_info("assistant IA : essai de %s : %s (HTTP %d)", f->id, mh_ai_essai_code(e), st);
	return e;
}

int mh_ai_demander(const mh_config *cfg, const mh_ai_regl *r, const char *corps, size_t n, mh_ai_answer *a, mh_buf *err)
{
	int st = 0, rc = -1;
	mh_buf resp, brut;
	mh_buf_init(&resp, REPONSE_MAX);
	mh_buf_init(&brut, 0);
	*a = (mh_ai_answer){0};
	mh_http_issue i = appel(cfg, r->f, &r->adr, r->cle, r->cle_serveur, false, corps, n, &st, &resp);
	if (i == MH_HTTP_REPONSE) {
		int p = mh_ai_lire_reponse(r->f->format, st, resp.data ? resp.data : "", resp.len, r->modele, a, &brut);
		if (p == 0)
			rc = 0;
		else if (p == -2)
			mh_buf_puts(&brut, "mémoire");
		/* acceptée (2xx) mais illisible, ou délai dépassé dit par un relais (408, 504) : elle a pu être
		 * traitée. Une réponse vide, elle, dit ses jetons (`vide`). */
		a->inconnue = p != 0 && !a->vide && ((st >= 200 && st < 300) || st == 408 || st == 504);
	} else if (i == MH_HTTP_IP_REFUSEE) {
		mh_buf_putf(&brut, "adresse refusée : %s", r->adr.hote);
	} else if (r->cle_serveur) {
		/* même texte que le hub Rust (reqwest), adresse mise en forme comme lui */
		mh_buf url;
		mh_buf_init(&url, 0);
		mh_buf_puts(&url, r->adr.base);
		mh_buf_puts(&url, mh_ai_chemin_demande(r->f->format));
		mh_buf_putc(&url, '\0');
		mh_buf_puts(&brut, "error sending request for url (");
		if (!mh_buf_failed(&url))
			mh_ai_url_afficher(url.data, &brut);
		mh_buf_putc(&brut, ')');
		mh_buf_free(&url);
	} else {
		mh_buf_putf(&brut, "%s ne répond pas", r->adr.hote);
	}
	if (i == MH_HTTP_SANS_REPONSE)
		a->inconnue = true;
	if (rc != 0)
		mh_ai_masquer(brut.data ? brut.data : "", brut.len, r->cle, err);
	mh_buf_free(&resp);
	mh_buf_free(&brut);
	return rc;
}
