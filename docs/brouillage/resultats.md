# Interférences et leurres : résultats de l'épreuve

Protocole : `docs/brouillage/protocole.md` (commité seul avant toute mesure). Journal du réglage :
`docs/brouillage/reglage.md`. Gel : commit `8eb203d7` du 04/12/2026, fiche `docs/brouillage/gel.md`. Journal de
l'épreuve : `docs/brouillage/epreuve-journal.md`. Code : `c_port/vbs-plus` seulement.

**Tout est du calcul sur des mesures réelles enregistrées** (stations publiques du RGP, Languedoc) : aucune
émission radio, aucun récepteur réel, aucun vrai brouilleur. Les scénarios sont des modèles simples posés sur les
mesures (protocole, § 3) ; ils ne valent pas un vrai brouillage ni un leurre sophistiqué.

> **Décisions du propriétaire du 05/12/2026, après lecture de ces résultats.**
> 1. **Leurre lent (T3, T6) : la limite est acceptée pour l'instant.** Pas de chantier maintenant. Elle est écrite
>    au § 8 et dans « Limites connues » du README de `c_port/vbs-plus`.
> 2. **Époque manquante** : une alarme qui commence sur une époque absente du fichier du récepteur est comptée à
>    part, comme « donnée manquante », et non comme alarme d'interférence. T5 est donné avec ce classement **à côté
>    du chiffre brut, qui n'est pas remplacé** (§ 4).
> 3. **Le détecteur n'est pas branché dans le service.** Au plus, plus tard et dans une PR séparée : un mode
>    observation (journal seulement, désactivé par défaut).

## En bref

1. **Le détecteur voit presque tous les événements francs et faibles, vite.** Sur 3 700 instances posées sur cinq
   jours jamais vus : 100 % des chutes de signal, des rafales de bruit, des pertes de satellites, des rafales de
   sauts de cycle, des sauts d'horloge ; 99 à 100 % des retards posés sur un ou plusieurs satellites ; le tout en
   quelques secondes. **T1, T2 et T4 sont tenus.**
2. **Le leurre le plus lent n'est presque pas vu** : un code qui dérive de 1 cm par minute sans la phase est
   détecté dans 20 % des cas (bases) et 23 % (rovers), pour 50 % demandés. **T3 n'est pas tenu.** C'est la limite
   annoncée au gel : un récepteur seul ne peut pas séparer cette dérive de son propre bruit.
3. **Une base qui se déplace lentement n'est pas vue par son détecteur, mais par la veille du réseau** : 99 à 100 %
   des cas, vers 5 cm de déplacement.
4. **Fausses alarmes : tenu pour le détecteur des bases, pas pour celui des rovers, ni pour les bases quand on
   ajoute la veille.** Bases : aucune fausse alarme du détecteur en 37 jours-récepteur. Rovers : 1,56 par récepteur
   et par jour à la lettre ; en comptant à part les « données manquantes » (décision du 05/12), 0,36 alarme
   d'interférence par récepteur et par jour, pour 0,1 visé. La veille du réseau, elle, écarte 0,56 base saine par
   base et par jour. **T5 n'est pas tenu, avec l'un ou l'autre compte.**
5. **Une fausse fixation affichée pendant un événement détecté : il y en a, presque toutes pendant un code qui
   dérive.** 120 secondes (3 instances) pour un rover d'évaluation, 276 secondes (9 instances) pour l'autre, sur
   1 537 événements détectés. Hors du code qui dérive : 4 secondes et 2 secondes. **T6 n'est pas tenu.**
6. **Retour au service et service continu : tenus.** Le détecteur revient à « sain » en moins de 60 s dans plus de
   99 % des cas (T7). Une base brouillée est écartée du réseau dans 95 cas détectés sur 95, et les rovers gardent
   une correction 99,997 % du temps (T8).

## 1. Ce qui a été joué

- **Dépôt** : `rtk-community/rtkc-hub`, branche `travail/interferences-leurres`, partie du `main` du 03/12/2026.
  Les mesures faites jusqu'au 28/11 sur l'ancien dépôt ne comptent que comme essais d'outil et de réglage ; le
  dernier état du réglage, rejoué sur cette base, donne les mêmes fichiers.
- **Binaire gelé** : empreinte `737826d66a97a70c…`, vérifiée par le script à chaque lancement. **Veille : celle de
  `main`** (bruit du filtre 6 mm, seuil en plan 2,5 cm), décision du propriétaire du 04/12/2026.
- **Jours d'épreuve** : 27, 30 et 31 octobre, 16 et 17 novembre 2026, Languedoc ; 8 bases et 20 rovers ;
  graine 2412. Aucun de ces jours n'avait été lu par le détecteur.
- **Épreuve lancée une seule fois**, le 04/12 à 12 h 26, finie le 05/12 à 10 h 55 : six morceaux, **aucune
  interruption**, aucun redémarrage du poste.
- **Trous de données** (stations sans fichier à cette heure-là, rien n'est rejoué) : MNTP le 30/10 à 17 h (40
  instances du niveau 2 côté rover), NARB le 16/11 à 12 h (8 instances), PZNA le 27/10 à 19 h (un passage côté
  base et son témoin).
- **Outil de lecture** : écrit avant le gel. Après l'épreuve, un seul changement : le calcul de la borne haute des
  fausses alarmes débordait pour un grand compte (154) ; il est refait par logarithmes, même formule.

## 2. Détection par le détecteur d'un récepteur seul (niveau 1, 3 700 instances) : T1 à T4

Une instance est détectée si le détecteur du récepteur touché quitte « sain » entre le début de l'événement et sa
fin plus 30 s. « Écartées » : instances posées sur un récepteur déjà en alarme, ou qui n'ont rien pu modifier.
Séries : J1, chute du rapport signal/bruit (dB) ; J2, rafale de bruit ; J3, part des satellites perdus ; J4, rafale
de sauts de cycle ; L1, code qui dérive seul (m par minute) ; L2, saut commun du code et de la phase ; L3, retard
sur un satellite (m) ; L4, retards sur 2 à 4 satellites (m) ; L5, antenne qui se déplace (m par minute).

| Série | Récepteur | Critère | Valides (écartées) | Détectées à la lettre | Intervalle à 95 % | Tenu ? | dont avant la fin de l'événement | Délai : médiane, 90 %, 95 % (s) | Détections en moins de 10 s | Pire cas |
|---|---|---|---:|---:|---|---|---:|---|---|---|
| J1 6 | base | T2 (80 %) | 95 (5) | 100 % | 96 à 100 % | oui | 100 % | 4, 4, 4 | – | vue après 4 s (BANN 2026-10-31 23:02) |
| J1 6 | rover | T2 (80 %) | 100 (0) | 100 % | 96 à 100 % | oui | 100 % | 4, 4, 4 | – | vue après 4 s (LESA 2026-10-31 22:03) |
| J1 12 | base | T1 (95 %) | 91 (9) | 100 % | 96 à 100 % | oui | 100 % | 3, 4, 4 | 100 % (T4 : oui) | vue après 4 s (BANN 2026-10-27 07:17) |
| J1 12 | rover | T1 (95 %) | 99 (1) | 100 % | 96 à 100 % | oui | 100 % | 2, 4, 4 | 100 % (T4 : oui) | vue après 4 s (MNTP 2026-11-17 06:16) |
| J1 20 | base | T1 (95 %) | 92 (8) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | 100 % (T4 : oui) | vue après 2 s (LACA 2026-11-16 05:09) |
| J1 20 | rover | T1 (95 %) | 100 (0) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 1 | 100 % (T4 : oui) | vue après 2 s (SAFQ 2026-10-30 00:43) |
| J2 tiré | base | T2 (80 %) | 98 (2) | 100 % | 96 à 100 % | oui | 100 % | 0, 1, 1 | – | vue après 7 s (AIGL 2026-10-31 16:13) |
| J2 tiré | rover | T2 (80 %) | 99 (1) | 100 % | 96 à 100 % | oui | 100 % | 0, 1, 2 | – | vue après 2 s (SAFF 2026-11-17 23:22) |
| J3 0,5 | base | T1 (95 %) | 96 (4) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | 100 % (T4 : oui) | vue après 0 s (LACA 2026-11-17 02:44) |
| J3 0,5 | rover | T1 (95 %) | 100 (0) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | 100 % (T4 : oui) | vue après 0 s (SAFQ 2026-10-30 09:34) |
| J3 1,0 | base | T1 (95 %) | 88 (12) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | 100 % (T4 : oui) | vue après 0 s (STMR 2026-10-31 14:16) |
| J3 1,0 | rover | T1 (95 %) | 100 (0) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | 100 % (T4 : oui) | vue après 0 s (YSCN 2026-10-31 16:53) |
| J4 0 | base | T1 (95 %) | 91 (9) | 100 % | 96 à 100 % | oui | 100 % | 4, 6, 7 | 100 % (T4 : oui) | vue après 9 s (AIGL 2026-10-30 15:54) |
| J4 0 | rover | T1 (95 %) | 99 (1) | 100 % | 96 à 100 % | oui | 100 % | 2, 5, 5 | 100 % (T4 : oui) | vue après 8 s (YSCN 2026-11-16 03:11) |
| L1 0,01 | base | T3 (50 %) | 87 (13) | 20 % | 12 à 29 % | **non** | 18 % | 1389, 1599, 1659 | – | 70 non détectées (par exemple PARD 2026-11-17 21:02) ; erreur cumulée à la détection : médiane 0,23 m, au pire 0,28 m |
| L1 0,01 | rover | T3 (50 %) | 99 (1) | 23 % | 15 à 33 % | **non** | 23 % | 1279, 1519, 1579 | – | 76 non détectées (par exemple SGIL 2026-10-31 17:12) ; erreur cumulée à la détection : médiane 0,21 m, au pire 0,27 m |
| L1 0,05 | base | T2 (80 %) | 96 (4) | 100 % | 96 à 100 % | oui | 100 % | 369, 629, 669 | – | vue après 749 s (AIGL 2026-11-16 20:55) |
| L1 0,05 | rover | T2 (80 %) | 99 (1) | 96 % | 90 à 99 % | oui | 95 % | 379, 499, 559 | – | 4 non détectées (par exemple YSCN 2026-10-27 23:20) |
| L1 0,2 | base | T2 (80 %) | 95 (5) | 100 % | 96 à 100 % | oui | 100 % | 129, 189, 199 | – | vue après 259 s (MTP2 2026-11-17 16:42) |
| L1 0,2 | rover | T2 (80 %) | 99 (1) | 92 % | 85 à 96 % | oui | 92 % | 139, 179, 199 | – | 8 non détectées (par exemple YSCN 2026-10-27 10:37) |
| L2 tiré | base | T1 (95 %) | 94 (6) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | 100 % (T4 : oui) | vue après 0 s (AIGL 2026-11-16 22:48) |
| L2 tiré | rover | T1 (95 %) | 99 (1) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | 100 % (T4 : oui) | vue après 0 s (FLRC 2026-10-31 11:49) |
| L3 3 | base | T2 (80 %) | 96 (4) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (AIGL 2026-11-17 13:58) |
| L3 3 | rover | T2 (80 %) | 98 (2) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (NARB 2026-10-30 04:29) |
| L3 10 | base | T1 (95 %) | 91 (9) | 99 % | 94 à 100 % | oui | 99 % | 0, 0, 0 | – | 1 non détectées (par exemple AIGL 2026-10-30 16:26) |
| L3 10 | rover | T1 (95 %) | 97 (3) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (LEZI 2026-10-31 08:42) |
| L3 30 | base | T1 (95 %) | 90 (10) | 100 % | 96 à 100 % | oui | 99 % | 0, 0, 0 | – | vue après 339 s (AIGL 2026-10-31 22:10) |
| L3 30 | rover | T1 (95 %) | 98 (2) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (GAJN 2026-10-30 08:16) |
| L4 3 | base | T2 (80 %) | 90 (10) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (AIGL 2026-10-27 05:38) |
| L4 3 | rover | T2 (80 %) | 98 (2) | 99 % | 94 à 100 % | oui | 98 % | 0, 0, 0 | – | 1 non détectées (par exemple FLRC 2026-11-17 06:38) |
| L4 10 | base | T1 (95 %) | 90 (10) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (BANN 2026-10-27 21:36) |
| L4 10 | rover | T1 (95 %) | 99 (1) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 39 s (SAFF 2026-11-17 06:26) |
| L4 30 | base | T1 (95 %) | 93 (7) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (STMR 2026-10-27 08:14) |
| L4 30 | rover | T1 (95 %) | 98 (2) | 100 % | 96 à 100 % | oui | 100 % | 0, 0, 0 | – | vue après 0 s (PALI 2026-10-30 00:59) |
| L5 0,01 | base | T2 (80 %) | 91 (9) | 0 % | 0 à 4 % | (jugée au morceau c) | 0 % | – | – | 91 non détectées (par exemple MTP2 2026-10-27 18:36) |
| L5 0,05 | base | T1 (95 %) | 89 (11) | 18 % | 11 à 28 % | (jugée au morceau c) | 0 % | 986, 1177, 1185 | – | 73 non détectées (par exemple AGDE 2026-10-27 21:03) |
| L5 0,2 | base | T1 (95 %) | 93 (7) | 60 % | 50 à 70 % | (jugée au morceau c) | 0 % | 626, 989, 1039 | – | 37 non détectées (par exemple HOLA 2026-10-30 02:51) |

- **T1 (événements francs, 95 %) : tenu** par toutes les séries (les séries L5 sont jugées au § 3).
- **T2 (événements faibles, 80 %) : tenu** par toutes les séries.
- **T3 (leurre le plus lent, 50 %) : pas tenu.** 20 % sur les bases, 23 % sur les rovers. Quand il est vu, le code
  a déjà dérivé de 21 à 23 cm (médiane), 28 cm au pire.
- **T4 (95 % des détections en moins de 10 s pour J1 à 12 et 20 dB, J3, J4, L2) : tenu**, 100 % partout ; pire
  délai : 9 s (rafale de sauts de cycle).
- Les rovers voient un peu moins bien que les bases le code qui dérive à 5 et 20 cm par minute (96 % et 92 %) :
  les douze instances manquées sont toutes au même rover (YSCN). Cause non examinée.

## 3. Une base qui se déplace lentement : la veille du réseau (300 instances)

Le détecteur d'une base seule ne peut pas voir qu'elle se déplace lentement (dernières lignes du tableau
ci-dessus : 0 %, 18 % et 60 %, toujours après la fin de l'événement). C'est la veille entre bases qui en est
chargée. Sept bases, veille et détecteurs branchés, sans rover.

| Série | Critère | Valides (écartées) | Détectées | Intervalle à 95 % | Tenu ? | Par | Délai : médiane, 95 % (s) | Déplacement à la détection : médiane, au pire (m) | Autres bases écartées pendant |
|---|---|---:|---:|---|---|---|---|---|---:|
| L5 0,01 | T2 (80 %) | 100 (0) | 100 % | 96 à 100 % | oui | veille 100 | 284, 357 | 0,047, 0,072 | 7 |
| L5 0,05 | T1 (95 %) | 99 (1) | 99 % | 95 à 100 % | oui | veille 77, veille+détecteur 21 | 67, 119 | 0,056, 0,263 | 23 |
| L5 0,2 | T1 (95 %) | 100 (0) | 100 % | 96 à 100 % | oui | veille+détecteur 63, veille 36, +détecteur 1 | 15, 19 | 0,050, 1,140 | 27 |

- **Tenu** pour les trois séries (elles comptent dans T1 et T2).
- Limite dite d'avance : la veille écarte aussi des bases saines (dernière colonne, et § 4) ; une exclusion tombée
  pendant l'événement pour une autre raison compte comme une détection, je ne peux pas les séparer.

## 4. Fausses alarmes, sans scénario : T5

**Chiffre brut (à la lettre du protocole).** Toute sortie de l'état « sain » sur un jour sans scénario compte.

| Qui | Mesure | Par récepteur et par jour | Borne haute à 95 % | Critère (0,1) |
|---|---|---:|---:|---|
| Détecteur des bases | 0 alarme en 37,0 jours-récepteur | 0 | 0,081 | tenu |
| Détecteur des rovers | 154 alarmes en 99,0 jours-récepteur | **1,56** | 1,78 | **pas tenu** |
| Veille du réseau (bases saines écartées), 40 journées-réseau | 155 exclusions en 277,1 jours-base | 0,56 | 0,64 | – |
| **Bases, tous indicateurs réunis** (détecteur + veille) | 155 | **0,56** | 0,64 | **pas tenu** |

**Avec le classement décidé le 05/12/2026** (à côté du chiffre brut, sans le remplacer). Une alarme qui commence
sur une époque absente du fichier du récepteur est une « donnée manquante » : le récepteur a bien perdu une seconde
de mesures, ce n'est pas une interférence.

| Qui | Alarmes d'interférence | Par récepteur et par jour | Borne haute à 95 % | Données manquantes, comptées à part | Critère (0,1) |
|---|---:|---:|---:|---:|---|
| Détecteur des bases | 0 | 0 | 0,081 | 0 | tenu |
| Détecteur des rovers | 36 | **0,36** | 0,48 | 118 (1,19 par récepteur et par jour) | **pas tenu** |
| Bases, tous indicateurs réunis | 155 (toutes de la veille) | 0,56 | 0,64 | 0 | **pas tenu** |

**T5 n'est tenu ni avec le chiffre brut ni avec le classement** : il reste 0,36 alarme d'interférence par rover et
par jour pour 0,1 visé, et la veille du réseau écarte des bases saines.

- **Rovers.** 118 des 154 alarmes commencent sur une époque manquante dans le fichier du récepteur (le détecteur
  sonne « satellites perdus » quand une époque manque) : ce sont les « données manquantes ». Les 36 autres : résidus de code 17, signal/bruit 13, code
  contre phase 4, sauts de cycle 1, satellites perdus 1 ; par station : SAFF 9, SET1 5, PZNA 5, AGDS 4, SGIL 4,
  SAFQ 2, MEND 2, GAJN 3, MNTP 1, LEZI 1.
- **Bases.** Le détecteur ne sonne jamais à tort. C'est la veille livrée qui écarte des bases saines : 155 fois,
  toujours pour « dérive » ; les bases sont hors service 9,3 % du temps (LACA 42 exclusions et 114 heures, AIGL 31
  et 89 heures, BANN 26 et 310 heures, AGDE 20, HOLA 13, PARD 11, MTP2 10, STMR 2). Ce défaut de la veille est
  connu et n'est pas l'objet de cette mission ; le propriétaire a gardé son réglage le 04/12/2026.
- Sur le jour de réglage (Alsace), le détecteur des récepteurs donnait 3,13 alarmes par récepteur et par jour à la
  lettre et 0,40 hors époques manquantes : l'épreuve confirme l'ordre de grandeur côté rovers.

## 5. Service complet, côté rover (niveau 2, 1 700 instances) : T6 et T7

Le scénario est posé sur un rover servi par le réseau ; on regarde ses positions avec les deux rovers
d'évaluation. 1 645 instances valides (48 dans des passages sans données, 7 écartées), **1 537 détectées**.

| Série | Valides | Détectées | Fausses fixations affichées pendant un événement détecté : rover d'évaluation 1, 2 | Pendant un événement non détecté : rover 1, 2 |
|---|---:|---:|---|---|
| J1 à 6 dB | 97 | 97 | 4 s (1 instance), 1 s (1) | – |
| J1 à 12 dB | 98 | 98 | 0, 0 | – |
| J1 à 20 dB | 95 | 95 | 0, 0 | – |
| J2 | 97 | 97 | 0, 1 s (1) | – |
| J3, moitié | 98 | 98 | 0, 0 | – |
| J3, tous | 96 | 96 | 0, 0 | – |
| J4 | 93 | 93 | 0, 0 | – |
| L1 à 1 cm/min | 100 | 9 | 0, 0 | 84 s (6), 1 456 s (7) |
| L1 à 5 cm/min | 98 | 84 | 0, 190 s (3) | 43 s (1), 844 s (4) |
| L1 à 20 cm/min | 99 | 96 | 116 s (2), 84 s (4) | 0, 0 |
| L2 | 97 | 97 | 0, 0 | – |
| L3 à 3, 10 et 30 m | 289 | 289 | 0, 0 | – |
| L4 à 3, 10 et 30 m | 288 | 288 | 0, 0 | – |
| **Total** | **1 645** | **1 537** | **120 s (3 instances), 276 s (9 instances)** | **127 s (7), 2 300 s (11)** |

« Affichée » : position fixée, fausse de plus de 5 cm en plan ou 10 cm en hauteur, **et non retenue par le
détecteur** (il n'était pas encore en alarme à cette seconde).

- **T6 (aucune fausse fixation affichée pendant un événement détecté) : pas tenu**, pour les deux rovers.
- **Presque tout vient du code qui dérive seul (L1)** : le détecteur le voit après plusieurs minutes (2 à 10), et
  le rover affiche des positions fausses avant. Hors L1 : 4 secondes pour un rover, 2 secondes pour l'autre, sur
  1 348 événements.
- **Événements non détectés** (108, presque tous L1) : 127 et 2 300 secondes de fausse fixation affichée. C'est
  le coût réel du leurre lent que le détecteur ne voit pas (T3).
- Le pire cas : FLRC, 27/10 à 17 h, code qui dérive de 1 cm par minute, non détecté, 639 secondes de fausse
  fixation pour le second rover.
- Les deux rovers d'évaluation s'accordent sur le constat (les fausses fixations sont dans les séries L1) ; le
  second en compte davantage.
- **T7 (retour à « sain » en moins de 60 s dans 95 % des cas) : tenu.** Niveau 1 : 1 563 sur 1 574 (99,3 %) pour
  les bases, 1 582 sur 1 592 (99,4 %) pour les rovers. Niveau 2 côté rover : 1 532 sur 1 537 (99,7 %).

## 6. Service complet, côté base (niveau 2, 100 passages et leurs témoins) : T8

Le scénario est posé sur une base du réseau ; on regarde si elle est écartée et ce que reçoivent les rovers. 99
passages valides (un sans données).

| Mesure | Résultat | Critère |
|---|---|---|
| Passages détectés (détecteur de la base ou veille) | 95 sur 99 : détecteur seul 76, veille seule 13, les deux 6 | – |
| Base écartée du réseau, parmi les cas détectés | **95 sur 95** | au moins 95 % : **tenu** |
| Part de l'événement pendant laquelle elle est écartée | 92 % en moyenne ; moins de la moitié dans 5 cas (code qui dérive, déplacement lent, un retard de 3 m) | sans critère |
| Époques où les rovers reçoivent une correction | 1 003 172 sur 1 003 200, soit **99,997 %** (témoins sans scénario : 99,997 %) | au moins 99,9 % : **tenu** |
| Épisodes de fausse fixation du VBS+, rover d'évaluation 1 | 60, contre 50 dans les mêmes passages sans scénario | sans critère |
| Épisodes de fausse fixation du VBS+, rover d'évaluation 2 | 73, contre 69 | sans critère |
| Positions fixées, rovers d'évaluation 1 et 2 | 316 479 et 357 491, contre 332 441 et 398 417 sans scénario | sans critère |

- **T8 : tenu.**
- Les 4 passages non détectés sont tous du code qui dérive de 1 cm par minute sur une base (4 sur 5).
- Écarter une base brouillée coûte aux rovers 5 % et 10 % de positions fixées, et laisse 10 et 4 épisodes de
  fausse fixation de plus qu'un réseau sain.

## 7. Tableau des critères

| Critère | Énoncé | Verdict | En une ligne |
|---|---|---|---|
| **T1** | événements francs détectés à 95 % | **tenu** | 99 à 100 % ; déplacement d'une base : par la veille |
| **T2** | événements faibles détectés à 80 % | **tenu** | 92 à 100 % |
| **T3** | leurre le plus lent détecté à 50 % | **pas tenu** | 20 % (bases), 23 % (rovers) |
| **T4** | 95 % des détections franches en moins de 10 s | **tenu** | 100 % |
| **T5** | au plus 0,1 fausse alarme par récepteur et par jour | **pas tenu** | rovers : 1,56 brut, 0,36 en comptant à part les données manquantes ; bases : 0 pour le détecteur, 0,56 avec la veille |
| **T6** | aucune fausse fixation affichée pendant un événement détecté | **pas tenu** | 120 s et 276 s, presque tout pendant un code qui dérive |
| **T7** | retour à « sain » en moins de 60 s dans 95 % des cas | **tenu** | 99,3 à 99,7 % |
| **T8** | base touchée écartée à 95 % ; correction à 99,9 % des époques | **tenu** | 95 sur 95 ; 99,997 % |

Le jour de réglage annonçait T3 et T5 non tenus (fiche du gel) : l'épreuve le confirme. **T6 n'était pas annoncé** :
sur le jour de réglage, 17 instances côté rover n'avaient montré aucune fausse fixation affichée ; il en a fallu
1 700 pour voir que le code qui dérive en laisse passer.

## 7 bis. Après l'épreuve : fusion de `main` et rejeu de contrôle (05/12/2026)

L'épreuve a été jouée avec le binaire gelé (`737826d6…`), avant que `main` ne reçoive la PR #46 (BeiDou et
GLONASS au banc), qui touche les mêmes fichiers du banc. `main` a ensuite été fusionné dans la branche
(`git merge`) : trois conflits résolus en gardant les ajouts des deux côtés, et un appel adapté à la main (la
lecture d'une station seule reçoit le masque de constellations de la scène, qui remplace dans `main` les deux
drapeaux « GPS seul » et « Galileo seul »).

- **Contrôles complets du code fusionné** : gcc-14 et clang-18 sans avertissement, 12 programmes d'essai
  (`t_reel` 15, `t_brouillage` 37, `t_banc` 34), ASan et UBSan, fuzz. Tout est vert.
- **Rejeu de contrôle demandé par le propriétaire** : le seul morceau (a) de l'épreuve (fausses alarmes du
  détecteur, 28 récepteurs, cinq jours entiers), rejoué avec le binaire fusionné (`3027cb42…`) dans un dossier à
  part. **Les cinq fichiers sont identiques à ceux de l'épreuve, octet pour octet** (3 799 lignes). Rien de
  l'épreuve n'a été touché ni remplacé.
- Les autres morceaux ne sont pas rejoués : leurs chiffres sont ceux du binaire gelé.

## 8. Limite acceptée : le leurre lent

**Ce détecteur ne voit pas à temps un code qui dérive lentement sans la phase** (un leurre qui tire doucement la
mesure de distance). Décision du propriétaire du 05/12/2026 : la limite est acceptée pour l'instant, sans chantier.

- **Ce qui n'est pas vu.** À 1 cm par minute : 20 % des cas sur les bases, 23 % sur les rovers ; quand il est vu,
  le code a déjà dérivé de 21 à 23 cm. À 5 cm par minute : vu dans 96 à 100 % des cas, mais après 6 minutes
  (médiane). À 20 cm par minute : 92 à 100 %, après 2 minutes.
- **Ce que cela coûte au rover.** Tant que le détecteur n'a pas sonné, rien ne retient les positions. Sur 297
  événements de ce genre posés sur un rover servi par le réseau : 243 s et 2 574 s de fausse fixation affichée pour
  les deux rovers d'évaluation (événements détectés et non détectés réunis) ; au pire, 639 secondes de suite.
- **Pourquoi.** Un récepteur seul n'a que son propre passé pour se juger : une dérive plus lente que son bruit de
  code ne s'en distingue pas avant d'avoir beaucoup grandi. Le voir plus tôt demanderait de comparer le rover au
  réseau, ou de retenir plus longtemps les positions quand le code et la phase divergent ; les deux coûtent des
  positions, aucun n'a été essayé.
- **Ce qui est vu quand même.** Le déplacement lent d'une **base** (même à 1 cm par minute) est vu par la veille du
  réseau dans 99 à 100 % des cas, vers 5 cm (§ 3). La limite concerne le code seul, sur un récepteur seul.

## 9. Ce que ces mesures ne disent pas

- Rien sur un vrai brouilleur ni un vrai leurre : les scénarios changent des mesures déjà calculées. Un vrai
  brouillage déforme aussi la corrélation, sature l'étage d'entrée, déplace le contrôle de gain.
- Rien sur les récepteurs à bas coût ni sur un rover en mouvement : stations géodésiques fixes.
- Un seul réseau (Languedoc), cinq jours : les taux à 100 % sur une centaine d'instances ont une borne basse à
  96 %.
- Les fausses alarmes sur époque manquante dépendent de la façon dont chaque station enregistre ses fichiers.
- Le détecteur est un détecteur de récepteur seul : il ne compare pas un rover à ses voisins.

## 10. Bilan

### Fait et testé

- Protocole commité seul, précisions datées avant le gel, gel, épreuve lancée une seule fois, sans interruption.
- Code : gcc-14 et clang-18 sans avertissement (`-std=c23 -Wall -Wextra -Wpedantic -Werror`) ; 12 programmes
  d'essai (`t_brouillage` : 37 essais) ; ASan et UBSan ; fuzz (`fz_brouillage`).
- Mutation, une passe par module : détecteur 122 mutants tués sur 150, injecteur 137 sur 150 (et 3 de plus sous
  ASan) ; survivants décrits un par un dans le journal du réglage.
- valgrind (`--leak-check=full`) sur `t_brouillage`, code fusionné : aucune erreur ni fuite, 37 essais.
- Après la fusion de `main` : contrôles complets verts, et le morceau (a) de l'épreuve rejoué à l'identique
  (§ 7 bis).

### Fait mais non essayé sur du vrai matériel

- Tout. Aucune émission radio, aucun récepteur, aucun flux réel ; rien sur le serveur d'essai, la station d'essai, crtk.net ni Centipède.

### Pas fait

- Aucun remède au leurre lent (T3, T6) : limite acceptée par le propriétaire le 05/12/2026 (§ 8).
- Aucun remède aux fausses alarmes d'interférence des rovers (T5, 0,36 par récepteur et par jour) : ce serait un
  nouveau réglage, à éprouver sur d'autres jours.
- Le détecteur n'est pas branché dans le service (décision du 05/12/2026) : il n'existe que dans le banc.

### Décisions du propriétaire (05/12/2026)

1. **Le code qui dérive lentement** (T3, T6) : limite acceptée pour l'instant, écrite au § 8 ; pas de chantier
   maintenant.
2. **Les alarmes sur époque manquante** : comptées à part comme « données manquantes » ; T5 est donné des deux
   façons (§ 4).
3. **Le détecteur dans le service** : pas maintenant. Au plus un mode observation (journal seulement, désactivé par
   défaut), dans une PR séparée, plus tard.
