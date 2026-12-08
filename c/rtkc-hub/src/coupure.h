/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durée de coupure d'une mise à jour du hub, PROPRE AU HUB C (décision du propriétaire du 16/12) :
 * cœur pur, sans base (route : routes_systeme_c.c).
 *
 * Mesure honnête, sans rien deviner : l'agent de la machine envoie un relevé toutes les
 * `intervalle` secondes (30) ; pendant que le hub redémarre, ses relevés n'arrivent pas. Le plus
 * grand écart G entre deux relevés reçus autour de la mise à jour (de `debut` − 2 intervalles à
 * `fin` + 10 min) borne la coupure : au plus G secondes, au moins G − intervalle (0 au moins).
 * L'agent est lui aussi relancé par la mise à jour : la borne haute compte aussi son redémarrage.
 * Sans relevé avant le début ou après la fin de la mise à jour, la mesure n'est pas possible
 * (état « pending » tant que la fenêtre n'est pas close, sinon « no_reports »).
 */
#ifndef MH_COUPURE_H
#define MH_COUPURE_H

#include <jansson.h>
#include <stddef.h>

#include "compat.h"

#define MH_COUPURE_APRES_S 600.0

/* `t` : instants des relevés reçus (secondes Unix, dans n'importe quel ordre ; modifié : trié).
 * Rend {state: measured|pending|no_reports, gap_s, lower_s, upper_s, reports, interval_s}. */
NODISCARD json_t *mh_coupure_mesurer(double *t, size_t n, double debut, double fin, double intervalle,
				     double maintenant);

#endif
