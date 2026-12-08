# Support mural d'antenne GNSS : notice

Support à bas coût pour l'antenne de la base expérimentale SSR (voir [`README.md`](README.md)). Fichier source : [`support-mural.scad`](support-mural.scad) (OpenSCAD, paramétrique). Rendu : [`support-mural.png`](support-mural.png).

Variante au sol ou sur toit-terrasse : [`support-sol.md`](support-sol.md). Pièces plates en tôle découpée au laser : section 11.

Principe : la rigidité vient du tube du commerce et de la platine murale. Les pièces imprimées font le berceau, les colliers et la tête de réglage d'aplomb (trois vis de calage à 120° sous un plateau qui porte le boulon 5/8"-11 UNC).

## 1. Avertissement

Ce support n'a pas été validé par un essai de charge, de vent ni de vieillissement. Les calculs de flèche du tube (README, section 5.2) montrent que le tube n'est pas le point faible. Les points faibles sont les assemblages : fluage du plastique, UV, scellements. Pour une base de référence pérenne, préférer un support métallique du commerce et n'imprimer que la tête de réglage (embase et plateau). Voir la section 9.

## 2. Pièces et export

Variable `piece` : `"assemblage"`, `"platine"`, `"collier"`, `"plateau"`, `"embase"`, `"bras"` (variante, voir 2.2). Variable `sortie` : `"3d"` (défaut) ou `"laser"` (dessin 2D de la platine, du plateau et des goussets, voir section 11).

```sh
openscad -D 'piece="platine"' -o platine.stl support-mural.scad
openscad -D 'piece="collier"' -o collier.stl support-mural.scad
openscad -D 'piece="embase"'  -o embase.stl  support-mural.scad
openscad -D 'piece="plateau"' -o plateau.stl support-mural.scad
openscad -D 'piece="assemblage"' -o support-mural.png --imgsize=1200,900 \
  --camera=0,190,50,68,0,-125,1050 --projection=p support-mural.scad
```

Chaque export est déjà orienté pour l'impression (voir tableau 4). Les STL ne sont pas versionnés. Le fichier compile avec OpenSCAD 2021.01.

### 2.1 Paramètres principaux

| Paramètre | Valeur par défaut | Rôle |
|---|---|---|
| `entraxe_x`, `entraxe_z` | 80 mm, 120 mm | Entraxes des 4 trous de fixation murale |
| `ancrage_d` | 8 | Diamètre nominal des goujons (M8) |
| `tube_d` | 40 mm | Diamètre extérieur du tube du commerce |
| `bras_long` | 400 mm | Longueur du tube depuis la face de la platine |
| `eloignement_min` | 300 mm | Éloignement minimal mur à axe d'antenne : le fichier refuse de compiler en dessous |
| `tol_trou`, `tol_hex`, `tol_tube`, `tol_boulon`, `tol_niveau` | 0,4 / 0,3 / 0,5 / 0,2 / 0,4 mm | Tolérances d'impression |
| `niveau_d`, `niveau_h` | 20 mm, 6 mm | Niveau à bulle circulaire : diamètre et profondeur du logement |
| `azimut_bras` | 180° | Azimut (depuis le nord, sens horaire) de la direction « mur vers bras » ; oriente la flèche nord gravée |
| `antenne_d` | 152 mm | Diamètre de l'antenne : place le niveau et la flèche hors de son empreinte |
| `boulon_long` | 38,1 mm (1,5") | Longueur sous tête du boulon 5/8"-11 UNC ; le fichier affiche le dépassement du filetage |
| `rayon_vis`, `vis_calage_d`, `vis_tenue_d` | 54 mm, 8, 6 | Implantation et diamètre des vis de calage (M8) et de maintien (M6) |
| `jeu_nominal` | 20 mm | Écart nominal entre embase et plateau (réglable ± 8 mm environ) |

Avec les valeurs par défaut : distance mur à axe du boulon = 376 mm ; dépassement du filetage au-dessus du plateau = 25,6 mm (à comparer à la profondeur du filetage de l'antenne : raccourcir le boulon si l'antenne bute avant de s'appuyer).

### 2.2 Variante : bras imprimé

`bras_mode = "imprime"` remplace le tube du commerce par un tube imprimé (même diamètre, paroi 6 mm), exporté par `piece = "bras"`. Limitée à 300 mm par `bras_imprime_max`. Déconseillée : voir la section 9. À réserver à un essai ou à un dépannage.

## 3. Nomenclature

Les prix sont des estimations non vérifiées sur des pages marchandes (quincaillerie courante) ; à revérifier avant achat.

| Repère | Désignation | Quantité | Prix indicatif (EUR) |
|---|---|---|---|
| P1 | Platine murale imprimée (`platine`) | 1 | ≈ 3 de filament |
| P2 | Collier imprimé (`collier`) | 4 (2 sur la platine, 2 sur l'embase) | ≈ 1 de filament |
| P3 | Embase imprimée (`embase`) | 1 | ≈ 3 de filament |
| P4 | Plateau imprimé (`plateau`) | 1 | ≈ 3 de filament |
| Q1 | Tube aluminium ou acier galvanisé 40 x 3 mm (ou acier 33,7 x 2,9 mm avec `tube_d = 33.7`), longueur `bras_long` | 1 | 15 à 25 |
| Q2 | Goujons ou chevilles M8 pour maçonnerie pleine (scellement chimique recommandé, tige filetée M8, notice du fabricant) | 4 | 10 à 25 |
| Q3 | Rondelles M8 (diamètre 16) et écrous M8 inox pour la platine | 4 + 4 | 3 |
| Q4 | Vis M6 x 50 inox A2, tête hexagonale, pour les colliers | 8 | 4 |
| Q5 | Écrous M6 inox (colliers : 8 ; maintien : 3) | 11 | 2 |
| Q6 | Rondelles M6 inox | 8 | 1 |
| Q7 | Vis M8 x 45 inox A2, tête hexagonale, filetage complet (vis de calage) | 3 | 2 |
| Q8 | Écrous M8 inox : 3 captifs dans l'embase, 3 contre-écrous | 6 | 1 |
| Q9 | Écrous borgnes M8 inox (dôme d'appui, vissés en bout de vis) | 3 | 2 |
| Q10 | Rondelles M8 inox, diamètre 16, épaisseur 1,6 (plaques d'appui collées sous le plateau) | 3 | 1 |
| Q11 | Vis M6 x 45 inox, tête bombée ISO 7380 (maintien) | 3 | 2 |
| Q12 | Rondelles Belleville M6 (2 par vis de maintien) + rondelles M6 | 6 + 3 | 3 |
| Q13 | Boulon hexagonal 5/8"-11 UNC x 1,5" inox (tête 23,8 mm sur plats, 10,7 mm de haut) | 1 | 4 à 8 |
| Q14 | Rondelles-cales 5/8" (épaisseurs 0,05 / 0,1 / 0,2 / 0,5 mm), facultatif | 1 jeu | 5 |
| Q15 | Niveau à bulle circulaire, diamètre 20 mm, sensibilité 10 à 30 minutes d'arc (indicatif) | 1 | 2 à 5 |
| Q16 | Frein-filet moyen, colle époxy ou cyanoacrylate, graisse | 1 | 10 |
| Q17 | Niveau numérique (résolution 0,05° ou mieux) et équerre de précision | 1 + 1 | outil, non compté |
| Q18 | Antenne à filetage femelle 5/8"-11 UNC (adaptateur si autre filetage) | 1 | voir README |

Total quincaillerie et filament : environ 60 à 100 EUR (estimation).

## 4. Paramètres d'impression

| Réglage | Valeur |
|---|---|
| Matériau | ASA de préférence (résistance aux UV et à la chaleur) ; PETG à défaut, pour intérieur ou ombre. Pas de PLA. |
| Buse et couche | 0,4 mm ; couche de 0,2 mm |
| Périmètres | 5 à 6 (paroi de 2,0 à 2,4 mm ou plus) |
| Remplissage | 40 à 60 % (gyroïde ou cubique) |
| Couches haut et bas | 6 |
| Supports | Aucun nécessaire dans les orientations ci-dessous |
| Vitesse | Modérée (40 à 50 mm/s) ; chauffer le plateau selon le matériau ; sécher le filament |
| Contrôle | Imprimer d'abord un test des logements d'écrous (hexagones M6, M8, 5/8") et du berceau avec le tube réel. Régler les tolérances `tol_*` si l'ajustement est trop serré ou trop lâche. |

Orientation à l'impression (déjà appliquée par les exports) :

| Pièce | Orientation | Encombrement (mm) | Raison |
|---|---|---|---|
| Platine | À plat, face arrière sur le plateau d'impression | 124 x 164 (hauteur 108) | Platine plane ; berceau en vertical, sans support |
| Collier | Axe du tube vertical | 82 x 28 (hauteur 28) | Couches en anneau : meilleure tenue au serrage |
| Embase | Retournée, face supérieure sur le plateau d'impression | 140 x 140 (hauteur 40) | Dessus plat et lisse ; gorge du tube ouverte vers le haut |
| Plateau | Retourné, face supérieure sur le plateau d'impression | 140 x 217 (hauteur 24) | Face d'appui de l'antenne plane ; gravures en creux sans support. Le plateau demande un plateau d'impression de 220 mm minimum, à poser en diagonale si besoin. |
| Bras (variante) | À plat, axe selon x | 400 x 40 | Variante seulement |

Après impression : ébavurer, vérifier la planéité du dessus du plateau (règle sur chant : jeu inférieur à 0,2 mm), essayer les écrous dans leurs logements, aléser le trou du boulon 5/8" au foret de 16,0 mm si le boulon ne passe pas sans jeu excessif (le jeu de ce trou incline l'axe de l'antenne).

## 5. Montage pas à pas

1. **Essais à blanc.** Poser le tube dans le berceau et dans la gorge de l'embase, essayer les colliers, les écrous dans leurs logements, le boulon 5/8" dans le plateau.
2. **Implantation.** Choisir l'emplacement selon le cahier des charges (README, section 5). Percer la maçonnerie avec la platine comme gabarit (la platine est à plat contre le mur, son berceau côté extérieur et vers le haut). Contrôler le niveau du plan supérieur du berceau.
3. **Scellement.** Sceller ou cheviller les 4 goujons M8 selon la notice du fabricant. Fixer la platine avec rondelles et écrous M8. La platine n'a pas besoin d'être parfaitement d'aplomb : la tête de réglage compense.
4. **Colliers de la platine.** Insérer les 4 écrous M6 dans les logements sous le berceau. Poser le tube dans la gorge, bout contre la platine. Poser les 2 colliers, passer les vis M6 x 50 par le haut, serrer en croix à la main (couple indicatif inférieur à 4 N·m, à valider par l'essai de charge). Un jeu d'environ 0,5 mm doit rester visible entre le collier et le berceau : c'est lui qui assure le serrage sur le tube. Ne pas serrer jusqu'au contact.
5. **Préparer la tête.** Insérer 3 écrous M8 dans les logements hexagonaux du dessus de l'embase (vis de calage), 4 écrous M6 dans les logements du dessus (colliers de l'embase), 3 écrous M6 dans les logements du dessous (vis de maintien).
6. **Embase sur le tube.** Poser l'embase sur le bout du tube (le tube dépasse sous le socle), poser les 2 colliers par-dessous, passer les 4 vis M6 x 50 par le bas dans les écrous captifs du dessus, serrer comme à l'étape 4.
7. **Vis de calage.** Visser un contre-écrou M8 puis une vis M8 x 45 par le dessous dans chacun des 3 écrous captifs, tête en bas. Visser un écrou borgne en bout de chaque vis et le coller. Coller (époxy) une rondelle M8 de 16 mm dans chaque logement sous le plateau. Graisser le dôme.
8. **Plateau.** Coller le niveau à bulle dans son logement (époxy). Passer le boulon 5/8" par le dessous (tête dans le logement hexagonal) et le bloquer au frein-filet. Vérifier avec l'équerre que le boulon est perpendiculaire à la face du plateau (écart inférieur à 0,3°). Sinon recommencer ou aléser.
9. **Pose du plateau.** Poser le plateau sur les 3 vis de calage, placer les vis de maintien M6 x 45 avec 2 rondelles Belleville et une rondelle, les visser dans les écrous captifs du dessous de l'embase sans serrer.
10. **Réglage** (section 6), **blocage** (section 7), puis **antenne** (section 8).

## 6. Procédure de réglage d'aplomb

Principe : la tête a trois vis de calage à 120° (angles 60°, 180°, 300° mesurés depuis l'axe du bras, sens horaire) ; les trois vis de maintien (0°, 120°, 240°) tirent le plateau sur les vis. Une vis M8 (pas de 1,25 mm) tourne d'un tour pour incliner le plateau d'environ 0,9° ; un dixième de tour représente ≈ 0,09°, un vingtième ≈ 0,04° (levier de 81 mm : 1,5 fois le rayon des vis).

Outils : niveau numérique (0,05° ou mieux) ou niveau à bulle de précision ; clé de 13 ; fil à plomb.

1. Desserrer les trois vis de maintien d'un demi-tour environ : le plateau doit pouvoir bouger sur les vis de calage.
2. Poser le niveau numérique à plat sur le plateau, sur la face d'appui (hors du boulon), selon l'axe x de l'embase. Relever la valeur L1.
3. **Retournement à 180° :** tourner le niveau de 180° sur place (même face, même position) et relever L2. L'inclinaison réelle est (L1 − L2) / 2 ; la moyenne (L1 + L2) / 2 est l'erreur propre du niveau, qu'on ignore. Corriger avec les vis de calage jusqu'à ce que L1 et L2 soient opposés (moyenne nulle).
4. Répéter selon l'axe y de l'embase (à 90°). Recommencer l'axe x : les deux axes se couplent.
5. Resserrer les vis de maintien par petits incréments, en alternance, et relire les deux axes : le serrage peut déplacer le plateau. Reprendre si l'écart dépasse 0,1°.
6. Vérifier le niveau à bulle collé : si la bulle n'est pas centrée alors que le niveau numérique donne 0,0° dans les deux sens, noter l'écart. Le niveau à bulle sert d'indicateur de dérive, pas de référence absolue.
7. Contrôle croisé : au fil à plomb, mesurer l'écart de l'axe du boulon avec la verticale à 150 mm au-dessus du plateau (0,5° vaut 1,3 mm, 0,2° vaut 0,5 mm). Vérifier aussi par équerre l'angle du boulon sur le plateau (étape 8 du montage).
8. Consigner dans la fiche de site : valeurs L1 et L2 sur chaque axe, aplomb final, date, outil.

Exigence : verticalité de 0,5° au plus, 0,2° visée (README, EX-15).

## 7. Blocage

1. Serrer les vis de maintien à fond (en alternance). Les rondelles Belleville gardent un effort constant malgré le fluage et la dilatation.
2. Serrer les trois contre-écrous M8 sous l'embase contre la face inférieure du disque, en tenant la tête de vis à la clé pour ne pas la faire tourner.
3. Reprendre la mesure d'aplomb (section 6, étapes 2 à 4). Si l'aplomb a bougé, desserrer légèrement et recommencer.
4. Marquer à la peinture ou au vernis les écrous et les vis (traits témoins) pour voir un desserrage éventuel.

## 8. Antenne, orientation nord, hauteur ARP

### 8.1 Pose de l'antenne

1. Visser l'antenne sur le boulon 5/8"-11 UNC. Le filetage dépasse de 25,6 mm au-dessus du plateau avec les valeurs par défaut : vérifier que l'antenne s'appuie sur le plateau (ou sur les rondelles-cales) avant de buter sur le bout du boulon. Sinon, raccourcir le boulon.
2. Antenne d'un autre filetage (par exemple 1"-14) : utiliser un adaptateur rigide ; sa hauteur entre dans l'ARP.

### 8.2 Orientation nord

La flèche gravée et la lettre N sur la languette du plateau indiquent le nord géographique ; leur direction dépend du paramètre `azimut_bras` choisi à la génération du fichier (azimut de la direction « mur vers bras »). Le niveau à bulle est sur la languette opposée.

1. Déterminer l'azimut du mur à 1° près (carte, orthophoto, ou vecteur GNSS entre deux points du site) ; il doit être celui utilisé pour générer le plateau.
2. Visser l'antenne jusqu'à ce que son repère (marque ou flèche nord de l'antenne) soit aligné sur la flèche, à 5° près (2° visé : README, EX-16).
3. Si le repère n'est pas dans la tolérance au serrage, ajouter ou retirer une rondelle-cale. Le filetage 5/8"-11 avance de 2,309 mm par tour : 10° d'azimut correspondent à 0,064 mm de hauteur. Les cales de 0,05 à 0,1 mm règlent donc l'azimut par pas de 8 à 16°. Resserrer à la main sans forcer.
4. Photographier le repère de l'antenne et la flèche, et consigner l'écart restant.

L'orientation compte parce que le PCO horizontal de l'antenne dépend de l'azimut : pour l'antenne actuelle, 3,2 mm (G01) et 4,8 mm (G02), soit 0,3 à 0,4 mm d'erreur à 5° (README, EX-16).

### 8.3 Hauteur ARP

1. Repérer le repère de référence (clou, plot scellé) et le plan de référence de l'ARP défini par la calibration de l'antenne (en général la face inférieure du support d'antenne ; à vérifier dans la fiche).
2. Mesurer la distance verticale entre le repère et ce plan, avec une règle rigide ou une canne verticale et un niveau, au millimètre. La mesure se fait idéalement avant la pose de l'antenne (sur le plateau ou la rondelle-cale) et se confirme après (bord inférieur de l'antenne, quatre azimuts, moyenne).
3. Refaire la mesure indépendamment (autre jour, autre mesureur si possible). Les deux valeurs doivent différer de moins de 1 mm (README, EX-17). Ajouter l'épaisseur des cales et d'un adaptateur éventuel.
4. Consigner : valeur, date, outil, plan de référence, photo.

La hauteur ARP change si on desserre la tête ou si on change de cale : refaire la mesure après toute intervention.

## 9. Limites

- **Fluage.** Le plastique cède lentement sous charge permanente, surtout au soleil. Les points sensibles sont les colliers, les appuis de vis de calage et le logement du boulon. Les rondelles d'appui en acier, les rondelles Belleville et le contre-serrage limitent le problème sans le supprimer. La dérive d'aplomb doit être suivie (contrôle annuel).
- **UV et température.** L'ASA tient mieux que le PETG ; aucun plastique imprimé n'est garanti stable à 10 ans en façade sud. Une peinture UV ou une protection peut aider, mais l'effet n'est pas validé ici.
- **Dilatation.** Une pile imprimée de 100 mm de haut en PETG varie de 0,3 mm sur 50 K (valeur usuelle, README 5.2) : l'ARP doit être mesuré en été et en hiver pour juger l'effet.
- **Non validé.** Aucun essai de charge, de vent ni de cyclage thermique n'a été fait. Avant usage en référence : essai de charge de 20 N au niveau de l'antenne (déplacement sous 1 mm, retour à zéro), contrôle de l'aplomb avant et après un mois, puis suivi.
- **Antenne lourde.** Les choke rings (9,5 à 10 kg, README tableau 2.1) interdisent ce support : prévoir un support métallique dimensionné.
- **Pour une base de référence pérenne.** Préférer un support métallique du commerce (potence ou équerre en acier galvanisé ou inox, scellée) et n'imprimer que la tête de réglage (embase et plateau) : la tête ne porte que l'antenne (≈ 0,5 kg pour l'ANT3B) et sert à régler l'aplomb.
- **Mesure de référence.** Ce support ne dispense pas d'une mesure de référence indépendante (README 4.4).

## 10. Contrôle annuel

À refaire une fois par an et après toute tempête, travaux ou doute sur la coordonnée :

| Contrôle | Critère | Fait |
|---|---|---|
| Aspect : fissures, déformation, jaunissement des pièces imprimées | Aucune fissure ; pas de fluage visible aux colliers et aux appuis | [ ] |
| Serrage : traits témoins, vis de maintien, contre-écrous, colliers, goujons | Aucun trait décalé ; serrage conforme | [ ] |
| Corrosion de la quincaillerie | Aucune trace d'oxydation active | [ ] |
| Aplomb : méthode de la section 6 (retournement à 180°) | 0,5° au plus, dérive depuis la mesure précédente inférieure à 0,1° | [ ] |
| Niveau à bulle | Bulle centrée ; écart noté à la mise en service inchangé | [ ] |
| Orientation de l'antenne vers le nord | Écart inférieur à 5° | [ ] |
| Hauteur ARP : deux mesures indépendantes | Écart à la valeur précédente inférieur à 1 mm | [ ] |
| Essai de charge de 20 N | Déplacement inférieur à 1 mm, retour à zéro | [ ] |
| Parafoudre et liaison à la terre | Continuité et état conformes | [ ] |
| Photos datées et fiche de site mises à jour | Dossier complet | [ ] |
| Coordonnée : (a) et (b) concordent à 1 cm (README 4.4) | Oui | [ ] |

## 11. Découpe laser et matériaux

### 11.1 Pièces plates exportables en 2D

Avec `sortie = "laser"`, le fichier exporte des dessins 2D (DXF) pour un découpeur en ligne ou un atelier. L'épaisseur de la tôle n'est pas dans le dessin : la donner dans la commande.

```sh
openscad -D 'sortie="laser"' -D 'piece="platine"' -o platine.dxf support-mural.scad
openscad -D 'sortie="laser"' -D 'piece="plateau"' -o plateau.dxf support-mural.scad
openscad -D 'sortie="laser"' -D 'piece="gousset"' -o gousset.dxf support-mural.scad   # 2 à 4
openscad -D 'sortie="laser"' -D 'piece="planche"' -o planche.dxf support-mural.scad   # les trois
```

Vérification faite le 3 novembre 2026 (OpenSCAD 2021.01) : les quatre exports DXF se génèrent sans avertissement ; contrôle visuel de la planche (platine, plateau avec flèche nord découpée, goussets) fait sur un rendu. Exports de contrôle dans `/tmp/scad-test-laser/`, non versionnés.

| Pièce 2D | Contenu | Remarques |
|---|---|---|
| `platine` | Plaque rectangulaire à coins arrondis (124 x 164 mm par défaut), 4 trous de fixation | **Variante métal** : le tube est soudé au centre par un serrurier, avec 2 à 4 goussets, à la place du berceau et des colliers imprimés. Ne pas souder un tube galvanisé sans retirer le zinc. |
| `plateau` | Disque de 140 mm, trou central pour le boulon 5/8", trois trous de maintien M6, languette de la flèche nord (découpée), languette du niveau (à coller) | Remplace le plateau imprimé ; aucun trou aux vis de calage. Même procédure de réglage. |
| `gousset` | Triangle de 55 x 70 mm, angle droit chanfreiné de 8 mm | Réglages : `gousset_b`, `gousset_h`, `gousset_coin`. |
| `planche` | Platine, plateau, 4 goussets sans recouvrement | Pour une seule commande. |

Avec un plateau métal, le dépassement du filetage vaut la longueur sous tête du boulon moins l'épaisseur de la tôle (support-sol.md, section 3). La tête de réglage (embase) reste imprimée ou usinée : seul le plateau est remplacé.

### 11.2 Matériaux, épaisseurs, fabrication

| Pièce | Fabrication | Matière et épaisseur |
|---|---|---|
| Platine murale métal, goussets | Laser, chez un découpeur en ligne ou un atelier | Inox 304 (316 en bord de mer) de 3 à 5 mm, ou aluminium 5083 / 6061 de 5 à 8 mm |
| Plateau métal | Laser | Inox 4 mm ou aluminium 6 mm |
| Embase, colliers, platine imprimée | Impression | ASA en extérieur ; PETG abrité ; **PLA proscrit** |
| Gabarits (implantation des trous, essai de la tête) | Découpe laser | Contreplaqué ou PMMA, pour les gabarits seulement, jamais en service |

Comparaison des matériaux (rigidité, fluage, UV, dilatation, corrosion, coût) : tableau 4.2 de [`support-sol.md`](support-sol.md) (valeurs usuelles non sourcées ; coûts « à demander » tant qu'ils ne sont pas constatés). Pour la façade, la platine et le plateau métalliques suppriment le fluage aux appuis les plus chargés : c'est la variante à préférer pour une base de référence (section 9).
