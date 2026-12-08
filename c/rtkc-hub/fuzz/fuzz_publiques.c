/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : pages publiques (src/publiques.c). Tout ce qui vient du visiteur (chemin,
 * chaîne de requête, Accept-Language, adresse) et tout texte écrit par un administrateur ou un
 * propriétaire de station (noms, remarques, champs libres du bilan) est quelconque.
 *
 * Entrée : octet des interrupteurs (bits 0 à 3) ; octet de l'arrondi ; chemin, requête et langues
 * précédés chacun de leur longueur (un octet) ; longueur puis octets de l'adresse ; 8 octets
 * d'horloge ; le reste est découpé en textes aux octets nuls.
 *
 * Propriétés : jamais de plantage ; page éteinte : 404 ; statut parmi 200, 404, 429, 503 ; page
 * servie en UTF-8 valide ; changer le nom et la position d'une station sans accord ne change pas
 * un octet de la page ; le GeoJSON est du JSON
 * valide ; les textes ne changent pas le balisage (autant de « < », « > » et « " » que la même
 * page écrite avec des « x » à la place des textes) ; des paramètres inconnus ne changent pas la
 * demande ; la seconde visite identique sort du cache, identique.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "publiques.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define NTEXTES 24
#define TEXTE_FUZZ_MAX 1500 /* sous les plafonds de publiques.c : aucun texte n'est coupé */
#define SECRET "SANS-ACCORD-7f3a"

typedef struct {
	char *t[NTEXTES]; /* textes du fuzz */
	char *x[NTEXTES]; /* les mêmes, chaque octet remplacé par « x » (blancs gardés : un texte vide reste vide) */
	bool neutre, autre_secret;
	uint8_t drapeaux;
	mh_pub_station stations[4];
	mh_pub_service services[2];
	mh_pub_recepteur recepteurs[2];
	mh_pub_histo histo[1];
	mh_pub_bilan bilan;
} jeu;

static void remplir(jeu *j, mh_pub_donnees *d)
{
	char **t = j->neutre ? j->x : j->t;
	uint8_t f = j->drapeaux;
	j->stations[0] = (mh_pub_station){.nom = t[0], .accord_public = true, .position_connue = (f & 1) != 0, .lat = 45.123456,
					  .lon = 5.654321, .en_ligne = (f & 2) != 0};
	/* la station sans accord, sous deux visages : la page doit être la même, à l'octet près */
	j->stations[1] = j->autre_secret
				 ? (mh_pub_station){.nom = t[20], .accord_public = false, .position_connue = (f & 2) != 0,
						    .lat = -12.345678, .lon = 99.876543, .en_ligne = true}
				 : (mh_pub_station){.nom = SECRET, .accord_public = false, .position_connue = true,
						    .lat = 47.987654, .lon = -1.234567, .en_ligne = true};
	j->stations[2] = (mh_pub_station){.nom = t[1], .accord_public = true, .position_connue = true,
					  .lat = (double)(int8_t)f, .lon = (double)f * 1.5 - 180.0};
	j->stations[3] = (mh_pub_station){.nom = t[2], .accord_public = (f & 4) != 0, .position_connue = true, .lat = 1e300,
					  .lon = -1e300};
	j->services[0] = (mh_pub_service){t[3], t[4], (mh_pub_etat_service)(f & 3)};
	j->services[1] = (mh_pub_service){t[5], nullptr, (mh_pub_etat_service)f};
	j->recepteurs[0] = (mh_pub_recepteur){t[6], t[7], (mh_pub_compat)(f % 3), t[8], t[9]};
	j->recepteurs[1] = (mh_pub_recepteur){t[10], t[11], (mh_pub_compat)f, nullptr, t[12]};
	j->histo[0] = (mh_pub_histo){(int64_t)f * 86400 * 365, t[13], t[14]};
	j->bilan = (mh_pub_bilan){.annee = 2000 + f, .stations = {(f & 8) != 0, f}, .comptes = {(f & 16) != 0, -(int64_t)f},
				  .volume_octets = {true, (int64_t)f << 40}, .disponibilite_pct = {(f & 32) != 0, (double)f / 2.0},
				  .couts_fr = t[15], .couts_en = t[16], .soutiens_fr = t[17], .soutiens_en = t[18]};
	*d = (mh_pub_donnees){.nom_reseau = t[19], .maintenant_unix = (int64_t)f << 24, .services = j->services, .n_services = 2,
			      .stations = j->stations, .n_stations = 4, .recepteurs = j->recepteurs, .n_recepteurs = 2,
			      .histo = j->histo, .n_histo = 1, .bilan = (f & 64) != 0 ? nullptr : &j->bilan};
}

static int source(void *ctx, const mh_pub_requete *q, mh_pub_donnees *d)
{
	(void)q;
	jeu *j = ctx;
	if ((j->drapeaux & 0x80) != 0 && (j->drapeaux & 0x60) == 0x60)
		return (j->drapeaux & 1) != 0 ? 1 : -1;
	remplir(j, d);
	return 0;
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

static void compter(const char *s, size_t n, size_t c[3])
{
	c[0] = c[1] = c[2] = 0;
	for (size_t i = 0; i < n; i++) {
		c[0] += s[i] == '<';
		c[1] += s[i] == '>';
		c[2] += s[i] == '"';
	}
}

/* Morceau précédé de sa longueur (un octet), borné par ce qui reste. */
static const char *morceau(const uint8_t **p, size_t *reste, size_t *n)
{
	if (*reste == 0) {
		*n = 0;
		return nullptr;
	}
	size_t k = **p;
	(*p)++;
	(*reste)--;
	if (k > *reste)
		k = *reste;
	const char *m = (const char *)*p;
	*p += k;
	*reste -= k;
	*n = k;
	return m;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 2)
		return 0;
	uint8_t inter = data[0], arr = data[1];
	const uint8_t *p = data + 2;
	size_t reste = size - 2, nc, nr, nl, nip;
	const char *chemin = morceau(&p, &reste, &nc), *requete = morceau(&p, &reste, &nr);
	const char *langues = morceau(&p, &reste, &nl);
	const unsigned char *ip = (const unsigned char *)morceau(&p, &reste, &nip);
	int64_t ms = 0;
	if (reste >= 8) {
		memcpy(&ms, p, 8);
		p += 8;
		reste -= 8;
	}
	jeu j;
	memset(&j, 0, sizeof j);
	j.drapeaux = arr;
	for (int i = 0; i < NTEXTES; i++) {
		size_t n = 0;
		while (n < reste && n < TEXTE_FUZZ_MAX && p[n] != 0)
			n++;
		j.t[i] = malloc(n + 1);
		j.x[i] = malloc(n + 1);
		if (j.t[i] == nullptr || j.x[i] == nullptr)
			abort();
		memcpy(j.t[i], p, n);
		j.t[i][n] = 0;
		for (size_t k = 0; k < n; k++)
			j.x[i][k] = p[k] == '\n' || p[k] == ' ' || p[k] == '\t' || p[k] == '\r' ? (char)p[k] : 'x';
		j.x[i][n] = 0;
		p += n;
		reste -= n;
		if (reste > 0) {
			p++;
			reste--;
		}
	}

	mh_pub_reglages r;
	mh_pub_reglages_defaut(&r);
	for (int i = 0; i < MH_PUB_NPAGES; i++)
		r.v[i] = (inter >> i) & 1;
	r.v[MH_PUB_R_ARRONDI_M] = (unsigned)arr * 300; /* hors bornes compris */
	r.v[MH_PUB_R_VISITES_MIN] = (inter & 0x10) != 0 ? 1 : 6000;

	/* 1. La demande : des paramètres inconnus ne la changent pas. */
	mh_pub_requete q, q2;
	bool route = mh_pub_route(chemin, nc, requete, nr, langues, nl, &q);
	if (route) {
		char *plus = malloc(nr + 8);
		if (plus == nullptr)
			abort();
		if (nr != 0)
			memcpy(plus, requete, nr);
		memcpy(plus + nr, "&zzz=1", 6);
		/* seulement si la requête entière est lue (2 048 octets : toujours vrai ici) */
		if (!mh_pub_route(chemin, nc, plus, nr + 6, langues, nl, &q2) || q2.page != q.page || q2.format != q.format ||
		    q2.langue != q.langue || q2.annee != q.annee)
			abort();
		free(plus);
		if ((unsigned)q.page >= MH_PUB_NPAGES || (q.langue != MH_PUB_FR && q.langue != MH_PUB_EN) ||
		    (q.annee != 0 && (q.annee < 2000 || q.annee > 9999 || q.page != MH_PUB_BILAN)))
			abort();
	}

	/* 2. Le service complet. */
	mh_pub *pub = mh_pub_creer();
	if (pub == nullptr)
		abort();
	mh_pub_regler(pub, &r);
	mh_pub_reponse a, b;
	mh_pub_servir(pub, chemin, nc, requete, nr, langues, nl, ip, nip, ms, source, &j, &a);
	if (a.statut != 200 && a.statut != 404 && a.statut != 429 && a.statut != 503)
		abort();
	if (!route || r.v[q.page] == 0) {
		if (a.statut != 404 || a.corps != nullptr)
			abort();
	}
	if (a.statut == 200) {
		if (!utf8_valide(a.corps, a.n) || a.corps[a.n] != 0)
			abort();
		if (q.format == MH_PUB_GEOJSON) {
			json_error_t err;
			json_t *js = json_loadb(a.corps, a.n, JSON_REJECT_DUPLICATES, &err);
			if (js == nullptr || !json_is_array(json_object_get(js, "features")))
				abort();
			json_decref(js);
		}
		char *copie = malloc(a.n + 1);
		if (copie == nullptr)
			abort();
		memcpy(copie, a.corps, a.n + 1);
		size_t n = a.n;
		mh_pub_servir(pub, chemin, nc, requete, nr, langues, nl, ip, nip, ms, source, &j, &b);
		if (b.statut == 200) {
			if (!b.du_cache || b.n != n || memcmp(b.corps, copie, n) != 0)
				abort();
		} else if (b.statut != 429 || r.v[MH_PUB_R_VISITES_MIN] != 1) {
			abort();
		}
		free(copie);
	}
	mh_pub_liberer(pub);

	/* 3. Rien d'une station sans accord ne sort : changer son nom et sa position ne change pas
	 * un octet de la page (seul son état « en ligne », compté dans les totaux, est gardé). */
	if (route) {
		mh_buf un, deux;
		mh_buf_init(&un, MH_PUB_PAGE_MAX);
		mh_buf_init(&deux, MH_PUB_PAGE_MAX);
		mh_pub_donnees d;
		j.neutre = false;
		j.autre_secret = false;
		remplir(&j, &d);
		int r1 = mh_pub_rendre(&q, &r, &d, &un);
		j.autre_secret = true;
		remplir(&j, &d);
		int r2 = mh_pub_rendre(&q, &r, &d, &deux);
		j.autre_secret = false;
		if (r1 != 0 || r2 != 0 || un.len != deux.len || memcmp(un.data, deux.data, un.len) != 0)
			abort();
		mh_buf_free(&un);
		mh_buf_free(&deux);
	}

	/* 4. Le balisage ne dépend pas des textes. */
	if (route && q.format == MH_PUB_HTML) {
		mh_buf vrai, neutre;
		mh_buf_init(&vrai, MH_PUB_PAGE_MAX);
		mh_buf_init(&neutre, MH_PUB_PAGE_MAX);
		mh_pub_donnees d;
		j.neutre = false;
		remplir(&j, &d);
		int rv = mh_pub_rendre(&q, &r, &d, &vrai);
		j.neutre = true;
		remplir(&j, &d);
		int rn = mh_pub_rendre(&q, &r, &d, &neutre);
		if (rv != 0 || rn != 0)
			abort();
		size_t cv[3], cn[3];
		compter(vrai.data, vrai.len, cv);
		compter(neutre.data, neutre.len, cn);
		if (cv[0] != cn[0] || cv[1] != cn[1] || cv[2] != cn[2])
			abort();
		mh_buf_free(&vrai);
		mh_buf_free(&neutre);
	}
	for (int i = 0; i < NTEXTES; i++) {
		free(j.t[i]);
		free(j.x[i]);
	}
	return 0;
}
