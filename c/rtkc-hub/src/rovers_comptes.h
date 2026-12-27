/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Comptes des rovers gérés par le hub C (décision du propriétaire du 15/12/2026), partie pure :
 * contrôles des entrées, empreinte du mot de passe, fichier des comptes du caster (rover.auth).
 * Sans base ni réseau : essayé par tests/test_rovers_comptes.c, fuzzé par
 * fuzz/fuzz_rovers_comptes.c.
 *
 * Par défaut, accès ouvert comme sur Centipède : aucun compte, aucune base réservée, le fichier
 * rendu est « public:* » et le caster sert tout le monde, avec ou sans identifiants. Les comptes
 * ne comptent que pour les bases réservées (une par une, ou tout le réseau).
 */
#ifndef MH_ROVERS_COMPTES_H
#define MH_ROVERS_COMPTES_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

enum {
	MH_RC_NOM_MAX = 64,       /* octets d'un identifiant */
	MH_RC_MDP_MIN = 8,        /* octets d'un mot de passe */
	MH_RC_MDP_MAX = 128,
	MH_RC_SESSIONS_MAX = 1000,
	MH_RC_DROITS_MAX = 500,   /* points de montage d'un compte, ou réservés */
	MH_RC_LIGNE_MAX = 8192,   /* octets d'une ligne lue par le caster, fin de ligne comprise */
	MH_RC_TOURS = 20000,      /* tours de SHA-512 crypt des empreintes écrites */
	MH_RC_EMPREINTE_MAX = 128, /* « $6$rounds=20000$ » + 16 + « $ » + 86 + nul : 121 */
	MH_RC_MDP_GENERE = 20,    /* caractères d'un mot de passe tiré au sort */
	MH_RC_SERVICE_MDP_MIN = 20, /* octets du mot de passe du compte de service */
	MH_RC_USAGE_MIN = 30,     /* jours des totaux d'usage par jour, une fois allumés */
	MH_RC_USAGE_MAX = 730,
	MH_RC_USAGE_DEFAUT = 365,
};

/* Compte de service des services internes du hub (QC, sondes, VBS, Ginan), ajouté à rover.auth
 * quand NTRIP_SERVICE_PASSWORD est donné : droit sur tous les points de montage, sans limite de
 * sessions. Nom réservé : aucun compte de rover ne peut le prendre. */
#define MH_RC_SERVICE "hub-services"

/* Identifiant : 1 à 64 octets parmi lettres ASCII, chiffres et « . _ @ + - » (jamais « : »,
 * espace ni caractère de contrôle : interdits par le format du caster). */
NODISCARD bool mh_rc_nom_ok(const char *s, size_t n);
/* Mot de passe : 8 à 128 octets, sans caractère de contrôle (< 0x20, 0x7F). « : » permis (NTRIP
 * coupe au premier « : », qui est celui de l'identifiant). */
NODISCARD bool mh_rc_mdp_ok(const char *s, size_t n);
/* Empreinte « $6$rounds=20000$<sel de 16>$<86> » d'un mot de passe, sel tiré par RAND_bytes :
 * 0, ou -1 (aléa ou calcul impossible). */
NODISCARD int mh_rc_empreinte(const char *mdp, size_t n, char out[MH_RC_EMPREINTE_MAX]);
/* Même forme qu'une empreinte écrite par mh_rc_empreinte (« $6$rounds=N$sel$86 », N de 1 000 à
 * 100 000, sel de 1 à 16 caractères de l'alphabet de crypt) : ce que le caster accepte. */
NODISCARD bool mh_rc_empreinte_ok(const char *s, size_t n);
/* Le mot de passe correspond-il à l'empreinte (comparaison en temps constant) ? Empreinte d'une
 * autre forme : faux. */
NODISCARD bool mh_rc_verifier(const char *mdp, size_t n, const char *empreinte);
/* Empreinte du compte de service : même forme, sel tiré de l'identifiant seul (SHA-256), pour que
 * rover.auth ne change pas à chaque passage. Le mot de passe doit être long et tiré au sort
 * (deploy/install.sh : 32 caractères) : MH_RC_SERVICE_MDP_MIN octets au moins, sinon -1. */
NODISCARD int mh_rc_empreinte_service(const char *nom, const char *mdp, size_t n, char out[MH_RC_EMPREINTE_MAX]);
/* Mot de passe tiré au sort (RAND_bytes), MH_RC_MDP_GENERE caractères sans ambiguïté de lecture :
 * 0 ou -1. */
NODISCARD int mh_rc_generer(char out[MH_RC_MDP_GENERE + 1]);

typedef struct {
	const char *nom;
	const char *empreinte;
	int sessions; /* -1 sans limite, 0 refusé (suspendu ou expiré), 1 à 1000 */
	bool service; /* lecture interne du contrôle qualité */
	bool tous;    /* droit sur tous les points de montage */
	const char *const *droits; /* points de montage, triés, sans doublon */
	size_t nd;
} mh_rc_compte;

/* Fichier des comptes du caster (rover_auth_file du caster C23, ligne « public ») :
 *   - `reserve_tout` : aucun point public, tout rover doit présenter un compte ;
 *   - sinon « public:* » moins les points de `reserves` (groupes « reservees », « reservees2 »…) ;
 * puis une ligne « user » par compte valide (ordre donné), les autres sautés (comptés dans
 * *sautes si non nul). Les points de montage illisibles sont sautés. */
void mh_rc_rendre(const mh_rc_compte *v, size_t n, const char *const *reserves, size_t nr, bool reserve_tout,
		  mh_buf *out, size_t *sautes);
void mh_rc_rendre_attente(const mh_rc_compte *v, size_t n, const char *const *reserves, size_t nr, bool reserve_tout, size_t groupes,
		  mh_buf *out, size_t *sautes);

/* Durée de conservation des totaux d'usage par jour, en jours : 0 quand le réglage est éteint
 * (défaut : rien n'est gardé) ; allumé (`actif`), `jours` de 30 à 730, 365 si absent (`jours` = 0) ;
 * hors bornes : -1. */
NODISCARD int mh_rc_usage_jours(bool actif, int64_t jours);

/* Durée du journal des connexions par compte (U2), en jours : 7 par défaut ; allongée par
 * l'administrateur (`etendu`) à `jours`, de 8 à 365 ; hors bornes : -1. */
NODISCARD int mh_rc_journal_jours(bool etendu, int64_t jours);

#endif
