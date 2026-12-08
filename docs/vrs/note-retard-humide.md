# Note : retard humide par station, et le −25 mm de Marseille

15 novembre 2026. Note seulement, demandée par le propriétaire : pistes, gain attendu, risque.
Rien n'est changé dans le moteur.

## Le constat

À Marseille, la station virtuelle donne au rover une hauteur trop basse de 2 à 3 cm, tous les
jours : −21 mm en médiane sur les dix jours du banc RGP (`preuve-donnees-reelles.md`, « Hauteur
de Marseille »), −24 à −26 mm sur les 24 h de référence du 15 novembre
(`repetition-temps-reel.md`, #222). Les métadonnées des stations sont hors de cause (fiches de station
de l'IGN, #235). La station témoin (#236) mesure ce biais en direct : sur 20 époques fixées, il
vaut 30 mm en médiane et monte à 55 mm, si bien qu'au seuil de 5 cm elle retire la zone de
Marseille trois fois dans la journée.

La station témoin a aussi montré un effet voisin : quand l'antenne d'une base monte de 20 cm
puis redescend, le témoin reste décalé d'environ 3 cm pendant des heures (`station-temoin.md`,
#236). *Mesure du 18/11 : ce n'était pas le cœur, mais le filtre du témoin ; voir #245.*

Ailleurs le même mécanisme est plus faible : Sète +10 mm en médiane avant le modèle d'altitude,
0 mm après ; Aix quelques millimètres.

## D'où il vient

1. **Le cœur estime le retard humide par liaison, pas par station.** Chaque liaison a deux
   états, le retard humide au zénith à chaque bout (`zwd_a_m`, `zwd_b_m`). Une même base a donc
   autant d'estimations que de liaisons, sans lien entre elles, et aucune valeur à elle.
2. **La station virtuelle interpole, satellite par satellite, la part non dispersive
   (troposphère et orbite) des corrections, à plat dans le triangle.** Le modèle standard
   (Saastamoinen, Niell) est ramené à la hauteur du point (`tropo.rs`), mais pas l'écart entre
   l'humidité réelle et ce modèle : celui-là est interpolé comme si le triangle était plat.
3. **Marseille est en bord de mer, sous son triangle et loin de son ancre** (Aix, 24 km, 167 m
   plus haut ; EXL2 et Camargue est sont au niveau de la mer). L'humidité réelle n'y suit pas
   une moyenne linéaire des sommets. Le banc mesure 15 mm d'écart non dispersif, en double
   différence, entre la correction interpolée et celle de Marseille remise dans le réseau.
4. **Le rover ne peut pas l'absorber.** Sur une ligne de longueur nulle, son filtre n'a qu'un
   millimètre de liberté pour la troposphère : un retard humide manquant de l'ordre du
   centimètre au zénith passe dans la hauteur, multiplié par 2 à 3.

## Pistes, de la moins risquée à la plus risquée

### A. Retard humide par station, estimé après la fixation, dans `gnss-vrs` seulement

À chaque époque, une fois les entiers fixés, les résidus non dispersifs des liaisons fermées
donnent, par moindres carrés, un retard humide au zénith par station (relatif à une station de
référence, plus éventuellement un gradient nord-est par station), lissé dans le temps. La
synthèse interpole alors ce champ de stations, avec une loi en altitude (décroissance
exponentielle, hauteur d'échelle d'environ 2 km), au lieu d'interpoler à plat chaque satellite.

- **Gain attendu** : ramener Marseille de −25 mm vers −5 à −10 mm, si l'essentiel de l'écart
  est bien un retard au zénith mal interpolé (le banc ne le prouve pas encore) ; quelques
  millimètres à Sète et Aix. La station témoin dirait directement si le biais baisse.
- **Risque** : faible pour les entiers, puisque la fixation ne change pas (le cœur n'est pas
  touché). Risque sur la station virtuelle : un champ mal estimé déplacerait tous les rovers
  d'une zone. À juger sur les 40 cas RGP, les 24 h de répétition et la station témoin.
- **Taille** : moyenne (estimateur, lissage, interpolation, essais).

### B. Retard humide des bases par leur PPP

Le hub calcule déjà un PPP des bases. Son retard humide au zénith, toutes les quelques minutes,
servirait d'a priori par station (au lieu de Saastamoinen à 50 % d'humidité), dans le cœur et
dans la synthèse.

- **Gain attendu** : du même ordre que A, avec une valeur absolue (pas seulement relative).
- **Risque** : dépendance au PPP (produits, retard de convergence, coupure du PPP de STN) ;
  à n'utiliser qu'en a priori, avec repli sur le modèle standard.

### C. Un état de retard humide par station dans le cœur réseau

Remplacer les deux états par liaison par un état par station, partagé par toutes ses liaisons.

- **Gain attendu** : le meilleur en principe, et des résidus plus propres pour la validation des
  entiers.
- **Risque** : élevé. Le cœur traite chaque liaison seule ; partager des états entre liaisons
  change son architecture, sa taille de filtre et le comportement de la fixation. Il faudrait
  refaire toute la preuve (40 cas RGP, Centipède, répétition) avec « zéro fausse fixation »
  comme condition. À ne faire que si A ne suffit pas.

### D. Plus de liberté troposphérique au rover

Publier une incertitude troposphérique plus grande, pour que le rover estime lui-même un reste
de retard humide.

- **Gain attendu** : faible à 30 s, et la convergence ralentit ; c'est ce que le plafond de 5 cm
  du filtre de ligne de base empêchait déjà de faire utilement.
- **Risque** : rovers plus lents à fixer partout pour corriger une zone. Écartée.

## Proposition

Commencer par A, mesuré d'abord hors ligne : sur les 40 cas RGP, écart de hauteur à Marseille
et ailleurs, fixations et fausses fixations inchangées ; puis la station témoin sur 24 h. B
ensuite, comme a priori, si le PPP des bases est disponible en continu. C seulement si A et B
laissent plus de 1 cm.

## Mesures du 18 novembre (sonde `gnss-vrs humide`)

Le propriétaire a retenu la piste A le 18/11 : Marseille sous 2 cm de biais en hauteur, zéro
fausse fixation, 40 cas RGP sans recul. La sonde mesure d'abord, hors ligne, ce que la piste
peut gagner.

**La sonde.** `gnss-vrs humide --donnees D --jour 2026-285 --reseau rgp --cible MARS --csv S`
rejoue le réseau sans la cible (le cœur du service) et avec elle (la vérité). Sur chaque
liaison, les résidus non dispersifs des satellites fixés et fermés donnent, par moindres carrés,
l'écart de retard humide au zénith entre ses deux bouts ; un ajustement du réseau en tire un
retard par station. Elle donne aussi l'erreur de la station virtuelle à la cible : en position
(ce qu'elle fait à un rover posé là) et, avec `--visees`, satellite par satellite avec azimut et
élévation. Autres options : `--deplacer` (antenne d'une base qui monte), `--sans` (bases
laissées de côté), `--atx`. Essais : `ecart_retrouve_un_retard_zenithal_et_l_ajustement_le_place`,
`decalage_retrouve_la_position_et_le_facteur_du_retard`, `garder_laisse_de_cote_les_stations_nommees`.

### La piste A ne réduit pas le biais de Marseille

Au zénith, à Marseille, le retard humide interpolé dépasse le vrai de +7,9 mm en médiane (le
rover y perd −30 mm en hauteur, comme le témoin). Aucune façon d'interpoler le retard des bases
ne fait mieux :

| Interpolation du retard humide des bases | Écart à Marseille (médiane) |
| --- | --- |
| À plat dans le triangle | +7,9 mm |
| Loi exponentielle en altitude | +7,9 mm |
| Plan + hauteur, sur tout le réseau | +6,9 mm |
| Plan seul | +14 mm |
| Inverse de la distance | +8,7 mm |

Sur les dix jours du banc, l'écart reste entre +5,6 et +13,0 mm, positif dans 79 tranches de
3 h sur 80. Chaque base prédite par les autres (triangle de Delaunay) : AXPV −1,6, EXL2 −5,7,
**MARS +8,2**, PALI −2,8, SET1 −2,6, STMR −4,1 mm. Les calibrations d'antenne de l'IGN (igs14,
celles du SINEX) au lieu d'igs20 : −24,6 → −23,0 mm, sans effet.

### Le biais de Marseille vient du site, pas de l'humidité

Le 18/11, le propriétaire a demandé de départager « site » et « humidité » avec une ou deux
stations publiques du RGP proches de Marseille. **Il n'y en a pas** : PRIE (1,6 km de MARS) et
SCYR (31 km) sont dans le SINEX de l'IGN, mais leurs mesures ne sont pas publiées (404 sur les
dix jours) ; l'IGN publie 75 stations à 30 s, et toutes celles des environs (AXPV, EXL2, PALI,
TLTG) sont déjà dans le banc.

La sonde départage autrement, avec les mêmes données : l'erreur de la station virtuelle à MARS,
satellite par satellite (horloge retirée par époque et par constellation), sur les dix jours.

| Élévation | 10–20° | 20–30° | 30–40° | 40–50° | 50–60° | 60–70° | 70–80° | 80–90° |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Erreur moyenne (mm) | +5,9 | **+15,6** | +0,2 | −7,6 | −4,6 | −1,5 | −3,4 | −5,6 |

1. **Ce n'est pas la forme d'un retard humide.** Un retard au zénith grandit vers l'horizon
   (×5,6 à 10°, ×2,9 à 20°, ×2 à 30°). Ici l'erreur culmine entre 20 et 30° et retombe en
   dessous. Ajustée par « retard au zénith + décalage de hauteur d'antenne », elle donne
   chaque jour un retard faible (−4 à +7 mm) et un décalage de hauteur de −15 à −32 mm (sauf
   le 279, plus court : +13 et +11 mm) : la signature d'un défaut d'antenne ou de réflexions,
   pas de l'humidité.
2. **Elle est accrochée au ciel et se répète chaque jour.** Sur une carte azimut × élévation
   (cases de 30° × 10°), la corrélation d'un jour à l'autre vaut +0,81 en médiane (45 paires de
   jours, de +0,55 à +0,93), avec des cases fortes à l'est entre 20 et 30° (+13 à +18 mm). Le
   temps qu'il fait change d'un jour à l'autre ; le décor autour d'une antenne, non.
3. **Aix, même matériel (TRM57971.00, LEICA GR50), ne le montre pas.** Même mesure à AXPV :
   carte deux fois plus faible (écart-type 3,3 mm contre 5,8 mm), qui se répète moins (+0,55),
   et presque aucun retard au zénith (−7,6 à +1,2 mm, médiane −0,7 mm), contre +3,9 à +10,9 mm à
   Marseille. EXL2 et PALI sont au bord du
   réseau : la sonde ne peut pas les prédire.

Ce n'est pas une preuve par un second récepteur, mais trois signatures indépendantes vont dans
le même sens : **le biais de Marseille est un défaut du site MARS** (réflexions ou centre de
phase propre à cette antenne), pas une humidité mal interpolée. Quand MARS est témoin, c'est
lui qui le voit, pas les rovers ; quand MARS sert de base au réseau, ce défaut entre dans les
corrections autour de Marseille.

### Conséquence pour le calage du témoin (décision attendue)

Le propriétaire a accordé, si le défaut de site était confirmé, de retirer du témoin un biais
connu du site, appris les jours précédents, affiché, réappris chaque jour et qui ne masque pas
un changement brusque. Mesuré sur le jumeau (MARS témoin, 24 h, les dix jours, moteur complet) :

| Jour | 276 | 279 | 282 | 285 | 286 | 288 | 291 | 295 | 297 | 298 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Témoin, hauteur (médiane du jour, mm) | +4 | 0 | −7 | −33 | −17 | −11 | −18 | −15 | −20 | −27 |
| Retraits de la zone | 0 | 1 | 0 | 3 | 1 | 0 | 0 | 0 | 0 | 0 |
| Témoin sans troposphère estimée (mm) | −12 | −7 | −15 | −33 | −20 | −22 | −23 | −8 | −26 | −25 |
| Sonde, sans filtre (mm) | −34 | −16 | −30 | −30 | −30 | −22 | −25 | −20 | −25 | −21 |

Le témoin ne voit pas le même biais tous les jours : son filtre en range une partie dans son
retard troposphérique, plus ou moins selon son histoire (les jours sans retrait, il ne voit
presque rien). Un biais appris sur ses propres jours est donc faux : rejoué jour après jour
(médiane des jours précédents, trois au moins, garde-fou à 2 cm), il ne retire presque rien
et le garde-fou se déclenche à tort le 285, justement le jour des trois retraits. Appris sur la
mesure sans filtre de la sonde, il marche : écart restant de 0 à +10 mm, aucune fausse alerte.

Le calage n'est donc pas branché. Le module (`biais_site.rs`, branche
`travail/vrs-temoin-biais-site`, avec ses essais) attend la décision : juger le biais du
témoin sur une mesure sans filtre (comme la sonde), puis y retirer le biais connu.
