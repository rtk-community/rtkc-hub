# Levé absolu : sources communes au hub et à la Station

Le hub et la Station calculent la position d'une base avec **les mêmes fichiers**, copiés octet pour octet. Ils restent
au hub, dans `c/rtkc-hub/src/` ; une correction se fait ici, jamais dans la copie.

| Fichier | Rôle |
|---|---|
| `buf`, `text`, `json`, `chrono`, `compat.h`, `mh_common.h` | outils de texte, de JSON et de dates |
| `ppp_cli`, `ppp_post` | la commande `post` : un calcul PPP sur des fichiers |
| `leve_outils` | fonctions pures communes au levé et au PPP en direct |
| `leve_calcul` | jours, familles de produits, décompression, calculs d'un levé, résultat ; lecture des fichiers pour la règle N |
| `leve_controle` | règle N : mesures, écarts, décision ; ni fichier, ni réseau, ni horloge |
| `leve_controle_raisons.def` | liste fermée des raisons, lue par le C et par Python |
| `disque_reserve.h` | réserve de disque : un gros fichier n'est pas écrit sur un disque presque plein (POSIX seulement) |
| `leve_adoption`, `leve_adoption_texte` | codes, valeurs en JSON et en « clé=valeur », textes en français et en anglais |

Elles ne demandent que le port du codec et du moteur (`c_port`), Jansson, zlib et la bibliothèque mathématique. Ni
PostgreSQL, ni libevent, ni OpenSSL, ni extension de la glibc (`-D_POSIX_C_SOURCE=200809L`).

La règle est décrite dans [`adoption-leve.md`](adoption-leve.md). Celui qui appelle dit dans `mh_survey_input` ce que lui
seul sait : antenne en place, base voisine (N12), position autonome (N13). `MH_LEVE_SANS_OBJET` : la question ne se
pose pas. Une réponse oubliée vaut « inconnu », donc un refus.

`mh_survey_compute` reçoit **la fonction qui exécute `post` et `mesures`** : le hub lance un programme à part
(`mh_survey_post_programme`, `src/survey.c`), qui n'hérite de rien ; la Station peut appeler le calcul dans son propre
processus (`mh_survey_post_direct`). Restent propres au hub : téléchargement, dépôt manuel, recherche des produits.

`make check-leve-partage` (dans `make check`) compile et lie la liste seule, avec gcc et clang, puis vérifie sur des
mesures simulées que le levé est celui de `mh-ppp survey`, au bit près.

`build/mh-leve-regles` répond à la même règle en ligne de commande, pour les scripts de l'épreuve : `N`, `MESURES`,
`ECARTS`. Pour `N`, une mesure non donnée est inconnue, donc refusée si la règle en a besoin. La première règle d'adoption (commit b565f496) est gardée dans `tools/regle-h/`, pour la comparaison seulement.

**Satellites sans antenne** : `post --sat-antennas`, l'option du levé, écarte du calcul ceux qui ont orbite et horloge mais
pas d'antenne dans la table, et rend leurs noms (`satellites_without_antenna`) et le nombre des autres
(`satellites_with_antenna`). Au-delà de trois, la table est sans doute trop vieille : le levé est à confirmer. Si aucun satellite employé n'y est,
rien n'est écarté : la règle N refuse le levé, et la commande `mh-ppp survey` s'arrête avec une erreur. Les avertissements
du levé nomment une fois chaque satellite écarté par l'un de ses calculs (retenu, contrôle, moitiés, dernières heures), et chaque satellite
dont une bande n'a pas de variation dans la table (`satellites_without_variation`).

## Ajouts à la règle N

Champs, raisons et options ajoutés après la première version de la règle. Rien n'est renommé ni retiré.

Un résultat enregistré qui n'a pas la clé `part_calculee` vient d'une version de passage : il est jugé sur le reste, et
toujours à confirmer (`older_version`). Une clé présente et nulle, ou une clé non donnée à `mh-leve-regles N`, est
« inconnue » : la valeur la plus sévère s'applique, jamais `ok`.

### Raisons

| Raison | Contrôle | Verdict | Quand |
|---|---|---|---|
| `interval_not_supported` | N4 | refusé | le pas moyen des solutions dépasse 60 s ; pas inconnu ou irrégulier : sans effet |
| `incomplete_solution` | N4 | refusé | moins de 95 % des époques présentes ont une solution, ou part inconnue |
| `satellites_excluded` | N1 | à confirmer | plus de `MH_LEVE_ECARTES_MAX` satellites écartés du calcul (**provisoire**, 3), ou nombre inconnu |
| `end_differs` | N9 | à confirmer | les 4 dernières heures calculées seules s'écartent de la position retenue de plus de `MH_LEVE_FIN_M`, en plan ou en hauteur (**provisoire**, 2 cm) |
| `end_missing` | N9 | à confirmer | elles ne donnent pas de position, ou écart inconnu |

Propres au hub, jamais rendues par `mh-leve-regles` ni par la Station (`LEVE_RAISON_HUB`) : `base_archived`,
`antenna_changed_since`, `marker_height_changed`, `too_far_from_base` (refusé) ; `antenna_moved_since`,
`antenna_height_changed`, `far_from_base` (à confirmer). Elles ne sont jugées que si l'appelant remplit
`mh_leve_mesures.base` ([`adoption-leve.md`](adoption-leve.md)).

### Clés de `mesures_n` et de `mh-leve-regles N`

| Clé | Contrôle | Contenu | Inconnue |
|---|---|---|---|
| `duree_calcul_h` | N4 | pas couverts par le calcul retenu × 30 s (ou le pas de la base, s'il est plus long) ; la durée jugée est la plus courte avec `duree_h` | `too_short` |
| `trou_calcul_h` | N5 | plus grand trou entre deux solutions du calcul retenu ; le trou jugé est le plus grand avec `trou_h` | `long_gap` |
| `part_calculee` | N4 | pas couverts par le calcul retenu ÷ époques présentes, au plus 1 | `incomplete_solution` |
| `pas_calcul_s` | N4 | pas moyen des solutions du calcul retenu (`step_s`), en secondes ; nul s'il est irrégulier | aucun effet seule : `part_calculee` refuse déjà ce qui est inconnu |
| `part_4gal_calcul` | N7 | pas où le calcul GPS + Galileo a employé au moins 4 Galileo, avec la phase de deux bandes ÷ pas couverts par le calcul retenu ; il faut 0,80, comme pour `part_4gal` | `no_second_opinion` |
| `fin_plan_m`, `fin_haut_m` | N9 | position des 4 dernières heures calculées seules (`post --start`, fin de la dernière solution moins 4 h, mêmes satellites que le calcul retenu) contre la position retenue ; session de 4 h ou moins : écart nul, le même calcul | `end_missing` |

Ces clés forment un groupe à part (`MH_LEVE_CLES_CALCUL`) : les réponses de `MESURES` et d'`ECARTS` ne changent pas, un
script qui refuse une clé de trop continue de marcher.

### Résultat du levé (`mh_survey_compute`)

| Champ | Contenu |
|---|---|
| `warnings_text` | mêmes avertissements que `warnings`, dans le même ordre : `code`, `fr`, `en` (`mh_survey_sans_propres` le retire) |

Codes : `antenna_not_in_table`, `no_antenna_model`, `calibration_band_missing`, `rapid_products`, `no_phase_bias`,
`too_few_solutions`, `irregular_measurements`, `short_session`, `gps_only_position`, `solutions_differ`,
`satellites_without_antenna`, `satellites_without_variation`.

### `post --sat-antennas`

Champs ajoutés au résumé :

| Champ | Contenu |
|---|---|
| `steps` | pas de `--decimate` qui ont au moins une solution |
| `longest_gap_s` | plus long intervalle entre deux solutions, en secondes |
| `galileo_steps` | pas où la solution emploie au moins 4 Galileo, avec la phase de deux bandes |

`satellites_ecartes` existait déjà, « pour information » : elle est maintenant jugée, et une clé non donnée est à confirmer.

`post --decimate` sur des fichiers garde aussi une époque à moins d'une demi-seconde de son pas (`MH_LEVE_HEURE_S`), quand
ce pas n'a aucune époque à l'heure exacte. Les calculs dont les heures étaient déjà exactes ne changent pas d'un bit.
