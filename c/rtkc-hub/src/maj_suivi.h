/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mise à jour du hub en cours : lecture de data/host/maj-suivi.json, écrit par deploy/suivi-maj.py.
 * Le dossier est inscriptible par un conteneur : le fichier n'est pas cru, chaque valeur est
 * contrôlée. Il sert à montrer et à refuser tôt ; la machine, elle, décide avec son propre verrou.
 */
#ifndef MH_MAJ_SUIVI_H
#define MH_MAJ_SUIVI_H

#include <jansson.h>

#include "compat.h"

#define MH_MAJ_FICHIER "maj-suivi.json"
#define MH_MAJ_MAX 4096
#define MH_MAJ_SILENCE_S 120 /* signe de vie toutes les 15 s */

/* Vue publique d'un suivi lu (nullptr : illisible), `boot` en secondes depuis le démarrage de la
 * machine. « etat » : en_cours, sans_nouvelles, interrompue, reussie,
 * deja_a_jour, echec ou illisible. nullptr si la mémoire manque. */
NODISCARD json_t *mh_maj_vue(const json_t *suivi, double boot);
/* Lit `dossier`/maj-suivi.json (ni lien, ni tube, 4 096 octets au plus) ; fichier absent : « aucun ». */
NODISCARD json_t *mh_maj_lire(const char *dossier, double boot);
/* Le même, dans HUB_HOST_DIR (/var/lib/hub/host), maintenant. */
NODISCARD json_t *mh_maj_maintenant(void);
/* Une mise à jour donne-t-elle signe de vie ? Seul cas où une action est refusée. */
NODISCARD bool mh_maj_en_cours(void);

#endif
