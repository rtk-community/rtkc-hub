# Base expérimentale SSR RTK Community

Dossier de conception d'une base GNSS fixe à bas coût. Elle alimente le réseau RTK Centipède et sert de banc d'essai PPP-SSR et de levé absolu sur le hub RTK Community.

Fichiers associés :

- [`support-pignon.scad`](support-pignon.scad), [`support-pignon.md`](support-pignon.md) : **mât mural coulissant sur pignon** (retenu le 6/11/2026) : tube rond tenu par deux pattes (4 points), tube intérieur coulissant pour dépasser le faîtage, câble dans le tube, niveaux sur le mât et la platine, platine multi-axes ;
- [`modeles-multi-recepteurs.md`](modeles-multi-recepteurs.md) : modèles de base (un ou plusieurs récepteurs) et récepteurs conseillés ;
- [`plans/`](plans/) : dossier de plans (PDF, DXF et SVG pour la découpe laser) ;
- [`support-mural.scad`](support-mural.scad) : support mural à bras (remplacé par le mât sur pignon) ;
- [`support-mural.md`](support-mural.md) : notice de fabrication, de montage et de réglage ;
- [`support-mural.png`](support-mural.png) : rendu de l'assemblage ;
- [`support-sol.scad`](support-sol.scad), [`support-sol.md`](support-sol.md), [`support-sol.png`](support-sol.png) : support sol ou toit-terrasse (semelle lestée ou chevillée, mât court, haubans optionnels, même tête de réglage) ; matériaux et tableau comparatif (tôle laser, impression) ;
- [`reseau-experimental.md`](reseau-experimental.md) : rejoindre le réseau expérimental SSR RTK Community quand on possède déjà une base Centipède (conditions, étapes, combinaisons récepteur, antenne et support) ;
- [`boitier.md`](boitier.md) : boîtier de la base (Pi 5, récepteurs, hub, séparateur, alimentation secourue sur rail DIN, câbles et connecteurs, dimensions).
- [`commande-groupee.md`](commande-groupee.md) : commande groupée de l'antenne VSP6037L et du support.

Convention de ce document : « doit » = exigence obligatoire, vérifiable à la réception ; « devrait » = exigence recommandée, écart à justifier dans la fiche de site. Les prix sont des ordres de grandeur constatés sur des pages marchandes à la date de rédaction (novembre 2026). Ils changent vite : revérifier avant achat. Les conversions USD vers EUR utilisent 1 USD ≈ 0,9 EUR (hors taxes et port).

## 1. Objet

Une seule base, un seul récepteur, deux usages.

| Sortie | Destinataire | Antenne déclarée | Pourquoi |
|---|---|---|---|
| Flux RTCM vers Centipède | Réseau RTK amateur (France) | `ADVNULLANTENNA` | Convention Centipède : les rovers n'appliquent aucune correction de centre de phase, la base et les rovers se compensent. |
| Flux RTCM / RINEX vers le hub RTK Community | PPP-SSR, levé absolu, surveillance | Profil ANTEX réel (par exemple `AS-ANT3BCAL01 NONE`) | Le hub applique le PCO et le PCV de l'antenne réelle pour obtenir une position absolue. |

Le logiciel de station (« Station de RTK Community ») envoie l'antenne réelle au hub et `ADVNULLANTENNA` à Centipède : une sortie par caster. Le récepteur reste le même.

Ce que le hub fait avec l'antenne réelle (voir `crates/hub/src/api/station.rs` et `crates/gnss-engine/src/models.rs`) :

- il lit le type d'antenne dans la RTCM 1033 ou dans les métadonnées déclarées ;
- il cherche ce type dans le fichier ANTEX (`PPP_ANTEX`, par exemple `igs20.atx`) ;
- il applique PCO et PCV par système et par bande ;
- si le type est générique (`ADVNULLANTENNA`, `NONE`), il signale « calibration d'antenne non établie » et ne corrige rien.

Conséquence : la qualité de l'absolu dépend d'abord de la calibration de l'antenne sur chaque bande utilisée.

## 2. Antennes calibrées à bas coût

### 2.1 Tableau comparatif

Point de départ vérifié par le propriétaire dans `igs20.atx` : présents `TWIVSP6037L NONE`, `SEPPOLANT_X_MF NONE`, `HXCCGX601A HXCS`, `SEPCHOKE_B3E6` ; absent : Harxon HX-CSX601A. Je n'ai pas pu télécharger `igs20.atx` moi-même (accès réseau bloqué vers `files.igs.org` et `geodesy.noaa.gov`). Les colonnes « bandes calibrées » restent donc à vérifier dans le fichier (commande en 2.3).

| Modèle | Nom ANTEX (type + radôme) | Calibration | Bandes calibrées | Prix constaté | Remarques |
|---|---|---|---|---|---|
| Tallysman VeroStar VSP6037L | `TWIVSP6037L NONE` | IGS (`igs20.atx`, vérifié par le propriétaire) | À vérifier dans le fichier ANTEX | 849 USD (variante VSP6037L-58, revendeur US) soit ≈ 760 EUR hors taxes | Gamme « full GNSS + bande L, couverture HAS ». Variante « pole mount » : filetage probablement 1"-14, donc adaptateur vers 5/8"-11 à prévoir (à confirmer sur la fiche). Variante « surface mount » VSS6037L : autre fixation. |
| Septentrio PolaNt-x MF (v2) | `SEPPOLANT_X_MF NONE` | IGS (`igs20.atx`, vérifié par le propriétaire) | À vérifier dans le fichier ANTEX | Sur devis (non constaté) | Reçoit L1/L2/L5, E1/E5a/E5b/E6, B1/B2/B3, bande L. Septentrio a ajouté le support E6/L6 et B3 en 2022 : vérifier que `E06` figure bien dans l'ANTEX. |
| Harxon HX-CGX601A (choke ring 3D) | `HXCCGX601A HXCS` | IGS (`igs20.atx`, vérifié par le propriétaire) | À vérifier dans le fichier ANTEX | Sur devis (non constaté) | 9,5 kg, diamètre 379 mm, hauteur 312 mm, filetage 5/8". Très bon multitrajet, mais incompatible avec un support imprimé : support métallique obligatoire. |
| Septentrio choke ring | `SEPCHOKE_B3E6` | IGS (`igs20.atx`, vérifié par le propriétaire) | À vérifier dans le fichier ANTEX | Sur devis (non constaté) | Référence haut de gamme. Hors budget « bas coût ». |
| ArduSimple « Calibrated Survey Tripleband + L-band » (AS-ANT3B-CAL-L1256-SMATNC-01) | `AS-ANT3BCAL01 NONE` | NGS (fichiers sur le site ANTCAL). Présence dans `igs20.atx` : à vérifier | Exemplaire du propriétaire : G01 et G02 seulement (voir 2.2) | 229 à 290 USD (deux distributeurs) soit ≈ 205 à 260 EUR | 490 g, 152 x 152 x 67 mm, filetage 5/8", connecteur TNC. Annonce L1/L2/L5/L6, E1/E5b/E6, B1/B2/B3. La calibration publiée ne couvre pas toutes ces bandes. |
| ArduSimple « Calibrated Survey GNSS Multiband » (AS-ANT2B-CAL) | À vérifier | NGS | L1 et L2 annoncées | Non constaté | Double bande : insuffisante pour L5/E5/E6. |
| ArduSimple « 3D Choke Ring Tripleband + L-band » | À vérifier | NGS (page marchande) | À vérifier | 2 935 USD soit ≈ 2 640 EUR | 10 kg, filetage 5/8"-11. Hors bas coût. |
| Harxon HX-CSX601A | Absent d'`igs20.atx` (vérifié par le propriétaire) | Aucune calibration IGS | Sans objet | Non constaté | Ne pas utiliser pour un absolu. |
| Tallysman VSP6337L | À vérifier | À vérifier | À vérifier | Non constaté | Non vérifié : ne pas la considérer comme calibrée avant lecture du fichier ANTEX. |
| Antennes de géomètre récentes (ComNav `CNTMARSPRO`, South `STHG4` et `STHINNO8`, Stonex `STXS999`, GEOSURV `GING40PLUS`, Leica `LEIGS05`, Pozstar `DREPOZP5`, Star `STCSELITE`, Hemisphere `HEMA65`, Javad `JAVTRIUMPH_3A1` et `JAVTRIUMPH_LSPA`) | Noms cités dans les annonces IGS | IGS (annonces d'ajout à `igs20.atx`, calibrations Geo++ pour plusieurs) | À vérifier | Non constaté | Pistes seulement. Plusieurs sont des antennes de récepteurs intégrés (inutilisables telles quelles). Certaines entrées IGS sont « copiées sans vérification » d'un modèle identique (par exemple `GNNMACH2`, `GNNMACH3`, `EML_REACH_RS4P`, `GMXZENITH60PRO`) : qualité moindre. |

Seules les lignes « IGS (vérifié par le propriétaire) » peuvent être présentées comme calibrées IGS. Tout le reste : « à vérifier dans le fichier ANTEX ».

### 2.2 L'antenne actuelle : AS-ANT3BCAL01 NONE, calibration NGS partielle

La calibration NGS de cet exemplaire ne couvre que deux bandes :

| Bande | PCO Nord (mm) | PCO Est (mm) | PCO Haut (mm) | PCO horizontal (mm) |
|---|---|---|---|---|
| G01 | +2,56 | +1,97 | +61,74 | 3,2 |
| G02 | -0,79 | +4,74 | +51,75 | 4,8 |

Les récepteurs visés (UM982, UM980, mosaic-X5, mosaic-G5 P6) sont tri ou quadri-bande. Conséquences :

1. **Repli dans le hub.** Pour une bande absente, le hub prend la même bande GPS si elle existe, sinon la plus proche en fréquence : L1 pour les bandes hautes (bande 1), L2 pour les bandes basses (5, 6, 7, 8). Donc L5, E5a, E5b, E6 reçoivent le PCO et le PCV de L2. Seul E1 est correct (même fréquence que L1). Voir `AntennaModel::key` dans `crates/gnss-engine/src/models.rs`.
2. **Biais possible.** Les PCO de L1 et L2 diffèrent déjà de 10 mm en hauteur. Pour L5 et E6, l'écart au modèle L2 est inconnu : un biais de même ordre (quelques mm à 1 cm en hauteur) est plausible mais non quantifiable sans calibration. Les combinaisons sans ionosphère qui utilisent L5/E5/E6 en sont affectées.
3. **Solutions de référence en GPS seul L1/L2.** Pour fixer ou contrôler une coordonnée absolue avec cette antenne, utiliser GPS seul sur G01/G02. Les solutions multi-bandes et multi-constellations restent utiles pour la surveillance relative, pas pour fixer la coordonnée.
4. **Pour progresser :** soit une antenne IGS calibrée sur toutes les bandes utilisées (palier 3, section 4), soit un fichier de calibration plus complet pour cet exemplaire (à demander à ArduSimple ou au NGS).

### 2.3 Vérifier une antenne dans le fichier ANTEX

Ces commandes ne fournissent pas de réponse sans le fichier : à lancer sur une copie locale de `igs20.atx` (et `ngs20.atx` pour le NGS).

```sh
# Bandes calibrées d'une antenne (lignes « START OF FREQUENCY » : G01, G02, G05, E01, E05, E06...)
awk '/START OF ANTENNA/{b=""} {b=b"\n"$0} /END OF ANTENNA/{ if (b ~ /TWIVSP6037L +NONE/) print b }' igs20.atx \
  | grep -E "TYPE / SERIAL NO|START OF FREQUENCY|NORTH / EAST / UP|DAZI|ZEN1 / ZEN2"
```

Contrôler : toutes les bandes que le récepteur utilise ont une entrée `START OF FREQUENCY`, avec un PCO et un PCV. Un pas azimutal (`DAZI`) non nul indique une calibration à dépendance azimutale (robot absolu).

## 3. Récepteurs et matériel

### 3.1 Choix conseillés

Les avis sur les récepteurs viennent des retours d'exploitation du réseau Centipède (relus le 3 novembre 2026) et de la [feuille de route](../feuille-de-route-precision.md) (6 bis). Le réseau Centipède a deux usages : la base simple (RTK direct) et le VBS (VRS Centipède), qui n'a pas les mêmes exigences.

| Poste | Choix | Raisons et limites | Prix constaté |
|---|---|---|---|
| Récepteur « conseillé pour une base qui doit servir au VBS » | Unicore UM982 (carte ArduSimple simpleRTK3B UM982 ou équivalent) | Même puce NebulasIV que l'UM980 (1408 canaux), trois fréquences, seconde entrée d'antenne (cap, inutile pour une base fixe). N'utilise pas le code GPS L2 P(Y) : meilleur que l'UM980 pour le VBS **tant que le défaut de l'UM980 dure**. Moins complet que l'UM980 sur d'autres points (avis du groupe). Ne pas mélanger UM982 et UM980 dans un même groupe VBS. | Non constaté (à demander au distributeur) |
| Récepteur « complet, hors VBS ou petit réseau » | Unicore UM980 (breakout SparkFun, carte ArduSimple) | Le plus complet de la famille. **Défaut** : biais de code GPS L2 P(Y) (C2W) propre à chaque unité, non calibré en usine, qu'aucun redémarrage n'efface ; sans effet en simple base RTK, **bloquant pour le VBS** ; les micrologiciels 20739 et 25621 ne le corrigent pas (propriétaire, 3/11). Portée VBS 13 à 30 km. Disponibilité incertaine à la date de la recherche ; le port série seul est exposé. | 439 EUR TTC chez un distributeur italien (disponibilité contradictoire) |
| Récepteur « référence » | Septentrio mosaic-X5 (carte ArduSimple simpleRTK3B-X5) | Tri-bande L1/L2/L5, 448 canaux, sortie SBF et RINEX, journal sur microSD. Portée VBS 30 à 60 km. | 569 EUR |
| Récepteur « référence, à vérifier » | Septentrio mosaic-G5 P6 (mai 2026) | Successeur de la gamme mosaic-X5 / mosaic-H : quadri-bande, 789 canaux, 100 Hz, cap bi-antenne, AIM+, Galileo HAS, moins de 0,6 W. Techniquement au-dessus du X5. **À vérifier pour une base** : RTCM en mode base, journal brut, micrologiciel ; pas encore évalué dans le VBS. | Cartes vers 510 EUR ; kit d'évaluation 600 EUR |
| Récepteur « non conseillé » | u-blox ZED-X20P (carte ArduSimple simpleRTK 4 Optimum) | Jugé « pas top comme puce » par le concepteur du VBS ; utile comme second avis (A/B), sans P(Y). Pas pour une nouvelle base. | 225 EUR (promotion constatée) ; version SparkFun 299,95 USD |
| Récepteur « à ne plus ajouter » | u-blox ZED-F9P | Bi-fréquence : inutilisable pour le VBS. Reste correct en base RTK directe. | Sans objet |
| Ordinateur | Raspberry Pi 5 (8 Go) + SSD NVMe | Réception des flux, journalisation RINEX, Station de RTK Community. Le SSD évite l'usure de la carte SD. | 234,84 EUR TTC la carte seule ; kit Pi 5 + SSD 512 Go + HAT M.2 + alimentation + boîtier : 397,42 EUR TTC |
| Câble | Coaxial très faible perte de la famille LMR (ou équivalent de même diamètre), choisi selon la longueur (§3.2) | Pertes à 1,2–1,6 GHz ; budget détaillé au §3.2 | Non constaté (estimation 20 à 30 EUR pour 10 m de LMR-240 connecteurs compris) |
| Parafoudre | Parafoudre coaxial adapté au GNSS (passage DC pour l'alimentation du préampli) | Obligatoire (voir exigence EX-20) | Non constaté (estimation 25 à 40 EUR) |
| Alimentation secourue | Mini-onduleur 5 V / 12 V avec batterie, ou HAT de secours pour Pi 5 | Évite les coupures et les corruptions de fichiers ; tient quelques heures | Non constaté (estimation 50 à 80 EUR) |

Les mentions « estimation » ne sont pas vérifiées sur une page marchande.

Le budget total en trois paliers (minimal, conseillé, référence) est dans le tableau de la section 4.3, avec les lignes de détail.

### 3.2 Câble d'antenne et connecteurs

Le préampli de l'antenne (37 dB pour la VSP6037L selon les fiches des distributeurs, environ 40 dB
pour l'ANT3B) fixe le bruit du système : les pertes placées **après** lui ne dégradent presque pas
le rapport signal/bruit (formule de Friis : 13 dB de pertes derrière un préampli de 40 dB coûtent
moins de 0,1 dB de C/N0). Ce qui compte est le **gain net à l'entrée du récepteur** = gain du
préampli − pertes (câble, connecteurs, parafoudre, séparateur passif) + gain d'un séparateur actif :
le garder **entre ≈ 15–20 dB et ≈ 40 dB** (plage exacte sur la fiche du récepteur). Avec un préampli
de 37–40 dB, cela laisse jusqu'à ≈ 20 dB de pertes. Pertes à 1,5 GHz, la bande la plus exigeante (fiches Times Microwave et
distributeurs) :

| Câble | Diamètre | Perte à 1,5 GHz | 10 m | 20 m | 30 m | Usage conseillé |
| --- | --- | --- | --- | --- | --- | --- |
| LMR-240 (ou équivalent « 240 ») | 6,1 mm | ≈ 0,32 dB/m | 3,2 dB | 6,4 dB | 9,6 dB | jusqu'à ~15 m ; souple, connecteurs faciles |
| LMR-400, RTK-400 (ou équivalent « 400 » de 10,3 mm) | 10,3 mm | ≈ 0,16–0,17 dB/m | 1,7 dB | 3,4 dB | 5 dB | 15 à 40 m ; rigide, rayon de courbure ≥ 25 mm |
| LMR-600 | 15 mm | ≈ 0,11 dB/m | 1,1 dB | 2,2 dB | 3,3 dB | au-delà de 40 m, ou avec un séparateur ; très rigide, connecteurs N |
| RG-58, RG-174 | 5 / 2,8 mm | nettement plus | — | — | — | **à proscrire** au-delà d'une rallonge de 1 à 2 m |

À ajouter : environ 0,2 dB par connecteur, 0,5 dB par parafoudre, ≈ 4 dB pour un séparateur deux
voies. Au-delà de 30 à 40 m, la meilleure solution n'est pas un câble plus gros : **placer le
récepteur et le Raspberry Pi près de l'antenne** et descendre un câble Ethernet (PoE possible), qui
ne perd rien du signal GNSS.

Rigidité : les câbles de classe 400 à âme pleine (LMR-400, RTK-400) sont très raides. Trois
parades : **LMR-400-UF** (UltraFlex, âme toronnée, nettement plus souple, ≈ 5 à 10 % de pertes en
plus) ; ou un **montage mixte** : le câble rigide pour la longue partie fixe, et une **queue souple
de 0,5 à 1 m** (LMR-240-UF) à chaque extrémité, pour ne jamais faire porter la raideur ni le poids
sur le connecteur de l'antenne (+ ≈ 0,4 dB pour les deux raccords) ; ou, sous 15 m, du LMR-240-UF de
bout en bout. Dans tous les cas : câble attaché au mât par des colliers, aucun effort sur la prise
TNC, rayon de courbure respecté (≥ 25 mm pour un 400 souple, davantage pour un rigide).

Où acheter en France : MHz Shop fabrique des cordons sur mesure (catégorie « 50 ohms WiFi 4G ») en
LMR-240-UF, HF-240, **RTK-400** (classe 400, 10,3 mm), LMR-400-UF et « type 600 » (15 mm) ; prix
de base affichés de 17 à 26 € TTC, longueur et connecteurs à préciser (pertes non affichées sur la
liste : demander la fiche du câble). Attention, ces cordons visent le WiFi : exiger des connecteurs
**TNC et SMA standard, pas RP-TNC ni RP-SMA** (polarité inversée, broche centrale absente), qui ne
font pas passer le signal ni l'alimentation du préampli.
https://www.mhzshop.com/Cables-et-cordons/Sur-mesure/50-ohms-WiFi-4G/

Connecteurs : la VSP6037L est en **TNC femelle** ; l'ANT3B aussi (version TNC) ; les cartes
récepteurs (ArduSimple, SparkFun) sont souvent en **SMA** ou **u.FL**. Prévoir donc un câble
LMR terminé TNC mâle côté antenne et, côté récepteur, soit un connecteur SMA mâle direct, soit une
rallonge courte (≤ 30 cm) vers SMA ou u.FL. Les connecteurs LMR-400/600 sont surtout en N : un
adaptateur N→TNC de qualité ajoute ≈ 0,2 dB. Étanchéité : ruban auto-amalgamant sur chaque
connecteur extérieur, boucle d'égouttement avant l'entrée du bâtiment. Le parafoudre doit laisser
passer le continu qui alimente le préampli.

## 4. Configuration pour l'absolu sans coût pharaonique

### 4.1 Principe

L'absolu vient de la méthode plus que du prix. Trois conditions comptent, dans cet ordre :

1. **Une antenne calibrée sur toutes les bandes utilisées.** Sans calibration complète, aucune session longue ne supprime le biais (section 2.2).
2. **Un support rigide, d'aplomb, avec une hauteur d'antenne (ARP) mesurée au millimètre.** Un support qui bouge de 2 mm ruine un résultat à 5 mm (cahier des charges, section 5).
3. **Une session statique longue.** Le bruit de mesure se moyenne ; le biais systématique, non.

Un récepteur à 225 EUR, une antenne bien calibrée et un support rigide donnent un meilleur absolu qu'un récepteur à 2 000 EUR sur un support mal fixé.

### 4.2 Trois méthodes complémentaires, du plus précis au plus autonome

| Méthode | Principe | Précision attendue | Dépendances | Rôle |
|---|---|---|---|---|
| (a) Rattachement par ligne de base statique 24 h à une station permanente | Calcul relatif entre la base et une station du RGP de l'IGN ou de l'EPN/EUREF, à moins de 30 à 50 km. Les fichiers RINEX de la station sont mis à disposition des utilisateurs et ses coordonnées RGF93/ETRF sont publiées. | Quelques mm, directement en RGF93 | Fichiers RINEX de la station, coordonnées publiées de la station, calibration d'antenne des deux extrémités | Fixer la coordonnée |
| (b) PPP statique 24 h pendant 3 à 7 jours avec produits finaux (CODE/IGS) | Calculé par le hub RTK Community (levé absolu intégré). Le résultat est exprimé en ITRF2020, puis converti en ETRF2000, puis en RGF93 v2b. | Environ 5 mm en plan, environ 1 cm en hauteur, à moyenner sur plusieurs jours | Produits finaux (orbites, horloges, biais) publiés avec quelques jours à deux semaines de retard ; ANTEX | Contrôler la coordonnée chaque jour |
| (c) PPP-SSR en temps réel (IGS SSR, Galileo HAS) en surveillance continue | Corrections SSR appliquées au flux de la base | Quelques cm | Flux SSR, convergence de quelques dizaines de minutes | Détecter un déplacement, pas fixer la coordonnée |

Points de contrôle sur le hub : `crates/hub/src/survey.rs` produit les résultats ITRF2020 et ETRF2000 (RGF93 v2b) pour l'ARP et le repère de la borne. En 2026, l'ETRF2000 diffère d'environ un mètre de l'ITRF2020 : toujours comparer des coordonnées exprimées dans le même repère et à la même époque.

Éléments sourcés :

- Le RGP « réalise, maintient et rend accessible » le référentiel RGF93 ; les données des stations sont diffusées aux utilisateurs après validation par l'IGN ([IGN, « La géodésie à l'IGN »](https://www.ign.fr/files/default/2020-08/geodesie-ign.pdf)).
- L'EPN compte plus de 300 stations, publie ses coordonnées en ETRS89 et en ITRS, et fournit des fichiers RINEX journaliers, horaires et de 15 minutes ([EUREF Permanent Network](https://en.wikipedia.org/wiki/EUREF_Permanent_Network), [EPN, coordonnées](https://www.epncb.oma.be/_productsservices/coordinates/EPN_clnwrms.php)).
- PPP statique, produits finaux IGS, sessions de 24 h : écarts RMS de 1 à 7 mm en plan et 3 à 11 mm en hauteur sur cinq stations IGS, GPS seul, une semaine ([FIG 2021, Atiz et al.](https://www.fig.net/resources/proceedings/fig_proceedings/fig2021/papers/ts05.4/TS05.4_atiz_ogutcu_et_al_11014.pdf)). Cet essai est un ordre de grandeur sur des stations IGS bien calibrées, pas une garantie pour une base amateur.
- Galileo HAS en temps réel : précision de l'ordre de quelques centimètres. Je n'ai pas relevé de valeur chiffrée dans les sources consultées : [évaluation des signaux d'essai HAS](https://pmc.ncbi.nlm.nih.gov/articles/PMC9931823), [évaluation de performance IGS 2024](https://files.igs.org/pub/resource/pubs/workshop/2024/IGSWS-2024-PS0314-Nosek-Galileo_High_Accuracy_Service_Performance_Assessment.pdf). À confirmer sur le hub avec une base de référence connue.

### 4.3 Budget « absolu » en trois paliers

Hypothèses : les prix de la section 3 et du tableau 2.1 ; les lignes « estimation » ne sont pas vérifiées. Le palier 1 suppose que le récepteur, l'antenne et le Pi 5 sont déjà possédés (cas du propriétaire : UM980 et ANT3B, base simple hors VBS). Palier 2 : UM982 en carte simpleRTK3B Compass à 299 € (ArduSimple) et Pi 5 de 1 Go à 50,94 € (Kubii, octobre 2026), suffisant pour une base à un ou deux récepteurs (mémoire à confirmer à l'essai).

| Poste | Palier 1 : ≈ 160 EUR (ré-emploi) | Palier 2 : ≈ 820 EUR (neuf, VBS-compatible) | Palier 3 : ≈ 1 875 EUR (référence, antenne IGS) |
|---|---|---|---|
| Récepteur | Déjà possédé (UM980 ou UM982) : 0 | UM982 (simpleRTK3B Compass) : 299 | mosaic-X5 : 569 (ou mosaic-G5 P6 en carte : ≈ 510, à vérifier : total ≈ 1 815) |
| Antenne calibrée | Déjà possédée (AS-ANT3BCAL01, NGS G01/G02) : 0 | ArduSimple Calibrated Survey (NGS, G01/G02 à vérifier) : ≈ 250 | Tallysman VSP6037L (IGS) : ≈ 800 (849 USD) + adaptateur éventuel ≈ 15 (estimation) |
| Support | Imprimé + tube alu + quincaillerie : 45 | Imprimé + tube alu + quincaillerie : 45 | Platine et plateau en tôle découpée (ou support métallique du commerce) + tête de réglage : ≈ 80 (estimation ; découpe à demander) |
| Pi 5 + SSD | Déjà possédé : 0 | Pi 5 1 Go 51 + SSD ≈ 60 (estimation) : 111 | Pi 5 8 Go 235 + SSD et HAT ≈ 60 (estimation) : 295 |
| Alimentation secourue | ≈ 60 (estimation) | ≈ 60 (estimation) | ≈ 60 (estimation) |
| Parafoudre + câble | ≈ 55 (estimation) | ≈ 55 (estimation) | ≈ 55 (estimation) |
| Total | ≈ 160 | ≈ 820 | ≈ 1 875 |
| Méthodes accessibles | (a) et (b) en GPS seul L1/L2 ; (c) en surveillance | (a), (b) en GPS seul L1/L2 ; (c) | (a), (b) multi-constellations si toutes les bandes sont calibrées ; (c) |
| Limite | Calibration partielle : pas de L5/E5/E6 ; UM980 : hors VBS | Idem (même famille d'antenne) | Vérifier l'ANTEX bande par bande avant achat |

Variantes : une commande groupée de la VSP6037L et du support peut réduire la ligne « antenne » du palier 3 ([`commande-groupee.md`](commande-groupee.md) ; aucun prix de palier n'est constaté). Le palier visé à 800 EUR par le propriétaire n'est atteint qu'en réemployant au moins le récepteur, le Pi 5 ou l'antenne ; en neuf, le palier 2 tombe à ≈ 820 EUR avec un Pi 5 de 1 Go au lieu de 8 Go (235 EUR TTC chez un distributeur en novembre 2026).

Pour rejoindre le réseau expérimental depuis une base Centipède existante, avec des combinaisons récepteur, antenne et support : [`reseau-experimental.md`](reseau-experimental.md).

### 4.4 Protocole recommandé

1. **Fixer la coordonnée : méthode (a).** Ligne de base statique de 24 h avec une station du RGP ou de l'EPN à moins de 30 à 50 km, en GPS seul L1/L2 si l'antenne n'est calibrée que sur ces bandes. Répéter avec une deuxième station permanente pour fermer la boucle. Noter le repère, l'époque, la version du produit de la station.
2. **Contrôler chaque jour : méthode (b).** Le hub calcule un PPP statique de 24 h avec produits finaux et compare à la coordonnée retenue. Proposition de seuils (à ajuster après quelques semaines de données) : alerte à 2 cm sur une session, et à 1 cm sur la moyenne glissante de 7 jours.
3. **Surveiller en continu : méthode (c).** Le PPP-SSR temps réel ne fixe rien. Il sert à détecter un déplacement de quelques centimètres et à déclencher un contrôle (a) et (b).
4. **Revérifier chaque année.** Refaire (a) sur 24 h et (b) sur 7 jours. Comparer à la coordonnée publiée. Refaire le contrôle de réception de la section 7 (aplomb, ARP, orientation, scellements, parafoudre).

Règle de publication : **ne publier une coordonnée que si (a) et (b) concordent à 1 cm près** sur chacune des trois composantes (Nord, Est, Haut), dans le même repère et à la même époque. En cas de désaccord en hauteur, prolonger la moyenne de (b) avant de relâcher le seuil. En cas de désaccord persistant : revoir d'abord la calibration d'antenne (bandes utilisées), l'ARP et l'aplomb.

## 5. Cahier des charges : emplacement et support

Chaque exigence est vérifiable : le moyen de vérification est indiqué. Les seuils chiffrés sont des règles de l'art ; je les ai étayés par un calcul quand c'était possible. À défaut de valeur sourcée, les écarts doivent être justifiés dans la fiche de site.

### 5.1 Horizon, multitrajet, interférences

| N° | Exigence | Vérification |
|---|---|---|
| EX-01 | Le ciel doit être dégagé dans les 360° d'azimut au-dessus de 15° d'élévation (aucun mur, arbre, toit, antenne de plus de 15° de hauteur angulaire). | Relevé du masque à l'inclinomètre ou photo plein ciel (objectif fisheye), annexés à la fiche. |
| EX-02 | Le ciel devrait être dégagé au-dessus de 10° d'élévation. | Idem EX-01. |
| EX-03 | Le mur porteur ne doit pas masquer le ciel au-dessus de 15° : le sommet du mur vu de l'antenne doit rester sous 15°. Pour un bras à 0,38 m du mur, le sommet du mur ne doit pas dépasser le plan de l'antenne de plus de 10 cm (atan(0,10 / 0,38) ≈ 14,7°). L'antenne doit donc être posée au sommet d'un pignon, d'un acrotère ou d'un débord de toit. | Mesure : hauteur du sommet du mur au-dessus de l'ARP et distance au mur. |
| EX-04 | Aucune surface métallique réfléchissante (toiture en tôle, garde-corps, gouttière, panneau, grillage) ne doit se trouver à moins de 1 m de l'antenne. Elle devrait en être à plus de 2 m. | Relevé de distances, photos. |
| EX-05 | L'antenne doit se trouver à au moins 0,30 m du mur ; elle devrait être à 0,50 m ou plus. | Mesure de `y_tete` sur le support. |
| EX-06 | Les surfaces horizontales réfléchissantes sous le plan de l'antenne (toiture, terrasse) devraient être à plus de 1 m en dessous. | Relevé de hauteur. |
| EX-07 | À la réception et après toute modification, les indicateurs de multitrajet (MP1/MP2 du contrôle qualité du hub ou d'un outil RINEX) devraient rester stables d'un jour à l'autre et sans structure forte sous 20° d'élévation. | Rapport QC sur 24 h archivé. |
| EX-08 | Les antennes d'émission 4G/5G, Wi-Fi, radio amateur et relais ne doivent pas se trouver à moins de 1 m de l'antenne GNSS. Elles devraient en être à plus de 3 m. Pour un émetteur de puissance : plus de 10 m, ou preuve par essai. | Relevé de distances ; essai C/N0 émetteur allumé et éteint. |
| EX-09 | Les onduleurs photovoltaïques, alimentations à découpage et câbles de puissance ne doivent pas se trouver à moins de 3 m de l'antenne ni de son câble. Ils devraient en être à plus de 5 m. | Relevé de distances ; essai C/N0 onduleur en marche et à l'arrêt. |

### 5.2 Stabilité, rigidité, dilatation

| N° | Exigence | Vérification |
|---|---|---|
| EX-10 | La fixation doit se faire sur une structure maçonnée porteuse (béton, brique pleine, pierre, parpaing plein). Elle ne doit pas se faire sur un bardage, une ossature bois, une gouttière, un mât télescopique, ni sur une cheminée. | Photo de la fixation, nature du support notée sur la fiche. |
| EX-11 | Les scellements doivent respecter la notice du fabricant (profondeur, distance au bord, diamètre) ; ils devraient être chimiques (tige filetée M8 à M10). Aucune fixation en bout de paroi fragile. | Notice du produit jointe ; essai de traction selon la notice. |
| EX-12 | Sous charge de vent de 100 km/h, le déplacement de l'antenne doit rester inférieur à 1 mm (horizontal et vertical). Les calculs de flèche du bras doivent être joints. | Calcul (voir encadré ci-dessous) + essai de charge. |
| EX-13 | Le bras doit être en tube du commerce, acier galvanisé ou inox de préférence, aluminium admis. Le plastique imprimé ne doit pas porter seul la charge du bras. Il devrait être court (moins de 0,5 m en porte-à-faux). | Plan ou photo du bras ; référence du tube. |
| EX-14 | La variation de position due à la dilatation thermique devrait rester sous 0,5 mm sur l'amplitude de température annuelle. | Calcul ; mesure de l'ARP en été et en hiver. |

Encadré : ordres de grandeur utilisés (à refaire pour chaque géométrie).

- Poussée du vent à 100 km/h : pression dynamique ≈ 463 Pa, surface vue de côté ≈ 0,016 m² (antenne 152 x 67 mm et tête de réglage), coefficient 1,2 : force ≈ 9 N. Poids de l'ensemble antenne + tête : ≈ 12 N.
- Flèche en porte-à-faux : δ = F L³ / (3 E I). Pour un tube aluminium 40 x 3 mm (I ≈ 6,0 x 10⁴ mm⁴, E = 70 GPa) de 400 mm : 0,04 mm horizontal, 0,06 mm vertical, rotation 0,01°. Pour un tube acier 33,7 x 2,9 mm de 400 mm : 0,03 mm horizontal, 0,04 mm vertical. Le tube n'est donc pas le point faible.
- Les points faibles sont les assemblages : fluage des pièces imprimées, flexion de la platine, jeu des scellements. D'où l'essai de charge : appliquer 20 N latéralement puis verticalement au niveau de l'antenne, mesurer au comparateur, vérifier le retour à zéro.
- Dilatation (valeurs usuelles de matériaux, non issues d'une source consultée) : aluminium 23 x 10⁻⁶ /K, acier 12 x 10⁻⁶ /K, PETG ≈ 60 x 10⁻⁶ /K. Pour un bras de 0,4 m et 60 K d'amplitude : aluminium 0,55 mm, acier 0,29 mm. L'acier ou l'inox est donc préférable pour viser moins de 0,5 mm. Une pile imprimée de 100 mm de haut en PETG varie de 0,3 mm pour 50 K : la garder courte.

### 5.3 Aplomb, orientation, ARP, filetage

| N° | Exigence | Vérification |
|---|---|---|
| EX-15 | La verticalité de l'axe de l'antenne doit être de 0,5° ou mieux ; elle devrait être de 0,2° ou mieux. Justification : une inclinaison θ décale horizontalement tout point situé à la distance h le long de l'axe de h·tan θ. À 0,5° : 8,7 mm par mètre ; à 0,2° : 3,5 mm par mètre. Le PCO vertical de l'antenne (61,7 mm sur G01 pour l'exemplaire actuel) donne 0,54 mm à 0,5° et 0,22 mm à 0,2°. Si la coordonnée est reportée sur une borne à 1 m sous l'ARP, 0,5° coûte 8,7 mm : trop pour un objectif de 5 mm. | Niveau à bulle sur le plateau, puis niveau numérique ou fil à plomb ; retournement à 180° (voir `support-mural.md`). Relevé à la réception et chaque année. |
| EX-16 | L'antenne doit être orientée avec son repère vers le nord géographique, à 5° près ; elle devrait l'être à 2° près. Justification : le PCO horizontal dépend de l'azimut. Pour l'exemplaire actuel, le PCO horizontal est de 3,2 mm (G01) et 4,8 mm (G02). Une erreur d'azimut δ déplace le centre de phase de ≈ PCO horizontal x δ : 0,28 à 0,42 mm à 5°, 0,11 à 0,17 mm à 2°. Le nord est le nord géographique, pas le nord magnétique. | Repérage du nord par carte ou par vecteur GNSS ; photo de l'antenne et de son repère. |
| EX-17 | La hauteur ARP doit être mesurée au millimètre, par deux mesures indépendantes qui diffèrent de moins de 1 mm, depuis un repère de référence matérialisé (clou, repère de nivellement, plot scellé) jusqu'au plan de référence de l'antenne défini dans sa fiche de calibration. Elle doit être documentée (valeur, date, mesureur, outil) et refaite si l'antenne est déposée. | Fiche de site, photo de la mesure. |
| EX-18 | Une mesure de référence indépendante du repère devrait être faite : rattachement au repère le plus proche (borne, repère de nivellement) avec une incertitude annoncée. | Croquis de rattachement. |
| EX-19 | L'embase de l'antenne doit être un filetage 5/8"-11 UNC standard (pas de 2,309 mm). Une antenne à filetage 1"-14 doit recevoir un adaptateur dédié, rigide, dont la hauteur est incluse dans l'ARP. | Calibre de filetage ou essai de vissage. |

### 5.4 Foudre, maintenance, documentation

| N° | Exigence | Vérification |
|---|---|---|
| EX-20 | Un parafoudre coaxial doit être installé à l'entrée du bâtiment, relié à la terre du bâtiment par un conducteur le plus court possible. L'antenne devrait se trouver dans la zone protégée d'un paratonnerre existant, sans le dépasser. Les règles applicables à l'installation relèvent de la série NF EN 62305 (non consultée ici : à lire avant l'installation). | Photo du parafoudre et de la liaison à la terre ; mesure de continuité. |
| EX-21 | L'antenne doit être accessible pour la maintenance en sécurité (échelle, nacelle ou ligne de vie) sans démonter la fixation murale. | Fiche de site : mode d'accès, dernier contrôle. |
| EX-22 | Des photos datées doivent être jointes : antenne et repère, panorama 360° du ciel, fixation, parafoudre, mesure de l'ARP. | Dossier photo. |
| EX-23 | Une fiche de site doit être tenue à jour (modèle en section 6). | Revue lors de chaque contrôle. |
| EX-24 | Un contrôle annuel doit être fait (liste de la section 7, colonne « annuel »). | Compte rendu daté. |

Le support mural imprimé (tolérances, matériau, limites) est décrit dans [`support-mural.md`](support-mural.md).

## 6. Modèle de fiche de site

Ne pas écrire ici de coordonnée de base privée dans un dépôt public : mettre la fiche remplie dans le dossier privé de la station.

| Champ | Valeur |
|---|---|
| Nom de la base (mountpoint) | |
| Date de création de la fiche | |
| Responsable (contact) | |
| Adresse du bâtiment (privé) | |
| Nature du support (béton, brique pleine, pierre) | |
| Orientation du mur (azimut « mur vers bras », degrés) | |
| Récepteur (modèle, version firmware) | |
| Antenne (modèle, numéro de série) | |
| Nom ANTEX déclaré au hub (type + radôme) | |
| Nom déclaré à Centipède | ADVNULLANTENNA |
| Bandes calibrées dans l'ANTEX utilisé | |
| Support (modèle, matériau du bras, diamètre du tube) | |
| Hauteur ARP (mm) : mesure 1 / mesure 2 / moyenne | |
| Plan de référence de l'ARP (selon calibration) | |
| Date de mesure de l'ARP | |
| Verticalité (degrés), valeur à 0° et à 180° du niveau | |
| Orientation de l'antenne (écart au nord, degrés) | |
| Masque d'horizon : élévation max par azimut (N, NE, E, SE, S, SO, O, NO) | |
| Surfaces réfléchissantes proches (nature, distance) | |
| Émetteurs et onduleurs proches (nature, distance) | |
| Parafoudre (modèle), liaison à la terre (section, longueur) | |
| Coordonnée retenue, repère, époque (dossier privé) | |
| Résultats (a) et (b), écarts (Nord, Est, Haut) | |
| Date de publication de la coordonnée | |
| Date du dernier contrôle annuel | |
| Photos jointes (liste) | |

## 7. Liste de contrôle de réception

À cocher lors de la réception (« R ») et à refaire chaque année (« A »).

| Réf. | Contrôle | R | A |
|---|---|---|---|
| EX-01/02/03 | Masque d'horizon relevé, aucun obstacle au-dessus de 15° (10° visé), mur sous 15° | [ ] | [ ] |
| EX-04/05/06 | Aucune surface métallique à moins de 1 m, mur à 0,30 m ou plus, toiture sous l'antenne à plus de 1 m | [ ] | [ ] |
| EX-07 | Rapport QC (MP1/MP2) sur 24 h archivé | [ ] | [ ] |
| EX-08/09 | Émetteurs à plus de 1 m, onduleurs à plus de 3 m ; essai C/N0 fait | [ ] | [ ] |
| EX-10/11 | Support maçonné porteur ; scellements conformes à la notice, essai de traction fait | [ ] | [ ] |
| EX-12 | Essai de charge 20 N : déplacement sous 1 mm et retour à zéro | [ ] | [ ] |
| EX-13/14 | Bras en tube du commerce, serrage des colliers vérifié (jeu visible entre collier et berceau) | [ ] | [ ] |
| EX-15 | Verticalité mesurée à 0° et à 180°, au plus 0,5° (0,2° visé) | [ ] | [ ] |
| EX-16 | Repère de l'antenne au nord géographique, à 5° près (2° visé) | [ ] | [ ] |
| EX-17/18 | ARP mesuré deux fois (écart sous 1 mm), consigné, rattaché au repère | [ ] | [ ] |
| EX-19 | Filetage 5/8"-11 UNC (ou adaptateur), antenne vissée à fond sur son plan d'appui | [ ] | [ ] |
| EX-20 | Parafoudre et terre en place, continuité mesurée | [ ] | [ ] |
| EX-21/22 | Accès sûr ; photos datées jointes | [ ] | [ ] |
| EX-23/24 | Fiche de site à jour ; contrôle annuel daté | [ ] | [ ] |
| Section 2.2 | Déclaration au hub : profil ANTEX réel ; déclaration à Centipède : `ADVNULLANTENNA` | [ ] | [ ] |
| Section 4.4 | Coordonnée publiée seulement si (a) et (b) concordent à 1 cm | [ ] | [ ] |

## 8. Sources

Antennes et prix :

- [ArduSimple, antenne calibrée quadri-bande IP67 (AS-ANT3B-CAL-01, NGS, L1/L2/L5/L6)](https://www.ardusimple.com/product/calibrated-survey-gnss-quadband-antenna-ip67/)
- [ArduSimple, antenne calibrée multi-bande IP67 (AS-ANT2B-CAL, NGS)](https://www.ardusimple.com/product/calibrated-survey-gnss-multiband-antenna-ip67/)
- [ArduSimple, lancement de l'antenne calibrée NGS](https://www.ardusimple.com/product-launch-new-calibrated-survey-antenna-with-ngs-calibration)
- [Fiche technique ArduSimple simpleANT3B Calibrated Survey (Mouser)](https://mouser.com/datasheet/2/1042/ArduSimple_Datasheet_simpleANT3B_Calibrated_Survey-3451859.pdf) et [version Mouser (PDF)](https://www.mouser.lt/pdfDocs/ANT3B-CAL.pdf)
- [Prix AS-ANT3B-CAL, 228,85 USD (FindChips)](https://www.findchips.com/detail/GNSS_ANTENNA_AS-ANT3B-CAL-L1256-SMATNC-01)
- [Prix AS-ANT3B-CAL, 289,86 USD (Xonelec)](https://www.xonelec.com/mpn/ardusimple/asant3bcall1256smatnc01)
- [ArduSimple, choke ring 3D tri-bande + bande L, 2 935 USD, NGS](https://staging3.ardusimple.com/product/3d-choke-ring-gnss-tripleband-l-band-antenna-ip67)
- [Tallysman VSP6037L-58, 849,01 USD (773grp)](https://www.773grp.com/collections/rf-antennas/products/33-vsp6037l-58-tallysman-wireless-inc)
- [Tallysman VSP6037L-01, description (Radiomag)](https://www.radiomag.com.de/product/33-vsp6037l-01.html)
- [Septentrio PolaNt-x MF.v2](https://www.septentrio.com/en/products/antennas/polant-x-mf) ; [prix sur demande (iXblue)](https://ixblue.com/store/gnss-antenna-septentrio-polant-x-mf) ; [notice de changement produit E6/L6/B3](https://www.septentrio.com/en/support/support-news/product-change-notification-enhancement-polant-mc-polantx-mf-antennas)
- [Harxon HX-CGX601A (Geneq)](https://geneq.com/land-surveying-geomatics/en/product/harxon/3d-choke-ring-antenna-11959) ; [Harxon HX-CGX601A (Geo-matching)](https://geo-matching.com/products/hx-cgx601a-3d-choke-ring-antenna)
- Annonces IGS d'ajouts à `igs20.atx` : [mai 2024](https://lists.igs.org/pipermail/igs-equipment-files/2024-May/000306.html), [décembre 2024](https://lists.igs.org/pipermail/igs-equipment-files/2024-December/000311.html), [igs20_2408](https://lists.igs.org/pipermail/igsmail/2026/008670.html)
- [NGS, calibrations d'antennes (ANTCAL)](https://geodesy.noaa.gov/ANTCAL/)

Récepteurs et ordinateur :

- [ArduSimple simpleRTK 4 Optimum (ZED-X20P), 225 EUR](https://www.ardusimple.com/?p=109730)
- [SparkFun ZED-X20P, 299,95 USD](https://www.sparkfun.com/sparkfun-allband-gnss-rtk-breakout-zed-x20p-qwiic.html)
- [ArduSimple simpleRTK3B-X5 (mosaic-X5), 569 EUR](https://www.ardusimple.com/product/simplertk3b-x5)
- [Unicore UM982, manuel utilisateur R1.7](https://en.unicore.com/uploads/file/UM982_User%20Manual_EN_R1.7.pdf) ; [ArduSimple simpleRTK3B UM982 (DigiKey, prix non lu)](https://www.digikey.ie/en/products/detail/ardusimple/AS-RTK3B-UM982-L125-NH/26255743)
- [Septentrio mosaic-G5 P6, cartes vers 510 EUR (gnss.store)](https://gnss.store/collections/mosaic-g5-p6) ; [kit mosaic-go G5 P6, 600 EUR (Septentrio)](https://shop.septentrio.com/en/shop/mosaic-go-g5-p6-gnss-module-receiver-evaluation-kit)
- Avis sur les récepteurs : [`../feuille-de-route-precision.md`](../feuille-de-route-precision.md) (6 bis)
- [SparkFun UM980 (Robot Italy), 439,13 EUR TTC](https://robot-italy.com/en/products/gps-23286-sparkfun-triband-gnss-rtk-breakout-um980)
- [Raspberry Pi 5 8 Go (RS), 194,08 EUR HT](https://befr.rs-online.com/web/p/raspberry-pi/0219255)
- [Kit Raspberry Pi 5 8 Go + SSD 512 Go (Kubii), 397,42 EUR TTC](https://www.kubii.com/en/nano-computers/5080-copy-of-housing-for-raspberry-pi-5-hat-3272496325746.html)

Méthodes et repères :

- [IGN, « La géodésie à l'IGN » (RGP)](https://www.ign.fr/files/default/2020-08/geodesie-ign.pdf)
- [EUREF Permanent Network](https://en.wikipedia.org/wiki/EUREF_Permanent_Network) ; [EPN, coordonnées](https://www.epncb.oma.be/_productsservices/coordinates/EPN_clnwrms.php)
- [PPP statique 24 h, produits finaux IGS (FIG 2021)](https://www.fig.net/resources/proceedings/fig_proceedings/fig2021/papers/ts05.4/TS05.4_atiz_ogutcu_et_al_11014.pdf)
- [Évaluation des signaux d'essai Galileo HAS](https://pmc.ncbi.nlm.nih.gov/articles/PMC9931823) ; [Performance du HAS (atelier IGS 2024)](https://files.igs.org/pub/resource/pubs/workshop/2024/IGSWS-2024-PS0314-Nosek-Galileo_High_Accuracy_Service_Performance_Assessment.pdf)

Code du dépôt : `crates/hub/src/api/station.rs` (antennes génériques, ANTEX), `crates/gnss-engine/src/models.rs` (repli de bande), `crates/hub/src/survey.rs` (levé absolu, ITRF2020 vers ETRF2000/RGF93 v2b).
