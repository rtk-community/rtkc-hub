/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement, milieu et type deviné des rovers, PROPRE AU HUB C (chantier 15 des données de la
 * maquette Vigie : pages Rovers, Carte des rovers, Modération des rovers). Fonctions pures,
 * fuzzées ; les routes sont dans routes_rovers_mouvement.c.
 *
 * Rien de nouveau n'est collecté ni gardé : tout est calculé à la lecture, pour les sessions en
 * cours seulement, à partir de ce que le hub tient déjà (position courante de la session, résumé
 * du rover tenu par mh-poller, points GGA de la dernière minute). Réglage « Mouvement et type des
 * rovers » ÉTEINT PAR DÉFAUT (données personnelles : vitesse, cap, milieu d'une personne).
 *
 *   - milieu : terre ou mer d'après les fonds de carte du hub (Natural Earth, domaine public :
 *     monde.json simplifié à 12 km, puis pays/<pays>.json à 3 km près des côtes et des
 *     frontières) ; « air » pour un rover reconnu comme drone (sa hauteur au-dessus du
 *     sol vient à part des tuiles SRTM, srtm.h) ; « inconnu » à moins de 4 km d'une côte quand
 *     le point tombe en mer, ou sans fond de carte.
 *   - type : première règle qui convient, dans une liste réglable dans le back-office (8 règles
 *     par défaut), sur la classe de mouvement du rover (rovers.c, identique au Rust), la classe
 *     dominante de la session, la qualité GGA, le milieu et la vitesse.
 *   - cap : direction entre les deux derniers points GGA de la session (un par minute).
 */
#ifndef MH_ROVER_TYPE_H
#define MH_ROVER_TYPE_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

/* ------------------------------------------------------------------ milieu */

typedef enum { MH_MILIEU_INCONNU = 0, MH_MILIEU_TERRE, MH_MILIEU_MER, MH_MILIEU_AIR, MH_MILIEU_N } mh_milieu;
const char *mh_milieu_str(mh_milieu m);
/* « terre », « mer », « air », « inconnu » → vrai et la valeur. */
NODISCARD bool mh_milieu_lire(const char *s, size_t n, mh_milieu *m);

/* Un anneau de polygone : points (lon, lat) en degrés, boîte englobante. */
typedef struct {
	double *pts; /* 2 × n réels */
	size_t n;
	double lon0, lat0, lon1, lat1;
} mh_anneau;

/* Une entité (pays, région) : tous ses anneaux, extérieurs et trous (règle pair-impair). */
typedef struct {
	char id[16];
	mh_anneau *a;
	size_t na;
	double lon0, lat0, lon1, lat1;
} mh_zone;

typedef struct {
	mh_zone *z;
	size_t n;
} mh_couche;

enum { MH_COUCHE_MAX_OCTETS = 32 * 1024 * 1024, MH_COUCHE_MAX_POINTS = 4 * 1024 * 1024 };

/* GeoJSON FeatureCollection de Polygon ou MultiPolygon (propriété `id` texte facultative). 0, ou
 * -1 (rien n'est gardé). Les coordonnées hors de [-180, 180] × [-90, 90] sont refusées. */
NODISCARD int mh_couche_lire(const char *json, size_t n, mh_couche *out);
void mh_couche_free(mh_couche *c);

/* Le point est-il dans une entité ? Distance (km, approchée) au bord le plus proche parmi les
 * entités dont la boîte élargie de `rayon_km` contient le point (sinon *d_km = INFINITY) ; ids de
 * ces entités (au plus `nmax`, dans *nid). */
void mh_couche_point(const mh_couche *c, double lat, double lon, double rayon_km, bool *dedans, double *d_km,
		     const char **ids, size_t nmax, size_t *nid);

/* Couche fine d'un pays (pays/<id>.json), ou nullptr si absente. */
typedef const mh_couche *(*mh_couche_pays_fn)(const char *id, void *arg);

enum { MH_MILIEU_RAYON_MONDE_KM = 15, MH_MILIEU_BORD_PAYS_KM = 4 };

/* Terre ou mer (jamais « air » : voir mh_type_deviner). `marge_km` : précision du fond retenu ;
 * `source` : « monde », « pays » ou « aucune ». */
mh_milieu mh_milieu_sol(const mh_couche *monde, mh_couche_pays_fn pays, void *arg, double lat, double lon,
			double *marge_km, const char **source);

/* ------------------------------------------------------------------ cap */

/* Cap initial (degrés, 0 à 360 exclu, 0 = nord, sens des aiguilles d'une montre) de (lat1, lon1)
 * vers (lat2, lon2). */
double mh_cap_deg(double lat1, double lon1, double lat2, double lon2);

/* ------------------------------------------------------------------ règles du type */

enum { MH_TYPE_REGLES_MAX = 16, MH_TYPE_KIND_MAX = 24, MH_TYPE_LABEL_MAX = 64, MH_TYPE_JSON_MAX = 16384 };

typedef struct {
	char kind[MH_TYPE_KIND_MAX];   /* [a-z0-9_], 1 à 23 octets */
	char label[MH_TYPE_LABEL_MAX]; /* UTF-8, 1 à 63 octets, sans caractère de commande */
	uint32_t classes;              /* bits des classes de rovers.h (0 : toutes) */
	uint32_t dominantes;           /* idem pour la classe dominante de la session */
	uint32_t milieux;              /* bits de mh_milieu (0 : tous) */
	uint32_t qualites;             /* bits 0 à 9 de la qualité GGA (0 : toutes) */
	bool has_vmin, has_vmax;
	double vmin_kmh, vmax_kmh;
} mh_type_regle;

typedef struct {
	mh_type_regle r[MH_TYPE_REGLES_MAX];
	size_t n;
} mh_type_regles;

/* Règles par défaut (8), en JSON (forme de mh_type_regles_lire). */
extern const char MH_TYPE_REGLES_DEFAUT[];

/* Lit {"rules": [ {kind, label, when: {class, dominant_class, medium, quality, speed_min_kmh,
 * speed_max_kmh}} ]} (1 à 16 règles ; clé inconnue refusée). 0, ou -1 et la raison dans `err`. */
NODISCARD int mh_type_regles_lire(const char *json, size_t n, mh_type_regles *out, char *err, size_t el);
/* Écrit les règles en JSON (même forme). 0 ou -1. */
NODISCARD int mh_type_regles_json(const mh_type_regles *r, mh_buf *out);

typedef struct {
	int classe, dominante; /* mh_rv_class ; -1 : inconnue */
	bool has_q, has_v;
	int qualite;
	double v_kmh;
	mh_milieu milieu;
} mh_type_entree;

/* Classe de rovers.h d'après son nom (« inconnu », « statique »…), ou -1. */
int mh_type_classe(const char *s);

/* Indice de la première règle qui convient, ou -1 (type « inconnu »). */
int mh_type_deviner(const mh_type_regles *r, const mh_type_entree *e);

/* ------------------------------------------------------------------ CSV */

/* Champ CSV : entre guillemets s'il contient « , », « " », un retour à la ligne, ou commence par
 * « = + - @ » ou une tabulation (alors précédé d'une apostrophe : jamais pris pour une formule). */
void mh_csv_champ(const char *s, size_t n, mh_buf *out);

#endif
