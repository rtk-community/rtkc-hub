/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Dossier privé du hub C (audit de sécurité de décembre 2026, P-06 et P-08) : fichiers d'échange
 * entre mh-backoffice, mh-poller et mh-hubctl, que le Rust garde en mémoire (un seul processus) :
 * verrou de synchronisation du caster, « rechargement en attente », « vbsd à relancer », cache de
 * l'agent réseau, table de la passerelle des rovers.
 *
 * Ils étaient dans le dossier de configuration du caster, partagé avec le conteneur du caster
 * (même compte, écriture) : un contenu forgé y était cru, un verrou pris de l'extérieur bloquait
 * le hub. Ils sont maintenant dans `$MH_RUN_DIR`, ou à défaut `<HUB_ARCHIVE_DIR>/_jobs/.prive`
 * (créé en 0700 ; un nom qui commence par un point n'est jamais celui d'un travail). Le dossier doit
 * appartenir au compte du hub et n'être écrit ni par le groupe ni par les autres ; les fichiers
 * sont ouverts sans suivre de lien, et ne sont crus que s'ils sont ordinaires, au compte du hub et
 * de taille bornée.
 */
#ifndef MH_PRIVE_H
#define MH_PRIVE_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"
#include "config.h"

/* Chemin de `nom` dans le dossier privé (créé au besoin). 0, ou -1 si le dossier est introuvable,
 * n'est pas sûr (lien, autre propriétaire, écrit par d'autres) ou si le chemin est trop long. */
NODISCARD int mh_prive_chemin(const mh_config *cfg, const char *nom, char *out, size_t n);

/* Lit un fichier du dossier privé : ordinaire, au compte du hub, `max` octets au plus, ouvert
 * sans suivre de lien. 0 (contenu dans `out`), 1 s'il n'existe pas, -1 s'il n'est pas cru. */
NODISCARD int mh_prive_lire(const char *chemin, size_t max, mh_buf *out);

/* Vrai si `chemin` est un fichier ordinaire au compte du hub (drapeaux de présence). */
NODISCARD bool mh_prive_present(const char *chemin);

/* Écrit `n` octets dans `chemin` : fichier temporaire exclusif (0600, sans suivre de lien), puis
 * renommage. 0, ou -1 (errno). */
NODISCARD int mh_prive_ecrire(const char *chemin, const void *p, size_t n);

#endif
