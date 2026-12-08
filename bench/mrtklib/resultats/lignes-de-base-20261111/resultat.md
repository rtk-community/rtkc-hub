# Banc lignes de base réelles

- gnss-engine : commit `bdff4e4cc060a8f45a09dc52c4d5b41d0c295081` ; MRTKLIB : MRTKLIB ver.0.7.17 git f4d5a02 ; calcul du 2026-11-11T05:33:51Z.
- Sessions de 2 h (départ à froid à chaque session), masque d'élévation 15°, toutes les époques des fichiers.
- Fausse fixation : époque fixée à plus de 5 cm en plan ou 10 cm en hauteur de la position publiée.
- Taux de fixation : époques fixées sur époques communes aux deux fichiers (une époque sans position compte comme non fixée).
- Biais : médiane des écarts des époques fixées à la position publiée ; dispersion : écart-type robuste autour de cette médiane. Distances et écarts en km et en mm.

## Mode statique

| Paire | km | Syst. | Moteur | Fixation | Fausses fix. | 1re fix. médiane / max (min) | Sessions sans fix. / 1re fix. fausse / toutes | Biais plan | Biais haut | Disp. plan | Disp. haut | Max plan / haut |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| TLSE-TLSG | 1.3 | G | gnss-engine | 96 % | 0 (0 %) | 1.5 / 4.5 | 0 / 0 / 24 | 1 | −2 | 3 | 5 | 16 / 22 |
| TLSE-TLSG | 1.3 | G | MRTKLIB (courte) | 100 % | 0 (0 %) | 0.0 / 0.5 | 0 / 0 / 24 | 3 | −2 | 1 | 2 | 12 / 26 |
| TLSE-TLSG | 1.3 | E | gnss-engine | 19 % | 0 (0 %) | 8.8 / 91.5 | 18 / 0 / 24 | 1 | −2 | 3 | 6 | 12 / 36 |
| TLSE-TLSG | 1.3 | E | MRTKLIB (courte) | 97 % | 0 (0 %) | 0.0 / 7.0 | 0 / 0 / 24 | 3 | −3 | 2 | 2 | 15 / 43 |
| TLSE-TLSG | 1.3 | G,E | gnss-engine | 96 % | 0 (0 %) | 1.5 / 4.5 | 0 / 0 / 24 | 1 | −2 | 3 | 5 | 16 / 22 |
| TLSE-TLSG | 1.3 | G,E | MRTKLIB (courte) | 100 % | 0 (0 %) | 0.0 / 0.0 | 0 / 0 / 24 | 3 | −2 | 1 | 2 | 12 / 14 |
| TLSE-TLMF | 8.7 | G | gnss-engine | 79 % | 0 (0 %) | 2.0 / 19.5 | 0 / 0 / 24 | 4 | −2 | 5 | 14 | 15 / 37 |
| TLSE-TLMF | 8.7 | G | MRTKLIB (courte) | 99 % | 0 (0 %) | 0.0 / 0.5 | 0 / 0 / 24 | 4 | 20 | 6 | 10 | 42 / 47 |
| TLSE-TLMF | 8.7 | E | gnss-engine | 17 % | 0 (0 %) | 10.8 / 91.5 | 18 / 0 / 24 | 5 | −10 | 4 | 9 | 12 / 44 |
| TLSE-TLMF | 8.7 | E | MRTKLIB (courte) | 98 % | 0 (0 %) | 0.0 / 7.0 | 0 / 0 / 24 | 4 | 13 | 6 | 10 | 25 / 60 |
| TLSE-TLMF | 8.7 | G,E | gnss-engine | 77 % | 0 (0 %) | 2.0 / 19.5 | 0 / 0 / 24 | 4 | −1 | 4 | 13 | 15 / 37 |
| TLSE-TLMF | 8.7 | G,E | MRTKLIB (courte) | 95 % | 0 (0 %) | 0.0 / 0.0 | 0 / 0 / 24 | 4 | 17 | 5 | 9 | 21 / 41 |
| MARS-AXPV | 23.7 | G | gnss-engine | 48 % | 0 (0 %) | 2.8 / 60.5 | 0 / 0 / 24 | 1 | −3 | 9 | 23 | 27 / 72 |
| MARS-AXPV | 23.7 | G | MRTKLIB (longue) | 4 % | 96 (40 %) | 8.0 / 115.0 | 16 / 2 / 24 | 8 | −83 | 3 | 55 | 21 / 310 |
| MARS-AXPV | 23.7 | E | gnss-engine | 9 % | 0 (0 %) | 4.5 / 95.5 | 19 / 0 / 24 | 3 | −28 | 5 | 33 | 36 / 84 |
| MARS-AXPV | 23.7 | E | MRTKLIB (longue) | 0 % | 0 (0 %) | 43.2 / 72.0 | 22 / 0 / 24 | 10 | 29 | 10 | 28 | 41 / 77 |
| MARS-AXPV | 23.7 | G,E | gnss-engine | 42 % | 0 (0 %) | 2.5 / 60.5 | 1 / 0 / 24 | 1 | −9 | 8 | 27 | 27 / 77 |
| MARS-AXPV | 23.7 | G,E | MRTKLIB (longue) | 0 % | 0 (0 %) | 12.0 / 12.0 | 23 / 0 / 24 | 13 | −52 | 3 | 15 | 17 / 75 |
| LROC-CHIZ | 62.8 | G | gnss-engine | 63 % | 29 (1 %) | 3.8 / 106.0 | 0 / 1 / 24 | 3 | −3 | 9 | 16 | 33 / 116 |
| LROC-CHIZ | 62.8 | G | MRTKLIB (longue) | 24 % | 15 (1 %) | 24.5 / 76.5 | 3 / 3 / 24 | 4 | −2 | 6 | 25 | 42 / 207 |
| LROC-CHIZ | 62.8 | E | gnss-engine | 9 % | 4 (1 %) | 89.0 / 105.5 | 18 / 0 / 24 | 1 | −3 | 9 | 29 | 25 / 114 |
| LROC-CHIZ | 62.8 | E | MRTKLIB (longue) | 0 % | 3 (75 %) | 72.8 / 112.0 | 22 / 1 / 24 | 10 | −148 | 10 | 35 | 21 / 188 |
| LROC-CHIZ | 62.8 | G,E | gnss-engine | 57 % | 29 (1 %) | 3.8 / 106.0 | 0 / 1 / 24 | 3 | −3 | 8 | 16 | 33 / 116 |
| LROC-CHIZ | 62.8 | G,E | MRTKLIB (longue) | 0 % | 3 (17 %) | 5.0 / 9.0 | 22 / 0 / 24 | 3 | −41 | 8 | 28 | 11 / 116 |
| BRMF-PUYV | 112.4 | G | gnss-engine | 52 % | 20 (1 %) | 13.2 / 93.0 | 0 / 3 / 24 | 4 | 2 | 9 | 23 | 31 / 125 |
| BRMF-PUYV | 112.4 | G | MRTKLIB (longue) | 0 % | 0 (0 %) | 78.5 / 113.5 | 20 / 0 / 24 | 7 | 15 | 19 | 26 | 19 / 46 |
| BRMF-PUYV | 112.4 | E | gnss-engine | 12 % | 26 (4 %) | 7.5 / 90.0 | 19 / 1 / 24 | 8 | −1 | 5 | 15 | 29 / 108 |
| BRMF-PUYV | 112.4 | E | MRTKLIB (longue) | 0 % | 0 (0 %) | 113.5 / 113.5 | 23 / 0 / 24 | 14 | −23 | 6 | 9 | 17 / 29 |
| BRMF-PUYV | 112.4 | G,E | gnss-engine | 47 % | 4 (0 %) | 15.5 / 93.0 | 0 / 1 / 24 | 3 | 2 | 8 | 21 | 30 / 106 |
| BRMF-PUYV | 112.4 | G,E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| MARS-GRAS | 137.3 | G | gnss-engine | 16 % | 4 (0 %) | 34.5 / 115.5 | 7 / 1 / 24 | 4 | −19 | 11 | 25 | 126 / 82 |
| MARS-GRAS | 137.3 | G | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| MARS-GRAS | 137.3 | E | gnss-engine | 10 % | 2 (0 %) | 44.5 / 115.5 | 18 / 1 / 24 | 4 | −13 | 6 | 11 | 54 / 127 |
| MARS-GRAS | 137.3 | E | MRTKLIB (longue) | 0 % | 4 (80 %) | 109.5 / 111.0 | 21 / 2 / 24 | 235 | 289 | 242 | 448 | 404 / 934 |
| MARS-GRAS | 137.3 | G,E | gnss-engine | 15 % | 4 (0 %) | 28.0 / 115.0 | 7 / 1 / 24 | 6 | −14 | 12 | 27 | 126 / 82 |
| MARS-GRAS | 137.3 | G,E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |

## Mode cinematique

| Paire | km | Syst. | Moteur | Fixation | Fausses fix. | 1re fix. médiane / max (min) | Sessions sans fix. / 1re fix. fausse / toutes | Biais plan | Biais haut | Disp. plan | Disp. haut | Max plan / haut |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| TLSE-TLSG | 1.3 | G | gnss-engine | 90 % | 0 (0 %) | 1.8 / 5.0 | 0 / 0 / 24 | 1 | −2 | 5 | 9 | 21 / 42 |
| TLSE-TLSG | 1.3 | G | MRTKLIB (courte) | 97 % | 0 (0 %) | 0.0 / 5.5 | 0 / 0 / 24 | 3 | −1 | 3 | 5 | 15 / 24 |
| TLSE-TLSG | 1.3 | E | gnss-engine | 14 % | 0 (0 %) | 9.5 / 97.0 | 18 / 0 / 24 | 1 | −2 | 5 | 8 | 16 / 33 |
| TLSE-TLSG | 1.3 | E | MRTKLIB (courte) | 88 % | 1 (0 %) | 0.0 / 18.5 | 0 / 0 / 24 | 4 | −2 | 3 | 5 | 168 / 1583 |
| TLSE-TLSG | 1.3 | G,E | gnss-engine | 91 % | 0 (0 %) | 1.5 / 5.0 | 0 / 0 / 24 | 1 | −2 | 5 | 9 | 21 / 42 |
| TLSE-TLSG | 1.3 | G,E | MRTKLIB (courte) | 100 % | 0 (0 %) | 0.0 / 0.0 | 0 / 0 / 24 | 3 | −2 | 2 | 4 | 11 / 19 |
| TLSE-TLMF | 8.7 | G | gnss-engine | 66 % | 0 (0 %) | 2.0 / 43.5 | 0 / 0 / 24 | 4 | −6 | 9 | 22 | 35 / 73 |
| TLSE-TLMF | 8.7 | G | MRTKLIB (courte) | 96 % | 0 (0 %) | 0.0 / 5.5 | 0 / 0 / 24 | 3 | 20 | 8 | 12 | 38 / 72 |
| TLSE-TLMF | 8.7 | E | gnss-engine | 9 % | 2 (0 %) | 25.2 / 96.5 | 18 / 0 / 24 | 6 | −20 | 9 | 24 | 28 / 112 |
| TLSE-TLMF | 8.7 | E | MRTKLIB (courte) | 89 % | 0 (0 %) | 0.0 / 25.0 | 0 / 0 / 24 | 3 | 14 | 8 | 12 | 34 / 64 |
| TLSE-TLMF | 8.7 | G,E | gnss-engine | 66 % | 0 (0 %) | 2.0 / 43.5 | 0 / 0 / 24 | 4 | −5 | 8 | 21 | 35 / 73 |
| TLSE-TLMF | 8.7 | G,E | MRTKLIB (courte) | 98 % | 0 (0 %) | 0.0 / 0.0 | 0 / 0 / 24 | 4 | 17 | 7 | 11 | 33 / 57 |
| MARS-AXPV | 23.7 | G | gnss-engine | 37 % | 95 (4 %) | 6.8 / 77.0 | 0 / 0 / 24 | 1 | −17 | 15 | 33 | 41 / 222 |
| MARS-AXPV | 23.7 | G | MRTKLIB (longue) | 2 % | 116 (92 %) | 0.8 / 60.0 | 20 / 1 / 24 | 7 | −181 | 10 | 67 | 23 / 319 |
| MARS-AXPV | 23.7 | E | gnss-engine | 6 % | 39 (12 %) | 31.8 / 99.5 | 20 / 1 / 24 | 4 | −21 | 18 | 58 | 37 / 172 |
| MARS-AXPV | 23.7 | E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| MARS-AXPV | 23.7 | G,E | gnss-engine | 36 % | 111 (5 %) | 2.8 / 102.5 | 0 / 0 / 24 | 1 | −17 | 14 | 32 | 41 / 222 |
| MARS-AXPV | 23.7 | G,E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| LROC-CHIZ | 62.8 | G | gnss-engine | 65 % | 10 (0 %) | 6.0 / 92.0 | 0 / 1 / 24 | 3 | −6 | 12 | 27 | 40 / 120 |
| LROC-CHIZ | 62.8 | G | MRTKLIB (longue) | 4 % | 11 (4 %) | 37.5 / 113.0 | 7 / 1 / 24 | 5 | −26 | 9 | 29 | 30 / 532 |
| LROC-CHIZ | 62.8 | E | gnss-engine | 0 % | 0 (0 %) | 57.2 / 109.5 | 22 / 0 / 24 | 8 | −45 | 6 | 16 | 15 / 66 |
| LROC-CHIZ | 62.8 | E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| LROC-CHIZ | 62.8 | G,E | gnss-engine | 59 % | 10 (0 %) | 4.0 / 92.0 | 0 / 1 / 24 | 2 | −5 | 11 | 28 | 40 / 120 |
| LROC-CHIZ | 62.8 | G,E | MRTKLIB (longue) | 0 % | 3 (60 %) | 8.0 / 14.5 | 22 / 1 / 24 | 5 | −105 | 6 | 16 | 8 / 117 |
| BRMF-PUYV | 112.4 | G | gnss-engine | 48 % | 99 (4 %) | 26.0 / 74.5 | 0 / 1 / 24 | 3 | 0 | 13 | 35 | 50 / 185 |
| BRMF-PUYV | 112.4 | G | MRTKLIB (longue) | 0 % | 2 (100 %) | 99.8 / 108.0 | 22 / 2 / 24 | 207 | 24 | 297 | 235 | 407 / 182 |
| BRMF-PUYV | 112.4 | E | gnss-engine | 8 % | 6 (1 %) | 25.5 / 119.5 | 19 / 0 / 24 | 9 | −22 | 11 | 33 | 51 / 129 |
| BRMF-PUYV | 112.4 | E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| BRMF-PUYV | 112.4 | G,E | gnss-engine | 44 % | 40 (2 %) | 26.0 / 74.5 | 0 / 1 / 24 | 3 | 1 | 12 | 32 | 50 / 134 |
| BRMF-PUYV | 112.4 | G,E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| MARS-GRAS | 137.3 | G | gnss-engine | 8 % | 14 (3 %) | 60.5 / 110.0 | 13 / 2 / 24 | 2 | −26 | 14 | 32 | 31 / 163 |
| MARS-GRAS | 137.3 | G | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| MARS-GRAS | 137.3 | E | gnss-engine | 7 % | 25 (6 %) | 33.5 / 83.5 | 20 / 0 / 24 | 6 | 10 | 14 | 39 | 46 / 167 |
| MARS-GRAS | 137.3 | E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
| MARS-GRAS | 137.3 | G,E | gnss-engine | 7 % | 24 (6 %) | 27.0 / 115.5 | 12 / 1 / 24 | 6 | −19 | 12 | 45 | 31 / 163 |
| MARS-GRAS | 137.3 | G,E | MRTKLIB (longue) | 0 % | 0 (—) | — / — | 24 / 0 / 24 | — | — | — | — | — / — |
