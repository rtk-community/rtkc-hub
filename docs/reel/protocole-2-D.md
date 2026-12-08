# Protocole, amendement D : une veille à seuils adaptatifs

Amendement au protocole `protocole-2.md`, commité seul **avant la moindre mesure du sujet D**. Mêmes règles :
réglages livrés gelés, passage brûlé si ce texte change après un résultat.

## 1. Ce qui est construit (fixé avant de l'écrire)

Un détecteur de base déplacée dont les seuils ne sont pas réglés à la main, dans `c_port/vbs-plus/`. Il
s'ajoute à la veille livrée sans la modifier : il lit, époque par époque, le déplacement estimé de chaque base
(est, nord, hauteur) que la veille calcule déjà, et décide à sa place d'écarter une base pour « dérive ».
La détection des sauts brusques (« pas ») de la veille livrée reste telle quelle.

Méthode :

- **bruit mesuré de chaque base** : estimation robuste du bruit de sa série de déplacement, par composante,
  sur une fenêtre glissante (médiane des écarts absolus des variations à un pas de temps donné, à la manière
  d'un écart-type d'Allan) ; elle suit donc le récepteur, l'antenne, le multitrajet, l'heure et le nombre de
  satellites ;
- **seuil proportionnel** à ce bruit, par un facteur tiré d'un **taux de fausse alerte cible** ;
- **accumulation** (CUSUM) de l'écart normalisé, au lieu d'un seuil instantané ;
- **confirmation par les voisines** : le mouvement commun à tout le réseau (médiane des autres bases) est
  retiré avant le test ; une vraie panne ne touche qu'une base.

Tout réglage de ce détecteur (durées des fenêtres, pas de temps, facteur, seuil d'accumulation) est fixé **sur
le réseau d'Alsace seulement**, puis gelé par un commit dont le numéro est noté au rapport, **avant** son
premier passage sur le Languedoc. Il est ensuite évalué sur le Languedoc **sans retouche**. Le taux de fausse
alerte cible est d'une fausse alerte par base et par mois.

## 2. Jours et réseaux

- **Réglage** : Alsace, 14 novembre 2026 (24 heures) ; pannes injectées sur ce jour.
- **Épreuve** : Alsace, 18 novembre (24 heures, jamais utilisé pour régler) ; Languedoc, les cinq jours du
  protocole (24 heures chacun).
- **Jour agité** (comportement, rapporté sans critère) : Alsace, 20 janvier 2026.

Fausses alertes : comptées en mode « veille seule » sur les journées entières, sans panne, pour les huit
réseaux de sept bases de chaque région (chaque base est donc vue sept fois ; une fausse alerte est comptée
par base et par réseau, puis ramenée à un taux par base et par jour).

Pannes injectées, à paramètres tirés au sort par une graine notée au rapport (base, instant, direction) :
au moins 100 sauts de 5 cm en plan et 100 dérives de 2 cm/h en plan par région.

**Précision du 23/11/2026, écrite avant toute mesure du sujet D sur données réelles** (seuls des essais sur
des séries fabriquées ont été faits). Le détecteur mesure le bruit de chaque base sur une fenêtre glissante
de plusieurs heures : il lui faut un temps d'établissement avant de juger. En conséquence :

- les fenêtres des pannes injectées durent **six heures** au lieu de trois : trois heures pour l'établissement,
  la panne tirée dans l'heure qui suit, et au moins deux heures d'observation (une dérive de 2 cm/h met deux
  heures à cumuler 4 cm) ;
- pour le critère D4, les passages du sujet A sont rejoués avec la **même fenêtre notée** (mêmes heures, mêmes
  rovers) mais une chauffe allongée à trois heures, **pour les deux veilles** (livrée et adaptative) : la
  comparaison se fait entre ces deux rejeux, pas avec les passages à chauffe de quinze minutes ;
- avant la fin de son établissement, le détecteur ne juge pas : les seuils fixes livrés restent seuls en
  service pendant ce temps. Le rapport donne la durée d'établissement retenue.

**Seconde précision du 23/11/2026, écrite après la mise au point sur l'Alsace du 14 novembre et avant toute
mesure du sujet D sur les jeux d'épreuve** (Alsace du 18 novembre, Languedoc). La mise au point a changé deux
choses à ce qui était décrit au § 1 ; rien ne change aux critères, aux jours ni aux réseaux.

- **Le signal lu.** Le § 1 prévoyait de lire le déplacement que la veille calcule déjà. Mesuré sur le jeu de
  mise au point, ce déplacement (ambiguïtés flottantes) erre de 1 à 2 cm d'une heure à l'autre sur une base
  immobile et se partage mal entre deux bases voisines : aucun seuil serré ne tient dessus. Le détecteur lit
  donc le déplacement **en plan** tiré des **ambiguïtés fixées du réseau**, avec une troposphère commune à
  tout le réseau (le module construit pour le sujet E) : bruit de 5 mm sur 10 s, niveau stable à 7 mm
  (médiane) et 16 mm (95 %) d'une heure à l'autre.
- **Deux chemins.** Un saut brusque reste vu par la veille livrée, à ses seuils livrés, à l'époque du saut
  (elle sait le faire, et le réseau à ambiguïtés fixées perd ses entiers sur un saut). La dérive lente est
  jugée par le détecteur adaptatif, sur des moyennes de cinq minutes. Pour une base dont le bruit est mesuré,
  le seuil fixe de dérive de la veille est remplacé par une garde absolue de 5 cm en plan et 9 cm en hauteur.
- **Réglages gelés** (fixés sur l'Alsace du 14 novembre, 43 jours-base sans panne et 20 pannes de chaque
  sorte) : un échantillon toutes les 300 s, fenêtre de 6 h arrêtée 1 h avant l'instant jugé, jugement après
  3 h, marge de 6 écarts-types, cumul de 600 écarts-types × secondes, retour après 30 minutes sous la marge.
  Mesuré sur le jeu de mise au point avec ces réglages : 2 fausses alertes en 43 jours-base (0,05 par base
  et par jour) ; dérive de 2 cm/h vue dans 75 % des cas, avant 4 cm dans 65 %. Le choix a privilégié le
  critère D1 : avec une marge de 5, la dérive est vue avant 4 cm dans 90 % des cas, mais il y a 19 fausses
  alertes (0,44 par base et par jour). **Il est donc attendu que le critère D3 ne soit pas tenu** ; c'est dit
  avant de le mesurer.


**Troisième précision, du 24/11/2026, écrite avant le rejeu de la seconde moitié du critère D4** (sauts de
17 cm et dérives de 6 cm). Décision du propriétaire du 24/11 : relancer ce calcul, trois tâches au plus.

- Un premier lancement (32 rejeux, dont 28 finis) n'a **pas** injecté les pannes : avec la lecture au fil de
  l'eau (`--tranches`), le banc ignorait sans message la panne d'un scénario nommé. Ces rejeux ne valent rien
  comme passages de pannes ; ils sont écartés. Leurs chiffres ont été vus (ce sont des passages sans panne) :
  ils n'entrent dans aucun critère. Le banc refuse désormais cette demande (essai
  `un_derangement_impossible_par_tranches_est_refuse_avec_sa_raison`).
- Les trois heures de chauffe imposent la lecture au fil de l'eau : la panne est donc posée par le temps
  (`--panne`), avec **exactement** la forme des scénarios du protocole (`banc/vp_scene.c`) :
  saut `saut:AGDE:1200:0:0.10:0.08:0.12` (10 cm est, 8 cm nord, 12 cm haut, soit 17,5 cm, vingt minutes après
  le début de l'heure notée) ; dérive `derive:AGDE:600:1200:0.18:0:0` (3 mm/min vers l'est de la 10ᵉ à la
  30ᵉ minute, 6 cm, puis tenue).
- Avant le rejeu, une vérification d'outil sur un passage déjà joué du sujet A (30 octobre, 04 h, lecture
  d'un bloc, chauffe de quinze minutes) : le scénario nommé et la panne posée par `--panne` doivent rendre les
  mêmes compteurs pour les quatre voies. S'ils diffèrent, c'est dit et le rejeu se fait quand même par
  `--panne`.
- Passages : ceux des pannes du sujet A (bases AGDE, MTP2, HOLA, PARD, LACA, STMR, AIGL ; rovers SET1 à
  hauteur d'antenne ignorée, AGDS, PALI ; 30 octobre et 17 novembre ; 04, 10, 16 et 22 h), chauffe de trois
  heures, veille livrée puis veille adaptative (réglages gelés, garde de 5 et 9 cm), premier rover
  d'évaluation, comme la première moitié du critère. 16 passages par veille.
- Rien ne change au critère : **zéro** époque de fausse fixation du VBS+ avec la veille adaptative sur ces 16
  passages. Rapporté à côté : les mêmes chiffres avec la veille livrée, pour la base seule et le VRS, et
  l'instant où la base est écartée.


## 3. Critères d'acceptation

| Critère | Énoncé chiffré | Jugé sur |
|---|---|---|
| **D1** | Sans panne : **au plus 0,1 fausse alerte par base et par jour** (la veille livrée en fait plusieurs par base et par jour). La borne haute à 95 % du taux est donnée, et comparée à la cible d'une par base et par mois | Alsace 18 novembre, et Languedoc, chacun séparément |
| **D2** | Saut de 5 cm en plan : base écartée **en moins de 60 secondes dans 95 % des cas** | Alsace et Languedoc, séparément |
| **D3** | Dérive de 2 cm/h en plan : base écartée **avant 4 cm cumulés dans 90 % des cas** | Alsace et Languedoc, séparément |
| **D4** | Fausses fixations du VBS+ avec cette veille : **aucun passage avec une fausse fixation de plus** qu'avec la veille livrée, sur les passages sans panne ; **zéro** sur les sauts de 17 cm et les dérives de 6 cm en plan du protocole | Languedoc (les passages du sujet A, quatre fenêtres par jour) et Alsace 18 novembre |

Rapporté sans critère : époques fixées du VBS+ avec cette veille contre la veille livrée ; fausses alertes le
jour agité ; fausses alertes de la veille livrée sur les mêmes journées.

Le détecteur n'est **pas** branché par défaut : les réglages livrés restent gelés. S'il tient ses critères, il
est proposé au propriétaire.
