/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fournisseurs d'IA de la page « Assistant IA » (propre au hub C) : table des fournisseurs connus,
 * corps des demandes et lecture des réponses des deux formats d'échange (API Messages, et « chat
 * completions » dit compatible OpenAI), listes de modèles, prix connus. Fonctions pures : aucun
 * réseau, aucune base.
 *
 * Aucun fournisseur n'est choisi d'avance. Un fournisseur n'entre dans la table que si son adresse,
 * son en-tête de clé et ses deux chemins ont été lus dans sa documentation publique
 * (docs/hub-c/assistant-ia.md donne les pages et les dates).
 */
#ifndef MH_AI_FOURNISSEURS_H
#define MH_AI_FOURNISSEURS_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "ai.h"
#include "buf.h"
#include "compat.h"

typedef enum { MH_AI_MESSAGES = 1, MH_AI_COMPATIBLE } mh_ai_format;

typedef struct {
	const char *id, *nom;
	const char *adresse; /* figée ; nullptr : saisie par l'administrateur */
	const char *lien_cle; /* page où créer une clé ; nullptr s'il n'y en a pas */
	mh_ai_format format;
	const char *champ_max; /* nom du plafond de sortie dans la demande */
	bool cle_requise;
	bool reseau; /* IA du réseau local : adresses privées seulement, gratuite */
} mh_ai_fournisseur;

/* Connus par ordre alphabétique, puis « reseau », puis « compatible ». */
extern const mh_ai_fournisseur MH_AI_FOURNISSEURS[];
extern const size_t MH_AI_NB_FOURNISSEURS;
NODISCARD const mh_ai_fournisseur *mh_ai_fournisseur_de(const char *id);

/* Chemins ajoutés à l'adresse. */
NODISCARD const char *mh_ai_chemin_demande(mh_ai_format f);
NODISCARD const char *mh_ai_chemin_modeles(mh_ai_format f);

/* Corps d'une demande ; nullptr si la mémoire manque. */
NODISCARD json_t *mh_ai_corps(const mh_ai_fournisseur *f, const char *modele, int max_sortie, const char *systeme,
			      const char *message, size_t n);

/* Réponse à une demande : 0 et `a` rempli ; -1 et la raison dans `err` ; -2 si la mémoire manque.
 * Une réponse vide (plafond atteint, refus) est une erreur qui dit pourquoi, mais le fournisseur la
 * facture : `a->vide` est alors vrai, et `a` donne le modèle (alloué) et les jetons annoncés. Dans tous
 * les autres cas d'erreur, `a` est à zéro. */
NODISCARD int mh_ai_lire_reponse(mh_ai_format f, int status, const char *body, size_t n, const char *modele,
				 mh_ai_answer *a, mh_buf *err);

/* Retire d'un texte la clé exacte (si non nulle), puis tout ce qui ressemble à une clé. Ajoute
 * à `out`. */
void mh_ai_masquer(const char *s, size_t n, const char *cle, mh_buf *out);

/* Ce que dit la réponse à la liste des modèles. */
typedef enum {
	MH_AI_ESSAI_OK,
	MH_AI_ESSAI_CLE_REFUSEE,
	MH_AI_ESSAI_INJOIGNABLE,
	MH_AI_ESSAI_ADRESSE_REFUSEE,
	MH_AI_ESSAI_LIMITE,
	MH_AI_ESSAI_SOLDE,
	MH_AI_ESSAI_ILLISIBLE,
	MH_AI_ESSAI_LISTE_ABSENTE,
} mh_ai_essai;
NODISCARD const char *mh_ai_essai_code(mh_ai_essai e);

#define MH_AI_MODELES_MAX 500
#define MH_AI_MODELE_MAX 200
/* Nom de modèle admis : 1 à 200 octets [A-Za-z0-9._:/@-], ni « / » en tête, ni « .. ». */
NODISCARD bool mh_ai_modele_valide(const char *s, size_t n);
/* Lit une liste de modèles : `modeles` reçoit un tableau [{id, nom}] trié (au plus 500, sans les
 * modèles qui ne conversent pas ; à libérer, nullptr sauf si OK), `propose` le modèle proposé
 * (vide si aucun ne l'est). */
NODISCARD mh_ai_essai mh_ai_lire_modeles(const mh_ai_fournisseur *f, int status, const char *body, size_t n,
					 json_t **modeles, char propose[MH_AI_MODELE_MAX + 1]);

/* Prix publics connus, en dollars par million de jetons ; faux si le hub ne le connaît pas.
 * `entree` : jetons de la demande (un prix dépend parfois de sa taille). */
NODISCARD bool mh_ai_prix(const char *fournisseur, const char *modele, uint32_t entree, double *in, double *out);
extern const char MH_AI_PRIX_SOURCE[];
extern const char MH_AI_PRIX_DATE[];

#endif
