/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub (docs/hub-c/ia-interne.md) : des mesures aux faits. Chaque fait vaut oui, non ou inconnu,
 * selon les tableaux du protocole (docs/hub-c/ia-interne-protocole.md, § 5) ; les seuils sont ceux que le hub
 * applique déjà. Fonctions pures : ni base de données, ni réseau, ni horloge. Aucune cause ici : c'est
 * interne_causes.h.
 */
#ifndef MH_INTERNE_FAITS_H
#define MH_INTERNE_FAITS_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "interne_dossiers.h"

typedef enum { MH_ITN_INCONNU, MH_ITN_NON, MH_ITN_OUI } mh_interne_trois;

/* Une mesure, ou rien. Des entiers : secondes, millisecondes, millimètres, pour mille. */
typedef struct {
	bool la;
	int64_t v;
} mh_interne_nombre;

/* Dernier état mesuré des corrections (vigie_reception_jour.etat, migration 0197). */
typedef enum {
	MH_ITN_R_INCONNU,
	MH_ITN_R_OK,
	MH_ITN_R_IRREGULIER,
	MH_ITN_R_FIGE,
	MH_ITN_R_SILENCE,
	MH_ITN_R_PERTES,
	MH_ITN_R_RETARD,
	MH_ITN_R_DEGRADE,
	MH_ITN_R_INVALIDE,
	MH_ITN_R_MESURE,
	MH_ITN_R_ATTENTE,
	MH_ITN_R_HORLOGE,
	MH_ITN_RECEPTIONS
} mh_interne_reception;

/* Mesures d'une base (protocole, § 5). `etat` et `vue_s` sont dans mh_interne_base. Les trois dernières ne sont pas
 * dans le format des cas : le trajet de la fiche les lisait déjà. Sans elles, elles valent « pas de mesure ». */
typedef struct {
	mh_interne_trois source_ouverte; /* inconnu : le caster ne répond plus */
	mh_interne_nombre connexions_1h;
	mh_interne_reception reception;
	mh_interne_nombre reception_s, decalage_ms;
	mh_interne_nombre telemetrie_s, octet_s, marche_s;
	mh_interne_trois sortie;
	mh_interne_nombre latence_ms, latence_24h_ms, crc_pm, trous_pm, sats, sats_24h;
	mh_interne_nombre solutions, ecart_h_mm, ecart_v_mm, part_pm, ecart_1005_mm;
	mh_interne_nombre changee_s, coupure_debut_s, coupure_fin_s;
	mh_interne_nombre contact_s; /* dernier emploi d'un jeton de la Station : elle a joint le hub */
	bool crc_monte;		     /* la Station compte plus de trames abîmées qu'au compte rendu d'avant */
	mh_interne_nombre premiere_s; /* première connexion d'une base que le contrôle qualité n'a jamais mesurée */
	bool vue_future; /* la dernière présence est plus d’une minute après l’heure du hub */
} mh_interne_mesures;

typedef struct {
	mh_interne_nombre qc_s, agent_s;
	mh_interne_trois horloge_ok, decalage_commun;
	bool surveillance, ssr_suivi;
} mh_interne_mesures_hub;

typedef enum {
	MH_ITN_B_SOURCE,	  /* source_branchee */
	MH_ITN_B_RECEPTION,	  /* reception_saine */
	MH_ITN_B_TELEMETRIE,	  /* telemetrie_fraiche */
	MH_ITN_B_RECEPTEUR,	  /* recepteur_parle */
	MH_ITN_B_SORTIE,	  /* sortie_branchee */
	MH_ITN_B_RECONNEXIONS,	  /* reconnexions_nombreuses */
	MH_ITN_B_LATENCE,	  /* latence_haute */
	MH_ITN_B_TRAMES,	  /* trames_abimees */
	MH_ITN_B_TROUS,		  /* epoques_manquantes */
	MH_ITN_B_SATELLITES,	  /* satellites_en_baisse */
	MH_ITN_B_POSITION,	  /* position_ecartee */
	MH_ITN_B_POSITION_DITE,	  /* position_declaree_ecartee */
	MH_ITN_B_DATE,		  /* date_hors_tolerance */
	MH_ITN_B_CHANGEE,	  /* changee_par_une_personne */
	MH_ITN_B_REDEMARREE,	  /* station_redemarree */
	MH_ITN_B_FAITS
} mh_interne_fait_base;

typedef enum {
	MH_ITN_H_DEMARRE,	/* hub_demarre_recemment */
	MH_ITN_H_CASTER,	/* caster_injoignable */
	MH_ITN_H_QC,		/* qc_recoit_encore */
	MH_ITN_H_MACHINE,	/* machine_en_alerte */
	MH_ITN_H_HORLOGE,	/* horloge_hub_fausse */
	MH_ITN_H_GROUPE,	/* panne_de_groupe */
	MH_ITN_H_CORRECTIONS,	/* corrections_en_alerte */
	MH_ITN_H_SURVEILLANCE,	/* surveillance_allumee */
	MH_ITN_H_FAITS
} mh_interne_fait_hub;

typedef struct {
	uint8_t v[MH_ITN_B_FAITS]; /* mh_interne_trois */
	mh_interne_trois contact;  /* oui : la Station a joint le hub depuis la coupure, ou à l'instant */
} mh_interne_faits_base;

typedef struct {
	uint8_t v[MH_ITN_H_FAITS]; /* mh_interne_trois */
	/* Panne de groupe : âges de la plus récente et de la plus ancienne des bases tombées ensemble, et leur nombre. */
	int64_t panne_s, retour_s; /* dernier retour récent du caster */
	int64_t groupe_de, groupe_a;
	size_t groupe;
} mh_interne_faits_hub;

void mh_interne_faits_de_base(const mh_interne_base *b, const mh_interne_mesures *m, mh_interne_faits_base *f);
/* 0, ou -1 faute de mémoire. `b` et `m` ont `nb` cases, dans le même ordre. */
NODISCARD int mh_interne_faits_du_hub(const mh_interne_alerte *a, size_t n, const mh_interne_base *b,
				      const mh_interne_mesures *m, size_t nb, const mh_interne_hub *hub,
				      const mh_interne_mesures_hub *mh, mh_interne_faits_hub *f);
/* Active, dégradée ou en quarantaine. */
NODISCARD bool mh_interne_suivie(const mh_interne_base *b);

/* Le trajet des corrections, sur la fiche d'une base : récepteur, Station, hub, lecteur du hub. */
typedef enum { MH_ITN_T_INCONNU, MH_ITN_T_OK, MH_ITN_T_ALERTE, MH_ITN_T_ARRET } mh_interne_point;

/* Ce que le hub voit de cette base en ce moment : un constat, pas une cause. */
typedef enum {
	MH_ITN_K_RECEPTEUR_MUET,
	MH_ITN_K_DEMARRAGE,
	MH_ITN_K_CASTER,
	MH_ITN_K_JAMAIS,
	MH_ITN_K_SOURCE_ABSENTE,
	MH_ITN_K_HORLOGE,
	MH_ITN_K_PREMIERE,    /* elle diffuse, et sa première mesure est en cours */
	MH_ITN_K_NON_LUE,     /* elle diffuse, et le contrôle qualité ne dit rien */
	MH_ITN_K_INCONNUE,    /* ni source, ni réception connues */
	MH_ITN_K_MESURE,
	MH_ITN_K_ATTENTE,
	MH_ITN_K_OK,
	MH_ITN_K_OK_SOURCE_INCONNUE,
	MH_ITN_K_CRC,
	MH_ITN_K_IRREGULIER,
	MH_ITN_K_FIGE,
	MH_ITN_K_SILENCE,
	MH_ITN_K_PERTES,
	MH_ITN_K_RETARD,
	MH_ITN_K_INVALIDE,
	MH_ITN_K_DEGRADE,
	MH_ITN_CONSTATS
} mh_interne_constat;

enum {
	MH_ITN_FRAIS_S = 25,	       /* mesure des corrections : au-delà, elle ne dit plus rien */
	MH_ITN_TELEMETRIE_S = 180,     /* compte rendu d'une Station */
	MH_ITN_OCTET_S = 30,	       /* récepteur muet */
	MH_ITN_ECART_MM = 50,
	MH_ITN_FIN_DEMARRAGE_S = 180,  /* sur la fiche : le temps que les bases se reconnectent */
	MH_ITN_PREMIERE_S = 180,       /* base neuve : le temps laissé au contrôle qualité pour la mesurer */
	MH_ITN_ATTENTE_S = 75	       /* entre deux corrections d'une base lente, l'attente ne dure pas plus (temoin_qc.h) */
};

mh_interne_constat mh_interne_constater(const mh_interne_base *b, const mh_interne_mesures *m, const mh_interne_faits_base *f,
					const mh_interne_hub *hub, const mh_interne_faits_hub *h, mh_interne_point trajet[4]);

/* Codes stables ; « ? » hors bornes. */
const char *mh_interne_trois_str(mh_interne_trois t);
const char *mh_interne_fait_base_str(mh_interne_fait_base f);
const char *mh_interne_fait_hub_str(mh_interne_fait_hub f);
const char *mh_interne_point_str(mh_interne_point p);
const char *mh_interne_constat_str(mh_interne_constat k);
/* Un état inconnu, absent, ou « ok » sans aucune correction reçue : MH_ITN_R_INCONNU. `dure_s` : depuis quand cet état
 * durait à la mesure. Une attente plus longue que MH_ITN_ATTENTE_S a commencé par une réception saine (la migration 0197
 * garde alors sa date) : une base lente qui va bien, donc MH_ITN_R_OK. */
mh_interne_reception mh_interne_reception_de(const char *etat, int64_t recues, mh_interne_nombre dure_s);

#endif
