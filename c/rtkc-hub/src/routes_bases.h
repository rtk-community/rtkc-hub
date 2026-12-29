/* Outils communs des routes des bases (routes_bases.c, routes_bases_w.c). */
#ifndef MH_ROUTES_BASES_H
#define MH_ROUTES_BASES_H

#include "comptes.h"
#include "serde.h"

/* Path<String> : texte décodé et sa longueur, ou nullptr et la réponse 400 d'axum écrite. */
NODISCARD const char *mh_bases_path(mh_ctx *c, const char *name, size_t *len);
/* bases::check_owner : 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_bases_check_owner(mh_ctx *c, mh_db *db, const mh_user *u, const char *mp, size_t mpl);
/* short_text du Rust : champ absent, ou d'au plus `max` caractères et sans caractère de contrôle. */
NODISCARD bool mh_bases_texte_court(const mh_field *f, size_t max);
/* bases::load : 0 et la valeur JSON (à libérer), ou -1 et l'erreur écrite (404 si absente). */
NODISCARD int mh_bases_load(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, json_t **out);

/* bases::set_state_inner : état changé (motif `reason`), suite vers le caster, événement ; la
 * réponse (fiche de la base, ou l'erreur) est écrite dans c->resp. Règle de validation
 * (bases_validation.h) : `peut_valider` vrai seulement pour l'action de validation d'un opérateur ou
 * d'un administrateur ; un passage refusé répond 409 sans rien changer. Cette action lève l'attente de NEAR
 * d'une mise en service automatique (near.h), au nom de `compte`. `from` (16 octets, peut être nul) : état
 * d'avant le changement (vide si la base est introuvable). */
json_t *mh_attente_liste(mh_db *db);
void mh_attente_suivre(mh_app *app, void *arg);
void mh_bases_set_state_inner(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, const char *state, size_t sl,
			      const char *reason, bool peut_valider, int64_t compte, char from[16]);

/* Bases d'une action groupée : « mountpoints » ou « filter » (celui de la liste), 5 000 au plus. */
enum { MH_BASES_FILTRE_N = 7, MH_BASES_LOT_MAX = 5000 };
typedef struct {
	char **mps;
	size_t *mpl, n;
	bool a_moi; /* noms alloués ici (filtre), sinon empruntés au corps */
} mh_bases_choix;
/* Champs du filtre, à donner à la structure « ListQuery » du corps. */
void mh_bases_filtre(mh_field q[MH_BASES_FILTRE_N]);
/* 0, ou -1 et la réponse écrite. À libérer par mh_bases_choix_liberer dans tous les cas. */
NODISCARD int mh_bases_choisir(mh_ctx *c, mh_db *db, const mh_field *noms, const mh_field *filtre,
			       const mh_field q[MH_BASES_FILTRE_N], mh_bases_choix *out);
void mh_bases_choix_liberer(mh_bases_choix *ch);

#endif
