# Support sol et toit-terrasse d'antenne GNSS : notice

Support pour l'antenne d'une base posée au sol, sur une dalle ou sur une toiture-terrasse (voir [`README.md`](README.md)). Fichier source : [`support-sol.scad`](support-sol.scad) (OpenSCAD, paramétrique). Rendu : [`support-sol.png`](support-sol.png). Il réutilise la tête de réglage d'aplomb du [support mural](support-mural.md) (`use <support-mural.scad>`) : même disque, mêmes trois vis de calage, même plateau, même boulon 5/8"-11 UNC, même procédure de réglage (support-mural.md, section 6).

Principe : la rigidité vient de la semelle (tôle découpée au laser), des quatre goussets soudés et du tube du commerce. La seule pièce imprimée est le manchon qui coiffe le tube et porte le disque de la tête, avec le plateau si l'on choisit de l'imprimer. Un plateau en tôle découpée au laser est possible (voir 3).

## 1. Avertissement

Ce support n'a pas été validé par un essai de charge, de vent ni de vieillissement. Les chiffres de la section 5 sont des ordres de grandeur à refaire pour le site (vent local, hauteur de la toiture, règles de l'immeuble). Une toiture-terrasse a ses propres règles : **ne pas percer une étanchéité** ; sur un toit, préférer la semelle lestée (rien n'est percé) et demander l'accord du syndic ou du propriétaire.

## 2. Combinaisons

| Cas | Fixation | Mât | Haubans | Pièces découpées | Pièces imprimées |
|---|---|---|---|---|---|
| Toit-terrasse ou sol, rien n'est percé | `fixation = "lestee"` : semelle de 600 x 600 mm, quatre dalles béton de 250 x 250 x 40 mm posées dans les quadrants (23 kg estimés) | 1 000 mm (plan d'antenne à 1,05 m, voir README EX-06) | Oui (quatre câbles) | semelle, 4 goussets, collerette, (plateau) | manchon, plateau |
| Dalle béton ou plot maçonné | `fixation = "chevillee"` : platine de 280 x 280 mm, 4 chevilles M10 | 500 mm sans haubans, ou 1 000 mm haubanné | Selon la longueur | semelle, 4 goussets, (collerette), (plateau) | manchon, plateau |
| Essai ou terrain provisoire | semelle lestée, tube court | 500 mm | Non | idem lestée | manchon, plateau |

Les cotes entre parenthèses sont les valeurs par défaut du fichier. Le fichier refuse de compiler si le mât dépasse 600 mm sans haubans (`mat_long_sans_hauban`) ou si la semelle est trop petite pour la flèche nord et les trous de hauban.

## 3. Pièces, export et découpe laser

Variables : `piece` = `"assemblage"`, `"semelle"`, `"gousset"`, `"collerette"`, `"manchon"`, `"plateau"`, `"planche"` ; `sortie` = `"3d"` (défaut) ou `"laser"` (dessin 2D) ; `fixation` = `"lestee"` ou `"chevillee"` ; `azimut_tete` (azimut de l'axe +y de la tête, 0 par défaut : la flèche nord pointe vers +y).

```sh
# Pièces 3D (STL) : semelle, gousset, collerette, manchon (à imprimer), plateau (à imprimer)
openscad -D 'piece="manchon"' -o manchon.stl support-sol.scad
# Découpe laser (DXF) : les tôles ; « planche » regroupe semelle, plateau, collerette et 4 goussets
openscad -D 'sortie="laser"' -D 'piece="semelle"'    -o semelle.dxf    support-sol.scad
openscad -D 'sortie="laser"' -D 'piece="gousset"'    -o gousset.dxf    support-sol.scad
openscad -D 'sortie="laser"' -D 'piece="collerette"' -o collerette.dxf support-sol.scad
openscad -D 'sortie="laser"' -D 'piece="plateau"'    -o plateau.dxf    support-sol.scad
openscad -D 'sortie="laser"' -D 'piece="planche"'    -o planche.dxf    support-sol.scad
# Rendu
openscad -D 'piece="assemblage"' -o support-sol.png --imgsize=1200,900 \
  --camera=0,0,520,68,0,30,3300 --projection=p support-sol.scad
```

Vérification faite le 3 novembre 2026 (OpenSCAD 2021.01) : chaque pièce compile et s'exporte (STL pour semelle, gousset, collerette, manchon, plateau et assemblage ; DXF pour semelle, gousset, collerette, plateau et planche, dans les deux modes de fixation pour la semelle) ; les exports de contrôle sont dans `/tmp/scad-test-sol/` et `/tmp/scad-test-laser/`, non versionnés.

| Pièce | Rôle | Fabrication | Quantité |
|---|---|---|---|
| `semelle` | Plaque d'assise : trous de hauban au milieu des quatre côtés, flèche nord découpée, quatre trous M10 aux coins en mode chevillé | Laser, tôle 4 à 5 mm (inox) ou 6 à 8 mm (aluminium) | 1 |
| `gousset` | Triangle soudé entre la semelle et le tube (chanfrein de 8 mm pour le cordon) | Laser, même tôle que la semelle | 4 |
| `collerette` | Anneau à quatre oreilles pour les haubans ; elle repose sur un collier de serrage inox du commerce serré sur le tube sous le manchon | Laser, tôle de 5 mm | 1 (si haubans) |
| `manchon` | Coiffe le tube, serré par deux vis M6 sur une fente, porte le disque de la tête (perçages de l'embase murale) ; le tube vient en butée sous le disque | Impression (ASA) ou usinage | 1 |
| `plateau` | Plateau de la tête, boulon 5/8" au centre, flèche nord, niveau à bulle | Impression (ASA/PETG) **ou** laser (plateau métal) | 1 |
| Tube | Mât en acier galvanisé, inox ou aluminium, 40 x 3 mm (`tube_d`) | Commerce ; soudé à la semelle par un serrurier avec les goussets | 1 |

Détails du plateau métal : trou central pour le boulon 5/8" (tête sous le plateau, il y a place), trois trous M6 de maintien, aucun trou aux vis de calage (le dôme appuie sur la tôle), flèche nord découpée sans îlot ; le niveau à bulle se colle sur la languette opposée, sans trou. La lettre N gravée n'existe qu'en version imprimée. Le dépassement du filetage au-dessus d'un plateau métal vaut la longueur sous tête du boulon moins l'épaisseur de la tôle : vérifier que l'antenne s'appuie avant de buter sur le bout du boulon.

Conseils au découpeur :

- Joindre le DXF, la matière et l'épaisseur. Le dessin 2D n'a pas d'épaisseur : la donner dans la commande.
- Aucun trou plus petit que l'épaisseur de la tôle ; la flèche nord de la semelle (tige de 5 mm) convient jusqu'à 5 mm de tôle environ, au-delà la remplacer par un pointeau.
- Demander l'ébavurage et, pour l'aluminium, un chanfrein des arêtes.
- Souder (serrurier) : l'inox 304 ou 316 et l'aluminium se soudent au TIG ; **ne pas souder un tube galvanisé sans retirer le zinc** (fumées toxiques) : soit un tube inox ou acier brut galvanisé à chaud après soudure, soit une platine de tube du commerce boulonnée (bride dont l'entraxe est à reporter dans le fichier).

## 4. Matériaux et épaisseurs

### 4.1 Choix conseillés

| Pièce | Premier choix | Autre choix | À éviter |
|---|---|---|---|
| Semelle, goussets, collerette | Inox 304 (316 en bord de mer), 4 à 5 mm | Aluminium 5083 ou 6061, 6 à 8 mm | Acier brut non protégé ; contreplaqué (gabarit seulement) |
| Tube du mât | Inox ou acier galvanisé à chaud | Aluminium (isoler du contact inox/alu humide) | Plastique |
| Manchon | ASA imprimé | PETG, en intérieur ou à l'ombre | PLA |
| Plateau | Tôle laser (inox 4 mm ou aluminium 6 mm) | ASA imprimé | PLA |
| Gabarits d'essai | Contreplaqué ou PMMA découpé au laser, pour vérifier le plan avant la tôle | | Ne pas les utiliser en service |

### 4.2 Tableau comparatif

Valeurs usuelles de matériaux, non issues d'une source consultée ; les coûts ne sont pas constatés.

| Matériau | Rigidité (module d'Young) | Fluage sous charge permanente | Tenue aux UV | Dilatation (par K) | Corrosion | Coût |
|---|---|---|---|---|---|---|
| Inox 304 / 316 | ≈ 190 GPa | Négligeable à température ambiante | Insensible | ≈ 16 x 10⁻⁶ | Bonne ; 316 meilleur en bord de mer | À demander au découpeur |
| Acier galvanisé | ≈ 210 GPa | Négligeable | Insensible | ≈ 12 x 10⁻⁶ | Bonne si le zinc est intact ; zinc brûlé à la soudure | À demander |
| Aluminium 5083 / 6061 | ≈ 70 GPa | Négligeable à température ambiante | Insensible | ≈ 23 x 10⁻⁶ | 5083 bon en milieu marin ; couple galvanique avec l'inox en présence d'eau | À demander |
| ASA imprimé | ≈ 2 GPa | Sensible : cède sous charge permanente, surtout au soleil | Bonne | ≈ 90 x 10⁻⁶ | Insensible | Filament, quelques euros par pièce (estimation) |
| PETG imprimé | ≈ 2 GPa | Sensible | Moyenne, jaunit et se fragilise | ≈ 60 x 10⁻⁶ | Insensible | Idem |
| PLA imprimé | ≈ 3 GPa | Très sensible, ramollit vers 55 à 60 °C | Mauvaise | ≈ 70 x 10⁻⁶ | Insensible | Idem ; **proscrit** |
| Contreplaqué marine / PMMA | ≈ 5 à 10 GPa / ≈ 3 GPa | Sensible / sensible | Mauvaise / moyenne | Faible / ≈ 70 x 10⁻⁶ | Gonfle à l'humidité / insensible | Gabarits seulement |

Conséquence : toute pièce qui reprend le vent ou l'aplomb est en métal ; le plastique ne sert que de manchon et de plateau, qui ne portent que l'antenne (≈ 0,5 kg pour l'ANT3B ; voir README pour les antennes plus lourdes). Les deux alliages d'aluminium se dilatent presque deux fois plus que l'acier (README 5.2) : pour viser moins de 0,5 mm de variation, préférer l'inox ou l'acier.

## 5. Ordres de grandeur (à refaire pour le site)

Hypothèses : vent de 100 km/h (pression dynamique ≈ 463 Pa, README 5.2), antenne et tête de 0,016 m² (force ≈ 9 N), coefficient 1,2 pour le tube. Mât de 1 m, tube aluminium 40 x 3 mm.

- Force sur le tube : 463 x 1,2 x 0,04 m² ≈ 22 N, appliquée à 0,5 m. Moment de renversement ≈ 9 N x 1,05 m + 22 N x 0,5 m ≈ 21 N·m.
- Semelle lestée : semelle d'aluminium de 6 mm (≈ 6 kg) plus quatre dalles (≈ 23 kg) : ≈ 29 kg, bras de levier de 0,3 m jusqu'à l'arête : ≈ 85 N·m de moment résistant, soit un coefficient d'environ 4. Glissement : force de 31 N contre ≈ 110 N de frottement (coefficient 0,4, à vérifier sur le revêtement). Une toiture-terrasse peut subir des rafales plus fortes et le vent s'y accélère : ne pas s'en tenir à ces chiffres.
- Flèche du mât en tête, sans haubans : δ = F L³ / (3 E I). Pour 1 m en aluminium 40 x 3 mm : ≈ 1,4 mm, supérieur à la limite d'1 mm du README (EX-12) : d'où les haubans au-delà de 600 mm. Pour 0,6 m : ≈ 0,24 mm. Pour 1 m en acier 33,7 x 2,9 mm : ≈ 0,8 mm.
- Haubans : quatre câbles inox de la collerette aux trous de la semelle. Ils ne raidissent que s'ils sont tendus ; leur tension varie avec la température et l'aplomb se reprend par la tête de réglage. Contrôler l'aplomb au retournement avant et après le premier cycle de saisons.

## 6. Montage

1. **Essais à blanc.** Poser les pièces imprimées sur le tube réel ; essayer les écrous M6 dans le manchon et le boulon 5/8" dans le plateau.
2. **Implantation.** Choisir l'emplacement selon README, section 5 (horizon, 1 m au-dessus des surfaces réfléchissantes EX-06, distance aux émetteurs EX-08/09). Orienter la semelle : la flèche découpée pointe vers le nord géographique si `azimut_tete = 0` ; sinon régler `azimut_tete` à l'azimut de l'axe +y de la tête.
3. **Semelle.** Lestée : poser la semelle sur une surface plane, protégée par un feutre ou un tapis anti-vibration sur une toiture, puis les quatre dalles dans les quadrants (couloirs libres pour les goussets et les haubans). Chevillée : percer avec la semelle comme gabarit, sceller ou cheviller (notice du fabricant, tige filetée M10).
4. **Tube soudé.** Faire souder le tube au centre de la semelle, d'équerre, avec les quatre goussets, par un serrurier. La verticalité se règle ensuite par la tête, pas à la soudure.
5. **Collerette et haubans** (si prévus). Serrer un collier inox du commerce sur le tube, passer la collerette dessus, puis le manchon. Câbles inox de 3 mm, serre-câbles ou manilles, tendeurs. Les tendre légèrement et également.
6. **Manchon.** Insérer les écrous M6 des oreilles et ceux de la tête, coiffer le tube (butée sous le disque), serrer les deux vis M6.
7. **Tête.** Vis de calage, plateau, vis de maintien, aplomb, blocage, antenne, orientation nord, hauteur ARP : voir support-mural.md, sections 5 (étapes 7 à 9), 6, 7 et 8. Le niveau à bulle est sur la languette opposée à la flèche nord.

## 7. Limites

- Fluage du manchon et du plateau imprimés : voir support-mural.md, section 9. Le manchon ne porte que l'antenne ; un plateau métal supprime le fluage au droit des vis de calage.
- Non validé : aucun essai de charge, de vent ni de cyclage thermique. Essai de charge de 20 N au niveau de l'antenne (déplacement sous 1 mm, retour à zéro) avant usage en référence.
- Soudure et tube galvanisé : voir 3.
- Toiture : ne pas percer l'étanchéité ; masse totale admissible par la dalle à vérifier avec le propriétaire.
- Antennes lourdes (choke ring de 9,5 à 10 kg) : ce support n'est pas dimensionné pour elles.
- Une mesure de référence indépendante reste nécessaire (README 4.4).
