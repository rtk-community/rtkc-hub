/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mesure de tenue des pages publiques (src/publiques.c), sans réseau : le cœur seul.
 *
 *   mesure_publiques [secondes simulées] [visites par seconde] [stations]
 *
 * 1. Régime demandé : des visites à cadence fixe sur une horloge simulée (1 000 par seconde par
 *    défaut, pendant 300 s), depuis 20 000 adresses, sur les cinq adresses de page et les deux
 *    langues. On compte les lectures de la « base » (la source) et le temps de calcul réel : s'il
 *    faut bien moins d'une seconde de calcul par seconde simulée, la cadence est tenue.
 * 2. Pire cas : chaque visite recalcule la page (cache vidé à chaque fois).
 *
 * Ce que la mesure ne dit pas : le coût du réseau, de TLS et de la lecture de la base, qui
 * dépendent du branchement (autre PR).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "publiques.h"

static mh_pub_station *stations;
static size_t n_stations;
static long lectures;
static char noms[1000][12];

static int source(void *ctx, const mh_pub_requete *q, mh_pub_donnees *d)
{
	(void)ctx;
	(void)q;
	static const mh_pub_service services[] = {
		{.nom_fr = "Caster NTRIP", .nom_en = "NTRIP caster", .etat = MH_PUB_S_OK, .corrections = true},
		{.nom_fr = "Site des comptes", .nom_en = "Accounts site", .etat = MH_PUB_S_OK}};
	static const mh_pub_recepteur recepteurs[] = {{"Marque-Essai", "Modèle A", MH_PUB_C_COMPATIBLE, "Essayé.", "Tested."}};
	static const mh_pub_bilan bilan = {.annee = 2026, .stations = {true, 500}};
	lectures++;
	d->nom_reseau = "Réseau d'essai";
	d->maintenant_unix = 1796515200;
	d->services = services;
	d->n_services = 2;
	d->stations = stations;
	d->n_stations = n_stations;
	d->recepteurs = recepteurs;
	d->n_recepteurs = 1;
	d->bilan = &bilan;
	return 0;
}

static double maintenant(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	long secondes = argc > 1 ? atol(argv[1]) : 300, cadence = argc > 2 ? atol(argv[2]) : 1000;
	n_stations = argc > 3 ? (size_t)atol(argv[3]) : 500;
	if (secondes < 1 || secondes > 86400 || cadence < 1 || cadence > 1000000 || n_stations < 1 || n_stations > 20000) {
		fprintf(stderr, "usage : mesure_publiques [secondes 1..86400] [visites/s 1..1000000] [stations 1..20000]\n");
		return 2;
	}
	stations = calloc(n_stations, sizeof *stations);
	mh_pub *p = mh_pub_creer();
	if (stations == nullptr || p == nullptr)
		return 1;
	for (size_t i = 0; i < 1000; i++)
		snprintf(noms[i], sizeof noms[i], "ESSAI%03zu", i);
	for (size_t i = 0; i < n_stations; i++)
		stations[i] = (mh_pub_station){.nom = noms[i % 1000], .accord_public = i % 4 != 0, .position_connue = true,
					       .lat = 42.0 + (double)(i % 900) / 100.0, .lon = -4.0 + (double)(i % 1200) / 100.0,
					       .en_ligne = i % 7 != 0};
	mh_pub_reglages r;
	mh_pub_reglages_defaut(&r);
	for (int i = 0; i < MH_PUB_NPAGES; i++)
		r.v[i] = 1;
	mh_pub_regler(p, &r); /* cache 60 s, 60 visites par minute et par adresse : valeurs par défaut */
	static const char *const chemins[] = {"/etat", "/couverture", "/couverture.geojson", "/recepteurs", "/bilan", "/aide"};
	const long nchemins = (long)(sizeof chemins / sizeof chemins[0]);
	static const char *const langues[] = {"fr-FR,fr;q=0.9", "en-US,en;q=0.8"};
	long total = secondes * cadence, n200 = 0, n429 = 0, autres = 0, du_cache = 0;
	size_t octets = 0;
	double t0 = maintenant();
	for (long i = 0; i < total; i++) {
		unsigned a = (unsigned)(i * 7919 % 20000);
		unsigned char ip[4] = {10, (unsigned char)(a >> 16), (unsigned char)(a >> 8), (unsigned char)a};
		const char *c = chemins[i % nchemins], *l = langues[i / nchemins % 2];
		mh_pub_reponse x;
		mh_pub_servir(p, c, strlen(c), nullptr, 0, l, strlen(l), ip, 4, i * 1000 / cadence, source, nullptr, &x);
		if (x.statut == 200) {
			n200++;
			octets += x.n;
			du_cache += x.du_cache;
		} else if (x.statut == 429) {
			n429++;
		} else {
			autres++;
		}
	}
	double dt = maintenant() - t0;
	printf("régime : %ld visites en %ld s simulées (%ld visites/s), %zu stations, 20000 adresses\n", total, secondes, cadence,
	       n_stations);
	printf("  réponses 200 : %ld (dont %ld du cache) ; 429 : %ld ; autres : %ld\n", n200, du_cache, n429, autres);
	printf("  lectures de la source : %ld ; octets servis : %zu\n", lectures, octets);
	printf("  temps de calcul réel : %.3f s, soit %.0f visites/s possibles sur un cœur (%.4f %% d'un cœur à %ld visites/s)\n", dt,
	       (double)total / dt, 100.0 * dt / (double)secondes, cadence);
	/* pire cas : aucune page gardée */
	r.v[MH_PUB_R_VISITES_MIN] = 6000;
	mh_pub_regler(p, &r);
	long pire = 20000;
	t0 = maintenant();
	for (long i = 0; i < pire; i++) {
		unsigned char ip[4] = {10, 1, (unsigned char)(i >> 8), (unsigned char)i};
		const char *c = chemins[i % nchemins];
		mh_pub_reponse x;
		mh_pub_vider_cache(p);
		mh_pub_servir(p, c, strlen(c), nullptr, 0, nullptr, 0, ip, 4, 1000000000 + i, source, nullptr, &x);
		if (x.statut != 200 || x.du_cache)
			autres++;
	}
	dt = maintenant() - t0;
	printf("pire cas (page recalculée à chaque visite) : %ld visites en %.3f s, soit %.0f visites/s\n", pire, dt, (double)pire / dt);
	mh_pub_liberer(p);
	free(stations);
	return autres == 0 ? 0 : 1;
}
