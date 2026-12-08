/*
 * Travaux détachés du chemin de réponse (tokio::spawn d'un futur qu'on n'attend pas, comme
 * bases::spawn_caster_followup) : un fil par travail, compté ; l'arrêt du programme attend la
 * fin de tous les travaux avant de fermer le groupe de connexions (mh_fond_attendre).
 */
#ifndef MH_FOND_H
#define MH_FOND_H

#include "app.h"
#include "compat.h"

typedef void (*mh_fond_fn)(mh_app *app, void *arg);

/* Lance fn(app, arg) dans un fil détaché ; `liberer(arg)` est appelé après (ou tout de suite si
 * le lancement échoue). 0, ou -1 si le fil n'a pas pu être créé (travail non fait). */
NODISCARD int mh_fond_lancer(mh_app *app, mh_fond_fn fn, void *arg, void (*liberer)(void *));
/* Attend la fin de tous les travaux lancés (arrêt du programme, essais). */
void mh_fond_attendre(void);

#endif
