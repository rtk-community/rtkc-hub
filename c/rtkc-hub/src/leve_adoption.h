/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Adoption d'un levé absolu : acceptée, à confirmer ou refusée, avec des raisons. PROPRE AU HUB C.
 * Fonction pure, sans base, sans HTTP et sans JSON : la Station peut reprendre ces deux fichiers tels
 * quels. Le résultat du calcul n'est pas changé ; seul son usage comme référence est gardé.
 * Règles expliquées dans docs/hub-c/adoption-leve.md.
 */
#ifndef MH_LEVE_ADOPTION_H
#define MH_LEVE_ADOPTION_H

#include <stddef.h>

/* Précision attendue d'un levé de 24 h (manuel, partie 6 : 1 cm en plan, 2 cm en hauteur). Ce sont aussi
 * les seuils de l'avertissement de survey.c. Au-delà, l'opérateur confirme. */
#define MH_LEVE_PLAN_ATTENDU_M 0.01
#define MH_LEVE_HAUT_ATTENDU_M 0.02
/* Écart d'une base que la surveillance du hub signale d'origine comme « déplacée » (watch_config.move_warn_m,
 * 5 cm sur chaque axe). Fixe ici : relâcher la surveillance ne doit pas ouvrir l'adoption. Au-delà, refus. */
#define MH_LEVE_REFUS_M 0.05
/* Part d'époques fixées en dessous de laquelle l'opérateur confirme : un choix prudent, pas une limite mesurée. */
#define MH_LEVE_PART_FIXEE 0.80
/* Le second calcul n'en est un que si Galileo sert vraiment : part des époques où il apporte au moins quatre
 * satellites. Part inconnue (levé d'avant ce champ) : deux calculs à moins de 0,1 mm n'en font qu'un. */
#define MH_LEVE_PART_GALILEO 0.80
#define MH_LEVE_ECART_MIN_M 1e-4

/* Une valeur négative ou NaN vaut « absente ». Une valeur infinie est au-delà de tout seuil. */
typedef struct {
	bool controle;		  /* second calcul fait */
	double ecart_plan_m;	  /* écart entre les positions retenues des deux calculs, en plan */
	double ecart_haut_m;	  /* et en hauteur, sans signe */
	bool galileo;		  /* participation de Galileo connue */
	double part_galileo;
	bool retenue;		  /* les écarts portent sur la position retenue ; faux : levé d'une ancienne version */
	double dernier_plan_m;	  /* position retenue contre dernière solution du même calcul */
	double dernier_haut_m;
	bool antenne;		  /* modèle d'antenne trouvé et appliqué */
	bool epoques;		  /* nombres d'époques connus */
	double fixees, total;
	bool sigma;		  /* précision estimée connue */
	double sigma_plan_m, sigma_haut_m;
} mh_leve_qualite;

typedef enum { MH_LEVE_ACCEPTE, MH_LEVE_A_CONFIRMER, MH_LEVE_REFUSE } mh_leve_verdict;

typedef enum {
	MH_LEVE_ECART_REFUS,	/* les deux calculs s'écartent au-delà de MH_LEVE_REFUS_M : refus */
	MH_LEVE_MOYENNE_REFUS,	/* position retenue et dernière solution s'écartent au-delà de MH_LEVE_REFUS_M : refus */
	MH_LEVE_SIGMA_REFUS,	/* précision estimée au-delà de MH_LEVE_REFUS_M : refus */
	MH_LEVE_ECART,		/* écart au-delà de la précision attendue */
	MH_LEVE_SANS_CONTROLE,	/* pas de second calcul indépendant */
	MH_LEVE_MOYENNE,	/* position retenue et dernière solution : écart au-delà de la précision attendue */
	MH_LEVE_RETENUE_INCONNUE,
	MH_LEVE_SANS_ANTENNE,	/* pas de modèle d'antenne : hauteur incertaine de plusieurs centimètres */
	MH_LEVE_PEU_FIXEES,	/* moins de MH_LEVE_PART_FIXEE des époques fixées */
	MH_LEVE_FIXEES_INCONNUES,
	MH_LEVE_SIGMA,		/* précision estimée moins bonne que la précision attendue */
	MH_LEVE_SANS_SIGMA,
	MH_LEVE_N_RAISONS
} mh_leve_raison;

typedef struct {
	mh_leve_verdict verdict;
	size_t n;
	mh_leve_raison raisons[MH_LEVE_N_RAISONS]; /* dans l'ordre de l'énumération */
} mh_leve_decision;

mh_leve_decision mh_leve_juger(const mh_leve_qualite *q);
/* Codes stables : contrat de l'API, à ne pas renommer. */
const char *mh_leve_verdict_code(mh_leve_verdict v);
const char *mh_leve_raison_code(mh_leve_raison r);

#endif
