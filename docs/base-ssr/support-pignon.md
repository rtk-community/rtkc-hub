# Mât mural coulissant (pignon, façade) : notice

Support d'antenne de la base expérimentale SSR, à la demande du propriétaire (6/11/2026). Il
remplace le support mural à bras ([`support-mural.md`](support-mural.md)), refusé pour un mât sur
pignon. Fichier source : [`support-pignon.scad`](support-pignon.scad) (OpenSCAD, paramétrique).
Plans : [`plans/`](plans/) (PDF, DXF, SVG).

![Mât sur pignon](plans/pignon/assemblage.png)

## 1. Principe

- **Tube rond vertical**, tenu au mur par **deux pattes à déport**, soit **4 points de fixation**
  (2 chevilles par patte).
- **Tube intérieur coulissant**, pour **dépasser le faîtage** : l'antenne voit tout le ciel, et le
  toit comme le mur restent sous son horizon, ce qui réduit le multitrajet.
- **Câble d'antenne dans le tube** : il entre par un passe-câble en bas du tube extérieur, et sort
  par une fenêtre latérale du manchon, juste sous la platine.
- **Niveaux à bulle** : une pince à deux niveaux tubulaires à 90° sur le mât (aplomb sur deux
  axes), un niveau circulaire sur la platine.
- **Platine multi-axes** :
  - inclinaison sur deux axes par 3 vis de calage à 120° ;
  - orientation nord par des trous oblongs (± 20°) ;
  - boulon d'antenne 5/8"-11 UNC.

## 2. Pièces

| Pièce | Fabrication | Défaut | Rôle |
| --- | --- | --- | --- |
| Tube extérieur | commerce : mât télescopique d'antenne (acier galvanisé ou aluminium) | Ø 50 × 2, 1 500 mm | tenu par les deux pattes |
| Tube intérieur | commerce, même mât | Ø 45 × 2, 1 500 mm | coulisse ; trous de goupille Ø 8 tous les 100 mm |
| Collier de blocage | commerce (collier de mât) | — | en haut du tube extérieur, serre le tube intérieur |
| Goupille de sécurité | commerce, Ø 8 | — | à travers les deux tubes, sous le collier |
| Pattes (×2) | découpe laser et soudure | acier 8 mm | platine murale, flasque, gousset, plaque d'étrier |
| Boulons en U M8 (×4) et cales en V (×2) | commerce (« étrier de mât ») | — | serrent le mât contre la plaque d'étrier |
| Chevilles (×4) | commerce, M10, adaptées au mur | — | deux par patte |
| Manchon et embase | impression 3D (PETG, ASA) ou usinage | — | emboîté sur le tube intérieur (3 vis pointeau M6) |
| Plateau | impression 3D, ou découpe laser | Ø 140 | porte l'antenne ; oblongs d'orientation ; logement du niveau |
| Pince de niveau du mât | impression 3D | — | deux niveaux tubulaires Ø 12 × 45 à 90° |
| Bouchon passe-câble | impression 3D en TPU | Ø 20 | protège le câble à l'entrée du tube |

Un couple de tubes Ø 40/35 convient aussi pour une sortie courte (changer `tube_ext_d`,
`tube_int_d` et les épaisseurs). Le fichier refuse un tube intérieur qui ne coulisse pas.

## 3. Dimensionner selon le site

Paramètres principaux : `deport` (mur → axe du mât), `z_patte_basse`, `entraxe_pattes`,
`tube_ext_long`, `tube_int_long`, `sortie_int` (sortie du tube intérieur au-dessus du tube
extérieur).

Règles vérifiées par le fichier, qui refuse de compiler sinon :

1. **Recouvrement des tubes** : au moins 300 mm, et au moins 40 % de la sortie.
2. **Entraxe des pattes** : au moins 400 mm, et au moins la moitié de la **hauteur libre** (de la
   patte haute au plateau). Plus les points d'attache sont écartés, plus le mât est raide.
3. **Hauteur libre** au-delà de 1 600 mm : **haubans exigés** (`haubans = true`).
4. Le tube intérieur ne descend pas jusqu'au passe-câble ; la patte haute reste à 60 mm au moins
   sous le haut du tube extérieur.

Avec les valeurs par défaut :

- les deux pattes sont à 800 mm l'une de l'autre et le recouvrement vaut 700 mm (320 mm exigés) ;
- la hauteur libre est de 1 430 mm ;
- le plateau est à 2 330 mm au-dessus du bas du tube extérieur.

Pour un pignon donné, on part de la hauteur du faîtage au-dessus de la patte haute possible. On y
ajoute 0,5 m au moins (horizon dégagé), puis on choisit `sortie_int` et `tube_int_long` qui
respectent les règles ci-dessus.

**Flèche au vent** (estimation statique, mât en acier, tube intérieur seul, hauteur libre de
1,43 m, antenne Ø 152) :

- environ **1,7 mm** au sommet par vent de 108 km/h ;
- environ **0,4 mm** à 50 km/h ;
- en aluminium, trois fois plus.

Pour une base de référence, garder la hauteur libre au plus court, préférer l'acier, et haubaner
dès 1,6 m. À vérifier sur place : la ligne de base courte et le contrôle de position de la station
voient une flèche qui dépasse quelques millimètres.

## 4. Montage pas à pas

1. **Tracer** les deux pattes à l'aplomb l'une de l'autre (fil à plomb ou niveau laser), à
   `entraxe_pattes` d'écart, loin des descentes d'eau et des câbles électriques.
2. **Cheviller** les pattes (2 chevilles M10 par patte), sans serrer à fond. Les oblongs
   horizontaux donnent ± 8 mm de réglage latéral.
3. **Glisser** le tube extérieur dans les deux étriers et serrer légèrement les boulons en U.
4. **Passer le câble** : entrée par le passe-câble, en haut du tube extérieur, puis dans le tube
   intérieur, et sortie par la fenêtre du manchon. Garder une boucle d'égouttement avant l'entrée.
5. **Emboîter le tube intérieur**, le monter à la hauteur voulue, et poser la goupille au trou le
   plus proche sous le collier. Serrer le collier.
6. **Poser la tête** : manchon serré par les 3 vis pointeau, plateau sur les 3 vis de calage, puis
   l'antenne sur le boulon 5/8".

## 5. Réglages

1. **Aplomb du mât**, avec la pince à deux niveaux :
   - en latéral, par les oblongs des platines murales ;
   - d'avant en arrière, par des cales (inox) sous la platine de la patte haute ou de la basse.
   
   Serrer ensuite les chevilles, puis les boulons en U.
2. **Niveau de la platine** : par les 3 vis de calage, jusqu'à ce que la bulle du niveau
   circulaire soit centrée (même procédure que pour les autres supports,
   [`support-mural.md`](support-mural.md) §6). Bloquer avec les 3 vis de tenue.
3. **Orientation nord** : tourner le plateau dans ses oblongs (± 20°) jusqu'à ce que la flèche
   gravée et le repère nord de l'antenne soient au nord (boussole corrigée de la déclinaison, ou
   visée sur un repère connu).
4. **Hauteur ARP** : la mesurer du repère choisi (dessus du plateau) au bas de l'antenne. La
   déclarer dans Réglages → Antenne.

## 6. Limites et précautions

- Le support n'a été validé par aucun essai de charge, de vent ni de vieillissement.
- **Toiture et façade** : accord du propriétaire ou du syndic. Travail en hauteur avec un
  équipement adapté. Ne jamais percer une étanchéité.
- **Foudre** : un mât qui dépasse le faîtage est exposé. Prévoir un parafoudre coaxial et une
  liaison équipotentielle selon les règles d'installation des antennes (voir le cahier des
  charges, [`README.md`](README.md) §5.4).
- Les pièces imprimées (manchon, plateau, pince) vieillissent aux UV : préférer l'ASA, ou un
  plateau en tôle (DXF fourni).

## 7. Exporter

```sh
openscad -D 'piece="assemblage"' -o assemblage.png --imgsize=1000,1400 --viewall --autocenter support-pignon.scad
openscad -D 'piece="manchon"' -o manchon.stl support-pignon.scad      # et plateau, niveau_mat, bouchon
openscad -D 'sortie="laser"' -D 'piece="planche"' -o planche.dxf support-pignon.scad
```

`plans/fabriquer-plans.sh` refait tous les fichiers et le PDF.
