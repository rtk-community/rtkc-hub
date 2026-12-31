/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page d'état publique des points de montage (GET /points-de-montage), PROPRE AU HUB C (audit des
 * casters, point U4 ; décision du propriétaire du 15/12/2026 : service gratuit et libre). ÉTEINTE PAR
 * DÉFAUT : réglage de l'administrateur (table `settings`, clé « etat_public », {"enabled": bool},
 * sans migration). Le hub Rust n'a pas cette page (404) ; son back-office affiche « Disponible
 * avec le hub C ».
 *
 * Quelles bases (décision du propriétaire du 15/12/2026) : SEULEMENT celles de la table des
 * sources (origine locale, état validation, active ou dégradée) dont le PROPRIÉTAIRE a donné son
 * accord (réglage par base, éteint par défaut, journalisé : clé MH_ETAT_CLE_ACCORD<point de
 * montage> de la table `settings`). Une base sans accord n'apparaît pas du tout : ni son nom, ni
 * dans le compte « X / Y en ligne ».
 *
 * Ce qu'elle montre pour chacune : point de montage, identifiant et pays (tels que dans la table
 * des sources), en ligne ou hors ligne, âge des dernières données, débit, types de messages RTCM
 * et constellations (dernière mesure du contrôle qualité dans l'heure), position ARRONDIE au nœud
 * d'une grille d'environ 1 km (mh_pub_arrondir de publiques.c, le même arrondi que les futures
 * pages publiques) : deux bases de la même case ont exactement le même texte.
 *
 * Ce qu'elle ne montre JAMAIS : aucun rover, aucune adresse IP, aucun compte (ni propriétaire, ni
 * identifiant de source). Rien n'est lu du visiteur sauf la langue demandée (?lang=) ; rien n'est
 * journalisé par requête.
 *
 * Adresse : /points-de-montage, et non /etat, que le cœur des pages publiques (src/publiques.c, pas
 * encore branché) réserve à l'état du réseau par service, stations seulement comptées.
 *
 * Ce fichier : fonctions pures (sans base ni réseau), fuzzées (fuzz/fuzz_etat_public.c) : lecture
 * du réglage, choix de la langue, rendu de la page. Les routes, le cache et la limite de débit
 * sont dans routes_etat_public.c.
 */
#ifndef MH_ETAT_PUBLIC_H
#define MH_ETAT_PUBLIC_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

#define MH_ETAT_CLE "etat_public"
/* Accord du propriétaire d'une base : clé MH_ETAT_CLE_ACCORD suivie du point de montage, valeur
 * {"enabled": true} ; absente ou autre valeur : pas d'accord. */
#define MH_ETAT_CLE_ACCORD "etat_public.accord."
enum {
	MH_ETAT_REGLAGE_MAX = 256, /* octets de la valeur du réglage */
	MH_ETAT_CACHE_S = 30,      /* page gardée 30 s (hub et navigateurs) */
	MH_ETAT_PAR_SECONDE = 50,  /* demandes servies par seconde, tous visiteurs confondus */
	MH_ETAT_MAX_BASES = 5000,  /* bases montrées au plus */
	MH_ETAT_MAX_TYPES = 64,    /* types de messages montrés par base au plus */
	MH_ETAT_GRILLE_M = 1000,   /* pas de la grille des positions publiées, en mètres */
};

/* Langues de la page. ?lang= d'abord ; sans lui, la langue préférée du navigateur (Accept-Language) ;
 * sinon (ou langue inconnue) : français. */
/* es, de, it : textes à faire relire par un locuteur natif (docs/hub-c/langues-a-relire.md). */
typedef enum { MH_ETAT_FR, MH_ETAT_EN, MH_ETAT_ES, MH_ETAT_DE, MH_ETAT_IT, MH_ETAT_NLANGUES } mh_etat_langue;

/* Valeur de la clé en base (texte JSON, MH_ETAT_REGLAGE_MAX octets au plus) : {"enabled": bool}.
 * Vrai et *actif ; faux sinon (*actif inchangé). */
NODISCARD bool mh_etat_reglage_lire(const char *txt, size_t n, bool *actif);

/* Valeur de ?lang= (nullptr : absent). Code exact (« fr », « en ») ; tout le reste : français. */
mh_etat_langue mh_etat_langue_de(const char *s, size_t n);
/* Langue préférée de l'en-tête Accept-Language (nullptr : absent) parmi celles de la page : la
 * langue principale de chaque élément (« en » pour « en-GB »), le plus grand poids « q » gagne, le
 * premier à poids égal ; « q=0 », « * » et les langues inconnues ne comptent pas. Rien de connu :
 * français. Lu sur MH_ETAT_LANGUES_MAX octets au plus. Sert quand ?lang= est absent. */
enum { MH_ETAT_LANGUES_MAX = 1024 };
mh_etat_langue mh_etat_langue_accept(const char *s, size_t n);
/* Code de la langue (« fr »…) pour l'attribut lang et les liens. */
const char *mh_etat_code(mh_etat_langue l);

/* Une base, telle que la route la lit en base. Toutes les chaînes : pointeur et longueur, jamais
 * supposées terminées par un zéro ni en UTF-8 valide. */
typedef struct {
	const char *ligne; /* ligne STR de la table des sources, telle que le hub l'écrit */
	size_t ligne_len;
	bool en_ligne;  /* présente parmi les sources du caster depuis moins de 2 min */
	bool vue;       /* présente au moins une fois (sinon : jamais) */
	double age_s;   /* secondes depuis la dernière présence (si vue) */
	bool mesure;    /* une mesure du contrôle qualité dans l'heure */
	const char *messages; /* msg_counts de cette mesure (objet JSON {"1005": n, …}) */
	size_t messages_len;
	const char *sats; /* sats de cette mesure (objet JSON {"G": n, …}) */
	size_t sats_len;
	double kbits; /* débit de cette mesure, kbit/s */
} mh_etat_base;

/* Écrit la page complète (HTML, sans script) dans `out` : `maj` = heure de la mise à jour
 * (secondes depuis 1970, UTC). Au plus MH_ETAT_MAX_BASES bases. Erreur collante de `out` à
 * vérifier par l'appelant (mh_buf_failed). */
void mh_etat_page(mh_etat_langue l, const mh_etat_base *b, size_t n, int64_t maj, mh_buf *out);

/* Textes de la page (liste fermée), exposés pour les essais et la relecture. */
typedef enum {
	MH_ETAT_T_TITRE,
	MH_ETAT_T_INTRO,
	MH_ETAT_T_MAJ,
	MH_ETAT_T_EN_LIGNE_TOTAL,
	MH_ETAT_T_COL_MP,
	MH_ETAT_T_COL_ID,
	MH_ETAT_T_COL_PAYS,
	MH_ETAT_T_COL_ETAT,
	MH_ETAT_T_COL_AGE,
	MH_ETAT_T_COL_DEBIT,
	MH_ETAT_T_COL_MSG,
	MH_ETAT_T_COL_CONST,
	MH_ETAT_T_COL_POS,
	MH_ETAT_T_EN_LIGNE,
	MH_ETAT_T_HORS_LIGNE,
	MH_ETAT_T_JAMAIS,
	MH_ETAT_T_AUCUNE_BASE,
	MH_ETAT_T_VIE_PRIVEE,
	MH_ETAT_T_LICENCE,
	MH_ETAT_T_CODE_SOURCE,
	MH_ETAT_T_LANGUE,
	MH_ETAT_T_UNITE_JOUR,
	MH_ETAT_NTEXTES
} mh_etat_texte_id;
const char *mh_etat_texte(mh_etat_langue l, mh_etat_texte_id t);

#endif
