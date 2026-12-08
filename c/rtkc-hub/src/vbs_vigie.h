/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Vigie du VBS, PROPRE AU HUB C (réglage de la page Réseau › VBS).
 *
 * Écrit en salle blanche à partir de la fiche d'interface de vbsd (ce que vbsd montre à
 * l'extérieur), sans lecture du code de vbsd. Le hub ne modifie pas vbsd : il appelle
 * `vbsd --decide LAT LON` (déjà employé pour la couverture, vbs.c) et lit ses propres tables.
 *
 * Réglage du back-office « Vigie du VBS » (table `settings`, clé « vbs:vigie », {"enabled": bool}),
 * ÉTEINT PAR DÉFAUT : il lance des programmes vbsd et se sert de la position des rovers (déjà
 * gardée par le hub pendant la session). Rien n'est rangé en base : les décisions de vbsd sont
 * gardées en mémoire (cache borné, MH_VBSV_CACHE_MAX entrées, MH_VBSV_TTL_S secondes au plus,
 * invalidé dès que les fichiers de vbsd changent) ; éteindre le réglage vide ce cache.
 *
 * Ce fichier : fonctions pures (lecture du réglage, copie d'une décision)
 * et le cache, partagé par les fils du serveur (verrou). Les routes sont dans routes_vbs_vigie.c.
 */
#ifndef MH_VBS_VIGIE_H
#define MH_VBS_VIGIE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "vbs.h"

#define MH_VBSV_CLE "vbs:vigie"
enum {
	MH_VBSV_REGLAGE_MAX = 256, /* octets de la valeur du réglage */
	MH_VBSV_CACHE_MAX = 256,   /* décisions gardées en mémoire */
	MH_VBSV_TTL_S = 300,	   /* durée de vie d'une décision gardée */
	MH_VBSV_TEXTE_MAX = 512,   /* octets gardés du motif (UTF-8 coupé à un caractère entier) */
};

/* Valeur de la clé en base (texte JSON, MH_VBSV_REGLAGE_MAX octets au plus) : {"enabled": bool}.
 * Vrai et *actif ; faux sinon (*actif inchangé). */
NODISCARD bool mh_vbsv_reglage_lire(const char *txt, size_t n, bool *actif);

/* Décision de vbsd pour une position, telle que gardée par le hub. Textes alloués. */
typedef struct {
	char *tile, *rule, *reason;
	bool served, has_staid, has_centre, has_nearest;
	int64_t staid;
	double clat, clon, nearest_km;
} mh_vbsv_cell;

void mh_vbsv_cell_free(mh_vbsv_cell *c);
/* Copie d'une décision lue par mh_vbs_parse_decide : 0, ou -1 (mémoire, ou décision sans nom de
 * cellule : `tile` vide). Le motif est coupé à MH_VBSV_TEXTE_MAX octets, à un caractère entier. */
NODISCARD int mh_vbsv_cell_from_decision(const mh_vbs_decision *d, mh_vbsv_cell *out);
NODISCARD int mh_vbsv_cell_copy(const mh_vbsv_cell *src, mh_vbsv_cell *out);

/* Génération des fichiers de vbsd : une décision gardée ne vaut que pour les mêmes fichiers
 * (date, taille, inœud de base_cache.json et coordinates.json) et la même forme de cellules. */
typedef struct {
	int64_t v[9];
} mh_vbsv_gen;

/* Cache : clé = position telle que passée à vbsd (degrés, 6 décimales). */
NODISCARD bool mh_vbsv_cache_get(double lat, double lon, const mh_vbsv_gen *g, int64_t now_ms, mh_vbsv_cell *out);
/* Époque du cache : avancée par chaque mh_vbsv_cache_clear. Une requête la lit AVANT de vérifier que
 * la vigie est allumée, et la rend à mh_vbsv_cache_put : une décision prise par une requête commencée
 * avant une extinction n'est pas remise dans le cache vidé. */
uint64_t mh_vbsv_cache_epoque(void);
/* Range une copie si `epoque` est encore celle du cache ; la plus ancienne entrée part quand le cache
 * est plein. 0 rangée, 1 non rangée (cache vidé depuis la lecture de l'époque), -1 (mémoire). */
NODISCARD int mh_vbsv_cache_put(uint64_t epoque, double lat, double lon, const mh_vbsv_gen *g, int64_t now_ms,
				const mh_vbsv_cell *c);
/* Vide le cache et avance son époque ; rend le nombre d'entrées effacées. */
size_t mh_vbsv_cache_clear(void);
size_t mh_vbsv_cache_count(void);

#endif
