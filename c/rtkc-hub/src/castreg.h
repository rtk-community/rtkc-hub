/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster vus du hub (Réseau › Caster : « Ports et chiffrement », « Réglages du
 * caster », « Sourcetable régénérée à … »), PROPRE AU HUB C, en lecture seule.
 *
 * Le hub ne connaît du caster que ce qu'il en règle lui-même : l'adresse et les ports où il le
 * joint (CASTER_HOST, CASTER_PORT, CASTER_ADM_PORT), l'adresse publique annoncée
 * (HUB_PUBLIC_CASTER_HOST, HUB_PUBLIC_CASTER_PORT), la façon d'écrire les mots de passe des
 * sources (CASTER_AUTH_HASH) et les fichiers qu'il écrit dans CASTER_CONFIG_DIR (sourcetable.dat,
 * source.auth, blocklist, rover.auth). Tous ces réglages sont des variables d'environnement lues au
 * démarrage : rien ne se change par l'API (pas de PUT) ; la différence avec le choix recommandé
 * dit quelle variable changer. Les réglages propres au caster (ports d'écoute, chiffrement,
 * certificat) sont dans la configuration du caster, que le hub ne lit pas.
 *
 * Heure de la dernière régénération de la sourcetable : date de modification de sourcetable.dat,
 * que le hub ne réécrit que si son contenu change (castercfg.c, write_if_changed).
 *
 * Depuis le 16/12/2026, la vue porte aussi les réglages modifiables par PUT (castreg_reglages.h :
 * ports d'écoute, certificat, versions NTRIP, mots de passe faux, double authentification, source
 * muette), l'heure du dernier rechargement réussi et le journal des changements. Chaque réglage :
 * {key, tab, current, recommended, source, editable, reason, applies, choices[{value, available,
 * reason}]} ; « reason » est un code (le texte est dans la page). « diff » : réglages différents
 * du choix recommandé quand celui-ci peut être en service sur ce hub ; « to_apply » : ceux que
 * « Prendre les choix recommandés » change (modifiables ici).
 */
#ifndef MH_CASTREG_H
#define MH_CASTREG_H

#include <jansson.h>
#include <stdint.h>
#include <time.h>

#include "castreg_reglages.h"
#include "compat.h"

#define MH_CASTREG_NFICHIERS 4

typedef struct {
	const char *nom;  /* sourcetable.dat, source.auth, blocklist, rover.auth */
	bool present;     /* fichier ordinaire lu par stat */
	time_t modifie;   /* date de modification (secondes UTC) */
	long modifie_ms;  /* millisecondes de la date de modification */
	int64_t octets;
} mh_castreg_fichier;

typedef struct {
	const char *caster_host;
	uint16_t caster_port;
	uint16_t adm_port;
	bool hashed_auth;
	const char *auth_env; /* valeur brute de CASTER_AUTH_HASH, ou nullptr (défaut du hub) */
	const char *public_host; /* ou nullptr */
	bool has_public_port;
	uint16_t public_port;
	mh_castreg_fichier fichiers[MH_CASTREG_NFICHIERS];
	/* Réglages modifiables (castreg_reglages.h). */
	mh_castreg_reglages reg;   /* gardés en base (défauts si absents) */
	bool reg_illisible;        /* valeur gardée qui n'est pas un objet JSON */
	int yaml_etat;             /* 0 : bloc lu ; voir MH_CASTREG_YAML_* */
	mh_ports ports;            /* ports d'écoute lus dans le bloc */
	const char *tls_dir;       /* dossier des fichiers du certificat (HUB_CASTER_TLS_DIR) */
	bool tls_present;          /* fullchain.pem et privkey.pem présents */
	int cert_etat;             /* 0 : date lue ; 1 : fichier absent ; 2 : illisible */
	time_t cert_expire;        /* notAfter de fullchain.pem */
	const char *mfa_env;       /* HUB_MFA : « optional » ou « required » */
	int64_t silent_env;        /* ALERT_SILENT_AFTER_S */
	bool coupure_permise;      /* HUB_CASTER_COUPURE_AUTO=1 : la coupure des sources muettes peut être choisie */
	bool detail_permis;        /* le caster.yaml en service a la place du journal détaillé */
	bool l2_permis;            /* de même pour la correction GPS L2 */
	mh_detail detail;          /* journal détaillé en vigueur : éteint une fois les 24 h passées */
	bool recharge_connu;       /* dernier rechargement réussi gardé en base */
	time_t recharge;
	long recharge_ms;
	const json_t *journal;     /* tableau des changements (emprunté), ou nullptr */
} mh_castreg_entree;

enum {
	MH_CASTREG_YAML_LU = 0,
	MH_CASTREG_YAML_NON_REGLE,  /* HUB_CASTER_YAML vide */
	MH_CASTREG_YAML_ILLISIBLE,  /* fichier absent, illisible ou trop grand */
	MH_CASTREG_YAML_BALISES,    /* balises absentes, en double ou dans le désordre */
	MH_CASTREG_YAML_TLS_DIR,    /* HUB_CASTER_TLS_DIR hors des caractères permis */
	MH_CASTREG_YAML_LECTURE,    /* bloc lu, mais le fichier ou son dossier n'est pas inscriptible
				     * par le hub (ports montrés, non modifiables) */
};
/* Code de raison (API) d'un état du fichier, ou nullptr pour MH_CASTREG_YAML_LU. */
const char *mh_castreg_yaml_raison(int etat);

/* Remplit e->fichiers depuis le dossier dir (stat, sans lire les fichiers). Un nom absent, qui
 * n'est pas un fichier ordinaire, ou un dossier illisible : present = false. */
void mh_castreg_fichiers(const char *dir, mh_castreg_entree *e);

/* Date UTC « AAAA-MM-JJTHH:MM:SS.mmmZ » ; faux si la date ne s'écrit pas. */
NODISCARD bool mh_castreg_date(time_t t, long ms, char out[32]);

/* Vue rendue par GET /api/v1/caster/settings : objet neuf, ou nullptr (mémoire). */
json_t *mh_castreg_vue(const mh_castreg_entree *e);

#endif
