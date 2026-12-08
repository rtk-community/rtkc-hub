# Rejoindre le réseau expérimental SSR RTK Community

Pour les propriétaires d'une base Centipède existante, avec leur récepteur et leur antenne actuels. Le réseau expérimental ne remplace pas Centipède : la même base continue d'alimenter Centipède, et un second flux part vers le hub RTK Community. Documents liés : [`README.md`](README.md) (cahier des charges du site, §5), [`support-mural.md`](support-mural.md), [`support-sol.md`](support-sol.md), [`commande-groupee.md`](commande-groupee.md). Avis sur les récepteurs : retours d'exploitation du réseau Centipède et [`../feuille-de-route-precision.md`](../feuille-de-route-precision.md) (6, 6 bis).

Dates et prix : novembre 2026 ; les prix non constatés sont « à demander ».

## 1. Ce que cela apporte

| Apport | Détail |
|---|---|
| Position absolue vérifiée | Levé 24 h sur le hub (PPP statique, rattachement RGP/EUREF : README 4.2), en RGF93 et ETRF2000, coordonnée publiée seulement si les deux méthodes concordent à 1 cm. |
| Surveillance PPP | Position journalière, vitesse estimée, sauts détectés (changement d'antenne, choc sur le support), alertes ([feuille de route](../feuille-de-route-precision.md) §4). |
| Antenne réelle déclarée au hub | Le hub applique le PCO et le PCV du profil ANTEX réel. **Le flux Centipède ne change pas** : il reste en `ADVNULLANTENNA`, position au centre de phase (convention Centipède). |
| Un seul récepteur, deux flux | Station de RTK Community envoie vers trois casters au plus par récepteur, avec un filtre de messages et un profil d'antenne par caster. |
| Retours à la base | État de chaque caster, qualité (multitrajet, C/N0), alertes de déplacement : voir le hub. Les décisions restent au propriétaire (coordonnée proposée, puis acceptée). |

Ce que cela n'apporte pas : pas de nouvelle correction pour les rovers, pas de régional SSR (feuille de route §5). Un site qui participe au VBS de Centipède dépend du choix du récepteur (section 5).

## 2. Conditions d'entrée

| N° | Condition | Vérification |
|---|---|---|
| C1 | **Antenne calibrée IGS ou NGS**, dont le nom ANTEX est connu. À ce jour est établi : `TWIVSP6037L NONE` présente dans `igs20.atx` ; `AS-ANT3BCAL01 NONE` calibrée NGS pour G01 et G02 seulement. Toute autre antenne : « à vérifier dans le fichier ANTEX » (README 2.3), non présentée comme calibrée. | Commande du README 2.3 sur une copie de `igs20.atx` ; bandes utilisées. |
| C2 | **Support conforme au cahier des charges** (README §5) : horizon, distance aux obstacles et émetteurs, scellement, rigidité, aplomb 0,5° ou mieux, orientation nord, ARP mesuré à 1 mm, parafoudre. | Liste de contrôle de réception (README §7). |
| C3 | **Levé de 24 h** au moins, sur le hub, avant publication d'une coordonnée. | Résultat du levé et accord (a)/(b) du README 4.4. |
| C4 | **Fiche de site** remplie (README §6), conservée dans le dossier privé de la station. | Fiche + photos datées. |
| C5 | **Micrologiciel à jour** du récepteur. UM980 : jamais une version 11xxx (trop ancienne pour le VBS) ; 20739 ou 25621, sachant qu'**aucune ne corrige le défaut de biais L2 P(Y)**. Autres récepteurs : dernière version stable du fabricant. | Version relevée dans la fiche. |
| C6 | Station de RTK Community installée, accès NTRIP au hub et à Centipède. | Page de la station ; état des deux casters. |

## 3. Étapes

1. **Inscription auprès de l'opérateur du hub.** Écrire à l'opérateur avec : le nom du point de montage Centipède, le récepteur et son micrologiciel, l'antenne (nom ANTEX), le support (mur ou sol). Ne pas communiquer de coordonnée précise par message public. L'opérateur crée la base et la fiche sur le hub.
2. **Jeton de station.** L'opérateur crée le jeton (fiche de la base, jetons de station) et le transmet par un canal privé. Il ne s'écrit jamais dans un dépôt, un message public ou une capture d'écran. Le stocker dans `secrets/` de la station, avec un mot de passe NTRIP pour le hub dans son propre fichier.
3. **Configuration multi-casters.** Exemple de `station.toml` (valeurs entre crochets et noms à remplacer ; aucun secret dans le fichier) :
   ```toml
   [pipeline.station]
   station_id = 1234
   antenna = "TWIVSP6037L NONE"
   antenna_pco_l1_neu_mm = [N, E, U]   # à lire dans igs20.atx, fréquence G01

   [[pipeline.output]]
   kind = "ntrip"
   name = "centipede"
   host = "caster.centipede.fr"
   mountpoint = "XXXX"
   password_file = "secrets/centipede"
   antenna = "null"                    # ADVNULLANTENNA, 1005 au centre de phase L1 = ARP + décalage

   [[pipeline.output]]
   kind = "ntrip"
   name = "hub"
   host = "<hub>"
   mountpoint = "XXXX"
   password_file = "secrets/hub"       # antenne réelle, 1005 à l'ARP
   ```
   Avec `antenna = "null"`, le décalage `antenna_pco_l1_neu_mm` est obligatoire : sans lui, la position envoyée à Centipède serait plusieurs centimètres trop basse. Le profil d'antenne réel est déclaré automatiquement au hub.
4. **Levé absolu.** Laisser tourner 24 h, lancer le levé sur le hub, comparer au rattachement par ligne de base à une station du RGP ou de l'EPN (README 4.2 et 4.4). Publier la coordonnée seulement si (a) et (b) concordent à 1 cm sur N, E et H.
5. **Suivi.** Contrôle PPP journalier sur le hub, seuils proposés (README 4.4) : alerte à 2 cm sur une session, 1 cm sur la moyenne glissante de 7 jours. Contrôle annuel (README §7, support-mural.md §10). Après toute dépose de l'antenne ou changement de récepteur : refaire le levé.

## 4. Combinaisons proposées

Prix : ceux du README (3.1, 4.3) et du [document de commande groupée](commande-groupee.md) ; « non constaté » = à demander au distributeur. Aucun prix n'est inventé.

| N° | Combinaison | Récepteur | Antenne | Support | Usage | Budget indicatif |
|---|---|---|---|---|---|---|
| 1 | **Je garde mon UM980** : simple base, hors VBS | UM980 existant (micrologiciel 20739 ou 25621) | Antenne actuelle (par ex. ANT3B calibrée NGS G01/G02) | Mural imprimé (ASA, README/support-mural) ou sol lesté | Base RTK directe vers Centipède + absolu et surveillance sur le hub. Le défaut L2 P(Y) est sans effet en simple base ; ne pas compter sur cette base pour le VBS. Solutions multi-bandes : surveillance seulement (README 2.2). | ≈ 160 EUR (palier 1 : support, alimentation, parafoudre) |
| 2 | **UM982 + VSP6037L** | UM982 (trois fréquences, sans P(Y)) | VSP6037L (IGS) | Mural à platine métal ou sol lesté | Base pour le VBS Centipède tant que le défaut de l'UM980 dure ; absolu complet avec une antenne IGS. Ne pas mélanger UM982 et UM980 dans un même groupe VBS. | UM982 : non constaté ; VSP6037L ≈ 800 EUR ; support ≈ 80 EUR (estimation) |
| 3 | **mosaic-X5 + antenne actuelle** | mosaic-X5 (569 EUR) | ANT3B calibrée NGS | Mural imprimé ou sol | Portée VBS 30 à 60 km ; absolu en GPS seul L1/L2 (calibration partielle). Bon point de départ avant d'acheter l'antenne IGS. | ≈ 569 EUR + support |
| 4 | **mosaic-X5 ou G5 P6 + VSP6037L, site de référence** | mosaic-X5 ou mosaic-G5 P6 (cartes vers 510 EUR, à vérifier) | VSP6037L (IGS) | Platine et plateau en tôle (inox 3 à 5 mm ou alu 5 à 8 mm), tête imprimée ASA ; ou sol lesté | Site de référence : absolu multi-constellations, surveillance, candidat pour l'ajustement en réseau. Pour le G5 P6 : vérifier le RTCM en mode base, le journal brut, le micrologiciel, puis le comportement dans le VBS (non évalué). | ≈ 1 875 EUR (palier 3, X5) ou ≈ 1 815 EUR (G5 P6 carte) |
| 5 | **Site de référence à deux antennes** | Deux récepteurs simples (par exemple deux mosaic ou deux UM982) | VSP6037L + ANT3B, à 1 à 5 m | Sol lesté ou deux platines murales ; la VSP6037L sur le support le plus rigide | Ligne de base courte permanente (surveillance au millimètre), calibration relative de terrain, multitrajet, secours. Voir section 6. | Somme de deux chaînes ; ordre de grandeur à demander |
| 6 | **Deux récepteurs sur une antenne** (banc d'essai du VBS) | Un récepteur en NEAR, l'autre en VBS | Une antenne, un séparateur actif (Tallysman 32-0165-01, cité par l'équipe du VBS) | Support de la base existante | Tester le VBS et diagnostiquer un récepteur (défaut UM980 : montage jugé très utile par l'équipe du VBS). Contrôle croisé par ligne de base nulle (feuille de route §6). | Prix du séparateur : non constaté |
| 7 | **Toit-terrasse sans perçage** | Au choix des lignes 1 à 4 | Au choix | Sol lesté : semelle de 600 mm, 4 dalles, mât de 1 m haubanné ([`support-sol.md`](support-sol.md)) | Immeuble ; l'étanchéité n'est pas percée. Plan d'antenne à 1 m au-dessus de la toiture. | Découpe à demander ; dalles à acheter |
| 8 | **Base F9P existante** | F9P (bi-fréquence) | Antenne actuelle | Support existant | Reste correcte en base RTK directe, inutilisable pour le VBS ; **ne pas ajouter de nouvelle base F9P**. Participation au hub : absolu et surveillance seulement, selon ce que le hub accepte. | Rien à acheter |

## 5. Choisir son récepteur

| Récepteur | VBS Centipède | Remarques |
|---|---|---|
| UM980 | 13 à 30 km | Le plus complet, mais biais L2 P(Y) (C2W) propre à chaque unité, non calibré, qu'aucun redémarrage n'efface ; le réseau se rabat sur L2C. Sans effet en simple base. |
| UM982 | À préférer pour le VBS tant que le défaut dure | Trois fréquences, pas de P(Y), même puce (1408 canaux), seconde entrée d'antenne inutile pour une base. |
| mosaic-X5 | 30 à 60 km | Tri-bande, 448 canaux, 569 EUR. |
| mosaic-G5 P6 | Non évalué | Quadri-bande, 789 canaux, 100 Hz, AIM+, Galileo HAS ; à vérifier pour une base (RTCM en mode base, journal brut, micrologiciel). |
| ZED-X20P | Non conseillé | Jugé « pas top comme puce » par le concepteur du VBS. |
| ZED-F9P | Inutilisable | Ne plus en ajouter. |

## 6. Site de référence à deux antennes : l'intérêt réel

Le cap d'un récepteur bi-antenne ne sert à rien pour une base fixe. L'intérêt tient à autre chose :

- **Ligne de base courte permanente** (1 à 5 m) : le hub suit la distance entre les deux antennes ; un support qui bouge d'un millimètre se voit.
- **Calibration relative de terrain** : une ANT3B posée à côté d'une VSP6037L, tournée par pas de 90°, permet d'estimer ce que la calibration NGS ne donne pas, surtout la composante verticale du PCO sur L5/E5/E6. Méthode publiée pour l'élévation : [MDPI Sensors 2022, 22(6), 2267](https://www.mdpi.com/1424-8220/22/6/2267). Ce n'est pas une calibration IGS : le résultat reste « relatif », à déclarer comme tel.
- **Multitrajet** : comparer deux antennes proches sépare l'effet du site de celui de l'antenne.
- **Secours** : si une chaîne tombe, l'autre garde la base en service.

Deux récepteurs simples plutôt qu'un bi-antenne : la seconde antenne d'un bi-antenne ne sort souvent pas de RTCM brut (flux de l'antenne secondaire désactivé en mode base, d'après des retours d'utilisateurs).

Attention : une seconde antenne sur le même mur ou le même mât double les sources de multitrajet et de couplage. L'écartement minimal entre antennes n'est pas établi ici : le choisir dans la plage de 1 à 5 m et le vérifier par mesure (C/N0 et multitrajet avant et après la pose).

## 7. Confidentialité

- Aucune coordonnée privée n'est publiée : ni dans ce dépôt, ni dans un message de groupe, ni dans une capture. La fiche de site remplie reste dans le dossier privé de la station (README §6).
- Les jetons, mots de passe NTRIP et fichiers `secrets/` ne quittent jamais la station. Un secret transmis par erreur est à révoquer et à recréer.
- La coordonnée de Centipède est la position au centre de phase ; celle du hub est à l'ARP. Elles ne sont ni l'une ni l'autre publiées par ce projet sans l'accord du propriétaire.
- Le hub n'expose que ce que le propriétaire accepte de partager (état, qualité, alertes). Demander à l'opérateur ce qui est visible par qui.

## 8. Sources

- [Feuille de route précision](../feuille-de-route-precision.md) (4, 5, 6, 6 bis) ; [README](README.md) (2.2, 2.3, 4.2 à 4.4, §5 à §7).
- [Unicore UM982, manuel R1.7](https://en.unicore.com/uploads/file/UM982_User%20Manual_EN_R1.7.pdf)
- [Septentrio mosaic-G5 P6, cartes (gnss.store)](https://gnss.store/collections/mosaic-g5-p6) ; [kit mosaic-go G5 P6 (Septentrio)](https://shop.septentrio.com/en/shop/mosaic-go-g5-p6-gnss-module-receiver-evaluation-kit)
- [Calibration relative d'antenne bas coût (MDPI Sensors 2022)](https://www.mdpi.com/1424-8220/22/6/2267)
- Manuel de la station (`docs/manuel/fr/manuel.md`, « Plusieurs casters et antenne présentée » ; jetons de station).
