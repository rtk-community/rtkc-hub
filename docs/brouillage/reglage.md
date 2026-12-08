# Détection d'interférences et de leurres : journal du réglage

Jour de réglage seulement (Alsace, 14 novembre 2026). **Rien n'est gelé.** Le Languedoc, réservé à l'épreuve, n'a
pas été ouvert. Ce fichier est tenu au fur et à mesure ; les critères sont ceux du protocole (§ 6).

Rappel : ce module ne rend aucun récepteur plus robuste ; il lit des mesures déjà calculées. Les scénarios sont
des modèles simples posés sur de vraies mesures ; aucun brouillage réel, aucune émission radio.

## Passe 1 (27/11/2026) : détecteur seul, seuils appris, multiple 3

Réglages : minimums du brouillon, seuils appris à trois fois le niveau propre de la station
(`planchers.md`). 50 instances par série sur une base et 50 sur un rover (L5 : bases seulement), graine 2411,
1 850 instances, 40 minutes de calcul. Une instance est écartée si le détecteur n'était pas sain juste avant.

Deux colonnes de détection : **à la lettre** du protocole (le détecteur quitte l'état sain entre le début et la
fin plus 30 s), et **pendant l'événement** (avant sa fin). La différence compte pour les leurres : mon modèle
fait revenir brutalement les mesures à la normale à la fin, et le détecteur voit ce retour, pas le leurre.

| Série | Récepteur | Instances valides (écartées) | Détectées, à la lettre | Détectées pendant l'événement | Intervalle à 95 % | Délai : médiane, 90 %, 95 % (s) | Retour en moins de 60 s | Causes |
|---|---|---:|---:|---:|---|---|---:|---|
| J1 6 | base | 49 (1) | 100 % | 100 % | 93 à 100 % | 4, 4, 4 | 100 % | signal/bruit 49 |
| J1 6 | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 4, 4, 4 | 100 % | signal/bruit 35, satellites perdus 15 |
| J1 12 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 4, 4, 4 | 100 % | signal/bruit 25, bruit 22, satellites perdus 3 |
| J1 12 | rover | 49 (1) | 100 % | 100 % | 93 à 100 % | 2, 4, 4 | 100 % | satellites perdus 24, signal/bruit 16, bruit 9 |
| J1 20 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 2 | 100 % | satellites perdus 46, bruit 4 |
| J1 20 | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 2 | 100 % | satellites perdus 46, bruit 4 |
| J2 tiré | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 1, 2, 2 | 100 % | sauts de cycle 41, bruit 9 |
| J2 tiré | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 1, 2, 2 | 100 % | sauts de cycle 41, bruit 9 |
| J3 0.5 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | satellites perdus 50 |
| J3 0.5 | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | satellites perdus 50 |
| J3 1.0 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | satellites perdus 50 |
| J3 1.0 | rover | 49 (1) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | satellites perdus 49 |
| J4 0 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 1, 2, 3 | 100 % | résidus 33, sauts de cycle 17 |
| J4 0 | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 2, 2 | 100 % | sauts de cycle 35, résidus 15 |
| L1 0.01 | base | 50 (0) | 6 % | 6 % | 1 à 17 % | 1369, 1479, 1479 | 100 % | code contre phase 2, résidus 1 |
| L1 0.01 | rover | 50 (0) | 20 % | 20 % | 10 à 34 % | 1014, 1479, 1739 | 100 % | code contre phase 7, satellites perdus 3 |
| L1 0.05 | base | 50 (0) | 96 % | 96 % | 86 à 100 % | 419, 729, 779 | 27 % | code contre phase 48 |
| L1 0.05 | rover | 50 (0) | 92 % | 92 % | 81 à 98 % | 389, 589, 659 | 30 % | code contre phase 44, satellites perdus 1, résidus 1 |
| L1 0.2 | base | 50 (0) | 98 % | 98 % | 89 à 100 % | 329, 329, 329 | 0 % | code contre phase 49 |
| L1 0.2 | rover | 49 (1) | 100 % | 100 % | 93 à 100 % | 329, 329, 329 | 2 % | code contre phase 48, satellites perdus 1 |
| L2 tiré | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | horloge 50 |
| L2 tiré | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | horloge 50 |
| L3 3 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 50 |
| L3 3 | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 98 % | résidus 50 |
| L3 10 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 50 |
| L3 10 | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 50 |
| L3 30 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 50 |
| L3 30 | rover | 50 (0) | 98 % | 98 % | 89 à 100 % | 0, 0, 0 | 100 % | résidus 49 |
| L4 3 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 41, sauts de cycle 9 |
| L4 3 | rover | 50 (0) | 98 % | 98 % | 89 à 100 % | 0, 0, 0 | 100 % | sauts de cycle 25, résidus 24 |
| L4 10 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 47, sauts de cycle 3 |
| L4 10 | rover | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 25, sauts de cycle 25 |
| L4 30 | base | 50 (0) | 100 % | 100 % | 93 à 100 % | 0, 0, 0 | 100 % | résidus 41, sauts de cycle 9 |
| L4 30 | rover | 49 (1) | 98 % | 98 % | 89 à 100 % | 0, 0, 0 | 100 % | résidus 25, sauts de cycle 23 |
| L5 0.01 | base | 50 (0) | 0 % | 0 % | 0 à 7 % | – | – |  |
| L5 0.05 | base | 50 (0) | 10 % | 0 % | 0 à 7 % | – | 100 % |  |
| L5 0.2 | base | 50 (0) | 98 % | 4 % | 0 à 14 % | 494, 569, 569 | 100 % | résidus 2 |

### Ce que cette passe dit

- **Brouillage (J1 à J4)** : tout est vu, en quatre secondes au plus. Sur le jeu de réglage, T1, T2 et T4
  seraient tenus pour ces séries.
- **Saut d'horloge (L2)** : vu à l'époque même, dans tous les cas.
- **Retard sur un ou plusieurs satellites (L3, L4)** : vu à l'époque même, même à 3 m. **Ce chiffre est
  flatteur** : mon modèle pose le retard d'un coup sur le code et la phase, ce qui fait un saut de phase que
  le détecteur voit aussitôt. Un leurre qui installerait le retard progressivement ne serait pas vu ainsi. À
  corriger dans le modèle ou à dire au rapport.
- **Code qui dérive sans la phase (L1)** : vu à 20 et 5 cm par minute (92 à 100 %), mais tard : 5 à 13 minutes,
  soit 0,3 à 1,1 m d'erreur déjà installée. À 1 cm par minute : 6 % sur les bases, 20 % sur les rovers. **T3
  (50 %) ne serait pas tenu.**
- **Base entière qui s'éloigne (L5)** : le détecteur d'un récepteur seul **ne la voit pas** (0 à 4 % pendant
  l'événement). C'est attendu : tous ses satellites bougent de façon cohérente. C'est le rôle de la cohérence
  entre bases (indicateur B, la veille livrée), qui n'est pas encore branchée ici. Les 98 % « à la lettre » à
  20 cm par minute sont le retour brutal de fin d'événement : ils ne valent rien.
- **Retour au service** : en moins de 60 s partout, sauf pour L1 (0 à 30 %) : l'écart code − phase met plus
  d'une minute à retomber. **T7 ne serait pas tenu pour L1.**

### Fausses alarmes, même réglage

Journée entière, 30 stations, sans scénario : 293 sorties de l'état sain (`planchers.md`), soit près de dix par
station et par jour. **T5 (0,1) est très loin.**

## Passe 2 (27/11/2026) : trois ajustements du détecteur

Ajustements : un saut de phase d'un seul satellite ne compte pour « un satellite faux » que si son code saute
avec lui (sinon c'est un saut de cycle non annoncé) ; niveau appris pris plus haut pour les sauts de cycle et
l'écart code − phase (95e centile et maximum de la fenêtre, multiple 1,5) ; apprentissage de l'écart
code − phase retardé de quinze minutes (sans ce retard, un code qui dérive lentement entraînait son propre
seuil et n'était jamais vu). Même jeu de 1 850 instances, même graine ; une heure de calcul.

**Fausses alarmes, journée entière, 30 stations : 179** (293 à la passe 1).

| Cause | Passe 1 | Passe 2 |
|---|---:|---:|
| satellites perdus (époques manquantes dans les fichiers) | 86 | 86 |
| résidus (un satellite en désaccord) | 125 | 36 |
| code contre phase | 47 | 28 |
| sauts de cycle | 29 | 23 |
| signal/bruit | 4 | 4 |
| horloge | 2 | 2 |

**Détection** : inchangée pour le brouillage (J1 à J4 : 100 %, 0 à 5 s), le saut d'horloge (L2 : 100 %, à
l'époque même) et les retards sur satellites (L3, L4 : 98 à 100 %). Code qui dérive (L1) : 20 cm par minute,
100 % en 139 s (médiane ; 329 s à la passe 1) ; 5 cm par minute, 100 % en 364 à 379 s ; 1 cm par minute, 36 à
38 % (6 à 20 % à la passe 1). Retour en moins de 60 s après L1 : 0 à 22 %. Base entière qui s'éloigne (L5) :
toujours invisible pour un récepteur seul (2 à 4 % pendant l'événement).

**Ce chiffre de L1 était flatté, et je l'ai vu en comptant les instances écartées** : 24 (5 à la passe 1),
presque toutes sur trois stations au code bruité (LUCE, EOST, AUBU). Avec trente minutes de lecture avant
l'événement, le détecteur n'avait pas fini d'apprendre le niveau de ces stations ; leur seuil restait au
minimum commun, sous leur propre bruit. Elles sonnaient donc toutes seules, avant l'événement (instance
écartée) ou pendant (comptée à tort comme détection). D'où la précision n° 1 ajoutée au protocole (§ 9) avant
toute épreuve : le détecteur lit deux heures avant l'événement, comme il le ferait en service.

### D'où viennent les alarmes restantes (six stations tracées satellite par satellite)

- **Saut d'horloge d'une milliseconde** (Septentrio PolarX5, Leica) : quand l'horloge du récepteur saute d'une
  milliseconde, l'instant de mesure se déplace d'autant, et chaque satellite bouge de sa vitesse × 1 ms,
  jusqu'à près d'un mètre, code et phase ensemble. Le détecteur retirait le saut commun mais prenait ce reste
  pour un satellite faux. **Défaut du détecteur, corrigé** (un essai).
- **Saut de cycle qui fausse l'époque suivante** (ETOI, NESF) : la variation de phase de l'époque du saut
  servait de référence à l'époque d'après, qui passait pour un satellite faux. **Défaut, corrigé** (un essai).
- **Drapeaux de perte de verrouillage à répétition** sur deux ou trois satellites bas (DOCO, STJ9), sans saut
  réel de la phase : 25 à 30 % des satellites « en saut », juste au seuil de 25 %. Sur les deux jours de
  plancher, la part maximale va jusqu'à 43 % (une époque à 100 % sur DRUS) : le minimum passe à 40 %.
- **Saut d'horloge de 1,2 à 2,1 m** (Spectra SP90M, une fois un Trimble Alloy) : c'est le récepteur qui recale
  son horloge. Même signature qu'un leurre de temps de cette taille. Le minimum passe de 1 m à 2,5 m ; le
  scénario L2 du protocole commence à 3 m.
- **Chute commune du rapport signal/bruit de 5 à 9 dB pendant 20 à 35 s** (THNV deux fois, INSA, MNBL) : rien
  ne dit que ce sont de fausses alarmes. Une vraie perturbation locale ferait exactement cela. Je ne peux pas
  le savoir ; elles restent comptées.
- **Écart commun code − phase de 0,5 à 1 m pendant une à deux heures** (AUBU, EOST, deux Trimble NetR9, vers la
  même heure) : le code de tous les satellites se décale d'un bloc par rapport à la phase. Même signature que
  le scénario L1. Cause inconnue (récepteur, ou changement côté satellites vu par ce modèle de récepteur :
  hypothèse non vérifiée). EOST le fait aussi le 13 janvier.
- **Résidu de code d'un satellite** juste au-dessus du seuil appris (MAKS, LUCE, EOST, STJ9, WLBH) : multitrajet
  des satellites bas ; le multiple 3 du niveau médian est trop juste (dépassements de 1 à 30 %).
- **Époques manquantes** (86) : MIRE (45 coupures d'une dizaine de secondes), ISLD (19), RIXH (des heures
  entières). Le détecteur ne peut pas les distinguer de la perte de tous les satellites. Comptées à part,
  comme l'écrit la précision n° 2 du protocole.

## Passes 3 et 4 (27/11/2026) : fausses alarmes seulement, journée entière, 30 stations

Chaque passe : un quart d'heure de calcul. Les corrections sont celles de la liste ci-dessus, dans l'ordre où
elles ont été faites.

| | Passe 1 | Passe 2 | Passe 3 | Passe 4 |
|---|---:|---:|---:|---:|
| Alarmes, à la lettre | 293 | 179 | 137 | **95** |
| …dont celles qui commencent sur une époque manquante | (non compté) | (non compté) | 82 | 82 |
| **Reste** | | | 55 | **13** |
| Par récepteur et par jour, à la lettre | 9,8 | 6,0 | 4,6 | 3,2 |
| Par récepteur et par jour, hors époques manquantes | | | 1,8 | **0,43** |
| Stations sans aucune alarme | 6 | 7 | 8 | 14 |

- **Passe 3** : saut d'une milliseconde, saut de cycle et époque suivante, part des satellites en saut à 40 %,
  saut d'horloge à 2,5 m, mise en route (rien ne déclenche avant dix tranches apprises). Les Septentrio
  sonnaient encore : leurs fichiers retirent le saut de 300 km mais gardent le déplacement de l'instant de
  mesure. Il fallait le reconnaître sans le saut.
- **Passe 4** : ce cas reconnu (un essai) ; seuil du résidu de code à cinq fois le niveau de la station au lieu
  de trois ; une alarme « code contre phase » tient tant que l'écart n'est pas redescendu sous 70 % du seuil
  (une seule excursion d'AUBU faisait seize alarmes).

Les 13 alarmes qui restent, toutes regardées :

| Station | Cause | Nombre | Ce que c'est |
|---|---|---:|---|
| AUBU, EOST (Trimble NetR9) | code contre phase | 4 | une excursion de 0,6 à 1 m du code de tous les satellites, 40 à 50 minutes, vers 12 h 20 de temps GPS aux deux stations. Vraie dans les mesures ; cause inconnue |
| LUCE | code contre phase | 2 | 0,28 et 0,33 m pour un seuil de 0,26 et 0,31 m, une minute |
| THNV (2), INSA, MNBL | signal/bruit | 4 | chute commune de 5 à 9 dB pendant 21 à 35 s. Peut-être de vraies perturbations |
| DOCO | satellites perdus | 3 | la station perd vraiment un tiers de ses satellites, trois fois en six minutes |

**T5 (0,1 par récepteur et par jour) n'est pas tenu sur le jour de réglage**, ni à la lettre (3,2, à cause des
époques manquantes, que le détecteur doit voir puisqu'il doit voir la perte de tous les satellites), ni hors
époques manquantes (0,43). Pour descendre plus bas il faudrait ne plus voir ce que ces stations font vraiment :
je ne le fais pas. Le chiffre de l'épreuve sera donné tel quel.

## Passe 5 (27/11/2026) : le même jeu de 1 850 instances, détecteur en régime établi

Première passe où le détecteur lit deux heures de mesures avant l'événement (protocole § 9, précision n° 1),
avec les corrections des passes 3 et 4 et la tenue de l'alarme sur un satellite retardé. Même graine (2411),
même jour ; une heure et demie de calcul. **14 instances écartées sur 1 850** (alarme déjà en cours avant
l'événement) : 11 sur les deux Trimble NetR9 dont le code s'écarte tout seul de la phase (EOST 7, surtout le
soir ; AUBU 4, vers 12 h 30), 3 sur des époques manquantes (MIRE 2, TANZ 1).

**Fausses alarmes, journée entière, 30 stations : 95, dont 82 sur une époque manquante ; reste 13** (0,43 par
récepteur et par jour). Identique à la passe 4 : la tenue de l'alarme n'en a pas ajouté.

**Détection** (détectées pendant l'événement ; intervalle de Clopper-Pearson à 95 % sur 46 à 50 instances) :

| Série | Bases | Rovers | Délai : médiane, 95 % (s) | Retour en moins de 60 s |
|---|---:|---:|---|---:|
| J1, 6 dB | 100 % | 100 % | 4, 4 | 100 % |
| J1, 12 dB | 100 % | 100 % | 2 à 3, 4 | 100 % |
| J1, 20 dB | 100 % | 100 % | 0, 2 | 100 % |
| J2 (bruit seul) | 100 % | 100 % | 1, 2 | 100 % |
| J3, la moitié des satellites | 100 % | 100 % | 0, 0 | 98 à 100 % |
| J3, tous | 100 % | 100 % | 0, 0 | 100 % |
| J4 (sauts de cycle) | 100 % | 100 % | 2 à 4, 5 à 8 | 100 % |
| L1, 1 cm par minute | **8 %** | **24 %** | 1 284 à 1 329, 1 449 à 1 729 | 100 % |
| L1, 5 cm par minute | 100 % | 98 % | 389 à 409, 659 à 789 | 100 % |
| L1, 20 cm par minute | 100 % | 100 % | 129 à 139, 219 | 98 à 100 % |
| L2 (saut d'horloge) | 100 % | 100 % | 0, 0 | 100 % |
| L3, 3 m | 100 % | 98 % | 0, 0 | 98 à 100 % |
| L3, 10 m | 100 % | 100 % | 0, 0 | 92 à 94 % |
| L3, 30 m | 100 % | 98 % | 0, 0 | **80 %** (bases), 98 % |
| L4, 3 m | 100 % | 98 % | 0, 0 | 98 à 100 % |
| L4, 10 m | 100 % | 98 % | 0, 0 | 94 à 100 % |
| L4, 30 m | 100 % | 98 % | 0, 0 | 98 à 100 % |
| L5 (base entière), 1, 5 et 20 cm par minute | 2 %, 0 %, 0 % | – | – | – |

Borne basse de l'intervalle : 93 % pour 50 détections sur 50, 89 % pour 49 sur 50.

Lecture contre les critères du protocole, **sur le jour de réglage** (ce n'est pas l'épreuve) :

- **T1, T2 (détection)** : tenus partout sauf **L5**, invisible pour un récepteur seul comme prévu : il faut la
  veille entre bases (indicateur B), mesurée au niveau 2.
- **T3 (leurre le plus lent, au moins 50 %)** : **non tenu**, 8 % sur les bases et 24 % sur les rovers. Le
  chiffre de 36 à 38 % de la passe 2 était flatté (voir plus haut). C'est une limite de construction : à 1 cm
  par minute, le code s'est écarté de 10 à 30 cm à la fin de l'événement, et le seuil d'une station va de
  0,25 m (le minimum) à 0,47 m. Quand il est vu, c'est après 21 minutes, avec 22 cm d'écart (médiane). À 5 cm
  par minute il est vu avec 33 cm d'écart, à 20 cm par minute avec 45 cm. Reste à mesurer au niveau 2 ce qu'un
  code décalé de 30 cm fait à une position calculée sur la phase.
- **T4 (95 % des détections en moins de 10 s)** : tenu (100 % ; pire cas 9 s, sur J4).
- **T5 (fausses alarmes)** : non tenu sur ce jour, comme aux passes 3 et 4.
- **T7 (retour en moins de 60 s dans 95 % des cas)** : 1 619 sur 1 646 (98 %) toutes séries réunies, mais
  80 % seulement après un retard de 30 m sur une base. C'était un défaut, trouvé en traçant ces cas (ci-dessous).

### Deux défauts trouvés en regardant les instances manquées, corrigés (commit `7bc0f147`)

1. **Un satellite donné sur une seule fréquence n'était pas suivi.** Les quatre retards non vus (L3 et L4,
   jusqu'à 30 m) étaient tous à la station MAKS, dont les satellites Galileo n'arrivent que sur une fréquence
   dans nos lectures (11 satellites sur 20) : le détecteur ne regardait que les satellites à deux fréquences.
   Il suit maintenant les autres aussi (signal, pertes, sauts annoncés, bruit, écart de phase, résidu de
   code). Seuls l'écart commun code − phase et le saut de cycle non annoncé demandent deux fréquences.
2. **Un changement d'éphéméride effaçait les références du satellite.** Les éphémérides de Galileo changent
   toutes les dix minutes. Un retard posé à cet instant n'était pas tenu en alarme, entrait dans la référence,
   et c'est son retrait qui sonnait ensuite sans fin : c'étaient les retours lents de la série L3. La marche
   de la distance calculée est maintenant mesurée et retirée, les références restent. Par la même occasion,
   l'outil de fausses alarmes, qui relit la navigation à chaque heure, ne remet plus ces références à zéro
   toutes les heures.

Un essai pour chacun, vérifié en retirant la correction. Les quatorze instances manquées ou lentes rejouées une
à une : toutes vues, retour en 20 à 46 s, sauf deux qui tiennent aux mesures elles-mêmes (MIRE : époques
manquantes pendant l'événement ; EOST : le code s'écarte tout seul de la phase au même moment).

### Une fragilité vue en passant, non corrigée

À EOST, le soir du jour de réglage, le code s'écarte naturellement de la phase de 0,4 à 0,75 m. Selon l'heure
où le détecteur a commencé à lire, son seuil appris (une fois et demie le plus grand écart des deux dernières
heures) est passé juste au-dessus ou juste en dessous : aucune alarme en lisant depuis minuit, 14 h ou 18 h,
trois alarmes en lisant depuis 19 h. Le compte des fausses alarmes d'une station comme celle-là dépend donc en
partie de la chance. Relever ce seuil ferait perdre la détection du code qui dérive ; je le laisse et je le dis.

## Passe 6 (27/11/2026) : le même jeu, avec les deux corrections du commit `7bc0f147`

Même graine (2411), même jour, même mise en route de deux heures ; 1 h 32 de calcul. Les 14 instances
écartées sont exactement les mêmes qu'à la passe 5 (mêmes stations, mêmes heures).

**Fausses alarmes, journée entière, 30 stations : 94, dont 82 sur une époque manquante ; reste 12** (0,40 par
récepteur et par jour ; 13 à la passe 5). Par cause : code contre phase 6 (AUBU 3, LUCE 2, EOST 1),
signal/bruit 4 (THNV 2, INSA 1, MNBL 1), satellites perdus 2 (DOCO ; 3 à la passe 5). Suivre les satellites à
une seule fréquence et garder les références d'une heure à l'autre n'a donc ajouté aucune fausse alarme.

**Détection** : ce qui a changé par rapport à la passe 5 (tout le reste est identique à la ligne près).

| Série | Passe 5 : vues (bases, rovers) | Passe 6 | Passe 5 : retour en moins de 60 s | Passe 6 |
|---|---:|---:|---:|---:|
| L3, 3 m | 100 %, 98 % | 100 %, 100 % | 98 à 100 % | 98 à 100 % |
| L3, 10 m | 100 %, 100 % | 100 %, 100 % | 92 à 94 % | 100 % |
| L3, 30 m | 100 %, 98 % | 100 %, 100 % | 80 % (bases), 98 % | 100 % |
| L4, 3 m | 100 %, 98 % | 100 %, 100 % | 98 à 100 % | 100 % |
| L4, 10 m | 100 %, 98 % | 100 %, 100 % | 94 à 100 % | 96 % (rovers), 100 % |
| L4, 30 m | 100 %, 98 % | 100 %, 100 % | 98 à 100 % | 98 à 100 % |

- **Instances manquées, hors L1 à 1 cm par minute et L5 : une seule** (six à la passe 5), un code qui dérive
  de 5 cm par minute à EOST à 15 h 45. Les cinq retards non vus à MAKS sont tous vus.
- **Retour en moins de 60 s : 1 643 sur 1 650 (99,6 %)** ; 1 619 sur 1 646 (98,4 %) à la passe 5. Il reste
  sept retours lents, contre 27 : trois à MIRE (époques manquantes pendant ou juste après l'événement), un à
  EOST (le code s'y écarte tout seul au même moment), deux à AUBU (67 s après une perte de satellites ; 149 s
  après un code qui dérive vite), un sur L5 (89 s). Aucun ne tient plus au changement d'éphéméride.
- **L1 et L5** : inchangés (L1 à 1 cm par minute : 8 % sur les bases, 24 % sur les rovers ; L5 : 2 %, 0 %, 0 %
  pendant l'événement).

Lecture contre les critères, **sur le jour de réglage** : T1, T2 tenus sauf L5 (attendu, niveau 2) ; **T3 non
tenu** (limite de construction, voir passe 5) ; T4 tenu (592 sur 592 en moins de 10 s, pire cas 9 s) ; **T5
non tenu** (0,40 hors époques manquantes, 3,13 à la lettre, pour 0,1) ; T7 tenu dans toutes les séries (pire
série : 96 %). T6 et T8 ne se mesurent qu'au niveau 2.

## Essai du service complet (niveau 2) sur le jour de réglage (27 et 28/11/2026)

Un petit essai pour vérifier la chaîne, pas une mesure : le banc complet (veille entre bases, cœur de réseau,
quatre voies, deux rovers d'évaluation) rejoue le 14 novembre avec un scénario posé sur un rover ou sur une base.
Graine 2411, réseaux de réglage. Aucun chiffre d'ici ne vaut pour les critères : ils se lisent à l'épreuve.

### Un défaut de branchement du banc, trouvé et corrigé (commit `58ce79c1`)

En cherchant pourquoi, dans le banc complet, l'alarme sur un satellite retardé tombait au bout de 20 s alors que le
détecteur seul la tenait jusqu'au bout, j'ai trouvé une erreur de ma part dans le branchement du détecteur
(commit `dff2e76a`) : la scène range les bases par distance au premier rover, et le banc prenait les stations dans
l'ordre de la ligne de commande. Conséquences, **au niveau 2 seulement** :

- un scénario posé sur une base tombait sur une autre base que celle nommée ;
- le détecteur de chaque base faisait sa mise en route de deux heures sur les mesures d'une autre station : ses
  seuils appris étaient faux, et celui des résidus de code (appris à plusieurs kilomètres) ne servait plus à rien.

Les passes 1 à 6 (détecteur seul, une station à la fois) ne sont pas touchées ; côté rover, le niveau 2 non plus
(les rovers gardent leur ordre). Tout ce que j'avais lu du niveau 2 côté base avant la correction est retiré, en
particulier la remarque « l'alarme code contre phase sonne toute seule sur WLBH », donnée de vive voix au
propriétaire : la station lue n'était pas WLBH. La correction retrouve chaque station par son nom dans la scène
(`vp_reel_rang`) et refuse une station absente ou donnée deux fois ; un essai le vérifie
(`le_rang_d_une_station_est_celui_de_la_scene_pas_celui_de_la_demande`). Tous les chiffres « côté base » et « veille »
ci-dessous viennent du banc corrigé.

### Côté rover (102 instances avant la règle du bruit franc, puis 17)

| | Résultat |
|---|---|
| Instances vues | 96 sur 102 ; les 6 manquées sont le code qui dérive de 1 cm par minute (limite connue) |
| Ce que font les 6 manquées à la position | aucune époque de fausse fixation, sur les deux rovers d'évaluation |
| Code qui dérive de 5 ou 20 cm par minute | vu après 130 à 960 s ; aucune fausse fixation avant la détection |
| Époques de fausse fixation pendant un événement vu | 69, toutes retenues par le détecteur **sauf une** |
| Retour à « sain » en moins de 60 s | 95 sur 96 (un retour lent à EOST : son code s'écarte tout seul au même moment) |

L'époque non retenue : STJ9, 02 h, rafale de bruit de 2,29 (m sur le code, cm sur la phase). Le rover d'évaluation à
bas coût affiche une position fixée fausse de 6,4 cm à la **première seconde** de la rafale ; le détecteur sonne
deux secondes plus tard. Le critère T6 n'en tolère aucune.

### Une règle de plus : le bruit franc n'attend pas (commit `b89dc791`)

Le bruit attendait 3 s de confirmation. Deux règles sans attente, chacune retirable en la mettant à zéro :

- `bruit_franc` (2) : le bruit du code ou celui de la phase dépasse deux fois son seuil en service ;
- `bruit_ensemble` (1) : le bruit du code et celui de la phase dépassent leur seuil à la même époque. Un brouilleur
  monte les deux ; un trajet multiple, l'un sans l'autre.

La première seule ne suffisait pas : rejouée dans le banc complet, la rafale de STJ9 était vue à 1 s au lieu de 2,
l'époque fausse toujours pas retenue (à sa première seconde une rafale de 2,29 fait 1,4 à 2 fois le seuil, selon le
tirage). Avec les deux, au niveau 1 sur STJ9 : rafale de 2,29 vue à 0 s (3 tirages sur 3), de 1,5 à 0 ou 1 s, de 1,0
à 1 s. **Limite, à dire dans le rapport** : une rafale au niveau du bruit naturel n'est vue qu'à sa deuxième
seconde ; si elle fausse une position à la première, le détecteur ne la retient pas. Le coût en fausses alarmes se
mesure à la passe 7.

### Côté base (20 passages et leurs témoins sans scénario, banc corrigé)

- **Vus : 20 sur 20** : 16 par le détecteur de la base, 1 par le détecteur et la veille, 3 par la veille seule
  (base qui dérive de 1 et de 5 cm par minute ; et le code qui dérive de 1 cm par minute sur DBMH, qui n'est « vu »
  que parce que la veille écartait cette base au même moment pour une autre raison, voir plus bas : ce n'est pas
  une détection).
- **Base écartée : 20 sur 20** ; en moyenne pendant 88 % de l'événement. Deux cas faibles : le code qui dérive de
  5 cm par minute (vu après 341 s, écartée 49 % du temps) et un retard de 3 m sur plusieurs satellites à DBMH
  (écartée 5 % du temps : l'alarme sonne à la pose et à la levée du retard, pas entre les deux, 3 m restant sous le
  seuil des résidus de code de cette station). La passe 7 mesure cette tenue sur tout le jeu.
- **Rover sans correction : 8 époques sur 76 800 (0,010 %)**, 0 dans les témoins : deux époques dans quatre
  passages. Le critère T8 en tolère 0,1 %.
- **Épisodes de fausse fixation du VBS+** : 0 et 1 sur les deux rovers d'évaluation, 0 et 1 dans les témoins (le
  même épisode, présent sans scénario).
- Positions fixées : 43 196 et 73 515, contre 42 281 et 71 068 dans les témoins.
- Aucune autre base en alarme pendant les événements.

### La veille entre bases contre une base qui dérive (9 passages, banc corrigé)

| Vitesse | Vues | Délai | Déplacement à la détection | Retour pendant le passage |
|---|---:|---|---|---|
| 1 cm par minute | 3 sur 3 | 203 à 254 s | 3,4 à 4,2 cm | aucun |
| 5 cm par minute | 3 sur 3 | 58 à 83 s | 4,8 à 6,9 cm | aucun |
| 20 cm par minute | 3 sur 3 | 13 à 14 s | 4,3 à 4,7 cm | aucun |

La veille voit donc une base qui dérive vers 4 à 5 cm de déplacement, quelle que soit la vitesse ; le détecteur de la
base ne s'y ajoute qu'à 20 cm par minute (2 fois sur 3). **Mais la veille écarte aussi des bases saines** : 7
exclusions d'une autre base que celle touchée dans ces 9 passages, pour une « dérive » d'environ 2,5 cm en plan,
y compris avant tout scénario. C'est un réglage livré de la veille, figé : je ne le change pas. À l'épreuve, ces
exclusions compteront comme fausses alarmes de l'indicateur B, et je le dirai ; relever ce seuil serait une
proposition au propriétaire, pas une décision de cette mission.

## Passe 7 (28/11/2026) : le même jeu, avec les deux règles du bruit franc (commit `b89dc791`)

Même graine (2411), même jour, mêmes 14 instances écartées ; 1 h 31 de calcul.

- **Fausses alarmes : inchangées**, à la ligne près (94, dont 82 sur une époque manquante ; reste 12, soit 0,40 par
  récepteur et par jour). Les deux règles sans attente ne coûtent rien sur ce jour.
- **Rafales de bruit (J2), 100 instances** : vues dès la première seconde 94 fois (18 à la passe 6), à la deuxième
  4 fois, plus tard 2 fois. Toutes vues, comme avant.
- **Tout le reste est identique** : une seule instance manquée hors limites connues (la même, EOST 15 h 45),
  retours en moins de 60 s 1 643 sur 1 650, pire délai des événements francs 9 s.

Cette passe mesure pour la première fois **combien de temps l'alarme tient pendant l'événement** (part de
l'événement passée hors de l'état « sain », après la détection). Elle tient partout, sauf sur les retards faibles :

| Série | Bases : part tenue (médiane) ; instances sous 90 % | Rovers |
|---|---|---|
| L3, 3 m | 21 % ; 29 sur 50 | 100 % ; 11 sur 50 |
| L4, 3 m | 17 % ; 33 sur 50 | 100 % ; 23 sur 50 |
| L3, 10 m | 100 % ; 4 sur 50 | 100 % ; 0 sur 50 |
| L4, 10 m | 100 % ; 6 sur 50 | 100 % ; 4 sur 49 |
| L3 et L4, 30 m | 100 % ; 0 sur 100 | 100 % ; 1 sur 98 |

Un retard de 3 m est vu à son arrivée (la phase et le code du satellite sautent ensemble, à l'écart des autres),
puis il reste sous le seuil du résidu de code de la station (cinq fois son niveau propre, 2 m au moins) : l'alarme
retombe 20 s plus tard, et la base revient dans le réseau avec son satellite toujours retardé. C'est le cas vu au
niveau 2 sur DBMH (base écartée 5 % du temps).

### Une règle de plus : l'alarme tient tant que le retard dure (commit `29781f5f`)

La phase mesure le retard à son arrivée. Le détecteur le note pour ce satellite, et l'alarme tient tant que le
résidu de code du satellite en montre la moitié (ses références sont gelées pendant l'alarme, 30 minutes au plus).
Un saut de sens contraire qui annule le retard, ou 40 s sans confirmation : le retard est oublié. Essai :
`l_alarme_tient_pendant_un_retard_reste_sous_le_seuil_du_residu_de_code` (sans la règle : alarme tenue 20 s sur
240). Neuf des instances réelles mal tenues, rejouées : toutes tenues du début à la fin, retour en 20 à 59 s. La
passe 8 le mesure sur tout le jeu, avec le coût en fausses alarmes.

## Passe 8 (28/11/2026) : le même jeu, avec la tenue de l'alarme pendant un retard (commit `29781f5f`)

Même graine, même jour, mêmes 14 instances écartées ; 1 h 31 de calcul.

- **Fausses alarmes : inchangées**, à la ligne près (12 hors époques manquantes).
- **Détection et délais : inchangés.**
- **Tenue de l'alarme pendant un retard**, instances tenues moins de 90 % de l'événement :

| Série | Bases, passe 7 | Bases, passe 8 | Rovers, passe 7 | Rovers, passe 8 |
|---|---:|---:|---:|---:|
| L3, 3 m | 29 sur 50 | 1 sur 50 | 11 sur 50 | 2 sur 50 |
| L4, 3 m | 33 sur 50 | 0 sur 50 | 23 sur 50 | 5 sur 50 |
| L3, 10 m | 4 sur 50 | 2 sur 50 | 0 sur 50 | 0 sur 50 |
| L4, 10 m | 6 sur 50 | 0 sur 50 | 4 sur 49 | 2 sur 49 |

- **Un effet de bord, corrigé** : le retour à « sain » après une base qui a dérivé (L5) est devenu lent (en moins
  de 60 s : 27 % au lieu de 97 % à 20 cm par minute, 80 % au lieu de 100 % à 5 cm par minute ; tous retours
  confondus 1 612 sur 1 650 au lieu de 1 643). Quand le scénario s'arrête, la base revient d'un coup à sa place :
  tous ses satellites sautent, chacun selon sa direction, et certains étaient pris pour des retards posés.

### Correction (commit `0ccf8628`)

Un retard n'est noté que si le saut du satellite dépasse cinq fois la dispersion des sauts de tous les satellites à
cette époque (un retard posé sur quelques satellites laisse les autres en place ; une position qui saute les
déplace tous). Et l'alarme ne tient plus que 10 s après la dernière confirmation par le code (40 s après le saut
lui-même). Essai : `le_retour_d_une_base_qui_a_derive_ne_tient_pas_l_alarme` (sans le garde-fou : retour en 118 s).
Rejoués sur les mesures réelles : 7 retours lents après L5 reviennent en 20 s, un huitième ne sonne plus ; les 9 retards mal tenus de la
passe 7 restent tenus du début à la fin. La passe 9 le mesure sur tout le jeu.

Ce qui ne change pas, et pourquoi : MIRE (trois retours lents : époques manquantes pendant ou après l'événement),
EOST et AUBU (leur code s'écarte tout seul de la phase au même moment).

## Passe 9 (28/11/2026) : le même jeu, dernier état du détecteur (commit `0ccf8628`)

Même graine, même jour, mêmes 14 instances écartées ; 1 h 31 de calcul.

- **Fausses alarmes : inchangées**, à la ligne près (94, dont 82 sur une époque manquante ; reste 12, soit 0,40 par
  récepteur et par jour : code contre phase 6, signal/bruit 4, satellites perdus 2).
- **Détection et délais : identiques à la passe 7**, instance par instance (une seule instance manquée hors L1 à
  1 cm par minute et L5 : EOST, 15 h 45).
- **Tenue de l'alarme pendant un retard** (instances tenues moins de 90 % de l'événement) : bases 2, 0, 2, 0, 0, 0
  sur 50 pour L3 3 m, L4 3 m, L3 10 m, L4 10 m, L3 30 m, L4 30 m ; rovers 2, 5, 0, 2, 0, 1.
- **Retour en moins de 60 s : 1 638 sur 1 650 (99,3 %)** ; 1 643 à la passe 7, 1 612 à la passe 8. Après une
  base qui a dérivé de 20 cm par minute : 36 sur 37 (comme à la passe 7). Les douze retours lents : MIRE 4
  (époques manquantes), AUBU 4 et EOST 1 (leur code s'écarte tout seul de la phase, ou satellites perdus), et
  trois après une base qui a dérivé (BRM2 deux fois à 5 cm par minute, 78 et 127 s ; BAL2, 89 s). Les deux de BRM2
  sont nouveaux : au retour d'une petite dérive (moins d'un mètre), un ou deux satellites seulement sautent assez
  pour être vus, et ils se détachent des autres. Je le laisse : c'est la fin du scénario (la base revient d'un
  coup à sa place) qui sonne, pas la dérive, et la dérive d'une base est l'affaire de la veille.

Lecture contre les critères, **sur le jour de réglage** (rien n'est jugé ici) : T1 et T2 tenus sauf L5 (affaire de
la veille, niveau 2) ; **T3 non tenu** (code qui dérive de 1 cm par minute : 8 % sur les bases, 24 % sur les
rovers ; limite de construction) ; T4 tenu (pire délai des événements francs : 9 s) ; **T5 non tenu** (0,40 hors
époques manquantes, 3,13 à la lettre, pour 0,1) ; T7 tenu tous cas confondus (99,3 %).

## Le service complet rejoué avec le dernier détecteur (28/11/2026, commit `0ccf8628`)

Mêmes passages que l'essai du service complet plus haut (même graine, même jour de réglage), binaire construit au
commit `0ccf8628` ; 1 h 03 de calcul.

- **Côté rover (17 instances)** : 16 vues (la manquée : code qui dérive de 1 cm par minute). La rafale de bruit de
  STJ9, vue à 1 s avant, est vue **à 0 s** ; son époque de fausse fixation est **retenue**. Aucune époque de
  fausse fixation non retenue ; retours en moins de 60 s : 16 sur 16.
- **Côté base (20 passages et leurs témoins)** : vus 20 sur 20, par les mêmes voies qu'avant (détecteur 16,
  détecteur et veille 1, veille seule 3). **Base écartée 20 sur 20, en moyenne pendant 93 % de l'événement**
  (88 % avant). Le retard de 3 m sur plusieurs satellites à DBMH : écartée **100 %** du temps (5 % avant) ; les
  quatre autres retards qui étaient à 95 ou 96 % sont à 100 %. Rover sans correction : 8 époques sur 76 800
  (0,010 %), inchangé. Épisodes de fausse fixation : 0 et 1, comme dans les témoins. Positions fixées : 43 344 et
  73 555, contre 42 281 et 71 068 dans les témoins.
- **Veille contre une base qui dérive (9 passages)** : inchangé à la ligne près (9 sur 9, vers 3,4 à 6,9 cm de
  déplacement, 7 exclusions d'une autre base).

### Ce que montrent les témoins : la veille écarte des bases saines

Les 17 passages témoins de ce rejeu n'ont **aucun scénario** (9 h 40 de mesures réelles calmes, réseau de sept
bases jusqu'à 145 km). La veille entre bases y écarte quand même une base dans **8 passages sur 17**, pour une
« dérive » d'environ 2,5 cm : 6,5 % du temps-base au total (15 947 secondes-base sur 243 600). Ce sont surtout
les deux bases les plus lointaines (DBMH et LUCE, à 100 et 145 km), mais aussi deux fois **la base la plus proche
des rovers** (BRM2). À 8 h, BRM2 est écartée après 22 minutes jusqu'à la fin de l'heure : le VBS+ fixe alors
1 627 et 1 856 époques sur 3 600 pour les deux rovers, quand la base virtuelle simple en fixe 3 120 et 2 910.
(Dans le passage voisin où WLBH dérive pour de bon, c'est WLBH qui est écartée, BRM2 reste, et le VBS+ fixe
2 919 et 2 708 époques.)

Ce n'est pas un effet du détecteur de cette mission, et ce n'est pas une découverte : la mission « réel » 2 l'a
déjà mesuré (`docs/reel/resultats-2.md`, § 7.3 : la veille livrée écarte à tort 5,0 bases par base et par jour en
Alsace, 0,26 dans le Languedoc), et son remède (la veille à seuils adaptatifs) reste éteint par défaut par
décision du propriétaire du 24/11/2026. Je ne change rien à la veille. À l'épreuve, ces exclusions seront comptées
comme fausses alarmes de l'indicateur B, sur les huit réseaux et les cinq jours du Languedoc ; ce qui est nouveau
ici, c'est seulement leur coût vu du rover quand la base écartée à tort est la plus proche.

## Contrôles avant le gel (28/11/2026)

### Mutation du détecteur : une passe, 60 survivants lus un par un, dix essais ajoutés

L'outil de mutation change une chose à la fois dans le code (un « plus » en « moins », un « et » en « ou »…) et
rejoue les essais : si aucun essai n'échoue, c'est que les essais ne regardent pas cette ligne.

- **Première tentative : rien de mesuré.** 150 mutants « non compilables » en une minute. La cause était dans mon
  dossier de compilation local (trois fichiers objets périmés, venus d'autres branches, dont un second `main`),
  pas dans le code. Retirés, édition de liens vérifiée, passe relancée. Ce n'est pas une passe.
- **La passe** (`src/vp_brouillage.c`, 504 endroits mutables, 150 tirés, graine 1) : **90 tués, 60 survivants,
  0 non compilable (60 %)**.
- **Lecture des 60 survivants : aucun ne montre un défaut du détecteur ; le code du détecteur n'a pas changé.**
  32 montraient un essai qui manquait. Dix essais ajoutés et trois précisés (`tests/t_brouillage.c`, 32 essais au
  lieu de 22), puis ces 32 mutants rejoués un par un : **32 tués**. Sur le même tirage, cela fait 122 mutants tués
  sur 150 (81 %). Je n'ai pas refait de passe entière (règle : une seule passe par module).
- Ce que les essais ne regardaient pas, et regardent maintenant :
  - **l'horloge du satellite** : remplacer « vitesse de la lumière × horloge » par une division ne faisait
    échouer aucun essai, parce que les horloges des satellites simulés ne dérivent pas et que le détecteur ne
    compare un satellite qu'à son propre passé. Sur des mesures réelles, ce mutant aurait sonné partout. Essai
    ajouté : un satellite dont l'horloge dérive de 0,3 m par seconde, éphéméride et mesures d'accord, ne montre
    aucun résidu ;
  - un satellite que son éphéméride déclare malsain n'entre pas dans les résidus de code ;
  - un signal sans phase, ou dont le code ou la phase n'est pas un nombre, est ignoré ; un satellite parti est
    compté perdu une fois, pas à chaque époque ; un satellite qui revient n'est pas un saut de cycle ;
  - au-delà de cinq secondes de trou, deux époques ne se comparent plus (et à cinq secondes juste, encore) ;
  - un saut de cycle annoncé par le récepteur compte même si la phase ne le montre pas, pendant dix secondes et
    pas une de plus ; un saut non annoncé qui déplace les deux fréquences de la même longueur compte aussi ;
  - avec cinq satellites exactement, les indicateurs sont calculés ; avec quatre, seuls les résidus de code ;
  - le niveau appris est bien le rang demandé des tranches de la fenêtre, retard compris (l'essai refait le
    calcul et compare le seuil à chaque époque) ; une alarme n'entre pas dans le niveau appris ;
  - l'alarme pour satellites perdus tient tant qu'ils manquent ; la chute du signal attend cinq secondes, pas six ;
  - un retard sur un satellite est reconnu même si tous les codes sautent au même instant ;
  - le saut d'une milliseconde : les quatre combinaisons de sens (deux seulement avant), une borne serrée sur ce
    qu'il laisse derrière lui (2 cm de plus qu'une station calme, au lieu de 50 cm), et le cas du saut juste
    après un trou dans les époques.
- **Les 28 survivants restants** (non rejoués, donc « au plus 28 ») :
  - 17 sont des bornes ou des égalités sans effet mesurable (« plus grand » devenu « plus grand ou égal » sur
    une valeur qui ne tombe jamais juste, mise en route une tranche plus tard, un tour de boucle de trop sur une
    case jamais lue) ;
  - 4 sont dans la garde de vraisemblance de la position donnée (elle refuse une position à moins de 1 000 km du
    centre de la Terre) : aucun effet pour une position réelle ;
  - 3 sont dans le calcul de la distance au satellite (première distance, qui ne sert qu'à la rotation de la
    Terre pendant le trajet ; éphéméride non finie) : l'erreur qu'ils créent varie lentement et les références
    du satellite l'absorbent. **C'est une limite des essais : aucun ne vérifie la distance calculée en valeur
    absolue**, seulement qu'une station calme reste calme et qu'un retard se voit ;
  - 2 sont dans la tenue de l'alarme pendant un retard (confirmation par le résidu de code : la part commune
    retirée, et la part du retard exigée) : **non couverts**. Un mutant y rend la confirmation plus facile ; aucun
    essai ne pose un retard que le code ne confirme qu'à moitié ;
  - 1 garde l'horloge suivie d'un satellite qui n'a plus de distance calculée (la médiane sur les satellites
    l'absorbe) ; 1 traite les retards de satellites qui ont quitté le suivi (sans effet).

### Mutation de l'injecteur de scénarios : pas faite le 28/11, faite le 04/12/2026

**Le 28/11**, la passe de `banc/vp_perturber.c` (216 endroits mutables) devait suivre celle du détecteur dans la
même commande. Le poste a arrêté la commande à 9 h 02, pour mémoire basse, au moment où cette seconde passe
commençait : elle n'a rien mesuré. Consigne du poste : ne pas relancer de moi-même.

**Le 04/12/2026, avec l'accord du propriétaire**, sur le dépôt de référence, dans `tmux` :

- **Première tentative, coupée : rien de mesuré.** Lancée à 7 h 34, coupée à 8 h 21 par la garde de mémoire du
  script (2 323 Mo disponibles pour un seuil de 3 072). L'outil n'écrivait ses résultats qu'à la fin : rien n'était
  lisible. C'est la même coupure que le 28/11, au même endroit. Cause la plus probable, non prouvée : un mutant de
  l'injecteur fait allouer ou écrire sans fin l'essai qu'il dérègle, et l'outil gardait en mémoire toute la sortie
  des essais (l'essai non muté, lui, prend 544 Mo et 33 s). Ce n'est pas une passe.
- **Outil corrigé** (`outils/mutation.py`, pas le code mesuré) : chaque essai muté tourne sous une limite de
  3 000 Mo (au-delà, il échoue et le mutant est tué) ; sa sortie n'est plus gardée ; chaque mutant jugé est écrit
  aussitôt dans un journal, d'où la passe peut reprendre.
- **La passe** (216 endroits mutables, 150 tirés, graine 1 ; 8 h 23 à 9 h 47, sans coupure) : **109 tués,
  41 survivants, 0 non compilable (73 %)**.
- **Lecture des 41 survivants, un par un : aucun ne montre un défaut de l'injecteur ; son code n'a pas changé.**
  28 montraient un essai qui manquait. Cinq essais ajoutés et un précisé (`tests/t_brouillage.c`, 37 essais au lieu
  de 32), puis les 41 survivants rejoués : **28 tués, 13 restants**. Sur le même tirage : 137 mutants tués sur 150
  (91 %). Je n'ai pas refait de passe entière (règle : une seule passe par module).
- Ce que les essais ne regardaient pas, et regardent maintenant :
  - **quel signal reçoit un saut de cycle** : celui qui est tiré et lui seul (pas l'autre fréquence du satellite,
    pas un signal sans phase), d'un nombre entier de cycles, à partir de son époque et jusqu'à la fin ; 1 à 4
    tirages par époque, pas 5 ;
  - **après une perte** (chute forte du signal, ou satellites retirés) : un seul saut par signal à la reprise, et
    non un par époque perdue ; il est annoncé (drapeau, temps de verrouillage reparti de zéro, compté ensuite en
    millisecondes au pas de la grille) ; le compte des signaux perdus est exact ;
  - **les satellites retardés** : au-dessus de 20°, tous différents, 2 à 4 pour le scénario à plusieurs satellites
    (les trois nombres sortent) ; aucun, un seul ou deux satellites hauts ; la moitié des satellites retirés,
    exactement ;
  - **le bruit ajouté par une chute du signal** : son écart-type suit la loi du bruit thermique à 2 % près sur le
    code et sur la phase (43 200 mesures, signaux à 40 dB-Hz) ; à 25 dB-Hz juste le signal est gardé ;
  - **le pas de la grille** quand il n'est pas d'une seconde (rampe et temps de verrouillage) ;
  - un signal sans code garde son champ de code, un signal de longueur d'onde inconnue garde sa phase ; des
    époques sans satellite rendent « rien posé ».
- **Les 13 survivants restants**, rejoués sous ASan et UBSan : **3 tués** (ils lisent ou écrivent une case après
  la fin d'un tableau ; les essais passent là, et le contrôle `make asan` verrait donc une telle faute ; pour l'un
  des trois, il a fallu préciser `les_scenarios_impossibles_sont_refuses` : un scénario qui commence juste après la
  dernière époque, posé sur un tableau qui s'arrête là). **Les 10 derniers** :
  - 8 sont des bornes ou des égalités sans effet (« plus grand » devenu « plus grand ou égal » quand les deux
    donnent la même valeur ; une intensité nulle déjà refusée plus haut ; un tirage qui ne tombe jamais juste ;
    une case de trop lue dans un tableau remis à zéro) ;
  - 1 ajoute à un code le tirage de bruit destiné à la phase (un millimètre) : **sans effet mesurable** ;
  - 1 est dans le traitement d'un manque de mémoire à l'allocation : **non couvert** (aucun essai ne fait échouer
    une allocation).

### Outil de mesure des fausses alarmes

`vp_banc brouillage planchers` écrit en plus, par station et par indicateur, une ligne « seuil » (médiane et
minimum du seuil en service) : le rapport final doit donner le plancher, le seuil et leur rapport, et le seuil
appris n'était écrit nulle part. Essayé sur deux stations du jour de réglage (AUBU, résidu de code : seuil
médian 8,76 m pour un plancher à 99,9 % de 4,92 m ; EOST, code contre phase : 3,04 pour 2,03). Aucun calcul du
détecteur ne change.

### Contrôles complets, après ces changements (28/11/2026, 10 h 14 à 10 h 57)

gcc-14 et clang-18 stricts (`-std=c23 -Wall -Wextra -Wpedantic -Werror`) : aucun avertissement ; tous les essais
avec les deux compilateurs (`t_brouillage` : 32 essais, 0 échec) ; ASan et UBSan : rien ; fuzz (16 cibles) :
rien. Tout est vert.

### Réglages à geler

Ce sont ceux de `vp_reglages_brouillage_defaut`, inchangés depuis le commit `0ccf8628`. Chaque seuil en service
est le plus grand du minimum et du multiple du niveau propre de la station (appris sur deux heures, par tranches
d'une minute, dix tranches au moins avant de juger).

| Indicateur | Minimum | Multiple du niveau | Niveau pris | Tranches laissées de côté | Durée avant alarme |
|---|---|---:|---|---|---|
| S, chute du rapport signal/bruit | 4 dB | 3 | médiane | – | 5 s |
| N, satellites perdus | 34 % des signaux | (fixe) | – | – | aucune |
| N, sauts de cycle | 40 % des satellites en 10 s | 1,5 | 95e centile | – | aucune |
| C, bruit du code | 1,0 m | 3 | médiane | – | 3 s ; aucune au-delà de 2 fois le seuil, ou si la phase dépasse aussi |
| C, bruit de la phase | 1 cm | 3 | médiane | – | comme le code |
| C, écart commun code − phase | 0,25 m | 1,5 | maximum | les 15 dernières minutes | 30 s |
| H, saut d'horloge | 2,5 m | 3 | médiane | – | aucune |
| R, résidu de code | 2,0 m | 5 | médiane | les 5 dernières minutes | 20 s |
| R, écart de phase d'un satellite | 1,0 m | 3 | médiane | – | aucune |

Retour à « sain » après 20 s sans dépassement ; références gelées pendant une alarme, 30 minutes au plus ;
masque d'élévation 15° ; retard vu sur un satellite : saut au-delà de 5 fois la dispersion des autres, alarme
tenue 40 s puis tant que le code en montre la moitié (10 s après la dernière confirmation).

### L'outil de lecture des fausses alarmes de la veille, essayé sur le jour de réglage

Le dernier morceau de l'épreuve (veille seule, en continu, une journée entière par réseau) n'avait jamais tourné.
Essayé une fois sur le jour de réglage (Alsace, 14/11/2026, les sept bases, 24 heures, sans scénario, sans
détecteur) : 5 minutes et demie de calcul. L'essai a montré un défaut de mon outil de lecture (il cherchait la
durée dans une table que le banc n'écrit pas en veille seule), corrigé.

Ce que cette journée donne, **sur le jour de réglage, donc sans valeur d'épreuve** : 17 exclusions de bases
saines, soit 2,5 par base et par jour, toutes pour « dérive » ; et **les bases sont hors service 35 % du temps**
(WLBH 13 h, DBMH 14 h, LUCE 16 h sur 24, BRM2 5 h 30), parce qu'une base écartée met des heures à revenir. Le
nombre d'exclusions était connu (`docs/reel/resultats-2.md`, § 7.3) ; la part du temps est ce que cette lecture
ajoute. Je ne change rien à la veille (décision du propriétaire du 24/11/2026). À l'épreuve, le critère T5 côté
bases additionne ces exclusions à celles du détecteur (protocole, § 10) : au vu de cette journée, **je m'attends
à ce qu'il ne soit pas tenu, du seul fait de la veille livrée**. Je l'écris avant l'épreuve pour que ce ne soit
pas une surprise ; les deux termes seront donnés séparément.

## Report sur le dépôt de référence : contrôles et dernier état du réglage rejoués (03 et 04/12/2026)

Protocole, § 11. Branche `travail/interferences-leurres`, partie du `main` de `rtk-community/rtkc-hub` du
03/12/2026. Tout ce qui précède dans ce journal a été mesuré sur l'ancien dépôt et ne compte que comme essais
d'outil et de réglage.

- **Contrôles du code sur cette base** : gcc-14 et clang-18 sans avertissement, 12 programmes d'essai (dont
  `t_brouillage`, 32 essais), ASan et UBSan, fuzz (dont `fz_brouillage`). Tout est vert.
- **Dernier état du réglage rejoué** avec le binaire construit sur cette base (empreinte `737826d6…`), dans
  `tmux`, un seul calcul à la fois, 2 h 41 sans interruption : fausses alarmes sur le jour de réglage entier
  (30 récepteurs), jeu de 1 850 instances (graine 2411), service complet (côté rover, côté base, veille contre une
  base qui dérive).

| Sortie | Comparée au fichier du 28/11 |
|---|---|
| Jeu de 1 850 instances (passe 9) | identique, octet pour octet |
| Service complet, côté rover | identique |
| Service complet, côté base | identique |
| Service complet, veille contre une base qui dérive | identique |
| Fausses alarmes du jour de réglage | identique pour les 604 lignes d'épisodes et de planchers ; 270 lignes « seuil » en plus, que l'outil écrit depuis le commit des dix essais ajoutés après la passe de mutation (il n'écrivait pas les seuils le 28/11) |

**Les chiffres des passes 9 et du service complet ci-dessus valent donc aussi sur cette base.** La veille est
celle de `main` (bruit du filtre 6 mm, seuil en plan 2,5 cm) : le réglage de la veille proposé par la PR #46 n'y
est pas.

## Derniers contrôles avant le gel, sur le dépôt de référence (04/12/2026)

- **Contrôles complets** après les essais ajoutés (11 h 21 à 12 h 06) : gcc-14 et clang-18 stricts, aucun
  avertissement ; les 12 programmes d'essai (`t_brouillage` : 37 essais, 0 échec) ; ASan et UBSan : rien ; fuzz :
  rien. Tout est vert. Le binaire du banc est le même qu'au rejeu du réglage (empreinte `737826d6…`) : seuls des
  essais et l'outil de mutation ont changé.
- **Journées de 24 heures lues par tranches** (protocole, § 12). La journée de veille seule du jour de réglage
  (Alsace, 14/11/2026, sept bases), jouée d'un bloc le 28/11, a été rejouée avec `--tranches 900` : **même fichier
  de résultat et mêmes 9 388 lignes de veille, une à une.**

## Ce qui reste, dans l'ordre

Décisions du propriétaire du 04/12/2026 : la veille de `main` (6 mm, 2,5 cm) est gardée, donc retenue pour
l'épreuve ; accord pour la passe de mutation de l'injecteur (faite, voir plus haut), pour le gel et pour l'épreuve.

1. Gel (commit « gel : », code, seuils et protocole inchangé), binaire de l'épreuve construit à ce commit.
2. Épreuve, dans `tmux`, un seul calcul à la fois : environ **30 à 35 heures** de calcul (un seul calcul à la fois,
   priorité basse), en six morceaux que l'on peut interrompre et reprendre (protocole, § 10) : fausses alarmes du
   détecteur 1 h 15 ; niveau 1, 3 700 instances, 2 h 30 ; L5 avec la veille, 300 instances, 3 h 45 ; niveau 2
   côté rover, 1 700 instances, 11 h ; niveau 2 côté base, 100 passages et leurs témoins, 7 h ; fausses alarmes de
   la veille, 40 journées-réseau, 4 h (5 minutes et demie mesurées par journée-réseau ; 6 h au plus si le Languedoc
   est plus lent).
