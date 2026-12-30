/* Fichiers statiques du hub (routes_static.c) : lus une fois au démarrage. */
#ifndef MH_STATICS_H
#define MH_STATICS_H

#include <stddef.h>

#include <jansson.h>

#include "compat.h"
#include "config.h"

/* 0, ou -1 et le message (fichier absent, illisible, trop gros). */
NODISCARD int mh_statics_load(const mh_config *cfg, char *err, size_t el);
void mh_statics_free(void);
/* Pages /aide et /help (routes_help.c) : manuel lu sous MH_MANUEL_DIR et rendu une fois.
 * 0, ou -1 et le message. */
NODISCARD int mh_help_load(const mh_config *cfg, char *err, size_t el);
void mh_help_free(void);
/* Fiches d'incident (docs/exploitation/incidents) servies par GET /manuel/incidents/{fiche}, propres au
 * hub C. Lues au démarrage dans « ../exploitation/incidents » à côté du manuel : même disposition que
 * docs/ dans le dépôt. Une fiche absente n'empêche pas le démarrage : elle est signalée au journal, et
 * n'est ni servie ni proposée. */
void mh_fiches_charger(const mh_config *cfg);
/* Noms des fiches servies, pour les pages qui y mènent ; nullptr faute de mémoire. */
NODISCARD json_t *mh_fiches_json(void);

#endif
