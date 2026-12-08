# Niveau de protection du rover : méthode, preuve au banc, résultats

Mission un agent, suite, partie 2. Code : `c_port/rover-integrite/` (bibliothèque C23 sans
dépendance) ; preuve sur le banc de VBS+ (`c_port/vbs-plus/banc/`, options `--protection` et
`--integrite`). **Tout est simulé** : aucun vrai récepteur, aucune donnée réelle.

## 1. En deux phrases

Aujourd'hui le rover dit « FIX » ou « FLOAT ». Avec cette bibliothèque il dit : « ma position est
juste à **N centimètres près**, avec moins d'une chance sur mille de me tromper », et il lève une
**alerte** quand il ne peut plus le garantir à mieux que la limite choisie (10 cm en plan, 20 cm en
hauteur par défaut).

Résultat au banc, sur 1 223 808 époques de rover (78 passages, les 11 scénarios, de 2,5 à 53 km des
bases) :

- l'erreur vraie a dépassé le rayon annoncé **22 fois** (1,8 pour 100 000 époques ; le risque choisi
  est de 100 pour 100 000) ; 21 de ces 22 époques étaient **sous alerte** ;
- **une seule époque** a été trompeuse (erreur au-delà de la limite, rayon annoncé bon, pas
  d'alerte) : une fausse fixation d'une seconde, à 53 km des bases (§ 4.3) ;
- cela vaut pour le VBS+ tel que livré. Avec la **station d'état du PPP-RTK** (non livrée activée),
  le risque n'est **pas tenu** par atmosphère troublée (§ 4.4) ;
- le rayon est utilisable (pas d'alerte) à **82 % des époques fixées** ; il vaut **7,5 cm en plan**
  à la médiane, et moins de 9,5 cm 95 fois sur 100.

## 2. La méthode (publique)

Le rayon annoncé est le plus grand de ce qu'exigent trois hypothèses. Le risque choisi (10⁻³ par
époque) est partagé : un dixième pour une mauvaise fixation des entiers, le reste, à parts égales,
pour le plan et la hauteur.

1. **Tout va bien** (entiers justes, corrections justes). L'erreur suit la dispersion de la
   solution : rayon = plancher + K × écart-type. L'écart-type est celui que le moteur du rover
   annonce, **multiplié par un facteur mesuré au banc** (un filtre est optimiste), auquel s'ajoute
   l'**incertitude que le réseau annonce** pour ses corrections (VBS+ : écart-type de
   l'interpolation ; PPP-RTK : incertitude du modèle régional). K vaut 3,93 en plan (loi de
   Rayleigh) et 3,51 en hauteur (loi normale) pour le risque par défaut.
2. **Les entiers sont peut-être faux.** Le moteur donne le taux de succès de sa fixation
   (Teunissen 1998). Si la probabilité d'échec dépasse la part de risque allouée aux entiers
   (10⁻⁴), la fixation n'est pas crue : le rayon devient celui de la solution **flottante**, élargi
   de l'écart entre les deux solutions (Khanafseh et Pervan 2010, à confirmer : le risque d'une
   mauvaise fixation entre dans le risque de position). En option, le **rapport** du test de
   fixation sous un seuil a le même effet (Teunissen et Verhagen 2009, à vérifier).
3. **Les deux solutions se contredisent.** Si la solution fixée s'écarte de la flottante de plus
   que la dispersion de celle-ci ne le permet, même repli, et alerte (séparation de solutions).

Alerte : le rayon dépasse la limite d'alerte, ou le réseau annonce un mode dégradé (code seul, rien
à servir), ou il manque de quoi borner l'erreur.

Références (citées de mémoire, **à vérifier**) : Teunissen 1998 J Geod (taux de succès) ; Khanafseh
et Pervan 2010 IEEE TAES ; Teunissen et Verhagen 2009 (test de rapport) ; GPS Solutions 2023, doi
10.1007/s10291-023-01472-y ; Zhang, Wang, El-Mowafy et Rizos 2023 GPS Solutions ; Wang, El-Mowafy,
Qin et Yang 2021 (covariance de l'interpolation ionosphérique). Aucune méthode brevetée ni service
propriétaire n'a été consulté.

## 3. Comment la preuve est faite

Le banc connaît la position vraie du rover. À chaque époque du rover de la voie VBS+ (telle que
livrée, sortie RTCM comprise), il donne à la bibliothèque **seulement ce qu'un rover sait** :
solution fixée ou flottante, écart-type annoncé, écart à la solution flottante, taux de succès,
rapport, et ce que le service annonce (incertitude de l'interpolation, mode dégradé). Il compare
ensuite le rayon rendu à l'erreur vraie (`ri_bilan`) :

- **dépassement** : l'erreur vraie dépasse le rayon, en plan ou en hauteur ;
- **époque trompeuse** : l'erreur vraie dépasse la limite d'alerte et il n'y a pas d'alerte ;
- **délai d'alerte** : durée de la plus longue suite d'époques trompeuses.

Deux jeux de passages, pour ne pas se juger sur ses propres réglages :

- **étalonnage** : 12 passages (graines 1 à 3), 194 362 époques ; c'est là que les facteurs ont été
  choisis (§ 5) ;
- **épreuve** : 66 passages qui n'ont pas servi à l'étalonnage (les 11 scénarios, réseaux de 30, 60
  et 95 km, graines 4 et 5), 1 029 446 époques, dont 718 744 fixées.

Calculer le rayon ne change rien au passage : sans l'option, le banc est identique au bit près.

## 4. Résultats

### 4.1 Épreuve (66 passages, réglages par défaut), par scénario

| Scénario | Époques | Fixées | Rayon utilisable (part des époques fixées) | Erreur > rayon | dont sans alerte | Rayon en plan : médiane / 95 % |
|---|---:|---:|---:|---:|---:|---:|
| calme | 93 600 | 85,1 % | 87,0 % | 0 | 0 | 7,2 / 9,5 cm |
| gradient | 93 600 | 82,3 % | 87,5 % | 0 | 0 | 7,1 / 9,5 cm |
| agitée | 93 564 | 47,1 % | 90,7 % | 16 | 0 | 6,7 / 9,3 cm |
| satellites bas | 93 600 | 86,9 % | 80,9 % | 0 | 0 | 8,1 / 8,9 cm |
| multitrajet | 93 584 | 56,2 % | 60,6 % | 0 | 0 | 7,8 / 9,6 cm |
| signal faux | 93 600 | 52,6 % | 84,8 % | 0 | 0 | 7,1 / 9,5 cm |
| saut de signal | 93 600 | 85,1 % | 87,0 % | 0 | 0 | 7,2 / 9,5 cm |
| horloge de satellite | 93 600 | 85,1 % | 87,0 % | 0 | 0 | 7,2 / 9,5 cm |
| base qui saute | 93 573 | 57,2 % | 76,9 % | 0 | 0 | 7,8 / 9,7 cm |
| base qui dérive | 93 573 | 56,8 % | 75,7 % | 0 | 0 | 7,8 / 9,7 cm |
| coupure | 93 552 | 73,5 % | 76,5 % | 0 | 0 | 7,7 / 9,5 cm |
| **Tout** | **1 029 446** | **69,8 %** | **81,9 %** | **16 (1,6·10⁻⁵)** | **0** | **7,5 / 9,5 cm** |

Le pire rapport erreur / rayon d'une époque sans alerte est 0,85 : l'erreur n'a jamais approché le
rayon à moins de 15 %.

Les 16 dépassements sont tous des époques **flottantes**, par ionosphère agitée, quand le rover
n'est servi que par une base seule (rayon annoncé de plusieurs décimètres, alerte levée). Dans le
pire passage, ils font 9 époques sur 10 000 : sous le risque choisi, mais de peu (§ 5, gonflement
de la solution flottante).

### 4.2 Par distance à la base la plus proche (épreuve)

| Tranche | Époques | Fixées | Rayon utilisable (part des fixées) | Erreur > rayon | dont sans alerte | Rayon en plan : médiane / 95 % |
|---|---:|---:|---:|---:|---:|---:|
| 0–5 km | 158 384 | 71,6 % | 91,3 % | 0 | 0 | 6,2 / 8,2 cm |
| 5–10 km | 158 382 | 71,5 % | 91,8 % | 0 | 0 | 6,6 / 8,3 cm |
| 10–15 km | 79 200 | 79,6 % | 85,5 % | 0 | 0 | 7,9 / 9,8 cm |
| 15–20 km | 158 394 | 78,0 % | 73,8 % | 1 | 0 | 7,9 / 9,5 cm |
| 20–30 km | 158 364 | 65,6 % | 88,4 % | 3 | 0 | 7,5 / 9,6 cm |
| 30–40 km | 158 368 | 70,8 % | 75,8 % | 10 | 0 | 8,0 / 9,5 cm |
| 40–50 km | 79 178 | 57,9 % | 76,3 % | 2 | 0 | 7,8 / 9,8 cm |
| 50–75 km | 79 176 | 55,1 % | 56,4 % | 0 | 0 | 8,3 / 9,5 cm |

Le rayon grandit avec la distance, parce que l'incertitude annoncée par le réseau grandit : près
d'une base, 6 cm ; au centre d'un triangle de 95 km, 8 cm, et il n'est utilisable qu'à une époque
fixée sur deux.

### 4.3 Fausses fixations, alertes et délai d'alerte

- Épreuve : 1 274 époques fixées ont une erreur de plus de 5 cm en plan ou 10 cm en hauteur (les
  « fausses fixations » du banc). **932 sont sous alerte** ; les 342 autres ont une erreur
  **inférieure au rayon annoncé** (le rayon, 7,5 cm, est plus grand que le seuil de 5 cm du banc) :
  le rover ne s'est pas trompé en les annonçant.
- Épreuve : 2 époques fixées ont une erreur au-delà de la limite d'alerte (10 cm / 20 cm) ; les
  deux sont **sous alerte**. Aucune époque trompeuse : **délai d'alerte nul**.
- Étalonnage (rejoué avec les réglages finals) : 6 dépassements sur 194 362 époques, dont **un
  sans alerte** : passage « gradient », réseau de 95 km, rover à 53 km, une époque fixée avec
  57,7 cm d'erreur en hauteur pour un rayon annoncé de 16,9 cm. Le moteur donnait un taux de succès
  presque parfait ; seul le rapport du test (3,14) était faible. **Délai d'alerte : 1 s** (l'époque
  suivante n'est plus trompeuse).
- Au total : **1 époque trompeuse sur 1 223 808** (moins d'une sur un million, pour un risque
  choisi d'une sur mille).
- Avec la station virtuelle d'état du PPP-RTK en secours : voir § 4.4, le risque **n'est pas tenu**
  par atmosphère troublée.

Pourquoi une époque fixée est-elle sous alerte, à l'épreuve : rayon au-delà de la limite (18,1 % des
époques fixées, surtout loin des bases où l'incertitude annoncée par le réseau est grande) ; taux de
succès insuffisant (0,9 %). Le désaccord entre solution fixée et flottante (hypothèse 3) **n'a
jamais joué** au banc : la solution flottante du moteur est trop dispersée pour contredire quoi que
ce soit.

### 4.4 Avec la station virtuelle d'état du PPP-RTK : le risque n'est pas tenu par atmosphère troublée

La station d'état (`docs/ppp-rtk/resultats.md` § 6) sert le rover là où le VBS+ n'a rien : dans un
trou, au bord, à plus de 50 km des bases. Elle annonce l'incertitude de son modèle régional, et le
rover la met dans son rayon. 36 passages de trous et de bords, station d'état en secours, 421 191
époques :

| Atmosphère | Époques | Fausses fixations | Erreur > rayon | dont sans alerte | Époques trompeuses |
|---|---:|---:|---:|---:|---:|
| Calme (trous et bords) | 140 397 | 0 | **0** | 0 | **0** |
| Gradient | 140 397 | 737 | 51 (3,6·10⁻⁴) | 40 | 22 |
| Agitée | 140 397 | 940 | **1 207 (8,6·10⁻³)** | 35 | 24 |
| **Tout** | **421 191** | **1 677** | **1 258 (3,0·10⁻³)** | **75** | **46, en 29 fois, la plus longue de 8 s** |

Par temps calme, tout tient. Par ionosphère agitée, l'erreur dépasse le rayon annoncé **8,6 fois
sur 1 000** : au-dessus du risque choisi (1 sur 1 000). Presque tous ces dépassements sont sous
alerte (solution flottante), mais 46 époques sont trompeuses, jusqu'à 8 s de suite. La cause est en
amont : le modèle régional **sous-estime** son incertitude dans un trou par atmosphère troublée
(§ 6.4 du document PPP-RTK), et le rover ne peut pas la deviner. C'est une des raisons pour
lesquelles la station d'état n'est pas livrée activée. Sur un passage du banc à multitrajet (station
d'état servie 68 époques) : 75 fausses fixations, toutes sous alerte, aucun dépassement.

## 5. Les réglages : ce qui a été mesuré (épreuve, sauf mention)

| Réglage | Rayon utilisable (part des fixées) | Erreur > rayon sans alerte | Époques trompeuses | Verdict |
|---|---:|---:|---:|---|
| écart-type du moteur tel quel (gonflement 1) | 92,9 % | 170 (1,7·10⁻⁴) | 0 | sous le risque, mais l'erreur atteint 1,22 fois le rayon |
| gonflement 1,25 | 89,5 % | 1 | 0 | l'erreur atteint le rayon |
| **gonflement 1,5** | **81,9 %** | **0** | **0** | **retenu** (marge de 15 %) |
| gonflement 2 | 45,4 % | 0 | 0 | trop prudent |
| sans le taux de succès | 83,7 % | 2 | 2, en une fois de 2 s (erreur de 3,3 fois le rayon) | le taux de succès est **utile** |
| sans le désaccord fixé / flottant | 81,9 % | 0 | 0 | identique : cette hypothèse ne joue pas au banc |
| sans l'incertitude du réseau | 96,7 % | 0 | 0 | plus disponible, rayon de 6,1 cm ; non retenu (voir ci-dessous) |
| rapport du test ≥ 5 exigé | 66,8 % | 0 | 0 | supprime l'époque trompeuse de l'étalonnage, coûte 15 points ; **éteint par défaut**, réglage |
| limites d'alerte 5 cm / 10 cm | 0 % | 0 | 0 | le rayon (7,5 cm) n'entre jamais sous 5 cm |
| limites d'alerte 20 cm / 40 cm | 99,6 % | 0 | 0 | rayon 7,8 / 11,4 cm |
| risque 10⁻² | 96,0 % | 3 | 2, en une fois de 2 s | |
| risque 10⁻⁴ | 55,7 % | 0 | 0 | |
| risque 10⁻⁵ | 38,6 % | 0 | 0 | |

Solution flottante (toutes sous alerte avec les limites par défaut) : avec un gonflement de 1,5,
l'erreur dépasse le rayon à 8 396 époques (8,2·10⁻³ : **au-dessus** du risque) ; avec 2, 614 ;
avec **3 (retenu)**, 16, et 9 sur 10 000 dans le pire passage ; avec 4, 7, et 3,5 sur 10 000 dans
le pire passage. Le facteur 3 tient le risque de justesse dans son pire passage : 4 est le réglage
prudent si la solution flottante doit servir.

**L'incertitude du réseau** coûte 15 points de disponibilité au banc sans y éviter un seul
dépassement. Elle est gardée quand même : l'atmosphère du simulateur est plus lisse que la vraie,
et c'est le seul terme du rayon qui sait que le rover est loin des bases. À remesurer sur données
réelles.

## 6. Ce que cela veut dire pour un utilisateur

- Avec une limite d'alerte de **5 cm**, le rayon n'est **jamais** utilisable : la bibliothèque ne
  sait pas garantir mieux que 6 à 8 cm en plan à une chance sur mille, alors que l'erreur réelle
  (un écart-type) est de 1 à 2 cm. C'est le prix d'une garantie : le rayon borne le pire cas, pas
  le cas courant.
- Avec **10 cm / 20 cm** : garantie donnée à 82 % des époques fixées.
- Le rayon dépend surtout de l'écart-type que le moteur annonce : avec un autre moteur, tout est à
  remesurer.

## 7. Ce qui n'est pas fait, et les limites

- **Rien n'est branché dans `espace-rover` ni dans l'application Android** (la bibliothèque en est
  indépendante, comme demandé).
- **Un vrai récepteur (UM980) ne donne pas ce que la bibliothèque attend.** Il annonce une position,
  un état « fixé » et un écart-type, mais ni sa solution flottante, ni son taux de succès, ni son
  rapport. Deux voies possibles, à décider : (a) calculer la position dans le
  moteur du projet (qui donne tout) ; (b) n'utiliser que l'écart-type du récepteur et l'incertitude
  du réseau (hypothèse 1 seule) : au banc, sans le taux de succès, 2 époques trompeuses sur un
  million, donc encore sous le risque, mais avec une erreur de 3 fois le rayon. Les facteurs de
  gonflement d'un UM980 ne sont **pas connus** : ils se mesurent sur données réelles.
- Le rayon borne **une époque**, pas une trajectoire ; pas de séparation de solutions complète
  (rejouer la solution sans chaque satellite).
- Le risque prouvé est celui du banc : 1,2 million d'époques ne prouvent rien en dessous d'environ
  10⁻⁵. Un risque de 10⁻⁷ (aviation) demanderait une autre preuve.
- L'époque trompeuse de l'étalonnage (fausse fixation d'une seconde à 53 km) n'est évitée que par le
  réglage « rapport ≥ 5 », éteint par défaut parce qu'il coûte 15 points de disponibilité.
- Le dépouillement par tranche et par scénario de ce document est fait par un script local sur les
  journaux `--integrite` ; les mêmes compteurs, tous rovers réunis, sont écrits par le banc dans le
  journal de chaque passage (`niveau de protection …`).

## 8. Reproduire

```sh
cd c_port/rover-integrite && make normes && make asan      # 5 essais, gcc-14 et clang-18
cd ../vbs-plus && make normes                              # dont le_rayon_annonce_par_le_rover_borne_son_erreur_vraie
build/gcc-14/vp_banc jouer --scenario agitee --maille 95 --graine 5 --distances 25,35,45,53 \
    --protection --integrite /tmp/i.csv --sortie /tmp/p.txt --journal
```
