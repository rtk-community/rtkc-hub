# Preuve sur données réelles : une station retirée

## En dix lignes

On a retiré, une par une, des stations GNSS publiques, et on a reconstruit à leur place une station virtuelle à partir des voisines.
On a ensuite calculé la position comme le ferait un rover, et on l'a comparée à la station réelle la plus proche. Au-delà de 5 cm en plan ou de 10 cm en hauteur, une fixation est comptée fausse.
Autour de Toulouse (trois stations, 1 à 9 km) et de Marseille (Aix à 24 km, Calern à 131 km), en retirer une ne laisse pas de triangle.
La station virtuelle n'est alors pas servie : on ne prolonge pas une ligne. La voisine réelle, elle, est juste : à 1,3 km, environ 95 % des mesures se fixent, aucune n'est fausse, l'écart est de quelques millimètres.
Entre Montpellier et Marseille, neuf stations du RGP le 12 octobre 2026. Trois sont entourées par les autres : Sète, les Saintes-Maries et Aix.
Là, la station virtuelle se fixe plus souvent que la base la plus proche : 45 % contre 31 % à Sète, 77 % contre 38 % aux Saintes-Maries, 84 % contre 30 % à Aix.
Aucune de ces fixations n'est fausse. En plan, l'écart reste de 4 à 5 mm. En hauteur, Aix et les Saintes-Maries sont vers 1 cm, comme la base proche.
À Sète, la hauteur est à +21 mm, contre +1 mm avec la base d'Agde : la virtuelle fixe plus, mais elle est moins juste en hauteur. Le modèle d'altitude, plus bas, ramène cette hauteur à une médiane de 0 mm sur les dix jours. Trois cas restent au-delà de 10 cm.
Les stations du bord ne sont pas servies. Marseille est entourée, mais presque jamais avec assez de satellites corrigés : on ne sert pas non plus.
On ne sert plus en dessous de 7 satellites corrigés, ni si un côté du triangle a moins de 4 satellites fermés. Les trois rafales sortent. Avec la règle L2 fine, EXL2 passe en L2C et Marseille est servie, sans fausse fixation.
Le 26 octobre, l'IGN n'a pas publié les coordonnées du jour pour le RGP, donc ce jour-là n'est pas noté. La hauteur d'antenne de Sète, décalée de 50 cm dans le fichier officiel, a été corrigée.

## Comment c'est mesuré

Pour chaque station cible, ses mesures ne servent pas à calculer le réseau. Le cœur C-4 tourne sur les autres (liaison maximale 100 km). S'il existe un triangle qui contient la cible et qui ferme, et s'il a au moins 7 satellites corrigés avec au moins 4 satellites fermés sur chaque côté, on fabrique les observations virtuelles à son antenne. Sinon on ne sert pas. L'indicateur publie ces deux comptes, que l'on serve ou non.

Deux lignes de base, le même moteur, statique, GPS et Galileo, éphémérides radiodiffusées, masque 10°, calibration `igs20` : la cible contre la station virtuelle, et la cible contre la vraie station la plus proche. Trois créneaux de 2 h (8 h, 12 h et 16 h GPS), chacun part de zéro. Les fichiers sont à 30 s : 240 époques par créneau, 720 en tout.

L'écart en plan est la distance horizontale moyenne des fixations restées sous les seuils. L'écart en hauteur est signé (positif vers le haut). La première fixation est la médiane des créneaux qui ont fini par fixer. Les seuils de fausse fixation, 5 cm et 10 cm, ne sont pas baissés.

Le point comparé est le point de référence de l'antenne. Le repère publié est ramené à celui du RINEX. Un écart de hauteur d'antenne de plus de 1 cm arrête le calcul, sauf le décalage de SET1 les jours où le SINEX et le RINEX le montrent.

Rien n'a été lu sur crtk.net, et aucun matériel n'a été contacté. Les fichiers viennent des archives EPN (BKG), du RGP (IGN), du SINEX hebdomadaire EPN et de la solution quotidienne DCAL de l'IGN.

## EPN : Toulouse et Marseille

Trois stations dans chaque groupe. En enlever une laisse deux points : pas de triangle, donc la virtuelle est refusée les 720 époques (motif : hors du réseau). Le tableau est celui de la voisine réelle.

Les coordonnées EPN sont celles de la solution hebdomadaire d'époque `26:259:43185` (16 septembre 2026). Les semaines des 12 et 26 octobre n'étaient pas encore publiées le 12 novembre (réponse 404, comme au premier passage du banc de lignes de base). Une station bouge de moins d'un millimètre par semaine : quelques millimètres peuvent rester dans l'écart absolu.

| Jour | Cible | Voisine | Distance | Fixées | 1re fixation | Fausses | Plan | Hauteur |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 12 oct. | TLSE | TLSG | 1,3 km | 687 / 720 | 4 min | 0 | 2 mm | −1 mm |
| 12 oct. | TLSG | TLSE | 1,3 km | 687 / 720 | 4 min | 0 | 2 mm | +1 mm |
| 12 oct. | TLMF | TLSE | 8,7 km | 409 / 720 | 5 min | 0 | 4 mm | +6 mm |
| 26 oct. | TLSE | TLSG | 1,3 km | 680 / 720 | 4,5 min | 0 | 3 mm | +4 mm |
| 26 oct. | TLSG | TLSE | 1,3 km | 680 / 720 | 4,5 min | 0 | 3 mm | −4 mm |
| 26 oct. | TLMF | TLSE | 8,7 km | 553 / 720 | 5 min | 0 | 4 mm | −3 mm |
| 12 oct. | MARS | AXPV | 23,7 km | 223 / 720 | 6,5 min | 0 | 5 mm | +9 mm |
| 12 oct. | AXPV | MARS | 23,7 km | 219 / 720 | 6,5 min | 0 | 5 mm | −9 mm |
| 12 oct. | GRAS | AXPV | 131 km | 93 / 720 | 118 min | 0 | 11 mm | +4 mm |
| 26 oct. | MARS | AXPV | 23,7 km | 26 / 720 | 9,5 min | 0 | 4 mm | −4 mm |
| 26 oct. | AXPV | MARS | 23,7 km | 26 / 720 | 9,5 min | 0 | 5 mm | +4 mm |
| 26 oct. | GRAS | AXPV | 131 km | 1 / 720 | 44 min | 0 | 13 mm | +20 mm |

À 1,3 km, le contrôle tombe au millimètre près, sans fixation fausse : le banc lit les hauteurs et les antennes comme il faut. À 131 km, au-delà de la portée d'une liaison du cœur, la voisine fixe peu. Le 26 octobre, la ligne Marseille–Aix fixe beaucoup moins que le 12 (26 époques contre environ 220) : journée difficile pour une base seule, pas un effet de la station virtuelle, qui n'est pas servie.

## RGP : Hérault et Provence, 12 octobre 2026

Neuf stations : Agde, Sète, Montpellier, Saintes-Maries, Camargue est, Marseille, l'est de Marseille, Aix, Saint-Michel-l'Observatoire. Référence : solution quotidienne DCAL de l'IGN, époque `26:285:43200`, le jour même. Elle est calculée avec les antennes `igs14` alors que le banc applique `igs20` : quelques millimètres de hauteur sont possibles entre deux types d'antennes. Le fichier du 26 octobre (`DCAL_262990.SNX.gz`) répond 404 : ce jour n'est pas noté.

SET1 (Sète) : le RINEX met l'antenne 0,50 m au-dessus du repère, le SINEX publie l'antenne (excentricité nulle). Le repère est ramené de −0,50 m, le décalage inscrit au catalogue. Le contrôle a concordé au centimètre ; sans cela le calcul s'arrêtait.

| Cible | Voisine | Distance | Base : fixées, 1re, fausses, plan / haut | Virtuelle |
| --- | --- | --- | --- | --- |
| AGDE | SET1 | 22,3 km | 222 / 720, 5 min, 0, 5 / −1 mm | non servie, hors du réseau les 720 époques |
| SET1 | AGDE | 22,3 km | 225 / 720, 5 min, 0, 5 / +1 mm | servie 426 / 720, ancre Agde ; 327 fixées, 18 min, 0 fausse, 4 / +21 mm |
| MTP2 | SET1 | 29,6 km | 139 / 720, 9 min, 0, 6 / −20 mm | non servie, hors du réseau les 720 époques |
| STMR | PALI | 32,5 km | 277 / 720, 14,5 min, 0, 3 / +17 mm | servie 629 / 720, ancre PALI ; 557 fixées, 15,5 min, 0 fausse, 5 / +10 mm |
| PALI | STMR | 32,5 km | 279 / 720, 14,5 min, 0, 3 / −16 mm | non servie, hors du réseau les 720 époques |
| MARS | AXPV | 23,7 km | 223 / 720, 6,5 min, 0, 5 / +10 mm | non servie : dans un triangle, mais moins de 4 satellites corrigés 712 fois, triangle ouvert 8 fois |
| EXL2 | MARS | 24,1 km | 297 / 720, 14 min, 2, 11 / +10 mm | non servie, hors du réseau les 720 époques |
| AXPV | MARS | 23,7 km | 219 / 720, 6,5 min, 0, 5 / −10 mm | servie 664 / 720, ancre Marseille ; 606 fixées, 15,5 min, 0 fausse, 5 / −9 mm |
| MICH | AXPV | 57,2 km | 380 / 720, 16,5 min, 0, 9 / −12 mm | non servie, hors du réseau les 720 époques |

Les trois stations servies n'ont aucune fixation fausse. La virtuelle met plus longtemps à fixer la première fois (le réseau doit d'abord fixer ses entiers), puis elle tient plus souvent : la ligne est courte, puisque la virtuelle est fabriquée à l'endroit de la cible.

À Aix, l'écart moyen est le même qu'avec Marseille (−9 mm en hauteur contre −10 mm). La plus mauvaise époque reste à 92 mm en hauteur, sous le seuil de 10 cm. Aux Saintes-Maries, la hauteur passe de +17 mm (base de Camargue est) à +10 mm. À Sète, le plan est légèrement meilleur (4 mm contre 5 mm) mais la hauteur passe de +1 mm à +21 mm.

Sur les 297 fixations de la base réelle à l'est de Marseille, 2 dépassent les seuils (pire hauteur 102 mm). Elles ne sont pas dans la moyenne.

## Dix jours, octobre 2026

Même banc, dix jours où la solution quotidienne de l'IGN contient les dix stations : 3, 6, 9, 12, 13, 15, 18, 22, 24 et 25 octobre. Les jours 27 et 30 septembre n'ont pas Sète dans le SINEX, le 21 octobre n'a pas Marseille, et Saint-Michel-l'Observatoire ne publie plus son fichier à partir du 27 octobre. Le 26 octobre et les jours du 9 au 12 novembre n'ont pas de solution quotidienne.

Le réseau ajoute TLTG (La Ciotat, 25 km à l'est de Marseille). C'est la seule station du répertoire 30 s, dans un rayon de 80 km, qui ferme un triangle de 20 à 60 km. Narbonne, Saintes-Maries nord, Saint-Gilles et les autres du SINEX n'ont pas de fichier 30 s (réponse 404). Pardailhan, l'Aigoual et la Sainte-Baume en ont un, mais un côté dépasse 60 km ou le relief dépasse 600 m : elles ne sont pas dans le réseau.

Sept stations sont un sommet. Les retirer ne laisse pas de triangle autour d'elles : la virtuelle est refusée les 720 époques, tous les jours (Agde, Montpellier, Camargue est, l'est de Marseille, Saint-Michel, La Ciotat). Les trois stations entourées, et Marseille, sont ci-dessous. Les seuils restent 5 cm et 10 cm.

| Jour | Cible | Base, fixées | Base, hauteur | Virtuelle, fixées | Fausses | Plan | Hauteur | Pire hauteur |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 3 oct. | Sète | 297 / 720 | +4 mm | 428 / 720 | 7 | 6 mm | +18 mm | +135 mm |
| 6 oct. | Sète | 214 / 720 | −23 mm | 514 / 720 | 1 | 6 mm | +1 mm | +142 mm |
| 9 oct. | Sète | 183 / 720 | −5 mm | 545 / 720 | 0 | 5 mm | +10 mm | +37 mm |
| 12 oct. | Sète | 225 / 720 | +1 mm | 327 / 720 | 0 | 4 mm | +21 mm | +40 mm |
| 13 oct. | Sète | 170 / 720 | −22 mm | 400 / 720 | 0 | 4 mm | +6 mm | −58 mm |
| 15 oct. | Sète | 275 / 720 | −3 mm | 549 / 720 | 0 | 3 mm | +3 mm | +24 mm |
| 18 oct. | Sète | 154 / 720 | +7 mm | 528 / 720 | 0 | 5 mm | +11 mm | −36 mm |
| 22 oct. | Sète | 276 / 720 | −7 mm | 548 / 720 | 0 | 3 mm | +17 mm | +36 mm |
| 24 oct. | Sète | 298 / 720 | −16 mm | 593 / 720 | 0 | 4 mm | +12 mm | +37 mm |
| 25 oct. | Sète | 221 / 720 | −9 mm | 516 / 720 | 0 | 6 mm | +9 mm | +49 mm |
| 3 oct. | Saintes-Maries | 237 / 720 | +7 mm | 514 / 720 | 0 | 7 mm | +1 mm | +39 mm |
| 6 oct. | Saintes-Maries | 329 / 720 | 0 mm | 598 / 720 | 0 | 4 mm | +1 mm | +28 mm |
| 9 oct. | Saintes-Maries | 319 / 720 | +2 mm | 575 / 720 | 0 | 3 mm | +20 mm | +47 mm |
| 12 oct. | Saintes-Maries | 277 / 720 | +16 mm | 557 / 720 | 0 | 5 mm | +10 mm | +40 mm |
| 13 oct. | Saintes-Maries | 205 / 720 | −12 mm | 575 / 720 | 0 | 4 mm | +13 mm | +39 mm |
| 15 oct. | Saintes-Maries | 215 / 720 | +1 mm | 566 / 720 | 0 | 4 mm | +22 mm | +47 mm |
| 18 oct. | Saintes-Maries | 250 / 720 | 0 mm | 561 / 720 | 0 | 4 mm | +20 mm | +44 mm |
| 22 oct. | Saintes-Maries | 140 / 720 | +21 mm | 576 / 720 | 0 | 4 mm | +23 mm | +38 mm |
| 24 oct. | Saintes-Maries | 266 / 720 | −1 mm | 615 / 720 | 0 | 7 mm | +16 mm | +32 mm |
| 25 oct. | Saintes-Maries | 206 / 720 | +4 mm | 601 / 720 | 0 | 6 mm | +22 mm | +61 mm |
| 3 oct. | Aix | 230 / 720 | +4 mm | 604 / 720 | 0 | 4 mm | −5 mm | −52 mm |
| 6 oct. | Aix | 211 / 720 | −38 mm | 553 / 720 | 0 | 10 mm | −3 mm | −39 mm |
| 9 oct. | Aix | 159 / 720 | −7 mm | 585 / 720 | 0 | 5 mm | +6 mm | +30 mm |
| 12 oct. | Aix | 219 / 720 | −10 mm | 606 / 720 | 0 | 5 mm | −9 mm | +92 mm |
| 13 oct. | Aix | 197 / 720 | −9 mm | 608 / 720 | 3 | 10 mm | −9 mm | −110 mm |
| 15 oct. | Aix | 53 / 720 | −16 mm | 615 / 720 | 0 | 5 mm | −1 mm | +30 mm |
| 18 oct. | Aix | 220 / 720 | +12 mm | 529 / 720 | 0 | 5 mm | +5 mm | +51 mm |
| 22 oct. | Aix | 136 / 720 | +2 mm | 549 / 720 | 0 | 6 mm | +1 mm | +36 mm |
| 24 oct. | Aix | 53 / 720 | +7 mm | 592 / 720 | 0 | 6 mm | −3 mm | −23 mm |
| 25 oct. | Aix | 103 / 720 | +1 mm | 605 / 720 | 0 | 6 mm | −2 mm | −41 mm |

| Cible | Fixées, médiane | Fixées, plus faible | Fausses, médiane | Fausses, pire jour | Plan, médiane | Hauteur, médiane | Pire époque |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Sète | 522 / 720 | 327 / 720 | 0 | 7 (le 3 oct.) | 4 mm | +10 mm | +142 mm (le 6 oct.) |
| Saintes-Maries | 575 / 720 | 514 / 720 | 0 | 0 | 4 mm | +18 mm | +61 mm (le 25 oct.) |
| Aix | 598 / 720 | 529 / 720 | 0 | 3 (le 13 oct.) | 6 mm | −2 mm | −110 mm (le 13 oct.) |

Le critère « zéro fausse fixation » tient 27 jours-cibles sur 30. Il ne tient pas trois fois : Sète le 3 octobre (7 fixations, pire +135 mm), Sète le 6 octobre (1 fixation, +142 mm), Aix le 13 octobre (3 fixations, −110 mm en hauteur et 60 mm en plan). Ces époques sont comptées à part : elles ne sont pas dans les moyennes. Les Saintes-Maries n'en ont aucune sur les dix jours. La base réelle à l'est de Marseille, elle, en a plusieurs jours (jusqu'à 34 le 6 octobre) : cette station n'est pas servie en virtuel, ce sont des fixations de la ligne réelle.

### Hauteur de Sète

Le triangle est le même les dix jours : Agde (Ashtech ASH701945E_M, 66 m, poids 0,62), Montpellier (Trimble TRM41249.00, 129 m, poids 0,23), Saintes-Maries (TRM41249.00 TZGD, 56 m, poids 0,15). La hauteur interpolée est 21 m au-dessus de Sète. L'ancre est toujours Agde.

Le demi-mètre n'explique pas les 21 mm. Le 12 octobre, le RINEX met l'antenne 0,50 m au-dessus du repère et le SINEX publie l'antenne : le repère est ramené de −0,50 m, et la base réelle Agde–Sète tombe à +1 mm. Un signe faux ferait 50 cm. Le 3 octobre, les deux fichiers sont déjà d'accord (hauteur 0 des deux côtés, récepteur Alloy 6.60) : on ne déplace rien, et l'écart virtuel est encore de +18 mm.

Les centres de phase non plus. Sur L1, le décalage vertical est 90,2 mm pour l'Ashtech d'Agde et 66,0 mm pour le Trimble de Sète. En combinaison sans ionosphère (L1 et L2), l'écart entre les deux antennes est d'environ 33 mm. La base réelle applique les deux calibrations `igs20` et reste au millimètre le 12 octobre : si elles étaient oubliées, cet écart se verrait sur la base, pas seulement sur la virtuelle. Le SINEX est en `igs14` et le banc en `igs20` : cela laisse quelques millimètres, pas deux centimètres.

Ce qui reste, c'est la troposphère du triangle. Le retard sec au zénith baisse d'environ 0,3 mm par mètre d'altitude. Vingt et un mètres, c'est environ 6 mm au zénith. La virtuelle est fabriquée sur la cible : la ligne fait presque 0 km, et le filtre ne laisse alors qu'1 mm à la troposphère. Il ne peut pas absorber ces 6 mm, qui passent dans la hauteur. La base réelle, à 22 km, dispose d'environ 45 mm et les absorbe. L'écart « virtuelle moins base » est positif les dix jours : 4, 6, 14, 15, 17, 20, 24, 24, 28 et 29 mm, médiane 19 mm. Le +21 mm du 12 octobre est le jour où la base elle-même était à +1 mm. Ce n'est pas un jour isolé.

Aix tempère cette lecture. Son triangle contient Saint-Michel à 628 m (poids 0,29), et le dénivelé interpolé n'est que de −2 m parce que la moyenne linéaire ne suit pas le retard réel. Pourtant la hauteur virtuelle d'Aix reste autour de −2 mm, pas de deux centimètres. Le dénivelé des sommets a la bonne taille pour Sète, et il ne suffit pas à expliquer Aix. La médiane de Sète, +10 mm, est le chiffre à retenir ; le +21 mm du 12 octobre est le haut de la série.

### Marseille, moins de quatre satellites

Marseille est dans un triangle les dix jours : Camargue est, l'est de Marseille (EXL2), Aix. Côtés 69, 42 et 44 km. La virtuelle n'est jamais servie.

| Jour | 0 satellite corrigé | Triangle ouvert |
| --- | --- | --- |
| 3 oct. | 711 | 9 |
| 6 oct. | 717 | 3 |
| 9 oct. | 720 | 0 |
| 12 oct. | 712 | 8 |
| 13 oct. | 709 | 11 |
| 15 oct. | 713 | 7 |
| 18 oct. | 717 | 3 |
| 22 oct. | 709 | 11 |
| 24 oct. | 703 | 17 |
| 25 oct. | 701 | 19 |

Les trois côtés ne parlent pas le même signal, et deux d'entre eux ne ferment aucun satellite.

- Camargue est – EXL2 : GPS L1C+L2X seulement. EXL2 (Trimble SPS855) n'a pas de Galiléo. Environ 8 satellites mesurés, 0 fermé, tous les jours.
- EXL2 – Aix : GPS L1+L5, L5X d'un côté et L5Q de l'autre, 9 jours sur 10. Le 9 octobre le lien retombe sur L2W, avec 2 satellites. 0 fermé dans les deux cas.
- Camargue est – Aix : L1C+L2W et Galiléo (E1X+E5X d'un côté, E1C+E5Q de l'autre). Celui-ci ferme, environ 8 à 11 satellites.

Un satellite n'entre dans la virtuelle que s'il est fermé sur les trois côtés. Deux côtés en ferment zéro : le compte est zéro, pas « trois satellites qui manquent de peu ». Les 701 à 720 époques à zéro satellite, c'est ça. Les autres époques sont un triangle ouvert, et l'on ne sert pas non plus.

Le mélange L2W/L2X est bien là, et il n'est pas un appariement. Sur L2, le moteur tient L2C (S, L, X) pour un même signal, et L2P (W) pour un autre. Les Trimble du RGP ont les deux. Les Leica GR50 d'Aix et de Marseille n'ont que L2W, plus L5Q, et pas de L2X. Le lien entre deux Trimble retient L2X, le plus peuplé. Le lien vers un Leica ne peut retenir que L2W. Les entiers des deux codes ne se comparent pas, donc le triangle ne ferme pas.

EXL2–Aix ne retient même pas L2. Le moteur garde le premier couple de bandes qui a au moins 4 satellites, et L1+L2 passe avant L1+L5. Le jour du choix, L2W commun aux deux stations était sous 4 satellites, L5Q et L5X en avaient assez : le lien reste sur L5 pour la journée. Ajouter La Ciotat ne change pas ce triangle : Marseille retirée reste dans Camargue est – EXL2 – Aix.

Le choix des codes n'est pas modifié : la fenêtre C-4 prépare la règle « un seul code L2 par réseau ». En attendant, le refus dit pourquoi. La phrase, les dix jours, est : « codes L2 incompatibles sur le côté PALI-EXL2 (2X), EXL2-AXPV (sans L2), PALI-AXPV (2W) ». Elle n'est posée que sur un refus, et seulement une fois que les trois côtés ont choisi. Un créneau de Sète la porte aussi (2W sur Agde–Montpellier, 2X sur les deux autres côtés) ; les créneaux où les trois côtés sont en 2W continuent d'être servis.

## Hauteur du point

Le cœur retire, à chaque sommet, un Saastamoinen d'humidité relative 0,5 projeté par Niell, puis interpole ce modèle à l'horizontale. L'interpolation vaut pour la hauteur barycentrique des sommets, pas pour celle de la cible. On remplace donc le modèle des sommets par le même modèle à la hauteur demandée. Le résidu humide estimé par le réseau reste interpolé. GPT3 n'est pas dans le moteur.

Même dix jours, mêmes seuils (5 cm, 10 cm), même filtre du rover (1 mm sur une ligne de longueur nulle). La colonne « avant » est celle du tableau précédent.

| Jour | Cible | Base, fixées | Base, hauteur | Virtuelle, fixées | Fausses | Plan | Hauteur avant | Hauteur | Pire hauteur |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 3 oct. | Sète | 297 / 720 | +4 mm | 439 / 720 | 7 | 6 mm | +18 mm | +8 mm | +124 mm |
| 6 oct. | Sète | 214 / 720 | −23 mm | 511 / 720 | 1 | 6 mm | +1 mm | −10 mm | +132 mm |
| 9 oct. | Sète | 183 / 720 | −5 mm | 551 / 720 | 0 | 5 mm | +10 mm | −1 mm | +26 mm |
| 12 oct. | Sète | 225 / 720 | +1 mm | 347 / 720 | 0 | 4 mm | +21 mm | +11 mm | +31 mm |
| 13 oct. | Sète | 170 / 720 | −22 mm | 411 / 720 | 0 | 4 mm | +6 mm | −4 mm | −68 mm |
| 15 oct. | Sète | 275 / 720 | −3 mm | 549 / 720 | 0 | 3 mm | +3 mm | −7 mm | −25 mm |
| 18 oct. | Sète | 154 / 720 | +7 mm | 534 / 720 | 0 | 4 mm | +11 mm | +1 mm | −46 mm |
| 22 oct. | Sète | 276 / 720 | −7 mm | 551 / 720 | 0 | 3 mm | +17 mm | +6 mm | +21 mm |
| 24 oct. | Sète | 298 / 720 | −16 mm | 588 / 720 | 0 | 4 mm | +12 mm | +2 mm | −29 mm |
| 25 oct. | Sète | 221 / 720 | −9 mm | 517 / 720 | 0 | 6 mm | +9 mm | −2 mm | −42 mm |
| 3 oct. | Saintes-Maries | 237 / 720 | +7 mm | 511 / 720 | 0 | 8 mm | +1 mm | −11 mm | −29 mm |
| 6 oct. | Saintes-Maries | 329 / 720 | 0 mm | 598 / 720 | 0 | 4 mm | +1 mm | −10 mm | −32 mm |
| 9 oct. | Saintes-Maries | 319 / 720 | +2 mm | 576 / 720 | 0 | 3 mm | +20 mm | +9 mm | +34 mm |
| 12 oct. | Saintes-Maries | 277 / 720 | +16 mm | 557 / 720 | 0 | 5 mm | +10 mm | −2 mm | −27 mm |
| 13 oct. | Saintes-Maries | 205 / 720 | −12 mm | 590 / 720 | 0 | 4 mm | +13 mm | +2 mm | +27 mm |
| 15 oct. | Saintes-Maries | 215 / 720 | +1 mm | 566 / 720 | 0 | 3 mm | +22 mm | +11 mm | +31 mm |
| 18 oct. | Saintes-Maries | 250 / 720 | 0 mm | 562 / 720 | 0 | 4 mm | +20 mm | +12 mm | +32 mm |
| 22 oct. | Saintes-Maries | 140 / 720 | +21 mm | 576 / 720 | 0 | 3 mm | +23 mm | +12 mm | +27 mm |
| 24 oct. | Saintes-Maries | 266 / 720 | −1 mm | 616 / 720 | 0 | 7 mm | +16 mm | +5 mm | +20 mm |
| 25 oct. | Saintes-Maries | 206 / 720 | +4 mm | 602 / 720 | 0 | 6 mm | +22 mm | +10 mm | +45 mm |
| 3 oct. | Aix | 230 / 720 | +4 mm | 604 / 720 | 0 | 4 mm | −5 mm | −2 mm | −50 mm |
| 6 oct. | Aix | 211 / 720 | −38 mm | 553 / 720 | 0 | 11 mm | −3 mm | +1 mm | −35 mm |
| 9 oct. | Aix | 159 / 720 | −7 mm | 585 / 720 | 0 | 6 mm | +6 mm | +10 mm | +34 mm |
| 12 oct. | Aix | 219 / 720 | −10 mm | 606 / 720 | 0 | 6 mm | −9 mm | −5 mm | +94 mm |
| 13 oct. | Aix | 197 / 720 | −9 mm | 609 / 720 | 3 | 10 mm | −9 mm | −6 mm | −108 mm |
| 15 oct. | Aix | 53 / 720 | −16 mm | 615 / 720 | 0 | 6 mm | −1 mm | +3 mm | +33 mm |
| 18 oct. | Aix | 220 / 720 | +12 mm | 523 / 720 | 0 | 5 mm | +5 mm | +8 mm | +58 mm |
| 22 oct. | Aix | 136 / 720 | +2 mm | 549 / 720 | 0 | 5 mm | +1 mm | +5 mm | +41 mm |
| 24 oct. | Aix | 53 / 720 | +7 mm | 592 / 720 | 0 | 6 mm | −3 mm | +1 mm | +17 mm |
| 25 oct. | Aix | 103 / 720 | +1 mm | 604 / 720 | 0 | 6 mm | −2 mm | +2 mm | −38 mm |

| Cible | Fixées, médiane | Fixées, plus faible | Fausses, pire jour | Plan, médiane | Hauteur avant | Hauteur | Pire époque |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Sète | 526 / 720 | 347 / 720 | 7 (le 3 oct.) | 4 mm | +10 mm | 0 mm | +132 mm (le 6 oct.) |
| Saintes-Maries | 576 / 720 | 511 / 720 | 0 | 4 mm | +18 mm | +7 mm | +45 mm (le 25 oct.) |
| Aix | 598 / 720 | 523 / 720 | 3 (le 13 oct.) | 6 mm | −2 mm | +2 mm | −108 mm (le 13 oct.) |

À Sète, le dénivelé interpolé est de +21 m. Le modèle retire environ 10 mm de hauteur, tous les jours, et la médiane passe de +10 mm à 0 mm. Le 12 octobre, elle passe de +21 mm à +11 mm, la base réelle restant à +1 mm. Aux Saintes-Maries, même dénivelé, la médiane passe de +18 mm à +7 mm. À Aix le dénivelé n'est que de −2 m (Saint-Michel à 628 m ne tire pas la moyenne linéaire) : la hauteur passe de −2 mm à +2 mm, elle ne bouge presque pas.

Le critère « zéro fausse fixation » tient toujours 27 jours-cibles sur 30, pas 30. Les trois cas sont les mêmes, décalés d'une dizaine de millimètres, encore au-delà de 10 cm : Sète le 3 octobre (7 fixations, pire +124 mm), Sète le 6 octobre (1 fixation, +132 mm), Aix le 13 octobre (3 fixations, −108 mm). Aucun cas nouveau. Les seuils ne sont pas baissés.

L'indicateur de qualité publie une incertitude troposphérique : 1 mm, plus 2 mm par kilomètre de distance moyenne aux sommets, plus 0,1 mm par mètre de dénivelé, plafond 5 cm. C'est la loi du filtre de ligne de base. Ici la distance moyenne dépasse 25 km, donc l'indicateur affiche 50 mm pour les trois cibles. Ce plafond est celui d'une ligne qui n'a pas été corrigée.

On ne le donne pas au filtre du rover. Un essai au plafond, le 12 octobre, fait passer Aix de 0 à 38 fausses fixations (hauteur moyenne −19 mm) et Sète à −34 mm avec 2 fausses fixations. Un essai à 15 mm, les 3, 6, 12 et 13 octobre, n'enlève aucune des fixations au-delà de 10 cm et décale la hauteur moyenne d'un à deux centimètres vers le bas. Le banc garde donc 1 mm, le réglage mesuré sur une ligne de longueur nulle. Le biais que ce millimètre empêchait d'absorber est celui que le modèle d'altitude retire.

## Un seul code L2, et les trois jours qui restent faux

La branche de la #177 est fusionnée ici, sans être poussée. Le banc donne au cœur les codes de phase de l'en-tête RINEX. Le réseau retient L2W pour toutes les stations, tous les jours : chacune le déclare, et aucun récepteur n'est un UM980.

### Marseille

Les deux côtés qui passent par EXL2 ne ferment toujours pas. EXL2 déclare L2W mais ne le suit que sur peu de satellites : ces côtés sont en `G 1C+2W` avec 0 ou 2 satellites mesurés, et 0 fermé. Le côté Camargue est – Aix, lui, ferme (environ 8 à 11). Quelques époques arrivent quand même à 4 satellites. Le rover ne fixe presque pas, et quand il fixe c'est souvent faux.

| Jour | Époques servies | Fixées | Fausses | Pire hauteur |
| --- | --- | --- | --- | --- |
| 3 oct. | 0 | 0 | 0 | — |
| 6 oct. | 16 | 0 | 0 | — |
| 9 oct. | 30 | 0 | 0 | — |
| 12 oct. | 56 | 0 | 0 | — |
| 13 oct. | 12 | 0 | 0 | — |
| 15 oct. | 24 | 0 | 0 | — |
| 18 oct. | 78 | 35 | 23 | −182 mm |
| 22 oct. | 71 | 0 | 0 | — |
| 24 oct. | 135 | 8 | 8 | −16 mm |
| 25 oct. | 120 | 41 | 41 | −352 mm |

C'est le coût déjà noté par la #177 : forcer L2W fait enfin parler le même code, mais EXL2 n'a pas de voie étroite solide sur ce code. On ne change pas la règle.

### Les trente cas

Même dix jours, mêmes seuils. « Avant » est le banc de la section précédente (modèle d'altitude, filtre à 1 mm). « Après » ajoute le code L2 unique.

| Jour | Cible | Fixées | Fausses avant | Fausses | Plan | Hauteur avant | Hauteur | Pire hauteur |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 3 oct. | Sète | 442 / 720 | 7 | 7 | 6 mm | +8 mm | +10 mm | +124 mm |
| 6 oct. | Sète | 518 / 720 | 1 | 2 | 6 mm | −10 mm | −10 mm | +126 mm |
| 9 oct. | Sète | 585 / 720 | 0 | 0 | 5 mm | −1 mm | −1 mm | +34 mm |
| 12 oct. | Sète | 485 / 720 | 0 | 0 | 5 mm | +11 mm | +16 mm | +40 mm |
| 13 oct. | Sète | 379 / 720 | 0 | 0 | 4 mm | −4 mm | −3 mm | −20 mm |
| 15 oct. | Sète | 612 / 720 | 0 | 0 | 2 mm | −7 mm | −7 mm | −25 mm |
| 18 oct. | Sète | 579 / 720 | 0 | 0 | 4 mm | +1 mm | +2 mm | −46 mm |
| 22 oct. | Sète | 578 / 720 | 0 | 0 | 3 mm | +6 mm | +6 mm | +21 mm |
| 24 oct. | Sète | 588 / 720 | 0 | 0 | 4 mm | +2 mm | +2 mm | −29 mm |
| 25 oct. | Sète | 517 / 720 | 0 | 0 | 6 mm | −2 mm | −2 mm | −42 mm |
| 3 oct. | Saintes-Maries | 581 / 720 | 0 | 0 | 7 mm | −11 mm | −10 mm | −27 mm |
| 6 oct. | Saintes-Maries | 623 / 720 | 0 | 0 | 4 mm | −10 mm | −10 mm | −32 mm |
| 9 oct. | Saintes-Maries | 628 / 720 | 0 | 0 | 3 mm | +9 mm | +10 mm | +32 mm |
| 12 oct. | Saintes-Maries | 609 / 720 | 0 | 0 | 4 mm | −2 mm | −1 mm | −27 mm |
| 13 oct. | Saintes-Maries | 619 / 720 | 0 | 0 | 4 mm | +2 mm | +2 mm | +27 mm |
| 15 oct. | Saintes-Maries | 608 / 720 | 0 | 0 | 2 mm | +11 mm | +9 mm | +24 mm |
| 18 oct. | Saintes-Maries | 616 / 720 | 0 | 0 | 4 mm | +12 mm | +12 mm | +29 mm |
| 22 oct. | Saintes-Maries | 611 / 720 | 0 | 0 | 3 mm | +12 mm | +12 mm | +27 mm |
| 24 oct. | Saintes-Maries | 616 / 720 | 0 | 0 | 7 mm | +5 mm | +5 mm | +20 mm |
| 25 oct. | Saintes-Maries | 602 / 720 | 0 | 0 | 6 mm | +10 mm | +10 mm | +45 mm |
| 3 oct. | Aix | 604 / 720 | 0 | 0 | 4 mm | −2 mm | −1 mm | −50 mm |
| 6 oct. | Aix | 553 / 720 | 0 | 0 | 11 mm | +1 mm | +1 mm | −35 mm |
| 9 oct. | Aix | 585 / 720 | 0 | 0 | 6 mm | +10 mm | +10 mm | +34 mm |
| 12 oct. | Aix | 606 / 720 | 0 | 0 | 6 mm | −5 mm | −5 mm | +94 mm |
| 13 oct. | Aix | 609 / 720 | 3 | 3 | 10 mm | −6 mm | −6 mm | −108 mm |
| 15 oct. | Aix | 615 / 720 | 0 | 0 | 6 mm | +3 mm | +2 mm | +33 mm |
| 18 oct. | Aix | 523 / 720 | 0 | 0 | 5 mm | +8 mm | +8 mm | +58 mm |
| 22 oct. | Aix | 549 / 720 | 0 | 0 | 5 mm | +5 mm | +5 mm | +41 mm |
| 24 oct. | Aix | 592 / 720 | 0 | 0 | 6 mm | +1 mm | +1 mm | +17 mm |
| 25 oct. | Aix | 604 / 720 | 0 | 0 | 6 mm | +2 mm | +2 mm | −38 mm |

| Cible | Fixées, médiane | Fausses, pire jour | Hauteur avant | Hauteur | Pire époque |
| --- | --- | --- | --- | --- | --- |
| Sète | 548 / 720 | 7 (le 3 oct.) | 0 mm | +1 mm | +126 mm (le 6 oct.) |
| Saintes-Maries | 614 / 720 | 0 | +7 mm | +7 mm | +45 mm (le 25 oct.) |
| Aix | 598 / 720 | 3 (le 13 oct.) | +2 mm | +2 mm | −108 mm (le 13 oct.) |

Le critère « zéro fausse fixation » tient 27 jours-cibles sur 30. Le 6 octobre à Sète, le code L2 unique ajoute une fixation fausse (1 devient 2). Les deux autres cas sont inchangés.

### Ce que montrent les époques fausses

On a rejoué les trois jours en remettant la cible dans le réseau, pour comparer, satellite par satellite et en double différence, l'ionosphère interpolée à celle de la liaison réelle. Le triangle ne compte aucun échec de fermeture sur ces époques.

| Jour | Heure GPS | Durée | Satellites | Fermeture iono | Gradient | Erreur d'interpolation | Élévation la plus basse |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 3 oct., Sète | 12 h 13 | 3 min 30 | 5 | 0 mm | 369 mm/km | 8 à 16 mm | 45° |
| 6 oct., Sète | 12 h 13 | 1 min | 6 | 0 mm | 301 mm/km | 12 à 17 mm | 34° |
| 13 oct., Aix | 16 h 18 | 1 min 30 | 4 | 0 mm | 352 mm/km | 3 mm | 52° |

Les fixations justes du même jour ont les mêmes ordres de grandeur, ou de pires. À Sète le 6 octobre, 301 mm/km est la médiane des fixations justes, pas une queue. À Aix, la fermeture ionosphérique médiane des fixations justes est 378 mm, alors qu'elle est nulle sur les trois époques fausses : refuser les fortes fermetures garderait les fausses et écarterait les justes. L'erreur d'interpolation des époques fausses (3 à 17 mm) est celle des époques justes (médianes 9, 14 et 9 mm). Le résidu non dispersif non plus ne les distingue pas (5 à 18 mm, contre des médianes de 10 à 19 mm).

Ce ne sont pas des jours d'orage. Indice Kp du GFZ : le 3 octobre, 1,3 à 12 h TU (maximum du jour 2,7) ; le 6, 2,3 à 12 h TU (maximum 3,0) ; le 13, 2,3 dans le créneau de 15 h (maximum 3,3). Dst temps réel de Kyoto, à l'heure de la rafale : +3 nT, −32 nT et −7 nT. L'orage du mois est le 10 octobre (Kp 7,3), qui n'est pas dans les dix jours.

La rafale est courte, avec 4 à 6 satellites tous hauts, puis la hauteur revient. À Aix elle décroît de −108 mm à −13 mm en dix minutes sans que le gradient change. Le garde-fou demandé, refuser quand le gradient ou le résidu d'interpolation dépasse un seuil, ne sépare pas ces époques des autres. On ne le pose pas : un seuil calé sur elles refuserait une grande part des fixations justes, et un seuil plus haut les laisserait passer.

## Sept satellites corrigés

On sert seulement si deux comptes sont atteints ensemble : au moins N satellites corrigés, et au moins M satellites fermés sur chacun des trois côtés. Les couples essayés sont N = 5, 6, 7, 8 et M = 4, 5, 6. Chaque couple a son propre filtre : une époque refusée n'est pas vue par les suivantes. Les seuils de fausse fixation restent 5 cm et 10 cm. Le tableau couvre les trente cas et Marseille.

| N | M | Fausses, 30 cas | Époques fixées, 30 cas | Fausses, Marseille | Époques fixées, Marseille |
| --- | --- | --- | --- | --- | --- |
| 5 | 4 | 7 | 16 770 | 5 | 5 |
| 5 | 5 | 7 | 16 770 | 5 | 5 |
| 5 | 6 | 1 | 15 503 | 0 | 0 |
| 6 | 4 | 1 | 15 503 | 0 | 0 |
| 6 | 5 | 1 | 15 503 | 0 | 0 |
| 6 | 6 | 1 | 15 503 | 0 | 0 |
| 7 | 4 | 0 | 13 128 | 0 | 0 |
| 7 | 5 | 0 | 13 128 | 0 | 0 |
| 7 | 6 | 0 | 13 128 | 0 | 0 |
| 8 | 4 | 0 | 9 382 | 0 | 0 |
| 8 | 5 | 0 | 9 382 | 0 | 0 |
| 8 | 6 | 0 | 9 382 | 0 | 0 |

La fausse qui reste à N = 6 est une époque à Sète le 6 octobre : 6 satellites corrigés, et au moins 6 fermés sur chaque côté. Monter M jusqu'à 6 ne l'enlève pas. À N = 7, M = 4, 5 et 6 donnent le même tableau : un satellite corrigé est déjà fermé sur les trois côtés, donc le minimum par côté vaut au moins N.

Le couple le moins strict sans fausse fixation, Marseille comprise, est N = 7 et M = 4. C'est la règle du service. Aucun couple plus souple de la grille n'y arrive. L'en-tête `X-VBS-Quality` publie `n_sat` et `fermes_min` dans les deux cas, servi ou refusé. Le refus dit le compte, par exemple « 6 satellites corrigés, minimum 6 fermés par côté », sauf quand la cause est déjà des codes L2 différents.

Marseille n'est plus servie du tout (0 époque sur 720, les dix jours). Les côtés d'EXL2 restent à 0 satellite fermé : la règle les écarte, elle ne les répare pas. La version fine du choix L2, d'après les satellites réellement suivis, est en cours ailleurs. On ne la refait pas ici. Quand elle arrivera, Marseille sera rejouée.

| Cible | Fixées avant | Fixées | Fausses avant | Fausses | Hauteur | Pire époque |
| --- | --- | --- | --- | --- | --- | --- |
| Sète | 548 / 720 | 477 / 720 | 7 | 0 | +3 mm | +43 mm (le 25 oct.) |
| Saintes-Maries | 614 / 720 | 571 / 720 | 0 | 0 | +7 mm | +40 mm (le 12 oct.) |
| Aix | 598 / 720 | 293 / 720 | 3 | 0 | +9 mm | +58 mm (le 18 oct.) |
| Marseille | — | 0 / 720 | 41 | 0 | — | — |

« Avant » est la section précédente. Les médianes de hauteur sont celles des dix jours. Aix perd environ la moitié de ses fixations : beaucoup d'époques n'avaient que 6 satellites corrigés. Elles étaient justes, et on ne les sert plus.

## Règle L2 fine, Marseille servie

La version fine de la #177 est fusionnée ici, sans être poussée. Le réseau reste en L2W. Une base qui suit réellement l'autre code sur au moins une fois et demie plus de satellites le prend sur toutes ses liaisons. EXL2 passe en L2C. Le 3 octobre, les côtés Camargue – EXL2 et EXL2 – Aix mesurent 7 satellites et en ferment 5, au lieu de 0. La règle de service reste 7 satellites corrigés et 4 fermés par côté.

Zéro fausse fixation sur les quarante cas (les trente, plus Marseille les dix jours). Les trente cas gardent les mêmes époques fixées que dans la section précédente. Marseille est servie, et elle fixe.

| Jour | Époques servies | Fixées | Fausses | Hauteur |
| --- | --- | --- | --- | --- |
| 3 oct. | 171 | 62 | 0 | −16 mm |
| 6 oct. | 77 | 40 | 0 | −18 mm |
| 9 oct. | 260 | 136 | 0 | −20 mm |
| 12 oct. | 195 | 81 | 0 | −22 mm |
| 13 oct. | 162 | 87 | 0 | −4 mm |
| 15 oct. | 199 | 107 | 0 | −26 mm |
| 18 oct. | 256 | 49 | 0 | −25 mm |
| 22 oct. | 171 | 16 | 0 | −6 mm |
| 24 oct. | 337 | 153 | 0 | −23 mm |
| 25 oct. | 349 | 216 | 0 | −22 mm |

Médiane : 84 époques fixées sur 720, hauteur −21 mm. La pire hauteur est −26 mm, sous le seuil de 10 cm. Beaucoup d'époques restent refusées : le côté le moins fourni n'atteint pas 7 satellites corrigés. Deux codes différents sur un côté (L2W d'un bout, L2C de l'autre) ne sont plus donnés comme motif de refus : c'est le choix du cœur.

### Hauteur de Marseille

Le décalage de −21 mm est le même les dix jours. Il ne vient ni de la hauteur d'antenne, ni de l'ANTEX, ni du point SINEX.

Les dix jours, le RINEX et le SINEX mettent l'antenne de Marseille à 0,0685 m au-dessus du repère. Les deux fichiers s'accordent, le repère n'est pas déplacé, et le point comparé est le point de référence de l'antenne. Aix, EXL2 et Camargue est ont une excentricité nulle des deux côtés. Un signe faux, ou ce 68,5 mm compté deux fois, ferait 7 cm ou 14 cm. La base réelle Aix–Marseille, mêmes antennes, mêmes fichiers, reste entre −12 mm et +16 mm (un jour à +38 mm). Le 12 octobre elle est à +10 mm. Le 68,5 mm est donc le vrai décalage, et il est appliqué une fois.

Le GR50 est le récepteur. L'antenne est une Trimble Zephyr 3, `TRM57971.00 NONE`, la même qu'à Aix. Dans `igs20`, le centre de phase vertical est 64,2 mm en L1 et 58,3 mm en L2. La combinaison sans ionosphère vaut 73 mm. Le SINEX, calculé en `igs14`, avait 64,9 mm et 58,0 mm, soit 76 mm sans ionosphère : 2 mm d'écart. EXL2 (Zephyr 2, `TRM55971.00`) s'écarte de 7 mm entre les deux fichiers, Camargue est (`TRM115000.00`) de 2 mm. Pondéré par le triangle, cela fait environ 2 mm à Marseille. L'ANTEX du GR50 n'existe pas : ce n'est pas une antenne, et rien de ce côté ne fait 21 mm.

Le triangle est le même les dix jours : Camargue est (60 m, poids 0,27), EXL2 (70 m, poids 0,57), Aix (229 m, poids 0,17). Marseille est à 62 m. Le dénivelé interpolé est +32 m, soit 9,7 mm de retard zénithal. Le modèle d'altitude, celui qui a ramené Sète de +10 mm à 0 mm pour un dénivelé de +21 m, retire déjà ces 9,7 mm. Sète et Marseille sont toutes les deux sous leur barycentre : ce terme, avant correction, relevait la hauteur. Il ne produit pas un biais négatif.

Ce qui reste, c'est le retard que le modèle standard ne porte pas, transporté depuis l'ancre. L'ancre est toujours Aix, à 24 km et 167 m plus haut : 50 mm de retard zénithal à ramener. Le filtre du rover, sur une ligne de longueur nulle, n'a que 1 mm de liberté pour la troposphère et range le reste dans la hauteur. Le 12 octobre, les 81 fixations ont une hauteur médiane de −23 mm, et l'écart non dispersif avec Marseille remise dans le réseau est de 15 mm (médiane de l'écart quadratique, en double différence). C'est la taille d'un retard zénithal d'une dizaine de millimètres que le filtre ne peut pas absorber. Les jours où le plan dépasse 15 mm, ou qui ne fixent presque pas (13 et 22 octobre), la moyenne de hauteur se rapproche de zéro : le biais net se voit quand la fixation est propre.

## Refaire le calcul

```text
python bench/vrs/telecharger.py DOSSIER
gnss-vrs preuve --reseau toulouse --jour 2026-285 --donnees DOSSIER
gnss-vrs preuve --reseau marseille --jour 2026-299 --donnees DOSSIER
gnss-vrs preuve --reseau rgp --jour 2026-285 --donnees DOSSIER
```

`telecharger.py` ne fait que lire les archives publiques et décompresser les gzip. Le jour `2026-299` avec `--reseau rgp` s'arrête : il n'y a pas de SINEX quotidien. `--sonde FICHIER` écrit, pour chaque fixation, la fermeture du triangle, le gradient et l'écart avec la cible remise dans le réseau.
