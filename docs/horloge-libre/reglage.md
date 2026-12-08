# VBS+ et bases à horloge libre : journal du réglage

Protocole : `docs/horloge-libre/protocole.md`. Tout ce qui est écrit ici est mesuré sur des **jours de réglage**
(déjà vus) : ce sont des chiffres de réglage, pas des preuves.

## Première mesure, avant tout code du VBS+ : la cause supposée est-elle la bonne ? (06/12/2026)

Le protocole (§ 6) demande de vérifier la cause avant d'écrire la correction. Outil : une option de diagnostic du
banc, `--horloges-ramenees`, qui ramène à l'instant nominal les mesures de **toutes** les stations à la lecture des
fichiers (elle agit donc sur les quatre voies à la fois ; ce n'est pas la correction du VBS+). Le banc écrit aussi,
dans son journal, le plus grand écart d'horloge de chaque station. Binaire de travail, contrôles complets pas encore
rejoués : c'est un essai d'outil.

Passage idf-a du 19/11/2026 à 20 h (IGNP est la base la plus proche du rover MLVL, à 12 km), service GPS + Galileo,
joué deux fois :

| | Sans l'option | Mesures ramenées à l'instant nominal |
|---|---:|---:|
| Plus grand écart d'horloge d'IGNP | 0,184 ms | 0,184 ms (ramené) |
| Plus grand écart d'horloge des sept autres stations | 0,0000 ms | 0,0000 ms |
| Mesures de liaison accordées par le niveau commun du VBS+ | 21 735 | 498 839 |
| VBS+, second rover : époques fixées (sur 3 600) | 1 037 | 3 465 |
| VBS+, second rover : époques de fausse fixation | 254 | 5 |
| VBS+, premier rover : époques fixées | 556 | 2 273 |
| VRS, second rover : époques fixées | 3 576 | 3 576 |
| VRS, premier rover : époques fixées | 1 267 | 1 267 |
| Base seule et VBS, les deux rovers | inchangés | inchangés |

**La cause supposée est la bonne** : une fois les mesures d'IGNP ramenées à l'instant nominal, le VBS+ fixe autant
que le VRS pour le second rover et presque deux fois plus pour le premier, et ses fausses fixations passent de 254
à 5 époques. Les voies qui passent par le cœur réseau du dépôt ne changent pas : il traite déjà l'horloge.

Ce qui reste à faire, dans l'ordre : regarder les 5 époques restantes ; mettre la correction dans le VBS+ livré
(`src/`) plutôt que dans la lecture des fichiers ; une scène simulée avec une base à l'horloge décalée ; les
essais ; le critère H0 (rien ne change sans horloge libre).

## Ce que la simulation montre, et la correction (06/12/2026)

### L'écart d'horloge entre bases, pas l'écart absolu

Le simulateur du dépôt donne à chaque station une horloge de 50 µs + 10 µs × (rang + 1), soit 60 à 120 µs pour les
bases, et prend la mesure à l'instant décalé, comme un vrai récepteur. IGNP, elle, est à 178–184 µs des autres
stations (toutes à 0,01–0,03 µs), sans saut, avec une dérive lente (6 µs en 75 minutes ; option `--horloges`).
Scène calme, maille de 30 km, graine 1, rover à 7,5 km, premier rover d'évaluation :

| Horloges | Écart à l'entier du niveau commun | VBS+, époques fixées (VRS : environ 3 160) |
|---|---:|---:|
| Celles du simulateur (60 à 120 µs) | 0,054 cycle | 3 161 |
| Base 1 à 200 µs | 0,094 | 2 314 |
| Base centrale à 0 µs | 0,109 | 2 244 |
| Base centrale à 200 µs | 0,116 | 2 731 |

C'est l'écart **entre** bases qui compte. Le second rover d'évaluation n'est pas touché en simulation, alors qu'il
l'était fortement sur le réel : **la simulation ne reproduit qu'une partie du défaut**.

### La correction, essai rouge puis vert

`src/vp_horloge.c`, branché à l'entrée de la veille (`src/vp_veille.c`) : pour chaque base et chaque époque,
l'écart d'horloge est estimé (médiane, sur les satellites GPS et Galileo, du code moins la distance calculée) ;
au-delà de 1 µs, la part propre à chaque satellite (vitesse radiale × écart) est retirée du code et de la phase
avant que la veille, le niveau commun ou la fabrication ne les lisent. Réglage `horloge_seuil_s` (négatif : jamais).

- **Essai rouge** (commit à part) : interface et coquille vide ; les trois essais de `tests/t_horloge.c` échouent.
- **Première version, défaut trouvé par les contrôles** : elle retirait aussi le terme commun c × écart. Or l'écart
  n'est estimé qu'à 0,26 µs près d'une époque à l'autre : la phase de la base tremblait alors de dizaines de mètres,
  et la veille y voyait de faux sauts (essai `le_doppler_voit_un_saut_que_le_reste_ne_voit_pas`). Corrigé : le terme
  commun reste (c'est une horloge de récepteur ordinaire) ; le bruit de l'estimation ne pèse plus que vitesse ×
  0,26 µs, environ 0,2 mm.
- **Un essai mal posé, corrigé avant le vert** : le premier essai comparait des valeurs absolues ; il compare
  maintenant la part propre à chaque satellite (écart à la médiane de l'époque). Résultat : 0,2 mm sur le code et
  la phase, contre 13,6 cm sans correction.
- Trois essais de la veille comparaient les mesures propres aux mesures brutes « au bit près » ; ils les comparent
  maintenant aux mesures ramenées (les bases simulées ont des horloges de 60 à 120 µs).

### Le troisième essai : rouge, critère gardé, cause trouvée dans la correction (06/12/2026)

Critère fixé avant la correction : le VBS+ fixe au moins 98 % des époques du VRS, **et aucune époque de fausse
fixation**.

1. **Deuxième version** (part propre à chaque satellite retirée, terme d'horloge commun laissé dans les mesures
   rendues) : VRS 1 270 époques fixées, VBS+ 1 322, mais **4 époques de fausse fixation** (787 à 806 s, 10,0 à
   10,7 cm en hauteur). À ce moment, le premier rover d'évaluation était flottant à 10–12 cm sur toutes les voies, se
   fixait aussi faux avec la voie « base seule » et restait flottant avec le VRS. Je n'avais pas pu mesurer l'erreur
   de la station virtuelle du VBS+ (la sonde du banc ne la couvre pas) et j'avais écrit « cause non établie ».
   **Décision du propriétaire : garder le critère** et chercher la cause sans changer de scène ni de graine.
2. **Les contrôles complets ont montré la cause** : sur des scènes simulées ordinaires (toutes les bases à 60–120 µs),
   cette version faisait apparaître des fausses fixations du VBS+ là où il n'y en avait pas (19 vérifications de
   `t_banc` en échec). Sur un passage court à 2,5 km : 106 époques fixées au lieu de 377, 29 époques fausses au lieu
   de 0, et un biais de +15 cm en hauteur sur les positions flottantes. **Cause** : le logiciel du rover calcule la
   géométrie de la base à partir de sa pseudo-distance, qui porte le terme d'horloge c × écart ; il tient donc déjà
   compte de l'instant décalé. En retirant la géométrie sans retirer ce terme, la station envoyée devenait
   incohérente. Sur la scène du troisième essai, l'ancre (base centrale, à 0 µs) n'était pas corrigée, d'où un défaut
   plus discret.
3. **Version retenue** : la veille lit les mesures où seule la géométrie est ramenée (le terme commun reste, sans
   tremblement, pour ses comparaisons de chaque satellite à son passé) ; les **mesures propres rendues** au reste du
   VBS+ sont **entièrement** ramenées (géométrie et terme commun) : leur horloge et leur géométrie disent le même
   instant. Le tremblement du terme commun (erreur d'estimation de l'écart) disparaît dans toute différence entre
   stations, et ne pèse sur la géométrie vue par le rover que vitesse × 0,26 µs, environ 0,2 mm.
   - Troisième essai, **critère d'origine inchangé** : VRS 1 270, VBS+ 1 270, **aucune fausse fixation** : vert.
   - Le passage court à 2,5 km : 377 époques fixées et 0 fausse, comme sans correction.
   - `t_banc` (34), `t_reel` (15), `t_veille` (14), `t_horloge` (3) : verts (gcc-14).

**Ce qui n'est pas prouvé** : tout ceci est simulé, sur la graine 1 ; sur le réel, seul existe le passage idf-a du
19/11 mesuré avec l'option de diagnostic du banc (pas avec la correction livrée). Les critères H0 à H7 n'ont pas
été mesurés.
