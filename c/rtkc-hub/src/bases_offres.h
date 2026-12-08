/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * « Proposer au propriétaire » une mise à jour de la Station d'une base, PROPRE AU HUB C (fiche
 * d'une base, pages Vigie, décision D7 du propriétaire du 16/12/2026) : qui peut faire quoi, note
 * saisie, plan de l'acceptation. Fonctions pures (fuzzées, fuzz/fuzz_bases_offres.c) ; les routes
 * sont dans routes_bases_offres.c.
 */
#ifndef MH_BASES_OFFRES_H
#define MH_BASES_OFFRES_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "mh_auth.h"
#include "updates.h"

/* Taille d'une note (octets UTF-8) ; fenêtre d'installation d'une proposition acceptée (minutes). */
enum { MH_OFFRE_NOTE_MAX = 500, MH_OFFRE_FENETRE_MIN = 120 };

typedef enum { MH_OFFRE_PROPOSER, MH_OFFRE_ACCEPTER, MH_OFFRE_REFUSER, MH_OFFRE_RETIRER } mh_offre_action;
typedef enum { MH_OFFRE_PERMIS = 0, MH_OFFRE_INTERDIT, MH_OFFRE_DEJA_TRAITEE } mh_offre_verdict;

/* Qui peut faire quoi. `role` et `agent` : compte de la requête ; `proprietaire` : ce compte est le
 * propriétaire de la base (bases.owner_id) ; `en_attente` : la proposition attend encore une
 * réponse (sans objet pour PROPOSER). Un compte IA ne peut rien. Proposer et retirer : opérateur ou
 * administrateur. Accepter et refuser : le propriétaire de la base seulement, quel que soit son
 * rôle. Une proposition déjà traitée : MH_OFFRE_DEJA_TRAITEE (après le contrôle des droits). */
NODISCARD mh_offre_verdict mh_offre_droit(mh_offre_action a, mh_role role, bool agent, bool proprietaire,
					  bool en_attente);

/* Note facultative (proposition ou réponse) : 0 si elle est absente ou blanche (aucune note
 * gardée), 1 si elle est gardée telle quelle (UTF-8 valide, au plus MH_OFFRE_NOTE_MAX octets, sans
 * caractère de commande sauf le saut de ligne et la tabulation), -1 si elle est refusée. */
NODISCARD int mh_offre_note(const char *s, size_t n);

/* Plan d'une proposition acceptée : un seul lot, à l'heure `maintenant_s` (secondes Unix), toutes
 * les stations visées (la base de la proposition), fenêtre de MH_OFFRE_FENETRE_MIN minutes, sans
 * étalement. 0, ou -1 (mémoire). Libérer avec mh_plan_free. */
NODISCARD int mh_offre_plan(int64_t maintenant_s, mh_plan *p);

/* Nom du plan créé à l'acceptation (terminé par un nul) : « Proposition n° <id> acceptée : <base>,
 * <version> », caractères de commande remplacés par « ? ». 0, ou -1 (mémoire). */
NODISCARD int mh_offre_nom(int64_t id, const char *mp, size_t mpl, const char *version, size_t vl, mh_buf *out);

#endif
