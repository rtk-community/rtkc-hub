/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Carte de chaleur de GET /api/v1/rovers/stats (`heatmap`) : exactement le même résultat que la
 * requête du hub Rust (SQL_ROVERS_STATS, api/rovers.rs : stats), calculé plus vite.
 *
 * Le Rust compte, par case de 0,1°, les sessions distinctes qui y ont un point GGA :
 *   round(g.lat::numeric, 1), round(g.lon::numeric, 1), count(DISTINCT g.session_id), seuil 3.
 * Sur un hub chargé (3 millions de points en 24 h), cela coûte 8 s : chaque point passe deux fois
 * par le type numeric (conversion du flottant puis arrondi), puis tous les points sont triés (sur
 * disque) pour le count(DISTINCT), en un seul processus (rs est une CTE lue plusieurs fois).
 *
 * Version récrite, même résultat au bit près :
 *   1. case de chaque point calculée en flottant quand c'est sûr : si |x| < 1000 et que 10·|x| est
 *      à plus de 1e-9 d'un demi-entier, la case est signe(x)·floor(10·|x| + 0,5), le même entier
 *      que donne round(x::numeric, 1)·10 (x::numeric garde 15 chiffres significatifs, soit un
 *      écart au plus de 5e-13 pour |x| < 1000, et le calcul flottant de 10·|x| se trompe d'au plus
 *      1,2e-12 : aucun des deux ne peut changer de côté d'une limite de case, ni tomber dessus) ;
 *      sinon (point près d'une limite « .x5 », |x| ≥ 1000, NaN, infini), round(x::numeric, 1)
 *      comme le Rust. La case sort en numeric : entier::numeric * 0.1 (une décimale, comme round(…,
 *      1) ; « -0 » donne 0.0, comme le Rust) ;
 *   2. une ligne par (session, case) d'abord, puis le nombre de lignes par case (= le nombre de
 *      sessions distinctes de la case, les identifiants de session n'étant jamais nuls) ;
 *   3. les sessions sont reprises des conditions de rs (même texte, même now() dans la requête)
 *      au lieu de la CTE : PostgreSQL peut alors répartir la lecture des points sur plusieurs
 *      processus ;
 *   4. le Rust n'ordonne pas json_agg(c) ; PostgreSQL ne sait calculer count(DISTINCT …) que sur
 *      des lignes triées par les clés du GROUP BY, ses cases sortent donc par (lat, lon) croissants
 *      (ordre de numeric) : la version récrite le dit (`ORDER BY c.lat, c.lon`).
 *
 * Le reste de la requête est le texte du Rust, tel quel : à la construction, tools/rovers_carte_gen.c
 * remplace le seul morceau de la carte dans SQL_ROVERS_STATS, après contrôle (aux blancs près) que
 * ce morceau et la définition de rs sont bien ceux attendus, et écrit la requête obtenue dans
 * $(B)/gen/rovers_stats_carte.h (tableau constant SQL_ROVERS_STATS_CARTE, comme sql_rust.h : aucune
 * requête n'est construite à l'exécution). Si le Rust change l'un des deux, la construction
 * s'arrête : rien n'est remplacé en silence. Essai : test-rovers-carte (et essai-rovers-carte sur
 * une base jetable, contre la requête du Rust).
 */
#ifndef MH_ROVERS_CARTE_SQL_H
#define MH_ROVERS_CARTE_SQL_H

#include "compat.h"

/* Le point g.<x> est loin d'une limite de case (calcul flottant sûr). */
#define MH_CARTE_SUR(x)                                                                                               \
	"abs(g." x ") < 1000 AND abs(abs(g." x ") * 10 - floor(abs(g." x ") * 10) - 0.5) > 1e-9"

/* Carte de chaleur récrite (valeur du champ `heatmap`) : SESSIONS est la requête des identifiants
 * de session retenus, FILTRE une condition en plus sur g (vide, ou « AND … »). */
#define MH_CARTE_SQL(SESSIONS, FILTRE)                                                                                \
	"COALESCE((SELECT json_agg(c ORDER BY c.lat, c.lon) FROM ("                                                  \
	" SELECT d.lat, d.lon, count(*) AS sessions FROM ("                                                           \
	" SELECT DISTINCT k.session_id, COALESCE(k.fa::numeric * 0.1, k.na) AS lat,"                                  \
	" COALESCE(k.fo::numeric * 0.1, k.no) AS lon"                                                                 \
	" FROM (SELECT DISTINCT g.session_id,"                                                                        \
	" CASE WHEN " MH_CARTE_SUR("lat") " THEN sign(g.lat) * floor(abs(g.lat) * 10 + 0.5) END AS fa,"              \
	" CASE WHEN " MH_CARTE_SUR("lat") " THEN NULL ELSE round(g.lat::numeric, 1) END AS na,"                      \
	" CASE WHEN " MH_CARTE_SUR("lon") " THEN sign(g.lon) * floor(abs(g.lon) * 10 + 0.5) END AS fo,"              \
	" CASE WHEN " MH_CARTE_SUR("lon") " THEN NULL ELSE round(g.lon::numeric, 1) END AS no"                       \
	" FROM gga_points g WHERE g.session_id IN (" SESSIONS ")" FILTRE ") k) d"                                     \
	" GROUP BY 1, 2 HAVING count(*) >= 3) c), '[]'::json)"

/* Copie de `sql` (texte de SQL_ROVERS_STATS) où le morceau `heatmap` du Rust est remplacé par la
 * version récrite ; à libérer par free. Nul si le morceau ou la définition de rs ne sont pas ceux
 * attendus (aux blancs près, chacun exactement une fois) ou si la mémoire manque. */
NODISCARD char *mh_rovers_carte_remplacer(const char *sql);

#endif
