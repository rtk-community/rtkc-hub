/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du contrôle de bascule (deploy/bascule/controle-bascule.sh), PROPRE AU HUB C : sans
 * base ni migration, sur le fichier « $MH_BASCULE_DIR/reglages.conf » que le script lit. Le hub
 * ne lance jamais le script, ne lit aucun relevé et n'en supprime aucun : il montre les réglages,
 * les enregistre, et donne la liste des relevés (nom et date) du dossier « releves ».
 *
 * Format du fichier (le même, règle pour règle, que lire_reglages du script) : 4096 octets au
 * plus ; une « clé=valeur » par ligne ; lignes vides et lignes « # » ignorées ; clé inconnue,
 * valeur hors bornes, retour chariot ou octet nul : fichier refusé en entier. Une clé répétée
 * garde sa dernière valeur. Les nombres s'écrivent en chiffres, sans signe ni zéro de tête.
 *
 *   actif=oui|non               non : le script refuse de travailler (éteint par défaut)
 *   facteur_docker=1..20        place exigée côté Docker, en fois la taille de la base
 *   facteur_sauvegardes=1..20   place exigée côté sauvegardes
 *   reserve_mo=0..1048576       réserve fixe côté Docker (images, code)
 *   seuil_disque_pct=50..99     remplissage du disque à ne pas dépasser après l'opération
 *   conservation_jours=1..182   durée de garde des relevés : 6 mois au plus (jamais 183), borne stricte
 *   lignes_max_empreinte=0..999999999999   0 : empreinte de toutes les tables
 *   tables_prevues=a,b          tables dont une différence est prévue (32 noms au plus)
 */
#ifndef MH_BASCULE_H
#define MH_BASCULE_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

enum {
	MH_BASC_FICHIER_MAX = 4096,
	MH_BASC_NOM_MAX = 63,      /* nom de table : [a-z_][a-z0-9_]{0,62} */
	MH_BASC_TABLES_N = 32,
	MH_BASC_TABLES_MAX = 2048, /* 32 noms de 63 octets, 31 virgules, le zéro */
	MH_BASC_FACTEUR_MAX = 20,
	MH_BASC_RESERVE_MAX = 1048576,
	MH_BASC_SEUIL_MIN = 50,
	MH_BASC_SEUIL_MAX = 99,
	MH_BASC_CONSERVATION_MAX = 182, /* 6 mois, jamais 183 : décision D1 du 08/12/2026 */
	MH_BASC_RELEVE_NOM_MAX = 96,
	MH_BASC_RELEVES_MAX = 200, /* relevés rendus par la route ; le total est donné à part */
};
#define MH_BASC_LIGNES_MAX ((int64_t)999999999999)
#define MH_BASC_FICHIER "reglages.conf"
#define MH_BASC_RELEVES "releves"

typedef struct {
	bool actif;
	int64_t facteur_docker;
	int64_t facteur_sauvegardes;
	int64_t reserve_mo;
	int64_t seuil_disque_pct;
	int64_t conservation_jours;
	int64_t lignes_max_empreinte;
	char tables_prevues[MH_BASC_TABLES_MAX]; /* « a,b », vide permis */
} mh_bascule;

typedef struct {
	char nom[MH_BASC_RELEVE_NOM_MAX]; /* « releve-AAAAMMJJTHHMMSSZ-etiquette.txt » */
	int64_t cree;                     /* secondes UTC, lues dans le nom */
	bool perime;                      /* plus vieux que la conservation, à la seconde */
} mh_basc_releve;

/* Choix recommandés : éteint, Docker 5 fois la base, sauvegardes 2 fois, réserve 9 000 Mo,
 * seuil 90 %, conservation 182 jours, toutes les tables, « _sqlx_migrations » prévue. */
void mh_basc_defauts(mh_bascule *r);
/* nullptr si les valeurs sont dans les bornes, sinon le message (en français) du refus. Pur. */
NODISCARD const char *mh_basc_valider(const mh_bascule *r);
/* Liste « a,b » de noms de tables (vide permise, 32 noms au plus, sans virgule en trop). Pur. */
NODISCARD bool mh_basc_tables_valides(const char *s, size_t n);
/* Lit le texte d'un fichier de réglages, en partant des choix recommandés. 0, ou -1 et le
 * message dans `err`. Pur. */
NODISCARD int mh_basc_analyser(const char *texte, size_t n, mh_bascule *out, char *err, size_t el);
/* Texte du fichier pour ces réglages (relu à l'identique par mh_basc_analyser et par le
 * script). 0, ou -1 (erreur collante de `out`). */
NODISCARD int mh_basc_texte(const mh_bascule *r, mh_buf *out);
/* Réglages du dossier ; fichier absent : choix recommandés. 0, ou -1 et le message. */
NODISCARD int mh_basc_lire(const char *dir, mh_bascule *out, char *err, size_t el);
/* Écrit le fichier (0600) à côté puis le renomme : jamais un fichier à moitié écrit. Le dossier
 * est créé (0700) s'il manque. 0, ou -1 et le message. */
NODISCARD int mh_basc_enregistrer(const char *dir, const mh_bascule *r, char *err, size_t el);
/* Vrai si le fichier pourrait être écrit (dossier présent et inscriptible, ou à créer dans un
 * dossier inscriptible). */
NODISCARD bool mh_basc_inscriptible(const char *dir);
/* Date UTC lue dans un nom de relevé ; faux si le nom n'a pas la forme attendue. Pur. */
NODISCARD bool mh_basc_date_releve(const char *nom, int64_t *out);
/* Relevés du dossier « releves », du plus récent au plus ancien : `max` au plus dans `v`, leur
 * nombre dans `n`, le nombre de tous les relevés dans `total` et de ceux qui dépassent la
 * conservation dans `perimes`. Dossier absent : aucun relevé. 0, ou -1 et le message. */
NODISCARD int mh_basc_releves(const char *dir, int64_t maintenant, int64_t conservation_jours, mh_basc_releve *v,
			      size_t max, size_t *n, size_t *total, size_t *perimes, char *err, size_t el);

#endif
