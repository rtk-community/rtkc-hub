# Cœur réseau sur données réelles (chantier C-4, étape 3)

Commit du moteur : `870e1f3cf7137e307027331473feb84a8f788366`. 24 session(s) de 2 h, liaisons jusqu'à 150 km, masque 10°, constellations G,E.
Chaque session part à froid. Il n'y a pas de vérité : le juge est la fermeture des triangles.

## Fermeture des triangles, par étage

Une fermeture se contrôle par satellite et par époque, quand les trois côtés du triangle ont fixé ce satellite. « Non fermés » : la somme des entiers autour du triangle n'est pas celle des autres satellites, donc un entier au moins est faux ; ses corrections sont alors retirées.

« Non comparables » : les trois côtés ont un entier, mais formés de paires de fréquences différentes (Galileo E1 + E5a sur l'un, E1 + E5b sur l'autre) ; leur somme n'a pas de sens, ils ne sont ni contrôlés ni additionnés. Paire de fréquences du réseau, par constellation : E 1+5, G 1+2.

| Étage | Contrôles | Non fermés | Part qui ferme | Non comparables |
| --- | --- | --- | --- | --- |
| Voie large | 385701 | 41 | 99,989 % | 0 |
| Voie étroite | 353973 | 5 | 99,999 % | 0 |

| Triangle | Côtés (km) | Sessions | Voie large : contrôles | non fermés | non comparables | Voie étroite : contrôles | non fermés | non comparables |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| AXPV-EXL2-MARS | 42 / 24 / 24 | 24 | 4501 | 0 | 0 | 1151 | 0 | 0 |
| AXPV-MARS-PALI | 24 / 45 / 44 | 24 | 74724 | 2 | 0 | 65210 | 2 | 0 |
| AGDE-MTP2-SET1 | 50 / 30 / 22 | 24 | 44657 | 3 | 0 | 42007 | 0 | 0 |
| MTP2-SET1-STMR | 30 / 59 / 50 | 24 | 42779 | 3 | 0 | 39688 | 1 | 0 |
| EXL2-MARS-PALI | 24 / 45 / 69 | 24 | 0 | 0 | 0 | 0 | 0 | 0 |
| AXPV-PALI-STMR | 44 / 33 / 74 | 24 | 59644 | 9 | 0 | 56419 | 1 | 0 |
| AGDE-SET1-STMR | 22 / 59 / 79 | 24 | 59619 | 9 | 0 | 56050 | 1 | 0 |
| AXPV-EXL2-MICH | 42 / 84 / 57 | 24 | 0 | 0 | 0 | 0 | 0 | 0 |
| AGDE-PALI-STMR | 109 / 33 / 79 | 24 | 60707 | 4 | 0 | 57436 | 0 | 0 |
| AXPV-MICH-STMR | 57 / 117 / 74 | 24 | 39070 | 11 | 0 | 36012 | 0 | 0 |

## Par liaison

Parts en satellites × époques (au-dessus du masque, deux fréquences aux deux bouts). « Relâchés » : entiers maintenus puis abandonnés par la surveillance (un entier faux, ou une mesure abîmée). « Reprises » : satellites repris après une fermeture non nulle.

| Liaison | km | Dénivelé (m) | Signaux | Dans un triangle | Sessions | Voie large | Voie étroite | Fermés | 1re voie large (min) | 1re voie étroite (min) | Sessions jamais fixées | Sauts | Relâchés (large / étroite) | Reprises |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| AGDE-SET1 | 22.3 | -8 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 79,1 % | 75,2 % | 63,6 % | 5,5 | 8,5 | 0 | 350 | 1 / 24 | 105 |
| AXPV-MARS | 23.7 | -168 | G 1C+2W, E 1C+5Q | oui | 24 | 81,8 % | 74,8 % | 69,2 % | 5,5 | 8,5 | 0 | 134 | 7 / 43 | 5 |
| EXL2-MARS | 24.1 | -9 | G 1C+2W | oui | 24 | 60,0 % | 16,8 % | 10,4 % | 22,0 | 45,5 | 17 | 67 | 1 / 4 | 19 |
| MTP2-SET1 | 29.6 | -71 | G 1C+2W, E 1X+5X ; G 1C+2X | oui | 24 | 76,6 % | 71,0 % | 66,9 % | 5,5 | 9,0 | 1 | 197 | 2 / 26 | 90 |
| PALI-STMR | 32.5 | -4 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 78,4 % | 74,3 % | 73,4 % | 5,5 | 9,0 | 0 | 327 | 7 / 12 | 196 |
| AXPV-EXL2 | 42.1 | -159 | G 1C+2W | oui | 24 | 58,4 % | 22,4 % | 8,3 % | 20,2 | 43,5 | 16 | 60 | 2 / 1 | 18 |
| AXPV-PALI | 44.2 | -169 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 81,3 % | 77,8 % | 72,7 % | 5,5 | 9,0 | 0 | 13 | 16 / 8 | 6 |
| MARS-PALI | 45.4 | -1 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 82,2 % | 74,6 % | 69,1 % | 5,5 | 8,5 | 0 | 130 | 2 / 43 | 6 |
| MTP2-STMR | 49.7 | -73 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 78,8 % | 73,6 % | 62,6 % | 5,5 | 9,0 | 0 | 172 | 10 / 19 | 119 |
| AGDE-MTP2 | 49.8 | 64 | G 1C+2W, E 1X+5X | oui | 24 | 81,2 % | 76,8 % | 66,8 % | 5,5 | 9,0 | 0 | 226 | 2 / 10 | 60 |
| AXPV-MICH | 57.2 | 399 | G 1C+2W | oui | 24 | 81,9 % | 77,7 % | 71,9 % | 5,5 | 9,0 | 0 | 48 | 14 / 1 | 17 |
| SET1-STMR | 58.5 | -2 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 77,9 % | 72,5 % | 71,0 % | 5,5 | 9,8 | 0 | 348 | 9 / 21 | 197 |
| EXL2-PALI | 68.9 | -10 | G 1C+2X | oui | 24 | 64,5 % | 58,2 % | 0,0 % | 9,8 | 17,8 | 0 | 264 | 6 / 18 | 48 |
| AXPV-STMR | 73.9 | -173 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 80,6 % | 76,4 % | 75,0 % | 5,5 | 10,0 | 0 | 327 | 24 / 14 | 20 |
| AGDE-STMR | 79.3 | -10 | G 1C+2W, E 1X+5X ; G 1C+2X, E 1X+5X | oui | 24 | 80,6 % | 76,2 % | 75,0 % | 5,5 | 9,2 | 0 | 392 | 5 / 8 | 94 |
| EXL2-MICH | 84.1 | 557 | G 1C+2X | oui | 24 | 63,9 % | 56,5 % | 0,0 % | 9,8 | 19,2 | 0 | 280 | 2 / 12 | 45 |
| AGDE-PALI | 109.4 | -5 | G 1C+2W, E 1X+5X | oui | 24 | 80,2 % | 75,9 % | 62,3 % | 5,5 | 10,0 | 0 | 330 | 2 / 5 | 139 |
| MICH-STMR | 117.0 | -572 | G 1C+2W | oui | 24 | 83,5 % | 76,9 % | 72,2 % | 5,5 | 12,5 | 0 | 52 | 4 / 5 | 11 |

Refus de la validation de la voie étroite (nombre d'époques, par motif ; un refus n'est pas une erreur, c'est le contrôle qui attend d'être sûr) :

- AGDE-SET1 : flottant incohérent avec l'entier 163, trop peu de satellites candidats 28, taux de réussite insuffisant 25, ratio insuffisant 16
- AXPV-MARS : flottant incohérent avec l'entier 994, ratio insuffisant 64, taux de réussite insuffisant 27, trop peu de satellites candidats 26
- EXL2-MARS : trop peu de satellites candidats 1258, flottant incohérent avec l'entier 134, taux de réussite insuffisant 32, ratio insuffisant 14
- MTP2-SET1 : trop peu de satellites candidats 304, flottant incohérent avec l'entier 108, taux de réussite insuffisant 63, ratio insuffisant 28
- PALI-STMR : flottant incohérent avec l'entier 65, taux de réussite insuffisant 45, trop peu de satellites candidats 39, ratio insuffisant 7
- AXPV-EXL2 : trop peu de satellites candidats 1538, taux de réussite insuffisant 70
- AXPV-PALI : flottant incohérent avec l'entier 62, trop peu de satellites candidats 40, taux de réussite insuffisant 37, ratio insuffisant 19
- MARS-PALI : flottant incohérent avec l'entier 928, ratio insuffisant 44, taux de réussite insuffisant 35, trop peu de satellites candidats 24
- MTP2-STMR : flottant incohérent avec l'entier 139, taux de réussite insuffisant 109, trop peu de satellites candidats 55, ratio insuffisant 26
- AGDE-MTP2 : taux de réussite insuffisant 88, trop peu de satellites candidats 54, flottant incohérent avec l'entier 20, ratio insuffisant 17
- AXPV-MICH : taux de réussite insuffisant 104, trop peu de satellites candidats 34, flottant incohérent avec l'entier 28, ratio insuffisant 11
- SET1-STMR : flottant incohérent avec l'entier 307, taux de réussite insuffisant 74, trop peu de satellites candidats 68, ratio insuffisant 41
- EXL2-PALI : taux de réussite insuffisant 216, trop peu de satellites candidats 183, flottant incohérent avec l'entier 98, ratio insuffisant 29
- AXPV-STMR : flottant incohérent avec l'entier 105, taux de réussite insuffisant 85, trop peu de satellites candidats 46, ratio insuffisant 15
- AGDE-STMR : taux de réussite insuffisant 96, flottant incohérent avec l'entier 80, trop peu de satellites candidats 34, ratio insuffisant 17
- EXL2-MICH : taux de réussite insuffisant 337, trop peu de satellites candidats 225, flottant incohérent avec l'entier 97, ratio insuffisant 24
- AGDE-PALI : taux de réussite insuffisant 162, flottant incohérent avec l'entier 46, ratio insuffisant 29, trop peu de satellites candidats 24
- MICH-STMR : taux de réussite insuffisant 343, flottant incohérent avec l'entier 68, trop peu de satellites candidats 42, ratio insuffisant 26

## Par distance

| Liaisons de | Nombre | Voie large | Voie étroite | 1re voie étroite (min, médiane) | Sessions jamais fixées | Entiers de voie étroite relâchés |
| --- | --- | --- | --- | --- | --- | --- |
| 20 à 45 km | 7 | 78,5 % | 71,9 % | 9,0 | 34 sur 168 | 118 |
| 45 à 80 km | 8 | 79,2 % | 73,9 % | 9,1 | 0 sur 192 | 134 |
| 80 à 120 km | 3 | 77,3 % | 71,7 % | 12,5 | 0 sur 72 | 22 |

## À savoir

- Coût : 28 µs par liaison et par époque sur cette machine (médiane des sessions).
- Calibrations d'antennes (ANTEX) appliquées à toutes les stations.
