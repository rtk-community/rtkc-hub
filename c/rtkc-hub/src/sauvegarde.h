/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_SAUVEGARDE_H
#define MH_SAUVEGARDE_H
#include "app.h"

bool mh_sauvegarde_recente(const mh_app *app);
/* Session administrateur humain pour les données et les téléchargements. */
bool mh_sauvegarde_admin(mh_ctx *c, int64_t *acteur);
#endif
