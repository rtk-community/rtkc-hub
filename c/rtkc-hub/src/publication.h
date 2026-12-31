/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_PUBLICATION_H
#define MH_PUBLICATION_H

#include "routes_upd.h"

/* Contrat 17. La clé publique du projet est indépendante de la clé locale du hub. */
NODISCARD bool mh_publication_attach(mh_ctx *c, json_t *manifest);
NODISCARD bool mh_publication_row(const PGresult *r, int row, int manifest, int version);
/* Enregistre le contact, sans écrire de réponse HTTP. */
NODISCARD bool mh_publication_transport(mh_ctx *c, const char *mountpoint);
NODISCARD bool mh_publication_possible(const char *mp, const char *edition, const char *arch,
                                       const char *version, const char *target, const char *target_arch, json_t *detail);
#endif
