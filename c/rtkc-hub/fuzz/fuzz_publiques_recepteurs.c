/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : corps de PUT /api/v1/public-pages/receivers (src/publiques_recepteurs.c),
 * envoyé par un administrateur mais quelconque ici. L'entrée est coupée au premier octet nul : la
 * partie avant est la liste gardée (« avant »), la partie après le corps de la demande.
 *
 * Propriétés : jamais de plantage ; refus = rien de rendu et une raison ; accepté = forme gardée
 * (au plus MH_PUBR_MAX récepteurs, MH_PUBR_HISTO_MAX lignes d'historique de trois champs,
 * compatibilité connue, textes sans caractère de commande) ; réappliquer la même liste ne change
 * rien et ne note rien.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "publiques_recepteurs.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool sans_commande(const char *s)
{
	for (; s != nullptr && *s != 0; s++)
		if ((unsigned char)*s < 0x20 || *s == 0x7f)
			return false;
	return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const uint8_t *nul = memchr(data, 0, size);
	size_t na = nul != nullptr ? (size_t)(nul - data) : 0;
	const uint8_t *dem = nul != nullptr ? nul + 1 : data;
	size_t nd = nul != nullptr ? size - na - 1 : size;
	json_t *avant = na != 0 ? json_loadb((const char *)data, na, 0, nullptr) : nullptr;
	json_t *demande = json_loadb((const char *)dem, nd, 0, nullptr);
	json_t *apres = nullptr;
	mh_pubr_bilan b;
	char raison[256] = "";
	int rc = mh_pubr_appliquer(avant, demande, 1700000000, &apres, &b, raison, sizeof raison);
	if (rc != 0) {
		if (apres != nullptr || raison[0] == 0)
			abort();
	} else {
		const json_t *l = json_object_get(apres, "receivers"), *h = json_object_get(apres, "history");
		if (!json_is_array(l) || !json_is_array(h) || json_array_size(l) > MH_PUBR_MAX ||
		    json_array_size(h) > MH_PUBR_HISTO_MAX)
			abort();
		size_t i;
		const json_t *x;
		json_array_foreach(l, i, x)
		{
			if (mh_pubr_compat(json_string_value(json_object_get(x, "compat"))) < 0 ||
			    !sans_commande(json_string_value(json_object_get(x, "brand"))) ||
			    !sans_commande(json_string_value(json_object_get(x, "note_fr"))))
				abort();
		}
		json_array_foreach(h, i, x)
		{
			if (json_object_size(x) != 3)
				abort();
		}
		/* même liste une seconde fois : rien ne change */
		json_t *encore = json_pack("{s:O}", "receivers", (json_t *)l), *apres2 = nullptr;
		mh_pubr_bilan b2;
		if (mh_pubr_appliquer(apres, encore, 1700000001, &apres2, &b2, raison, sizeof raison) != 0 ||
		    b2.ajoutes + b2.retires + b2.changes != 0 || !json_equal(apres, apres2))
			abort();
		json_decref(encore);
		json_decref(apres2);
	}
	json_decref(apres);
	json_decref(avant);
	json_decref(demande);
	return 0;
}
