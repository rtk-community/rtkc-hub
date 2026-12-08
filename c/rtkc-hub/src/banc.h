/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles du banc (récepteurs sur une même antenne), celles de bin/gnss_qc.rs (benches) : écart
 * maximal des positions 1005 à leur moyenne avant l'alerte « banc », cadence de la comparaison,
 * durée d'un instantané du ciel (stream_sky). Une seule définition, lue par gnss-qc (qc_main.c) et
 * rendue telle quelle par GET /api/v1/benches?detail=true (page Vigie « Banc »), pour que la page
 * montre la règle appliquée et non une copie.
 */
#ifndef MH_BANC_H
#define MH_BANC_H

#define MH_BANC_ECART_MAX_M 0.05
#define MH_BANC_CADENCE_MS 30000
#define MH_BANC_CIEL_FENETRE_S 60

#endif
