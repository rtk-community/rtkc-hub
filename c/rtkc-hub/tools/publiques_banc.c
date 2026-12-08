/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données d'un jeu de comparaison des pages publiques. Voir publiques_banc.h.
 */
#include "publiques_banc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *texte(json_t *o, const char *cle)
{
	json_t *x = json_object_get(o, cle);
	return json_is_string(x) ? json_string_value(x) : nullptr;
}

/* Tableau alloué de n éléments de taille t, gardé pour mh_pub_banc_liberer. */
static void *tableau(mh_pub_banc *b, size_t n, size_t t)
{
	if (b->nmem >= sizeof b->mem / sizeof b->mem[0])
		return nullptr;
	void *p = calloc(n > 0 ? n : 1, t);
	if (p != nullptr)
		b->mem[b->nmem++] = p;
	return p;
}

static int64_t entier(json_t *o, const char *cle)
{
	return (int64_t)json_integer_value(json_object_get(o, cle));
}

/* /etat : « services » [{nom_fr, nom_en, etat: ok|degrade|panne|inconnu, note_fr, note_en, depuis,
 * corrections}] ; « stations » {en_ligne, hors_ligne, hors_ligne_longtemps} (comptes seulement :
 * la page ne nomme aucune station ; les « longtemps » ont été vues il y a deux jours, les autres
 * il y a une heure). */
static int lire_etat(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	static const char *const ETATS[4] = {"ok", "degrade", "panne", "inconnu"};
	json_t *sv = json_object_get(o, "services");
	size_t ns = json_array_size(sv);
	mh_pub_service *s = tableau(b, ns, sizeof *s);
	if (s == nullptr)
		return -1;
	for (size_t i = 0; i < ns; i++) {
		json_t *x = json_array_get(sv, i);
		const char *e = texte(x, "etat");
		unsigned k = 4;
		for (unsigned j = 0; e != nullptr && j < 4; j++)
			if (strcmp(e, ETATS[j]) == 0)
				k = j;
		if (k == 4) {
			snprintf(raison, n, "services[%zu] : « etat » inconnu", i);
			return -1;
		}
		s[i] = (mh_pub_service){.nom_fr = texte(x, "nom_fr"), .nom_en = texte(x, "nom_en"), .etat = (mh_pub_etat_service)k,
					.note_fr = texte(x, "note_fr"), .note_en = texte(x, "note_en"),
					.depuis_unix = entier(x, "depuis"), .corrections = json_is_true(json_object_get(x, "corrections"))};
	}
	b->d.services = s;
	b->d.n_services = ns;
	json_t *st = json_object_get(o, "stations");
	int64_t on = entier(st, "en_ligne"), off = entier(st, "hors_ligne"), longtemps = entier(st, "hors_ligne_longtemps");
	if (on < 0 || off < 0 || longtemps < 0 || longtemps > off || on + off > 20000) {
		snprintf(raison, n, "« stations » : nombres refusés");
		return -1;
	}
	size_t total = (size_t)(on + off);
	mh_pub_station *t = tableau(b, total, sizeof *t);
	if (t == nullptr)
		return -1;
	for (size_t i = 0; i < total; i++) {
		bool vieux = i >= (size_t)on && i < (size_t)(on + longtemps);
		t[i] = (mh_pub_station){.en_ligne = i < (size_t)on, .vu_unix = b->d.maintenant_unix - (vieux ? 2 * 86400 : 3600)};
	}
	b->d.stations = t;
	b->d.n_stations = total;
	return 0;
}

/* /couverture : « stations » [{nom, lat, lon (absents : position non connue), en_ligne}] avec
 * l'accord de leur propriétaire ; « sans_accord » : nombre de stations du réseau sans accord
 * (comptées seulement). */
static int lire_couverture(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	json_t *st = json_object_get(o, "stations");
	int64_t sans = entier(o, "sans_accord");
	size_t na = json_array_size(st);
	if (sans < 0 || sans > 20000 || na > 20000) {
		snprintf(raison, n, "« stations » ou « sans_accord » refusés");
		return -1;
	}
	size_t total = na + (size_t)sans;
	mh_pub_station *s = tableau(b, total, sizeof *s);
	if (s == nullptr)
		return -1;
	for (size_t i = 0; i < na; i++) {
		json_t *x = json_array_get(st, i);
		json_t *la = json_object_get(x, "lat"), *lo = json_object_get(x, "lon");
		s[i] = (mh_pub_station){.nom = texte(x, "nom"), .accord_public = true, .position_connue = json_is_number(la) && json_is_number(lo),
					.lat = json_number_value(la), .lon = json_number_value(lo),
					.en_ligne = json_is_true(json_object_get(x, "en_ligne"))};
	}
	for (size_t i = na; i < total; i++)
		s[i] = (mh_pub_station){.nom = "SANS-ACCORD", .position_connue = true, .lat = 46.5, .lon = 2.5, .en_ligne = true};
	b->d.stations = s;
	b->d.n_stations = total;
	return 0;
}

/* /recepteurs : « recepteurs » [{marque, modele, compat: compatible|partial|none, note_fr,
 * note_en}] ; « historique » [{quand (secondes Unix), texte_fr, texte_en}], le plus récent en
 * premier (la forme gardée par PUT /api/v1/public-pages/receivers). */
static int lire_recepteurs(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	static const char *const COMPAT[3] = {"compatible", "partial", "none"};
	json_t *rv = json_object_get(o, "recepteurs"), *hv = json_object_get(o, "historique");
	size_t nr = json_array_size(rv), nh = json_array_size(hv);
	if (nr > 2000 || nh > 500) {
		snprintf(raison, n, "« recepteurs » ou « historique » trop longs");
		return -1;
	}
	mh_pub_recepteur *r = tableau(b, nr, sizeof *r);
	mh_pub_histo *h = tableau(b, nh, sizeof *h);
	if (r == nullptr || h == nullptr)
		return -1;
	for (size_t i = 0; i < nr; i++) {
		json_t *x = json_array_get(rv, i);
		const char *c = texte(x, "compat");
		unsigned k = 3;
		for (unsigned j = 0; c != nullptr && j < 3; j++)
			if (strcmp(c, COMPAT[j]) == 0)
				k = j;
		if (k == 3) {
			snprintf(raison, n, "recepteurs[%zu] : « compat » inconnue", i);
			return -1;
		}
		r[i] = (mh_pub_recepteur){.marque = texte(x, "marque"), .modele = texte(x, "modele"), .compat = (mh_pub_compat)k,
					  .note_fr = texte(x, "note_fr"), .note_en = texte(x, "note_en")};
	}
	for (size_t i = 0; i < nh; i++) {
		json_t *x = json_array_get(hv, i);
		h[i] = (mh_pub_histo){.quand_unix = entier(x, "quand"), .texte_fr = texte(x, "texte_fr"),
				      .texte_en = texte(x, "texte_en")};
	}
	b->d.recepteurs = r;
	b->d.n_recepteurs = nr;
	b->d.histo = h;
	b->d.n_histo = nh;
	return 0;
}

/* /bilan : « bilan » (absent : aucun bilan publié) {annee, stations, comptes, volume_octets,
 * disponibilite_pct (absents ou nuls : non renseignés), mesure_debut, mesure_fin, releve_le,
 * couts_fr, couts_en, soutiens_fr, soutiens_en} ; « annees » : années publiées, croissantes. */
static int lire_bilan(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	json_t *an = json_object_get(o, "annees"), *x = json_object_get(o, "bilan");
	size_t na = json_array_size(an);
	int *a = tableau(b, na, sizeof *a);
	mh_pub_bilan *y = tableau(b, 1, sizeof *y);
	if (a == nullptr || y == nullptr)
		return -1;
	for (size_t i = 0; i < na; i++)
		a[i] = (int)json_integer_value(json_array_get(an, i));
	b->d.annees = a;
	b->d.n_annees = na;
	if (x == nullptr)
		return 0;
	if (!json_is_object(x) || entier(x, "annee") < 2000 || entier(x, "annee") > 9999) {
		snprintf(raison, n, "« bilan » : « annee » de 2000 à 9999 attendue");
		return -1;
	}
	json_t *dispo = json_object_get(x, "disponibilite_pct");
	*y = (mh_pub_bilan){.annee = (int)entier(x, "annee"),
			    .stations = {json_is_integer(json_object_get(x, "stations")), entier(x, "stations")},
			    .comptes = {json_is_integer(json_object_get(x, "comptes")), entier(x, "comptes")},
			    .volume_octets = {json_is_integer(json_object_get(x, "volume_octets")), entier(x, "volume_octets")},
			    .disponibilite_pct = {json_is_number(dispo), json_number_value(dispo)},
			    .couts_fr = texte(x, "couts_fr"), .couts_en = texte(x, "couts_en"),
			    .soutiens_fr = texte(x, "soutiens_fr"), .soutiens_en = texte(x, "soutiens_en"),
			    .mesure_debut = entier(x, "mesure_debut"), .mesure_fin = entier(x, "mesure_fin"),
			    .releve_le = entier(x, "releve_le")};
	b->d.bilan = y;
	return 0;
}

/* /aide : « aide » (absent : rien de réglé) {caster_hote, caster_port, point_proche, contact} ;
 * « chapitre » : nom du chapitre (absent : le premier). */
static int lire_aide(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	const char *ch = texte(o, "chapitre");
	if (ch != nullptr) {
		char chemin[64], req[96];
		snprintf(chemin, sizeof chemin, "/aide");
		int w = snprintf(req, sizeof req, "chapitre=%s", ch);
		mh_pub_requete q;
		if (w < 0 || (size_t)w >= sizeof req || !mh_pub_route(chemin, strlen(chemin), req, (size_t)w, nullptr, 0, &q) ||
		    (q.chapitre == 0 && strcmp(ch, "premiers-pas") != 0)) {
			snprintf(raison, n, "« chapitre » inconnu");
			return -1;
		}
		b->q.chapitre = q.chapitre;
	}
	json_t *x = json_object_get(o, "aide");
	if (x == nullptr)
		return 0;
	mh_pub_aide *a = tableau(b, 1, sizeof *a);
	if (a == nullptr)
		return -1;
	int64_t port = entier(x, "caster_port");
	if (port < 0 || port > 65535) {
		snprintf(raison, n, "« aide.caster_port » de 0 à 65535 attendu");
		return -1;
	}
	*a = (mh_pub_aide){.caster_hote = texte(x, "caster_hote"), .caster_port = (uint16_t)port,
			   .point_proche = texte(x, "point_proche"), .contact = texte(x, "contact")};
	b->d.aide = a;
	return 0;
}

/* /vie-privee : « vie_privee » (absent : rien de lu) {organisation, contact, dpo, mentions_html
 * (HTML déjà sûr, comme le rend le hub), trace_h, journal_j}. */
static int lire_vie_privee(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	json_t *x = json_object_get(o, "vie_privee");
	if (x == nullptr)
		return 0;
	int64_t th = entier(x, "trace_h"), jj = entier(x, "journal_j");
	if (th < 0 || th > 8784 || jj < 0 || jj > 182) {
		snprintf(raison, n, "« vie_privee » : trace_h de 0 à 8784, journal_j de 0 à 182 attendus");
		return -1;
	}
	mh_pub_vie_privee *v = tableau(b, 1, sizeof *v);
	if (v == nullptr)
		return -1;
	*v = (mh_pub_vie_privee){.organisation = texte(x, "organisation"), .contact = texte(x, "contact"), .dpo = texte(x, "dpo"),
				 .mentions_html = texte(x, "mentions_html"), .trace_h = (unsigned)th, .journal_j = (unsigned)jj};
	b->d.vie_privee = v;
	return 0;
}

/* Données propres à chaque page (complétées page par page). 0, ou -1 et la raison. */
static int lire_page(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	switch (b->q.page) {
	case MH_PUB_ETAT:
		return lire_etat(o, b, raison, n);
	case MH_PUB_COUVERTURE:
		return lire_couverture(o, b, raison, n);
	case MH_PUB_RECEPTEURS:
		return lire_recepteurs(o, b, raison, n);
	case MH_PUB_BILAN:
		return lire_bilan(o, b, raison, n);
	case MH_PUB_AIDE:
		return lire_aide(o, b, raison, n);
	case MH_PUB_VIE_PRIVEE:
		return lire_vie_privee(o, b, raison, n);
	case MH_PUB_ROVER: {
		/* /rover : « rover » {trace_h} (absent : durée non lue) */
		json_int_t h = json_integer_value(json_object_get(json_object_get(o, "rover"), "trace_h"));
		if (h < 0 || h > 8784) {
			snprintf(raison, n, "« rover » : trace_h de 0 à 8784 attendu");
			return -1;
		}
		b->d.rover_trace_h = (unsigned)h;
		return 0;
	}
	default:
		return 0;
	}
}

int mh_pub_banc_lire(json_t *o, mh_pub_banc *b, char *raison, size_t n)
{
	*b = (mh_pub_banc){0};
	static const struct {
		const char *nom;
		mh_pub_page p;
	} PAGES[] = {{"etat", MH_PUB_ETAT}, {"couverture", MH_PUB_COUVERTURE}, {"recepteurs", MH_PUB_RECEPTEURS}, {"bilan", MH_PUB_BILAN},
		    {"aide", MH_PUB_AIDE}, {"vie-privee", MH_PUB_VIE_PRIVEE}, {"rover", MH_PUB_ROVER}};
	const char *page = texte(o, "page");
	bool trouvee = false;
	for (size_t i = 0; page != nullptr && i < sizeof PAGES / sizeof PAGES[0]; i++)
		if (strcmp(page, PAGES[i].nom) == 0) {
			b->q.page = PAGES[i].p;
			trouvee = true;
		}
	if (!trouvee) {
		snprintf(raison, n, "« page » inconnue");
		return -1;
	}
	b->q.format = MH_PUB_HTML;
	b->q.annee = (int)json_integer_value(json_object_get(o, "annee"));
	mh_pub_reglages_defaut(&b->r);
	const char *k;
	json_t *x;
	json_object_foreach(json_object_get(o, "reglages"), k, x)
	{
		if (!json_is_string(x) || !mh_pub_reglage_poser(&b->r, k, json_string_value(x))) {
			snprintf(raison, n, "réglage « %s » refusé", k);
			return -1;
		}
	}
	b->d.nom_reseau = texte(o, "nom");
	b->d.exploitant = texte(o, "exploitant"); /* absent : « l'administrateur » */
	b->d.maintenant_unix = (int64_t)json_integer_value(json_object_get(o, "maintenant"));
	return lire_page(o, b, raison, n);
}

void mh_pub_banc_liberer(mh_pub_banc *b)
{
	for (size_t i = 0; i < b->nmem; i++)
		free(b->mem[i]);
	*b = (mh_pub_banc){0};
}
