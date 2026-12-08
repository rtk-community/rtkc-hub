/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Actions de l'agent hôte planifiées dans une fenêtre de maintenance (Système › Mises à jour,
 * « Installer cette nuit » ; Système › Serveur, nettoyage et redémarrage), PROPRE AU HUB C.
 *
 * Désactivé par défaut : rien n'est planifié ni transmis tant qu'un administrateur n'a pas activé
 * le réglage ; chaque action est ensuite choisie par un administrateur, une à une, avec sa
 * fenêtre (son accord explicite). La désactivation efface les actions planifiées.
 *
 * Actions : celles que l'agent hôte sait faire (POST /host/request, deploy/host/) —
 *   hub-update  mise à jour du hub ; SIGNÉE seulement : l'agent hôte doit dire dans son relevé
 *               (`updates.hub_signature` = "valid") qu'il a vérifié la signature de la version
 *               visée ; sinon la planification est refusée et une action déjà planifiée n'est
 *               pas transmise ;
 *   prune       nettoyage (images et cache Docker, journal système) ;
 *   reboot      redémarrage de la machine.
 * Une action est transmise à l'agent (host_state.request, comme POST /host/request) au premier
 * relevé de l'agent pendant sa fenêtre ; une fenêtre finie, annulée ou disparue l'abandonne.
 *
 * Réglage gardé (objet JSON, clé « hote:planification » de `settings`) :
 *   {"enabled": bool, "changed_at": "…Z", "changed_by": N,
 *    "planned": [{"id": "p-<8 hex>", "action": "…", "window": "f-…", "by": N, "at": "…Z"}]}
 */
#ifndef MH_PLANIF_H
#define MH_PLANIF_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "fenetres.h"

#define MH_PLANIF_ID_MAX 11 /* « p- », 8 chiffres hexadécimaux et le zéro */

/* Vrai pour hub-update, prune, reboot (n octets). */
bool mh_planif_action_connue(const char *s, size_t n);
/* Vrai si le relevé de l'agent (`updates` de host_state) dit la signature vérifiée. */
bool mh_planif_signature_ok(const json_t *updates);
/* Vrai si le réglage est activé. */
bool mh_planif_active(const json_t *stock);

/* Active ou désactive : nouvel état dans `*out` (référence neuve) ; désactiver vide « planned ».
 * Rend le nombre d'actions effacées (0 ou plus), ou -1 (mémoire). */
int mh_planif_regler(const json_t *stock, bool actif, int64_t acteur, const char *maintenant, json_t **out);

/* Ajoute une action (réglage actif, action connue, une seule par sorte, fenêtre à venir et non
 * annulée, signature vérifiée pour hub-update). Rend nullptr et le nouvel état dans `*out`, ou le
 * motif du refus (texte fixe). `id` : identifiant tiré au hasard par l'appelant. */
const char *mh_planif_ajouter(const json_t *stock, const char *action, size_t action_len, const char *fenetre,
			      size_t fenetre_len, const mh_fenetres *l, int64_t maintenant, bool signature_ok,
			      int64_t acteur, const char *heure, const char *id, json_t **out);

/* Retire l'action `id` : nouvel état dans `*out`, ou nullptr (absente : rien à faire) ; -1 si
 * la mémoire manque, 0 sinon. */
int mh_planif_retirer(const json_t *stock, const char *id, size_t n, json_t **out);

/* Échéances au relevé de l'agent, à `maintenant` : `*livrer` reçoit l'action à transmettre (la
 * première dont la fenêtre est en cours ; hub-update seulement si `signature_ok` ; aucune si
 * `demande_en_attente`), `*abandons` le tableau des actions dont la fenêtre est finie, annulée ou
 * disparue, et `*out` le nouvel état (sans elles), ou nullptr si rien ne change. Références
 * neuves (nullptr si rien). Réglage désactivé : rien. 0, ou -1 (mémoire). */
int mh_planif_echeances(const json_t *stock, const mh_fenetres *l, int64_t maintenant, bool signature_ok,
			bool demande_en_attente, json_t **livrer, json_t **abandons, json_t **out);

/* Au relevé de l'agent (routes_host.c, POST /host/report) : transmet l'action planifiée dont la
 * fenêtre est en cours (routes_planif.c). Réglage absent ou désactivé : une lecture, rien d'autre. */
struct mh_ctx;
struct mh_db;
void mh_planif_livrer(struct mh_ctx *c, struct mh_db *db);

#endif
