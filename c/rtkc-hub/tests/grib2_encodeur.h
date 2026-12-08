/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * ENCODEUR GRIB2 D'ESSAI (tests/ et fuzz/ seulement, jamais lié au hub) : fabrique des messages
 * synthétiques à valeurs connues pour chaque template que lit src/grib2*.c, écrit d'après la même
 * spécification publique. Il sert aux essais de tests/test_grib2.c et aux cibles de fuzzing.
 * Un échec d'allocation ou un paramètre impossible arrête le programme d'essai (abort) : ce n'est
 * pas du code de service.
 */
#ifndef G2E_ENCODEUR_H
#define G2E_ENCODEUR_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint8_t *d;
	size_t n, cap;
	unsigned libres; /* bits encore libres dans le dernier octet (0 = octet plein) */
} g2e_tampon;

void g2e_liberer(g2e_tampon *t);
void g2e_octets(g2e_tampon *t, const void *p, size_t n);
void g2e_u8(g2e_tampon *t, unsigned v);
void g2e_u16(g2e_tampon *t, unsigned v);
void g2e_u32(g2e_tampon *t, uint32_t v);
/* Entier « signe et valeur absolue » sur n octets. */
void g2e_signe(g2e_tampon *t, int64_t v, unsigned n);
/* nb bits (0 à 32), poids fort d'abord ; g2e_aligner complète l'octet en cours par des zéros. */
void g2e_bits(g2e_tampon *t, uint32_t v, unsigned nb);
void g2e_aligner(g2e_tampon *t);

/* Sections 0 et 1. Rend la position du message, à passer à g2e_fin. */
size_t g2e_debut(g2e_tampon *t, unsigned discipline, unsigned centre, int annee, int mois, int jour, int heure,
		 int minute, int seconde);
/* « 7777 » et longueur totale. */
void g2e_fin(g2e_tampon *t, size_t debut);
/* Une section quelconque : en-tête (longueur, numéro) puis `corps`. */
void g2e_section(g2e_tampon *t, unsigned numero, const uint8_t *corps, size_t n);

typedef struct {
	uint16_t modele;       /* 0 = latitude/longitude ; autre : section 3 minimale de ce numéro */
	uint32_t ni, nj;
	int32_t la1, lo1, la2, lo2; /* en unités de la grille (millionièmes de degré par défaut) */
	uint32_t di, dj;
	uint8_t drapeaux;      /* 0x30 : pas i et j donnés */
	uint8_t balayage;
	uint32_t base, sub;    /* angle de base et subdivisions (0, 0 par défaut) */
	uint8_t liste;         /* octets par élément de la liste facultative (grille réduite) */
	uint8_t source;        /* octet 6 : 0 = grille décrite ici */
} g2e_grille;
void g2e_grille_ecrire(g2e_tampon *t, const g2e_grille *g);

typedef struct {
	uint16_t modele;       /* 0 ou 8 ; autre : section 4 minimale de ce numéro */
	uint8_t categorie, numero;
	uint8_t unite;
	int32_t echeance;
	uint8_t type1, type2;  /* 255 = absent */
	int8_t echelle1, echelle2;
	int32_t valeur1, valeur2;
	int sans_valeur1, sans_valeur2; /* 1 : facteur et valeur « absents » (0xFF, 0xFFFFFFFF) */
	uint16_t coordonnees;  /* nombre de valeurs de coordonnées verticales ajoutées après le template */
	/* 4.8 */
	int fin[6];            /* année, mois, jour, heure, minute, seconde */
	uint8_t statistique, duree_unite;
	uint32_t duree;
} g2e_produit;
void g2e_produit_ecrire(g2e_tampon *t, const g2e_produit *p);

#define G2E_AUTO (-1)
#define G2E_BRUT (-2)   /* CCSDS : tous les blocs sans compression */
#define G2E_SECONDE (-3) /* CCSDS : tous les blocs en seconde extension */

typedef struct {
	uint16_t modele; /* 0, 2, 3 ou 42 */
	unsigned bits;
	int e, d;
	float r;
	/* 5.2, 5.3 */
	unsigned manquants; /* 0, 1 ou 2 */
	unsigned ordre;	    /* 5.3 : 1 ou 2 */
	unsigned graine;    /* découpage en groupes */
	unsigned increment; /* pas des longueurs de groupe (0 = 1) */
	/* 5.42 */
	unsigned options, bloc, rsi;
	int forcer; /* G2E_AUTO, G2E_BRUT, G2E_SECONDE, ou k >= 0 : découpage à k bits */
	/* section 6 */
	unsigned indicateur; /* 255 : pas de bitmap ; 0 : bitmap écrit ; 254 : « déjà défini » */
} g2e_donnees;

/* États d'un point. */
#define G2E_PRESENT 0
#define G2E_HORS_BITMAP 1 /* absent du bitmap (indicateur 0 ou 254) */
#define G2E_MANQUANT_1 2  /* valeur manquante primaire du codage complexe */
#define G2E_MANQUANT_2 3  /* valeur manquante secondaire */

/* Sections 5, 6 et 7. x : un entier par point de grille ; etat : nul = tous présents. */
void g2e_donnees_ecrire(g2e_tampon *t, const g2e_donnees *p, const uint32_t *x, const uint8_t *etat, size_t n);

/* Flux CCSDS 121.0 seul (sans section), pour les essais directs du décodeur. */
void g2e_ccsds(g2e_tampon *t, const uint32_t *x, size_t n, unsigned bits, unsigned bloc, unsigned rsi, unsigned options,
	       int forcer);

#endif
