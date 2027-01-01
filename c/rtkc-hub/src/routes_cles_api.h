/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_ROUTES_CLES_API_H
#define MH_ROUTES_CLES_API_H
#include "comptes.h"

NODISCARD bool mh_cle_presente(const mh_ctx *c);
NODISCARD mh_db *mh_cle_verifier(mh_ctx *c, const char *portee, const char *operation, int64_t *acteur);
#endif
