/* Fichiers statiques du hub (routes_static.c) : lus une fois au démarrage. */
#ifndef MH_STATICS_H
#define MH_STATICS_H

#include <stddef.h>

#include "compat.h"
#include "config.h"

/* 0, ou -1 et le message (fichier absent, illisible, trop gros). */
NODISCARD int mh_statics_load(const mh_config *cfg, char *err, size_t el);
void mh_statics_free(void);
/* Pages /aide et /help (routes_help.c) : manuel lu sous MH_MANUEL_DIR et rendu une fois.
 * 0, ou -1 et le message. */
NODISCARD int mh_help_load(const mh_config *cfg, char *err, size_t el);
void mh_help_free(void);

#endif
