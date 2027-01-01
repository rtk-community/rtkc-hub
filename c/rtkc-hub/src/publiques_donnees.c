/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données des pages publiques lues dans la base (routes_publiques.h). Rien de personnel n'est lu :
 * ni compte, ni adresse, ni courriel ; les positions des bases sont arrondies au rendu
 * (publiques.c, réglage « pages_publiques.arrondi_m »).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "attente.h"
#include "castreg_reglages.h"
#include "conservation_db.h"
#include "etat_public.h"
#include "legal.h"
#include "markdown.h"
#include "log.h"
#include "publiques_bilan.h"
#include "publiques_recepteurs.h"
#include "routes_publiques.h"
#include "vbs.h"

#include "near.h"
#include "mh_common.h"

void mh_publiques_lot_liberer(mh_publiques_lot *lot)
{
	for (size_t i = 0; i < lot->nres; i++)
		PQclear(lot->res[i]);
	for (size_t i = 0; i < lot->nmem; i++)
		free(lot->mem[i]);
	*lot = (mh_publiques_lot){0};
}

/* Texte absent ou fait seulement de blancs. */
static bool blanc(const char *s)
{
	if (s == nullptr)
		return true;
	for (; *s != 0; s++)
		if (*s != ' ' && *s != '\t' && *s != '\n' && *s != '\r')
			return false;
	return true;
}

static bool garder_res(mh_publiques_lot *lot, PGresult *r)
{
	if (!mh_db_ok(r) || lot->nres >= MH_PUBLIQUES_LOT_MAX) {
		PQclear(r);
		return false;
	}
	lot->res[lot->nres++] = r;
	return true;
}

static void *garder_mem(mh_publiques_lot *lot, size_t n)
{
	if (lot->nmem >= MH_PUBLIQUES_LOT_MAX)
		return nullptr;
	void *p = calloc(n != 0 ? n : 1, 1);
	if (p != nullptr)
		lot->mem[lot->nmem++] = p;
	return p;
}

static int64_t entier(const PGresult *r, int ligne, int col)
{
	return PQgetisnull(r, ligne, col) ? 0 : strtoll(PQgetvalue(r, ligne, col), nullptr, 10);
}

/* ------------------------------------------------------------------ /etat */

/* Stations du réseau : les bases locales en service (comme /points-de-montage), comptées seulement ;
 * ni nom ni position ne sont lus. En ligne : reçue dans les deux dernières minutes. */
static int stations_etat(mh_db *db, mh_pub_donnees *d, mh_publiques_lot *lot)
{
	PGresult *r = mh_q(db,
			   "SELECT COALESCE(b.last_seen_at > now() - interval '2 minutes', false),"
			   " COALESCE(floor(extract(epoch FROM b.last_seen_at))::bigint, 0)"
			   " FROM bases b WHERE b.origin = 'local'" MH_ATTENTE_HORS " AND b.state IN ('validation', 'active', 'degraded')"
			   " LIMIT 20000",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r))
		return -1;
	size_t n = (size_t)PQntuples(r);
	mh_pub_station *s = garder_mem(lot, n * sizeof *s);
	if (s == nullptr)
		return -1;
	for (size_t i = 0; i < n; i++)
		s[i] = (mh_pub_station){.en_ligne = PQgetvalue(r, (int)i, 0)[0] == 't', .vu_unix = entier(r, (int)i, 1)};
	d->stations = s;
	d->n_stations = n;
	return 0;
}

/* Texte d'une remarque, gardé dans le lot jusqu'au calcul de la page. */
static const char *note(mh_publiques_lot *lot, const char *texte)
{
	size_t n = strlen(texte) + 1;
	char *p = garder_mem(lot, n);
	if (p != nullptr)
		memcpy(p, texte, n);
	return p;
}

#define NSERVICES 5

/* Corrections RTK : les rovers de contrôle du hub (service_probes), qui se connectent au caster
 * comme un client et jugent ce qui est servi. Une mesure plus vieille que trois intervalles ne
 * compte plus. */
static bool service_caster(mh_db *db, mh_pub_service *s, mh_publiques_lot *lot)
{
	PGresult *r = mh_q(db,
			   "WITH p AS (SELECT state, state_since,"
			   "  last_at > now() - make_interval(secs => 3 * interval_s) AS frais"
			   "  FROM service_probes WHERE enabled)"
			   " SELECT count(*), count(*) FILTER (WHERE frais),"
			   " count(*) FILTER (WHERE frais AND state = 'down'),"
			   " count(*) FILTER (WHERE frais AND state = 'degraded'),"
			   " COALESCE(floor(extract(epoch FROM max(state_since) FILTER (WHERE frais AND state <> 'ok')))::bigint, 0)"
			   " FROM p",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r) || PQntuples(r) != 1)
		return false;
	int64_t n = entier(r, 0, 0), frais = entier(r, 0, 1), bas = entier(r, 0, 2), moyen = entier(r, 0, 3);
	*s = (mh_pub_service){.nom_fr = "Corrections RTK (caster)", .nom_en = "RTK corrections (caster)", .corrections = true};
	char fr[160], en[160];
	if (n == 0) {
		s->etat = MH_PUB_S_INCONNU;
		s->note_fr = "aucun rover de contrôle n’est configuré";
		s->note_en = "no control rover is configured";
	} else if (frais == 0) {
		s->etat = MH_PUB_S_INCONNU;
		s->note_fr = "pas de mesure récente";
		s->note_en = "no recent measurement";
	} else if (bas == frais) {
		s->etat = MH_PUB_S_PANNE;
		s->depuis_unix = entier(r, 0, 4);
	} else if (bas > 0 || moyen > 0) {
		s->etat = MH_PUB_S_DEGRADE;
		snprintf(fr, sizeof fr, "%" PRId64 " rover%s de contrôle sur %" PRId64 " en difficulté", bas + moyen,
			 bas + moyen > 1 ? "s" : "", frais);
		snprintf(en, sizeof en, "%" PRId64 " of %" PRId64 " control rovers in trouble", bas + moyen, frais);
		s->note_fr = note(lot, fr);
		s->note_en = note(lot, en);
		s->depuis_unix = entier(r, 0, 4);
	} else {
		s->etat = MH_PUB_S_OK;
	}
	return true;
}

/* Station virtuelle : les sondes VBS (vbs_probes), jugées par gnss-qc sur le flux reçu.
 * synthesised : la station virtuelle est servie ; passthrough : une base réelle à sa place ;
 * down : rien reçu. Mesure récente : moins de 15 minutes. */
static bool service_vbs(mh_db *db, mh_pub_service *s, mh_publiques_lot *lot)
{
	PGresult *r = mh_q(db,
			   "WITH p AS (SELECT served_kind, since, last_qc_at > now() - interval '15 minutes' AS frais"
			   "  FROM vbs_probes WHERE enabled)"
			   " SELECT count(*), count(*) FILTER (WHERE frais),"
			   " count(*) FILTER (WHERE frais AND served_kind IN ('down', 'refused')),"
			   " count(*) FILTER (WHERE frais AND served_kind IN ('passthrough', 'nearest')),"
			   " COALESCE(floor(extract(epoch FROM max(since) FILTER (WHERE frais AND served_kind <> 'synthesised')))::bigint, 0)"
			   " FROM p",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r) || PQntuples(r) != 1)
		return false;
	int64_t n = entier(r, 0, 0), frais = entier(r, 0, 1), bas = entier(r, 0, 2), repli = entier(r, 0, 3);
	*s = (mh_pub_service){.nom_fr = "Station virtuelle (VBS)", .nom_en = "Virtual station (VBS)"};
	if (n == 0) {
		s->etat = MH_PUB_S_INCONNU;
		s->note_fr = "aucune sonde n’est configurée";
		s->note_en = "no probe is configured";
	} else if (frais == 0) {
		s->etat = MH_PUB_S_INCONNU;
		s->note_fr = "pas de mesure récente";
		s->note_en = "no recent measurement";
	} else if (bas == frais) {
		s->etat = MH_PUB_S_PANNE;
		s->depuis_unix = entier(r, 0, 4);
	} else if (bas > 0) {
		s->etat = MH_PUB_S_DEGRADE;
		s->note_fr = "une partie de la zone ne reçoit rien";
		s->note_en = "part of the area receives nothing";
		s->depuis_unix = entier(r, 0, 4);
	} else if (repli > 0) {
		s->etat = MH_PUB_S_DEGRADE;
		s->note_fr = "une base réelle est servie à la place de la station virtuelle";
		s->note_en = "a real base is served instead of the virtual station";
		s->depuis_unix = entier(r, 0, 4);
	} else {
		s->etat = MH_PUB_S_OK;
	}
	return true;
}

/* Courriels du réseau (alertes) : les envois des dernières 24 heures (alert_deliveries). */
static bool service_courriels(mh_db *db, mh_pub_service *s, mh_publiques_lot *lot)
{
	PGresult *r = mh_q(db,
			   "SELECT count(*), count(*) FILTER (WHERE ok) FROM alert_deliveries"
			   " WHERE channel = 'email' AND at > now() - interval '24 hours'",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r) || PQntuples(r) != 1)
		return false;
	int64_t n = entier(r, 0, 0), ok = entier(r, 0, 1);
	*s = (mh_pub_service){.nom_fr = "Courriels du réseau", .nom_en = "Network e-mails"};
	char fr[160], en[160];
	if (n == 0) {
		s->etat = MH_PUB_S_INCONNU;
		s->note_fr = "aucun envoi en 24 h : pas de mesure";
		s->note_en = "nothing sent in 24 h: no measurement";
	} else if (ok == n) {
		s->etat = MH_PUB_S_OK;
	} else {
		s->etat = ok == 0 ? MH_PUB_S_PANNE : MH_PUB_S_DEGRADE;
		snprintf(fr, sizeof fr, "%" PRId64 " envoi%s sur %" PRId64 " en échec en 24 h", n - ok, n - ok > 1 ? "s" : "", n);
		snprintf(en, sizeof en, "%" PRId64 " of %" PRId64 " sendings failed in 24 h", n - ok, n);
		s->note_fr = note(lot, fr);
		s->note_en = note(lot, en);
	}
	return true;
}

static int donnees_etat(mh_db *db, const mh_config *cfg, mh_pub_donnees *d, mh_publiques_lot *lot)
{
	if (stations_etat(db, d, lot) != 0)
		return -1;
	mh_pub_service *s = garder_mem(lot, NSERVICES * sizeof *s);
	if (s == nullptr)
		return -1;
	size_t n = 0;
	if (!service_caster(db, &s[n++], lot))
		return -1;
	/* Inscription des bases et application Rover : servies par ce hub, qui vient de lire la base
	 * pour écrire cette page. */
	s[n++] = (mh_pub_service){.nom_fr = "Inscription des bases", .nom_en = "Base registration", .etat = MH_PUB_S_OK};
	if (mh_vbs_actif(db, cfg) && !service_vbs(db, &s[n++], lot))
		return -1;
	s[n++] = (mh_pub_service){.nom_fr = "Application Rover", .nom_en = "Rover app", .etat = MH_PUB_S_OK};
	if (cfg->smtp_url != nullptr && cfg->smtp_url[0] != 0 && !service_courriels(db, &s[n++], lot))
		return -1;
	d->services = s;
	d->n_services = n;
	return 0;
}

/* ------------------------------------------------------------------ /couverture */

/* Bases locales en service ; le nom et la position ne sont lus que pour celles dont le propriétaire
 * a donné son accord (clé « etat_public.accord.<point de montage> », comme /points-de-montage) :
 * les autres ne sont que comptées. La position est arrondie au rendu. */
static int donnees_couverture(mh_db *db, mh_pub_donnees *d, mh_publiques_lot *lot)
{
	PGresult *r = mh_q(db,
			   "SELECT CASE WHEN a.accord THEN b.mountpoint END, a.accord,"
			   " CASE WHEN a.accord THEN b.lat END, CASE WHEN a.accord THEN b.lon END,"
			   " COALESCE(b.last_seen_at > now() - interval '2 minutes', false)"
			   " FROM bases b CROSS JOIN LATERAL (SELECT EXISTS (SELECT 1 FROM settings s"
			   "  WHERE s.key = '" MH_ETAT_CLE_ACCORD "' || b.mountpoint"
			   "  AND s.value = '{\"enabled\": true}'::jsonb) AS accord) a"
			   " WHERE b.origin = 'local'" MH_ATTENTE_HORS " AND b.state IN ('validation', 'active', 'degraded')"
			   " ORDER BY b.mountpoint LIMIT 20000",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r))
		return -1;
	size_t n = (size_t)PQntuples(r);
	mh_pub_station *s = garder_mem(lot, n * sizeof *s);
	if (s == nullptr)
		return -1;
	for (size_t i = 0; i < n; i++) {
		int k = (int)i;
		bool accord = PQgetvalue(r, k, 1)[0] == 't', pos = accord && !PQgetisnull(r, k, 2) && !PQgetisnull(r, k, 3);
		s[i] = (mh_pub_station){.nom = accord ? PQgetvalue(r, k, 0) : nullptr, .accord_public = accord,
					.position_connue = pos, .lat = pos ? strtod(PQgetvalue(r, k, 2), nullptr) : 0,
					.lon = pos ? strtod(PQgetvalue(r, k, 3), nullptr) : 0,
					.en_ligne = PQgetvalue(r, k, 4)[0] == 't'};
	}
	d->stations = s;
	d->n_stations = n;
	return 0;
}

/* ------------------------------------------------------------------ /recepteurs */

/* Liste tenue par l'administrateur (PUT /api/v1/public-pages/receivers), gardée dans la table
 * settings sous la clé MH_PUBR_CLE ; l'historique ne porte aucun nom de personne. */
static int donnees_recepteurs(mh_db *db, mh_pub_donnees *d, mh_publiques_lot *lot)
{
	PGresult *r = mh_q(db,
			   "SELECT e->>'brand', e->>'model',"
			   " CASE e->>'compat' WHEN 'compatible' THEN 0 WHEN 'partial' THEN 1 ELSE 2 END,"
			   " e->>'note_fr', e->>'note_en'"
			   " FROM settings s, jsonb_array_elements(CASE WHEN jsonb_typeof(s.value->'receivers') = 'array'"
			   "  THEN s.value->'receivers' ELSE '[]'::jsonb END) WITH ORDINALITY AS t(e, i)"
			   " WHERE s.key = '" MH_PUBR_CLE "' AND jsonb_typeof(e) = 'object'"
			   " AND e->>'brand' IS NOT NULL AND e->>'model' IS NOT NULL"
			   " ORDER BY i LIMIT 2000",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r))
		return -1;
	size_t n = (size_t)PQntuples(r);
	mh_pub_recepteur *x = garder_mem(lot, n * sizeof *x);
	if (x == nullptr)
		return -1;
	for (size_t i = 0; i < n; i++) {
		int k = (int)i;
		x[i] = (mh_pub_recepteur){.marque = PQgetvalue(r, k, 0), .modele = PQgetvalue(r, k, 1),
					  .compat = (mh_pub_compat)entier(r, k, 2),
					  .note_fr = PQgetisnull(r, k, 3) ? nullptr : PQgetvalue(r, k, 3),
					  .note_en = PQgetisnull(r, k, 4) ? nullptr : PQgetvalue(r, k, 4)};
	}
	PGresult *h = mh_q(db,
			   "SELECT (e->>'at')::bigint, COALESCE(e->>'text_fr', ''), COALESCE(e->>'text_en', '')"
			   " FROM settings s, jsonb_array_elements(CASE WHEN jsonb_typeof(s.value->'history') = 'array'"
			   "  THEN s.value->'history' ELSE '[]'::jsonb END) WITH ORDINALITY AS t(e, i)"
			   " WHERE s.key = '" MH_PUBR_CLE "' AND jsonb_typeof(e) = 'object'"
			   " AND (e->>'at') ~ '^[0-9]{1,12}$'"
			   " ORDER BY i LIMIT 500",
			   0, nullptr, nullptr);
	if (!garder_res(lot, h))
		return -1;
	size_t m = (size_t)PQntuples(h);
	mh_pub_histo *y = garder_mem(lot, m * sizeof *y);
	if (y == nullptr)
		return -1;
	for (size_t i = 0; i < m; i++) {
		int k = (int)i;
		y[i] = (mh_pub_histo){.quand_unix = entier(h, k, 0), .texte_fr = PQgetvalue(h, k, 1),
				      .texte_en = PQgetvalue(h, k, 2)};
	}
	d->recepteurs = x;
	d->n_recepteurs = n;
	d->histo = y;
	d->n_histo = m;
	return 0;
}

/* ------------------------------------------------------------------ /bilan */

/* Bilans validés par l'administrateur (clés « pages_publiques.bilan.AAAA »), seuls publiés : la
 * liste des années, puis celle demandée (la dernière si aucune). Année demandée sans bilan : 1
 * (404). Bilan gardé illisible (édité hors du hub) : -1 (503), jamais une page à moitié vraie. */
static int donnees_bilan(mh_db *db, const mh_pub_requete *q, mh_pub_donnees *d, mh_publiques_lot *lot)
{
	PGresult *r = mh_q(db,
			   "SELECT substr(key, 23)::int FROM settings WHERE key ~ '^pages_publiques[.]bilan[.][0-9]{4}$'"
			   " ORDER BY 1 LIMIT 100",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r))
		return -1;
	size_t n = (size_t)PQntuples(r);
	int *annees = garder_mem(lot, n * sizeof *annees);
	if (annees == nullptr)
		return -1;
	int voulue = 0;
	for (size_t i = 0; i < n; i++) {
		annees[i] = (int)entier(r, (int)i, 0);
		if (q->annee == 0 || annees[i] == q->annee)
			voulue = annees[i];
	}
	d->annees = annees;
	d->n_annees = n;
	if (voulue == 0)
		return q->annee != 0 ? 1 : 0; /* aucun bilan : la page le dit ; année inconnue : 404 */
	char cle[40];
	snprintf(cle, sizeof cle, MH_PUB_BILAN_CLE "%04d", voulue);
	const char *v[1] = {cle};
	PGresult *b = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!garder_res(lot, b) || PQntuples(b) != 1)
		return -1;
	mh_pub_bilan_doc doc;
	mh_pub_bilan_doc_init(&doc);
	char err[160];
	if (mh_pub_bilan_lire_json(PQgetvalue(b, 0, 0), (size_t)PQgetlength(b, 0, 0), &doc, err, sizeof err) != 0 ||
	    doc.b.annee != voulue) {
		mh_warn("pages publiques : bilan %d illisible (%s), /bilan en panne", voulue, err);
		mh_pub_bilan_doc_free(&doc);
		return -1;
	}
	mh_pub_bilan *x = garder_mem(lot, sizeof *x);
	if (x == nullptr) {
		mh_pub_bilan_doc_free(&doc);
		return -1;
	}
	*x = doc.b;
	/* textes recopiés dans le lot : le document est libéré tout de suite */
	const char **champs[4] = {&x->couts_fr, &x->couts_en, &x->soutiens_fr, &x->soutiens_en};
	for (int i = 0; i < 4; i++) {
		*champs[i] = nullptr;
		if (doc.textes[i] != nullptr) {
			*champs[i] = note(lot, doc.textes[i]);
			if (*champs[i] == nullptr) {
				mh_pub_bilan_doc_free(&doc);
				return -1;
			}
		}
	}
	mh_pub_bilan_doc_free(&doc);
	d->bilan = x;
	return 0;
}

/* ------------------------------------------------------------------ /aide */

/* Ce que le chapitre cite : l'adresse publique du caster (HUB_PUBLIC_CASTER_HOST, _PORT), le point
 * de montage « NEAR » que le caster du hub sert toujours, et l'adresse de contact des mentions
 * légales (case « contact », écrite par l'administrateur pour être publiée). Rien d'autre. */
static int donnees_aide(mh_db *db, const mh_config *cfg, mh_pub_donnees *d, mh_publiques_lot *lot)
{
	mh_pub_aide *a = garder_mem(lot, sizeof *a);
	if (a == nullptr)
		return -1;
	a->caster_hote = cfg->public_caster_host;
	a->caster_port = cfg->has_public_caster_port ? cfg->public_caster_port : 0;
	a->point_proche = mh_near_actif(db) ? "NEAR" : "";
	PGresult *r = mh_q(db,
			   "SELECT value->>'contact' FROM settings WHERE key = 'legal:fields'"
			   " AND jsonb_typeof(value->'contact') = 'string'",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r))
		return -1;
	a->contact = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) ? PQgetvalue(r, 0, 0) : nullptr;
	if (blanc(a->contact))
		a->contact = cfg->operator_contact;
	d->aide = a;
	return 0;
}

/* ------------------------------------------------------------------ /vie-privee */

/* Traces des rovers en vigueur (conservation_db.h, comme la purge) : *heures (0 : non lue, si la base
 * refuse) et *aucune (vrai : aucune trace gardée). */
static void traces(mh_db *db, unsigned *heures, bool *aucune)
{
	int32_t h;
	mh_traces_origine o;
	bool ill;
	char err[200];
	*heures = 0;
	*aucune = false;
	if (mh_db_traces_rovers(db, &h, &o, &ill, err, sizeof err) != 0)
		return;
	*aucune = h == 0;
	*heures = (unsigned)h;
}

/* Mentions légales publiées dans la langue (clé « legal:text:mentions:fr|en » de routes_legal.c),
 * rendues en HTML comme GET /api/v1/legal/mentions/public, vérifiées (mh_legal_html_refus) ; le
 * titre (h1) devient un h2 (la page a déjà son h1). Nul si rien n'est publié ou si le texte est
 * refusé. */
static const char *mentions_html(mh_db *db, mh_pub_langue l, mh_publiques_lot *lot, int *rc)
{
	const char *v[1] = {l == MH_PUB_EN ? "legal:text:mentions:en" : "legal:text:mentions:fr"};
	PGresult *r = mh_q(db,
			   "SELECT value->>'published' FROM settings WHERE key = $1"
			   " AND jsonb_typeof(value->'published') = 'string'",
			   1, v, nullptr);
	if (!garder_res(lot, r)) {
		*rc = -1;
		return nullptr;
	}
	if (PQntuples(r) == 0 || PQgetisnull(r, 0, 0))
		return nullptr;
	const char *md = PQgetvalue(r, 0, 0);
	mh_buf h;
	mh_buf_init(&h, (size_t)256 * 1024);
	const char *out = nullptr;
	if (mh_markdown_html(md, strlen(md), &h) == 0 && !mh_buf_failed(&h) && h.data != nullptr &&
	    mh_legal_html_refus(h.data, h.len) == nullptr) {
		char *x = garder_mem(lot, h.len + 1);
		if (x == nullptr) {
			*rc = -1;
		} else {
			memcpy(x, h.data, h.len + 1);
			char *a = strstr(x, "<h1>"), *z = a != nullptr ? strstr(a, "</h1>") : nullptr;
			if (a != nullptr && z != nullptr) {
				a[2] = '2';
				z[3] = '2';
			}
			out = x;
		}
	} else {
		mh_warn("pages publiques : mentions légales publiées illisibles, montrées « non disponibles »");
	}
	mh_buf_free(&h);
	return out;
}

/* Journal détaillé du caster (mh_pub_vie_privee.detail), ou nul s'il est éteint. */
static int detail_journal(mh_db *db, mh_publiques_lot *lot, const char **detail)
{
	PGresult *r = mh_q(db, MH_CASTREG_DETAIL_SQL, 0, nullptr, nullptr);
	if (!garder_res(lot, r))
		return -1;
	*detail = PQntuples(r) > 0 ? PQgetvalue(r, 0, 0) : nullptr;
	return 0;
}

/* Responsable du traitement (cases organisation, contact, dpo des mentions légales), mentions
 * légales publiées, durées de conservation en vigueur (conservation_db.h, traces des rovers comprises). */
static int donnees_vie_privee(mh_db *db, const mh_config *cfg, const mh_pub_requete *q, mh_pub_donnees *d,
			      mh_publiques_lot *lot)
{
	mh_pub_vie_privee *v = garder_mem(lot, sizeof *v);
	if (v == nullptr)
		return -1;
	PGresult *r = mh_q(db,
			   "SELECT CASE WHEN jsonb_typeof(value->'organisation') = 'string' THEN value->>'organisation' END,"
			   " CASE WHEN jsonb_typeof(value->'contact') = 'string' THEN value->>'contact' END,"
			   " CASE WHEN jsonb_typeof(value->'dpo') = 'string' THEN value->>'dpo' END"
			   " FROM settings WHERE key = 'legal:fields'",
			   0, nullptr, nullptr);
	if (!garder_res(lot, r))
		return -1;
	if (PQntuples(r) > 0) {
		v->organisation = PQgetisnull(r, 0, 0) ? nullptr : PQgetvalue(r, 0, 0);
		v->contact = PQgetisnull(r, 0, 1) ? nullptr : PQgetvalue(r, 0, 1);
		v->dpo = PQgetisnull(r, 0, 2) ? nullptr : PQgetvalue(r, 0, 2);
	}
	/* Cases non écrites : HUB_OPERATOR_NAME et HUB_OPERATOR_CONTACT, responsable et contact de
	 * l'ancienne page /vie-privee (déploiements d'avant) ; les cases écrites l'emportent. */
	if (blanc(v->organisation))
		v->organisation = cfg->operator_name;
	if (blanc(v->contact))
		v->contact = cfg->operator_contact;
	int rc = 0;
	v->mentions_html = mentions_html(db, q->langue, lot, &rc);
	if (rc != 0)
		return -1;
	mh_conservation cons;
	int32_t reglage = 0;
	bool illisible = false;
	char err[200];
	if (mh_db_conservation(db, cfg->retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0)
		return -1;
	v->journal_j = cons.series > 0 ? (unsigned)cons.series : 0;
	traces(db, &v->trace_h, &v->trace_aucune);
	d->vie_privee = v;
	return detail_journal(db, lot, &v->detail);
}

/* Espace libre-service des comptes NTRIP des rovers (routes_rovers_comptes.c, réglage
 * « rovers:comptes:libre_service », éteint par défaut) : lu comme le fait le hub pour ses routes
 * /api/v1/rover-self/…, qui répondent 404 tant qu'il est éteint. 0, ou -1 si la base refuse. */
static int rover_libre_service(mh_db *db, mh_pub_donnees *d)
{
	PGresult *r = mh_q(db,
			   "SELECT COALESCE((SELECT jsonb_typeof(value->'enabled') = 'boolean' AND (value->>'enabled')::bool\n"
			   "                 FROM settings WHERE key = 'rovers:comptes:libre_service'), false),"
			   " EXISTS (SELECT 1 FROM settings WHERE key='rovers:comptes:demandes' AND value='true'::jsonb)",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		return -1;
	}
	d->rover_demandes = *PQgetvalue(r, 0, 1) == 't';
	d->rover_libre_eteint = strcmp(PQgetvalue(r, 0, 0), "t") != 0;
	PQclear(r);
	return 0;
}

int mh_publiques_donnees(mh_db *db, const mh_config *cfg, const mh_pub_requete *q, mh_pub_donnees *d,
			 mh_publiques_lot *lot)
{
	switch (q->page) {
	case MH_PUB_ETAT:
		return donnees_etat(db, cfg, d, lot);
	case MH_PUB_COUVERTURE: /* page et GeoJSON */
		return donnees_couverture(db, d, lot);
	case MH_PUB_RECEPTEURS:
		return donnees_recepteurs(db, d, lot);
	case MH_PUB_BILAN:
		return donnees_bilan(db, q, d, lot);
	case MH_PUB_AIDE:
		return donnees_aide(db, cfg, d, lot);
	case MH_PUB_VIE_PRIVEE:
		return donnees_vie_privee(db, cfg, q, d, lot);
	case MH_PUB_ROVER: /* durée de la trace, et l'interrupteur de l'espace libre-service des comptes */
		traces(db, &d->rover_trace_h, &d->rover_trace_aucune);
		if (detail_journal(db, lot, &d->rover_detail) != 0)
			return -1;
		return rover_libre_service(db, d);
	default:
		/* Les autres pages apportent leurs données dans leur propre branche. */
		return 0;
	}
}
