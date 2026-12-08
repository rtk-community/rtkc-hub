# VBS+ : réglage de la veille et rovers à trois constellations — résultats

Mission du propriétaire du 29/11/2026. Protocole : `docs/reel/protocole-3.md` (commité seul avant toute mesure).
Gel : commit `1cabdadf` du 30/11/2026, fiche `docs/reel/gel-3.md`. Journal de l'épreuve, avec ses interruptions :
`docs/reel/epreuve-3-journal.md`. Code : `c_port/vbs-plus` seulement.

Deux rovers d'évaluation jouent tous les passages. Le **premier** est celui du dépôt (`ge_baseline`, non
modifié). Le **second** (`vp_rover2`) a été écrit pour la mission précédente. **Une conclusion n'est retenue que
si les deux s'accordent.** Une « fausse fixation » est une position annoncée fixée à plus de 5 cm du vrai en plan
ou 10 cm en hauteur ; on la compte en secondes (époques) et en épisodes.

> **Décisions du propriétaire du 04/12/2026, après lecture de ces résultats.**
> 1. **Le réglage de la veille à 12 mm et 2,0 cm est refusé.** Le réglage livré reste celui de `main` : bruit de
>    mesure du filtre 6 mm, seuil en plan 2,5 cm. Le code de cette branche est revenu à ce réglage ; les mesures
>    et les documents sont gardés. Dans tout ce rapport, « nouvelle veille » désigne donc un réglage **essayé,
>    non livré**, et « ancienne veille » le réglage livré.
> 2. Une mission « VBS+ et bases à horloge libre » sera ouverte, après la mission « interférences et leurres ».
> 3. GLONASS reste servi par le VBS+ depuis sa base d'ancrage.
> 4. La boucle sans borne de l'orbite GLONASS de la bibliothèque commune sera corrigée par un agent (cloud) dans une
>    PR à part ; la garde de `c_port/vbs-plus` reste.
>
> Après ce retour (04/12/2026) : gcc-14 et clang-18 sans avertissement, les 11 programmes d'essai, ASan et UBSan,
> fuzz, tout est vert ; et sans aucune option, le banc de cette branche rend les mêmes fichiers que le binaire de
> `main` sur 6 passages (3 simulés, 3 réels du 14/11), pour les deux rovers d'évaluation.
>
> Pour rejouer une mesure « nouvelle veille » avec le code d'aujourd'hui, il faut ajouter
> `--reglage sigma_if_m=0.012 --reglage base_plan_m=0.020` (le binaire de l'épreuve, lui, portait ces valeurs par
> défaut).

## En bref

1. **Le nouveau réglage de la veille (12 mm, 2,0 cm) fait bien moins de fausses alertes sur l'Alsace, où il a été
   trouvé, et presque pas moins sur deux réseaux jamais vus.** Alsace, passages d'une heure : 1,73 → 0,56 base
   écartée par passage le 14 novembre, 1,44 → 0,75 le 20 janvier. Nord et Île-de-France, cinq jours jamais vus :
   0,78 → 0,43 par passage d'une heure, mais 82 → 75 sur des journées de 24 heures.
2. **La nouvelle règle d'acceptation n'est pas tenue à la lettre.** Elle demande : aucune fausse fixation de
   plus, passage par passage, pour les rovers à deux constellations ou plus, et moins au total.
   - Sur l'Alsace (les jeux du § 5.1), le premier rover la tient ; **le second non** : deux passages à deux
     constellations empirent (0 → 15 s et 187 → 190 s) et son total monte (198 → 205 s).
   - Sur les réseaux jamais vus, **un passage empire pour chaque rover**, et ce n'est pas le même.
   - Sur le banc simulé (graine jamais vue), elle est tenue : aucun passage n'empire, totaux égaux.
   Les écarts sont petits. Ils ont la cause déjà connue : une base que l'ancienne veille écartait, et que la
   nouvelle garde.
3. **Le cas toléré (rovers GPS seul) est plus lourd que prévu avec le second rover.** Le premier rover retrouve
   exactement les trois passages connus (22 → 64, 23 → 39, 0 → 10). Le second en ajoute un gros : 0 → 848 s à
   MULH, à 4 km d'une base, le 14 novembre à 10 h.
4. **Rovers à trois constellations : les deux rovers s'accordent, hors du cas IGNP (point 5).** BeiDou fait fixer
   un peu plus (+1,5 et +0,7 point avec le VBS+), GLONASS ne change presque rien (+0,3 et −0,2 point), et aucune
   hausse des fausses fixations n'est établie. Le VBS+ fixe alors autant ou plus que le VRS jusqu'à 50 km.
5. **Découverte la plus lourde : le VBS+ livré se dégrade fortement quand une base du réseau a une horloge non
   asservie.** C'est le cas d'IGNP (Septentrio PolarX5), seule station dans ce cas sur 22. Avec IGNP comme base, le
   second rover fixe 47 % du temps avec le VBS+ contre 89 % avec le VRS, et compte 35 épisodes de fausse fixation
   contre 1 ; une panne posée sur IGNP n'est pas vue. Le réglage de la veille n'y change rien. Les bases à bas
   coût (u-blox F9P) ont la même horloge libre. **Non corrigé ici.**
6. **Les critères de l'épreuve, jugés sur tous les passages comme le protocole l'exige, ne sont pas tenus pour la
   plupart** (tableau du § 11). Sans les passages où IGNP est une base, presque tous le sont, sauf la règle
   (point 2) et les fausses alertes sur 24 heures (point 1).

## 1. Sur quelle base ces mesures sont faites

- **Dépôt** : `rtk-community/rtkc-hub`, branche `travail/veille-3c`, partie de `main` à `b3b9bf0d`.
- **Les mesures du 29/11/2026 sur l'ancien dépôt (non publié) ne comptent que comme essais
  d'outil.** Tout ce qui est écrit ici a été rejoué sur le dépôt de référence. (Les essais d'outil avaient donné
  les mêmes chiffres de fausses alertes que la remesure du § 3.1.)
- **Avant toute mesure BeiDou** : le correctif du VBS+ du 26/11 est présent (sa cible de fuzz a tourné 120 s de
  plus) ; l'essai de l'éphéméride BeiDou de fin de semaine (PR #39) passe ; sur données réelles, BeiDou se
  comporte comme GPS et Galileo de part et d'autre du changement de semaine (14/11 de 23 h 44 à 23 h 59, 15/11 de
  0 h à 0 h 15, stations BRM2 et ENTZ).
- **Binaire** : le même du gel à la fin, empreinte `c2c6ffc9…`. Reconstruit de zéro, il redonne la même
  empreinte.

### Ce qui a été ajouté au banc

- **BeiDou et GLONASS** dans le simulateur et dans le rejeu des stations du RGP qui les enregistrent.
- **Profils de rover**, bâtis sur les mêmes mesures : G (GPS seul), GE (GPS + Galileo), GEC (+ BeiDou),
  GER (+ GLONASS).
- **Ce que le service sert** : BeiDou passe dans le cœur réseau du dépôt, les voies VRS, VBS et VBS+ le servent.
  **GLONASS n'a pas de correction de réseau dans le dépôt** : VRS et VBS ne le servent pas ; le VBS+ le sert
  depuis sa base d'ancrage, sans correction, jusqu'à 50 km.
- **Rovers** : aucun des deux ne fixe les entiers de GLONASS. Le second fixe ceux de BeiDou. Le premier porte
  BeiDou sans chercher ses entiers : c'est le seul réglage fait sur les jours de réglage (§ 2).

## 2. Critères d'outil et jours de réglage

| Critère | Résultat |
|---|---|
| **S0** rien ne change par défaut | **Tenu.** 23 passages (11 simulés, 12 réels du 14/11 à 4 h) : fichiers identiques à ceux du binaire de `main`, pour les deux rovers, à réglage de veille égal. Confirmé sur 99 passages simulés dans la remesure (§ 3.5) |
| **S1** un monde simulé propre ne punit pas une constellation de plus (9 passages, graines 1 à 3) | **Tenu sur les voies de réseau** par les deux rovers (VBS+ : premier rover +0,6 point avec BeiDou, +0,9 avec GLONASS ; second rover 99,3 % partout). **Pas tenu à la lettre sur la voie « base seule »** pour le second rover avec BeiDou : 3 secondes comptées fausses à plus de 30 km (10,0 cm en hauteur pour un seuil à 10 cm) contre 0 |

**Le seul réglage fait.** Avec les entiers de BeiDou, le premier rover fixait moins qu'à deux constellations,
même dans un monde simulé propre : −5,5 points sur les quatre voies. Sur un passage réel du 19/11, à LIL2, il
fixait 30 % du temps au lieu de 62 %. Je ne peux pas modifier ce rover (bibliothèque commune) ; le banc lui fait
donc porter BeiDou sans chercher ses entiers. La cause dans la bibliothèque n'est pas cherchée.

**Jours de réglage (19 et 23 novembre, 165 passages réels) : chiffres de réglage, pas des preuves.** Ils ont
montré le cas IGNP (§ 9), qui n'a pas été corrigé. Hors des passages où IGNP est une base (39 passages), la règle
était tenue pour les deux rovers (0 → 0 partout) et le VBS+ ne comptait aucune fausse fixation.

## 3. Partie 1 : remesure du § 5.1 avec le réglage à 12 mm et 2,0 cm

Mêmes jeux que le § 5.1 de `docs/reel/resultats.md` : réseau Alsace – Vosges – Lorraine, 14 novembre 2026 (jour
calme) et 20 janvier 2026 (jour agité), et le banc simulé. « Ancienne » : bruit du filtre 6 mm, seuil en plan
2,5 cm (réglage livré). « Nouvelle » : 12 mm et 2,0 cm (livré sur cette branche du 29/11 au 04/12, refusé depuis). Ces jeux sont ceux où le réglage a été
trouvé : **c'est une remesure, pas une preuve.**

### 3.1 Fausses alertes, passages d'une heure, veille seule

| Jeu | Ancienne veille | Nouvelle veille | Division |
|---|---:|---:|---:|
| 14 novembre, 96 passages (douze heures, huit réseaux) | 166 bases écartées, 1,73 par passage | 54, soit 0,56 | 3,1 |
| 20 janvier, 48 passages | 69, soit 1,44 | 36, soit 0,75 | 1,9 |
| Les 48 passages du § 5.1 (14 novembre, six heures) | 79, soit 1,65 | 16, soit 0,33 | 5,0 |

Le § 5.1 est retrouvé à l'identique (1,65 → 0,33). **Deux corrections à ce qu'il disait** :

- le « cinq fois moins » vaut pour ces 48 passages-là ; sur les 96 passages du même jour c'est 3,1 fois moins,
  et 1,9 fois moins le jour agité ;
- il disait que les alertes restantes étaient « toutes en hauteur » : c'est faux. Sur les 16 qui restent, 11
  sont en plan et 5 en hauteur (l'outil de l'époque classait avec l'ancien seuil).

### 3.2 Fausses alertes sur 24 heures (huit réseaux d'Alsace, 14 novembre)

| | Ancienne veille | Nouvelle veille |
|---|---:|---:|
| Bases écartées, 8 journées de réseau | 99 | 70 |
| Par base et par jour | 1,79 | 1,26 |
| Temps hors service des bases | 38 % | 30 % |

Sur une journée entière le gain est de 29 %, pas d'un facteur 3 : une base écartée reste longtemps dehors, et les
passages d'une heure repartent chacun d'un réseau complet.

### 3.3 Passages réels sans panne, voie VBS+ (82 passages : 47 du 14 novembre, 35 du 20 janvier)

Secondes de fausse fixation, ancienne → nouvelle veille.

| Rovers | Premier rover | Passages qui empirent | Second rover | Passages qui empirent |
|---|---:|---|---:|---|
| Deux constellations, rovers de terrain (11 passages) | 58 → 0 | aucun | 11 → 0 | aucun |
| Deux constellations, chaque base servie comme un rover (54 passages) | 43 → 43 | aucun | 187 → 205 | **2** : BAL2, 14/11 à 4 h (0 → 15) ; LUCE, 14/11 à 22 h (187 → 190) |
| **Deux constellations, total** | **101 → 43** | **aucun** | **198 → 205** | **2** |
| GPS seul (17 passages), cas toléré | 412 → 469 | 3 : 22 → 64, 23 → 39, 0 → 10 | 262 → 1 118 | 3 : **0 → 848**, 13 → 15, 126 → 132 |
| Tous | 513 → 512 | 3 | 460 → 1 323 | 5 |

Époques fixées par le VBS+ : 20,1 % → 20,9 % (premier rover), 27,4 % → 28,5 % (second). Les trois autres voies
ne dépendent pas de la veille : elles sont identiques.

**Lecture.**

- **Premier rover** : exactement le § 5.1. Les trois passages GPS seul qui empirent sont ceux que le propriétaire
  a tolérés (14/11 à 16 h, deux passages ; 20/01 à 12 h). Les rovers à deux constellations y gagnent.
- **Second rover** (il n'existait pas lors de la mesure d'origine) : **la règle n'est pas tenue.** Deux passages
  à deux constellations empirent, de peu : 15 secondes à 5,5 cm en plan à BAL2, et le même épisode 3 secondes
  plus long à LUCE. Le total à deux constellations monte de 7 secondes.
- **Le gros écart est en GPS seul** : MULH, à 4,3 km de la première base, 14/11 à 10 h. Avec l'ancienne veille,
  aucune fausse fixation ; avec la nouvelle, 848 secondes entre 5 et 10 cm en plan, de la 1 646ᵉ à la 3 480ᵉ
  seconde. L'ancienne veille avait écarté trois bases dans ce passage (à 1 055, 1 655 et 2 618 s) ; la nouvelle
  n'en écarte qu'une, à 3 592 s. L'erreur commence à l'instant où l'ancienne veille écartait la deuxième.
  **Ici l'alerte de l'ancienne veille protégeait le rover : elle n'était donc pas « fausse » au sens du service.**

### 3.4 Pannes injectées sur le réel (14 novembre, quatre passages par panne, six rovers)

| Panne | Vue par l'ancienne veille | Vue par la nouvelle | VBS+, premier rover | VBS+, second rover |
|---|---|---|---:|---:|
| Saut en plan | 4 sur 4, à la seconde | 4 sur 4, à la seconde | 0 → 0 | 0 → 0 |
| Saut en hauteur | 4 sur 4, à la seconde | 4 sur 4, à la seconde | 0 → 0 | 0 → 0 |
| Dérive en plan (3 mm/min) | 4 sur 4, entre 2,7 et 3,3 cm | 4 sur 4, entre 2,5 et 3,6 cm | 0 → 0 | 0 → 0 |
| Dérive en hauteur | 0 sur 4 | 0 sur 4 | 32 → 0 | 21 → 43 (un passage 0 → 43, un autre 21 → 0) |
| Signal faux | – | – | 0 → 0 | 0 → 0 |
| Sans panne (mêmes passages) | – | – | 0 → 0 | 0 → 0 |

Le § 5.1 est retrouvé pour le premier rover. La dérive en hauteur n'est vue par aucune des deux veilles (limite
connue) ; sous cette panne, le second rover a un passage qui empire et un qui s'améliore.

### 3.5 Banc simulé (premier rover)

| Jeu | VBS+, secondes de fausse fixation | Passages qui empirent | Époques fixées |
|---|---:|---:|---:|
| 99 passages (onze scénarios, trois mailles, trois graines) | 520 → 520 | 0 | 71,15 % → 71,15 % |
| Trous et bords de réseau, 36 passages | 206 → 206 | 0 | identiques |
| Sites réels simulés, 54 passages | 372 → 372 | 0 | identiques |
| Contrôle : binaire de `main` contre binaire gelé, ancienne veille des deux côtés, 99 passages | 520 → 520 | 0 | identiques |

Le § 5.1 est retrouvé (520 → 520 ; 578 → 578 pour les 90 passages de trous, bords et sites).

## 4. Partie 2 : l'épreuve, comment elle s'est passée

- **Réseaux jamais vus** : « Nord » (autour de Lille, dix stations) et « Île-de-France » (douze stations), choisis
  parce que leurs stations enregistrent les quatre constellations à 1 s. Sept passages : nord-a à nord-d, idf-a à
  idf-c. Cinq jours jamais vus : 20, 21, 22, 24 et 25 novembre 2026, téléchargés après le gel.
- **Trois exécutions** de chaque passage : A, service complet et nouvelle veille ; B, service complet et ancienne
  veille ; C, service d'origine (GPS + Galileo) et nouvelle veille.
- **Passages réels** : 417 faits sur 420. Les trois manquants sont le même passage (21/11 à 8 h, nord-b) : la
  station MELH n'a pas de fichier au RGP ce matin-là.
- **Interruptions**, toutes écrites au journal de l'épreuve : arrêt du système le 30/11 après une heure (13
  passages complets gardés, le reste repris dans `tmux`) ; garde de mémoire le 02/12 sur les journées de 24 heures
  (aucune n'avait de résultat ; rejouées par tranches d'un quart d'heure après vérification, sur un jour de
  réglage, que le résultat est identique). **Aucun passage complet n'a été rejoué, aucun réglage n'a changé.**
- **IGNP** : les critères sont jugés sur tous les passages, comme écrit avant le gel. Chaque lecture est aussi
  donnée sans les passages où IGNP est une base (idf-a et idf-c : 40 passages sur 139).

## 5. La règle d'acceptation sur les réseaux jamais vus (E1, E2)

Voie VBS+, secondes de fausse fixation, ancienne → nouvelle veille (exécution B → exécution A).

| | Tous les passages (139) | Sans IGNP comme base (99) | Avec IGNP comme base (40) |
|---|---:|---:|---:|
| Premier rover, deux constellations | 1 → 1 | 0 → 0 | 1 → 1 |
| Premier rover, avec BeiDou | 7 → 25 | 6 → 6 | 1 → 19 |
| Premier rover, avec GLONASS | 2 → 2 | 0 → 0 | 2 → 2 |
| **Premier rover, total** | **10 → 28** | **6 → 6** | **4 → 22** |
| Premier rover, passages qui empirent | 1 | 0 | 1 |
| Second rover, deux constellations | 2 427 → 2 424 | 140 → 137 | 2 287 → 2 287 |
| Second rover, avec BeiDou | 9 748 → 9 564 | 0 → 0 | 9 748 → 9 564 |
| Second rover, avec GLONASS | 2 930 → 2 929 | 102 → 110 | 2 828 → 2 819 |
| **Second rover, total** | **15 105 → 14 917** | **242 → 247** | **14 863 → 14 670** |
| Second rover, passages qui empirent | 1 | 1 | 0 |
| Bases écartées sans panne pendant ces passages | 108 → 60 | 60 → 38 | 48 → 22 |

Les deux passages qui empirent :

- **CHE2, premier rover avec BeiDou, 22/11 à 2 h** (passage avec IGNP) : 0 → 18 secondes à 60 cm d'erreur, avec
  5 satellites. L'ancienne veille avait écarté une base à 1 288 s ; la nouvelle ne l'écarte qu'à 3 057 s.
- **BEUG, second rover avec GLONASS, 22/11 à 8 h**, à 44 km : 102 → 110 secondes. C'est le même épisode avec les
  deux veilles, une erreur en hauteur de 10,1 à 10,4 cm pour un seuil à 10 cm, compté 8 secondes de plus. Les deux
  veilles avaient écarté la même base au même moment.

**E1 (aucun passage n'empire) : pas tenu**, pour chaque rover, par un passage ; les deux rovers ne désignent pas
le même. **E2 (total strictement plus petit) : tenu pour le second rover, pas pour le premier** sur tous les
passages ; sans IGNP, la nouvelle veille est neutre (6 → 6 et 242 → 247).

Rovers GPS seul (cas toléré, sans critère) : premier rover 437 → 439 secondes (un passage empire, 0 → 5 ; un
s'améliore) ; second rover 2 157 → 2 134 (un passage empire, 169 → 173 ; deux s'améliorent).

## 6. Fausses alertes sur 24 heures (E3)

Veille seule, sans panne, quatre jeux de sept bases, cinq jours : 20 journées de réseau par réglage.

| Jeu de bases | Ancienne veille | Nouvelle veille | Temps hors service |
|---|---:|---:|---|
| nord-a | 22 | 25 | 10,4 % → 9,8 % |
| nord-b | 25 | 28 | 4,5 % → 5,5 % |
| idf-a (avec IGNP) | 12 | 8 | 15,3 % → 14,7 % |
| idf-b | 23 | 14 | 16,9 % → 15,8 % |
| **Les quatre** | **82** | **75** | **11,8 % → 11,5 %** |

**E3 (au plus la moitié) : pas tenu.** La baisse est de 9 %. Dans le Nord, la nouvelle veille écarte même un peu
plus.

Deux bases pèsent lourd, avec les deux veilles : **MAGR** est hors service 232 heures sur 240 (écartée une fois
par jour, elle ne revient pas), et **AMNS** est écartée deux fois par jour. Ce ne sont peut-être pas des fausses
alertes : une coordonnée publiée ou une antenne mal décrite donnerait le même effet. **Non examiné.**

Pendant les passages d'une heure de l'épreuve (§ 5), la baisse est plus nette : 108 → 60 bases écartées (0,78 →
0,43 par passage). C'est moins que la moitié visée, et bien moins que sur l'Alsace.

## 7. Pannes injectées sur les réseaux jamais vus (E4)

Saut de 17 cm en plan et dérive en plan de 3 mm/min, posés sur la base la plus proche des rovers ; 8 h et 20 h,
20 et 25 novembre.

| | Nord (nord-a) | Île-de-France, panne sur IGNP (idf-a) | Île-de-France, panne sur MLVL (idf-b, supplément sans critère) |
|---|---|---|---|
| Saut vu à la seconde, nouvelle veille | 4 sur 4 | **0 sur 4** | 4 sur 4 |
| Saut vu à la seconde, ancienne veille | 4 sur 4 | **0 sur 4** | 4 sur 4 |
| Dérive vue avant 4 cm, nouvelle veille | 4 sur 4 (2,8 à 3,6 cm) | **0 sur 4** | 3 sur 4 (2,5 à 4,1 cm) |
| Dérive vue avant 4 cm, ancienne veille | 4 sur 4 (2,9 à 3,6 cm) | **0 sur 4** | 4 sur 4 (1,8 à 3,9 cm) |
| VBS+, fausses fixations de plus avec la nouvelle veille, rovers à deux et trois constellations | aucune | aucune | aucune (22 → 0 pour le second rover) |

- **E4 (a), aucune fausse fixation de plus sous panne : tenu**, pour les deux rovers.
- **E4 (b), la base est écartée à temps dans les 16 passages : pas tenu**, 8 sur 16. Les 8 manqués sont ceux où
  la panne est sur IGNP ; l'ancienne veille ne la voit pas non plus. Sur le jour de réglage, un autre garde-fou
  mettait IGNP de côté 150 secondes après le saut, et la dérive n'était pas vue du tout.
- Hors IGNP, les deux veilles voient les pannes aussi vite l'une que l'autre.

## 8. Rovers à trois constellations

### 8.1 Les quatre voies, par profil (exécution A, toutes distances)

Époques fixées, puis secondes de fausse fixation et (épisodes).

**Sans les passages où IGNP est une base (99 passages).**

| Rover d'évaluation | Profil | Base seule | VRS | VBS | VBS+ |
|---|---|---|---|---|---|
| Premier | GPS seul | 49,6 %, 1 724 (24) | 59,7 %, 420 (7) | 60,7 %, 420 (7) | 61,0 %, 426 (10) |
| Premier | GPS + Galileo | 57,1 %, 0 | 64,7 %, 0 | 65,0 %, 0 | 67,1 %, 0 |
| Premier | + BeiDou | 59,2 %, 0 | 66,4 %, 0 | 66,9 %, 0 | 68,6 %, 6 (1) |
| Premier | + GLONASS | 59,0 %, 0 | 65,2 %, 0 | 65,5 %, 0 | 67,4 %, 0 |
| Second | GPS seul | 66,3 %, 0 | 80,7 %, 396 (7) | 81,5 %, 501 (7) | 81,4 %, 244 (5) |
| Second | GPS + Galileo | 74,5 %, 0 | 84,7 %, 32 (1) | 85,7 %, 29 (1) | 85,4 %, 137 (2) |
| Second | + BeiDou | 76,1 %, 0 | 85,9 %, 0 | 86,8 %, 0 | 86,1 %, 0 |
| Second | + GLONASS | 73,3 %, 0 | 84,2 %, 32 (1) | 85,2 %, 29 (1) | 85,2 %, 110 (1) |

**Tous les passages (139).**

| Rover d'évaluation | Profil | Base seule | VRS | VBS | VBS+ |
|---|---|---|---|---|---|
| Premier | GPS seul | 47,4 %, 1 838 (27) | 54,1 %, 534 (10) | 55,0 %, 534 (10) | 52,9 %, 439 (14) |
| Premier | GPS + Galileo | 53,8 %, 44 (2) | 61,1 %, 1 (1) | 61,4 %, 11 (2) | 60,2 %, 1 (1) |
| Premier | + BeiDou | 55,8 %, 0 | 62,9 %, 0 | 63,3 %, 10 (1) | 61,4 %, 25 (3) |
| Premier | + GLONASS | 55,4 %, 0 | 61,8 %, 0 | 61,9 %, 10 (1) | 60,1 %, 2 (2) |
| Second | GPS seul | 64,1 %, 0 | 77,0 %, 396 (7) | 77,6 %, 501 (7) | 68,5 %, 2 134 (60) |
| Second | GPS + Galileo | 75,7 %, 0 | 85,5 %, 100 (2) | 86,3 %, 108 (5) | 76,8 %, 2 424 (37) |
| Second | + BeiDou | 78,1 %, 0 | 87,1 %, 2 (1) | 87,8 %, 15 (4) | 80,5 %, 9 564 (84) |
| Second | + GLONASS | 74,3 %, 0 | 85,1 %, 100 (2) | 85,8 %, 108 (5) | 75,8 %, 2 929 (36) |

Satellites servis par époque (GPS / Galileo / BeiDou / GLONASS) : base seule 10,0 / 8,5 / 9,6 / 8,2 ; VRS 9,0 /
7,3 / 8,3 / 4,7 ; VBS 9,1 / 7,4 / 8,3 / 4,8 ; VBS+ 8,9 / 7,3 / 8,5 / 8,3. Le GLONASS des voies VRS et VBS ne vient
que de leurs replis sur une base.

### 8.2 Trois constellations contre deux, sous le même service (E5)

Voie VBS+, exécution A, mêmes mesures, appariées par station et par passage. Intervalles à 95 % par jour.

| Rover | Profil ajouté | Époques fixées, tous les passages | Épisodes de fausse fixation en plus, tous | Époques fixées, sans IGNP | Épisodes en plus, sans IGNP |
|---|---|---|---|---|---|
| Premier | BeiDou | +1,2 point [−0,11 ; +2,18] | +2 [−2 ; +7] | +1,5 [−0,15 ; +2,74] | +1 [0 ; +3] |
| Premier | GLONASS | −0,1 [−1,02 ; +0,77] | +1 [−2 ; +4] | +0,3 [−0,70 ; +1,34] | 0 |
| Second | BeiDou | +3,7 [+2,66 ; +4,99] | **+47 [+33 ; +61]** | +0,7 [+0,12 ; +1,14] | −2 [−4 ; 0] |
| Second | GLONASS | −1,1 [−2,08 ; +0,08] | −1 [−9 ; +6] | −0,2 [−1,29 ; +0,86] | −1 [−3 ; 0] |

- **E5 (a), la fixation ne baisse pas de plus d'un point (borne basse au-dessus de −1) : tenu pour BeiDou, pas
  tenu pour GLONASS** (borne basse à −1,02 pour le premier rover et −2,08 pour le second ; sans IGNP : −0,70 et
  −1,29).
- **E5 (b), pas de hausse établie des épisodes : pas tenu pour le second rover avec BeiDou sur tous les
  passages** (+47 épisodes, tous à MLVL près d'IGNP) ; tenu partout sans IGNP.
- **Ce sur quoi les deux rovers s'accordent, sans IGNP** : BeiDou aide un peu ; GLONASS ne change rien de
  mesurable ; aucune hausse des fausses fixations n'est établie. Sur les jours de réglage, la baisse du second
  rover avec GLONASS venait d'une station loin de toute base (BVOI), sur toutes les voies : le rover, pas le
  service. Ce n'est pas revérifié sur l'épreuve.

### 8.3 VBS+ contre VRS, à trois constellations, jusqu'à 50 km (E6)

| Rover | Profil | Époques fixées VRS → VBS+, tous | Épisodes VRS, VBS+, tous | Époques fixées, sans IGNP | Épisodes, sans IGNP |
|---|---|---|---|---|---|
| Premier | + BeiDou | 62,9 % → 61,4 % | 0, 3 | 66,4 % → 68,6 % (+2,2) | 0, 1 |
| Premier | + GLONASS | 61,8 % → 60,1 % | 0, 2 | 65,2 % → 67,4 % (+2,2) | 0, 0 |
| Second | + BeiDou | 87,1 % → 80,5 % | 1, **84** | 85,9 % → 86,1 % (+0,2) | 0, 0 |
| Second | + GLONASS | 85,1 % → 75,8 % | 2, **36** | 84,2 % → 85,2 % (+1,0) | 1, 1 |

**E6 : pas tenu sur tous les passages**, ni pour les épisodes ni pour la fixation. **Sans IGNP** : la fixation est
tenue pour les deux rovers ; les épisodes aussi, sauf un épisode de 6 secondes du premier rover avec BeiDou (MELR,
24/11 à 14 h, 10,5 cm en hauteur) que le VRS n'a pas. Entre 30 et 50 km, le VBS+ fixe 1 à 2 points de moins que le
VRS, pour les deux rovers.

### 8.4 Le service complet nuit-il aux rovers d'aujourd'hui ? (E7)

Rover GPS + Galileo, voie VBS+, service complet (A) contre service d'origine (C).

| Rover | Époques fixées, tous | Secondes de fausse fixation, tous | Époques fixées, sans IGNP | Secondes, sans IGNP |
|---|---|---|---|---|
| Premier | 62,4 % → 60,2 % (−2,2) | 20 → 1 | 67,4 % → 67,1 % (−0,3) | 0 → 0 |
| Second | 80,3 % → 76,8 % (−3,5) | 2 206 → 2 424 | 85,6 % → 85,4 % (−0,2) | 10 → 137 (3 → 2 épisodes) |

**E7 : pas tenu sur tous les passages.** Avec IGNP comme base, ajouter BeiDou au réseau fait perdre 9 à 15 points
de fixation au VBS+ (44,9 % → 36,2 % et 62,2 % → 47,3 %). **Sans IGNP**, la fixation ne bouge pas ; le second
rover compte plus de secondes fausses pour un épisode de moins.

## 9. IGNP : une base à horloge libre, et le VBS+

- **Le fait** : IGNP (Septentrio PolarX5, RGP) n'asservit pas son horloge : environ 0,2 ms d'écart, en dérive
  (mesuré le 19/11 contre CHE2 et MLVL). C'est la seule des 22 stations dans ce cas.
- **Ses mesures sont saines** : les phases entre IGNP et MLVL, à 12 km, sont propres. Base seule, VRS et VBS ne
  souffrent pas.
- **C'est le VBS+ qui les mélange mal avec celles des autres bases** : l'écart à l'entier de son niveau commun
  passe de 0,01 à 0,06–0,09 cycle.

Épreuve, passages avec IGNP comme base (40 passages), rover GPS + Galileo :

| | VBS+ | VRS |
|---|---:|---:|
| Second rover, époques fixées | 47,3 % | 88,6 % |
| Second rover, épisodes de fausse fixation | 35 (2 287 s) | 1 (68 s) |
| Premier rover, époques fixées | 36,2 % | 49,0 % |
| Premier rover, épisodes | 1 (1 s) | 1 (1 s) |

Avec trois constellations, 121 des 123 épisodes de fausse fixation du VBS+ sont à MLVL, à 12 km d'IGNP. Une panne
posée sur IGNP n'est pas vue par la veille (§ 7). Le réglage de la veille n'y change rien.

**Les deux rovers ne s'accordent pas sur les fausses fixations** (le premier n'en compte presque pas) ; ils
s'accordent sur la perte de fixation. **Non corrigé dans cette mission.** Les bases à bas coût (u-blox F9P) ont la
même horloge libre : le défaut touche le réseau pour lequel le VBS+ est fait.

## 10. Épreuve sur le banc simulé (graine 2911, 33 passages par réglage)

| | Premier rover | Second rover |
|---|---|---|
| **S2**, passages qui empirent, rovers à deux et trois constellations | 0 | 0 |
| **S3**, total des secondes de fausse fixation, ancienne → nouvelle | 1 555 → 1 555 | 2 010 → 2 010 |
| Rover GPS seul (cas toléré) | 1 333 → 1 365, deux passages du scénario de dérive empirent (30 → 46, 59 → 75) | 0 → 0 |

**S2 et S3 : tenus.** Sous les pannes simulées, le VBS+ compte 20 à 50 fois moins de secondes de fausse fixation
que le VRS et le VBS (premier rover, deux constellations : 342 contre 17 888) : sa veille fait son travail.
Troisième constellation, voie VBS+ : +1,4 point avec BeiDou et +0,5 avec GLONASS (premier rover), +0,9 et 0
(second).

## 11. Tableau des critères

« Tous » : tous les passages, comme le protocole l'exige ; c'est le verdict. « Sans IGNP » : pour comprendre.

| Critère | Verdict (tous) | Sans IGNP | En une ligne |
|---|---|---|---|
| S0 rien ne change par défaut | tenu | – | fichiers identiques au binaire de `main` |
| S1 monde simulé propre | tenu sur les voies de réseau | – | 3 s à 10,0 cm en « base seule » pour le second rover avec BeiDou |
| S2 règle, simulé, passage par passage | tenu | – | aucun passage n'empire |
| S3 règle, simulé, total | tenu | – | totaux égaux |
| E1 règle, réel, passage par passage | **pas tenu** | **pas tenu** (second rover, un passage, +8 s) | un passage empire pour chaque rover |
| E2 règle, réel, total strictement plus petit | **pas tenu** (premier rover : 10 → 28) | **pas tenu** (6 → 6 et 242 → 247) | la nouvelle veille est neutre |
| E3 fausses alertes sur 24 h | **pas tenu** | **pas tenu** | 82 → 75 |
| E4 (a) pas de fausse fixation de plus sous panne | tenu | tenu | – |
| E4 (b) pannes vues à temps | **pas tenu** (8 sur 16) | tenu sur nord-a (8 sur 8) | la panne sur IGNP n'est pas vue |
| E5 (a) troisième constellation, fixation | tenu pour BeiDou, **pas tenu** pour GLONASS | tenu pour BeiDou ; GLONASS : tenu pour le premier rover, pas pour le second (−1,29) | – |
| E5 (b) troisième constellation, épisodes | **pas tenu** (second rover, BeiDou) | tenu | – |
| E6 VBS+ contre VRS | **pas tenu** | fixation tenue ; épisodes : un de trop (6 s, premier rover) | – |
| E7 service complet contre service d'origine | **pas tenu** | fixation tenue ; secondes fausses : pas tenu pour le second rover (10 → 137) | – |
| Remesure du § 5.1, règle sur l'Alsace | premier rover : tenue ; **second rover : pas tenue** | – | deux passages à deux constellations empirent |

## 12. Défauts trouvés en chemin

- **Boucle sans fin de l'orbite GLONASS** (bibliothèque commune, `ge_glo_integrate`) : une mesure démesurée la
  faisait tourner sans fin dans le second rover. Trouvée par le fuzz. La garde est dans mon code ; la boucle sans
  borne reste dans la bibliothèque, que je n'ai pas le droit de modifier.
- **Le rover du dépôt fixe moins avec les entiers de BeiDou** qu'à deux constellations (§ 2). Contourné dans le
  banc, pas corrigé.
- **Journées de 24 heures et mémoire** : lues d'un bloc, elles ne tiennent plus sur le poste ; il faut les lire
  par tranches (`--tranches 900`).

## 13. Ce que ces mesures ne disent pas

- Rien sur le mouvement, le ciel masqué, les récepteurs et antennes à bas coût : toutes les stations sont des
  stations géodésiques fixes. C'est sous un ciel masqué qu'une troisième constellation sert le plus.
- Rien sur ce qu'un récepteur du commerce ferait de GLONASS : aucun des deux rovers ne fixe ses entiers, et le
  réseau ne le corrige pas.
- Neuf stations-rovers, deux régions de plaine, cinq jours d'un même mois : un ordre de grandeur. Les intervalles
  sont calculés par jour, sur cinq jours seulement.
- Pour MAGR et AMNS, rien ne dit si la veille a raison ou tort de les écarter.
- La remesure du § 5.1 porte sur les données où le réglage a été trouvé : elle ne prouve pas le réglage.

## 14. Bilan

### Fait et testé

- Protocole commité seul, précisions datées avant le gel, gel, épreuve lancée une seule fois (interruptions
  notées), remesure du § 5.1.
- Code : gcc-14 et clang-18 sans avertissement, essais (`t_banc` 34, `t_veille` 14, `t_fabrique` 11, `t_reel` 13,
  `t_rover2` 16, `t_commune` 7…), ASan et UBSan, fuzz (dont la cible nouvelle `fz_profils`).
- Essais nouveaux : `les_constellations_et_les_profils_se_lisent_en_lettres`,
  `une_scene_a_quatre_constellations_porte_beidou_et_glonass_et_les_profils_partagent_les_mesures`,
  `le_reseau_sert_beidou_le_vbs_plus_sert_glonass_depuis_l_ancre_et_les_compteurs_sont_ranges_par_rover`,
  `le_premier_rover_porte_beidou_sans_chercher_ses_entiers_sauf_si_on_le_demande`,
  `glonass_est_porte_depuis_l_ancre_sans_correction_de_reseau`, `beidou_se_fixe_glonass_reste_flottant`,
  `si_beidou_empeche_la_fixation_le_repli_sur_gps_et_galileo_fixe_quand_meme`,
  `glonass_sans_canal_de_frequence_est_ecarte`,
  `une_pseudo_distance_demesuree_est_ecartee_sans_bloquer_le_calcul`,
  `une_scene_a_quatre_constellations_se_relit_des_fichiers_et_une_station_se_rejoue_sous_plusieurs_profils`,
  `une_ephemeride_beidou_recue_en_fin_de_semaine_est_placee_dans_la_bonne_semaine`,
  `des_mesures_demesurees_ne_donnent_pas_de_solution_a_variance_non_finie`.

### Fait mais non essayé sur du vrai matériel

- Tout : ce sont des rejeux de fichiers publics (RGP, IGS) et un banc simulé. Aucun récepteur réel, aucun flux
  réel, rien sur le serveur d'essai, la station d'essai, crtk.net ni Centipède.

### Pas fait

- La correction du VBS+ pour les bases à horloge libre.
- La cause du défaut du rover du dépôt avec les entiers de BeiDou.
- L'examen de MAGR et AMNS.
- Une correction de réseau pour GLONASS.

### Décisions qui appartiennent au propriétaire

1. **Le réglage de la veille (12 mm, 2,0 cm).** *Décidé le 04/12/2026 : refusé, on garde 6 mm et 2,5 cm.* Pour : deux à trois fois moins de fausses
   alertes sur l'Alsace par passage d'une heure, 44 % de moins sur les réseaux jamais vus ; pannes vues aussi vite ; banc
   simulé inchangé. Contre : la règle n'est pas tenue à la lettre par le second rover (deux passages à deux
   constellations, +15 s et +3 s, sur l'Alsace ; un passage, +8 s, sur les réseaux jamais vus) ; le gain sur 24
   heures est faible (29 % sur l'Alsace, 9 % ailleurs) ; un rover GPS seul passe de 0 à 848 secondes de fausse
   fixation. Les deux rovers ne s'accordent pas : **je ne peux pas conclure que la règle est tenue.** Mon avis :
   garder le réglage est défendable si les rovers GPS seul restent un cas toléré, mais la règle doit alors être
   dite « presque tenue », pas « tenue ».
2. **Le VBS+ et les bases à horloge libre.** *Décidé le 04/12/2026 : mission à ouvrir après « interférences et
   leurres ».* C'est de loin le plus gros effet mesuré. Je recommande une mission à
   part : ramener les mesures de chaque base à l'instant nominal dans le VBS+ livré, avec un protocole.
3. **GLONASS** : *décidé le 04/12/2026 : il reste servi depuis la base d'ancrage.* Sans correction de réseau ni
   entiers fixés, il n'apporte rien de mesurable ici. À décider : le
   laisser servi depuis l'ancre par le VBS+, ou attendre une vraie correction de réseau.
4. **Signaler à qui maintient la bibliothèque commune** la boucle sans borne de l'orbite GLONASS et le défaut du
   rover avec BeiDou. *Décidé le 04/12/2026 : un agent (cloud) corrige la boucle dans une PR à part.*
