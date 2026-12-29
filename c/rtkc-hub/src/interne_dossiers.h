/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub : ranger les alertes en dossiers, une panne par dossier, et dire par lequel
 * commencer (docs/hub-c/ia-interne.md). Fonction pure : ni base de données, ni réseau, ni horloge ; les
 * heures sont des âges, en secondes. Même entrée, même réponse, quel que soit l'ordre des alertes.
 *
 * Ce module réunit des faits, il ne nomme AUCUNE CAUSE : « bases tombées ensemble », pas « panne de courant ».
 *
 * Les règles, dans l'ordre où elles s'appliquent ; une alerte prise par l'une n'est plus vue des suivantes :
 *   1. « rien à faire » : ligne de journal, ou alerte que le hub ne ferme jamais alors que tout est réglé
 *      (interne_regles.h, `perime`). Au moindre doute, l'alerte garde son dossier.
 *   2. Toutes les alertes de sécurité : un dossier.
 *   3. Le hub ne joint plus le caster : les bases devenues muettes à partir de là, et ce qui en dépend.
 *      Une base muette avant garde son dossier.
 *   4. Démarrage du hub, pendant 10 minutes : les alertes ouvertes dans les 2 premières minutes.
 *   5. Panne de groupe : au moins 2 bases suivies ET 30 % d'entre elles (MH_FLEET_COMMON_RATIO, la règle
 *      que le hub applique déjà) muettes à partir des mêmes 10 minutes. Une base relayée d'un autre caster n'y
 *      compte pas : ces bases tombent ensemble quand cet autre caster tombe.
 *   6. Panne commune dite par le hub (fleet:) : les alertes de même nature des bases touchées, à moins
 *      d'une heure. Une annonce faite par les seules Stations ne réunit jamais rien : deux Stations
 *      suffiraient à en fabriquer une. Annonce mêlée (le hub ET des Stations) : les seules bases que le hub a
 *      jugées lui-même (`verdict`, interne_regles.h), si elles suffisent sans les Stations à faire une panne
 *      commune.
 *      Après 3, 4, 5 ou 6, ce qui s'ouvre ensuite sur une base prise en est la suite.
 *   7. Même base : son flux et son matériel ensemble (à moins de 24 h, ou ouverts pendant son silence) ; sa
 *      position à part.
 *   8. Services, ou corrections, arrêtés à moins de 10 minutes les uns des autres ; alertes jumelles (disque et
 *      volume plein…).
 *   9. Le reste, et toute sorte inconnue : un dossier par alerte.
 */
#ifndef MH_INTERNE_DOSSIERS_H
#define MH_INTERNE_DOSSIERS_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "compat.h"
#include "interne_regles.h"

enum {
	MH_ITN_MONTRES = 20,	    /* dossiers montrés au plus pour une même famille */
	MH_ITN_ENSEMBLE_S = 600,    /* « dans les mêmes 10 minutes » */
	MH_ITN_REPRISE_S = 150,     /* 120 s de nouvelle tentative et 30 s de marge */
	MH_ITN_CASTER_S = 60,	    /* base perdue de vue juste avant que le hub ne dise le caster injoignable */
	MH_ITN_DEMARRAGE_S = 600,   /* « le hub vient de démarrer » */
	MH_ITN_AU_DEMARRAGE_S = 120, /* alertes ouvertes à tort en démarrant */
	MH_ITN_COMMUNE_S = 3600,    /* alerte d'une base et panne commune dite par le hub */
	MH_ITN_EPISODE_S = 86400,   /* deux alertes d'une même base : la même panne */
	MH_ITN_POSITION_S = 3600,   /* position bonne depuis : comme MH_NEAR_STABLE_S pour revenir dans NEAR */
	MH_ITN_REPETE_MAX = 20	    /* adresses de plus, au-delà desquelles un dossier déjà vu est à revoir */
};

typedef enum {
	MH_ITN_E_INCONNU,
	MH_ITN_E_VALIDATION,
	MH_ITN_E_ACTIVE,
	MH_ITN_E_DEGRADEE,
	MH_ITN_E_QUARANTAINE,
	MH_ITN_E_ARCHIVEE
} mh_interne_etat;

#define MH_ITN_JAMAIS ((int64_t)-1) /* base jamais vue par le hub */
#define MH_ITN_ABSENT ((int64_t)-2) /* pas de mesure */

/* Une alerte de la table `alerts`. Les textes appartiennent à l'appelant et restent en place tant que la
 * réponse sert. */
typedef struct {
	int64_t id;
	const char *cle, *niveau;
	const char *base; /* nullptr ou vide : aucune */
	int64_t ouverte_s;
	int64_t fermee_s; /* MH_ITN_ABSENT : encore ouverte */
	bool vue;	  /* « J'ai vu » : acquittée par une personne */
	int64_t vue_s;	  /* depuis quand elle est vue ; sans objet si elle ne l'est pas */
	const json_t *donnees; /* colonne `data`, nullptr sans ; lue pour fleet: et qc:duplicate: seulement */
} mh_interne_alerte;

typedef struct {
	const char *nom;
	mh_interne_etat etat;
	int64_t vue_s;	     /* dernière présence au caster, ou MH_ITN_JAMAIS, ou MH_ITN_ABSENT */
	bool position_bonne; /* mesurée, et dans les tolérances du hub ; faux si elle n'est pas contrôlée */
	bool relayee;	     /* d'un autre caster (« proxy » ou « remote ») : pas de Station que le hub puisse voir */
} mh_interne_base;

typedef struct {
	uint32_t bases_suivies; /* actives, dégradées, en quarantaine ; 0 : inconnu, aucune panne de groupe */
	int64_t demarre_s;	/* depuis le démarrage du hub, ou MH_ITN_ABSENT */
	uint32_t relayees;	/* parmi les bases suivies : celles d'un autre caster */
} mh_interne_hub;

/* Ce qui a réuni les alertes d'un dossier : un fait, jamais une cause. */
typedef enum {
	MH_ITN_S_SIMPLE,
	MH_ITN_S_INCONNUE,  /* une sorte d'alerte absente de la table */
	MH_ITN_S_SECURITE,
	MH_ITN_S_ANNONCE,   /* annoncé par des Stations, pas mesuré par le hub */
	MH_ITN_S_COMMUNE,   /* le même défaut mesuré par le hub sur plusieurs bases */
	MH_ITN_S_GROUPE,    /* panne de groupe */
	MH_ITN_S_DEMARRAGE, /* alertes ouvertes au démarrage du hub */
	MH_ITN_S_CASTER,    /* le hub ne joint plus le caster */
	MH_ITN_SORTES
} mh_interne_sorte;

/* Ce qui place un dossier avant le suivant. */
typedef enum {
	MH_ITN_D_DERNIER, /* aucun dossier ouvert après lui */
	MH_ITN_D_VU,	  /* le suivant a déjà été vu */
	MH_ITN_D_CLASSE,
	MH_ITN_D_NIVEAU,
	MH_ITN_D_BASES, /* plus de bases touchées */
	MH_ITN_D_AGE,	/* plus ancien */
	MH_ITN_DEVANTS
} mh_interne_devant;

typedef struct {
	mh_interne_sorte sorte;
	mh_interne_famille famille; /* celle de sa plus ancienne alerte ouverte */
	mh_interne_classe classe;
	mh_interne_niveau niveau; /* le plus haut de ses alertes ouvertes */
	mh_interne_devant devant;
	bool revenu; /* toutes ses alertes sont fermées */
	/* Déjà vu, et rien de nouveau : chaque alerte ouverte est vue, ou s'est ouverte APRÈS le dernier « J'ai
	 * vu » donné ici à la même base, sans niveau ni classe plus graves. Sans base : une adresse de plus
	 * (`repete` dans interne_regles.h), MH_ITN_REPETE_MAX au plus. Une alerte déjà ouverte au moment de ce
	 * « J'ai vu » n'était pas parmi celles qu'il a acquittées : personne n'a dit l'avoir vue, à revoir. */
	bool vu;
	bool montre; /* ouvert, parmi les MH_ITN_MONTRES premiers de sa famille */
	bool proche; /* sa base est tombée en même temps que d'autres (mh_interne_dossiers.proches) */
	const size_t *alertes; /* rangs dans l'entrée, de la plus ancienne à la plus récente */
	size_t n_alertes, n_ouvertes, n_non_vues /* ouvertes et pas vues */;
	/* Par ordre alphabétique : celles de ses alertes ; s'il n'en a aucune, celles que cite sa panne commune. */
	const char *const *bases;
	size_t n_bases;
	int64_t depuis_s; /* le fait dure depuis */
} mh_interne_dossier;

typedef struct {
	/* Ouverts d'abord : pas encore vus, puis classe, niveau, nombre de bases, ancienneté. Puis revenus. */
	mh_interne_dossier *v;
	size_t n, n_ouverts;
	const size_t *rien; /* « rien à faire » : à montrer aussi, à part */
	size_t n_rien;
	size_t autres[MH_ITN_FAMILLES]; /* dossiers ouverts non montrés : « et N autres » */
	/* Bases tombées dans les mêmes 10 minutes sans faire une panne de groupe : leur nombre et la durée
	 * entre la première et la dernière ; 0 sinon. Un fait à dire, pas une cause. */
	size_t proches;
	int64_t proches_s;
	size_t *rangs;	     /* à cette structure */
	const char **textes; /* à cette structure ; les noms sont ceux de l'entrée */
} mh_interne_dossiers;

/* Range `n` alertes ; numéros et noms de bases sans double, comme dans leurs tables. 0, ou -1 faute de
 * mémoire (*out est alors vide). Chaque alerte est à une place et une seule : un dossier ou « rien à faire ».
 * À libérer par mh_interne_dossiers_free. */
NODISCARD int mh_interne_ranger(const mh_interne_alerte *a, size_t n, const mh_interne_base *bases, size_t nb,
				const mh_interne_hub *hub, mh_interne_dossiers *out);
void mh_interne_dossiers_free(mh_interne_dossiers *d);

/* Colonne `state` de la table `bases`. */
mh_interne_etat mh_interne_etat_de(const char *etat);
/* La règle du hub (src/fleet.c) : au moins 2 bases et 30 % du total. */
NODISCARD bool mh_interne_commune(size_t bases, size_t total);
/* Les bases suivies qui se branchent à ce hub : le total d'une panne de groupe. */
NODISCARD size_t mh_interne_locales(const mh_interne_hub *hub);

/* Codes stables, pour l'API ; « ? » hors bornes. */
const char *mh_interne_sorte_str(mh_interne_sorte s);
const char *mh_interne_devant_str(mh_interne_devant d);

#endif
