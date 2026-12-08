# VBS+ et bases à horloge libre : protocole

Mission décidée par le propriétaire le 04/12/2026, feu vert le 06/12/2026. Ce protocole est commité **seul, avant
toute mesure et avant tout code** de cette mission (AGENTS.md § 4 ter). Tout ce qu'il fixe ne bouge plus après le
gel ; avant le gel, une précision datée est permise, commitée seule.

Règles : salle blanche (aucun code de vbsd, aucune lecture de ses documents) ; C23, gcc-14 et clang-18 sans
avertissement, ASan, UBSan, fuzz des entrées nouvelles ; **aucune fonction nouvelle en Rust** ; rien sur le serveur d'essai, le
la station d'essai, crtk.net ni Centipède ; données publiques seulement (RGP, BKG), hors de Git ; une PR par sujet, en
brouillon ; pas de fusion par moi ; je ne ferme aucune PR et ne supprime aucune branche. Charge du poste : un seul
calcul à la fois, priorité basse, garde de mémoire à 3 Go, dans `tmux` ; toute interruption est notée avec l'heure
et la cause ; les journées de 24 heures sont lues par tranches d'un quart d'heure.

## 1. Le défaut à corriger

Mesuré dans la mission « veille et trois constellations » (`docs/reel/resultats-3.md`, § 9). La station **IGNP**
(Septentrio PolarX5, RGP) n'asservit pas son horloge : environ 0,2 ms d'écart, en dérive. Ses mesures sont saines
(phases propres contre sa voisine ; base seule, VRS et VBS n'en souffrent pas). Mais **le VBS+ livré mélange mal
ses mesures avec celles des autres bases** :

| Passages avec IGNP comme base (40 passages, cinq jours, rover GPS + Galileo) | VBS+ | VRS |
|---|---:|---:|
| Second rover d'évaluation, époques fixées | 47,3 % | 88,6 % |
| Second rover, épisodes de fausse fixation | 35 | 1 |
| Premier rover, époques fixées | 36,2 % | 49,0 % |
| Écart à l'entier du niveau commun du VBS+ (moyenne quadratique) | 0,06 à 0,09 cycle | (0,01 sans IGNP) |

Une panne posée sur IGNP (saut de 17 cm, dérive de 3 mm par minute) n'est pas vue par la veille du VBS+. Les bases
à bas coût (u-blox F9P) ont la même horloge libre, avec en plus des sauts d'une milliseconde.

**Cause supposée, à vérifier en premier** : les parties propres au VBS+ (veille entre bases, niveau commun des
ambiguïtés, fabrication de la station virtuelle) combinent les mesures de plusieurs bases comme si elles étaient
prises au même instant. Une horloge décalée de 0,2 ms déplace l'instant de mesure ; chaque satellite a bougé
entre-temps de sa vitesse radiale × 0,2 ms (jusqu'à 15 cm), d'une quantité différente pour chaque satellite.

## 2. Ce qui sera changé, et ce qui ne le sera pas

- **Changé** : dans le VBS+ livré (`c_port/vbs-plus/src/`), les mesures de chaque base sont ramenées à l'instant
  nominal de l'époque avant d'être mélangées à celles des autres bases. L'écart d'horloge d'une base est estimé
  sur ses propres mesures ; le code et la phase de chaque satellite sont corrigés du déplacement du satellite
  pendant cet écart et de l'écart lui-même, sauts d'une milliseconde compris.
- **Sans effet sur une base à horloge asservie** : en dessous d'un seuil d'écart d'horloge (à fixer au réglage,
  gelé), les mesures ne sont pas touchées. Le VBS+ doit alors rendre exactement ce qu'il rendait (critère H0).
- **Pas changé** : la bibliothèque commune (`c_port/engine`, `c_port/vrs`…), les voies VRS et VBS, les seuils de
  la veille (6 mm, 2,5 cm), les deux rovers d'évaluation, le service (GPS + Galileo par défaut). Aucun Rust.
- Le banc reçoit ce qu'il faut pour mesurer (option pour couper la correction, compteurs), rien d'autre.

## 3. Données

Publiques seulement : fichiers à 1 s du RGP (`rgpdata.ign.fr`), éphémérides radiodiffusées de l'IGS (BKG). Hors de
Git. Deux téléchargements à la fois au plus.

### 3.1 Stations à horloge libre

Le relevé des en-têtes du RGP déjà sur le poste (154 stations, jour 330 de 2026 ; aucune mesure n'y est lue) donne
douze récepteurs Septentrio PolarX5, dont **deux seulement en métropole avec des fichiers à 1 s : IGNP et AAER**
(Ardennes). Je ne connais pas l'horloge d'AAER. **Seul regard permis sur AAER avant le gel** : comparer un quart
d'heure de ses mesures de code à celles de sa voisine CHPO, un jour de réglage, pour savoir si son horloge est
libre (outil `vp_banc comparer`, aucun passage du banc). Si elle est asservie, le réseau des Ardennes devient un
réseau de contrôle, et c'est dit.

### 3.2 Réseaux et passages

| Réseau | Passage | Sept bases | Rover | Rôle |
|---|---|---|---|---|
| Île-de-France | idf-a | IGNP, CHE2, DHUI, MAGR, CONN, BOVE, ROMY | MLVL (12 km d'IGNP) | base à horloge libre, la plus proche du rover |
| Île-de-France | idf-c | IGNP, MLVL, DHUI, MAGR, CONN, AMIY, ROMY | CHE2 (29 km) | base à horloge libre dans le réseau |
| Île-de-France | idf-b | MLVL, CHE2, DHUI, MAGR, CONN, BOVE, ROMY | IGNP | contrôle : la station à horloge libre est le rover |
| Nord | nord-a à nord-d | (listes de `reel/nord-idf.passages`) | MELS, LIL2, MELH, MELR, BEUG, BVOI | contrôle : aucune horloge libre |
| Ardennes | ard-a | AAER, ATH2, BVS2, BUSI, ROMY, ANDE, THNV | CHPO (39 km d'AAER) | base à horloge libre, **réseau jamais vu**, lignes de 39 à 139 km |
| Ardennes | ard-b | CHPO, ATH2, BVS2, BUSI, ROMY, ANDE, THNV | AAER | contrôle |

Les listes des Ardennes sont fixées ici, sur la seule foi du relevé des en-têtes (position, récepteur, cadence).

### 3.3 Jours

- **Jours de réglage** (déjà vus, ou vus pendant cette mission avant le gel) : 19, 20, 21, 22, 23, 24 et 25
  novembre 2026 pour l'Île-de-France et le Nord. Ce sont les jours de réglage et d'épreuve de la mission
  précédente : j'en connais les résultats, ils ne peuvent plus servir de preuve.
- **Jours d'épreuve, jamais vus** : **1, 2, 3, 4 et 5 décembre 2026**, pour les trois réseaux. **Téléchargés après
  le commit de gel.** Le réseau des Ardennes n'est joué sur aucun jour avant le gel.
- Heures : 02, 08, 14 et 20 h ; passages de 75 minutes (15 de mise en route non notées, 60 notées), comme dans les
  missions précédentes.

### 3.4 Banc simulé

Le simulateur du dépôt sait donner une horloge décalée à un récepteur. Scène simulée avec une base à l'horloge
décalée (0,2 ms ; puis d'autres valeurs au réglage) : graines 1 à 3 pour le réglage, **graine 612 pour l'épreuve**.
Limite connue d'avance : si le simulateur ne sait pas faire dériver ni sauter cette horloge, la dérive et le saut
d'une milliseconde ne seront éprouvés que par des essais du code, et c'est dit.

## 4. Définitions

- **Exécutions.** R : le binaire de référence, construit sur `main` au commit de départ de la branche. N : le
  binaire gelé de cette mission. Mêmes passages, mêmes options, service GPS + Galileo.
- **Fausse fixation** : position annoncée fixée à plus de 5 cm du vrai en plan ou 10 cm en hauteur. Comptée en
  époques et en **épisodes** (époques d'un même rover et d'une même voie séparées de 60 s au plus).
- **Deux rovers d'évaluation** jouent tous les passages. Une conclusion n'est retenue que s'ils s'accordent.
- **Intervalles à 95 %** : par tirage des jours (10 000 tirages, graine 20261206), par tranche de distance quand
  il y a plusieurs tranches. Aucune moyenne ne doit cacher un mauvais cas : chaque passage qui empire est nommé.
- **Passages « à horloge libre »** : idf-a, idf-c, et ard-a si l'horloge d'AAER est libre.

## 5. Critères

### 5.1 Outil (à tenir avant le gel)

| Critère | Énoncé |
|---|---|
| **H0** rien ne change sans horloge libre | Réseaux sans base à horloge libre : mêmes fichiers de résultat que le binaire R, octet pour octet, pour les deux rovers et la liste des fausses fixations ; sur un passage simulé par scénario (maille de 30 km, graine 1), les 12 passages réels d'Alsace du 14/11 à 04 h et les passages nord-a à nord-d du 19/11 à 08 h |

### 5.2 Épreuve sur le réel (cinq jours jamais vus)

| Critère | Énoncé |
|---|---|
| **H1** le VBS+ redevient comparable au VRS | Passages à horloge libre, exécution N, pour chacun des deux rovers : (a) le VBS+ n'a pas plus d'épisodes de fausse fixation que le VRS ; (b) son taux d'époques fixées est au moins celui du VRS moins 2 points |
| **H2** le mélange des bases est redevenu sain | Passages à horloge libre, exécution N : l'écart à l'entier du niveau commun est d'au plus 0,02 cycle en moyenne quadratique, dans chaque passage |
| **H3** aucune fausse fixation de plus | Tous les passages réels de l'épreuve, N contre R, voie VBS+, pour chaque rover : aucun passage n'a plus d'époques de fausse fixation ; le total n'est pas plus grand |
| **H4** les pannes de la base à horloge libre sont vues | Saut de 17 cm en plan et dérive en plan de 3 mm par minute posés sur la base à horloge libre ; idf-a (et ard-a si elle est libre), 08 et 20 h, premier et dernier jour d'épreuve, exécution N : la base est écartée par la veille 2 s au plus après le saut et avant 4 cm de dérive, dans tous les passages |
| **H5** les contrôles ne bougent pas | Passages de contrôle (nord-a à nord-d, idf-b, ard-b), N contre R : mêmes fichiers, octet pour octet. Si une station de contrôle se révèle à horloge libre, le passage change de groupe et c'est dit |
| **H6** la veille ne s'affole pas | Veille seule sur 24 heures, jeux de bases de idf-a et de ard-a, cinq jours, N contre R : pas plus d'exclusions de bases saines, pas plus de temps hors service |

### 5.3 Épreuve sur le banc simulé (graine 612)

| Critère | Énoncé |
|---|---|
| **H7** une horloge décalée ne coûte rien | Chaque scénario, mailles de 30, 60 et 95 km, une base à l'horloge décalée de 0,2 ms, exécution N : pas plus d'époques de fausse fixation du VBS+, passage par passage, que la même scène sans décalage ; taux d'époques fixées à 1 point près |

Sans critère, mais mesuré et rapporté : les quatre voies par passage et par rover ; chaque épisode de fausse
fixation du VBS+ des passages à horloge libre, listé ; l'écart d'horloge mesuré de chaque base, par jour ; le
nombre d'époques où la correction a agi.

## 6. Réglage, gel, épreuve

- **Ce qui peut être réglé**, sur les jours de réglage et les graines 1 à 3 seulement : la façon d'estimer
  l'écart d'horloge d'une base, le seuil en dessous duquel rien n'est touché, le traitement des sauts d'une
  milliseconde, l'endroit du VBS+ où la correction est faite. Rien d'autre.
- **Première mesure, avant tout code** : vérifier la cause supposée du § 1 (par exemple en ramenant les mesures
  d'IGNP à l'instant nominal dans le banc seulement, sur un jour de réglage). Si la cause est autre, je m'arrête
  et je le dis au propriétaire avant d'aller plus loin.
- **Gel** : un commit dont le message commence par « gel : », avec le code, les réglages et ce protocole inchangé ;
  le binaire de l'épreuve est construit à ce commit, son empreinte est notée, et le script la vérifie à chaque
  lancement. Les jours d'épreuve sont téléchargés après ce commit.
- **L'épreuve est lancée une seule fois.** Un passage interrompu par un arrêt du poste est repris tel quel, avec le
  même binaire ; rien de complet n'est rejoué ; c'est écrit au journal de l'épreuve.
- **Un critère non tenu est écrit comme tel.** Aucun réglage n'est repris après avoir vu un jour d'épreuve.

## 7. Ce que ces mesures ne diront pas

- Rien sur les récepteurs à bas coût eux-mêmes (u-blox F9P) : aucune de leurs données n'est permise dans cette
  mission. Deux stations publiques à horloge libre au plus, d'un seul modèle de récepteur.
- Rien sur un rover en mouvement ni sous un ciel masqué : stations géodésiques fixes.
- Si AAER a une horloge asservie, l'épreuve ne repose que sur IGNP : un seul réseau, une seule station.
- Cinq jours d'un même mois : un ordre de grandeur, pas une statistique.

## 8. Précision du 6 décembre 2026, avant le gel et avant toute mesure de H0

Trois faits trouvés au réglage (`docs/horloge-libre/reglage.md`), qui touchent la façon de lire le protocole. Aucun
jour d'épreuve n'a été ouvert.

1. **Le simulateur du dépôt donne à chaque station une horloge décalée** : 50 µs + 10 µs × (rang + 1), soit 60 à
   120 µs pour les bases d'une scène, avec le vrai décalage de l'instant de mesure. Toutes les scènes simulées ont
   donc des écarts d'horloge entre bases (jusqu'à 60 µs), et la correction y agit. **La part simulée de H0 ne peut
   pas être tenue octet pour octet.** Elle devient, fixée ici avant toute mesure : sur le passage simulé de chaque
   scénario (maille de 30 km, graine 1), exécution N contre R, voie VBS+, pour chacun des deux rovers, aucun passage
   n'a plus d'époques de fausse fixation, et le total des époques fixées n'est pas plus petit. La part réelle de H0
   (stations géodésiques asservies) reste octet pour octet.
2. **C'est l'écart d'horloge entre bases qui compte**, pas l'écart absolu : en simulation, une base à 0 µs parmi des
   bases à 60–120 µs dégrade le VBS+ autant qu'une base à 200 µs. H7 (« une base à l'horloge décalée de 0,2 ms ») se
   lit donc ainsi : la base dérangée est la base centrale, à 200 µs, les autres gardent les horloges du simulateur ;
   la « même scène sans décalage » est la scène où la base centrale garde l'horloge du simulateur.
3. **Le seuil de la correction est fixé par principe, pas réglé** : 1 µs (au-dessous, l'effet sur un satellite,
   vitesse radiale × écart, reste sous le millimètre ; les stations géodésiques du RGP mesurées sont à 0,01–0,03 µs).
   Il ne sera pas changé au réglage.

**Aucun critère chiffré de l'épreuve sur le réel (H1 à H6) n'est changé.**
