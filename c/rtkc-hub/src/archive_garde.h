/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Enregistrement des mesures des bases (archive RTCM, archive.h) : réglage, place prise et
 * effacement, PROPRE AU HUB C. Sans base de données (voir archive_reglage.h pour la lecture).
 *
 * Réglage de Vigie, clé « bases:enregistrement » : {"actif": bool, "jours": N}. Il l'emporte sur
 * HUB_ARCHIVE_DAYS ; sans lui, la variable garde son effet exact (0 : rien d'écrit ni d'effacé).
 * Arrêté, « jours » reste la durée de garde : le ménage continue jusqu'au dernier fichier. Réglage
 * illisible : rien n'est écrit ni effacé.
 */
#ifndef MH_ARCHIVE_GARDE_H
#define MH_ARCHIVE_GARDE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

#define MH_ARCHIVE_CLE "bases:enregistrement"
/* Bases dont les mesures ne s'écrivent plus, {"suspendues": [bases], "en_echec": [bases], "sans_disque":
 * [bases]} : écrit par mh-qc (réserve du disque, disque_reserve.h ; échec d'écriture ; disque à part qui
 * manque, disque_separe.h), absent quand tout s'écrit. */
#define MH_ARCHIVE_CLE_ETAT "bases:enregistrement:etat"
enum { MH_ECRITURE_OK, MH_ECRITURE_SUSPENDUE, MH_ECRITURE_ECHEC, MH_ECRITURE_SANS_DISQUE, MH_ECRITURE_N };
enum { MH_ARCHIVE_JOURS_MAX = 3650, MH_ARCHIVE_JOURS_PROPOSES = 7, MH_ARCHIVE_REGLAGE_MAX = 256 };

typedef struct {
	int64_t jours; /* enregistrement : jours gardés ; 0 = arrêté */
	int64_t garde; /* ménage : jours gardés, aussi à l'arrêt ; 0 = aucun ménage */
	bool reglage;  /* le réglage de Vigie existe */
	bool illisible;
} mh_arch_reglage;

/* `txt` : valeur de la clé, nullptr si elle est absente ; `env` : HUB_ARCHIVE_DAYS. */
void mh_archive_resoudre(const char *txt, int64_t env, mh_arch_reglage *out);

/* Un jour (AAAAMMJJ) de l'archive d'une base. */
typedef struct {
	char jour[9];
	uint64_t octets;
} mh_arch_jour;

/* Place prise par une base. Les heures closes depuis plus de 3 h donnent la place d'une journée. */
typedef struct {
	char mp[65];
	uint64_t octets, octets_clos;
	size_t heures_closes;
	mh_arch_jour *jours; /* du plus ancien au plus récent */
	size_t n;
} mh_arch_place;

/* Place d'une journée entière de cette base ; 0 si aucune heure close n'est gardée. */
uint64_t mh_archive_par_jour(const mh_arch_place *p);

/* Tant qu'aucune heure close n'a donné la place d'une journée : 1 Hz, quatre constellations, sans compression. */
#define MH_ARCHIVE_PAR_JOUR_ESTIME 145000000

/* Ce que l'enregistrement demandera au disque. */
typedef struct {
	uint64_t par_jour; /* toutes les bases enregistrées, d'après la moyenne mesurée */
	bool estime;	   /* rien de mesuré encore */
	int64_t jours;	   /* avant l'arrêt sous la réserve ; -1 : la durée réglée tient */
} mh_arch_prevision;

/* `bases` enregistrées, `jours` gardés ; `libre` et `reserve` : disque de l'archive. Les jours au-delà de la
 * durée s'effacent à mesure que d'autres s'écrivent : seul ce qui manque encore à la durée prend de la place. */
void mh_archive_prevoir(const mh_arch_place *p, size_t n, size_t bases, int64_t jours, uint64_t libre, uint64_t reserve,
			mh_arch_prevision *out);

/* Place des bases de `dir` (de `mp` seule s'il est donné), triées par nom ; seuls les dossiers
 * <base>/AAAAMMJJ comptent, sans suivre de lien. 0 (tableau à libérer), ou -1 (mémoire). */
NODISCARD int mh_archive_places(const char *dir, const char *mp, int64_t now_s, mh_arch_place **out, size_t *n);
void mh_archive_places_free(mh_arch_place *p, size_t n);

/* Efface les jours gardés de `mp`, ou de toutes les bases (nullptr). Ne suit aucun lien, laisse les
 * travaux des rovers (_jobs) et tout ce qui n'est pas <base>/AAAAMMJJ/<fichier>. Octets rendus dans
 * *octets. 0, ou -1 si quelque chose n'a pas pu être effacé. */
NODISCARD int mh_archive_effacer(const char *dir, const char *mp, uint64_t *octets);

/* Mesures d'un levé absolu : <SURVEY_DIR>/leve-<id>-<base>.rtcm (ppp_live.c), hors du réglage. */
typedef struct {
	int64_t id;
	char mp[65];
	uint64_t octets;
} mh_arch_leve;

/* Fichiers des levés de `dir` (de `mp` seule s'il est donné), sans suivre de lien. Dossier absent :
 * aucun. 0 (tableau à libérer par free), ou -1 (mémoire). */
NODISCARD int mh_archive_leves(const char *dir, const char *mp, mh_arch_leve **out, size_t *n);
/* Efface le fichier d'un levé rendu par mh_archive_leves. 0 (absent compris), ou -1. */
NODISCARD int mh_archive_leve_effacer(const char *dir, const mh_arch_leve *l);

#endif
