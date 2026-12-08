# Toutes les fausses fixations, épisode par épisode

Annexe de `resultats-2.md`. Une **fausse fixation** est une époque fixée fausse de plus de 5 cm en plan ou de
10 cm en hauteur ; un **épisode** est une suite de telles époques du même rover sur la même voie, sans trou de
plus d'une minute. « Début » : secondes depuis le début de la fenêtre notée d'une heure. « Au même moment,
aussi en » : les autres voies où le même rover se trompe au même instant (l'erreur n'est alors pas propre à
la voie). Listes produites par `reel/episodes.py --liste`.

Passages sans panne. Les passages de SET1 sont ceux du rejeu avec sa hauteur d'antenne ignorée
(`resultats-2.md` § 3.1) : SET1 n'a alors aucun épisode.

## 1. Languedoc, cinq jours, premier rover d'évaluation (345 épisodes, toutes voies)

| Jour | Fenêtre | Passage | Rover | Tranche (km) | Voie | Début (s) | Durée (s) | Époques | Erreur max plan / hauteur (cm) | Au même moment, aussi en |
|---|---|---|---|---|---|---:|---:|---:|---:|---|
| 2026-10-27 | h04 | gps-est | FLRC | 20–30 | vbs+ | 3039 | 1 | 1 | 1.3 / 10.1 | – |
| 2026-10-27 | h04 | gps-nord | MEND | 40–50 | base | 3015 | 2 | 2 | 1.6 / 10.5 | vbs, vbs+, vrs |
| 2026-10-27 | h04 | gps-nord | MEND | 40–50 | vbs | 3015 | 2 | 2 | 1.6 / 10.5 | base, vbs+, vrs |
| 2026-10-27 | h04 | gps-nord | MEND | 40–50 | vbs+ | 3015 | 2 | 2 | 1.6 / 10.5 | base, vbs, vrs |
| 2026-10-27 | h04 | gps-nord | MEND | 40–50 | vrs | 3015 | 2 | 2 | 1.6 / 10.5 | base, vbs, vbs+ |
| 2026-10-27 | h04 | gps-ouest | LEZI | 20–30 | base | 980 | 35 | 29 | 1.7 / 11.1 | vbs, vrs |
| 2026-10-27 | h04 | gps-ouest | LEZI | 20–30 | vbs | 980 | 35 | 29 | 1.7 / 11.1 | base, vrs |
| 2026-10-27 | h04 | gps-ouest | LEZI | 20–30 | vrs | 980 | 35 | 29 | 1.7 / 11.1 | base, vbs |
| 2026-10-27 | h04 | gps-ouest | NARB | 20–30 | base | 388 | 72 | 72 | 6.4 / 7.0 | vbs, vrs |
| 2026-10-27 | h04 | gps-ouest | NARB | 20–30 | vbs | 388 | 72 | 72 | 6.4 / 7.0 | base, vrs |
| 2026-10-27 | h04 | gps-ouest | NARB | 20–30 | vrs | 388 | 72 | 72 | 6.4 / 7.0 | base, vbs |
| 2026-10-27 | h04 | jk-MTP2 | MTP2 | 40–50 | base | 3519 | 2 | 2 | 0.4 / 10.2 | vbs, vbs+, vrs |
| 2026-10-27 | h04 | jk-MTP2 | MTP2 | 40–50 | vbs | 3519 | 2 | 2 | 0.4 / 10.2 | base, vbs+, vrs |
| 2026-10-27 | h04 | jk-MTP2 | MTP2 | 40–50 | vbs+ | 3519 | 6 | 3 | 0.5 / 10.4 | base, vbs, vrs |
| 2026-10-27 | h04 | jk-MTP2 | MTP2 | 40–50 | vrs | 3519 | 2 | 2 | 0.4 / 10.2 | base, vbs, vbs+ |
| 2026-10-27 | h04 | jk-STMR | STMR | 40–50 | base | 3519 | 6 | 3 | 0.6 / 10.5 | vbs, vrs |
| 2026-10-27 | h04 | jk-STMR | STMR | 40–50 | vbs | 3519 | 6 | 3 | 0.6 / 10.5 | base, vrs |
| 2026-10-27 | h04 | jk-STMR | STMR | 40–50 | vrs | 3519 | 6 | 3 | 0.6 / 10.5 | base, vbs |
| 2026-10-27 | h08 | gps-est | FLRC | 20–30 | vbs+ | 756 | 1 | 1 | 0.9 / 10.0 | – |
| 2026-10-27 | h08 | gps-est | FLRC | 20–30 | vbs+ | 1223 | 35 | 16 | 0.7 / 10.7 | – |
| 2026-10-27 | h08 | gps-ouest | PZNA | 15–20 | base | 3509 | 1 | 1 | 0.7 / 10.0 | – |
| 2026-10-27 | h12 | gps-est | YSCN | 5–10 | base | 562 | 38 | 38 | 6.1 / 6.7 | – |
| 2026-10-27 | h12 | gps-est | AVGN | 50–75 | base | 2414 | 9 | 9 | 14.0 / 4.5 | vbs, vrs |
| 2026-10-27 | h12 | gps-est | AVGN | 50–75 | vbs | 2414 | 9 | 9 | 14.0 / 4.5 | base, vrs |
| 2026-10-27 | h12 | gps-est | AVGN | 50–75 | vrs | 2414 | 9 | 9 | 14.0 / 4.5 | base, vbs |
| 2026-10-27 | h16 | gps-est | LESA | 20–30 | vbs+ | 3332 | 58 | 48 | 7.8 / 13.8 | – |
| 2026-10-27 | h16 | gps-est | FLRC | 20–30 | vbs+ | 3023 | 8 | 8 | 1.1 / 11.6 | – |
| 2026-10-27 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 2307 | 1 | 1 | 0.8 / 10.1 | – |
| 2026-10-27 | h16 | gps-ouest | SAFQ | 20–30 | base | 1240 | 27 | 26 | 1.6 / 11.4 | vbs, vrs |
| 2026-10-27 | h16 | gps-ouest | SAFQ | 20–30 | vbs | 1240 | 27 | 26 | 1.6 / 11.4 | base, vrs |
| 2026-10-27 | h16 | gps-ouest | SAFQ | 20–30 | vrs | 1240 | 27 | 26 | 1.6 / 11.4 | base, vbs |
| 2026-10-27 | h16 | gps-ouest | PAYR | 30–40 | base | 2419 | 4 | 4 | 5.8 / 11.9 | vbs, vbs+, vrs |
| 2026-10-27 | h16 | gps-ouest | PAYR | 30–40 | vbs | 2419 | 4 | 4 | 5.8 / 11.9 | base, vbs+, vrs |
| 2026-10-27 | h16 | gps-ouest | PAYR | 30–40 | vbs+ | 2419 | 4 | 4 | 5.8 / 11.9 | base, vbs, vrs |
| 2026-10-27 | h16 | gps-ouest | PAYR | 30–40 | vrs | 2419 | 4 | 4 | 5.8 / 11.9 | base, vbs, vbs+ |
| 2026-10-27 | h20 | gps-est | SGIL | 20–30 | vbs+ | 908 | 100 | 82 | 36.7 / 39.1 | – |
| 2026-10-27 | h20 | gps-est | FLRC | 20–30 | vbs+ | 285 | 22 | 22 | 1.3 / 13.2 | – |
| 2026-10-27 | h20 | gps-est | FLRC | 20–30 | vbs+ | 638 | 17 | 17 | 2.4 / 13.0 | – |
| 2026-10-27 | h20 | gps-ouest | LEZI | 20–30 | vbs+ | 3409 | 34 | 17 | 2.1 / 10.9 | – |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | base | 2430 | 136 | 58 | 2.5 / 11.2 | vbs, vbs+, vrs |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | vbs | 2430 | 136 | 58 | 2.5 / 11.2 | base, vbs+, vrs |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 2274 | 96 | 64 | 2.4 / 13.3 | – |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 2511 | 44 | 26 | 2.2 / 10.7 | base, vbs, vrs |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | vrs | 2430 | 136 | 58 | 2.5 / 11.2 | base, vbs, vbs+ |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2716 | 15 | 2 | 1.9 / 10.1 | – |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2946 | 1 | 1 | 1.7 / 10.1 | – |
| 2026-10-27 | h20 | jk-STMR | STMR | 40–50 | vbs+ | 2939 | 7 | 7 | 1.1 / 11.6 | – |
| 2026-10-30 | h00 | gps-est | LESA | 20–30 | base | 3126 | 35 | 24 | 0.5 / 10.6 | vbs, vrs |
| 2026-10-30 | h00 | gps-est | LESA | 20–30 | vbs | 3126 | 35 | 24 | 0.5 / 10.6 | base, vrs |
| 2026-10-30 | h00 | gps-est | LESA | 20–30 | vrs | 3126 | 35 | 24 | 0.5 / 10.6 | base, vbs |
| 2026-10-30 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 3481 | 77 | 41 | 2.0 / 11.1 | – |
| 2026-10-30 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 2809 | 162 | 162 | 4.5 / 12.3 | – |
| 2026-10-30 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 3096 | 42 | 23 | 2.4 / 10.9 | – |
| 2026-10-30 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 3217 | 347 | 198 | 2.4 / 12.1 | – |
| 2026-10-30 | h04 | gps-est | FLRC | 20–30 | base | 880 | 4 | 2 | 1.7 / 10.2 | vbs, vrs |
| 2026-10-30 | h04 | gps-est | FLRC | 20–30 | vbs | 880 | 4 | 2 | 1.7 / 10.2 | base, vrs |
| 2026-10-30 | h04 | gps-est | FLRC | 20–30 | vrs | 880 | 4 | 2 | 1.7 / 10.2 | base, vbs |
| 2026-10-30 | h08 | gps-ouest | PZNA | 15–20 | base | 2587 | 216 | 204 | 2.4 / 11.9 | – |
| 2026-10-30 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 1850 | 85 | 44 | 1.4 / 10.7 | – |
| 2026-10-30 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 2004 | 38 | 18 | 1.5 / 10.6 | – |
| 2026-10-30 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 2137 | 3 | 2 | 1.0 / 10.2 | – |
| 2026-10-30 | h12 | gps-est | AVGN | 50–75 | base | 17 | 1 | 1 | 19.3 / 16.2 | vbs, vrs |
| 2026-10-30 | h12 | gps-est | AVGN | 50–75 | vbs | 17 | 1 | 1 | 19.3 / 16.2 | base, vrs |
| 2026-10-30 | h12 | gps-est | AVGN | 50–75 | vrs | 17 | 1 | 1 | 19.3 / 16.2 | base, vbs |
| 2026-10-30 | h12 | gps-ouest | TRMO | 50–75 | base | 19 | 3 | 3 | 17.8 / 7.0 | vbs, vrs |
| 2026-10-30 | h12 | gps-ouest | TRMO | 50–75 | vbs | 19 | 3 | 3 | 17.8 / 7.0 | base, vrs |
| 2026-10-30 | h12 | gps-ouest | TRMO | 50–75 | vrs | 19 | 3 | 3 | 17.8 / 7.0 | base, vbs |
| 2026-10-30 | h16 | gal-cote | PALI | 30–40 | vbs+ | 3391 | 44 | 5 | 1.4 / 10.3 | – |
| 2026-10-30 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 3464 | 13 | 4 | 6.5 / 11.4 | – |
| 2026-10-30 | h16 | gps-ouest | TRMO | 50–75 | base | 35 | 16 | 16 | 2.4 / 13.2 | vbs, vrs |
| 2026-10-30 | h16 | gps-ouest | TRMO | 50–75 | vbs | 35 | 16 | 16 | 2.4 / 13.2 | base, vrs |
| 2026-10-30 | h16 | gps-ouest | TRMO | 50–75 | vrs | 35 | 16 | 16 | 2.4 / 13.2 | base, vbs |
| 2026-10-30 | h16 | gps-ouest | PERP | 75–100 | base | 22 | 6 | 6 | 7.3 / 3.4 | vbs, vrs |
| 2026-10-30 | h16 | gps-ouest | PERP | 75–100 | base | 2421 | 38 | 34 | 6.4 / 4.6 | vbs, vrs |
| 2026-10-30 | h16 | gps-ouest | PERP | 75–100 | vbs | 22 | 6 | 6 | 7.3 / 3.4 | base, vrs |
| 2026-10-30 | h16 | gps-ouest | PERP | 75–100 | vbs | 2421 | 38 | 34 | 6.4 / 4.6 | base, vrs |
| 2026-10-30 | h16 | gps-ouest | PERP | 75–100 | vrs | 22 | 6 | 6 | 7.3 / 3.4 | base, vbs |
| 2026-10-30 | h16 | gps-ouest | PERP | 75–100 | vrs | 2421 | 38 | 34 | 6.4 / 4.6 | base, vbs |
| 2026-10-30 | h20 | gps-ouest | SAFQ | 20–30 | base | 1832 | 1 | 1 | 1.4 / 10.1 | vbs, vrs |
| 2026-10-30 | h20 | gps-ouest | SAFQ | 20–30 | vbs | 1832 | 1 | 1 | 1.4 / 10.1 | base, vrs |
| 2026-10-30 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 3473 | 109 | 109 | 11.6 / 19.6 | – |
| 2026-10-30 | h20 | gps-ouest | SAFQ | 20–30 | vrs | 1832 | 1 | 1 | 1.4 / 10.1 | base, vbs |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vbs | 2577 | 1 | 1 | 1.1 / 10.0 | vbs+, vrs |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2577 | 1 | 1 | 1.1 / 10.0 | vbs, vrs |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vrs | 2577 | 1 | 1 | 1.1 / 10.0 | vbs, vbs+ |
| 2026-10-31 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 2668 | 56 | 36 | 3.1 / 11.2 | – |
| 2026-10-31 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 3235 | 119 | 55 | 1.6 / 11.2 | – |
| 2026-10-31 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 3537 | 16 | 6 | 1.7 / 10.2 | – |
| 2026-10-31 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 3039 | 312 | 214 | 2.0 / 12.8 | – |
| 2026-10-31 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 3440 | 160 | 128 | 3.0 / 13.3 | – |
| 2026-10-31 | h00 | gps-ouest | PERP | 75–100 | base | 20 | 8 | 8 | 9.4 / 9.9 | vbs, vrs |
| 2026-10-31 | h00 | gps-ouest | PERP | 75–100 | vbs | 20 | 8 | 8 | 9.4 / 9.9 | base, vrs |
| 2026-10-31 | h00 | gps-ouest | PERP | 75–100 | vrs | 20 | 8 | 8 | 9.4 / 9.9 | base, vbs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | base | 102 | 169 | 48 | 2.1 / 11.1 | vbs, vbs+, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | base | 589 | 1 | 1 | 1.9 / 10.0 | vbs, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | base | 652 | 101 | 54 | 2.1 / 11.2 | vbs, vbs+, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vbs | 102 | 169 | 48 | 2.1 / 11.1 | base, vbs+, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vbs | 589 | 1 | 1 | 1.9 / 10.0 | base, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vbs | 652 | 101 | 54 | 2.1 / 11.2 | base, vbs+, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vbs+ | 102 | 139 | 44 | 2.1 / 11.1 | base, vbs, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vbs+ | 652 | 101 | 54 | 2.1 / 11.2 | base, vbs, vrs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vrs | 102 | 169 | 48 | 2.1 / 11.1 | base, vbs, vbs+ |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vrs | 589 | 1 | 1 | 1.9 / 10.0 | base, vbs |
| 2026-10-31 | h04 | gps-est | FLRC | 20–30 | vrs | 652 | 101 | 54 | 2.1 / 11.2 | base, vbs, vbs+ |
| 2026-10-31 | h04 | gps-ouest | SAFQ | 20–30 | vbs+ | 2254 | 114 | 79 | 1.3 / 11.7 | – |
| 2026-10-31 | h04 | gps-ouest | PAYR | 30–40 | base | 2059 | 30 | 22 | 1.4 / 11.2 | vbs, vrs |
| 2026-10-31 | h04 | gps-ouest | PAYR | 30–40 | vbs | 2059 | 30 | 22 | 1.4 / 11.2 | base, vrs |
| 2026-10-31 | h04 | gps-ouest | PAYR | 30–40 | vrs | 2059 | 30 | 22 | 1.4 / 11.2 | base, vbs |
| 2026-10-31 | h08 | gps-est | YSCN | 5–10 | base | 2206 | 1 | 1 | 5.0 / 5.9 | vbs, vbs+, vrs |
| 2026-10-31 | h08 | gps-est | YSCN | 5–10 | vbs | 2206 | 1 | 1 | 5.0 / 5.9 | base, vbs+, vrs |
| 2026-10-31 | h08 | gps-est | YSCN | 5–10 | vbs+ | 2206 | 1 | 1 | 5.0 / 5.8 | base, vbs, vrs |
| 2026-10-31 | h08 | gps-est | YSCN | 5–10 | vrs | 2206 | 1 | 1 | 5.0 / 5.9 | base, vbs, vbs+ |
| 2026-10-31 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 830 | 45 | 39 | 1.2 / 12.4 | – |
| 2026-10-31 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 1226 | 37 | 26 | 1.0 / 11.7 | – |
| 2026-10-31 | h08 | jk-HOLA | HOLA | 30–40 | vbs+ | 620 | 1 | 1 | 3.0 / 14.6 | – |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | base | 980 | 11 | 11 | 2.3 / 14.4 | vbs, vbs+, vrs |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | base | 1075 | 18 | 18 | 2.1 / 13.7 | vbs, vbs+, vrs |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | vbs | 980 | 11 | 11 | 2.3 / 14.4 | base, vbs+, vrs |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | vbs | 1075 | 18 | 18 | 2.1 / 13.7 | base, vbs+, vrs |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | vbs+ | 980 | 11 | 11 | 2.3 / 14.4 | base, vbs, vrs |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | vbs+ | 1074 | 19 | 19 | 2.1 / 13.7 | base, vbs, vrs |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | vrs | 980 | 11 | 11 | 2.3 / 14.4 | base, vbs, vbs+ |
| 2026-10-31 | h12 | gps-ouest | LEZI | 20–30 | vrs | 1075 | 18 | 18 | 2.1 / 13.7 | base, vbs, vbs+ |
| 2026-10-31 | h12 | gps-ouest | PERP | 75–100 | base | 2409 | 3 | 3 | 23.4 / 17.6 | vbs, vrs |
| 2026-10-31 | h12 | gps-ouest | PERP | 75–100 | vbs | 2409 | 3 | 3 | 23.4 / 17.6 | base, vrs |
| 2026-10-31 | h12 | gps-ouest | PERP | 75–100 | vrs | 2409 | 3 | 3 | 23.4 / 17.6 | base, vbs |
| 2026-10-31 | h16 | gps-est | LESA | 20–30 | base | 3449 | 51 | 32 | 2.0 / 11.1 | vbs, vrs |
| 2026-10-31 | h16 | gps-est | LESA | 20–30 | base | 3562 | 1 | 1 | 1.7 / 10.0 | vbs, vrs |
| 2026-10-31 | h16 | gps-est | LESA | 20–30 | vbs | 3449 | 51 | 32 | 2.0 / 11.1 | base, vrs |
| 2026-10-31 | h16 | gps-est | LESA | 20–30 | vbs | 3562 | 1 | 1 | 1.7 / 10.0 | base, vrs |
| 2026-10-31 | h16 | gps-est | LESA | 20–30 | vrs | 3449 | 51 | 32 | 2.0 / 11.1 | base, vbs |
| 2026-10-31 | h16 | gps-est | LESA | 20–30 | vrs | 3562 | 1 | 1 | 1.7 / 10.0 | base, vbs |
| 2026-10-31 | h16 | gps-est | GAJN | 40–50 | base | 3020 | 3 | 3 | 5.7 / 1.0 | vbs, vbs+, vrs |
| 2026-10-31 | h16 | gps-est | GAJN | 40–50 | vbs | 3020 | 3 | 3 | 5.7 / 1.0 | base, vbs+, vrs |
| 2026-10-31 | h16 | gps-est | GAJN | 40–50 | vbs+ | 3020 | 3 | 3 | 5.7 / 1.0 | base, vbs, vrs |
| 2026-10-31 | h16 | gps-est | GAJN | 40–50 | vrs | 3020 | 3 | 3 | 5.7 / 1.0 | base, vbs, vbs+ |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | base | 56 | 79 | 58 | 1.8 / 11.8 | vbs, vbs+, vrs |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vbs | 56 | 79 | 58 | 1.8 / 11.8 | base, vbs+, vrs |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 56 | 79 | 57 | 1.8 / 11.8 | base, vbs, vrs |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vrs | 56 | 79 | 58 | 1.8 / 11.8 | base, vbs, vbs+ |
| 2026-10-31 | h20 | gal-cote | PALI | 30–40 | vbs+ | 2879 | 24 | 3 | 0.9 / 10.4 | – |
| 2026-10-31 | h20 | gps-ouest | PERP | 75–100 | base | 18 | 21 | 15 | 8.0 / 7.1 | vbs, vrs |
| 2026-10-31 | h20 | gps-ouest | PERP | 75–100 | vbs | 18 | 21 | 15 | 8.0 / 7.1 | base, vrs |
| 2026-10-31 | h20 | gps-ouest | PERP | 75–100 | vrs | 18 | 21 | 15 | 8.0 / 7.1 | base, vbs |
| 2026-11-16 | h00 | gps-nord | MEND | 40–50 | base | 164 | 36 | 36 | 10.1 / 5.3 | vbs, vbs+, vrs |
| 2026-11-16 | h00 | gps-nord | MEND | 40–50 | vbs | 164 | 36 | 36 | 10.1 / 5.3 | base, vbs+, vrs |
| 2026-11-16 | h00 | gps-nord | MEND | 40–50 | vbs+ | 163 | 37 | 37 | 10.1 / 5.3 | base, vbs, vrs |
| 2026-11-16 | h00 | gps-nord | MEND | 40–50 | vrs | 164 | 36 | 36 | 10.1 / 5.3 | base, vbs, vbs+ |
| 2026-11-16 | h00 | gps-ouest | LEZI | 20–30 | base | 2422 | 12 | 10 | 3.5 / 11.2 | vbs, vbs+, vrs |
| 2026-11-16 | h00 | gps-ouest | LEZI | 20–30 | vbs | 2422 | 12 | 10 | 3.5 / 11.2 | base, vbs+, vrs |
| 2026-11-16 | h00 | gps-ouest | LEZI | 20–30 | vbs+ | 2422 | 12 | 10 | 3.5 / 11.1 | base, vbs, vrs |
| 2026-11-16 | h00 | gps-ouest | LEZI | 20–30 | vrs | 2422 | 12 | 10 | 3.5 / 11.2 | base, vbs, vbs+ |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | base | 1854 | 237 | 213 | 3.1 / 12.6 | vbs, vbs+, vrs |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vbs | 1854 | 237 | 213 | 3.1 / 12.6 | base, vbs+, vrs |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 410 | 24 | 20 | 3.3 / 12.0 | – |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 497 | 62 | 21 | 2.9 / 11.0 | – |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 2019 | 55 | 7 | 2.7 / 10.3 | base, vbs, vrs |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 2587 | 53 | 45 | 2.1 / 11.8 | – |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vrs | 1854 | 237 | 213 | 3.1 / 12.6 | base, vbs, vbs+ |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | base | 1840 | 185 | 168 | 4.8 / 17.2 | vbs, vbs+, vrs |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vbs | 1840 | 185 | 168 | 4.8 / 17.2 | base, vbs+, vrs |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 410 | 121 | 121 | 4.6 / 15.4 | – |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 1858 | 4 | 4 | 2.5 / 11.2 | base, vbs, vrs |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 1955 | 2 | 2 | 5.0 / 14.7 | base, vbs, vrs |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 2587 | 105 | 56 | 4.0 / 13.5 | – |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vrs | 1840 | 185 | 168 | 4.8 / 17.2 | base, vbs, vbs+ |
| 2026-11-16 | h00 | gps-ouest | PAYR | 30–40 | vbs+ | 560 | 3 | 2 | 2.0 / 10.3 | – |
| 2026-11-16 | h00 | gps-ouest | TRMO | 50–75 | base | 1224 | 1 | 1 | 5.0 / 5.4 | vbs, vrs |
| 2026-11-16 | h00 | gps-ouest | TRMO | 50–75 | base | 2426 | 20 | 13 | 5.7 / 13.6 | vbs, vrs |
| 2026-11-16 | h00 | gps-ouest | TRMO | 50–75 | vbs | 1224 | 1 | 1 | 5.0 / 5.4 | base, vrs |
| 2026-11-16 | h00 | gps-ouest | TRMO | 50–75 | vbs | 2426 | 20 | 13 | 5.7 / 13.6 | base, vrs |
| 2026-11-16 | h00 | gps-ouest | TRMO | 50–75 | vrs | 1224 | 1 | 1 | 5.0 / 5.4 | base, vbs |
| 2026-11-16 | h00 | gps-ouest | TRMO | 50–75 | vrs | 2426 | 20 | 13 | 5.7 / 13.6 | base, vbs |
| 2026-11-16 | h00 | gps-ouest | PERP | 75–100 | base | 22 | 1 | 1 | 6.7 / 1.2 | vbs, vrs |
| 2026-11-16 | h00 | gps-ouest | PERP | 75–100 | vbs | 22 | 1 | 1 | 6.7 / 1.2 | base, vrs |
| 2026-11-16 | h00 | gps-ouest | PERP | 75–100 | vrs | 22 | 1 | 1 | 6.7 / 1.2 | base, vbs |
| 2026-11-16 | h00 | jk-STMR | STMR | 40–50 | vbs+ | 2781 | 17 | 10 | 1.5 / 10.8 | – |
| 2026-11-16 | h04 | gps-est | AVGN | 50–75 | base | 2426 | 1 | 1 | 20.5 / 3.2 | vbs, vrs |
| 2026-11-16 | h04 | gps-est | AVGN | 50–75 | vbs | 2426 | 1 | 1 | 20.5 / 3.2 | base, vrs |
| 2026-11-16 | h04 | gps-est | AVGN | 50–75 | vrs | 2426 | 1 | 1 | 20.5 / 3.2 | base, vbs |
| 2026-11-16 | h04 | gps-ouest | PZNA | 15–20 | base | 3023 | 2 | 2 | 6.1 / 4.8 | – |
| 2026-11-16 | h08 | gps-est | FLRC | 20–30 | base | 3498 | 58 | 7 | 0.8 / 10.9 | vbs, vbs+, vrs |
| 2026-11-16 | h08 | gps-est | FLRC | 20–30 | vbs | 3498 | 58 | 7 | 0.8 / 10.9 | base, vbs+, vrs |
| 2026-11-16 | h08 | gps-est | FLRC | 20–30 | vbs+ | 3498 | 58 | 7 | 0.8 / 10.9 | base, vbs, vrs |
| 2026-11-16 | h08 | gps-est | FLRC | 20–30 | vrs | 3498 | 58 | 7 | 0.8 / 10.9 | base, vbs, vbs+ |
| 2026-11-16 | h08 | gps-ouest | PAYR | 30–40 | base | 3378 | 1 | 1 | 0.7 / 10.1 | vbs, vbs+, vrs |
| 2026-11-16 | h08 | gps-ouest | PAYR | 30–40 | vbs | 3378 | 1 | 1 | 0.7 / 10.1 | base, vbs+, vrs |
| 2026-11-16 | h08 | gps-ouest | PAYR | 30–40 | vbs+ | 3378 | 1 | 1 | 0.7 / 10.1 | base, vbs, vrs |
| 2026-11-16 | h08 | gps-ouest | PAYR | 30–40 | vrs | 3378 | 1 | 1 | 0.7 / 10.1 | base, vbs, vbs+ |
| 2026-11-16 | h12 | gps-ouest | SAFF | 20–30 | base | 157 | 443 | 424 | 2.0 / 13.3 | vbs, vbs+, vrs |
| 2026-11-16 | h12 | gps-ouest | SAFF | 20–30 | vbs | 157 | 443 | 424 | 2.0 / 13.3 | base, vbs+, vrs |
| 2026-11-16 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 157 | 30 | 13 | 1.2 / 10.5 | base, vbs, vrs |
| 2026-11-16 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 378 | 124 | 91 | 1.4 / 11.5 | base, vbs, vrs |
| 2026-11-16 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 688 | 11 | 3 | 0.8 / 10.2 | – |
| 2026-11-16 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 876 | 1 | 1 | 0.9 / 10.0 | – |
| 2026-11-16 | h12 | gps-ouest | SAFF | 20–30 | vrs | 157 | 443 | 424 | 2.0 / 13.3 | base, vbs, vbs+ |
| 2026-11-16 | h16 | gal-cote | AGDS | 0–5 | vbs | 2032 | 23 | 4 | 5.4 / 4.4 | vrs |
| 2026-11-16 | h16 | gal-cote | AGDS | 0–5 | vrs | 2032 | 23 | 4 | 5.4 / 4.5 | vbs |
| 2026-11-16 | h16 | gps-est | LESA | 20–30 | base | 277 | 320 | 267 | 1.5 / 13.5 | vbs, vbs+, vrs |
| 2026-11-16 | h16 | gps-est | LESA | 20–30 | vbs | 277 | 320 | 267 | 1.5 / 13.5 | base, vbs+, vrs |
| 2026-11-16 | h16 | gps-est | LESA | 20–30 | vbs+ | 226 | 111 | 47 | 1.5 / 11.5 | base, vbs, vrs |
| 2026-11-16 | h16 | gps-est | LESA | 20–30 | vrs | 277 | 320 | 267 | 1.5 / 13.5 | base, vbs, vbs+ |
| 2026-11-16 | h16 | gps-est | AVGN | 50–75 | base | 616 | 3 | 3 | 2.4 / 11.2 | vbs, vrs |
| 2026-11-16 | h16 | gps-est | AVGN | 50–75 | vbs | 616 | 3 | 3 | 2.4 / 11.2 | base, vrs |
| 2026-11-16 | h16 | gps-est | AVGN | 50–75 | vrs | 616 | 3 | 3 | 2.4 / 11.2 | base, vbs |
| 2026-11-16 | h16 | gps-ouest | PZNA | 15–20 | vbs+ | 2875 | 30 | 30 | 139.3 / 321.3 | – |
| 2026-11-16 | h16 | gps-ouest | SAFQ | 20–30 | base | 1712 | 42 | 25 | 6.2 / 3.0 | vbs, vrs |
| 2026-11-16 | h16 | gps-ouest | SAFQ | 20–30 | vbs | 1712 | 42 | 25 | 6.2 / 3.0 | base, vrs |
| 2026-11-16 | h16 | gps-ouest | SAFQ | 20–30 | vrs | 1712 | 42 | 25 | 6.2 / 3.0 | base, vbs |
| 2026-11-16 | h16 | gps-ouest | PERP | 75–100 | base | 1829 | 3 | 3 | 7.4 / 12.5 | vbs, vrs |
| 2026-11-16 | h16 | gps-ouest | PERP | 75–100 | vbs | 1829 | 3 | 3 | 7.4 / 12.5 | base, vrs |
| 2026-11-16 | h16 | gps-ouest | PERP | 75–100 | vrs | 1829 | 3 | 3 | 7.4 / 12.5 | base, vbs |
| 2026-11-16 | h20 | gps-est | LESA | 20–30 | base | 2588 | 95 | 77 | 3.2 / 12.7 | vbs, vrs |
| 2026-11-16 | h20 | gps-est | LESA | 20–30 | vbs | 2588 | 95 | 77 | 3.2 / 12.7 | base, vrs |
| 2026-11-16 | h20 | gps-est | LESA | 20–30 | vrs | 2588 | 95 | 77 | 3.2 / 12.7 | base, vbs |
| 2026-11-16 | h20 | gps-est | GAJN | 40–50 | vbs+ | 3181 | 6 | 6 | 116.9 / 50.6 | – |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | base | 2076 | 41 | 41 | 19.9 / 2.2 | vbs, vrs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | base | 2201 | 4 | 4 | 18.9 / 2.3 | vbs, vrs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | base | 2293 | 77 | 77 | 19.7 / 2.0 | vbs, vrs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | vbs | 2076 | 41 | 41 | 19.9 / 2.2 | base, vrs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | vbs | 2201 | 4 | 4 | 18.9 / 2.3 | base, vrs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | vbs | 2293 | 77 | 77 | 19.7 / 2.0 | base, vrs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | vrs | 2076 | 41 | 41 | 19.9 / 2.2 | base, vbs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | vrs | 2201 | 4 | 4 | 18.9 / 2.3 | base, vbs |
| 2026-11-16 | h20 | gps-ouest | PERP | 75–100 | vrs | 2293 | 77 | 77 | 19.7 / 2.0 | base, vbs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | base | 714 | 180 | 180 | 3.5 / 18.8 | vbs, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | base | 2033 | 13 | 6 | 1.7 / 10.7 | vbs, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | base | 2108 | 1 | 1 | 0.7 / 10.0 | vbs, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | vbs | 714 | 180 | 180 | 3.5 / 18.8 | base, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | vbs | 2033 | 13 | 6 | 1.7 / 10.7 | base, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | vbs | 2108 | 1 | 1 | 0.7 / 10.0 | base, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | vrs | 714 | 180 | 180 | 3.5 / 18.8 | base, vbs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | vrs | 2033 | 13 | 6 | 1.7 / 10.7 | base, vbs |
| 2026-11-17 | h00 | gps-ouest | SAFF | 20–30 | vrs | 2108 | 1 | 1 | 0.7 / 10.0 | base, vbs |
| 2026-11-17 | h00 | gps-ouest | SAFQ | 20–30 | base | 35 | 5 | 3 | 2.6 / 10.3 | vbs, vbs+, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFQ | 20–30 | vbs | 35 | 5 | 3 | 2.6 / 10.3 | base, vbs+, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 35 | 5 | 3 | 2.6 / 10.4 | base, vbs, vrs |
| 2026-11-17 | h00 | gps-ouest | SAFQ | 20–30 | vrs | 35 | 5 | 3 | 2.6 / 10.3 | base, vbs, vbs+ |
| 2026-11-17 | h00 | gps-ouest | TRMO | 50–75 | base | 647 | 51 | 50 | 6.7 / 11.1 | vbs, vrs |
| 2026-11-17 | h00 | gps-ouest | TRMO | 50–75 | base | 2426 | 1 | 1 | 5.7 / 7.0 | vbs, vrs |
| 2026-11-17 | h00 | gps-ouest | TRMO | 50–75 | vbs | 647 | 51 | 50 | 6.7 / 11.1 | base, vrs |
| 2026-11-17 | h00 | gps-ouest | TRMO | 50–75 | vbs | 2426 | 1 | 1 | 5.7 / 7.0 | base, vrs |
| 2026-11-17 | h00 | gps-ouest | TRMO | 50–75 | vrs | 647 | 51 | 50 | 6.7 / 11.1 | base, vbs |
| 2026-11-17 | h00 | gps-ouest | TRMO | 50–75 | vrs | 2426 | 1 | 1 | 5.7 / 7.0 | base, vbs |
| 2026-11-17 | h04 | gps-ouest | TRMO | 50–75 | base | 2423 | 11 | 3 | 5.2 / 15.5 | vbs, vrs |
| 2026-11-17 | h04 | gps-ouest | TRMO | 50–75 | vbs | 2423 | 11 | 3 | 5.2 / 15.5 | base, vrs |
| 2026-11-17 | h04 | gps-ouest | TRMO | 50–75 | vrs | 2423 | 11 | 3 | 5.2 / 15.5 | base, vbs |
| 2026-11-17 | h04 | gps-ouest | PERP | 75–100 | base | 3021 | 2 | 2 | 18.4 / 1.0 | vbs, vrs |
| 2026-11-17 | h04 | gps-ouest | PERP | 75–100 | vbs | 3021 | 2 | 2 | 18.4 / 1.0 | base, vrs |
| 2026-11-17 | h04 | gps-ouest | PERP | 75–100 | vrs | 3021 | 2 | 2 | 18.4 / 1.0 | base, vbs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vbs | 3526 | 15 | 5 | 3.2 / 10.6 | vrs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vrs | 3526 | 15 | 5 | 3.2 / 10.6 | vbs |
| 2026-11-17 | h08 | gps-nord | MEND | 40–50 | base | 3158 | 61 | 60 | 0.7 / 12.7 | vbs, vbs+, vrs |
| 2026-11-17 | h08 | gps-nord | MEND | 40–50 | vbs | 3158 | 61 | 60 | 0.7 / 12.7 | base, vbs+, vrs |
| 2026-11-17 | h08 | gps-nord | MEND | 40–50 | vbs+ | 3158 | 61 | 60 | 0.7 / 12.7 | base, vbs, vrs |
| 2026-11-17 | h08 | gps-nord | MEND | 40–50 | vrs | 3158 | 61 | 60 | 0.7 / 12.7 | base, vbs, vbs+ |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | base | 3591 | 9 | 9 | 1.2 / 11.0 | vbs, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs | 3591 | 9 | 9 | 1.2 / 11.0 | base, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs+ | 3590 | 10 | 10 | 1.2 / 11.2 | base, vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vrs | 3591 | 9 | 9 | 1.2 / 11.0 | base, vbs, vbs+ |
| 2026-11-17 | h08 | gps-ouest | SAFQ | 20–30 | base | 21 | 1 | 1 | 5.0 / 0.6 | vbs, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | SAFQ | 20–30 | vbs | 21 | 1 | 1 | 5.0 / 0.6 | base, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 21 | 1 | 1 | 5.0 / 0.6 | base, vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | SAFQ | 20–30 | vrs | 21 | 1 | 1 | 5.0 / 0.6 | base, vbs, vbs+ |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | base | 653 | 37 | 37 | 23.2 / 2.0 | vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | base | 854 | 212 | 212 | 21.1 / 6.8 | vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | base | 1534 | 54 | 41 | 16.1 / 22.1 | vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | vbs | 653 | 37 | 37 | 23.2 / 2.0 | base, vrs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | vbs | 854 | 212 | 212 | 21.1 / 6.8 | base, vrs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | vbs | 1534 | 54 | 41 | 16.1 / 22.1 | base, vrs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | vrs | 653 | 37 | 37 | 23.2 / 2.0 | base, vbs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | vrs | 854 | 212 | 212 | 21.1 / 6.8 | base, vbs |
| 2026-11-17 | h08 | gps-ouest | TRMO | 50–75 | vrs | 1534 | 54 | 41 | 16.1 / 22.1 | base, vbs |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 1943 | 12 | 7 | 1.9 / 10.4 | vrs |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 3405 | 45 | 5 | 2.6 / 10.5 | vrs |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 1943 | 12 | 7 | 1.9 / 10.4 | vbs |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 3405 | 45 | 5 | 2.6 / 10.5 | vbs |
| 2026-11-17 | h12 | gps-est | YSCN | 5–10 | base | 2206 | 11 | 11 | 44.6 / 22.4 | vbs, vbs+, vrs |
| 2026-11-17 | h12 | gps-est | YSCN | 5–10 | vbs | 2206 | 11 | 11 | 44.6 / 22.4 | base, vbs+, vrs |
| 2026-11-17 | h12 | gps-est | YSCN | 5–10 | vbs+ | 2206 | 11 | 11 | 44.6 / 22.4 | base, vbs, vrs |
| 2026-11-17 | h12 | gps-est | YSCN | 5–10 | vrs | 2206 | 11 | 11 | 44.6 / 22.4 | base, vbs, vbs+ |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | base | 60 | 85 | 78 | 1.9 / 11.8 | vbs, vbs+, vrs |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | base | 371 | 229 | 229 | 2.5 / 17.0 | vbs, vrs |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vbs | 60 | 85 | 78 | 1.9 / 11.8 | base, vbs+, vrs |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vbs | 371 | 229 | 229 | 2.5 / 17.0 | base, vrs |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 60 | 85 | 79 | 1.9 / 11.8 | base, vbs, vrs |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vrs | 60 | 85 | 78 | 1.9 / 11.8 | base, vbs, vbs+ |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vrs | 371 | 229 | 229 | 2.5 / 17.0 | base, vbs |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | base | 253 | 222 | 125 | 2.1 / 13.1 | vbs, vrs |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | vbs | 253 | 222 | 125 | 2.1 / 13.1 | base, vrs |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | vrs | 253 | 222 | 125 | 2.1 / 13.1 | base, vbs |
| 2026-11-17 | h12 | gps-ouest | NARB | 20–30 | base | 52 | 322 | 313 | 1.5 / 13.9 | vbs, vbs+, vrs |
| 2026-11-17 | h12 | gps-ouest | NARB | 20–30 | base | 462 | 30 | 27 | 2.0 / 10.7 | vbs, vrs |
| 2026-11-17 | h12 | gps-ouest | NARB | 20–30 | vbs | 52 | 322 | 313 | 1.5 / 13.9 | base, vbs+, vrs |
| 2026-11-17 | h12 | gps-ouest | NARB | 20–30 | vbs | 462 | 30 | 27 | 2.0 / 10.7 | base, vrs |
| 2026-11-17 | h12 | gps-ouest | NARB | 20–30 | vbs+ | 52 | 124 | 115 | 1.2 / 12.9 | base, vbs, vrs |
| 2026-11-17 | h12 | gps-ouest | NARB | 20–30 | vrs | 52 | 322 | 313 | 1.5 / 13.9 | base, vbs, vbs+ |
| 2026-11-17 | h12 | gps-ouest | NARB | 20–30 | vrs | 462 | 30 | 27 | 2.0 / 10.7 | base, vbs |
| 2026-11-17 | h12 | gps-ouest | PERP | 75–100 | base | 1213 | 1 | 1 | 17.8 / 14.3 | vbs, vrs |
| 2026-11-17 | h12 | gps-ouest | PERP | 75–100 | vbs | 1213 | 1 | 1 | 17.8 / 14.3 | base, vrs |
| 2026-11-17 | h12 | gps-ouest | PERP | 75–100 | vrs | 1213 | 1 | 1 | 17.8 / 14.3 | base, vbs |
| 2026-11-17 | h12 | jk-HOLA | HOLA | 30–40 | vbs+ | 3257 | 6 | 3 | 1.3 / 11.0 | – |
| 2026-11-17 | h16 | gal-cote | AGDS | 0–5 | vbs | 1786 | 1 | 1 | 5.1 / 3.9 | vrs |
| 2026-11-17 | h16 | gal-cote | AGDS | 0–5 | vbs | 1861 | 1 | 1 | 5.3 / 5.1 | vrs |
| 2026-11-17 | h16 | gal-cote | AGDS | 0–5 | vrs | 1786 | 1 | 1 | 5.1 / 3.9 | vbs |
| 2026-11-17 | h16 | gal-cote | AGDS | 0–5 | vrs | 1861 | 1 | 1 | 5.3 / 5.1 | vbs |
| 2026-11-17 | h16 | gps-est | STBX | 10–15 | base | 21 | 239 | 168 | 2.4 / 12.6 | vbs, vbs+, vrs |
| 2026-11-17 | h16 | gps-est | STBX | 10–15 | vbs | 21 | 239 | 168 | 2.4 / 12.6 | base, vbs+, vrs |
| 2026-11-17 | h16 | gps-est | STBX | 10–15 | vbs+ | 21 | 239 | 166 | 2.4 / 12.6 | base, vbs, vrs |
| 2026-11-17 | h16 | gps-est | STBX | 10–15 | vrs | 21 | 239 | 168 | 2.4 / 12.6 | base, vbs, vbs+ |
| 2026-11-17 | h16 | gps-est | LESA | 20–30 | vbs+ | 1239 | 33 | 7 | 5.5 / 1.5 | – |
| 2026-11-17 | h16 | gps-est | AVGN | 50–75 | base | 248 | 41 | 41 | 2.8 / 19.6 | vbs, vrs |
| 2026-11-17 | h16 | gps-est | AVGN | 50–75 | vbs | 248 | 41 | 41 | 2.8 / 19.6 | base, vrs |
| 2026-11-17 | h16 | gps-est | AVGN | 50–75 | vrs | 248 | 41 | 41 | 2.8 / 19.6 | base, vbs |
| 2026-11-17 | h16 | gps-ouest | LEZI | 20–30 | base | 2307 | 13 | 7 | 1.4 / 10.3 | vbs, vbs+, vrs |
| 2026-11-17 | h16 | gps-ouest | LEZI | 20–30 | vbs | 2307 | 13 | 7 | 1.4 / 10.3 | base, vbs+, vrs |
| 2026-11-17 | h16 | gps-ouest | LEZI | 20–30 | vbs+ | 2307 | 13 | 7 | 1.4 / 10.3 | base, vbs, vrs |
| 2026-11-17 | h16 | gps-ouest | LEZI | 20–30 | vrs | 2307 | 13 | 7 | 1.4 / 10.3 | base, vbs, vbs+ |
| 2026-11-17 | h16 | gps-ouest | PERP | 75–100 | base | 641 | 115 | 115 | 10.6 / 2.7 | vbs, vrs |
| 2026-11-17 | h16 | gps-ouest | PERP | 75–100 | vbs | 641 | 115 | 115 | 10.6 / 2.7 | base, vrs |
| 2026-11-17 | h16 | gps-ouest | PERP | 75–100 | vrs | 641 | 115 | 115 | 10.6 / 2.7 | base, vbs |
| 2026-11-17 | h16 | jk-PARD | PARD | 20–30 | vbs+ | 1850 | 9 | 7 | 6.5 / 5.4 | – |
| 2026-11-17 | h20 | gps-est | SGIL | 20–30 | base | 2164 | 103 | 78 | 2.7 / 11.2 | vbs, vbs+, vrs |
| 2026-11-17 | h20 | gps-est | SGIL | 20–30 | vbs | 2164 | 103 | 78 | 2.7 / 11.2 | base, vbs+, vrs |
| 2026-11-17 | h20 | gps-est | SGIL | 20–30 | vbs+ | 2164 | 103 | 78 | 2.7 / 11.2 | base, vbs, vrs |
| 2026-11-17 | h20 | gps-est | SGIL | 20–30 | vrs | 2164 | 103 | 78 | 2.7 / 11.2 | base, vbs, vbs+ |
| 2026-11-17 | h20 | gps-est | AVGN | 50–75 | base | 2107 | 75 | 72 | 3.7 / 12.9 | vbs, vrs |
| 2026-11-17 | h20 | gps-est | AVGN | 50–75 | vbs | 2107 | 75 | 72 | 3.7 / 12.9 | base, vrs |
| 2026-11-17 | h20 | gps-est | AVGN | 50–75 | vrs | 2107 | 75 | 72 | 3.7 / 12.9 | base, vbs |
| 2026-11-17 | h20 | gps-nord | MEND | 40–50 | base | 623 | 155 | 144 | 2.6 / 19.3 | vbs, vbs+, vrs |
| 2026-11-17 | h20 | gps-nord | MEND | 40–50 | vbs | 623 | 155 | 144 | 2.6 / 19.3 | base, vbs+, vrs |
| 2026-11-17 | h20 | gps-nord | MEND | 40–50 | vbs+ | 623 | 155 | 144 | 2.6 / 19.3 | base, vbs, vrs |
| 2026-11-17 | h20 | gps-nord | MEND | 40–50 | vrs | 623 | 155 | 144 | 2.6 / 19.3 | base, vbs, vbs+ |
| 2026-11-17 | h20 | gps-ouest | SAFF | 20–30 | vbs+ | 1217 | 19 | 9 | 1.5 / 11.5 | – |
| 2026-11-17 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 1194 | 45 | 23 | 2.1 / 13.6 | – |
| 2026-11-17 | h20 | gps-ouest | NARB | 20–30 | base | 1850 | 54 | 39 | 2.0 / 11.5 | vbs, vrs |
| 2026-11-17 | h20 | gps-ouest | NARB | 20–30 | vbs | 1850 | 54 | 39 | 2.0 / 11.5 | base, vrs |
| 2026-11-17 | h20 | gps-ouest | NARB | 20–30 | vrs | 1850 | 54 | 39 | 2.0 / 11.5 | base, vbs |
| 2026-11-17 | h20 | gps-ouest | PERP | 75–100 | base | 618 | 8 | 8 | 2.5 / 11.2 | vbs, vrs |
| 2026-11-17 | h20 | gps-ouest | PERP | 75–100 | vbs | 618 | 8 | 8 | 2.5 / 11.2 | base, vrs |
| 2026-11-17 | h20 | gps-ouest | PERP | 75–100 | vrs | 618 | 8 | 8 | 2.5 / 11.2 | base, vbs |
| 2026-11-17 | h20 | jk-MTP2 | MTP2 | 40–50 | base | 1724 | 2 | 2 | 0.3 / 10.1 | vbs, vbs+, vrs |
| 2026-11-17 | h20 | jk-MTP2 | MTP2 | 40–50 | vbs | 1724 | 2 | 2 | 0.3 / 10.1 | base, vbs+, vrs |
| 2026-11-17 | h20 | jk-MTP2 | MTP2 | 40–50 | vbs+ | 1724 | 2 | 2 | 0.3 / 10.1 | base, vbs, vrs |
| 2026-11-17 | h20 | jk-MTP2 | MTP2 | 40–50 | vrs | 1724 | 2 | 2 | 0.3 / 10.1 | base, vbs, vbs+ |

## 2. Languedoc, cinq jours, second rover d'évaluation (270 épisodes)

| Jour | Fenêtre | Passage | Rover | Tranche (km) | Voie | Début (s) | Durée (s) | Époques | Erreur max plan / hauteur (cm) | Au même moment, aussi en |
|---|---|---|---|---|---|---:|---:|---:|---:|---|
| 2026-10-27 | h00 | gps-est | MNTP | 0–5 | base | 1616 | 4 | 2 | 5.1 / 4.6 | vbs, vrs |
| 2026-10-27 | h00 | gps-est | MNTP | 0–5 | vbs | 1616 | 4 | 2 | 5.1 / 4.6 | base, vrs |
| 2026-10-27 | h00 | gps-est | MNTP | 0–5 | vrs | 1616 | 4 | 2 | 5.1 / 4.6 | base, vbs |
| 2026-10-27 | h00 | gps-est | FLRC | 20–30 | vbs+ | 2678 | 922 | 773 | 1.5 / 13.3 | – |
| 2026-10-27 | h04 | gps-est | FLRC | 20–30 | vbs+ | 1490 | 54 | 20 | 1.1 / 10.7 | – |
| 2026-10-27 | h04 | gps-est | FLRC | 20–30 | vbs+ | 1677 | 44 | 36 | 0.9 / 11.3 | – |
| 2026-10-27 | h04 | gps-est | FLRC | 20–30 | vbs+ | 1817 | 107 | 65 | 1.5 / 11.0 | – |
| 2026-10-27 | h04 | gps-est | FLRC | 20–30 | vbs+ | 2323 | 77 | 41 | 1.5 / 10.9 | – |
| 2026-10-27 | h04 | gps-est | FLRC | 20–30 | vbs+ | 3182 | 42 | 3 | 2.1 / 10.1 | – |
| 2026-10-27 | h04 | gps-est | FLRC | 20–30 | vbs+ | 3464 | 114 | 82 | 2.3 / 11.5 | – |
| 2026-10-27 | h04 | gps-ouest | PAYR | 30–40 | vbs+ | 2845 | 6 | 2 | 1.8 / 10.2 | – |
| 2026-10-27 | h08 | gps-est | YSCN | 5–10 | vbs | 2462 | 98 | 98 | 37.2 / 63.3 | vbs+, vrs |
| 2026-10-27 | h08 | gps-est | YSCN | 5–10 | vbs+ | 2466 | 93 | 93 | 37.2 / 63.4 | vbs, vrs |
| 2026-10-27 | h08 | gps-est | YSCN | 5–10 | vrs | 2462 | 98 | 98 | 37.2 / 63.3 | vbs, vbs+ |
| 2026-10-27 | h08 | gps-est | FLRC | 20–30 | vbs+ | 1021 | 1 | 1 | 0.4 / 10.3 | – |
| 2026-10-27 | h08 | jk-STMR | STMR | 40–50 | vbs+ | 386 | 149 | 32 | 1.3 / 12.2 | – |
| 2026-10-27 | h08 | jk-STMR | STMR | 40–50 | vbs+ | 3388 | 15 | 10 | 5.2 / 11.3 | – |
| 2026-10-27 | h12 | gal-cote | PALI | 30–40 | vbs+ | 2665 | 11 | 3 | 2.0 / 10.2 | – |
| 2026-10-27 | h12 | gal-cote | PALI | 30–40 | vbs+ | 3598 | 1 | 1 | 2.1 / 10.3 | – |
| 2026-10-27 | h12 | gps-est | YSCN | 5–10 | vbs | 1245 | 88 | 88 | 33.8 / 67.8 | vbs+, vrs |
| 2026-10-27 | h12 | gps-est | YSCN | 5–10 | vbs+ | 1245 | 88 | 88 | 33.8 / 67.8 | vbs, vrs |
| 2026-10-27 | h12 | gps-est | YSCN | 5–10 | vrs | 1245 | 88 | 88 | 33.8 / 67.8 | vbs, vbs+ |
| 2026-10-27 | h12 | gps-ouest | PAYR | 30–40 | vbs+ | 860 | 135 | 98 | 5.3 / 13.2 | – |
| 2026-10-27 | h16 | gps-est | FLRC | 20–30 | vbs+ | 2992 | 72 | 61 | 1.0 / 11.8 | – |
| 2026-10-27 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 2207 | 741 | 736 | 2.5 / 13.6 | – |
| 2026-10-27 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 3186 | 220 | 107 | 0.8 / 11.3 | – |
| 2026-10-27 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 938 | 363 | 203 | 2.2 / 12.5 | – |
| 2026-10-27 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 3059 | 6 | 2 | 1.2 / 10.9 | – |
| 2026-10-27 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 3159 | 403 | 331 | 1.5 / 16.0 | – |
| 2026-10-27 | h16 | gps-ouest | PAYR | 30–40 | vbs+ | 2793 | 2 | 2 | 10.3 / 25.1 | – |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vbs | 2613 | 1 | 1 | 0.2 / 10.1 | vbs+, vrs |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vbs | 2725 | 250 | 124 | 1.3 / 12.1 | vbs+, vrs |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vbs | 3256 | 82 | 10 | 1.6 / 10.4 | vbs+, vrs |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vbs+ | 2613 | 1 | 1 | 0.2 / 10.1 | vbs, vrs |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vbs+ | 2725 | 250 | 124 | 1.3 / 12.1 | vbs, vrs |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vbs+ | 3256 | 82 | 10 | 1.6 / 10.4 | vbs, vrs |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vrs | 2613 | 1 | 1 | 0.2 / 10.1 | vbs, vbs+ |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vrs | 2725 | 250 | 124 | 1.3 / 12.1 | vbs, vbs+ |
| 2026-10-27 | h16 | jk-AIGL | AIGL | 30–40 | vrs | 3256 | 82 | 10 | 1.6 / 10.4 | vbs, vbs+ |
| 2026-10-27 | h20 | gps-est | FLRC | 20–30 | vbs+ | 261 | 111 | 97 | 2.0 / 12.8 | – |
| 2026-10-27 | h20 | gps-est | FLRC | 20–30 | vbs+ | 438 | 1252 | 975 | 3.4 / 15.2 | – |
| 2026-10-27 | h20 | gps-ouest | LEZI | 20–30 | vbs+ | 3404 | 38 | 12 | 1.4 / 10.4 | – |
| 2026-10-27 | h20 | gps-ouest | LEZI | 20–30 | vbs+ | 3526 | 13 | 4 | 0.3 / 10.4 | – |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 1556 | 6 | 6 | 1.6 / 11.1 | – |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 2242 | 141 | 138 | 2.2 / 12.9 | – |
| 2026-10-27 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 3008 | 42 | 42 | 1.3 / 12.7 | – |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vbs | 751 | 333 | 331 | 2.7 / 12.2 | vbs+, vrs |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 751 | 333 | 331 | 2.7 / 12.2 | vbs, vrs |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2619 | 112 | 8 | 2.1 / 10.5 | – |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2946 | 109 | 16 | 2.3 / 10.9 | – |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 3290 | 48 | 11 | 2.2 / 10.8 | – |
| 2026-10-27 | h20 | jk-AIGL | AIGL | 30–40 | vrs | 751 | 333 | 331 | 2.7 / 12.2 | vbs, vbs+ |
| 2026-10-27 | h20 | jk-HOLA | HOLA | 30–40 | vbs+ | 583 | 380 | 376 | 2.1 / 13.9 | – |
| 2026-10-27 | h20 | jk-HOLA | HOLA | 30–40 | vbs+ | 1467 | 55 | 28 | 1.7 / 10.7 | – |
| 2026-10-27 | h20 | jk-STMR | STMR | 40–50 | vbs+ | 2710 | 2 | 2 | 1.6 / 10.2 | – |
| 2026-10-27 | h20 | jk-STMR | STMR | 40–50 | vbs+ | 2861 | 1 | 1 | 1.1 / 10.0 | – |
| 2026-10-27 | h20 | jk-STMR | STMR | 40–50 | vbs+ | 2926 | 27 | 14 | 2.0 / 10.8 | – |
| 2026-10-30 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 2613 | 1 | 1 | 0.4 / 10.1 | – |
| 2026-10-30 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 2787 | 302 | 118 | 2.6 / 11.5 | – |
| 2026-10-30 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 3242 | 1 | 1 | 1.2 / 10.2 | – |
| 2026-10-30 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 3481 | 72 | 16 | 1.7 / 10.6 | – |
| 2026-10-30 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 2193 | 424 | 353 | 2.7 / 12.2 | – |
| 2026-10-30 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 2680 | 889 | 695 | 3.4 / 13.4 | – |
| 2026-10-30 | h04 | gps-est | YSCN | 5–10 | vbs | 3162 | 124 | 124 | 45.2 / 58.9 | vbs+, vrs |
| 2026-10-30 | h04 | gps-est | YSCN | 5–10 | vbs+ | 3162 | 124 | 124 | 45.2 / 58.9 | vbs, vrs |
| 2026-10-30 | h04 | gps-est | YSCN | 5–10 | vrs | 3162 | 124 | 124 | 45.2 / 58.9 | vbs, vbs+ |
| 2026-10-30 | h04 | jk-STMR | STMR | 40–50 | vbs+ | 2094 | 104 | 23 | 5.3 / 11.3 | – |
| 2026-10-30 | h08 | gps-ouest | SAFF | 20–30 | vbs+ | 1715 | 1 | 1 | 0.9 / 10.1 | – |
| 2026-10-30 | h08 | gps-ouest | SAFF | 20–30 | vbs+ | 1805 | 2 | 2 | 0.7 / 10.4 | – |
| 2026-10-30 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 1481 | 559 | 474 | 2.4 / 13.7 | – |
| 2026-10-30 | h08 | gps-ouest | PAYR | 30–40 | vbs+ | 2039 | 159 | 72 | 2.7 / 11.8 | – |
| 2026-10-30 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 877 | 160 | 160 | 37.2 / 3.6 | vbs+, vrs |
| 2026-10-30 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 1848 | 113 | 113 | 39.3 / 56.0 | vbs+, vrs |
| 2026-10-30 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 877 | 160 | 160 | 37.2 / 3.6 | vbs, vrs |
| 2026-10-30 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 1848 | 113 | 113 | 39.3 / 56.0 | vbs, vrs |
| 2026-10-30 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 877 | 160 | 160 | 37.2 / 3.6 | vbs, vbs+ |
| 2026-10-30 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 1848 | 113 | 113 | 39.3 / 56.0 | vbs, vbs+ |
| 2026-10-30 | h12 | gps-ouest | SAFF | 20–30 | base | 3278 | 5 | 5 | 16.4 / 53.1 | vbs, vbs+, vrs |
| 2026-10-30 | h12 | gps-ouest | SAFF | 20–30 | vbs | 3278 | 5 | 5 | 16.4 / 53.1 | base, vbs+, vrs |
| 2026-10-30 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 3278 | 9 | 3 | 5.6 / 22.4 | base, vbs, vrs |
| 2026-10-30 | h12 | gps-ouest | SAFF | 20–30 | vrs | 3278 | 5 | 5 | 16.4 / 53.1 | base, vbs, vbs+ |
| 2026-10-30 | h16 | gal-cote | PALI | 30–40 | vbs+ | 292 | 288 | 123 | 1.8 / 11.9 | – |
| 2026-10-30 | h16 | gal-cote | PALI | 30–40 | vbs+ | 2948 | 52 | 10 | 1.6 / 10.7 | – |
| 2026-10-30 | h16 | gal-cote | PALI | 30–40 | vbs+ | 3097 | 252 | 73 | 2.5 / 11.1 | – |
| 2026-10-30 | h16 | gps-est | LESA | 20–30 | vbs+ | 1238 | 220 | 218 | 10.9 / 23.3 | – |
| 2026-10-30 | h16 | gps-est | FLRC | 20–30 | vbs+ | 1352 | 448 | 373 | 8.7 / 13.4 | – |
| 2026-10-30 | h16 | gps-est | FLRC | 20–30 | vbs+ | 2218 | 1 | 1 | 5.0 / 6.6 | – |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs | 951 | 128 | 97 | 28.1 / 11.3 | vbs+, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs | 1161 | 4 | 4 | 28.5 / 9.1 | vbs+, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs | 1391 | 228 | 224 | 43.0 / 34.4 | vbs+, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs | 2280 | 112 | 98 | 22.8 / 5.6 | vbs+, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs+ | 951 | 128 | 97 | 28.1 / 11.3 | vbs, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs+ | 1161 | 4 | 4 | 28.4 / 9.1 | vbs, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs+ | 1391 | 228 | 224 | 43.0 / 34.4 | vbs, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vbs+ | 2280 | 112 | 98 | 22.8 / 5.7 | vbs, vrs |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vrs | 951 | 128 | 97 | 28.1 / 11.3 | vbs, vbs+ |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vrs | 1161 | 4 | 4 | 28.5 / 9.1 | vbs, vbs+ |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vrs | 1391 | 228 | 224 | 43.0 / 34.4 | vbs, vbs+ |
| 2026-10-30 | h16 | jk-AIGL | AIGL | 30–40 | vrs | 2280 | 112 | 98 | 22.8 / 5.6 | vbs, vbs+ |
| 2026-10-30 | h20 | gps-est | FLRC | 20–30 | vbs+ | 741 | 251 | 123 | 2.2 / 11.6 | – |
| 2026-10-30 | h20 | gps-est | FLRC | 20–30 | vbs+ | 1235 | 7 | 3 | 1.9 / 10.1 | – |
| 2026-10-30 | h20 | gps-est | FLRC | 20–30 | vbs+ | 1994 | 50 | 22 | 0.5 / 11.3 | – |
| 2026-10-30 | h20 | gps-est | FLRC | 20–30 | vbs+ | 2461 | 19 | 8 | 0.8 / 10.6 | – |
| 2026-10-30 | h20 | gps-est | FLRC | 20–30 | vbs+ | 3051 | 46 | 19 | 2.9 / 11.7 | – |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vbs | 2889 | 1 | 1 | 0.7 / 10.0 | vbs+, vrs |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vbs | 2963 | 3 | 2 | 0.5 / 10.0 | vbs+, vrs |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2889 | 1 | 1 | 0.6 / 10.0 | vbs, vrs |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2963 | 3 | 2 | 0.5 / 10.0 | vbs, vrs |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vrs | 2889 | 1 | 1 | 0.7 / 10.0 | vbs, vbs+ |
| 2026-10-30 | h20 | jk-AIGL | AIGL | 30–40 | vrs | 2963 | 3 | 2 | 0.5 / 10.0 | vbs, vbs+ |
| 2026-10-30 | h20 | jk-BANN | BANN | 50–75 | base | 2552 | 1 | 1 | 0.9 / 10.0 | vbs, vrs |
| 2026-10-30 | h20 | jk-BANN | BANN | 50–75 | vbs | 2552 | 1 | 1 | 0.9 / 10.0 | base, vrs |
| 2026-10-30 | h20 | jk-BANN | BANN | 50–75 | vrs | 2552 | 1 | 1 | 0.9 / 10.0 | base, vbs |
| 2026-10-31 | h00 | gps-est | MNTP | 0–5 | base | 579 | 21 | 17 | 5.5 / 7.0 | vbs, vrs |
| 2026-10-31 | h00 | gps-est | MNTP | 0–5 | vbs | 579 | 21 | 17 | 5.5 / 7.0 | base, vrs |
| 2026-10-31 | h00 | gps-est | MNTP | 0–5 | vrs | 579 | 21 | 17 | 5.5 / 7.0 | base, vbs |
| 2026-10-31 | h00 | gps-est | FLRC | 20–30 | vbs+ | 1807 | 17 | 9 | 2.2 / 11.0 | – |
| 2026-10-31 | h00 | gps-est | FLRC | 20–30 | vbs+ | 3155 | 57 | 37 | 1.0 / 11.5 | – |
| 2026-10-31 | h00 | gps-est | FLRC | 20–30 | vbs+ | 3370 | 148 | 108 | 1.0 / 11.0 | – |
| 2026-10-31 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 2534 | 511 | 362 | 2.0 / 12.3 | – |
| 2026-10-31 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 3183 | 417 | 263 | 1.9 / 11.7 | – |
| 2026-10-31 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 2068 | 1532 | 1332 | 3.6 / 14.5 | – |
| 2026-10-31 | h04 | gps-ouest | SAFQ | 20–30 | vbs+ | 2253 | 113 | 91 | 0.7 / 11.7 | – |
| 2026-10-31 | h04 | gps-ouest | PAYR | 30–40 | vbs+ | 1859 | 243 | 144 | 1.9 / 12.5 | – |
| 2026-10-31 | h08 | gps-ouest | SAFF | 20–30 | vbs+ | 915 | 443 | 425 | 3.1 / 13.5 | – |
| 2026-10-31 | h08 | gps-ouest | SAFQ | 20–30 | vbs+ | 816 | 849 | 839 | 3.9 / 15.5 | – |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 178 | 30 | 30 | 26.7 / 55.8 | vbs+, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 1126 | 74 | 74 | 7.2 / 66.2 | vbs+, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 1676 | 4 | 4 | 36.5 / 38.2 | vbs+, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 1746 | 54 | 54 | 36.4 / 35.4 | vbs+, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 2150 | 140 | 90 | 54.4 / 40.1 | vbs+, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 2641 | 4 | 4 | 46.0 / 65.2 | vbs+, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 2874 | 65 | 38 | 25.4 / 21.6 | vbs+, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 178 | 30 | 30 | 26.7 / 55.9 | vbs, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 1126 | 74 | 74 | 7.2 / 66.2 | vbs, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 1676 | 4 | 4 | 36.4 / 38.2 | vbs, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 1746 | 54 | 54 | 36.3 / 35.4 | vbs, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 2150 | 140 | 90 | 54.4 / 40.1 | vbs, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 2641 | 4 | 4 | 46.0 / 65.2 | vbs, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vbs+ | 2874 | 65 | 38 | 25.4 / 21.6 | vbs, vrs |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 178 | 30 | 30 | 26.7 / 55.8 | vbs, vbs+ |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 1126 | 74 | 74 | 7.2 / 66.2 | vbs, vbs+ |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 1676 | 4 | 4 | 36.5 / 38.2 | vbs, vbs+ |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 1746 | 54 | 54 | 36.4 / 35.4 | vbs, vbs+ |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 2150 | 140 | 90 | 54.4 / 40.1 | vbs, vbs+ |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 2641 | 4 | 4 | 46.0 / 65.2 | vbs, vbs+ |
| 2026-10-31 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 2874 | 65 | 38 | 25.4 / 21.6 | vbs, vbs+ |
| 2026-10-31 | h12 | gps-est | YSCN | 5–10 | base | 875 | 1 | 1 | 5.0 / 2.1 | – |
| 2026-10-31 | h12 | gps-est | YSCN | 5–10 | vbs | 58 | 65 | 65 | 30.2 / 119.1 | vbs+, vrs |
| 2026-10-31 | h12 | gps-est | YSCN | 5–10 | vbs+ | 64 | 59 | 59 | 30.2 / 119.1 | vbs, vrs |
| 2026-10-31 | h12 | gps-est | YSCN | 5–10 | vrs | 64 | 59 | 59 | 30.2 / 119.1 | vbs, vbs+ |
| 2026-10-31 | h12 | gps-ouest | SAFF | 20–30 | base | 3024 | 27 | 9 | 7.8 / 21.1 | vbs, vbs+, vrs |
| 2026-10-31 | h12 | gps-ouest | SAFF | 20–30 | vbs | 3024 | 27 | 9 | 7.8 / 21.1 | base, vbs+, vrs |
| 2026-10-31 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 3024 | 27 | 9 | 7.8 / 21.1 | base, vbs, vrs |
| 2026-10-31 | h12 | gps-ouest | SAFF | 20–30 | vrs | 3024 | 27 | 9 | 7.8 / 21.1 | base, vbs, vbs+ |
| 2026-10-31 | h12 | jk-AIGL | AIGL | 30–40 | vbs | 781 | 21 | 21 | 5.7 / 10.7 | vrs |
| 2026-10-31 | h12 | jk-AIGL | AIGL | 30–40 | vrs | 781 | 21 | 21 | 5.7 / 10.7 | vbs |
| 2026-10-31 | h16 | gps-est | YSCN | 5–10 | vbs+ | 2735 | 52 | 52 | 111.6 / 119.7 | – |
| 2026-10-31 | h16 | gps-est | LESA | 20–30 | vbs+ | 871 | 6 | 6 | 2.9 / 11.1 | – |
| 2026-10-31 | h16 | gps-est | FLRC | 20–30 | vbs+ | 1122 | 78 | 48 | 7.7 / 12.3 | – |
| 2026-10-31 | h16 | gps-est | FLRC | 20–30 | vbs+ | 1285 | 264 | 147 | 8.0 / 13.0 | – |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 1686 | 1 | 1 | 1.1 / 10.1 | – |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 2365 | 172 | 74 | 2.5 / 11.5 | – |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 2637 | 90 | 29 | 1.8 / 11.6 | – |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 2836 | 164 | 147 | 2.3 / 12.1 | – |
| 2026-10-31 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 3280 | 1 | 1 | 0.7 / 10.1 | – |
| 2026-10-31 | h20 | gal-cote | PALI | 30–40 | vbs+ | 2612 | 1 | 1 | 1.1 / 10.1 | – |
| 2026-10-31 | h20 | gal-cote | PALI | 30–40 | vbs+ | 2835 | 72 | 57 | 1.0 / 12.0 | – |
| 2026-10-31 | h20 | gps-est | YSCN | 5–10 | vbs | 1684 | 116 | 116 | 49.9 / 40.0 | vbs+, vrs |
| 2026-10-31 | h20 | gps-est | YSCN | 5–10 | vbs | 1915 | 36 | 36 | 50.2 / 38.4 | vrs |
| 2026-10-31 | h20 | gps-est | YSCN | 5–10 | vbs | 2191 | 209 | 209 | 48.1 / 60.0 | vrs |
| 2026-10-31 | h20 | gps-est | YSCN | 5–10 | vbs+ | 1684 | 116 | 116 | 49.9 / 40.0 | vbs, vrs |
| 2026-10-31 | h20 | gps-est | YSCN | 5–10 | vrs | 1684 | 116 | 116 | 49.9 / 40.0 | vbs, vbs+ |
| 2026-10-31 | h20 | gps-est | YSCN | 5–10 | vrs | 1915 | 36 | 36 | 50.2 / 38.4 | vbs |
| 2026-10-31 | h20 | gps-est | YSCN | 5–10 | vrs | 2191 | 209 | 209 | 48.1 / 60.0 | vbs |
| 2026-10-31 | h20 | gps-est | FLRC | 20–30 | vbs+ | 2375 | 1 | 1 | 5.0 / 1.5 | – |
| 2026-10-31 | h20 | jk-AIGL | AIGL | 30–40 | vbs | 3162 | 56 | 52 | 19.8 / 26.4 | vbs+, vrs |
| 2026-10-31 | h20 | jk-AIGL | AIGL | 30–40 | vbs | 3529 | 52 | 52 | 34.4 / 33.9 | vbs+, vrs |
| 2026-10-31 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 2819 | 110 | 110 | 29.0 / 42.6 | – |
| 2026-10-31 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 3162 | 56 | 52 | 19.8 / 26.4 | vbs, vrs |
| 2026-10-31 | h20 | jk-AIGL | AIGL | 30–40 | vbs+ | 3529 | 52 | 52 | 34.5 / 33.9 | vbs, vrs |
| 2026-10-31 | h20 | jk-AIGL | AIGL | 30–40 | vrs | 3162 | 56 | 52 | 19.8 / 26.4 | vbs, vbs+ |
| 2026-10-31 | h20 | jk-AIGL | AIGL | 30–40 | vrs | 3529 | 52 | 52 | 34.4 / 33.9 | vbs, vbs+ |
| 2026-11-16 | h00 | gps-est | YSCN | 5–10 | vbs | 1520 | 280 | 280 | 45.1 / 75.1 | vbs+, vrs |
| 2026-11-16 | h00 | gps-est | YSCN | 5–10 | vbs+ | 1520 | 280 | 280 | 45.1 / 75.1 | vbs, vrs |
| 2026-11-16 | h00 | gps-est | YSCN | 5–10 | vrs | 1520 | 280 | 280 | 45.1 / 75.1 | vbs, vbs+ |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 264 | 481 | 473 | 4.0 / 14.9 | – |
| 2026-11-16 | h00 | gps-ouest | SAFF | 20–30 | vbs+ | 2535 | 105 | 70 | 1.8 / 11.6 | – |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 264 | 479 | 475 | 5.1 / 17.1 | – |
| 2026-11-16 | h00 | gps-ouest | SAFQ | 20–30 | vbs+ | 2535 | 105 | 105 | 3.3 / 12.9 | – |
| 2026-11-16 | h04 | gps-est | YSCN | 5–10 | vbs | 204 | 153 | 153 | 96.3 / 33.7 | vbs+, vrs |
| 2026-11-16 | h04 | gps-est | YSCN | 5–10 | vbs+ | 204 | 153 | 153 | 96.3 / 33.7 | vbs, vrs |
| 2026-11-16 | h04 | gps-est | YSCN | 5–10 | vrs | 208 | 132 | 132 | 96.0 / 33.2 | vbs, vbs+ |
| 2026-11-16 | h04 | gps-ouest | PAYR | 30–40 | vbs+ | 185 | 34 | 32 | 2.7 / 12.1 | – |
| 2026-11-16 | h04 | jk-PARD | PARD | 20–30 | vbs+ | 247 | 19 | 10 | 1.8 / 11.0 | – |
| 2026-11-16 | h08 | gps-est | YSCN | 5–10 | vbs | 2093 | 112 | 112 | 28.3 / 138.0 | vbs+, vrs |
| 2026-11-16 | h08 | gps-est | YSCN | 5–10 | vbs+ | 2093 | 112 | 112 | 28.3 / 138.0 | vbs, vrs |
| 2026-11-16 | h08 | gps-est | YSCN | 5–10 | vrs | 2093 | 112 | 112 | 28.3 / 138.0 | vbs, vbs+ |
| 2026-11-16 | h12 | gps-ouest | SAFQ | 20–30 | vbs+ | 2122 | 39 | 9 | 1.1 / 10.6 | – |
| 2026-11-16 | h16 | gps-est | LESA | 20–30 | vbs+ | 1429 | 8 | 3 | 2.5 / 10.4 | – |
| 2026-11-16 | h16 | gps-ouest | PZNA | 15–20 | vbs | 2256 | 1 | 1 | 5.3 / 0.8 | vrs |
| 2026-11-16 | h16 | gps-ouest | PZNA | 15–20 | vrs | 2256 | 1 | 1 | 5.3 / 0.7 | vbs |
| 2026-11-16 | h16 | gps-ouest | SAFQ | 20–30 | vbs+ | 1404 | 3 | 2 | 5.3 / 0.4 | – |
| 2026-11-17 | h00 | gps-est | YSCN | 5–10 | vbs | 1307 | 72 | 72 | 44.1 / 74.1 | vbs+, vrs |
| 2026-11-17 | h00 | gps-est | YSCN | 5–10 | vbs+ | 1307 | 72 | 72 | 44.0 / 74.1 | vbs, vrs |
| 2026-11-17 | h00 | gps-est | YSCN | 5–10 | vrs | 1307 | 72 | 72 | 44.1 / 74.1 | vbs, vbs+ |
| 2026-11-17 | h00 | gps-ouest | LEZI | 20–30 | vbs+ | 1949 | 1 | 1 | 2.2 / 10.4 | – |
| 2026-11-17 | h00 | gps-ouest | LEZI | 20–30 | vbs+ | 2058 | 1 | 1 | 2.5 / 10.2 | – |
| 2026-11-17 | h04 | gps-est | YSCN | 5–10 | vbs | 2133 | 203 | 203 | 31.2 / 85.8 | vrs |
| 2026-11-17 | h04 | gps-est | YSCN | 5–10 | vbs | 2849 | 54 | 54 | 62.3 / 32.6 | vrs |
| 2026-11-17 | h04 | gps-est | YSCN | 5–10 | vrs | 2138 | 199 | 199 | 30.9 / 85.8 | vbs |
| 2026-11-17 | h04 | gps-est | YSCN | 5–10 | vrs | 2864 | 38 | 38 | 62.3 / 32.4 | vbs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vbs | 1004 | 196 | 196 | 38.2 / 28.0 | vbs+, vrs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vbs | 1778 | 22 | 22 | 26.2 / 127.2 | vrs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vbs | 2093 | 117 | 117 | 55.0 / 21.1 | vrs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vbs+ | 1004 | 196 | 196 | 38.2 / 28.0 | vbs, vrs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vrs | 1004 | 196 | 196 | 38.2 / 28.0 | vbs, vbs+ |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vrs | 1607 | 91 | 91 | 27.8 / 238.9 | – |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vrs | 1781 | 19 | 19 | 26.3 / 127.2 | vbs |
| 2026-11-17 | h08 | gps-est | YSCN | 5–10 | vrs | 2093 | 117 | 117 | 55.0 / 21.1 | vbs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | base | 2637 | 1 | 1 | 2.6 / 13.5 | vbs, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | base | 2772 | 1 | 1 | 1.5 / 11.9 | vbs, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | base | 2912 | 1 | 1 | 1.7 / 12.5 | vbs, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs | 2637 | 1 | 1 | 2.6 / 13.5 | base, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs | 2772 | 1 | 1 | 1.5 / 11.9 | base, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs | 2912 | 1 | 1 | 1.7 / 12.5 | base, vbs+, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs+ | 2637 | 1 | 1 | 2.5 / 13.5 | base, vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs+ | 2772 | 1 | 1 | 1.5 / 11.9 | base, vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vbs+ | 2912 | 1 | 1 | 1.7 / 12.5 | base, vbs, vrs |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vrs | 2637 | 1 | 1 | 2.6 / 13.5 | base, vbs, vbs+ |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vrs | 2772 | 1 | 1 | 1.5 / 11.9 | base, vbs, vbs+ |
| 2026-11-17 | h08 | gps-ouest | LEZI | 20–30 | vrs | 2912 | 1 | 1 | 1.7 / 12.5 | base, vbs, vbs+ |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 2008 | 133 | 120 | 3.2 / 12.6 | vrs |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vbs | 2389 | 11 | 5 | 5.1 / 9.0 | vrs |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 2008 | 133 | 120 | 3.2 / 12.6 | vbs |
| 2026-11-17 | h08 | jk-AIGL | AIGL | 30–40 | vrs | 2389 | 11 | 5 | 5.1 / 9.0 | vbs |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 751 | 87 | 21 | 6.2 / 10.2 | – |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 2553 | 1 | 1 | 5.0 / 6.1 | – |
| 2026-11-17 | h12 | gps-ouest | SAFF | 20–30 | vbs+ | 2770 | 121 | 15 | 6.5 / 11.2 | – |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | vbs+ | 635 | 5 | 5 | 3.8 / 12.6 | – |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | vbs+ | 704 | 3 | 3 | 5.4 / 10.9 | – |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | vbs+ | 2787 | 1 | 1 | 5.3 / 5.0 | – |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | vbs+ | 3166 | 45 | 18 | 5.5 / 10.5 | – |
| 2026-11-17 | h12 | gps-ouest | SAFQ | 20–30 | vbs+ | 3541 | 7 | 3 | 5.5 / 8.2 | – |
| 2026-11-17 | h12 | jk-HOLA | HOLA | 30–40 | vbs+ | 3261 | 1 | 1 | 1.4 / 11.2 | – |
| 2026-11-17 | h16 | gps-est | LESA | 20–30 | vbs+ | 1235 | 22 | 2 | 5.2 / 0.2 | – |
| 2026-11-17 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 1158 | 16 | 9 | 2.8 / 11.2 | – |
| 2026-11-17 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 1447 | 10 | 6 | 4.4 / 10.8 | – |
| 2026-11-17 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 1672 | 8 | 6 | 7.0 / 5.4 | – |
| 2026-11-17 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 3260 | 81 | 64 | 3.4 / 11.8 | – |
| 2026-11-17 | h16 | gps-ouest | SAFF | 20–30 | vbs+ | 3530 | 34 | 20 | 1.6 / 10.7 | – |
| 2026-11-17 | h16 | jk-PARD | PARD | 20–30 | vbs+ | 1855 | 51 | 39 | 6.8 / 8.4 | – |
| 2026-11-17 | h20 | gal-cote | PALI | 30–40 | vbs+ | 518 | 18 | 3 | 2.3 / 10.4 | – |
| 2026-11-17 | h20 | gps-ouest | SAFF | 20–30 | vbs+ | 450 | 34 | 9 | 1.0 / 10.5 | – |
| 2026-11-17 | h20 | gps-ouest | SAFF | 20–30 | vbs+ | 567 | 33 | 14 | 1.1 / 11.7 | – |
| 2026-11-17 | h20 | gps-ouest | SAFF | 20–30 | vbs+ | 1041 | 6 | 2 | 1.4 / 10.8 | – |
| 2026-11-17 | h20 | gps-ouest | SAFF | 20–30 | vbs+ | 1115 | 121 | 55 | 2.1 / 12.4 | – |
| 2026-11-17 | h20 | gps-ouest | SAFF | 20–30 | vbs+ | 1342 | 199 | 95 | 2.7 / 12.6 | – |
| 2026-11-17 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 408 | 60 | 52 | 1.3 / 12.0 | – |
| 2026-11-17 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 587 | 10 | 8 | 0.8 / 11.6 | – |
| 2026-11-17 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 1171 | 68 | 40 | 1.6 / 13.0 | – |
| 2026-11-17 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 1305 | 220 | 105 | 2.5 / 12.7 | – |
| 2026-11-17 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 1648 | 16 | 12 | 0.9 / 10.5 | – |
| 2026-11-17 | h20 | gps-ouest | SAFQ | 20–30 | vbs+ | 3193 | 1 | 1 | 0.8 / 10.0 | – |
| 2026-11-17 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 1437 | 44 | 16 | 1.5 / 11.1 | – |
| 2026-11-17 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 1891 | 261 | 70 | 1.5 / 11.3 | – |
| 2026-11-17 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 2288 | 48 | 2 | 0.6 / 10.1 | – |
| 2026-11-17 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 2718 | 145 | 115 | 2.6 / 12.8 | – |
| 2026-11-17 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 3005 | 1 | 1 | 2.7 / 10.4 | – |
| 2026-11-17 | h20 | gps-ouest | PAYR | 30–40 | vbs+ | 3075 | 121 | 107 | 2.4 / 12.2 | – |

## 3. Alsace, 18 novembre, premier rover d'évaluation (148 épisodes)

| Jour | Fenêtre | Passage | Rover | Tranche (km) | Voie | Début (s) | Durée (s) | Époques | Erreur max plan / hauteur (cm) | Au même moment, aussi en |
|---|---|---|---|---|---|---:|---:|---:|---:|---|
| 2026-11-18 | h00 | gal-nord | ENTZ | 15–20 | vbs+ | 763 | 1 | 1 | 4.1 / 10.3 | – |
| 2026-11-18 | h00 | gal-nord | ENTZ | 15–20 | vbs+ | 2191 | 39 | 6 | 5.1 / 6.2 | – |
| 2026-11-18 | h00 | gal-nord | ENTZ | 15–20 | vbs+ | 2738 | 1 | 1 | 2.7 / 10.0 | – |
| 2026-11-18 | h00 | gal-sud | MAKS | 30–40 | vbs+ | 2739 | 1 | 1 | 5.1 / 8.9 | – |
| 2026-11-18 | h00 | gps-sud | ISLD | 50–75 | base | 1822 | 1 | 1 | 0.4 / 10.0 | vbs, vrs |
| 2026-11-18 | h00 | gps-sud | ISLD | 50–75 | vbs | 1822 | 1 | 1 | 0.4 / 10.0 | base, vrs |
| 2026-11-18 | h00 | gps-sud | ISLD | 50–75 | vrs | 1822 | 1 | 1 | 0.4 / 10.0 | base, vbs |
| 2026-11-18 | h00 | jk-BAL2 | BAL2 | 20–30 | vbs+ | 1792 | 7 | 2 | 3.3 / 10.3 | – |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | base | 358 | 4 | 4 | 1.1 / 10.5 | vbs, vbs+, vrs |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | base | 550 | 72 | 59 | 3.9 / 15.3 | vbs, vbs+, vrs |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | vbs | 358 | 4 | 4 | 1.1 / 10.5 | base, vbs+, vrs |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | vbs | 550 | 72 | 59 | 3.9 / 15.3 | base, vbs+, vrs |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | vbs+ | 358 | 3 | 3 | 1.1 / 10.5 | base, vbs, vrs |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | vbs+ | 549 | 73 | 59 | 3.9 / 15.3 | base, vbs, vrs |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | vrs | 358 | 4 | 4 | 1.1 / 10.5 | base, vbs, vbs+ |
| 2026-11-18 | h00 | jk-BRM2 | BRM2 | 40–50 | vrs | 550 | 72 | 59 | 3.9 / 15.3 | base, vbs, vbs+ |
| 2026-11-18 | h00 | jk-RIXH | RIXH | 20–30 | base | 1798 | 1 | 1 | 3.2 / 10.1 | – |
| 2026-11-18 | h00 | jk-WLBH | WLBH | 20–30 | vbs | 817 | 41 | 21 | 34.3 / 77.4 | vrs |
| 2026-11-18 | h00 | jk-WLBH | WLBH | 20–30 | vrs | 817 | 41 | 21 | 34.3 / 77.4 | vbs |
| 2026-11-18 | h04 | gal-nord | STJ9 | 10–15 | vbs+ | 2476 | 3 | 3 | 2.2 / 10.5 | – |
| 2026-11-18 | h04 | gal-nord | STJ9 | 10–15 | vbs+ | 2609 | 44 | 38 | 4.2 / 12.5 | – |
| 2026-11-18 | h04 | gal-nord | EOST | 15–20 | vbs+ | 1690 | 95 | 42 | 2.5 / 11.7 | – |
| 2026-11-18 | h04 | gal-nord | ETOI | 15–20 | vbs+ | 1703 | 82 | 69 | 2.7 / 12.1 | – |
| 2026-11-18 | h04 | gal-sud | MAKS | 30–40 | vbs+ | 2106 | 86 | 12 | 6.8 / 3.7 | – |
| 2026-11-18 | h04 | gal-sud | MAKS | 30–40 | vbs+ | 3435 | 1 | 1 | 5.3 / 2.5 | – |
| 2026-11-18 | h04 | gps-nord | INSA | 10–15 | vbs+ | 1692 | 108 | 105 | 3.8 / 20.1 | – |
| 2026-11-18 | h04 | gps-nord | NACY | 15–20 | base | 3051 | 52 | 52 | 6.0 / 7.8 | vbs, vrs |
| 2026-11-18 | h04 | gps-nord | NACY | 15–20 | vbs | 3051 | 52 | 52 | 6.0 / 7.8 | base, vrs |
| 2026-11-18 | h04 | gps-nord | NACY | 15–20 | vrs | 3051 | 52 | 52 | 6.0 / 7.8 | base, vbs |
| 2026-11-18 | h04 | gps-sud | VSOU | 75–100 | base | 2610 | 207 | 195 | 1.6 / 21.2 | vbs, vrs |
| 2026-11-18 | h04 | gps-sud | VSOU | 75–100 | vbs | 2610 | 207 | 195 | 1.6 / 21.2 | base, vrs |
| 2026-11-18 | h04 | gps-sud | VSOU | 75–100 | vrs | 2610 | 207 | 195 | 1.6 / 21.2 | base, vbs |
| 2026-11-18 | h04 | jk-BRM2 | BRM2 | 40–50 | base | 1717 | 11 | 9 | 4.0 / 10.7 | vbs, vbs+, vrs |
| 2026-11-18 | h04 | jk-BRM2 | BRM2 | 40–50 | vbs | 1717 | 11 | 9 | 4.0 / 10.7 | base, vbs+, vrs |
| 2026-11-18 | h04 | jk-BRM2 | BRM2 | 40–50 | vbs+ | 1696 | 32 | 27 | 4.0 / 11.1 | base, vbs, vrs |
| 2026-11-18 | h04 | jk-BRM2 | BRM2 | 40–50 | vrs | 1717 | 11 | 9 | 4.0 / 10.7 | base, vbs, vbs+ |
| 2026-11-18 | h08 | gps-nord | SARL | 10–15 | base | 3523 | 77 | 70 | 1.6 / 13.0 | vbs, vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | SARL | 10–15 | vbs | 3523 | 77 | 70 | 1.6 / 13.0 | base, vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | SARL | 10–15 | vbs+ | 3523 | 77 | 70 | 1.6 / 13.0 | base, vbs, vrs |
| 2026-11-18 | h08 | gps-nord | SARL | 10–15 | vrs | 3523 | 77 | 70 | 1.6 / 13.0 | base, vbs, vbs+ |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | base | 3057 | 196 | 188 | 2.5 / 27.8 | – |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | base | 3315 | 180 | 147 | 3.1 / 36.2 | vbs, vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs | 979 | 8 | 6 | 19.3 / 20.5 | vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs | 3368 | 122 | 121 | 4.1 / 22.3 | base, vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs+ | 979 | 8 | 6 | 19.3 / 20.5 | vbs, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs+ | 3384 | 106 | 105 | 4.1 / 22.3 | base, vbs, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vrs | 979 | 8 | 6 | 19.3 / 20.5 | vbs, vbs+ |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vrs | 3368 | 122 | 121 | 4.1 / 22.3 | base, vbs, vbs+ |
| 2026-11-18 | h08 | gps-nord | DOCO | 50–75 | base | 843 | 9 | 9 | 34.8 / 23.3 | vbs, vrs |
| 2026-11-18 | h08 | gps-nord | DOCO | 50–75 | vbs | 843 | 9 | 9 | 34.8 / 23.3 | base, vrs |
| 2026-11-18 | h08 | gps-nord | DOCO | 50–75 | vrs | 843 | 9 | 9 | 34.8 / 23.3 | base, vbs |
| 2026-11-18 | h08 | gps-nord | MIRE | 30–40 | base | 3014 | 198 | 72 | 5.6 / 19.2 | vbs, vrs |
| 2026-11-18 | h08 | gps-nord | MIRE | 30–40 | vbs | 3014 | 198 | 72 | 5.6 / 19.2 | base, vrs |
| 2026-11-18 | h08 | gps-nord | MIRE | 30–40 | vrs | 3014 | 198 | 72 | 5.6 / 19.2 | base, vbs |
| 2026-11-18 | h08 | gps-sud | NESF | 10–15 | base | 3337 | 161 | 128 | 3.0 / 15.3 | vbs, vbs+, vrs |
| 2026-11-18 | h08 | gps-sud | NESF | 10–15 | vbs | 3337 | 161 | 128 | 3.0 / 15.3 | base, vbs+, vrs |
| 2026-11-18 | h08 | gps-sud | NESF | 10–15 | vbs+ | 2725 | 15 | 2 | 1.4 / 10.2 | – |
| 2026-11-18 | h08 | gps-sud | NESF | 10–15 | vbs+ | 3265 | 203 | 199 | 3.2 / 17.3 | base, vbs, vrs |
| 2026-11-18 | h08 | gps-sud | NESF | 10–15 | vrs | 3337 | 161 | 128 | 3.0 / 15.3 | base, vbs, vbs+ |
| 2026-11-18 | h08 | gps-sud | MNBL | 30–40 | base | 3018 | 2 | 2 | 14.3 / 12.8 | vbs, vrs |
| 2026-11-18 | h08 | gps-sud | MNBL | 30–40 | vbs | 3018 | 2 | 2 | 14.3 / 12.8 | base, vrs |
| 2026-11-18 | h08 | gps-sud | MNBL | 30–40 | vrs | 3018 | 2 | 2 | 14.3 / 12.8 | base, vbs |
| 2026-11-18 | h08 | gps-sud | ISLD | 50–75 | base | 3018 | 2 | 2 | 13.6 / 14.1 | vbs, vrs |
| 2026-11-18 | h08 | gps-sud | ISLD | 50–75 | vbs | 3018 | 2 | 2 | 13.6 / 14.1 | base, vrs |
| 2026-11-18 | h08 | gps-sud | ISLD | 50–75 | vrs | 3018 | 2 | 2 | 13.6 / 14.1 | base, vbs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | base | 2132 | 3 | 3 | 0.9 / 11.3 | vbs, vrs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | base | 2211 | 12 | 7 | 1.2 / 11.0 | vbs, vrs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | base | 2355 | 2 | 2 | 1.1 / 15.1 | vbs, vrs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | vbs | 2132 | 3 | 3 | 0.9 / 11.3 | base, vrs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | vbs | 2211 | 12 | 7 | 1.2 / 11.0 | base, vrs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | vbs | 2355 | 2 | 2 | 1.1 / 15.1 | base, vrs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | vrs | 2132 | 3 | 3 | 0.9 / 11.3 | base, vbs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | vrs | 2211 | 12 | 7 | 1.2 / 11.0 | base, vbs |
| 2026-11-18 | h08 | gps-sud | FOUG | 50–75 | vrs | 2355 | 2 | 2 | 1.1 / 15.1 | base, vbs |
| 2026-11-18 | h08 | gps-sud | VSOU | 75–100 | base | 3166 | 78 | 78 | 14.4 / 14.6 | vbs, vrs |
| 2026-11-18 | h08 | gps-sud | VSOU | 75–100 | vbs | 3166 | 78 | 78 | 14.4 / 14.6 | base, vrs |
| 2026-11-18 | h08 | gps-sud | VSOU | 75–100 | vrs | 3166 | 78 | 78 | 14.4 / 14.6 | base, vbs |
| 2026-11-18 | h12 | gps-sud | MULH | 0–5 | vbs+ | 587 | 1 | 1 | 5.1 / 6.9 | – |
| 2026-11-18 | h12 | gps-sud | MULH | 0–5 | vbs+ | 667 | 67 | 66 | 9.0 / 13.4 | – |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | base | 1292 | 2 | 2 | 5.2 / 7.4 | vbs, vbs+, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | base | 1866 | 14 | 5 | 5.5 / 5.3 | vbs, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vbs | 1292 | 2 | 2 | 5.2 / 7.4 | base, vbs+, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vbs | 1866 | 14 | 5 | 5.5 / 5.3 | base, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vbs+ | 1292 | 2 | 2 | 5.2 / 7.3 | base, vbs, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vrs | 1292 | 2 | 2 | 5.2 / 7.4 | base, vbs, vbs+ |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vrs | 1866 | 14 | 5 | 5.5 / 5.3 | base, vbs |
| 2026-11-18 | h12 | jk-LUCE | LUCE | 30–40 | vbs+ | 1140 | 1 | 1 | 8.1 / 2.9 | – |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs | 1873 | 39 | 11 | 5.6 / 10.4 | vbs+, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs | 1974 | 65 | 6 | 5.6 / 9.3 | vbs+, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs | 2111 | 1 | 1 | 5.2 / 5.2 | vbs+, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs+ | 1873 | 39 | 11 | 5.7 / 10.4 | vbs, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs+ | 1974 | 65 | 6 | 5.6 / 9.3 | vbs, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs+ | 2111 | 1 | 1 | 5.2 / 5.2 | vbs, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vrs | 1873 | 39 | 11 | 5.6 / 10.4 | vbs, vbs+ |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vrs | 1974 | 65 | 6 | 5.6 / 9.3 | vbs, vbs+ |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vrs | 2111 | 1 | 1 | 5.2 / 5.2 | vbs, vbs+ |
| 2026-11-18 | h16 | gal-nord | EOST | 15–20 | vbs+ | 1147 | 53 | 46 | 9.7 / 13.8 | – |
| 2026-11-18 | h16 | gal-nord | ETOI | 15–20 | vbs+ | 1154 | 46 | 45 | 7.9 / 12.3 | – |
| 2026-11-18 | h16 | gps-nord | DRUS | 15–20 | vbs+ | 328 | 1 | 1 | 5.0 / 6.8 | – |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | base | 124 | 265 | 265 | 3.9 / 14.1 | vbs, vbs+, vrs |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | vbs | 124 | 265 | 265 | 3.9 / 14.1 | base, vbs+, vrs |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | vbs+ | 124 | 150 | 150 | 3.9 / 14.1 | base, vbs, vrs |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | vrs | 124 | 265 | 265 | 3.9 / 14.1 | base, vbs, vbs+ |
| 2026-11-18 | h16 | gps-nord | CHRE | 20–30 | base | 3411 | 189 | 109 | 4.0 / 12.2 | vbs, vrs |
| 2026-11-18 | h16 | gps-nord | CHRE | 20–30 | vbs | 3411 | 189 | 109 | 4.0 / 12.2 | base, vrs |
| 2026-11-18 | h16 | gps-nord | CHRE | 20–30 | vrs | 3411 | 189 | 109 | 4.0 / 12.2 | base, vbs |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | base | 1517 | 6 | 5 | 5.9 / 2.0 | vbs, vrs |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs | 1517 | 6 | 5 | 5.9 / 2.0 | base, vrs |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 1818 | 11 | 4 | 1.8 / 13.1 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 3136 | 13 | 8 | 3.6 / 13.0 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vrs | 1517 | 6 | 5 | 5.9 / 2.0 | base, vbs |
| 2026-11-18 | h16 | jk-BAL2 | BAL2 | 20–30 | vbs+ | 961 | 34 | 13 | 1.8 / 10.4 | – |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | base | 1517 | 6 | 5 | 5.9 / 2.0 | vbs, vbs+, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs | 1476 | 70 | 27 | 5.9 / 2.3 | base, vbs+, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs+ | 1476 | 70 | 27 | 5.9 / 2.3 | base, vbs, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vrs | 1476 | 70 | 27 | 5.9 / 2.3 | base, vbs, vbs+ |
| 2026-11-18 | h20 | gal-nord | ENTZ | 15–20 | vbs+ | 3221 | 59 | 55 | 0.9 / 11.9 | – |
| 2026-11-18 | h20 | gal-sud | MAKS | 30–40 | vbs+ | 661 | 23 | 23 | 34.3 / 13.1 | – |
| 2026-11-18 | h20 | gal-sud | MAKS | 30–40 | vbs+ | 758 | 8 | 8 | 11.9 / 41.1 | – |
| 2026-11-18 | h20 | gal-sud | MAKS | 30–40 | vbs+ | 914 | 26 | 26 | 9.2 / 34.3 | – |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | base | 32 | 5 | 3 | 1.3 / 10.5 | vbs, vbs+, vrs |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | vbs | 32 | 5 | 3 | 1.3 / 10.5 | base, vbs+, vrs |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | vbs+ | 32 | 5 | 3 | 1.3 / 10.5 | base, vbs, vrs |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | vrs | 32 | 5 | 3 | 1.3 / 10.5 | base, vbs, vbs+ |
| 2026-11-18 | h20 | gps-nord | CHRE | 20–30 | base | 2373 | 27 | 27 | 1.3 / 12.7 | vbs, vrs |
| 2026-11-18 | h20 | gps-nord | CHRE | 20–30 | vbs | 2373 | 27 | 27 | 1.3 / 12.7 | base, vrs |
| 2026-11-18 | h20 | gps-nord | CHRE | 20–30 | vrs | 2373 | 27 | 27 | 1.3 / 12.7 | base, vbs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | base | 628 | 62 | 62 | 2.8 / 14.8 | vbs, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | base | 1185 | 15 | 15 | 1.5 / 12.1 | vbs, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | base | 2417 | 27 | 5 | 1.4 / 10.3 | vbs, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | base | 2892 | 108 | 106 | 2.2 / 14.8 | vbs, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vbs | 628 | 62 | 62 | 2.8 / 14.8 | base, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vbs | 1185 | 15 | 15 | 1.5 / 12.1 | base, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vbs | 2417 | 27 | 5 | 1.4 / 10.3 | base, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vbs | 2892 | 108 | 106 | 2.2 / 14.8 | base, vrs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vrs | 628 | 62 | 62 | 2.8 / 14.8 | base, vbs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vrs | 1185 | 15 | 15 | 1.5 / 12.1 | base, vbs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vrs | 2417 | 27 | 5 | 1.4 / 10.3 | base, vbs |
| 2026-11-18 | h20 | gps-nord | DOCO | 50–75 | vrs | 2892 | 108 | 106 | 2.2 / 14.8 | base, vbs |
| 2026-11-18 | h20 | jk-AUBU | AUBU | 20–30 | base | 167 | 167 | 45 | 1.8 / 13.5 | vbs, vrs |
| 2026-11-18 | h20 | jk-AUBU | AUBU | 20–30 | vbs | 167 | 167 | 45 | 1.8 / 13.5 | base, vrs |
| 2026-11-18 | h20 | jk-AUBU | AUBU | 20–30 | vrs | 167 | 167 | 45 | 1.8 / 13.5 | base, vbs |
| 2026-11-18 | h20 | jk-DBMH | DBMH | 50–75 | base | 609 | 3 | 3 | 1.7 / 10.9 | vbs, vrs |
| 2026-11-18 | h20 | jk-DBMH | DBMH | 50–75 | vbs | 609 | 3 | 3 | 1.7 / 10.9 | base, vrs |
| 2026-11-18 | h20 | jk-DBMH | DBMH | 50–75 | vrs | 609 | 3 | 3 | 1.7 / 10.9 | base, vbs |
| 2026-11-18 | h20 | jk-WLBH | WLBH | 20–30 | base | 167 | 173 | 60 | 1.8 / 13.7 | vbs, vrs |
| 2026-11-18 | h20 | jk-WLBH | WLBH | 20–30 | vbs | 167 | 173 | 60 | 1.8 / 13.7 | base, vrs |
| 2026-11-18 | h20 | jk-WLBH | WLBH | 20–30 | vrs | 167 | 173 | 60 | 1.8 / 13.7 | base, vbs |

## 4. Alsace, 18 novembre, second rover d'évaluation (103 épisodes)

| Jour | Fenêtre | Passage | Rover | Tranche (km) | Voie | Début (s) | Durée (s) | Époques | Erreur max plan / hauteur (cm) | Au même moment, aussi en |
|---|---|---|---|---|---|---:|---:|---:|---:|---|
| 2026-11-18 | h00 | gal-nord | ENTZ | 15–20 | vbs | 2136 | 4 | 2 | 5.1 / 5.6 | vbs+, vrs |
| 2026-11-18 | h00 | gal-nord | ENTZ | 15–20 | vbs+ | 2091 | 103 | 83 | 5.8 / 7.1 | vbs, vrs |
| 2026-11-18 | h00 | gal-nord | ENTZ | 15–20 | vrs | 2136 | 4 | 2 | 5.1 / 5.6 | vbs, vbs+ |
| 2026-11-18 | h00 | gal-nord | ETOI | 15–20 | base | 2462 | 7 | 6 | 5.2 / 0.7 | vbs, vbs+, vrs |
| 2026-11-18 | h00 | gal-nord | ETOI | 15–20 | vbs | 2462 | 7 | 6 | 5.2 / 0.7 | base, vbs+, vrs |
| 2026-11-18 | h00 | gal-nord | ETOI | 15–20 | vbs+ | 2462 | 7 | 6 | 5.2 / 0.7 | base, vbs, vrs |
| 2026-11-18 | h00 | gal-nord | ETOI | 15–20 | vrs | 2462 | 7 | 6 | 5.2 / 0.7 | base, vbs, vbs+ |
| 2026-11-18 | h00 | jk-WLBH | WLBH | 20–30 | vbs | 1992 | 170 | 165 | 8.2 / 2.8 | vrs |
| 2026-11-18 | h00 | jk-WLBH | WLBH | 20–30 | vbs | 3544 | 52 | 16 | 5.8 / 3.7 | vrs |
| 2026-11-18 | h00 | jk-WLBH | WLBH | 20–30 | vrs | 1992 | 170 | 165 | 8.2 / 2.8 | vbs |
| 2026-11-18 | h00 | jk-WLBH | WLBH | 20–30 | vrs | 3544 | 52 | 16 | 5.8 / 3.7 | vbs |
| 2026-11-18 | h04 | gal-sud | MAKS | 30–40 | vbs+ | 2062 | 8 | 2 | 5.4 / 2.9 | – |
| 2026-11-18 | h04 | gal-sud | MAKS | 30–40 | vbs+ | 2131 | 21 | 5 | 6.1 / 2.9 | – |
| 2026-11-18 | h04 | gal-sud | MAKS | 30–40 | vbs+ | 2376 | 1 | 1 | 6.3 / 5.1 | – |
| 2026-11-18 | h04 | gal-sud | MAKS | 30–40 | vbs+ | 3468 | 53 | 47 | 9.7 / 3.5 | – |
| 2026-11-18 | h04 | jk-AUBU | AUBU | 20–30 | vbs+ | 2486 | 156 | 154 | 8.1 / 6.9 | – |
| 2026-11-18 | h04 | jk-AUBU | AUBU | 20–30 | vbs+ | 2864 | 438 | 82 | 11.3 / 7.3 | – |
| 2026-11-18 | h04 | jk-LUCE | LUCE | 30–40 | vbs+ | 1471 | 2 | 2 | 5.7 / 6.8 | – |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs | 1633 | 133 | 33 | 1.9 / 10.9 | vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs | 2637 | 300 | 237 | 2.0 / 14.2 | vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs | 3308 | 292 | 279 | 5.5 / 27.9 | vbs+, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs+ | 1633 | 133 | 34 | 1.9 / 10.9 | vbs, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs+ | 2637 | 258 | 236 | 1.9 / 14.2 | vbs, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vbs+ | 3326 | 274 | 271 | 5.5 / 28.0 | vbs, vrs |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vrs | 1633 | 133 | 33 | 1.9 / 10.9 | vbs, vbs+ |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vrs | 2637 | 300 | 237 | 2.0 / 14.2 | vbs, vbs+ |
| 2026-11-18 | h08 | gps-nord | TANZ | 15–20 | vrs | 3308 | 292 | 279 | 5.5 / 27.9 | vbs, vbs+ |
| 2026-11-18 | h08 | gps-nord | CHRE | 20–30 | base | 3013 | 174 | 174 | 5.5 / 18.8 | vbs, vrs |
| 2026-11-18 | h08 | gps-nord | CHRE | 20–30 | vbs | 3013 | 174 | 174 | 5.5 / 18.8 | base, vrs |
| 2026-11-18 | h08 | gps-nord | CHRE | 20–30 | vrs | 3013 | 174 | 174 | 5.5 / 18.8 | base, vbs |
| 2026-11-18 | h08 | gps-sud | NESF | 10–15 | vbs+ | 1739 | 1 | 1 | 3.0 / 10.6 | – |
| 2026-11-18 | h08 | jk-WLBH | WLBH | 20–30 | vbs | 288 | 3 | 3 | 3.4 / 10.3 | vbs+, vrs |
| 2026-11-18 | h08 | jk-WLBH | WLBH | 20–30 | vbs+ | 288 | 3 | 3 | 3.4 / 10.3 | vbs, vrs |
| 2026-11-18 | h08 | jk-WLBH | WLBH | 20–30 | vrs | 288 | 3 | 3 | 3.4 / 10.3 | vbs, vbs+ |
| 2026-11-18 | h12 | gal-nord | ENTZ | 15–20 | vbs+ | 1567 | 18 | 14 | 5.3 / 6.5 | – |
| 2026-11-18 | h12 | gal-nord | ENTZ | 15–20 | vbs+ | 1981 | 3 | 2 | 5.1 / 3.1 | – |
| 2026-11-18 | h12 | gal-nord | STJ9 | 10–15 | vbs+ | 1915 | 137 | 80 | 6.7 / 4.0 | – |
| 2026-11-18 | h12 | gal-nord | ERCK | 15–20 | vbs+ | 2189 | 313 | 115 | 12.9 / 19.9 | – |
| 2026-11-18 | h12 | gps-nord | SARL | 10–15 | vbs+ | 2149 | 13 | 5 | 5.1 / 0.6 | – |
| 2026-11-18 | h12 | gps-nord | SARL | 10–15 | vbs+ | 2287 | 58 | 58 | 7.1 / 5.5 | – |
| 2026-11-18 | h12 | gps-nord | TANZ | 15–20 | vbs | 258 | 290 | 264 | 7.5 / 4.9 | vbs+, vrs |
| 2026-11-18 | h12 | gps-nord | TANZ | 15–20 | vbs | 1488 | 714 | 555 | 9.1 / 4.4 | vrs |
| 2026-11-18 | h12 | gps-nord | TANZ | 15–20 | vbs+ | 258 | 279 | 253 | 7.5 / 4.9 | vbs, vrs |
| 2026-11-18 | h12 | gps-nord | TANZ | 15–20 | vrs | 258 | 290 | 264 | 7.5 / 4.9 | vbs, vbs+ |
| 2026-11-18 | h12 | gps-nord | TANZ | 15–20 | vrs | 1488 | 714 | 555 | 9.1 / 4.4 | vbs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | base | 1292 | 28 | 27 | 6.7 / 6.0 | vbs, vbs+, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vbs | 1292 | 28 | 27 | 6.7 / 6.0 | base, vbs+, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vbs+ | 1292 | 28 | 27 | 6.7 / 6.0 | base, vbs, vrs |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vbs+ | 2489 | 30 | 3 | 5.3 / 0.7 | – |
| 2026-11-18 | h12 | gps-sud | NESF | 10–15 | vrs | 1292 | 28 | 27 | 6.7 / 6.0 | base, vbs, vbs+ |
| 2026-11-18 | h12 | jk-LUCE | LUCE | 30–40 | vbs+ | 1143 | 35 | 14 | 7.7 / 1.9 | – |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs | 1865 | 249 | 128 | 7.4 / 15.0 | vbs+, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs | 2270 | 4 | 2 | 5.1 / 7.2 | – |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vbs+ | 1865 | 247 | 127 | 7.4 / 15.1 | vbs, vrs |
| 2026-11-18 | h12 | jk-RIXH | RIXH | 20–30 | vrs | 1865 | 249 | 128 | 7.4 / 15.0 | vbs, vbs+ |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs | 115 | 1 | 1 | 5.8 / 5.7 | vbs+, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs | 874 | 11 | 3 | 5.1 / 2.9 | vbs+, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs | 981 | 3 | 2 | 5.0 / 4.3 | vbs+, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs | 1076 | 27 | 7 | 5.4 / 8.2 | vbs+, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs | 1622 | 102 | 43 | 6.0 / 10.2 | vbs+, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs+ | 115 | 1 | 1 | 5.8 / 5.7 | vbs, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs+ | 874 | 11 | 3 | 5.1 / 2.9 | vbs, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs+ | 981 | 3 | 2 | 5.1 / 4.3 | vbs, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs+ | 1076 | 27 | 7 | 5.4 / 8.2 | vbs, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vbs+ | 1622 | 119 | 56 | 6.1 / 10.3 | vbs, vrs |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vrs | 115 | 1 | 1 | 5.8 / 5.7 | vbs, vbs+ |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vrs | 874 | 11 | 3 | 5.1 / 2.9 | vbs, vbs+ |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vrs | 981 | 3 | 2 | 5.0 / 4.3 | vbs, vbs+ |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vrs | 1076 | 27 | 7 | 5.4 / 8.2 | vbs, vbs+ |
| 2026-11-18 | h12 | jk-WLBH | WLBH | 20–30 | vrs | 1622 | 102 | 43 | 6.0 / 10.2 | vbs, vbs+ |
| 2026-11-18 | h16 | gal-nord | EOST | 15–20 | vbs+ | 1147 | 74 | 65 | 10.0 / 15.4 | – |
| 2026-11-18 | h16 | gal-nord | ETOI | 15–20 | vbs+ | 1130 | 86 | 82 | 8.9 / 15.0 | – |
| 2026-11-18 | h16 | gps-nord | TANZ | 15–20 | vbs+ | 1037 | 37 | 17 | 6.6 / 10.2 | – |
| 2026-11-18 | h16 | gps-nord | TANZ | 15–20 | vbs+ | 1434 | 643 | 432 | 10.6 / 13.8 | – |
| 2026-11-18 | h16 | gps-nord | TANZ | 15–20 | vbs+ | 2162 | 236 | 231 | 8.4 / 5.9 | – |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | base | 1434 | 41 | 41 | 5.5 / 1.3 | vbs, vrs |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | vbs | 1434 | 41 | 41 | 5.5 / 1.3 | base, vrs |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | vbs+ | 306 | 1 | 1 | 5.1 / 4.5 | – |
| 2026-11-18 | h16 | gps-nord | INSA | 10–15 | vrs | 1434 | 41 | 41 | 5.5 / 1.3 | base, vbs |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 1555 | 329 | 90 | 9.4 / 13.9 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 1981 | 268 | 53 | 9.5 / 11.7 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 2351 | 62 | 18 | 7.3 / 10.6 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 2607 | 1 | 1 | 5.4 / 6.8 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 2708 | 3 | 2 | 5.9 / 1.9 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 2891 | 47 | 3 | 5.5 / 3.8 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 3081 | 19 | 15 | 5.4 / 17.2 | – |
| 2026-11-18 | h16 | jk-AUBU | AUBU | 20–30 | vbs+ | 3206 | 243 | 38 | 6.8 / 9.1 | – |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs | 231 | 1 | 1 | 2.0 / 10.4 | vbs+, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs | 1461 | 112 | 87 | 6.2 / 2.6 | vbs+, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs | 1650 | 1 | 1 | 5.1 / 3.7 | vbs+, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs+ | 231 | 1 | 1 | 2.0 / 10.4 | vbs, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs+ | 1461 | 112 | 87 | 6.2 / 2.6 | vbs, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vbs+ | 1650 | 1 | 1 | 5.0 / 3.8 | vbs, vrs |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vrs | 231 | 1 | 1 | 2.0 / 10.4 | vbs, vbs+ |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vrs | 1461 | 112 | 87 | 6.2 / 2.6 | vbs, vbs+ |
| 2026-11-18 | h16 | jk-WLBH | WLBH | 20–30 | vrs | 1650 | 1 | 1 | 5.1 / 3.7 | vbs, vbs+ |
| 2026-11-18 | h20 | gal-nord | ENTZ | 15–20 | vbs+ | 738 | 462 | 462 | 20.2 / 11.3 | – |
| 2026-11-18 | h20 | gal-sud | MAKS | 30–40 | vbs+ | 867 | 95 | 43 | 10.6 / 27.6 | – |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | base | 615 | 227 | 222 | 1.4 / 13.9 | vbs, vbs+, vrs |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | vbs | 615 | 227 | 222 | 1.4 / 13.9 | base, vbs+, vrs |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | vbs+ | 615 | 179 | 179 | 1.0 / 13.9 | base, vbs, vrs |
| 2026-11-18 | h20 | gps-nord | NACY | 15–20 | vrs | 615 | 227 | 222 | 1.4 / 13.9 | base, vbs, vbs+ |
| 2026-11-18 | h20 | jk-AUBU | AUBU | 20–30 | vbs+ | 587 | 1 | 1 | 2.3 / 10.8 | – |
