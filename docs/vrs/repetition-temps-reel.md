# Répétition du temps réel de la station virtuelle

## En dix lignes

On a rejoué sur un PC, dans Docker, un jour public du RGP (12 octobre 2026) comme si les stations émettaient en direct.
Les fichiers des stations sont publiés en RTCM sur le caster du hub. Un service calcule le réseau et la station virtuelle en continu. Un rover simulé (la station retirée) la reçoit par le caster et calcule sa position.
Rien ne sort de la machine : rien sur crtk.net, rien sur le serveur d'essai ni la station d'essai, aucun récepteur contacté.
Sur 2 h à 30 s, le temps réel donne le même résultat que le calcul hors ligne, à quelques époques près : à Sète 218 époques servies sur 240 dans les deux cas, 172 fixées contre 171 ; à Aix 97 servies, 84 fixées contre 85 ; à Marseille 92 servies contre 91, 46 fixées contre 49.
Aucune fausse fixation, dans aucun passage.
Chaque écart est expliqué plus bas. Le principal : après un refus, le rover retrouve la station virtuelle une à deux minutes après le service, parce que le caster ne réessaie qu'une fois par minute.
Une base coupée 5 minutes : la station virtuelle n'est plus servie pendant la coupure (le rover retombe sur la base proche), et elle est de nouveau servie dès la première époque du retour de la base. Le rover la retrouve 90 s plus tard.
Le calcul est léger : une époque du réseau prend environ 1 ms, la correction part 0,1 s après la mesure (c'est la latence simulée des bases), le service tient dans 120 Mo.
Trois défauts ont été trouvés et corrigés grâce à la répétition : l'encodeur MSM7 (#213), le temps de verrouillage absent des fichiers, et la station virtuelle qui bougeait de 9 cm après chaque connexion.
Sur 24 h : aucune fausse fixation, et le service en direct suit le calcul hors ligne à Sète (2 535 époques servies contre 2 525, 2 272 fixées contre 2 273) et à Marseille (302 contre 303). À Aix il sert 119 époques de moins (1 881 contre 2 000) : la coupure de 5 minutes d'une base à midi lui coûte un satellite pendant 1 h 40. Mémoire stable sur 24 h.

## Ce qui tourne

Le mode d'emploi est dans `bench/vrs/repetition/README.md`.

| Conteneur | Rôle |
|---|---|
| `db`, `backoffice`, `caster` | la pile du hub, sans le bloc qui lit crtk.net |
| `rejeu` | les fichiers RINEX de toutes les stations sauf la cible, publiés comme des bases NTRIP, à l'heure |
| `reseau` | le cœur réseau et la station virtuelle en continu, branchés au caster comme l'est vbsd |
| `mobile` | le rover : il envoie sa position (GGA), reçoit la station virtuelle par le mountpoint `VBS`, et calcule aussi contre la base réelle la plus proche |
| `mobile-tuile` | le même rover, servi à la tuile de 0,05° (mountpoint `VBST`), comme le prévoit le contrat du service |

Les règles sont celles du banc hors ligne (`docs/vrs/preuve-donnees-reelles.md`) : au moins 7 satellites corrigés, au moins 4 satellites fermés par côté du triangle, sinon on ne sert pas. Une fixation est fausse au-delà de 5 cm en plan ou de 10 cm en hauteur.

Quand la station virtuelle est refusée, le caster du hub envoie au rover la base réelle la plus proche (« repli »), et réessaie la station virtuelle toutes les 60 s.

## Deux heures à 30 s, comparées au hors ligne

12 octobre 2026, 8 h–10 h GPS, neuf stations entre Montpellier et Marseille, 240 époques.

| Cible | | Servies | Fixées | Fausses | 1re fixation | Plan / hauteur |
|---|---|---|---|---|---|---|
| Sète | temps réel | 218 | 172 (72 %) | 0 | 1 170 s | 5 / 10 mm |
| | hors ligne | 218 | 171 (71 %) | 0 | 1 110 s | 4 / 10 mm |
| Aix | temps réel | 97 | 84 (35 %) | 0 | 1 500 s | 6 / 5 mm |
| | hors ligne | 97 | 85 (35 %) | 0 | 1 470 s | 6 / 5 mm |
| Marseille | temps réel | 92 | 46 (19 %) | 0 | 2 820 s | 9 / −9 mm |
| | hors ligne | 91 | 49 (20 %) | 0 | 2 730 s | 10 / −12 mm |

La base réelle la plus proche donne exactement le même nombre de fixations en temps réel et hors ligne (74 à Sète, 70 à Aix, 70 à Marseille), aucune fausse.

Le rover servi à la tuile donne le même résultat que le rover servi à sa position, sauf à Marseille (42 fixées contre 46 : la tuile est à 2,4 km).

### Les écarts, un par un

- **Le rover calcule moins d'époques que le service n'en sert** (Sète 214 pour 218, Aix 96 pour 97, Marseille 86 pour 92). Au début, et après chaque refus, le rover est sur la base proche. Le caster ne redemande la station virtuelle qu'une fois par minute : le rover la retrouve 30 à 120 s après que le service l'a de nouveau acceptée. Hors ligne, il la reçoit dès la première époque servie. C'est le comportement réel du caster, pas un défaut du calcul.
- **La première fixation arrive 30 à 90 s plus tard.** Même cause : le filtre du rover démarre une à quatre époques plus tard, et il lui faut le même temps pour fixer.
- **Quelques fixations en plus ou en moins** (Sète +3 et −2, Aix −1, Marseille −3). Toutes sont des époques où le test de validation est au bord de son seuil (ratio entre 2,8 et 3,2 pour un seuil de 3), ou les deux premières époques fixées du hors ligne, que le filtre démarré plus tard n'a pas encore le droit de fixer. Vérifié époque par époque.
- **Marseille : 92 époques servies contre 91.** Une époque de différence à la limite des 7 satellites ; je n'ai pas cherché laquelle.

## Une base coupée cinq minutes

Même passage à Sète ; la base d'Agde (la plus proche, dans le triangle) se tait de 9 h 00 à 9 h 05.

| | Servies | Fixées | Fausses |
|---|---|---|---|
| Sans coupure | 218 | 172 | 0 |
| Avec coupure | 207 | 180 | 0 |

- Pendant la coupure (11 époques), la station virtuelle est refusée : sans Agde, il reste trop peu de satellites corrigés. Le rover est basculé sur la base proche, qui est justement Agde : il n'a aucune correction pendant 5 minutes.
- **Reprise à chaud** : au retour d'Agde, le service sert de nouveau dès la première époque. Le récepteur n'avait pas perdu ses satellites pendant la coupure du lien (son temps de verrouillage a continué de croître) : le cœur réseau garde ses entiers. Sans cette règle, il fallait repartir de zéro.
- Le rover retrouve la station virtuelle 90 s après le retour, et refixe 2 minutes plus tard.
- **Plus de fixations avec la coupure que sans** (180 contre 172) : après la coupure, le filtre du rover repart de zéro et fixe pendant 23 époques où le filtre resté en route était flottant (ratio vers 2). Ce n'est pas un gain de la coupure, c'est le hasard d'un redémarrage ; aucune de ces fixations n'est fausse.
- Le service a attendu la base muette 2 s aux deux premières époques de la coupure, puis plus du tout.

## Délais et charge

| Mesure (2 h, 30 s, Sète) | Médiane | 95 % | Maximum |
|---|---|---|---|
| De la mesure à la fin du calcul du service | 0,103 s | 0,106 s | 0,171 s |
| dont attente des bases | 0 ms | 1 ms | 29 ms |
| dont calcul du cœur réseau | 0,8 ms | 1,3 ms | 3,2 ms |
| De la mesure à l'arrivée de la correction chez le rover | 0,10 s | 0,10 s | 0,11 s |

Le délai de 0,1 s est la latence simulée des bases. Ces délais ne comptent ni le réseau mobile du rover ni la vraie liaison des bases.

| Conteneur | Processeur moyen | Mémoire maximum |
|---|---|---|
| service (`reseau`) | 0,06 % | 117 Mo |
| caster | 0,12 % | 5 Mo |
| back-office | 0,15 % | 29 Mo |
| base de données | 1,35 % | 106 Mo |

## Défauts trouvés par la répétition

1. **Encodeur MSM7** : 2 à 3 % des codes GPS L2 et L5 étaient écrits « absents ». Avec l'ancien encodeur, Sète n'était servie que 211 époques, Aix 81, Marseille 53. Corrigé dans #213, que cette branche contient.
2. **Temps de verrouillage** : les fichiers RINEX n'en ont pas. Sans lui, le rover ne fixait jamais. Le rejeu le reconstitue à partir des arcs de phase.
3. **Station virtuelle déplacée de 9 cm** : le caster donne d'abord la position du rover dans l'adresse de la demande, arrondie au millionième de degré, puis relaie ses GGA, plus fines. Le service suivait cet écart : dix secondes après chaque connexion, la station virtuelle « à la position du rover » bougeait de 9 cm et le rover repartait de zéro. À 30 s cela ne se voyait pas (la première époque arrive après la première GGA). Vu à 1 Hz. Corrigé : la station virtuelle ne bouge plus pour moins d'un mètre. Le service à la tuile n'a jamais eu ce défaut.

## À 1 Hz

Mêmes passages, avec les fichiers à 1 s de l'IGN (12 octobre, 8 h–10 h, 7 200 époques), le compte
des fenêtres en secondes (#193) et le réglage du rover à 1 Hz (#205). Neuf stations, dont la cible.

| Cible | | Servies | Fixées (des 7 200) | Fausses | 1re fixation | Plan / hauteur |
|---|---|---|---|---|---|---|
| Sète | temps réel | 5 275 | 4 324 (60 %) | 0 | 1 591 s | 6 / 18 mm |
| | hors ligne | 5 278 | 4 481 (62 %) | 0 | 1 526 s | 6 / 18 mm |
| Aix | temps réel | 3 314 | 2 937 (41 %) | 0 | 1 121 s | 5 / 7 mm |
| | hors ligne | 3 317 | 2 982 (41 %) | 0 | 1 077 s | 5 / 7 mm |
| Marseille | temps réel | 2 478 | 1 390 (19 %) | 0 | 2 717 s | 12 / −18 mm |
| | hors ligne | 2 471 | 1 413 (20 %) | 0 | 2 687 s | 12 / −21 mm |

Le rover servi à la tuile donne le même résultat à Sète et à Aix (4 320 et 2 923 fixées), un peu
moins à Marseille (1 279, la tuile est à 2,4 km). La base réelle la plus proche fixe 29 à 30 % des
époques, aucune fausse.

Le service tient la cadence sans peine : 0,7 ms de calcul par époque, 0,3 % d'un processeur,
120 Mo.

### Les écarts

- **Fixées en moins (157 à Sète, 45 à Aix, 23 à Marseille)** : le retard du rover après chaque
  refus, comme à 30 s. Le caster ne redemande la station virtuelle qu'une fois par minute ; à
  Sète, cela fait 258 époques servies que le rover n'a pas reçues, en quatre reprises.
- **Servies : 3 de moins à Sète et à Aix, 7 de plus à Marseille**, sur 7 200. À la limite des
  7 satellites ; non cherché époque par époque.
- **Le service attend 24 s à la première époque** : le temps que les neuf bases soient connectées
  au démarrage. Ensuite l'attente est nulle.

### Un défaut trouvé à 1 Hz, corrigé

Au premier passage, le rover servi « à sa position » ne fixait que 3 834 époques, contre 4 321 à
la tuile. Cause : le caster donne d'abord la position du rover arrondie au millionième de degré,
puis ses GGA. La station virtuelle bougeait de 9 cm dix secondes après chaque connexion, et le
rover repartait de zéro (7 fois en 2 h). Corrigé : la station virtuelle ne bouge plus pour moins
d'un mètre. Au second passage : 4 324 contre 4 320, et plus aucun redémarrage.

### Ce que la répétition ne peut pas dire à 1 Hz

- **#209** (cœur réseau à 1 Hz : indicateur de perte de verrouillage non confirmé). Hors ligne, il
  fait passer Sète de 73 % à 92 % d'époques servies. En temps réel, le résultat est le même avec ou
  sans lui (5 275 et 5 273). Le rejeu transforme chaque indicateur du fichier en remise à zéro du
  temps de verrouillage, ce qui « confirme » le saut : #209 ne peut donc pas agir. Seul un vrai
  flux de récepteur à 1 Hz dira s'il sert.
- **Le rover simulé saute des époques** quand il attend une correction qui ne vient pas (pendant
  les bascules entre station virtuelle et base proche) : 246 époques sur 7 200 à Sète, 73 à Aix et
  à Marseille. Elles ne sont comptées nulle part ; les pourcentages ci-dessus sont rapportés aux
  7 200 époques.

## Vingt-quatre heures

Trois passages de 24 h (0 h à 24 h du 12 octobre), à Sète, Aix et Marseille, avec la base réelle la plus proche du rover coupée 5 minutes à midi : AGDE pour Sète, MARS pour Aix, AXPV pour Marseille (une première version de ce rapport disait AGDE pour les trois, c'était faux). Un premier lancement avait été perdu : Docker s'est arrêté quand l'application de bureau s'est mise à jour.

Ces passages ont été lancés avec le binaire d'avant la correction du défaut n° 3 (station virtuelle déplacée de 9 cm). La voie « à la position du rover » en porte la trace ; la voie « à la tuile », qui n'a jamais eu ce défaut, est celle qui se compare au hors ligne.

### Résultat

| | Sète | Aix | Marseille |
|---|---|---|---|
| Époques servies, en direct | 2 535 | 1 881 | 302 |
| Époques servies, hors ligne | 2 525 | 2 000 | 303 |
| Fixées, rover servi à la tuile | 2 272 (79 %) | 1 629 (57 %) | 73 (3 %) |
| Fixées, rover servi à sa position | 1 883 (65 %) | 1 632 (57 %) | 73 (3 %) |
| Fixées, hors ligne | 2 273 (79 %) | 1 863 (65 %) | 110 (4 %) |
| Fausses fixations | 0 | 0 | 0 |
| Écart moyen, plan / hauteur | 4 / −3 mm | 7 / −4 mm | 18 / −14 mm |
| Repli sur la base proche (époques) | 351 | 1 013 | 2 583 |
| Sans correction à temps (époques) | 20 | 60 | 16 |
| Base réelle la plus proche, fixées | 409 (hors ligne 376) | 773 (777) | 765 (773) |

Délai entre la mesure et la fin du calcul : 0,10 s en médiane, 0,11 s à 95 %, 2,1 s au pire (les 11 époques de la coupure, où le service attend 2 s la base absente). Calcul du réseau : 0,9 ms en médiane, 12 ms au pire.

Mémoire sur 24 h : service 114 → 118 Mo, rover 180 → 182 Mo, rejeu 451 → 454 Mo, base de données 102 → 138 Mo, caster 17 Mo au plus. Rien ne gonfle.

### Les écarts, un par un

Pour séparer les causes, le « jumeau » (`gnss-vrs repetition jumeau`) a rejoué les mêmes 24 h par le même chemin que le direct, sans caster, sans horloge et **sans la coupure**.

1. **Avant midi, le direct et son jumeau décident pareil** : 6 époques d'écart sur 1 440 à Sète, 2 à Aix.
2. **Pendant la coupure (12 h 00 à 12 h 05)** : 11 époques non servies à Sète et à Aix. C'est voulu : la base coupée est l'ancre de leur triangle.
3. **Après la coupure, Aix perd un satellite pendant 1 h 40.** De 12 h 53 à 14 h 35, le service compte 6 satellites là où il en compterait 7 sans coupure, et refuse 124 époques. Le jumeau, avec la même coupure de MARS, le reproduit (1 884 époques servies contre 2 011 sans coupure). La reprise à chaud elle-même marche : à 12 h 05, les sept satellites déjà suivis reviennent fermés avec leurs entiers. Le satellite perdu est **G24, sur la liaison MARS–MICH**, levé juste avant midi. Sur cette liaison, sa moyenne de Melbourne-Wübbena reste à 0,39 cycle d'un entier pendant tout son passage, même au-dessus de 30° : sa voie large ne passe jamais nettement la validation. Sans coupure, elle l'a passée de justesse à 12 h 11 (taux de réussite tout juste au-dessus de 0,999). Avec la coupure, il manque dix mesures, la fenêtre est ratée de 0,0001, et la validation échoue tout l'après-midi. Le triangle PALI–MARS–MICH ne ferme donc que 6 satellites. Aix revient à 14 h 36 quand un autre satellite (G17) se ferme ; G24 ne revient jamais sur cette liaison. Les deux autres côtés donnaient pourtant la réponse : G24 y est fixé (PALI–MARS 49, PALI–MICH 80), la fermeture impose 31 sur MARS–MICH, l'entier du passage sans coupure. Correction proposée au propriétaire : compléter la voie large par la fermeture du triangle.
4. **Sète, voie « à la position » : 1 883 fixées contre 2 272 à la tuile.** À trois reconnexions (1 h 56, 15 h 37, 20 h 19), la station virtuelle a bougé de 9 cm puis est revenue : le rover est reparti de zéro deux fois de suite. Les deux premières fois il a refixé. La troisième, à 20 h 20, il n'a plus fixé jusqu'à minuit (flottant, à 18 cm). Le rover servi à la tuile, lui, n'est pas reparti de zéro et a continué de fixer. Le défaut des 9 cm est corrigé depuis.
5. **Ce que cet accident montre** : le banc hors ligne lancé à 20 h 20 à Sète donne la même chose, 372 époques servies sur 432 et aucune fixée jusqu'à minuit. Un rover qui arrive à cette heure-là ne fixe pas, alors qu'un rover déjà fixé le reste. **Mesure du seuil de 7 satellites** (sans changer la règle) : rover qui démarre à froid toutes les 30 minutes (47 créneaux d'une heure, banc hors ligne, avec #219 et #220), avec le seuil à 6, 7 et 8 grâce à des binaires de mesure.
   - Le seuil n'est pas ce qui bloque le soir : de 20 h 00 à 21 h 30, le rover ne fixe dans aucun créneau, quel que soit le seuil. Avec 6, le service sert davantage, mais le rover ne fixe pas davantage.
   - La base réelle la plus proche (AGDE, 22 km) ne fixe pas non plus de 18 h à 21 h, avec 14 à 19 satellites : ce soir-là, une ligne de 22 km ne fixe pas, station virtuelle ou non.
   - Sur la journée, à Sète : seuil 6, 4 151 époques servies et 2 758 fixées ; seuil 7, 3 508 et 2 291 ; seuil 8, 2 786 et 1 822. Même sens à Aix, Marseille et Saint-Martin-de-Crau. Aucune fausse fixation dans aucun cas.
   - Les créneaux où les époques servies ont surtout 7 satellites fixent moins (4 sur 8, première fixation médiane 29 min) que ceux qui ont surtout 8 satellites ou plus (36 sur 39, 20 min).
   - Un seul jour : rien de cela ne suffit pour changer la règle, qui reste à 7.
6. **Aix et Marseille, fixées en moins** (1 629 contre 1 863 ; 73 contre 110) : à Aix, les 124 époques du point 3 et les reprises après repli (le caster ne réessaie la station virtuelle qu'une fois par minute, voir plus haut) ; à Marseille, 96 % du temps est en repli et les fixations se jouent sur quelques dizaines d'époques.
7. **Sète servie 10 époques de plus qu'hors ligne** (2 535 contre 2 525) : le jumeau, sans coupure, en sert 2 542. L'écart avec le banc hors ligne vient donc du chemin du direct (trames RTCM, signaux et éphémérides appris au fil du flux) et non du temps réel ; il n'a pas été séparé plus finement sur 24 h.

## Vingt-quatre heures de référence, toutes corrections

Même protocole que ci-dessus (12 octobre, 0 h à 24 h, Sète, Aix, Marseille, base la plus proche coupée 5 minutes à midi), passé du 14 novembre 17 h 56 au 15 novembre 17 h 57 UTC, avec toutes les corrections : station virtuelle à la position sans le saut de 9 cm (défaut n° 3), horloge de la station virtuelle (#219), constante de fermeture (#220), voie large complétée par la fermeture du triangle (#223) et la reprise après coupure (cette PR ; aucune coupure de la machine pendant le passage). Hors ligne de comparaison refait avec le même moteur (sans la coupure de midi).

| | Sète | Aix | Marseille |
|---|---|---|---|
| Époques servies, en direct (avant) | **2 572** (2 535) | **2 056** (1 881) | **790** (302) |
| Époques servies, hors ligne, même moteur (ancien moteur) | 2 585 (2 525) | 2 065 (2 000) | 804 (303) |
| Fixées, rover servi à la tuile (avant) | **2 315**, 80 % (2 272) | **1 897**, 66 % (1 629) | **450**, 16 % (73) |
| Fixées, rover servi à sa position (avant) | **2 313**, 80 % (1 883) | **1 897**, 66 % (1 632) | **559**, 19 % (73) |
| Fixées, hors ligne, même moteur | 2 320 | 1 957 | 572 |
| Fausses fixations | **0** | **0** | **0** |
| Écart moyen, plan / hauteur (à la tuile) | 4 / −3 mm | 5 / −6 mm | 10 / −26 mm |
| Repli sur la base proche (avant) | 315 (351) | 835 (1 013) | 2 097 (2 583) |

Délai entre la mesure et la fin du calcul : 0,10 s en médiane, 0,11 s à 95 %, 2,1 s au pire (la coupure). Calcul du réseau : 0,9 à 1,0 ms en médiane, 11 ms au pire. Mémoire stable (service 114 → 119 Mo, rover 180 → 183 Mo, rejeu 451 → 457 Mo).

Ce qui change, et pourquoi :

1. **Le direct suit le hors ligne au même moteur** : 13, 9 et 14 époques servies en moins. À Sète et à Aix, ce sont surtout les 11 à 12 époques de la coupure de midi (le hors ligne n'a pas de coupure). À Marseille, qui n'est pas servie à midi de toute façon, les 14 époques ne sont pas localisées : c'est l'ordre de grandeur de l'écart déjà vu entre le chemin du direct et le hors ligne (point 7 ci-dessus, Sète +10).
2. **Aix ne perd plus son septième satellite après la coupure** : le service revient à 12 h 05 min 30 s, 30 s après le retour de MARS, et de 13 h à 16 h plus aucune époque n'est refusée faute de satellites (111 avant). Sète revient à 12 h 06. C'est l'objet de #223, et l'objectif « même service que sans coupure en quelques minutes » est atteint.
3. **Marseille est servie 2,6 fois plus** (790 contre 302) : la complétion de la voie large par la fermeture ferme des satellites sur les côtés longs de son triangle, surtout de 8 h à 11 h, de 13 h à 16 h et de 20 h à 21 h (une heure, 18 h, en perd 11). Le hors ligne au même moteur dit la même chose (804). À la position du rover, 559 fixées contre 450 à la tuile : la tuile est à 2,4 km du rover, qui garde alors une vraie ligne de base. La hauteur reste à −24 à −26 mm, le biais connu de Marseille (« Hauteur de Marseille » dans `preuve-donnees-reelles.md` ; les métadonnées des stations sont hors de cause, voir `fiches-stations.md`, #235).
4. **Sète, voie « à la position »** : 2 313 fixées contre 1 883 ; la station virtuelle ne saute plus de 9 cm aux reconnexions, et le rover ne repart plus de zéro. Les deux voies font désormais pareil (2 313 et 2 315).
5. **Aix fixe encore 60 époques de moins que le hors ligne** (1 897 contre 1 957, 234 de moins avant) : ce sont les reprises après repli sur la base proche, le caster ne réessayant la station virtuelle qu'une fois par minute.

## Reprise après une coupure de la machine

Les répétitions longues reprennent seules après une coupure (mise à jour de Docker, Windows, courant) : point de reprise toutes les 5 s, relance automatique, état retrouvé en rejouant la fenêtre 20 fois plus vite, coupure notée à part (`reprises.csv`, `rejoue.csv`, tableau « Coupures de la machine » du bilan). Mode d'emploi : `bench/vrs/repetition/README.md`.

Essai du 14 novembre : Docker tué au milieu d'un passage de 30 min à Sète, relancé 2 min plus tard.

- Tout revient seul ; 4 min perdues en tout.
- **Le service est identique** au passage sans coupure, à 30 s : 59 lignes sur 59. C'est le critère retenu.
- **Limite connue de l'outil de banc** : le rover simulé sort du rattrapage dans un autre état (16 époques fixées au lieu de 20) et repart de zéro une fois. Le service n'y est pour rien. Après une coupure, le rover se juge sur la partie qui suit la reprise.
- À 1 Hz, deux passages sans coupure diffèrent déjà entre eux (selon le moment où le caster réessaie la station virtuelle) : « identique » n'y est pas un critère.

## Limites

- Le 1 Hz n'est essayé que sur 2 h et trois cibles.
- Le temps est celui du PC. Rien ne dit comment se comportent un vrai réseau mobile, de vraies bases qui décrochent, ou un vrai récepteur de rover.
- Le rover est simulé par le même moteur que le banc hors ligne.
- Ce service en direct est un outil d'essai. Il ne remplace ni vbsd ni `gnss-vrs ecoute`.
- Un seul jour, trois cibles.
