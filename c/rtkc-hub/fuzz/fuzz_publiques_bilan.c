/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : formes enregistrées du bilan annuel et du cumul mensuel
 * (src/publiques_bilan.c), lues depuis la table settings, donc écrites par le back-office, par le
 * hub ou par quiconque aurait accès à la base. Chaque entrée est donnée aux deux lecteurs.
 *
 * Propriétés du bilan : jamais de plantage ; un refus ne garde rien ; un bilan accepté se
 * réécrit, se relit à l'identique et se réécrit aux mêmes octets ; il respecte ses bornes ; la
 * page /bilan qu'il donne, dans les deux langues, est de l'UTF-8 valide.
 * Propriétés du cumul : un refus donne une raison et un cumul vide ; un cumul accepté a une
 * période non vide dans son mois, des nombres positifs, pas plus de « ok » que de cycles, et
 * fait l'aller-retour aux mêmes octets.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "publiques_bilan.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool memes_textes(const char *a, const char *b)
{
	return (a == nullptr && b == nullptr) || (a != nullptr && b != nullptr && strcmp(a, b) == 0);
}

static bool utf8_valide(const char *s, size_t n)
{
	const unsigned char *u = (const unsigned char *)s;
	size_t i = 0;
	while (i < n) {
		unsigned char c = u[i];
		size_t k = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
		if (k == 0 || i + k > n)
			return false;
		for (size_t m = 1; m < k; m++) {
			if ((u[i + m] & 0xC0) != 0x80)
				return false;
		}
		if ((c == 0xE0 && u[i + 1] < 0xA0) || (c == 0xED && u[i + 1] >= 0xA0) || (c == 0xF0 && u[i + 1] < 0x90) ||
		    (c == 0xF4 && u[i + 1] >= 0x90))
			return false;
		i += k;
	}
	return true;
}

static void cumul(const uint8_t *data, size_t size)
{
	mh_pub_cumul c, l;
	char err[128] = "";
	if (mh_pub_cumul_lire_json((const char *)data, size, &c, err, sizeof err) != 0) {
		static const mh_pub_cumul vide;
		if (err[0] == 0 || memcmp(&c, &vide, sizeof c) != 0)
			abort();
		return;
	}
	/* bornes du mois comptées ici, sans le code essayé : 1er janvier de l'année, puis les mois */
	static const int jours[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (c.annee < 1970 || c.annee > 9999 || c.mois < 1 || c.mois > 12)
		abort();
	int64_t z = 0;
	for (int y = 1970; y < c.annee; y++)
		z += 365 + ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0);
	bool biss = (c.annee % 4 == 0 && c.annee % 100 != 0) || c.annee % 400 == 0;
	for (int k = 1; k < c.mois; k++)
		z += jours[k - 1] + (k == 2 && biss);
	int64_t d = z * 86400, f = d + (int64_t)(jours[c.mois - 1] + (c.mois == 2 && biss)) * 86400;
	if (c.debut < d || c.fin > f || c.debut >= c.fin || c.volume_octets < 0 || c.sondes_ok < 0 ||
	    c.sondes_ok > c.sondes)
		abort();
	mh_buf j1, j2;
	mh_buf_init(&j1, 0);
	mh_buf_init(&j2, 0);
	if (mh_pub_cumul_ecrire_json(&c, &j1) != 0 || mh_pub_cumul_lire_json(j1.data, j1.len, &l, err, sizeof err) != 0 ||
	    memcmp(&c, &l, sizeof c) != 0 || mh_pub_cumul_ecrire_json(&l, &j2) != 0 || j1.len != j2.len ||
	    memcmp(j1.data, j2.data, j1.len) != 0)
		abort();
	mh_buf_free(&j1);
	mh_buf_free(&j2);
}

static void bilan(const uint8_t *data, size_t size)
{
	mh_pub_bilan_doc d;
	char err[128];
	if (mh_pub_bilan_lire_json((const char *)data, size, &d, err, sizeof err) != 0) {
		if (d.b.annee != 0 || d.textes[0] != nullptr || d.textes[1] != nullptr || d.textes[2] != nullptr ||
		    d.textes[3] != nullptr || err[0] == 0)
			abort();
		return;
	}
	const mh_pub_bilan *b = &d.b;
	if (b->annee < 2000 || b->annee > 9999 || (b->stations.connu && b->stations.v < 0) ||
	    (b->disponibilite_pct.connu && !(b->disponibilite_pct.v >= 0.0 && b->disponibilite_pct.v <= 100.0)) ||
	    (b->mesure_debut != 0 && b->mesure_debut >= b->mesure_fin))
		abort();
	mh_buf j1, j2;
	mh_buf_init(&j1, 0);
	mh_buf_init(&j2, 0);
	mh_pub_bilan_doc e;
	if (mh_pub_bilan_ecrire_json(b, &j1) != 0 || mh_pub_bilan_lire_json(j1.data, j1.len, &e, err, sizeof err) != 0)
		abort();
	const mh_pub_bilan *c = &e.b;
	if (c->annee != b->annee || c->stations.connu != b->stations.connu || c->stations.v != b->stations.v ||
	    c->comptes.connu != b->comptes.connu || c->comptes.v != b->comptes.v ||
	    c->volume_octets.connu != b->volume_octets.connu || c->volume_octets.v != b->volume_octets.v ||
	    c->disponibilite_pct.connu != b->disponibilite_pct.connu ||
	    (b->disponibilite_pct.connu && c->disponibilite_pct.v != b->disponibilite_pct.v) ||
	    c->mesure_debut != b->mesure_debut || c->mesure_fin != b->mesure_fin || c->releve_le != b->releve_le ||
	    !memes_textes(c->couts_fr, b->couts_fr) || !memes_textes(c->couts_en, b->couts_en) ||
	    !memes_textes(c->soutiens_fr, b->soutiens_fr) || !memes_textes(c->soutiens_en, b->soutiens_en))
		abort();
	if (mh_pub_bilan_ecrire_json(c, &j2) != 0 || j1.len != j2.len || memcmp(j1.data, j2.data, j1.len) != 0)
		abort();
	/* la page publiée à partir de ce bilan */
	mh_pub_reglages r;
	mh_pub_reglages_defaut(&r);
	mh_pub_donnees donnees = {.bilan = b, .maintenant_unix = b->releve_le};
	for (int l = 0; l < 2; l++) {
		mh_pub_requete q = {.page = MH_PUB_BILAN, .langue = (mh_pub_langue)l, .annee = b->annee};
		mh_buf page;
		mh_buf_init(&page, MH_PUB_PAGE_MAX);
		if (mh_pub_rendre(&q, &r, &donnees, &page) != 0 || !utf8_valide(page.data, page.len))
			abort();
		mh_buf_free(&page);
	}
	mh_pub_bilan_doc_free(&e);
	mh_pub_bilan_doc_free(&d);
	mh_buf_free(&j1);
	mh_buf_free(&j2);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	bilan(data, size);
	cumul(data, size);
	return 0;
}
