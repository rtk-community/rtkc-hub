# c_port/rover-integrite — niveau de protection du rover (mission un agent, suite, partie 2)

Au lieu de dire seulement « FIX », le rover annonce un **rayon garanti** (en plan et en hauteur) avec
une probabilité d'erreur choisie, et une **alerte** quand il ne peut plus garantir un rayon utile.

Bibliothèque C23 **sans dépendance** (du calcul seul, `libm`) : elle ne lit aucune mesure. Elle reçoit
ce que le moteur du rover sait de sa solution et ce que le réseau lui a annoncé, et rend le rayon.
Elle est indépendante d'`espace-rover` : rien n'y est branché. Résultats et preuve :
`docs/rover-integrite/resultats.md`.

## Compiler et essayer

```sh
cd c_port/rover-integrite
make                 # essais (gcc-14 par défaut)
make CC=clang-18
make normes          # gcc-14 et clang-18, -std=c23 -Wall -Wextra -Wpedantic -Werror, essais joués
make asan            # essais sous ASan + UBSan (clang-18)
```

Il n'y a pas de lecteur d'octets dans cette bibliothèque (ni fichier, ni message) : pas de cible de
fuzz. Les entrées sont des nombres ; les valeurs impossibles (non finies, négatives) sont refusées ou
donnent une alerte, et c'est essayé.

## Ce que la bibliothèque reçoit et rend (`include/rover_integrite/ri_niveau.h`)

| Entrée (`ri_entree`) | D'où elle vient |
|---|---|
| solution fixée ou flottante, son écart-type (est, nord, haut) | le moteur du rover |
| écart entre la solution fixée et la solution flottante, écart-type de la flottante | le moteur du rover |
| taux de succès de la fixation des entiers, rapport du test de fixation | le moteur du rover |
| incertitude des corrections | le réseau (VBS+ : écart-type de l'interpolation ; PPP-RTK : incertitude du modèle régional) |
| mode dégradé | le réseau (code seul, rien à servir) |

| Sortie (`ri_niveau`) | Sens |
|---|---|
| `plan_m`, `haut_m` | rayons garantis (infinis si rien ne peut être garanti) |
| `base` | la solution sur laquelle le rayon est bâti : fixée, flottante, aucune |
| `alerte`, `motifs` | alerte, et pourquoi : entiers pas assez sûrs, rapport trop faible, solutions en désaccord, rayon au-delà de la limite, mode dégradé, information manquante |

Le rayon est le plus grand de ce qu'exigent trois hypothèses :

1. **tout va bien** : rayon = K × écart-type du moteur, gonflé d'un facteur mesuré au banc, plus un
   plancher, plus l'incertitude annoncée par le réseau. K vient du risque choisi (loi de Rayleigh en
   plan, loi normale en hauteur) ;
2. **les entiers sont peut-être faux** : si la probabilité d'échec de la fixation dépasse la part de
   risque qui lui est allouée (ou si le rapport du test est sous un seuil, quand ce réglage est
   activé), la fixation n'est pas crue ; le rayon est celui de la solution flottante, élargi de l'écart
   entre les deux solutions ;
3. **les deux solutions se contredisent** : si la solution fixée s'écarte de la flottante plus que la
   dispersion de celle-ci ne le permet, même repli, et alerte.

`ri_bilan` est le compteur de la preuve : il confronte le rayon annoncé à l'erreur vraie (connue au
banc seulement) et compte les dépassements, les époques trompeuses (erreur au-delà de la limite
d'alerte sans alerte) et le délai d'alerte.

## Réglages par défaut (`ri_reglages_defaut`)

| Réglage | Valeur | Sens |
|---|---|---|
| `risque` | 10⁻³ par époque | probabilité que l'erreur dépasse le rayon sans alerte |
| `part_entiers` | 0,1 | part de ce risque allouée à une mauvaise fixation |
| `gonflement_fixe` | 1,5 | facteur sur l'écart-type du moteur, solution fixée (mesuré au banc) |
| `gonflement_flot` | 3 | de même, solution flottante (mesuré au banc) |
| `plancher_plan_m`, `plancher_haut_m` | 5 mm, 10 mm | ce que l'écart-type du moteur ne compte pas |
| `hdop_reseau`, `vdop_reseau` | 1 et 1,5 | passage de l'incertitude des corrections à la position |
| `separation_k` | 4 | écart fixé − flottant admis, en écarts-types gonflés du flottant |
| `ratio_min` | 0 (éteint) | rapport de la fixation sous lequel elle n'est pas crue |
| `limite_plan_m`, `limite_haut_m` | 10 cm, 20 cm | limites d'alerte de l'utilisateur |

## Essais

- `tests/t_niveau.c` (5) : `les_quantiles_sont_ceux_des_tables`,
  `une_fixation_sure_donne_un_rayon_de_quelques_centimetres`,
  `une_fixation_peu_sure_ou_contredite_retombe_sur_le_flottant_et_alerte`,
  `une_solution_flottante_ou_un_mode_degrade_n_ont_pas_de_rayon_utile`,
  `le_bilan_compte_les_depassements_et_le_delai_d_alerte`.
- Au banc de VBS+ (`c_port/vbs-plus/tests/t_banc.c`) :
  `le_rayon_annonce_par_le_rover_borne_son_erreur_vraie`.

## La preuve au banc

Le banc de VBS+ compile ces sources. Avec `--protection`, il calcule le rayon à chaque époque du
rover de la voie VBS+, le confronte à l'erreur vraie et écrit le bilan dans son journal ; avec
`--integrite FICHIER`, il écrit en plus une ligne par époque et par rover (ce que le rover sait, le
rayon, l'erreur vraie). Réglages : `--protection-risque P`, `--protection-gonflement G`,
`--protection-ratio R`, `--protection-limites PLAN_CM,HAUT_CM`. Sans ces options, le banc est
identique au bit près.

## Ce qui n'est pas fait

- Rien n'est branché dans `espace-rover` ni dans l'application Android : la bibliothèque est prête à
  l'être, c'est une décision du propriétaire.
- Le rayon borne **une époque**, pas une trajectoire ; il n'y a pas de séparation de solutions
  complète (rejouer la solution sans chaque satellite).
- Les facteurs de gonflement sont mesurés sur le **simulateur** du banc et sur le moteur du rover
  d'évaluation (`ge_baseline`) : sur un vrai récepteur (UM980), l'écart-type annoncé n'est pas le
  même, et ils sont à remesurer.

## Écarts aux règles du port (`c_port/REGLES.md`)

Comme `c_port/vbs-plus/` : code nouveau, sans équivalent Rust, donc sans oracle ; les essais
comparent à des valeurs de tables et à la vérité du simulateur.
