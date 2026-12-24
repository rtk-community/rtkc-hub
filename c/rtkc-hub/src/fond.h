/*
 * Travaux détachés du chemin de réponse (tokio::spawn d'un futur qu'on n'attend pas, comme
 * bases::spawn_caster_followup) : un fil par travail, compté ; l'arrêt du programme attend la
 * fin de tous les travaux avant de fermer le groupe de connexions (mh_fond_attendre). Un travail fait
 * de nombreuses étapes indépendantes regarde mh_fond_arret_demande entre deux étapes, pour ne pas
 * retenir l'arrêt.
 */
#ifndef MH_FOND_H
#define MH_FOND_H

#include "app.h"
#include "compat.h"

typedef void (*mh_fond_fn)(mh_app *app, void *arg);

/* Lance fn(app, arg) dans un fil détaché ; `liberer(arg)` est appelé après (ou tout de suite si
 * le lancement échoue). 0, ou -1 si le fil n'a pas pu être créé (travail non fait). */
NODISCARD int mh_fond_lancer(mh_app *app, mh_fond_fn fn, void *arg, void (*liberer)(void *));
/* Arrêt du programme demandé : dit aux travaux en cours de ne pas commencer une étape de plus. */
void mh_fond_demander_arret(void);
NODISCARD bool mh_fond_arret_demande(void);
/* Demande l'arrêt, puis attend la fin de tous les travaux lancés (arrêt du programme, essais). */
void mh_fond_attendre(void);

/* Réserver avant de créer la ligne SQL. Une réservation porte une copie de
 * l'identifiant. La rendre une fois, par annulation ou par lancement. */
typedef struct mh_calcul mh_calcul;
NODISCARD mh_calcul *mh_calcul_reserver(mh_app *app, mh_fond_fn fn, const char *id);
void mh_calcul_annuler(mh_calcul *t);
NODISCARD int mh_calcul_lancer(mh_calcul *t);

#endif
