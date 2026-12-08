# Banc lignes de base réelles : premier passage (11/11/2026)

Jeu 4 du banc ([`bench/mrtklib/README.md`](../../README.md), « Jeu 4 »), chantier C-4 étape 1.
Lancé par un agent sur le PC (Docker), données publiques seulement (BKG, EPN).

- Moteur : `main` à `bdff4e4` (avec #96 et #112). MRTKLIB 0.7.17 (`f4d5a02`).
- Catalogue : celui de la branche `travail/c4-resultats-reels` (commit `7aec459`), corrigé au premier
  passage (voir plus bas).
- Jours : 2026-285 (12/10) et 2026-299 (26/10) ; 12 sessions de 2 h par jour, départ à froid à chaque
  session : 24 sessions par paire, mode et constellation. 30 s, masque 15°, éphémérides radiodiffusées.
- Coordonnées de référence : SINEX hebdomadaire combiné de l'EPN, semaine 2436 (mi-septembre 2026),
  le plus récent publié le 11/11 (l'EPN publie avec 4 à 6 semaines de retard). Les deux stations d'une
  paire bougent ensemble : effet négligeable sur la ligne de base.
- Durée réelle : 16 min de calcul (1 728 sessions), ≈ 3 min de téléchargement.

Fichiers : `resultat.md` (tableaux complets), `resultat.json` (tout), `preparation.md` (stations,
antennes, calibrations, distances).

## Corrections du catalogue au premier passage

| Problème | Correction |
| --- | --- |
| SINEX de l'EPN introuvable (le banc retombait sur celui de CODE, où 7 stations manquaient) | nom du fichier : `EUR0OPSSNX_…_07D_07D_SOL.SNX.gz` (et non `EUR0OPSFIN`) ; adresse epncb retirée (404) |
| Éphémérides du jour 285 introuvables | variantes `BRDC00WRD_R` et `BRDC00IGS_R` ajoutées |
| NICA (Nice) : ni dans l'EPN, ni sur les archives BKG et RGP | NICA → GRAS passe en remplaçante ; aucune paire EPN à ≈ 25 km avec fort dénivelé dans le Sud-Est |
| SJDV (Lyon) : idem | SJDV → PUYV remplacée par BRMF → PUYV (112,4 km, +453 m) |

Distances réelles : 1,3 / 8,7 / 23,7 / 62,8 / 112,4 / 137,3 km. Toutes les antennes ont une
calibration `igs20` exacte (aucun radôme non calibré).

## À savoir avant de lire les chiffres

1. **Galileo est presque inutilisable par gnss-engine avec des éphémérides radiodiffusées**
   (*corrigé depuis dans `main`, commits a58ceef et 4269299 : le magasin d'éphémérides ne gardait que
   deux heures de Galileo ; cause dans
   [`donnees-galileo/README.md`](../../jeux/donnees-galileo/README.md). Les chiffres ci-dessous
   datent d'avant la correction.*) Sur les
   deux jours, quelle que soit la paire, gnss-engine ne calcule aucune position Galileo avant 18 h 30
   GPS (12/10) ou ≈ 19 h 10 GPS (26/10) ; ensuite tout fonctionne (`E1C/X E5Q/X E6B E7Q/X E8Q/X`). Les colonnes « Galileo seul »
   de gnss-engine ne portent donc que sur 6 sessions sur 24, et ses colonnes « GPS + Galileo » sont
   presque du GPS seul. C'est un défaut du moteur, pas du banc : MRTKLIB utilise Galileo sur les mêmes
   fichiers. De quoi le reproduire hors ligne :
   [`bench/mrtklib/jeux/donnees-galileo/`](../../jeux/donnees-galileo/README.md). **Comparer les
   moteurs sur les lignes GPS seul.**
2. **Au-delà de 20 km, MRTKLIB n'est pas une référence fiable dans cette configuration** (profil
   « longue » : ionosphère et troposphère estimées, ambiguïtés résolues en GPS seulement). Partant à
   froid, il ne fixe presque jamais en 2 h (0 à 24 %), et ses rares fixations sont souvent fausses. Il
   faudrait des sessions plus longues, ou un autre réglage, pour en faire une référence à ces
   distances.
3. **Biais en plan de quelques millimètres sur la paire de contrôle.** Sur l'essai rapide (3 sessions),
   4 mm pour MRTKLIB et 6 mm pour gnss-engine ; sur les 24 sessions, 3 mm et 1 mm ; en hauteur −2 mm
   pour les deux. Deux pistes, **non traitées pour l'instant** :
   - les **calibrations d'antenne individuelles de l'EPN** (`epn_20.atx`) ne sont pas lues par le banc,
     alors que le SINEX de référence les utilise peut-être ;
   - le **mélange Trimble / Septentrio** de la paire (TLSE : Trimble Alloy ; TLSG : Septentrio
     PolaRx5TR), qui éprouve l'appariement des signaux (`G5Q/X`).
4. **TLSE → TLMF : MRTKLIB est à +13 à +20 mm en hauteur, gnss-engine à −1 à −2 mm.** Mêmes antennes
   et hauteurs lues dans les deux (TLMF : Leica GR50, TRM57971.00 NONE, hauteur 0). Cause non
   cherchée ; piste : le traitement de la troisième fréquence (`L1+2+3`) par MRTKLIB pour cette antenne.

## Résumé, GPS seul (le plus comparable), 24 sessions de 2 h par case

Écarts en mm à la position publiée. 1re fixation : médiane / maximum en minutes.

### Statique

| Distance | Paire | Moteur | Fixation | Fausses fix. | 1re fix. (min) | Biais plan / haut | Dispersion plan / haut |
|---|---|---|---|---|---|---|---|
| 1,3 km | TLSE → TLSG | gnss-engine | 96 % | 0 | 1,5 / 4,5 | 1 / −2 | 3 / 5 |
| | | MRTKLIB | 100 % | 0 | 0 / 0,5 | 3 / −2 | 1 / 2 |
| 8,7 km | TLSE → TLMF | gnss-engine | 79 % | 0 | 2 / 19,5 | 4 / −2 | 5 / 14 |
| | | MRTKLIB | 99 % | 0 | 0 / 0,5 | 4 / +20 | 6 / 10 |
| 23,7 km | MARS → AXPV | gnss-engine | 48 % | 0 | 2,8 / 60,5 | 1 / −3 | 9 / 23 |
| | | MRTKLIB (longue) | 4 % | 96 (40 %) | 8 / 115 | 8 / −83 | 3 / 55 |
| 62,8 km | LROC → CHIZ | gnss-engine | 63 % | 29 (1 %) | 3,8 / 106 | 3 / −3 | 9 / 16 |
| | | MRTKLIB (longue) | 24 % | 15 (1 %) | 24,5 / 76,5 | 4 / −2 | 6 / 25 |
| 112,4 km | BRMF → PUYV | gnss-engine | 52 % | 20 (1 %) | 13,2 / 93 | 4 / +2 | 9 / 23 |
| | | MRTKLIB (longue) | 0 % | 0 | 78,5 / 113,5 | 7 / +15 | 19 / 26 |
| 137,3 km | MARS → GRAS | gnss-engine | 16 % | 4 (0 %) | 34,5 / 115,5 | 4 / −19 | 11 / 25 |
| | | MRTKLIB (longue) | 0 % | — | jamais | — | — |

### Cinématique

| Distance | Paire | Moteur | Fixation | Fausses fix. | 1re fix. (min) | Biais plan / haut | Dispersion plan / haut |
|---|---|---|---|---|---|---|---|
| 1,3 km | TLSE → TLSG | gnss-engine | 90 % | 0 | 1,8 / 5 | 1 / −2 | 5 / 9 |
| | | MRTKLIB | 97 % | 0 | 0 / 5,5 | 3 / −1 | 3 / 5 |
| 8,7 km | TLSE → TLMF | gnss-engine | 66 % | 0 | 2 / 43,5 | 4 / −6 | 9 / 22 |
| | | MRTKLIB | 96 % | 0 | 0 / 5,5 | 3 / +20 | 8 / 12 |
| 23,7 km | MARS → AXPV | gnss-engine | 37 % | 95 (4 %) | 6,8 / 77 | 1 / −17 | 15 / 33 |
| | | MRTKLIB (longue) | 2 % | 116 (92 %) | 0,8 / 60 | 7 / −181 | 10 / 67 |
| 62,8 km | LROC → CHIZ | gnss-engine | 65 % | 10 (0 %) | 6 / 92 | 3 / −6 | 12 / 27 |
| | | MRTKLIB (longue) | 4 % | 11 (4 %) | 37,5 / 113 | 5 / −26 | 9 / 29 |
| 112,4 km | BRMF → PUYV | gnss-engine | 48 % | 99 (4 %) | 26 / 74,5 | 3 / 0 | 13 / 35 |
| | | MRTKLIB (longue) | 0 % | 2 (100 %) | 99,8 / 108 | 207 / +24 | 297 / 235 |
| 137,3 km | MARS → GRAS | gnss-engine | 8 % | 14 (3 %) | 60,5 / 110 | 2 / −26 | 14 / 32 |
| | | MRTKLIB (longue) | 0 % | — | jamais | — | — |

## Ce que disent les chiffres (lecture prudente)

- **Sous 10 km, MRTKLIB fixe plus et plus vite** : 99-100 % dès la première époque, contre 79-96 % en
  1,5 à 2 min (médiane) pour gnss-engine, avec des sessions qui attendent jusqu'à 20 min (statique) ou
  44 min (cinématique) à 8,7 km. Aucune fausse fixation pour aucun des deux.
- **Exactitude comparable sous 10 km** en plan (1 à 4 mm de biais) ; gnss-engine est plus dispersé
  (jusqu'à 14 mm en hauteur en statique à 8,7 km, 22 mm en cinématique).
- **De 24 à 112 km, gnss-engine fixe 37 à 65 % des époques** avec un biais de quelques millimètres,
  mais **les fausses fixations apparaissent** : 1 % en statique au-delà de 60 km, 4 % en cinématique
  à 24 km et à 112 km (seuils : 5 cm en plan, 10 cm en hauteur). La première fixation peut être
  fausse (1 à 3 sessions sur 24 au-delà de 60 km).
- **MARS → AXPV (24 km, +168 m)** est plus difficile que LROC → CHIZ (63 km, plat) pour gnss-engine :
  moins de fixation, 4 à 5 % de fausses en cinématique, −17 mm de biais en hauteur. Piste : la
  troposphère relative, tenue serrée par le moteur (voir « E » de
  [`docs/validation/moteur-vs-mrtklib.md`](../../../../docs/validation/moteur-vs-mrtklib.md)).
- **À 137 km (MARS → GRAS, +1 257 m)** : 8 à 16 % de fixation, biais de −19 à −26 mm en hauteur.
  Hors cible.

Ces chiffres jugent le calcul entre bases géodésiques à 30 s ; pas un rover à 1 Hz.

## Reste à faire

- Corriger le défaut Galileo de gnss-engine, puis relancer le banc sur les mêmes fichiers
  (`resultats/lignes-de-base/donnees`, étape 8 du README du banc).
- Les deux pistes du biais en plan (calibrations individuelles de l'EPN, mélange Trimble / Septentrio).
- Un réglage de MRTKLIB qui en fasse une référence au-delà de 20 km.
- L'écart de hauteur de MRTKLIB sur TLMF.
