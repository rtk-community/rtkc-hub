/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Aperçus de l'assistant IA (docs/hub-c/assistant-ia.md, « Voir ce qui sera envoyé »), PROPRE AU HUB C.
 *
 * L'aperçu montré garde ici, en mémoire seulement, le corps exact de la requête ; l'envoi donne son numéro
 * et ces octets partent tels quels, une seule fois. Un aperçu est lié au compte qui l'a demandé, à la question
 * et à la base (empreinte : la question tapée n'est pas gardée), et au réglage de l'assistant (empreinte). La
 * clé d'API n'y est jamais : le corps d'une requête ne la porte pas.
 *
 * Bornes : MH_APERCU_DUREE_S par aperçu, MH_APERCUS_PAR_COMPTE et MH_APERCUS_TOTAL aperçus,
 * MH_APERCUS_OCTETS octets en tout ; au-delà, le plus ancien part. Toute mémoire est effacée avant d'être
 * rendue. Toutes les fonctions peuvent être appelées de plusieurs fils.
 */
#ifndef MH_AI_APERCUS_H
#define MH_AI_APERCUS_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

#define MH_APERCU_DUREE_S 300.0
enum {
	MH_APERCU_NUMERO = 32, /* caractères tirés au hasard parmi 57 : 186 bits */
	MH_APERCUS_PAR_COMPTE = 3,
	MH_APERCUS_TOTAL = 24,
	MH_APERCUS_OCTETS = 8 << 20,
	MH_APERCU_OCTETS = 1 << 20,
};

/* Ce à quoi un aperçu est lié. */
typedef struct {
	int64_t compte;
	char demande[65]; /* mh_ai_apercu_demande */
	char reglage[65]; /* empreinte du réglage */
} mh_ai_apercu_lien;

typedef struct {
	char *corps; /* octets à envoyer ; à rendre par mh_ai_apercu_liberer */
	size_t n;
	size_t contexte;   /* octets du résumé joint */
	char empreinte[65]; /* du résumé joint (ai_requests.context_sha256) */
} mh_ai_apercu;

typedef enum {
	MH_APERCU_PRIS,
	MH_APERCU_INCONNU, /* jamais donné, déjà servi, effacé, ou d'un autre compte : même réponse */
	MH_APERCU_PERIME,
	MH_APERCU_REGLAGE, /* le réglage de l'assistant a changé */
	MH_APERCU_DEMANDE, /* autre question ou autre base */
} mh_ai_apercu_issue;

/* Empreinte d'une question tapée et d'une base (nullptr : aucune) : la même fonction sert au réglage
 * (`question` : ses valeurs, une par ligne). 0, ou -1 (mémoire, calcul). */
NODISCARD int mh_ai_apercu_demande(const char *question, size_t n, const char *base, char out[65]);

/* Nombre d'effacements faits : lu AVANT le réglage, il est redonné à mh_ai_apercu_garder, qui refuse un
 * aperçu préparé avec un réglage effacé entre-temps. */
uint64_t mh_ai_apercus_tour(void);

/* Garde une copie du corps ; `numero` reçoit MH_APERCU_NUMERO caractères et un zéro. 0 ; 1 si un
 * effacement a eu lieu depuis `tour` ; -1 (mémoire, aléa, corps trop grand). `maintenant` : horloge
 * monotone, en secondes. */
NODISCARD int mh_ai_apercu_garder(const mh_ai_apercu_lien *l, const mh_ai_apercu *a, uint64_t tour, double maintenant,
				  char numero[MH_APERCU_NUMERO + 1]);

/* Retire l'aperçu de ce numéro et le donne dans `out` s'il est encore bon. Demandé par son compte, il est
 * retiré quelle que soit l'issue ; demandé par un autre, il reste et l'issue est MH_APERCU_INCONNU. */
NODISCARD mh_ai_apercu_issue mh_ai_apercu_prendre(const char *numero, size_t n, const mh_ai_apercu_lien *l,
						  double maintenant, mh_ai_apercu *out);
void mh_ai_apercu_liberer(mh_ai_apercu *a);

/* Efface les aperçus périmés (appelée toutes les 15 s par le serveur). */
void mh_ai_apercus_balayer(double maintenant);
/* Efface tout : assistant éteint, réglage changé, arrêt du hub. */
void mh_ai_apercus_effacer(void);
/* Aperçus gardés et leurs octets (essais). */
void mh_ai_apercus_compte(size_t *nombre, size_t *octets);

#endif
