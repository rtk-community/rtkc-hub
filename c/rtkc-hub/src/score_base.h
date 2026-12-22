/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Score de qualité d'une base muette, PROPRE AU HUB C (correctif : docs/hub-c/score-base-muette.md).
 *
 * Le score santé (bases.health_score) est écrit par mh-qc à chaque fenêtre analysée ; quand la base
 * se tait, plus rien ne l'écrit et l'ancien chiffre restait affiché comme s'il était actuel. Règle :
 *
 *   - muette     : aucune donnée depuis MH_SCORE_MUETTE_S secondes ou plus (bases.last_seen_at,
 *                  tenu par mh-poller tant que la source est sur le caster et par mh-qc quand une
 *                  trame arrive), ou jamais de donnée. Même seuil que la page Signal des bases
 *                  (« muette » quand la dernière minute analysée a 5 minutes ou plus) et que la
 *                  moyenne du réseau (qc_score_avg, 5 dernières minutes) ;
 *   - ancien     : la base n'est pas muette mais le score n'a pas été recalculé depuis
 *                  MH_SCORE_MUETTE_S secondes ou plus (contrôle qualité arrêté) ;
 *   - actuel     : score présent, donnée et score de moins de MH_SCORE_MUETTE_S secondes ;
 *   - sans_score : la base n'a pas de score (rien à cacher ; on ne dit rien de plus).
 *
 * Muette ou ancien : le score rendu devient null (jamais un nombre « actuel ») ; le dernier score
 * connu reste lisible à part (« dernier_score », « dernier_score_at »), avec, pour une base
 * muette, la durée du silence (« silence_s », null si aucune donnée n'a jamais été reçue) et la
 * date de la dernière donnée (« derniere_donnee »). Chaque objet annoté porte « score_etat ».
 */
#ifndef MH_SCORE_BASE_H
#define MH_SCORE_BASE_H

#include <stdint.h>

#include <jansson.h>

#include "compat.h"

/* Silence (en secondes) à partir duquel une base est muette : 5 minutes, comme Signal des bases. */
#define MH_SCORE_MUETTE_S 300

typedef enum {
	MH_SCORE_ACTUEL,
	MH_SCORE_SANS,
	MH_SCORE_MUETTE,
	MH_SCORE_ANCIEN,
} mh_score_etat;

/* Ce que le hub sait d'une base, à l'instant de la lecture (âges en secondes, horloge de la base). */
typedef struct {
	bool a_score; /* bases.health_score non null */
	bool vu; /* bases.last_seen_at non null */
	int64_t silence_s; /* maintenant − last_seen_at (si vu) */
	bool qc; /* bases.last_qc_at non null */
	int64_t qc_age_s; /* maintenant − last_qc_at (si qc) */
} mh_score_entree;

/* La règle ci-dessus. Un âge négatif (horloges décalées) compte comme 0. */
mh_score_etat mh_score_regle(const mh_score_entree *e);
/* « actuel », « sans_score », « muette », « ancien ». */
const char *mh_score_etat_nom(mh_score_etat e);

/*
 * Annote l'objet `o` (une base : « mountpoint » et la clé du score `cle`, « health_score » ou
 * « score ») d'après `releve`, l'objet rendu par la requête MH_SCORE_RELEVE_SQL (point de montage →
 * {"vu", "qc", "silence_s", "qc_age_s"}). Objet sans point de montage, ou base absente du relevé :
 * rien n'est changé (0). 0, ou -1 (mémoire).
 */
NODISCARD int mh_score_annoter(json_t *o, const char *cle, const json_t *releve);
/* Même annotation quand les âges sont déjà connus (mode démonstration : bases fictives, absentes de
 * la table bases) : `e` sans a_score (lu dans `o`), `vu` et `qc` les dates (texte, ou null). */
NODISCARD int mh_score_annoter_ages(json_t *o, const char *cle, mh_score_entree e, const json_t *vu, const json_t *qc);
/* Chaque objet du tableau `a` (les autres valeurs sont laissées). 0, ou -1 (mémoire). */
NODISCARD int mh_score_annoter_tableau(json_t *a, const char *cle, const json_t *releve);
/* Carte des rovers (GeoJSON) : les « properties » des points « kind » = « base », clé « score ». */
NODISCARD int mh_score_annoter_carte(json_t *fc, const json_t *releve);

/* Relevé de toutes les bases (ou d'une seule, $1 non null), horloge de PostgreSQL. */
#define MH_SCORE_RELEVE_SQL                                                                                        \
	"SELECT COALESCE(json_object_agg(mountpoint, json_build_object('vu', last_seen_at, 'qc', last_qc_at,\n"     \
	"         'silence_s', floor(extract(epoch FROM now() - last_seen_at))::bigint,\n"                            \
	"         'qc_age_s', floor(extract(epoch FROM now() - last_qc_at))::bigint)), '{}'::json)\n"                \
	"  FROM bases WHERE $1::text IS NULL OR mountpoint = $1"

/* Forme de la réponse à annoter. */
typedef enum {
	MH_SCORE_TABLEAU, /* tableau de bases (GET /api/v1/monitoring), clé « health_score » */
	MH_SCORE_ITEMS, /* objet dont « items » est le tableau (GET /api/v1/bases), « health_score » */
	MH_SCORE_OBJET, /* une base (GET /api/v1/bases/{mp}), « health_score » */
	MH_SCORE_CARTE, /* carte des rovers (GET /api/v1/rovers/map), « score » des points de base */
} mh_score_forme;

typedef struct mh_ctx mh_ctx;
typedef struct mh_db mh_db;
/*
 * Lit le relevé (toutes les bases, ou `mp` seule si non nul) et annote `v` selon sa forme, puis
 * répond 200 avec `v`. Échec (base, mémoire) : erreur 500 écrite. `v` est toujours rendu (libéré).
 */
void mh_score_repondre(mh_ctx *c, mh_db *db, json_t *v, mh_score_forme forme, const char *mp);

#endif
