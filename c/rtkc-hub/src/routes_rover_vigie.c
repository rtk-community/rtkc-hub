/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /rover-vigie-sw.js : service worker de l'application web des rovers (page Vigie /rover),
 * PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404). Le fichier est
 * vigie/rover-sw.js, intégré au programme (vigie.h) : rien n'est lu sur le disque, rien ne vient de
 * crates/. Servi à la racine pour que sa portée puisse couvrir /rover. 404 si /rover est éteinte.
 * Lié au seul serveur, comme la table des fichiers Vigie (mk/publiques.mk).
 */
#include <pthread.h>
#include <string.h>

#include "csp.h"
#include "routes.h"
#include "routes_publiques.h"
#include "vigie.h"

#include "mh_common.h"

void mh_h_c_seul_rover_sw(mh_ctx *c);

static pthread_once_t une_fois = PTHREAD_ONCE_INIT;
static char *csp_sw; /* gardée jusqu'à l'arrêt ; nul si la mémoire a manqué */

static void calculer(void)
{
	csp_sw = mh_csp_pour(MH_CSP_SERVICE, "", 0, nullptr, 0);
}

void mh_h_c_seul_rover_sw(mh_ctx *c)
{
	if (!mh_publiques_rover_allumee(c->app, nullptr)) {
		c->resp.status = 404;
		return;
	}
	const vg_fichier *f = vg_cherche(mh_vigie, mh_vigie_n, "rover-sw.js", strlen("rover-sw.js"));
	pthread_once(&une_fois, calculer);
	if (f == nullptr || csp_sw == nullptr) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "service worker des rovers", 0);
		return;
	}
	mh_resp_static(c, 200, f->mime, (const char *)f->octets, f->taille);
	mh_resp_header(&c->resp, "cache-control", "no-cache");
	/* La politique d'un service worker est celle de la réponse qui porte son script. */
	mh_csp_page_entete(c, csp_sw);
}
