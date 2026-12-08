/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Forme et surface des tuiles de vbsd par zone (option --zones de vbsd, patch de la PR #371),
 * PROPRE AU HUB C. Écrit en salle blanche à partir de la seule fiche d'interface de vbsd
 * (§ 3 bis), sans lecture du code de vbsd ni du patch.
 *
 * Le hub écrit le fichier de zones (« zones.txt » du dossier des fichiers de vbsd) au format de
 * la fiche, après l'avoir validé avec les mêmes règles :
 *
 *   zone NOM FORME SURFACE box LAT_S LON_W LAT_N LON_E
 *   zone NOM FORME SURFACE polygon LAT1 LON1 LAT2 LON2 LAT3 LON3 [...]
 *
 * vbsd ne relit pas ce fichier au SIGHUP : il ne prend effet qu'au redémarrage de vbsd. Au
 * démarrage, le conteneur de vbsd (deploy/vbsd/entrypoint.sh) l'essaie (« vbsd --zones …
 * --decide »), puis le copie dans son dossier du binaire (« zones-en-service.txt », lu ici en
 * lecture seule) et lance vbsd avec : c'est cette copie, et elle seule, que le hub passe à ses
 * propres appels de « vbsd --decide », pour décider comme le service.
 */
#ifndef MH_VBS_ZONES_H
#define MH_VBS_ZONES_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#define MH_VBSZ_CLE "vbs:zones"
#define MH_VBSZ_FICHIER "zones.txt"
#define MH_VBSZ_EN_SERVICE "zones-en-service.txt"

/* Bornes de la fiche (§ 3 bis, « Le fichier »). */
enum {
	MH_VBSZ_NOM_MAX = 16,
	MH_VBSZ_SURFACE_MIN = 25,
	MH_VBSZ_SURFACE_MAX = 2500,
	MH_VBSZ_ZONES_MAX = 64,
	MH_VBSZ_SOMMETS_MAX = 256,
	MH_VBSZ_SOMMETS_TOTAL = 4096,
	MH_VBSZ_LIGNE_MAX = 8191,
	MH_VBSZ_FICHIER_MAX = 1024 * 1024,
	MH_VBSZ_TUILE_MAX = 64, /* la fiche dit 31, mais 16 + 7 + 9 = 32 : borne large, la forme décide */
	MH_VBSZ_REGLAGE_MAX = 512 * 1024, /* octets de la valeur du réglage en base, au plus */
};

typedef struct {
	char nom[MH_VBSZ_NOM_MAX + 1];
	bool carre;	/* false : hexagones */
	int surface;	/* km² par tuile */
	bool polygone;	/* false : rectangle (box) */
	size_t n;	/* sommets : 2 coins pour box, 3 à 256 pour polygon (sans le sommet répété) */
	double *lat, *lon;
} mh_vbsz_zone;

typedef struct {
	mh_vbsz_zone *v;
	size_t n;
} mh_vbsz_zones;

void mh_vbsz_free(mh_vbsz_zones *z);

/* Lit et valide un fichier de zones (règles de la fiche). 0 : lu, dans `z` (à libérer) ; -1 :
 * refusé, raison en français dans err (« ligne N : … », ou sans ligne pour tout le fichier), et
 * `z` vide. */
NODISCARD int mh_vbsz_lire(const char *txt, size_t n, mh_vbsz_zones *z, char *err, size_t el);

/* Texte du fichier (une ligne par zone, coordonnées à 7 décimales, auxquelles mh_vbsz_lire les a
 * déjà arrondies : relu, il redonne les mêmes zones et le même texte), alloué (malloc), ou nullptr. */
char *mh_vbsz_texte(const mh_vbsz_zones *z);

/* Zones du corps d'une requête ou du réglage : tableau d'objets {name, shape ("hex"|"square"),
 * area_km2, box: [lat_s, lon_w, lat_n, lon_e]} ou {…, polygon: [[lat, lon], …]}, sans autre clé.
 * Validées en écrivant puis en relisant le fichier (mêmes règles que vbsd). 0 ou -1 (err). */
NODISCARD int mh_vbsz_depuis_json(const json_t *a, mh_vbsz_zones *z, char *err, size_t el);
/* Le même tableau, depuis des zones lues. */
json_t *mh_vbsz_json(const mh_vbsz_zones *z);

/* Nom d'une tuile de zone : « NOM-<H|T>SURFACE-<ligne>C<colonne> ». */
typedef struct {
	char nom[MH_VBSZ_NOM_MAX + 1];
	bool carre;
	int surface;
} mh_vbsz_tuile;
NODISCARD bool mh_vbsz_tuile_lire(const char *tile, mh_vbsz_tuile *t);

/* Première ligne de « vbsd --decide » avec --zones, pour une tuile de zone :
 * « tile NOM_TUILE staid N centre LAT LON h H m zone NOM hex|square SURFACE km2 ». Vrai si le
 * suffixe « zone … km2 » est là et lisible. */
NODISCARD bool mh_vbsz_decide_zone(const char *out, size_t n, mh_vbsz_tuile *t);

#endif
