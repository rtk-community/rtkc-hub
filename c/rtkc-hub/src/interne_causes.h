/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub (docs/hub-c/ia-interne.md) : LA cause d'une panne, la même partout où le hub en propose une
 * (page « À faire », bases muettes de l'Accueil, fiche d'une base, résumé pour les agents). Des règles écrites par
 * nous, pas un modèle de langue. Fonctions pures : ni base de données, ni réseau, ni horloge.
 *
 * Une cause vient avec ses preuves, et ce qui manque pour en être sûr. Quand les faits ne suffisent pas, ou se
 * contredisent, la réponse est « je ne peux pas trancher » (MH_ITN_Q_INDECIDABLE), jamais la cause la moins
 * mauvaise. Les douze causes sont définies par le protocole (§ 3), par ce qu'on trouverait sur place.
 */
#ifndef MH_INTERNE_CAUSES_H
#define MH_INTERNE_CAUSES_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "interne_dossiers.h"
#include "interne_faits.h"

typedef enum {
	MH_ITN_Q_AUCUNE,      /* rien à expliquer */
	MH_ITN_Q_INDECIDABLE, /* les faits ne suffisent pas, ou se contredisent */
	MH_ITN_Q_HORS_TABLE,  /* un fait réel, aucune des douze causes : une demande, une sauvegarde… */
	MH_ITN_Q_HUB_REDEMARRE,
	MH_ITN_Q_CASTER,
	MH_ITN_Q_SERVICE_HUB,
	MH_ITN_Q_GROUPE,
	MH_ITN_Q_STATION,
	MH_ITN_Q_SORTIE,
	MH_ITN_Q_RECEPTEUR,
	MH_ITN_Q_LIAISON,
	MH_ITN_Q_ANTENNE,
	MH_ITN_Q_POSITION,
	MH_ITN_Q_HORLOGE,
	MH_ITN_Q_CORRECTIONS,
	MH_ITN_CAUSES
} mh_interne_quoi;

typedef enum { MH_ITN_CERT_AUCUNE, MH_ITN_CERT_POSSIBLE, MH_ITN_CERT_TRES_PROBABLE, MH_ITN_CERTITUDES } mh_interne_certitude;

/* Une base revenue : la Station a redémarré pendant la coupure, ou non. */
typedef enum { MH_ITN_PREC_AUCUNE, MH_ITN_PREC_REDEMARREE, MH_ITN_PREC_RESEAU, MH_ITN_PRECISIONS } mh_interne_precision;

/* Ce qui fait dire cette cause. Entre parenthèses : `n`, puis `sur` ; -1 quand ils n'ont pas de sens. */
typedef enum {
	MH_ITN_PR_SOURCE_ABSENTE,      /* (depuis, s) */
	MH_ITN_PR_JAMAIS_BRANCHEE,
	MH_ITN_PR_RELAYEE,	      /* base d'un autre caster : le hub ne voit ni sa Station, ni son récepteur */
	MH_ITN_PR_QUARANTAINE,	      /* retirée du caster par le hub (castercfg.c) : sa source est refusée */
	MH_ITN_PR_ARCHIVEE,	      /* la même chose */
	MH_ITN_PR_SOURCE_PRESENTE,     /* le caster reçoit la base : l'alerte n'est plus d'actualité, ou le contrôle ne la lit plus */
	MH_ITN_PR_TELEMETRIE_ARRETEE,  /* (il y a, s) */
	MH_ITN_PR_TELEMETRIE_ENSUITE,  /* arrêtée bien après les corrections (il y a, s) */
	MH_ITN_PR_TELEMETRIE_FRAICHE,  /* (il y a, s) */
	MH_ITN_PR_CONTACT,	      /* (il y a, s) */
	MH_ITN_PR_RECEPTEUR_MUET,      /* (depuis, s) */
	MH_ITN_PR_RECEPTEUR_PARLE,
	MH_ITN_PR_RECEPTEUR_CONTREDIT, /* la Station dit son récepteur muet, le hub reçoit ses corrections */
	MH_ITN_PR_SORTIE_COUPEE,
	MH_ITN_PR_SORTIE_AILLEURS,
	MH_ITN_PR_CHANGEE,	      /* (il y a, s) */
	MH_ITN_PR_RECONNEXIONS,	      /* (en une heure) */
	MH_ITN_PR_LATENCE,	      /* (ms, d'habitude ms) */
	MH_ITN_PR_TRAMES,	      /* (pour mille) */
	MH_ITN_PR_CRC_STATION,
	MH_ITN_PR_TROUS,		      /* (pour mille) */
	MH_ITN_PR_SATELLITES,	      /* (maintenant, d'habitude) */
	MH_ITN_PR_OSNMA,
	MH_ITN_PR_FIGE,
	MH_ITN_PR_POSITION,	      /* (horizontal mm, vertical mm) */
	MH_ITN_PR_POSITION_BONNE,      /* mesurée dans les tolérances */
	MH_ITN_PR_POSITION_CONTREDITE, /* les solutions ne disent pas toutes la même chose */
	MH_ITN_PR_POSITION_DITE,	      /* (mm) */
	MH_ITN_PR_LAQUELLE,	      /* un saut entre deux bases : laquelle ? */
	MH_ITN_PR_GROUPE,	      /* (bases, bases suivies) */
	MH_ITN_PR_COMMUNE,	      /* (bases, bases suivies) : le même défaut mesuré par le hub */
	MH_ITN_PR_ANNONCE,	      /* dit par des Stations, pas mesuré par le hub */
	MH_ITN_PR_CASTER,
	MH_ITN_PR_QC_RECOIT,	      /* le contrôle qualité reçoit encore : le caster sert */
	MH_ITN_PR_HUB_DEMARRE,	      /* (il y a, s) */
	MH_ITN_PR_DECALAGE_COMMUN,
	MH_ITN_PR_HORLOGE_A_L_HEURE,   /* la machine du hub se dit synchronisée */
	MH_ITN_PR_HORLOGE_PAS_SYNCHRO,
	MH_ITN_PR_TELEMETRIES_ENSEMBLE, /* (Stations) : comptes rendus arrêtés ensemble, corrections toujours là */
	MH_ITN_PR_REDEMARREE,	      /* (en marche depuis, s) */
	MH_ITN_PR_PAS_REDEMARREE,      /* (en marche depuis, s) */
	MH_ITN_PR_STATIONS_JOIGNABLES,
	MH_ITN_PR_REBRANCHEMENT,
	MH_ITN_PR_DATE_FUTURE,
	MH_ITN_PREUVES
} mh_interne_preuve;

/* Ce qui manque pour en être sûr. */
typedef enum {
	MH_ITN_M_TELEMETRIE,	     /* la Station n'envoie pas de compte rendu */
	MH_ITN_M_TELEMETRIE_VIEILLE, /* le dernier est parti avant la coupure */
	MH_ITN_M_RECEPTEUR,	     /* le compte rendu ne dit rien du récepteur */
	MH_ITN_M_SUR_PLACE,	     /* courant, internet ou logiciel : à voir sur place, ou au retour */
	MH_ITN_M_HORLOGE,	     /* la machine du hub ne dit pas si elle est à l'heure */
	MH_ITN_M_POSITION,	     /* position pas mesurée */
	MH_ITN_M_QUALITE,	     /* le contrôle qualité ne lit pas cette base */
	MH_ITN_M_SURVEILLANCE,	     /* surveillance automatique éteinte */
	MH_ITN_M_CASTER,	     /* le caster ne dit plus quelles bases il reçoit */
	MH_ITN_M_VOISINES,	     /* le même défaut sur plusieurs bases : rien ne dit d'où il vient */
	MH_ITN_MANQUES
} mh_interne_manque;

enum { MH_ITN_PREUVES_MAX = 6, MH_ITN_MANQUES_MAX = 3, MH_ITN_CAUSES_BASE = 3 /* dites pour une même base */, MH_ITN_SILENCE_ENSEMBLE_S = 600,
       /* Plus courte, rien ne prouve que la Station s'est tue : un compte rendu part toutes les 60 s, et il est cherché
	* de 2 minutes après le début à la moitié de la coupure (interne_lecture.c), soit 90 s ici. */
       MH_ITN_COUPURE_COURTE_S = 420 };

typedef struct {
	mh_interne_quoi quoi;
	mh_interne_certitude certitude;
	mh_interne_precision precision;
	struct {
		mh_interne_preuve code;
		int64_t n, sur;
	} preuves[MH_ITN_PREUVES_MAX];
	size_t n_preuves;
	mh_interne_manque manques[MH_ITN_MANQUES_MAX];
	size_t n_manques;
} mh_interne_cause;

/* Vrai sans aucune alerte : à dire quand même. */
typedef struct {
	mh_interne_cause cause;
	size_t bases;
} mh_interne_sans_alerte;

typedef struct {
	const mh_interne_alerte *a;
	size_t n;
	const mh_interne_base *b;
	const mh_interne_mesures *m; /* une case par base, dans le même ordre */
	size_t nb;
	const mh_interne_hub *hub;
	const mh_interne_mesures_hub *mh;
	const mh_interne_dossiers *d;
} mh_interne_entree;

typedef struct {
	mh_interne_faits_hub hub;
	mh_interne_faits_base *faits; /* par base */
	mh_interne_cause *dossiers;   /* par dossier */
	mh_interne_cause *seules;     /* par base : ce que ses mesures disent maintenant, sans regarder ses alertes */
	/* Les dossiers ouverts de chaque base, dans l'ordre d'urgence : v[deb[base]] à v[deb[base + 1]] exclu. */
	size_t *deb, *v;
	mh_interne_sans_alerte sans_alerte[2];
	size_t n_sans_alerte;
} mh_interne_causes;

/* 0, ou -1 faute de mémoire (*out est alors vide). L'entrée doit rester en place tant que la réponse sert. À
 * libérer par mh_interne_causes_free. */
NODISCARD int mh_interne_chercher(const mh_interne_entree *e, mh_interne_causes *out);
void mh_interne_causes_free(mh_interne_causes *c);
/* Les causes à dire pour une base, la plus urgente d'abord, sans « rien » ni « hors de la table » (sauf une base
 * jamais branchée, relayée d'un autre caster, ou retirée par le hub) : celles de ses dossiers, plus ce que disent ses mesures quand aucun dossier n'en parle encore.
 * Rend leur nombre, au plus `max`. */
size_t mh_interne_causes_de_base(const mh_interne_entree *e, const mh_interne_causes *c, size_t base,
				 const mh_interne_cause **out, size_t max);

/* {cause, certitude, precision, preuves [{code, n, sur}], manque [codes]}. `a_soi` : pour le propriétaire d'une
 * base ; les nombres de bases du réseau sont tus (-1). */
json_t *mh_interne_cause_json(const mh_interne_cause *c, bool a_soi);
/* {mountpoint, constat, trajet [récepteur, Station, hub, lecteur du hub], valable_s, causes}. `valable_s` : le temps
 * pendant lequel la mesure des corrections dit encore quelque chose, -1 si elle ne dit déjà plus rien. */
json_t *mh_interne_base_json(const mh_interne_entree *e, const mh_interne_causes *c, size_t base, bool a_soi);

/* Codes stables, pour l'API ; « ? » hors bornes. */
const char *mh_interne_quoi_str(mh_interne_quoi q);
const char *mh_interne_certitude_str(mh_interne_certitude c);
const char *mh_interne_precision_str(mh_interne_precision p); /* nullptr : aucune */
const char *mh_interne_preuve_str(mh_interne_preuve p);
const char *mh_interne_manque_str(mh_interne_manque m);

#endif
