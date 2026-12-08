# Cœur réseau sur données réelles (chantier C-4, étape 3)

Commit du moteur : `870e1f3cf7137e307027331473feb84a8f788366`. 24 session(s) de 2 h, liaisons jusqu'à 150 km, masque 10°, constellations G,E.
Chaque session part à froid. Il n'y a pas de vérité : le juge est la fermeture des triangles.

## Fermeture des triangles, par étage

Une fermeture se contrôle par satellite et par époque, quand les trois côtés du triangle ont fixé ce satellite. « Non fermés » : la somme des entiers autour du triangle n'est pas celle des autres satellites, donc un entier au moins est faux ; ses corrections sont alors retirées.

| Étage | Contrôles | Non fermés | Part qui ferme |
| --- | --- | --- | --- |
| Voie large | 374404 | 128 | 99,966 % |
| Voie étroite | 344450 | 5 | 99,999 % |

| Triangle | Côtés (km) | Sessions | Voie large : contrôles | non fermés | Voie étroite : contrôles | non fermés |
| --- | --- | --- | --- | --- | --- | --- |
| AXPV-EXL2-MARS | 42 / 24 / 24 | 24 | 3158 | 0 | 993 | 0 |
| AXPV-MARS-PALI | 24 / 45 / 44 | 24 | 74699 | 2 | 65195 | 2 |
| AGDE-MTP2-SET1 | 50 / 30 / 22 | 24 | 40563 | 41 | 38185 | 0 |
| MTP2-SET1-STMR | 30 / 59 / 50 | 24 | 38718 | 42 | 35876 | 1 |
| EXL2-MARS-PALI | 24 / 45 / 69 | 24 | 30 | 10 | 0 | 0 |
| AXPV-PALI-STMR | 44 / 33 / 74 | 24 | 59644 | 9 | 56419 | 1 |
| AGDE-SET1-STMR | 22 / 59 / 79 | 24 | 57828 | 4 | 54362 | 1 |
| AXPV-EXL2-MICH | 42 / 84 / 57 | 24 | 15 | 5 | 0 | 0 |
| AGDE-PALI-STMR | 109 / 33 / 79 | 24 | 60708 | 4 | 57435 | 0 |
| AXPV-MICH-STMR | 57 / 117 / 74 | 24 | 39041 | 11 | 35985 | 0 |

## Par liaison

Parts en satellites × époques (au-dessus du masque, deux fréquences aux deux bouts). « Relâchés » : entiers maintenus puis abandonnés par la surveillance (un entier faux, ou une mesure abîmée). « Reprises » : satellites repris après une fermeture non nulle.

| Liaison | km | Dénivelé (m) | Signaux | Dans un triangle | Sessions | Voie large | Voie étroite | Fermés | 1re voie large (min) | 1re voie étroite (min) | Sessions jamais fixées | Sauts | Relâchés (large / étroite) | Reprises |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| AGDE-SET1 | 22.3 | -8 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 72,8 % | 67,9 % | 61,8 % | 5,5 | 8,5 | 0 | 350 | 2 / 20 | 446 |
| AXPV-MARS | 23.7 | -168 | G 1C+2W, E 1C+5Q | oui | 24 | 81,8 % | 74,8 % | 69,1 % | 5,5 | 8,5 | 0 | 134 | 7 / 43 | 5 |
| EXL2-MARS | 24.1 | -9 | G 1C+5X/1C+5Q ; G 1C+2W | oui | 24 | 28,3 % | 6,4 % | 3,7 % | 12,2 | 39,2 | 18 | 151 | 4 / 3 | 347 |
| MTP2-SET1 | 29.6 | -71 | G 1C+2W, E 1X+5X ; G 1C+2W, E 1X+7X ; G 1C+2X, E 1X+7X | oui | 24 | 56,4 % | 47,6 % | 43,1 % | 5,5 | 9,0 | 1 | 121 | 5 / 24 | 1423 |
| PALI-STMR | 32.5 | -4 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 78,4 % | 74,3 % | 73,4 % | 5,5 | 9,0 | 0 | 327 | 7 / 12 | 196 |
| AXPV-EXL2 | 42.1 | -159 | G 1C+2W ; G 1C+5Q/1C+5X | oui | 24 | 34,7 % | 12,7 % | 4,1 % | 13,8 | 39,0 | 17 | 82 | 3 / 1 | 220 |
| AXPV-PALI | 44.2 | -169 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 81,3 % | 77,8 % | 72,7 % | 5,5 | 9,0 | 0 | 13 | 16 / 8 | 6 |
| MARS-PALI | 45.4 | -1 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 82,1 % | 74,4 % | 69,1 % | 5,5 | 8,5 | 0 | 130 | 2 / 43 | 10 |
| MTP2-STMR | 49.7 | -73 | G 1C+2W, E 1X+5X ; G 1C+2W, E 1X+7X ; G 1C+2X, E 1X+7X | oui | 24 | 70,8 % | 62,6 % | 39,6 % | 5,5 | 9,0 | 0 | 104 | 28 / 29 | 890 |
| AGDE-MTP2 | 49.8 | 64 | G 1C+2W, E 1X+5X ; G 1C+2W, E 1X+7X | oui | 24 | 62,4 % | 54,3 % | 42,7 % | 5,5 | 9,0 | 0 | 184 | 2 / 15 | 1256 |
| AXPV-MICH | 57.2 | 399 | G 1C+2W | oui | 24 | 81,7 % | 77,3 % | 71,9 % | 5,5 | 9,0 | 0 | 48 | 15 / 1 | 27 |
| SET1-STMR | 58.5 | -2 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 76,8 % | 71,0 % | 68,8 % | 5,5 | 9,8 | 0 | 348 | 10 / 20 | 252 |
| EXL2-PALI | 68.9 | -10 | G 1C+2X | oui | 24 | 48,8 % | 36,9 % | 0,0 % | 9,8 | 25,8 | 0 | 261 | 8 / 13 | 365 |
| AXPV-STMR | 73.9 | -173 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 80,6 % | 76,4 % | 75,0 % | 5,5 | 10,0 | 0 | 327 | 24 / 14 | 20 |
| AGDE-STMR | 79.3 | -10 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 80,6 % | 76,2 % | 75,0 % | 5,5 | 9,2 | 0 | 392 | 5 / 8 | 94 |
| EXL2-MICH | 84.1 | 557 | G 1C+2X | oui | 24 | 54,4 % | 44,6 % | 0,0 % | 9,8 | 19,5 | 1 | 279 | 3 / 9 | 240 |
| AGDE-PALI | 109.4 | -5 | G 1C+2W, E 1X+5X | oui | 24 | 80,2 % | 75,9 % | 62,3 % | 5,5 | 10,0 | 0 | 330 | 2 / 5 | 139 |
| MICH-STMR | 117.0 | -572 | G 1C+2W | oui | 24 | 83,5 % | 76,9 % | 72,1 % | 5,5 | 12,5 | 0 | 52 | 4 / 5 | 11 |

Refus de la validation de la voie étroite (nombre d'époques, par motif ; un refus n'est pas une erreur, c'est le contrôle qui attend d'être sûr) :

- AGDE-SET1 : flottant incohérent avec l'entier 73, taux de réussite insuffisant 38, trop peu de satellites candidats 38, ratio insuffisant 9
- AXPV-MARS : flottant incohérent avec l'entier 994, ratio insuffisant 64, taux de réussite insuffisant 27, trop peu de satellites candidats 26
- EXL2-MARS : trop peu de satellites candidats 1602, flottant incohérent avec l'entier 70, taux de réussite insuffisant 31, ratio insuffisant 7
- MTP2-SET1 : trop peu de satellites candidats 278, flottant incohérent avec l'entier 189, taux de réussite insuffisant 128, ratio insuffisant 40
- PALI-STMR : flottant incohérent avec l'entier 65, taux de réussite insuffisant 45, trop peu de satellites candidats 39, ratio insuffisant 7
- AXPV-EXL2 : trop peu de satellites candidats 1494, taux de réussite insuffisant 71
- AXPV-PALI : flottant incohérent avec l'entier 62, trop peu de satellites candidats 40, taux de réussite insuffisant 37, ratio insuffisant 19
- MARS-PALI : flottant incohérent avec l'entier 928, ratio insuffisant 44, taux de réussite insuffisant 35, trop peu de satellites candidats 24
- MTP2-STMR : flottant incohérent avec l'entier 121, taux de réussite insuffisant 71, trop peu de satellites candidats 57, ratio insuffisant 31
- AGDE-MTP2 : taux de réussite insuffisant 89, trop peu de satellites candidats 44, flottant incohérent avec l'entier 39, ratio insuffisant 23
- AXPV-MICH : taux de réussite insuffisant 104, trop peu de satellites candidats 34, flottant incohérent avec l'entier 34, ratio insuffisant 11
- SET1-STMR : flottant incohérent avec l'entier 306, trop peu de satellites candidats 91, taux de réussite insuffisant 70, ratio insuffisant 44
- EXL2-PALI : trop peu de satellites candidats 505, taux de réussite insuffisant 283, flottant incohérent avec l'entier 109, ratio insuffisant 29
- AXPV-STMR : flottant incohérent avec l'entier 105, taux de réussite insuffisant 85, trop peu de satellites candidats 46, ratio insuffisant 15
- AGDE-STMR : taux de réussite insuffisant 96, flottant incohérent avec l'entier 80, trop peu de satellites candidats 34, ratio insuffisant 17
- EXL2-MICH : taux de réussite insuffisant 363, trop peu de satellites candidats 304, flottant incohérent avec l'entier 81, ratio insuffisant 20
- AGDE-PALI : taux de réussite insuffisant 162, flottant incohérent avec l'entier 46, ratio insuffisant 29, trop peu de satellites candidats 24
- MICH-STMR : taux de réussite insuffisant 343, flottant incohérent avec l'entier 68, trop peu de satellites candidats 42, ratio insuffisant 26

## Par distance

| Liaisons de | Nombre | Voie large | Voie étroite | 1re voie étroite (min, médiane) | Sessions jamais fixées | Entiers de voie étroite relâchés |
| --- | --- | --- | --- | --- | --- | --- |
| 20 à 45 km | 7 | 69,9 % | 62,6 % | 9,0 | 36 sur 168 | 111 |
| 45 à 80 km | 8 | 74,0 % | 67,3 % | 9,1 | 0 sur 192 | 143 |
| 80 à 120 km | 3 | 75,1 % | 68,9 % | 12,5 | 1 sur 72 | 19 |

## À savoir

- Coût : 32 µs par liaison et par époque sur cette machine (médiane des sessions).
- Calibrations d'antennes (ANTEX) appliquées à toutes les stations.
