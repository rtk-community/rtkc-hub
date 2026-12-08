# Décodeur GRIB2 du hub C

Décision du propriétaire du 16/12/2026 : écrire nous-mêmes un décodeur GRIB2, pour lire **par point**
(latitude, longitude) la pression de surface, la température et le point de rosée à 2 m, l'humidité
et la vapeur d'eau intégrée dans les fichiers publics du **DWD** (ICON-D2, ICON-EU) et d'**ECMWF open
data**. Ces valeurs serviront aux futurs modules météo du hub (retard troposphérique GNSS).

**Propre au hub C** (rien en Rust). **Éteint : la bibliothèque est construite avec le hub, mais rien
ne l'appelle encore.** Aucun réglage, aucune route, aucun téléchargement, aucun appel réseau.

> **Aucun vrai fichier du DWD ni d'ECMWF n'a encore été lu.** Tous les essais emploient des messages
> fabriqués par notre propre encodeur d'essai. La forme exacte des fichiers réels est « non
> vérifiée » : voir la liste [À vérifier au premier fichier réel](#à-vérifier-au-premier-fichier-réel).

## Fichiers

| Fichier | Rôle |
|---|---|
| `c/rtkc-hub/src/grib2.h` | l'interface (la seule chose à inclure) |
| `src/grib2.c` | messages, sections, description des champs, grille, lecture en un point, unités |
| `src/grib2_donnees.c` | décodage des valeurs (sections 5, 6, 7) |
| `src/grib2_aec.c` | décodeur CCSDS 121.0 (« AEC »), pour le template 5.42 |
| `src/grib2_bz2.c` | décompression bzip2 de l'enveloppe `.grib2.bz2` du DWD |
| `src/grib2_interne.h` | lecture de bits bornée, partagée par les quatre fichiers |
| `tests/grib2_encodeur.c` | **encodeur d'essai** (jamais lié au hub) |
| `tests/test_grib2.c`, `tests/grib2_vecteurs.h` | essais |
| `tools/grib2_bz2_vecteurs.py` | fichiers bzip2 de référence (libbz2 de Python), fabriqués à chaque essai |
| `fuzz/fuzz_grib2.c`, `fuzz/fuzz_grib2_flux.c` | fuzzing |
| `mk/grib2.mk` | construction et essais |

Écrit de zéro d'après les documents publics (manuel des codes de l'OMM, FM 92 GRIB édition 2 ;
recommandation CCSDS 121.0-B ; description du format bzip2). **Aucun code** d'ecCodes, wgrib2,
g2clib, cfgrib, libaec ni libbzip2 n'est repris. **Aucune dépendance nouvelle** : la bibliothèque
n'emploie que la bibliothèque C standard (`-lm`), pas même le reste du hub.

## Ce qui est pris en charge, ce qui est refusé

Un refus est toujours un **code d'erreur avec une phrase**, jamais une valeur inventée. Un champ
refusé reste listé (on voit ce que contient le fichier) ; les autres champs du fichier restent
lisibles.

| Section | Template | État | Remarque |
|---|---|---|---|
| 0, 1, 8 | — | lu | édition 2 seulement (édition 1 : `MH_GRIB2_E_EDITION`) |
| 2 (usage local) | — | ignorée proprement | longueur vérifiée, contenu non lu |
| 3 grille | **3.0** latitude/longitude régulière | **lu** | les 16 modes de balayage, pas absents (déduits des coins), angle de base et subdivisions, grille qui fait le tour de la Terre, grille décalée d'un demi-pas |
| 3 grille | 3.0 **réduite** (nombre de points variable par ligne), prédéfinie, **en quinconce** (une ligne sur deux décalée) | refusé | `MH_GRIB2_E_GRILLE` |
| 3 grille | **3.101** non structurée (ICON native) | **refusé** | message : prendre les fichiers « regular-lat-lon » |
| 3 grille | 3.1 (tournée), 3.40 (gaussienne) et toutes les autres | refusé | `MH_GRIB2_E_GRILLE` |
| 4 produit | **4.0** (instant) | **lu** | catégorie, numéro, échéance (table 4.4), deux surfaces (table 4.5) |
| 4 produit | **4.8** (moyenne, cumul… sur un intervalle) | **lu** | fin de l'intervalle, type de statistique, durée (premier intervalle seulement) |
| 4 produit | les autres (4.1 ensemble, 4.11…) | partiel | catégorie et numéro lus, **valeurs décodables**, mais niveau et échéance inconnus : le champ ne se trouve pas par niveau (`etat_produit = MH_GRIB2_E_PRODUIT`) |
| 5 données | **5.0** codage simple | **lu** | 0 à 32 bits |
| 5 données | **5.2** codage complexe | **lu** | découpage général des groupes ; valeurs manquantes 0, 1, 2 |
| 5 données | **5.3** complexe + différences spatiales | **lu** | ordres 1 et 2 |
| 5 données | **5.42** CCSDS | **lu** | options limitées, voir plus bas |
| 5 données | **5.40** JPEG 2000, **5.41** PNG | **refusé** | `MH_GRIB2_E_DONNEES`, le message nomme le format |
| 5 données | 5.4 (flottants IEEE), 5.50, 5.51, 5.61, 5.200… | refusé | `MH_GRIB2_E_DONNEES` |
| 5.2, 5.3 | découpage « ligne par ligne » (octet 22 = 0) | refusé | `MH_GRIB2_E_DONNEES` |
| 6 bitmap | indicateur **0** (bitmap présent), **254** (celui du champ précédent du même message, même grille), **255** (aucun) | **lu** | |
| 6 bitmap | indicateur 1 à 253 (bitmap prédéfini par le centre) | refusé | `MH_GRIB2_E_BITMAP` |

Temps : unités de la table 4.4 converties en secondes : minute, heure, jour, 3 h, 6 h, 12 h, seconde.
Mois, année, décennie… n'ont pas de durée fixe : `echeance_connue = 0`, la validité n'est pas
calculée (jamais devinée).

### Valeurs manquantes

Une valeur manquante (point absent du bitmap, ou valeur manquante primaire ou secondaire du codage
complexe) vaut `NaN` dans le tableau des valeurs et est comptée (`manquants`). `mh_grib2_point` **ne
rend jamais `NaN`** : si l'un des nœuds dont il a besoin manque, il rend `MH_GRIB2_E_MANQUANT`. Les
valeurs de remplacement écrites dans le fichier (octets 24 à 31 du template 5.2) ne sont **pas**
employées.

### Grille décalée

Deux sens possibles, tous deux traités :

- grille dont la première longitude n'est pas 0 (ECMWF commence à 180°) ou dont les longitudes
  passent par 360° : la longitude demandée est ramenée modulo 360 ; une grille mondiale est
  interpolée à travers sa couture ;
- bits 5 à 7 du mode de balayage (points décalés d'un demi-pas) : acceptés si **tous** les points sont
  décalés (bits 5 et 6 ensemble, ou bit 7). Si une ligne sur deux seulement l'est, la grille n'est
  plus rectangulaire : refus.

### Interpolation

`MH_GRIB2_BILINEAIRE` (les quatre nœuds voisins) ou `MH_GRIB2_PLUS_PROCHE`. Un point exactement sur
un nœud ou sur un bord ne lit que les nœuds de poids non nul. Hors de la grille :
`MH_GRIB2_E_HORS_GRILLE`. La tolérance « sur le bord » est d'un milliardième de pas (arrondi des
calculs), pas davantage.

### CCSDS (template 5.42) : options prises en charge

| Option (octet 22) | État |
|---|---|
| prétraitement (0x08), avec ou sans | **lu** |
| « poids fort d'abord » (0x04), « 3 octets » (0x02) | acceptées : elles décrivent le rangement en mémoire chez l'encodeur, pas le flux |
| identifiants « restreints » (0x10) | lu pour 1 à 4 bits ; sans effet au-delà de 8 bits ; refusé de 5 à 8 bits (combinaison qui n'existe pas) |
| échantillons **signés** (0x01) | **refusé** |
| **bourrage** en fin d'intervalle de référence (0x20) | **refusé** : aucune référence indépendante pour le vérifier |
| blocs de 8, 16, 32 ou 64 échantillons | lu ; toute autre taille refusée |
| 1 à 32 bits ; 1 à 4096 blocs par intervalle de référence | lu |

Les options attendues chez ECMWF (0x0e : prétraitement, poids fort, 3 octets ; blocs de 32 ;
intervalle de 128) sont celles qu'ecCodes emploie par défaut, **non celles d'un fichier lu**.

### bzip2

`mh_grib2_bz2_decompresser` est une fonction **séparée** : l'appelant décide de décompresser, puis
ouvre le résultat. Niveaux 1 à 9, plusieurs flux collés, sommes de contrôle de chaque bloc et du
flux vérifiées. Le plafond de sortie est **obligatoire**. Refusés : les blocs « mélangés » de
l'ancien format (avant bzip2 0.9.5) et tout octet inconnu après la fin du flux.

## Sécurité : le fichier vient d'Internet

- Toute longueur (message, section, liste), tout compteur (points, valeurs, groupes, blocs) et tout
  nombre de bits est vérifié **avant** l'allocation ou la lecture qu'il commande ; les produits et les
  sommes passent par `<stdckdint.h>`.
- **Plafonds réglables** (`mh_grib2_limites`, 0 = défaut) : 8 000 000 de points par champ, 256 Mio
  alloués par décodage, 4 096 champs par fichier. Une « bombe » (4 milliards de points annoncés dans
  200 octets, avec 0 bit par valeur) est refusée sans rien allouer.
- Décompression bzip2 : sortie plafonnée par l'appelant, bloc borné par sa taille annoncée.
- Aucun `abort`, aucun `assert`, aucune valeur par défaut silencieuse : tout échec est un code
  (`mh_grib2_code`) et une phrase en français.
- Aucun état global : deux fichiers peuvent être lus en même temps par deux fils.
- Le tampon d'entrée n'est pas copié : il doit rester en place tant que le fichier est ouvert.
- Rien entre deux messages : des octets inconnus entre deux « GRIB…7777 » refusent le fichier.

## Emploi

```c
#include "grib2.h"

mh_grib2 *f;
char err[200];
if (mh_grib2_ouvrir(tampon, taille, nullptr, &f, err, sizeof err) != MH_GRIB2_OK)
	return echec(err);
size_t rang;
if (mh_grib2_trouver(f, &MH_GRIB2_PRESSION_SOL, 0, &rang) == MH_GRIB2_OK) {
	const mh_grib2_champ *c = mh_grib2_champ_n(f, rang);   /* dates, niveau, grille */
	mh_grib2_valeurs v;
	if (mh_grib2_decoder(f, rang, &v, err, sizeof err) == MH_GRIB2_OK) {
		double pa, hpa;   /* un décodage sert toutes les bases */
		if (mh_grib2_point(&c->grille, &v, 48.85, 2.35, MH_GRIB2_BILINEAIRE, &pa) == MH_GRIB2_OK &&
		    mh_grib2_pa_vers_hpa(pa, &hpa) == MH_GRIB2_OK)
			employer(hpa);
		mh_grib2_valeurs_liberer(&v);
	}
}
mh_grib2_fermer(f);
```

Pour un `.grib2.bz2` : `mh_grib2_bz2_reconnu`, puis `mh_grib2_bz2_decompresser(…, plafond, &brut,
&n, …)`, puis `mh_grib2_ouvrir(brut, n, …)` et enfin `free(brut)` après `mh_grib2_fermer`.

Conversions : `mh_grib2_pa_vers_hpa`, `mh_grib2_k_vers_c`, `mh_grib2_humidite_relative(T, Td)`,
`mh_grib2_point_de_rosee(T, HR)` (formule de Magnus sur l'eau liquide, coefficients d'Alduchov et
Eskridge 1996, de −80 à +60 °C ; hors domaine : `MH_GRIB2_E_VALEUR`). Un point de rosée au-dessus de
la température de moins de 0,5 K (arrondi du fichier) donne 100 % ; au-delà, c'est une erreur. La
vapeur d'eau intégrée est déjà en kg/m² (= mm d'eau) : pas de conversion.

**Ce que la bibliothèque ne fait pas** : ramener la pression de l'altitude de la maille à celle de
l'antenne (il faut le champ d'altitude du modèle et une formule hydrostatique). C'est le travail du
module météo qui l'emploiera.

### Identifiants des grandeurs

| Constante | Discipline / catégorie / numéro | Niveau | Nom DWD | Nom ECMWF | Unité |
|---|---|---|---|---|---|
| `MH_GRIB2_PRESSION_SOL` | 0 / 3 / 0 | sol (type 1) | `PS` | `sp` | Pa |
| `MH_GRIB2_TEMPERATURE_2M` | 0 / 0 / 0 | 2 m (type 103) | `T_2M` | `2t` | K |
| `MH_GRIB2_ROSEE_2M` | 0 / 0 / 6 | 2 m | `TD_2M` | `2d` | K |
| `MH_GRIB2_HUMIDITE_2M` | 0 / 1 / 1 | 2 m | `RELHUM_2M` | — | % |
| `MH_GRIB2_VAPEUR_INTEGREE` | 0 / 1 / 64 | tout niveau | `TQV` | `tcwv` | kg/m² |
| `MH_GRIB2_ALTITUDE_SOL` | 0 / 3 / 6 | sol | `HSURF` | — | m |

Ces numéros viennent des tables 4.1 et 4.2 de l'OMM. Ils sont **conformes aux définitions
d'ecCodes 2.50.2** (contrôle ci-dessous), mais **non vérifiés sur un fichier réel**. Si un centre code autrement (table locale, autre type de niveau),
`mh_grib2_trouver` rendra `MH_GRIB2_E_INTROUVABLE` : il ne se trompera pas de champ en silence. Un
identifiant libre se construit avec `mh_grib2_id` (−1 = n'importe lequel).

## Essais

Aucun téléchargement, aucune requête réseau, aucune donnée réelle dans le dépôt. Les messages sont
fabriqués par `tests/grib2_encodeur.c` à partir d'un champ analytique (bilinéaire dans chaque maille,
donc l'interpolation attendue est connue exactement) et relus.

| Commande | Ce qu'elle fait |
|---|---|
| `make grib2-check` | essais unitaires sous ASan et UBSan (compris dans `make check`) |
| `make grib2-valgrind` | les mêmes sous valgrind (compris dans `make valgrind`) |
| `make fuzz` | `fuzz_grib2` et `fuzz_grib2_flux` avec les autres cibles |
| `make normes` | gcc-14 et clang-18, `-std=c23 -Wall -Wextra -Wpedantic -Werror` et les autres options du hub |

Ce que couvrent les essais (`tests/test_grib2.c`) :

- chaque template pris en charge, valeurs comparées une à une : 5.0 de 0 à 32 bits ; 5.2 et 5.3
  (ordres 1 et 2) sans et avec valeurs manquantes primaires et secondaires, plusieurs découpages en
  groupes ; 5.42 pour 10 largeurs de bits × 4 tailles de bloc × 6 jeux d'options × 5 choix de codage
  des blocs ; bitmap 0, 254, 255 ;
- les 16 modes de balayage (avec et sans pas donnés), grille décalée, grille mondiale et sa couture,
  une seule ligne, une seule colonne, un seul point, point sur un nœud, un bord, un coin, hors grille ;
- produits 4.0 et 4.8, unités de temps, niveaux, dates (années bissextiles, dates impossibles) ;
- fichier de plusieurs messages, message de plusieurs champs, recherche des cinq grandeurs ;
- refus clairs : grilles, représentations, options CCSDS, bitmap prédéfini ;
- **entrées hostiles** : toutes les troncatures de sept messages (un par codage), chaque octet
  remplacé par cinq valeurs, une boucle de mutations déterministe, longueurs de section mensongères,
  compteurs géants, plafonds, différences spatiales qui débordent, sections dans le désordre ;
- CCSDS : quatre flux produits par **libaec 1.1.2** et relus à l'identique ; bzip2 : 21 fichiers
  produits par la **libbz2** de Python (un octet, vide, 256 symboles, plusieurs blocs, deux flux
  collés, suites de toutes longueurs, et nos messages GRIB2) relus à l'identique. Ces deux
  bibliothèques servent de référence en boîte noire ; leur code n'est pas dans le dépôt.

Les chiffres mesurés (nombre de vérifications, de cas fuzzés) sont dans le compte rendu de la
branche et dans `CHANGELOG.md`.

### Contrôles croisés faits à la main, hors dépôt

Deux bibliothèques ont servi de **référence en boîte noire** sur la machine de développement, le
16/12/2026. Rien d'elles n'est dans le dépôt, et ces contrôles ne sont pas dans `make check` (ce ne
sont pas des dépendances du hub). Ils ne remplacent pas la lecture d'un vrai fichier.

- **ecCodes 2.50.2** (bibliothèque d'ECMWF, installée depuis PyPI dans un dossier temporaire ; un
  outil, aucune donnée météo) :
  - 1 600 messages **fabriqués par ecCodes** à partir de données synthétiques (5.0, 5.2, 5.3 d'ordres
    1 et 2, 5.42 ; avec et sans bitmap ; 8 à 24 bits ; les 16 modes de balayage) relus par notre
    décodeur : 533 041 valeurs, **0 écart** ; discipline, catégorie, numéro, type de niveau et nombre
    de valeurs manquantes identiques ; 4 056 points interpolés conformes aux quatre voisins que donne
    ecCodes (les modes « colonnes d'abord » et « lignes alternées » n'ont pas pu être comparés en
    position : ecCodes ne les situe pas ; leurs valeurs, si) ;
  - les 12 champs de nos messages d'essai (les quatre codages, valeurs manquantes primaires et
    secondaires, bitmap, produit 4.8) **relus par ecCodes** : mêmes valeurs, mêmes dates de validité ;
  - les identifiants du tableau ci-dessus sont ceux que donnent les définitions d'ecCodes pour
    `sp`, `2t`, `2d`, `2r`, `tcwv` (ECMWF) et `PS`, `T_2M`, `TD_2M`, `RELHUM_2M`, `TQV`, `HSURF` (DWD) ;
    options CCSDS par défaut d'ecCodes : 0x0e, blocs de 32, intervalle de 128, 24 bits.
- **libaec 1.1.2** (`libaec.so.0` de la machine) : 2 350 flux produits par libaec relus par notre
  décodeur et 7 043 flux de notre encodeur d'essai relus par libaec, sur des données aléatoires,
  lisses, constantes et aux bornes, de 1 à 32 bits : **0 écart**. Avec l'option « bourrage », libaec
  1.1.2 n'a pas relu son propre flux dans notre essai : c'est pourquoi nous la refusons.

## À vérifier au premier fichier réel

Rien de ce qui suit n'a pu être vérifié sans télécharger un fichier. À faire avec l'accord du
propriétaire, sur un fichier de chaque source, **avant** de brancher un module dessus :

1. **DWD ICON-D2 et ICON-EU, dossiers « regular-lat-lon »** : template de grille (3.0 attendu),
   mode de balayage, pas donnés ou non, longitudes négatives ou supérieures à 180°.
2. **Template de données du DWD** : 5.0, 5.2 ou 5.3 ? Si c'est 5.3 : ordre, gestion des valeurs
   manquantes, découpage des groupes (général attendu).
3. **Enveloppe du DWD** : un seul flux bzip2 ou plusieurs ; un message par fichier ou plusieurs ;
   des octets entre les messages (nous les refusons).
4. **ECMWF open data** : template 5.42 et ses options (0x0e, blocs de 32, intervalle de 128
   attendus) ; nombre de bits (16 ou 24 ?) ; première longitude à 180° ou à 0° ; template de produit
   (4.0 attendu pour `oper`, autre chose pour les ensembles) ; lecture d'**un seul champ** par requête
   `Range` d'après le fichier `.index`.
5. **Identifiants** : discipline, catégorie, numéro et **type de niveau** de `PS`/`sp`, `T_2M`/`2t`,
   `TD_2M`/`2d`, `RELHUM_2M`, `TQV`/`tcwv`, `HSURF` ; en particulier le niveau de la vapeur d'eau
   intégrée (surface 1 seule, ou couche de 1 à 8).
6. **Bitmap** dans les champs de surface (points de mer ou hors domaine) : présent ou non.
7. **Version des tables** et tables locales (section 1) : sans effet sur le décodage des valeurs, mais
   à noter.
8. **Taille et temps** : mémoire et durée du décodage d'un champ entier d'ICON-D2 (environ un million
   de points) et d'ECMWF à 0,25° ; le plafond par défaut de 8 millions de points suffit-il au 0,1° ?
9. **Valeurs** : comparer quelques points à une lecture indépendante du même fichier (par exemple
   l'outil du centre, sur le PC), à la précision du codage.

## Limites connues

- Pas de lecture en flux : le fichier (ou le champ extrait par `Range`) est en mémoire.
- Un champ est décodé en entier avant de lire un point (un décodage sert toutes les bases).
- Pas de grille tournée, gaussienne ni native ICON ; pas de JPEG 2000 ni de PNG.
- Les produits autres que 4.0 et 4.8 sont décodés sans leur niveau ni leur échéance.
- Avec 0 bit par valeur **et** une gestion des valeurs manquantes (5.2, 5.3), la spécification ne dit
  pas si un groupe constant est présent ou manquant : nous suivons la règle générale (référence « tout
  à 1 » = manquant), ce qui donne « manquant ». Cas jamais vu, à confirmer.
- Les valeurs sont rendues en `double` (8 octets par point de grille).
