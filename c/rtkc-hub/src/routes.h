/*
 * Routeur du hub C : table de toutes les routes du hub Rust (routes_table.c, produite par
 * tools/routes_rust.py), recherche d'une route, garde du navigateur et répartition.
 */
#ifndef MH_ROUTES_H
#define MH_ROUTES_H

#include "compat.h"
#include "app.h"

/* Routes de dépôt volumineux (limite au-delà de MH_BODY_LIMIT). Leur gestionnaire est appelé une
 * première fois AVANT la lecture du corps : il doit appeler mh_body_deferred (app.h) juste après
 * le contrôle du compte ou du jeton, à l'endroit où le Rust extrait `Bytes`. Sans cet appel, la
 * route répondrait toujours sans avoir lu son corps. */
#define MH_LIMIT_ROVER_PPK ((size_t)32 * 1024 * 1024 + 4096)
#define MH_LIMIT_SAUVEGARDE ((size_t)2 * 1024 * 1024)
#define MH_LIMIT_RELEASE ((size_t)256 * 1024 * 1024 + 4096)
#define MH_LIMIT_FIRMWARE ((size_t)128 * 1024 * 1024 + 4096)
/* pairing_routes() : RequestBodyLimitLayer::new(16 * 1024) */
#define MH_LIMIT_PAIRING ((size_t)16 * 1024)

extern const mh_route mh_routes[];

typedef struct {
	const mh_route *route;   /* route retenue (chemin et méthode), ou NULL */
	bool path_matched;       /* le chemin existe (405 si la méthode ne va pas) */
	char allow[96];          /* méthodes du chemin, comme l'en-tête allow d'axum */
	bool api;                /* sous /api/v1 : erreurs JSON du document 5 */
	size_t max_body;         /* limite du corps pour cette requête */
	/* Paramètres : tranches dans le chemin brut (décodées par mh_route_params). */
	const char *pnames[MH_MAX_PARAMS];
	mh_slice pvals[MH_MAX_PARAMS];
	size_t nparams;
} mh_match;

/* Recherche (fonction pure : fuzzée). */
void mh_route_find(const mh_http_head *h, mh_match *m);

/* Garde du navigateur avant lecture du corps (Host, Origin, pré-vol CORS des rovers) puis
 * limite du corps annoncé (413). Rend vrai si une réponse a été écrite dans c->resp. */
NODISCARD bool mh_precheck(mh_ctx *c, const mh_match *m);

/* Exécute la route (ou 404/405/501) puis les en-têtes communs (allow, CORS). */
void mh_dispatch(mh_ctx *c, const mh_match *m);

#endif
