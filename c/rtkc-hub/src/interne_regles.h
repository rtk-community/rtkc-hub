/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub (docs/hub-c/ia-interne.md) : table fermée des sortes d'alertes. Pour chaque sorte
 * de clé : sa famille, sa classe d'urgence, ce qui la réunit à d'autres alertes (interne_dossiers.h) et
 * quand elle ne demande plus rien. Ce sont des règles écrites par nous, pas un modèle de langue, et
 * elles ne disent aucune cause.
 *
 * Une clé absente de la table fait un dossier à elle seule. La table suit l'annexe du protocole
 * (docs/hub-c/ia-interne-protocole.md) ; tools/essai_interne_cles.py relit chaque appel de src/ qui
 * ouvre une alerte et échoue si sa clé n'est pas rangée ici.
 */
#ifndef MH_INTERNE_REGLES_H
#define MH_INTERNE_REGLES_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

/* Familles de l'annexe du protocole ; la limite de dossiers montrés se compte par famille. */
typedef enum {
	MH_ITN_F_MUETTE,
	MH_ITN_F_CASTER,
	MH_ITN_F_FLUX,
	MH_ITN_F_MATERIEL,
	MH_ITN_F_POSITION,
	MH_ITN_F_SERVEUR,
	MH_ITN_F_CORRECTIONS,
	MH_ITN_F_DEMANDES,
	MH_ITN_F_SECURITE,
	MH_ITN_F_AUTRE,
	MH_ITN_FAMILLES
} mh_interne_famille;

/* Classes, de la plus urgente à la moins urgente. */
typedef enum {
	MH_ITN_C_ROVERS,  /* des rovers sont privés de corrections maintenant */
	MH_ITN_C_RISQUE,  /* quelque chose peut s'arrêter, se perdre ou être attaqué */
	MH_ITN_C_DEGRADE, /* une base ou un calcul marche mal */
	MH_ITN_C_ADMIN,	  /* une décision ou un geste sans urgence */
	MH_ITN_CLASSES
} mh_interne_classe;

typedef enum { MH_ITN_N_INFO, MH_ITN_N_WARNING, MH_ITN_N_CRITICAL, MH_ITN_NIVEAUX } mh_interne_niveau;

/* Ce qui réunit une alerte à d'autres. */
typedef enum {
	MH_ITN_L_SEULE,	      /* rien : un dossier à elle seule (sauf `jumelle` et `caster`) */
	MH_ITN_L_JOURNAL,     /* une ligne de journal : rien à faire */
	MH_ITN_L_SILENCE,     /* base muette : la même base, le même arrêt du caster, la même panne de groupe */
	MH_ITN_L_FLUX,	      /* liaison d'une base */
	MH_ITN_L_MATERIEL,    /* récepteur, câble ou antenne d'une base */
	MH_ITN_L_POSITION,    /* position d'une base */
	MH_ITN_L_RECEPTEUR,   /* mise à jour du récepteur d'une base */
	MH_ITN_L_DOUBLON,     /* le même récepteur sous deux noms : les deux bases */
	MH_ITN_L_COMMUNE,     /* fleet: : le même défaut (`cible`) sur plusieurs bases */
	MH_ITN_L_ANTENNES,    /* near:antennes : les antennes jugées déplacées au même moment */
	MH_ITN_L_CASTER,      /* le hub ne joint plus le caster */
	MH_ITN_L_SERVICE,     /* services de la machine du hub arrêtés dans les mêmes 10 minutes */
	MH_ITN_L_CORRECTIONS, /* corrections calculées arrêtées dans les mêmes 10 minutes */
	MH_ITN_L_DNS,	      /* le même groupe de répartition DNS */
	MH_ITN_L_SECURITE,    /* toutes les alertes de sécurité */
	MH_ITN_LIENS
} mh_interne_lien;

/* Ce que le hub fait de l'alerte (annexe, colonne « vie »). */
typedef enum { MH_ITN_V_FERME, MH_ITN_V_JOURNAL, MH_ITN_V_RESTE, MH_ITN_VIES } mh_interne_vie;

/* Quand une alerte encore ouverte ne demande plus rien. */
typedef enum {
	MH_ITN_P_JAMAIS,
	MH_ITN_P_VALIDEE,  /* la base n'est plus en attente de validation */
	MH_ITN_P_RETABLIE, /* la base est active */
	MH_ITN_P_POSITION  /* la position de la base est mesurée bonne depuis (MH_ITN_POSITION_S) */
} mh_interne_perime;

typedef struct {
	const char *forme; /* comme dans l'annexe : « * » final pour ce qui change */
	mh_interne_famille famille;
	mh_interne_lien lien;
	mh_interne_classe classe;
	mh_interne_vie vie;
	mh_interne_perime perime;
	mh_interne_lien cible;	/* COMMUNE : lien des alertes de bases qu'elle réunit ; SEULE : aucune */
	const char *jumelle;	/* clé de l'alerte qui dit le même fait, nullptr si aucune */
	uint16_t retard_s;	/* le fait dure déjà depuis ce temps quand l'alerte s'ouvre */
	bool suit_caster;	/* ouverte après « caster:down », elle en est une suite */
	bool demarrage;		/* s'ouvre à tort juste après un démarrage du hub (en plus de SILENCE) */
	bool repete;		/* une adresse de plus n'apprend rien : ne rouvre pas un dossier déjà vu, en petit
				 * nombre (MH_ITN_REPETE_MAX) */
	bool verdict;		/* le hub a jugé cette base sur ses propres mesures (surveillance), sans rien
				 * reprendre de ce que dit une Station */
} mh_interne_regle;

/* La règle d'une clé : la forme la plus précise. Jamais nullptr : une sorte absente de la table reçoit la
 * règle « inconnue » (famille `autre`, seule), et « securite: » suivi d'une sorte absente rejoint les
 * alertes de sécurité. */
const mh_interne_regle *mh_interne_regle_de(const char *cle);
/* Faux pour les deux règles de repli ci-dessus. */
NODISCARD bool mh_interne_regle_connue(const mh_interne_regle *r);
/* Toute la table (essais). */
const mh_interne_regle *mh_interne_regles(size_t *n);

/* Texte de la base de données ; autre chose que les trois niveaux : « warning ». */
mh_interne_niveau mh_interne_niveau_de(const char *niveau);
/* Classe d'une alerte de cette règle à ce niveau. */
mh_interne_classe mh_interne_classe_de(const mh_interne_regle *r, mh_interne_niveau n);

/* Codes stables, pour l'API ; « ? » hors bornes. */
const char *mh_interne_famille_str(mh_interne_famille f);
const char *mh_interne_classe_str(mh_interne_classe c);
const char *mh_interne_niveau_str(mh_interne_niveau n);

#endif
