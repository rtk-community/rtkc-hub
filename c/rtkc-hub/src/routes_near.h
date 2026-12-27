/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* NEAR base par base dans les routes des bases (routes_near.c, near.h), propre au hub C. */
#ifndef MH_ROUTES_NEAR_H
#define MH_ROUTES_NEAR_H

#include "comptes.h"
#include "serde.h"

/* Changement demandé par PATCH /bases/{mp} ou POST /bases/bulk. */
typedef struct {
	bool demande;	/* near_excluded présent */
	bool exclure;
	bool motif;	/* near_reason présent : « texte » (vide : efface le motif) */
	mh_buf texte;	/* terminé par un octet nul si `motif` */
} mh_near_demande;

/* Clés near_excluded et near_reason d'un corps : 0, ou -1 et la réponse 400 écrite (motif sans
 * near_excluded: true, trop long ou illisible). À libérer dans tous les cas. */
NODISCARD int mh_near_demande_lire(mh_ctx *c, const mh_field *exclue, const mh_field *motif, mh_near_demande *d);
void mh_near_demande_liberer(mh_near_demande *d);

/* Dans la transaction de l'appelant : applique la demande aux bases de `noms` (tableau PostgreSQL),
 * locales et non archivées seulement, et l'écrit au journal de modération. `une` : nom de la base
 * d'un PATCH, nullptr pour une action groupée. Rendre une base écartée seulement d'office (antenne
 * déplacée) lève ce retrait, par PATCH seulement ; si un opérateur l'avait aussi retirée, son retrait
 * est levé et celui du hub reste. *changees : noms réellement changés ; *ecartees : bases de la
 * sélection que NEAR ne sert jamais. 0, ou -1 : réponse écrite et transaction annulée. */
NODISCARD int mh_near_appliquer(mh_ctx *c, mh_db *db, const mh_near_demande *d, const char *noms, size_t choisies,
				const char *une, int64_t compte, json_t **changees, int64_t *ecartees);

/* Ajoute « near » à la fiche `doc` d'une base, ou à chaque fiche de doc.items (mp nul) : seulement si
 * quelque chose écarte la base de NEAR. 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_near_joindre(mh_ctx *c, mh_db *db, json_t *doc, const char *mp);

/* Idem ; en cas d'échec, `doc` est aussi libéré. */
NODISCARD int mh_near_joindre_ou_liberer(mh_ctx *c, mh_db *db, json_t *doc, const char *mp);

/* Journal des bases (bases_journal.h, éteint d'origine) : un évènement par base changée, après la
 * transaction. */
void mh_near_journal(mh_db *db, const mh_near_demande *d, const json_t *changees, int64_t compte);

/* NEAR suit-il les droits des comptes, d'après le caster.yaml en service (mh_near_droits) ? 1, 0, ou -1
 * si le fichier est illisible. */
NODISCARD bool mh_near_acces_rovers(const mh_config *cfg);
int mh_near_suit_droits(const mh_config *cfg);

/* Enregistré n'est pas appliqué : `caster_reloaded` (et `caster_error` pour l'équipe), d'après le
 * résultat de mh_caster_sync. En cas d'échec, une reprise est demandée (GET /near/state la suit). */
void mh_near_dire_caster(const mh_config *cfg, json_t *doc, const mh_user *u, int sync, const char *err);

#endif
