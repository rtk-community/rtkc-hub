/* Outils communs des routes des bases (routes_bases.c, routes_bases_w.c). */
#ifndef MH_ROUTES_BASES_H
#define MH_ROUTES_BASES_H

#include "comptes.h"

/* Path<String> : texte décodé et sa longueur, ou nullptr et la réponse 400 d'axum écrite. */
NODISCARD const char *mh_bases_path(mh_ctx *c, const char *name, size_t *len);
/* bases::check_owner : 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_bases_check_owner(mh_ctx *c, mh_db *db, const mh_user *u, const char *mp, size_t mpl);
/* bases::load : 0 et la valeur JSON (à libérer), ou -1 et l'erreur écrite (404 si absente). */
NODISCARD int mh_bases_load(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, json_t **out);

/* bases::set_state_inner : état changé (motif `reason`), suite vers le caster, événement ; la
 * réponse (fiche de la base, ou l'erreur) est écrite dans c->resp. */
void mh_bases_set_state_inner(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, const char *state, size_t sl,
			      const char *reason);

#endif
