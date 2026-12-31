/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub (docs/hub-c/ia-interne.md) : ce que le hub sait, lu une fois dans la base de données, puis rangé
 * en dossiers et expliqué. Tout ce qui propose une cause passe par ici : la page « À faire », l'Accueil, la fiche
 * d'une base et le résumé pour les agents ne peuvent donc pas en donner deux différentes.
 *
 * Lecture seule : l'appelant ouvre une transaction « READ ONLY » (mh_interne_ouvrir). Les mesures de qualité et de
 * position sont celles que la surveillance vient de juger (base_watch.evidence) : aucune série n'est relue.
 */
#ifndef MH_INTERNE_LECTURE_H
#define MH_INTERNE_LECTURE_H

#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "compat.h"
#include "db.h"
#include "interne_causes.h"
#include "interne_dossiers.h"

/* Colonnes de `ra`, au-delà de mh_interne_alerte. */
enum { MH_ITN_COL_PAR = 9, MH_ITN_COL_NIVEAU_S = 10, MH_ITN_COL_DEUXIEME = 11 };

typedef struct {
	const char *ident;
	int64_t owner; /* 0 : sans propriétaire */
	bool recues; /* au moins une correction mesurée pendant la dernière fenêtre */
	bool suivie, position_mesuree, qualite, station;
} mh_interne_vue_base;

typedef struct {
	/* À remplir avant mh_interne_lire. */
	const char *owner;  /* numéro du propriétaire : ses alertes et ses bases seulement ; nullptr : tout le réseau */
	bool sans_securite; /* les alertes de sécurité n'expliquent aucune panne */
	int64_t demarre_s;  /* depuis le démarrage du hub, ou MH_ITN_ABSENT */
	/* Lu. */
	PGresult *faits, *ra, *rb;
	mh_interne_alerte *a;
	const char **messages;
	json_t **donnees;
	mh_interne_base *b; /* par ordre alphabétique (octets) */
	mh_interne_mesures *m;
	mh_interne_vue_base *v;
	size_t n, nb;
	mh_interne_hub hub;
	mh_interne_mesures_hub mh;
	const char *calcule_le;		/* heure du hub, UTC */
	int64_t alertes_ouvertes;	/* y compris celles qui n'ont pas été lues */
	int64_t surveillance_s, machine_s; /* âge de leurs dernières nouvelles, ou MH_ITN_ABSENT */
	/* Calculé. */
	mh_interne_dossiers d;
	mh_interne_causes c;
} mh_interne_lecture;

/* Une transaction en lecture seule, un seul instantané ; à finir par mh_db_rollback. Faux si elle est refusée. */
NODISCARD bool mh_interne_ouvrir(mh_db *db);
/* Lit, range et cherche les causes. Faux si une lecture est refusée (l'erreur de PostgreSQL est au journal) ou faute
 * de mémoire ; à libérer dans tous les cas. */
NODISCARD bool mh_interne_lire(mh_db *db, mh_interne_lecture *l);
void mh_interne_lecture_free(mh_interne_lecture *l);
mh_interne_entree mh_interne_lecture_entree(const mh_interne_lecture *l);
/* Rang de la base, ou l->nb. */
size_t mh_interne_lecture_base(const mh_interne_lecture *l, const char *nom);
/* La cause du dossier qui contient cette alerte, ou nullptr. */
const mh_interne_cause *mh_interne_cause_alerte(const mh_interne_lecture *l, int64_t id);
/* Depuis le lancement du hub, ou MH_ITN_ABSENT. */
int64_t mh_interne_demarre(const mh_app *app);
/* Colonne d'âges de `ra`. */
int64_t mh_interne_age(const PGresult *r, int i, int col);
/* Faux si PostgreSQL a refusé la lecture ; l'erreur est alors au journal. */
NODISCARD bool mh_interne_lue(const PGresult *r, const char *quoi);

/* Longueur du message d'une alerte sans la cause que son auteur y ajoute : la surveillance d'une base et celle du
 * réseau en écrivent une, générale, sans connaître les autres mesures. */
size_t mh_interne_sans_cause(const mh_interne_regle *r, const char *message);

#endif
