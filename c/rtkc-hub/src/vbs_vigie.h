/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Vigie du VBS, PROPRE AU HUB C (chantier 19 des données de la maquette Vigie, page Réseau › VBS).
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
 * Ce fichier : fonctions pures (lecture du réglage, libellé d'une règle, copie d'une décision)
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
	/* Marge d'hystérésis de vbsd (--hysteresis-m, valeur par défaut de la version épinglée) : un
	 * rover servi reste dans sa cellule jusqu'à cette distance au-delà de la frontière. Le hub ne
	 * lit pas la valeur réelle (VBS_EXTRA_ARGS n'est passé qu'à vbsd). */
	MH_VBSV_RESERVE_M = 300,
};

/* Valeur de la clé en base (texte JSON, MH_VBSV_REGLAGE_MAX octets au plus) : {"enabled": bool}.
 * Vrai et *actif ; faux sinon (*actif inchangé). */
NODISCARD bool mh_vbsv_reglage_lire(const char *txt, size_t n, bool *actif);

/* Sens d'une règle de vbsd (« R0 » … « R5 »), en français, pour l'affichage : traduction PAR
 * RÈGLE, jamais par motif (le motif est un texte anglais libre). nullptr si la règle est inconnue. */
const char *mh_vbsv_regle_texte(const char *rule);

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

/* Distance horizontale (km) entre deux positions (degrés), sur l'ellipsoïde GRS80 : écart Est/Nord
 * dans le plan local du premier point (gnss-codec, gc_enu_delta), hauteurs nulles. Écart avec la
 * distance géodésique sous le centimètre à 12 km. NaN si une position est hors bornes. */
double mh_vbsv_distance_km(double lat1, double lon1, double lat2, double lon2);
/* Distance rendue par l'API (RGPD par défaut, AGENTS.md § 5) : arrondie à 0,1 km, pour ne pas aider
 * à situer un rover dans sa cellule. NaN reste NaN. */
double mh_vbsv_arrondi_km(double km);

/* Fenêtre du caster (bloc « vbs: » de deploy/caster/caster-vbs.yaml, celui que le caster lit) : un
 * rover du VBS dont la base la plus proche est hors de [min_km, max_km] n'est jamais présenté à
 * vbsd, le caster lui sert la base la plus proche. Lu par le hub, jamais écrit. */
typedef struct {
	char host[256];
	bool has_port, has_min, has_max, has_hyst;
	int64_t port;
	double min_km, max_km, hysteresis_m;
} mh_vbsv_fenetre;

enum { MH_VBSV_FENETRE_MAX = 16384 };

/* Lecture tolérante du premier bloc (« clé: valeur » par ligne, « - » de liste et commentaires
 * permis, clés inconnues ignorées). Vrai si min_km et max_km sont lus, finis, 0 ≤ min ≤ max ; faux
 * sinon (*f alors sans valeur sûre). Texte de MH_VBSV_FENETRE_MAX octets au plus, sans octet nul. */
NODISCARD bool mh_vbsv_fenetre_lire(const char *txt, size_t n, mh_vbsv_fenetre *f);

/* Cause du repli d'un rover présent sur le point de montage du VBS mais pas servi par vbsd.
 *   has_pos : le hub connaît sa position (GGA) ;
 *   has_near, near_km : distance à la base servie (la plus proche, servie comme NEAR) ;
 *   f : fenêtre du caster, ou nullptr si inconnue ;
 *   joignable : 1 vbsd répond, 0 ne répond pas, -1 inconnu ;
 *   decision : 1 vbsd --decide sert la cellule, 0 la refuse, -1 décision indisponible.
 * Rend le code de la cause (texte fixe) ; *why : explication en français (texte fixe). */
typedef enum {
	MH_VBSV_REPLI_SANS_POSITION,
	MH_VBSV_REPLI_FENETRE_PROCHE,
	MH_VBSV_REPLI_FENETRE_LOIN,
	MH_VBSV_REPLI_INJOIGNABLE,
	MH_VBSV_REPLI_REGLE,
	MH_VBSV_REPLI_SERVABLE,
	MH_VBSV_REPLI_INCONNUE,
	MH_VBSV_REPLI_N,
} mh_vbsv_repli;
mh_vbsv_repli mh_vbsv_repli_cause(bool has_pos, bool has_near, double near_km, const mh_vbsv_fenetre *f,
				  int joignable, int decision);
const char *mh_vbsv_repli_code(mh_vbsv_repli r);
const char *mh_vbsv_repli_texte(mh_vbsv_repli r);
/* Vrai si la réponse lue d'une connexion à vbsd (« GET / ») est bien celle d'un serveur NTRIP. */
NODISCARD bool mh_vbsv_reponse_ntrip(const char *s, size_t n);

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
