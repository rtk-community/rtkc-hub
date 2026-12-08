# Cœur réseau sur données réelles (chantier C-4, étape 3)

Commit du moteur : `870e1f3cf7137e307027331473feb84a8f788366`. 24 session(s) de 2 h, liaisons jusqu'à 150 km, masque 10°, constellations G,E.
Chaque session part à froid. Il n'y a pas de vérité : le juge est la fermeture des triangles.

## Fermeture des triangles, par étage

Une fermeture se contrôle par satellite et par époque, quand les trois côtés du triangle ont fixé ce satellite. « Non fermés » : la somme des entiers autour du triangle n'est pas celle des autres satellites, donc un entier au moins est faux ; ses corrections sont alors retirées.

« Non comparables » : les trois côtés ont un entier, mais formés de paires de fréquences différentes (Galileo E1 + E5a sur l'un, E1 + E5b sur l'autre) ; leur somme n'a pas de sens, ils ne sont ni contrôlés ni additionnés. Paire de fréquences du réseau, par constellation : E 1+5, G 1+2.

| Étage | Contrôles | Non fermés | Part qui ferme | Non comparables |
| --- | --- | --- | --- | --- |
| Voie large | 128324 | 14 | 99,989 % | 0 |
| Voie étroite | 118550 | 4 | 99,997 % | 0 |

| Triangle | Côtés (km) | Sessions | Voie large : contrôles | non fermés | non comparables | Voie étroite : contrôles | non fermés | non comparables |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| TLMF-TLSE-TLSG | 9 / 1 / 9 | 24 | 62280 | 9 | 0 | 59617 | 0 | 0 |
| AXPV-GRAS-MARS | 131 / 137 / 24 | 24 | 66044 | 5 | 0 | 58933 | 4 | 0 |

## Par liaison

Parts en satellites × époques (au-dessus du masque, deux fréquences aux deux bouts). « Relâchés » : entiers maintenus puis abandonnés par la surveillance (un entier faux, ou une mesure abîmée). « Reprises » : satellites repris après une fermeture non nulle.

| Liaison | km | Dénivelé (m) | Signaux | Dans un triangle | Sessions | Voie large | Voie étroite | Fermés | 1re voie large (min) | 1re voie étroite (min) | Sessions jamais fixées | Sauts | Relâchés (large / étroite) | Reprises |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| TLSE-TLSG | 1.3 | 2 | G 1C+2W, E 1X+5X/1C+5Q ; G 1C+2X/1C+2L, E 1X+5X/1C+5Q | oui | 24 | 77,4 % | 74,2 % | 61,8 % | 5,5 | 9,0 | 0 | 316 | 5 / 0 | 30 |
| TLMF-TLSE | 8.7 | -14 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 69,9 % | 66,9 % | 61,3 % | 5,5 | 9,0 | 0 | 337 | 23 / 9 | 30 |
| TLMF-TLSG | 9.3 | -12 | G 1C+2W, E 1C+5Q | oui | 24 | 81,0 % | 77,4 % | 62,8 % | 5,5 | 8,5 | 0 | 51 | 3 / 12 | 30 |
| AXPV-MARS | 23.7 | -168 | G 1C+2W, E 1C+5Q | oui | 24 | 81,9 % | 74,8 % | 62,3 % | 5,5 | 8,5 | 0 | 134 | 8 / 35 | 9 |
| CHIZ-LROC | 62.8 | -55 | G 1C+2W, E 1C+5Q ; G 1C+2S, E 1C+5Q | non | 24 | 68,2 % | 63,6 % | 0,0 % | 5,5 | 8,5 | 0 | 6566 | 0 / 3 | 0 |
| BRMF-PUYV | 112.4 | 453 | G 1C+2W, E 1C+5Q | non | 24 | 83,2 % | 79,2 % | 0,0 % | 5,5 | 10,0 | 0 | 143 | 8 / 7 | 0 |
| AXPV-GRAS | 131.4 | 1090 | G 1C+2W, E 1C+5Q/1X+5X | oui | 24 | 74,8 % | 70,5 % | 64,3 % | 5,5 | 10,5 | 0 | 3867 | 7 / 0 | 9 |
| GRAS-MARS | 137.3 | -1257 | G 1C+2W, E 1X+5X/1C+5Q | oui | 24 | 76,5 % | 71,0 % | 66,0 % | 5,5 | 10,5 | 0 | 3192 | 0 / 26 | 9 |

Refus de la validation de la voie étroite (nombre d'époques, par motif ; un refus n'est pas une erreur, c'est le contrôle qui attend d'être sûr) :

- TLSE-TLSG : trop peu de satellites candidats 38, taux de réussite insuffisant 21
- TLMF-TLSE : flottant incohérent avec l'entier 48, trop peu de satellites candidats 44, taux de réussite insuffisant 25, ratio insuffisant 10
- TLMF-TLSG : flottant incohérent avec l'entier 49, trop peu de satellites candidats 31, taux de réussite insuffisant 30, ratio insuffisant 9
- AXPV-MARS : flottant incohérent avec l'entier 994, ratio insuffisant 73, taux de réussite insuffisant 29, trop peu de satellites candidats 26
- CHIZ-LROC : taux de réussite insuffisant 109, flottant incohérent avec l'entier 41, trop peu de satellites candidats 27, ratio insuffisant 18
- BRMF-PUYV : taux de réussite insuffisant 157, trop peu de satellites candidats 26, ratio insuffisant 3
- AXPV-GRAS : taux de réussite insuffisant 231, trop peu de satellites candidats 31, ratio insuffisant 22, flottant incohérent avec l'entier 1
- GRAS-MARS : taux de réussite insuffisant 261, flottant incohérent avec l'entier 221, ratio insuffisant 157, trop peu de satellites candidats 25

## Par distance

| Liaisons de | Nombre | Voie large | Voie étroite | 1re voie étroite (min, médiane) | Sessions jamais fixées | Entiers de voie étroite relâchés |
| --- | --- | --- | --- | --- | --- | --- |
| 0 à 5 km | 1 | 77,4 % | 74,2 % | 9,0 | 0 sur 24 | 0 |
| 5 à 20 km | 2 | 75,4 % | 72,1 % | 8,8 | 0 sur 48 | 21 |
| 20 à 45 km | 1 | 81,9 % | 74,8 % | 8,5 | 0 sur 24 | 35 |
| 45 à 80 km | 1 | 68,2 % | 63,6 % | 8,5 | 0 sur 24 | 3 |
| 80 à 120 km | 1 | 83,2 % | 79,2 % | 10,0 | 0 sur 24 | 7 |
| plus de 120 km | 2 | 75,6 % | 70,8 % | 10,5 | 0 sur 48 | 26 |

## À savoir

- Coût : 56 µs par liaison et par époque sur cette machine (médiane des sessions).
- Calibrations d'antennes (ANTEX) appliquées à toutes les stations.
