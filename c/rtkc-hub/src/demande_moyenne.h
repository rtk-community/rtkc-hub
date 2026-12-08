/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Demande de nouvelle moyenne par la Station, PROPRE AU HUB C (décision du propriétaire du
 * 17/12/2026, contrat docs/contrat-api/23-demande-moyenne.md) : lecture du corps envoyé par la
 * Station, textes saisis, débit, droits de l'opérateur. Fonctions pures (fuzzées,
 * fuzz/fuzz_demande_moyenne.c) ; les routes sont dans routes_demande_moyenne.c.
 */
#ifndef MH_DEMANDE_MOYENNE_H
#define MH_DEMANDE_MOYENNE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "mh_auth.h"

enum {
	MH_DM_CORPS_MAX = 16384,     /* corps de la Station (octets), comme les autres écritures */
	MH_DM_COMMENTAIRE_MAX = 280, /* commentaire de la Station (octets UTF-8) */
	MH_DM_REFUS_MAX = 500,       /* motif du refus écrit par l'opérateur (octets UTF-8) */
	MH_DM_PAR_HEURE = 3,         /* demandes par heure glissante et par base */
	MH_DM_MP_MAX = 100           /* point de montage (octets) */
};

/* Motifs (liste fermée) : valeur rendue par mh_dm_lire, texte de l'API dans MH_DM_MOTIFS. */
typedef enum { MH_DM_ANTENNE_DEPLACEE, MH_DM_ANTENNE_CHANGEE, MH_DM_RECEPTEUR_CHANGE, MH_DM_AUTRE } mh_dm_motif;
extern const char *const MH_DM_MOTIFS[4];

/* Résultat de la lecture du corps. Les codes d'erreur sont ceux du contrat (23.2). */
typedef enum {
	MH_DM_OK = 0,
	MH_DM_E_TROP_GROS,    /* 413 payload_too_large */
	MH_DM_E_JSON,         /* 400 invalid_json */
	MH_DM_E_CHAMP,        /* 422 payload_fields */
	MH_DM_E_IDENTITE,     /* 403 payload_identity */
	MH_DM_E_MOTIF,        /* 422 invalid_reason */
	MH_DM_E_COMMENTAIRE,  /* 422 invalid_comment */
	MH_DM_E_MEMOIRE       /* 500 internal */
} mh_dm_err;

/* Demande lue : `commentaire` alloué (nullptr si absent ou blanc). Libérer avec mh_dm_free. */
typedef struct {
	mh_dm_motif motif;
	char *commentaire;
	size_t commentaire_len;
} mh_dm_demande;

/* Lit le corps `{"mountpoint", "reason", "comment"?}` envoyé par la Station dont le jeton vaut
 * pour la base `mp` : aucun autre champ, clés en double refusées, `mountpoint` égal à `mp`. Rend
 * MH_DM_OK et `d` rempli, ou le code d'erreur (et `d` vide). `champ` (facultatif) reçoit le nom
 * d'un champ inconnu, tronqué à 64 octets et terminé par un nul. `comment` à null : absent. */
NODISCARD mh_dm_err mh_dm_lire(const char *corps, size_t n, const char *mp, mh_dm_demande *d, char champ[65]);
void mh_dm_free(mh_dm_demande *d);

/* Code d'erreur du contrat (« invalid_json »…) et statut HTTP d'un résultat. */
const char *mh_dm_code(mh_dm_err e);
int mh_dm_statut(mh_dm_err e);

/* Texte saisi : 0 s'il est absent ou blanc (rien n'est gardé), 1 s'il est gardé tel quel (UTF-8
 * valide, au plus `max` octets, sans caractère de commande ; le saut de ligne et la tabulation
 * permis seulement si `lignes`), -1 s'il est refusé. */
NODISCARD int mh_dm_texte(const char *s, size_t n, size_t max, bool lignes);

/* Débit : `n_heure` demandes de la base dans l'heure écoulée, la plus ancienne d'entre elles faite
 * il y a `age_s` secondes. 0 si une nouvelle demande est permise, sinon le nombre de secondes à
 * attendre (1 au moins). */
NODISCARD int64_t mh_dm_attente(int64_t n_heure, int64_t age_s);

/* Accepter ou refuser : opérateur ou administrateur, jamais un compte IA. */
NODISCARD bool mh_dm_peut_decider(mh_role role, bool agent);
/* Lire les demandes d'une base : équipe, ou propriétaire de cette base ; jamais un compte IA. */
NODISCARD bool mh_dm_peut_lire(mh_role role, bool agent, bool proprietaire);

#endif
