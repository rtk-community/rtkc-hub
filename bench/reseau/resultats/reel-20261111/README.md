# Cœur réseau sur données réelles : une paire de fréquences par constellation (11/11/2026)

Passage D2 (`coeur.py reel`) avant et après la règle « une paire de fréquences par constellation
pour tout le réseau » (`band_plan`, `netrtk.rs`). Lancé par un agent sur le PC, hors ligne,
sur les fichiers déjà téléchargés : 2 jours (2026-285 et 2026-299), 12 sessions de 2 h par jour,
GPS + Galileo, masque 10°, liaisons jusqu'à 150 km.

- **Avant** : `gnss-net` de l'image du banc, `main` à `870e1f3`.
- **Après** : même image, `gnss-net` et `bench/reseau` de cette branche montés par-dessus. La
  ligne « Commit du moteur » des fichiers `*-apres.md` dit `870e1f3` (variable de l'image) : c'est
  bien le `gnss-net` de cette branche qui a calculé.

| Fichier | Réseau |
| --- | --- |
| `epn-avant.md`, `epn-apres.md`, `epn-apres.json` | les dix stations EPN du jeu 4 (`bench/mrtklib/jeux/lignes-de-base.json`) : deux triangles (Toulouse ; Marseille, Aix, Calern) |
| `rgp-avant.md`, `rgp-apres.md`, `rgp-apres.json` | neuf stations publiques du RGP autour de Montpellier et Marseille (AGDE, MTP2, SET1, STMR, PALI, MARS, EXL2, AXPV, MICH), dix triangles de 22 à 117 km ; coordonnées : SINEX quotidien de l'IGN du jour 285 pour les deux jours, SET1 ramenée au repère de son RINEX (−0,50 m, voir le catalogue RGP) |

## Ce qui change

| Réseau | Voie large : non fermés / contrôles | Voie étroite : non fermés / contrôles | Non comparables |
| --- | --- | --- | --- |
| EPN avant | 14 / 128 324 (1,1 pour 10 000) | 4 / 118 550 | — |
| EPN après | 14 / 128 324 (1,1) | 4 / 118 550 | 0 |
| RGP avant | 128 / 374 404 (3,4) | 5 / 344 450 | — |
| RGP après | **41 / 385 701 (1,1)** | 5 / 353 973 | 0 |

- **EPN** : rien ne change, toutes ses liaisons prenaient déjà E1 + E5a et L1 + L2.
- **RGP** : avant, certaines liaisons de MTP2 prenaient E1 + E5b (moins de quatre satellites E5a
  à la première époque) et les autres E1 + E5a. Dans les triangles mélangés, la fermeture
  additionnait des entiers de longueurs d'onde différentes : 80 des 128 non-fermetures (18 pour
  10 000 contrôles, contre 1 ailleurs). Après : les triangles de SET1 passent de 41 et 42
  non-fermetures à 3 et 3, le RGP rejoint le niveau de l'EPN.
- EXL2 (Trimble SPS855) n'enregistre pas Galileo et prenait tantôt L1 + L5, tantôt L1 + L2 :
  maintenant L1 + L2 partout, voie large de 28 à 60 % (EXL2-MARS). Ses deux triangles longs
  (EXL2-MARS-PALI, AXPV-EXL2-MICH) avaient 30 et 15 contrôles avant, 0 après : trop peu pour
  conclure.

Ce qui reste (1 pour 10 000 en voie large, quelques unités en voie étroite) est ventilé par
constellation dans le compte rendu du 11/11 : en GPS seul, 10 en voie large et 6 en voie étroite
sur l'EPN ; en Galileo seul, 4 et 3. Le mélange de variantes d'un même signal (`1X`/`1C`,
`5X`/`5Q`) n'y est pour rien : même taux que des signaux identiques partout.
