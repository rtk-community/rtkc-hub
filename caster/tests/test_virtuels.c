// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de l'écriture de l'état des points de montage virtuels (src/admin/virtuels.c, contrat
// admin-api.md § 6.2) : document exact, échappement des noms venus du réseau, arrondi de la
// distance, heure, valeurs nulles, bornes (10 000 rovers, 1 000 points, 10 000 bases, taille du
// corps), JSON relu par jansson, coût pour 10 000 rovers : écriture seule, puis page entière
// (relevé dans l'état du service, src/ntrip/virtuels.c, et écriture).

#define _POSIX_C_SOURCE 200809L

#include <event2/buffer.h>
#include <event2/event.h>
#include <jansson.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "admin/virtuels.h"
#include "harnais.h"
#include "ntrip/interne.h"

// Écrit `e`, vérifie que c'est un JSON lisible fini par « \n », rend le texte (à libérer).
[[nodiscard]] static char *ecrire(const struct virtuels_etat *e, size_t *n)
{
	char *corps = nullptr;
	*n = 0;
	VERIFIE(virtuels_ecrire(e, &corps, n));
	if (corps == nullptr) {
		return nullptr;
	}
	VERIFIE(*n > 0 && corps[*n - 1] == '\n' && strlen(corps) == *n);
	json_error_t err;
	json_t *j = json_loadb(corps, *n, 0, &err);
	VERIFIE(j != nullptr);
	json_decref(j);
	for (size_t k = 0; k < *n; k++) {
		if ((unsigned char)corps[k] > 0x7e || ((unsigned char)corps[k] < 0x20 && corps[k] != '\n')) {
			ECHEC("sortie hors de l'ASCII imprimable");
			break;
		}
	}
	return corps;
}

static void essai_vide(void)
{
	struct virtuels_etat e = {0};
	size_t n;
	char *c = ecrire(&e, &n);
	VERIFIE_CHAINES(c, "{\"mountpoints\":[],\"mountpoints_total\":0,\"rovers\":[],\"rovers_total\":0,"
			   "\"bases\":[],\"bases_total\":0,\"truncated\":false}\n");
	free(c);
}

static void essai_complet(void)
{
	uint16_t pass[] = {1005, 1006};
	uint16_t conv[] = {1077, 1087};
	struct cfg_convert cv = {.types = {conv, 2}, .conversion = CONVERSION_MSM7_4};
	struct cfg_rtcm_filter f = {.apply = (char *)"NEAR4", .pass = {pass, 2}, .convert = &cv, .nb_convert = 1};
	struct virtuels_montage m[] = {
		{.nom = "NEAR", .genre = VIRTUELS_NEAR, .dans_table = true, .rovers = 2, .rovers_filtre_ancien = 1},
		{.nom = "NEAR4", .genre = VIRTUELS_NEAR, .dans_table = true, .filtre = &f, .rovers = 0},
		{.nom = "VBS", .genre = VIRTUELS_VBS, .dans_table = false, .rovers = 1},
	};
	struct virtuels_rover r[] = {
		{.id = 3, .montage = "NEAR", .service = VIRTUELS_BASE, .base = "B\"1", .distance_m = 1349.9,
		 .choix_unix_ms = 1795809826113, .bascules = 2, .raison = "base_plus_proche", .compte = "\xc3\xa9t\\e"},
		{.id = 4, .montage = "VBS", .service = VIRTUELS_PAR_VBS, .base = "ignorée", .distance_m = 5.0,
		 .choix_unix_ms = 1, .bascules = 1, .raison = "vbs"},
		{.id = 5, .montage = "NEAR", .service = VIRTUELS_AUCUNE, .distance_m = -1.0},
		{.id = 6, .montage = "NEAR", .service = VIRTUELS_BASE, .base = "X", .distance_m = -1.0},
	};
	struct virtuels_base b[] = {
		{.nom = "B\"1", .exclusion = VIRTUELS_CANDIDATE, .rovers = 3, .rovers_virtuels = 2},
		{.nom = "S\n", .exclusion = VIRTUELS_SSR},
	};
	struct virtuels_etat e = {m, 3, 3, r, 4, 4, b, 2, 2};
	size_t n;
	char *c = ecrire(&e, &n);
	VERIFIE_CHAINES(
		c,
		"{\"mountpoints\":["
		"{\"name\":\"NEAR\",\"type\":\"near\",\"in_sourcetable\":true,\"rtcm_filter\":null,\"rovers\":2,"
		"\"rovers_previous_filter\":1},"
		"{\"name\":\"NEAR4\",\"type\":\"near\",\"in_sourcetable\":true,\"rtcm_filter\":{\"pass\":[1005,1006],"
		"\"convert\":[{\"types\":[1077,1087],\"conversion\":\"msm7_4\"}]},\"rovers\":0,"
		"\"rovers_previous_filter\":0},"
		"{\"name\":\"VBS\",\"type\":\"vbs\",\"in_sourcetable\":false,\"rtcm_filter\":null,\"rovers\":1,"
		"\"rovers_previous_filter\":0}],"
		"\"mountpoints_total\":3,\"rovers\":["
		"{\"id\":3,\"mountpoint\":\"NEAR\",\"served_by\":\"base\",\"base\":\"B\\u00221\",\"distance_km\":1.3,"
		"\"choice_time\":\"2026-11-27T20:03:46.113Z\",\"switches\":2,\"last_reason\":\"base_plus_proche\","
		"\"user\":\"\\u00c3\\u00a9t\\u005ce\"},"
		"{\"id\":4,\"mountpoint\":\"VBS\",\"served_by\":\"vbs\",\"base\":null,\"distance_km\":null,"
		"\"choice_time\":\"1970-01-01T00:00:00.001Z\",\"switches\":1,\"last_reason\":\"vbs\",\"user\":null},"
		"{\"id\":5,\"mountpoint\":\"NEAR\",\"served_by\":\"none\",\"base\":null,\"distance_km\":null,"
		"\"choice_time\":null,\"switches\":0,\"last_reason\":null,\"user\":null},"
		"{\"id\":6,\"mountpoint\":\"NEAR\",\"served_by\":\"base\",\"base\":\"X\",\"distance_km\":null,"
		"\"choice_time\":null,\"switches\":0,\"last_reason\":null,\"user\":null}],"
		"\"rovers_total\":4,\"bases\":["
		"{\"mountpoint\":\"B\\u00221\",\"near_candidate\":true,\"exclusion\":null,\"rovers\":3,\"virtual_rovers\":2},"
		"{\"mountpoint\":\"S\\u000a\",\"near_candidate\":false,\"exclusion\":\"ssr\",\"rovers\":0,"
		"\"virtual_rovers\":0}],\"bases_total\":2,\"truncated\":false}\n");
	free(c);
}

// Le nom relu par un lecteur JSON redonne les octets d'origine (lecture Latin-1 de \u00XX).
static void essai_echappement(void)
{
	char nom[256];
	for (size_t k = 0; k < 255; k++) {
		nom[k] = (char)(k + 1);
	}
	nom[255] = '\0';
	struct virtuels_base b = {.nom = nom, .exclusion = VIRTUELS_HORS_TABLE};
	struct virtuels_etat e = {.bases = &b, .nb_bases = 1, .total_bases = 1};
	size_t n;
	char *c = ecrire(&e, &n);
	json_t *j = json_loadb(c, n, 0, nullptr);
	json_t *v = json_object_get(json_array_get(json_object_get(j, "bases"), 0), "mountpoint");
	const char *lu = json_string_value(v);
	VERIFIE(lu != nullptr);
	// jansson rend de l'UTF-8 : chaque octet ≥ 0x80 devient deux octets (point U+0080 à U+00FF).
	size_t k = 0;
	bool egal = lu != nullptr;
	for (const unsigned char *o = (const unsigned char *)nom; egal && *o != '\0'; o++) {
		unsigned int point = (unsigned char)lu[k];
		if (point >= 0x80) {
			point = (((unsigned int)(unsigned char)lu[k] & 0x1f) << 6) | ((unsigned char)lu[k + 1] & 0x3f);
			k++;
		}
		k++;
		egal = point == *o;
	}
	VERIFIE(egal && lu[k] == '\0');
	VERIFIE_CHAINES(json_string_value(json_object_get(json_array_get(json_object_get(j, "bases"), 0), "exclusion")),
			"not_in_sourcetable");
	json_decref(j);
	free(c);
}

static void essai_distance(void)
{
	static const struct {
		double m;
		const char *texte;
	} cas[] = {
		{0.0, "0.0"}, {49.9, "0.0"}, {50.1, "0.1"}, {1349.9, "1.3"}, {26700.0, "26.7"}, {392149.0, "392.1"},
		{20040000.0, "20040.0"},
	};
	for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
		struct virtuels_rover r = {.id = 1, .montage = "NEAR", .service = VIRTUELS_BASE, .base = "B",
					   .distance_m = cas[k].m};
		struct virtuels_etat e = {.rovers = &r, .nb_rovers = 1, .total_rovers = 1};
		size_t n;
		char *c = ecrire(&e, &n);
		char attendu[64];
		(void)snprintf(attendu, sizeof attendu, "\"distance_km\":%s,", cas[k].texte);
		VERIFIE(c != nullptr && strstr(c, attendu) != nullptr);
		free(c);
	}
	// Valeurs impossibles : null.
	const double fausses[] = {-1.0, 1e300, (double)NAN};
	for (size_t k = 0; k < 3; k++) {
		struct virtuels_rover r = {.id = 1, .montage = "NEAR", .service = VIRTUELS_BASE, .base = "B",
					   .distance_m = fausses[k]};
		struct virtuels_etat e = {.rovers = &r, .nb_rovers = 1, .total_rovers = 1};
		size_t n;
		char *c = ecrire(&e, &n);
		VERIFIE(c != nullptr && strstr(c, "\"distance_km\":null,") != nullptr);
		free(c);
	}
}

static void essai_heure(void)
{
	char h[VIRTUELS_HEURE_TAILLE];
	VERIFIE(virtuels_heure(0, h));
	VERIFIE_CHAINES(h, "1970-01-01T00:00:00.000Z");
	VERIFIE(virtuels_heure(1795809826113, h));
	VERIFIE_CHAINES(h, "2026-11-27T20:03:46.113Z");
	VERIFIE(virtuels_heure(253402300799999, h));
	VERIFIE_CHAINES(h, "9999-12-31T23:59:59.999Z");
	VERIFIE(!virtuels_heure(253402300800000, h));
	VERIFIE(!virtuels_heure(-1, h));
	VERIFIE(virtuels_nom_exclusion(VIRTUELS_CANDIDATE) == nullptr);
	VERIFIE_CHAINES(virtuels_nom_exclusion(VIRTUELS_NO_NEAR), "no_near");
	VERIFIE_CHAINES(virtuels_nom_exclusion(VIRTUELS_PPP_RTK), "ppp_rtk");
	VERIFIE_CHAINES(virtuels_nom_exclusion(VIRTUELS_SANS_POSITION), "no_position");
	VERIFIE_CHAINES(virtuels_nom_exclusion(VIRTUELS_LIGNE_VIRTUELLE), "virtual_line");
}

[[nodiscard]] static size_t compter(const char *c, const char *motif)
{
	size_t n = 0;
	for (const char *p = strstr(c, motif); p != nullptr; p = strstr(p + 1, motif)) {
		n++;
	}
	return n;
}

// Bornes en nombre : au-delà, comptés dans *_total mais pas listés, truncated vaut true.
static void essai_bornes(void)
{
	size_t nr = VIRTUELS_ROVERS_MAX + 1;
	struct virtuels_rover *r = calloc(nr, sizeof *r);
	struct virtuels_base *b = calloc(VIRTUELS_BASES_MAX + 1, sizeof *b);
	struct virtuels_montage *m = calloc(VIRTUELS_MONTAGES_MAX + 1, sizeof *m);
	VERIFIE(r != nullptr && b != nullptr && m != nullptr);
	if (r == nullptr || b == nullptr || m == nullptr) {
		free(r);
		free(b);
		free(m);
		return;
	}
	for (size_t k = 0; k < nr; k++) {
		r[k] = (struct virtuels_rover){.id = k, .montage = "NEAR", .distance_m = -1};
	}
	for (size_t k = 0; k <= VIRTUELS_BASES_MAX; k++) {
		b[k] = (struct virtuels_base){.nom = "B"};
	}
	for (size_t k = 0; k <= VIRTUELS_MONTAGES_MAX; k++) {
		m[k] = (struct virtuels_montage){.nom = "M"};
	}
	// Juste à la borne : rien de coupé.
	struct virtuels_etat e = {m, VIRTUELS_MONTAGES_MAX, VIRTUELS_MONTAGES_MAX, r, VIRTUELS_ROVERS_MAX,
				  VIRTUELS_ROVERS_MAX, b, VIRTUELS_BASES_MAX, VIRTUELS_BASES_MAX};
	size_t n;
	char *c = ecrire(&e, &n);
	VERIFIE(c != nullptr && compter(c, "\"served_by\"") == VIRTUELS_ROVERS_MAX &&
		compter(c, "\"near_candidate\"") == VIRTUELS_BASES_MAX &&
		compter(c, "\"in_sourcetable\"") == VIRTUELS_MONTAGES_MAX && strstr(c, "\"truncated\":false}") != nullptr);
	free(c);
	// Un de plus dans chaque liste.
	e = (struct virtuels_etat){m, VIRTUELS_MONTAGES_MAX + 1, VIRTUELS_MONTAGES_MAX + 1, r, nr, nr, b,
				   VIRTUELS_BASES_MAX + 1, VIRTUELS_BASES_MAX + 1};
	c = ecrire(&e, &n);
	VERIFIE(c != nullptr && compter(c, "\"served_by\"") == VIRTUELS_ROVERS_MAX &&
		compter(c, "\"near_candidate\"") == VIRTUELS_BASES_MAX &&
		compter(c, "\"in_sourcetable\"") == VIRTUELS_MONTAGES_MAX && strstr(c, "\"rovers_total\":10001,") != nullptr &&
		strstr(c, "\"bases_total\":10001,") != nullptr && strstr(c, "\"mountpoints_total\":1001,") != nullptr &&
		strstr(c, "\"truncated\":true}") != nullptr);
	free(c);
	// Un seul rover de trop : truncated aussi.
	e = (struct virtuels_etat){.rovers = r, .nb_rovers = nr, .total_rovers = nr};
	c = ecrire(&e, &n);
	VERIFIE(c != nullptr && strstr(c, "\"truncated\":true}") != nullptr);
	free(c);
	free(r);
	free(b);
	free(m);
}

// Borne en taille : 10 000 rovers aux noms de 8 Kio à échapper (48 Kio chacun) dépasseraient
// 470 Mio ; le corps reste sous VIRTUELS_CORPS_MAX, lisible, avec truncated.
static void essai_taille(void)
{
	enum { NOM = 8192 };
	char *nom = malloc(NOM + 1);
	struct virtuels_rover *r = calloc(VIRTUELS_ROVERS_MAX, sizeof *r);
	VERIFIE(nom != nullptr && r != nullptr);
	if (nom == nullptr || r == nullptr) {
		free(nom);
		free(r);
		return;
	}
	memset(nom, '"', NOM);
	nom[NOM] = '\0';
	for (size_t k = 0; k < VIRTUELS_ROVERS_MAX; k++) {
		r[k] = (struct virtuels_rover){.id = k, .montage = nom, .service = VIRTUELS_BASE, .base = nom, .compte = nom};
	}
	struct virtuels_base b = {.nom = "APRES"};
	struct virtuels_etat e = {.rovers = r, .nb_rovers = VIRTUELS_ROVERS_MAX, .total_rovers = VIRTUELS_ROVERS_MAX,
				  .bases = &b, .nb_bases = 1, .total_bases = 1};
	size_t n;
	char *c = ecrire(&e, &n);
	VERIFIE(c != nullptr && n <= VIRTUELS_CORPS_MAX && strstr(c, "\"truncated\":true}") != nullptr &&
		strstr(c, "\"rovers_total\":10000,") != nullptr && strstr(c, "\"bases_total\":1,") != nullptr);
	VERIFIE(c != nullptr && compter(c, "\"served_by\"") > 10 && compter(c, "\"served_by\"") < VIRTUELS_ROVERS_MAX);
	// Pas de surallocation (relecture du 03/12/2026) : la capacité doublée en écrivant (jusqu'à
	// 16 Mio pour ce corps de près de 8 Mio) est ramenée à la taille (à une page près).
	if (c != nullptr) {
		size_t cap = malloc_usable_size(c);
		printf("  corps de %zu octets, capacité %zu octets\n", n, cap);
		VERIFIE(cap > n && cap <= n + 4096 + 64);
	}
	free(c);
	free(r);
	free(nom);
}

// Octets demandés par libevent (event_set_mem_functions, posé au début de main).
static size_t octets_libevent;

[[nodiscard]] static void *compter_malloc(size_t n)
{
	octets_libevent += n;
	return malloc(n);
}

[[nodiscard]] static void *compter_realloc(void *p, size_t n)
{
	octets_libevent += n;
	return realloc(p, n);
}

// Envoi d'une page (src/ntrip/admin.c, admin_confier) : le corps est confié à la sortie sans
// copie (relecture du 03/12/2026 : evbuffer_add le copiait, la réponse occupait deux fois sa
// taille le temps de l'envoi), puis libéré par la sortie (ASan, valgrind : aucune fuite).
static void essai_envoi(void)
{
	enum { N = VIRTUELS_CORPS_MAX };
	struct evbuffer *sortie = evbuffer_new();
	char *corps = malloc(N);
	VERIFIE(sortie != nullptr && corps != nullptr);
	if (sortie == nullptr || corps == nullptr) {
		evbuffer_free(sortie);
		free(corps);
		return;
	}
	for (size_t k = 0; k < N; k++) {
		corps[k] = (char)('a' + k % 26);
	}
	size_t avant = octets_libevent;
	VERIFIE(admin_confier(sortie, corps, N));
	size_t pris = octets_libevent - avant;
	printf("  envoi d'un corps de %d octets : %zu octets alloués par libevent\n", N, pris);
	VERIFIE(pris < 4096);
	VERIFIE_ENTIERS(evbuffer_get_length(sortie), N);
	// Le client lit une partie, la connexion se ferme avant la fin : le corps est libéré.
	const unsigned char *debut = evbuffer_pullup(sortie, 26);
	VERIFIE(debut != nullptr && memcmp(debut, "abcdefghijklmnopqrstuvwxyz", 26) == 0);
	VERIFIE(evbuffer_drain(sortie, 26) == 0 && evbuffer_get_length(sortie) == N - 26);
	evbuffer_free(sortie);
	// Lu jusqu'au bout : libéré aussi.
	sortie = evbuffer_new();
	char *petit = strdup("ok\n");
	VERIFIE(sortie != nullptr && petit != nullptr);
	if (sortie != nullptr && petit != nullptr) {
		VERIFIE(admin_confier(sortie, petit, 3));
		VERIFIE(evbuffer_drain(sortie, 3) == 0 && evbuffer_get_length(sortie) == 0);
		// Corps vide : rien d'ajouté, libéré aussitôt.
		VERIFIE(admin_confier(sortie, malloc(1), 0) && evbuffer_get_length(sortie) == 0);
	} else {
		free(petit);
	}
	evbuffer_free(sortie);
}

// Coût de l'écriture pour 10 000 rovers, 1 000 bases (affiché ; borne large pour la CI).
static void essai_cout(void)
{
	struct virtuels_rover *r = calloc(VIRTUELS_ROVERS_MAX, sizeof *r);
	struct virtuels_base *b = calloc(1000, sizeof *b);
	VERIFIE(r != nullptr && b != nullptr);
	if (r == nullptr || b == nullptr) {
		free(r);
		free(b);
		return;
	}
	for (size_t k = 0; k < VIRTUELS_ROVERS_MAX; k++) {
		r[k] = (struct virtuels_rover){.id = k + 1, .montage = "NEAR", .service = VIRTUELS_BASE, .base = "BASE_0042",
					       .distance_m = 12345.6, .choix_unix_ms = 1795809826113, .bascules = 3,
					       .raison = "base_plus_proche", .compte = "compte-essai"};
	}
	for (size_t k = 0; k < 1000; k++) {
		b[k] = (struct virtuels_base){.nom = "BASE_0042", .rovers = 10, .rovers_virtuels = 10};
	}
	struct virtuels_etat e = {.rovers = r, .nb_rovers = VIRTUELS_ROVERS_MAX, .total_rovers = VIRTUELS_ROVERS_MAX,
				  .bases = b, .nb_bases = 1000, .total_bases = 1000};
	struct timespec t0;
	struct timespec t1;
	(void)clock_gettime(CLOCK_MONOTONIC, &t0);
	char *c = nullptr;
	size_t n = 0;
	bool ok = virtuels_ecrire(&e, &c, &n);
	(void)clock_gettime(CLOCK_MONOTONIC, &t1);
	double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
	printf("  coût : %.2f ms pour 10 000 rovers et 1 000 bases (%zu octets)\n", ms, n);
	VERIFIE(ok && ms < 2000.0);
	free(c);
	free(r);
	free(b);
}

[[nodiscard]] static double ms_depuis(const struct timespec *t0)
{
	struct timespec t1;
	(void)clock_gettime(CLOCK_MONOTONIC, &t1);
	return (double)(t1.tv_sec - t0->tv_sec) * 1e3 + (double)(t1.tv_nsec - t0->tv_nsec) / 1e6;
}

// Coût de la page entière (virtuels_page : relevé dans l'état du service puis écriture) pour
// 10 000 rovers virtuels sur 1 000 bases candidates (sourcetable de 1 000 lignes : la distance
// de chaque rover est calculée) ; meilleur de 5, affiché ; borne large pour la CI.
static void essai_cout_page(void)
{
	enum { ROVERS = VIRTUELS_ROVERS_MAX, BASES = 1000, CASES = 1024, LIGNE = 160 };
	struct service *s = calloc(1, sizeof *s);
	struct connexion *c = calloc(ROVERS, sizeof *c);
	struct base_vivante *b = calloc(BASES, sizeof *b);
	struct base_vivante **cases = calloc(CASES, sizeof *cases);
	char *table = calloc(BASES + 1, LIGNE);
	char montage[] = "NEAR";
	VERIFIE(s != nullptr && c != nullptr && b != nullptr && cases != nullptr && table != nullptr);
	if (s == nullptr || c == nullptr || b == nullptr || cases == nullptr || table == nullptr) {
		free(s);
		free(c);
		free(b);
		free(cases);
		free(table);
		return;
	}
	size_t lt = 0;
	lt += (size_t)snprintf(table + lt, LIGNE, "STR;NEAR;NEAR;RTCM3;1005;2;GPS;NONE;FRA;46.000;2.000;1;1;V;none;N;N;;\r\n");
	for (size_t k = 0; k < BASES; k++) {
		size_t rang = k / 50; // grille de 50 x 20 bases, pas de 0,1°
		size_t colonne = k % 50;
		lt += (size_t)snprintf(table + lt, LIGNE, "STR;B%04zu;B;RTCM3;1005;2;GPS;NONE;FRA;%.3f;%.3f;0;0;B;none;N;N;;\r\n",
				       k, 43.0 + (double)colonne * 0.1, 1.0 + (double)rang * 0.1);
	}
	struct erreur err;
	VERIFIE(sourcetable_lire_texte(table, lt, &s->fichiers.sourcetable, &err));
	s->bases = cases;
	s->nb_cases_bases = CASES;
	for (size_t k = 0; k < BASES; k++) {
		b[k].mountpoint = s->fichiers.sourcetable.str[k].mountpoint; // B0000…B0999, rangées avant « NEAR »
		b[k].suivante_hachage = cases[k % CASES];
		cases[k % CASES] = &b[k];
	}
	s->nb_bases = BASES;
	for (size_t k = 0; k < ROVERS; k++) {
		struct connexion *r = &c[k];
		r->id = k + 1;
		r->etat = CNX_ROVER;
		r->flux_rover = true;
		r->virtuel = true;
		r->montage_virtuel = montage;
		r->abonnement = &b[k % BASES];
		r->abo_suivante = b[k % BASES].abonnes;
		b[k % BASES].abonnes = r;
		b[k % BASES].nb_abonnes++;
		r->near_calcule = true;
		r->near_pos = (struct near_position){45.0F, 2.0F};
		r->near_choisi = true;
		r->near_choix_unix_ms = 1795809826113;
		r->near_bascules = 2;
		r->near_raison = "base_plus_proche";
		r->suivante = k + 1 < ROVERS ? &c[k + 1] : nullptr;
	}
	s->connexions = &c[0];
	s->nb_connexions = ROVERS;
	char *corps = nullptr;
	size_t n = 0;
	double meilleur = 1e9;
	for (int essai = 0; essai < 5; essai++) {
		free(corps);
		corps = nullptr;
		struct timespec t0;
		(void)clock_gettime(CLOCK_MONOTONIC, &t0);
		bool ok = virtuels_page(s, &corps, &n);
		double ms = ms_depuis(&t0);
		VERIFIE(ok);
		meilleur = ms < meilleur ? ms : meilleur;
	}
	printf("  coût de la page (relevé et écriture) : %.2f ms (meilleur de 5) pour 10 000 rovers et 1 000 bases (%zu octets)\n",
	       meilleur, n);
	VERIFIE(meilleur < 2000.0);
	if (corps != nullptr) {
		json_error_t je;
		json_t *j = json_loadb(corps, n, 0, &je);
		VERIFIE(j != nullptr);
		VERIFIE_ENTIERS(json_integer_value(json_object_get(j, "rovers_total")), ROVERS);
		VERIFIE_ENTIERS(json_integer_value(json_object_get(j, "bases_total")), BASES);
		json_t *r0 = json_array_get(json_object_get(j, "rovers"), 0);
		VERIFIE(json_is_real(json_object_get(r0, "distance_km")));
		VERIFIE(strcmp(json_string_value(json_object_get(r0, "base")), "B0000") == 0);
		json_decref(j);
	}
	free(corps);
	sourcetable_liberer(&s->fichiers.sourcetable);
	free(s);
	free(c);
	free(b);
	free(cases);
	free(table);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	event_set_mem_functions(compter_malloc, compter_realloc, free); // avant tout appel à libevent
	ESSAI(essai_vide);
	ESSAI(essai_complet);
	ESSAI(essai_echappement);
	ESSAI(essai_distance);
	ESSAI(essai_heure);
	ESSAI(essai_bornes);
	ESSAI(essai_taille);
	ESSAI(essai_envoi);
	ESSAI(essai_cout);
	ESSAI(essai_cout_page);
	return harnais_bilan();
}
