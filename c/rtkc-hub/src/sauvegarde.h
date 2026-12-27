/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_SAUVEGARDE_H
#define MH_SAUVEGARDE_H
#include "app.h"

/* Session administrateur humain, également pour la page et les téléchargements. */
bool mh_sauvegarde_admin(mh_ctx *c, int64_t *acteur);
#endif
