# Moteurs GNSS — plan des chantiers (préparé le 2/11 pour le 4/11)

**Historique.** Plan d'une séance du 4 novembre 2026. La description actuelle du moteur est
[moteur.md](moteur.md). Les chiffres de ce plan (lignes, essais) sont ceux du 2 novembre.

**Objet.** Fixer, avant d'y consacrer le quota Fable 5.1 (mercredi 4/11), ce que le moteur sait
faire, ce qui est prouvé et sur quoi, et quels chantiers demandent vraiment du calcul difficile.
Description du moteur : `docs/moteur.md`.

## État au 2/11

| | |
| --- | --- |
| Code | `crates/gnss-engine` 12 850 lignes, `crates/gnss-codec` 2 950, services du hub (`gnss-ppp`, `gnss-ssr`, `gnss-sim`, superviseurs RTK/PPP/SSR) 4 300 |
| Essais | 69 tests du moteur, tous verts (145 s en construction de mise au point, 1 ignoré : coût d'une liaison) ; essai de bout en bout du hub, 86 contrôles |
| Déployé sur le serveur d'essai | tout le moteur jusqu'au 1/11 (871fec1), y compris les corrections du banc : variantes de signal, époques à N,999 s, demi-cycles, un code par bande, NavIC |

**Ce qui est prouvé en simulation** (boucle fermée, vérité connue) : PPP statique et cinématique au
millimètre ; PPP-AR à deux et trois fréquences ; chaîne binaire complète (RTCM → lecture → PPP) ;
combinaison SSR avec rejet d'un fournisseur aberrant ; ligne de base RTK à 12 km (2 / 6 / 8 mm) ;
pièges des récepteurs mélangés (ligne de base nulle 0,1 mm, variantes de signal 9 mm, demi-cycles
≤ 1 cm) ; ajustement réseau (60 stations, une déplacée de 3 cm retrouvée) ; atmosphère régionale
(VTEC à 0,3 TECU, ZWD à 2 mm).

**Ce qui ne l'est pas encore sur données réelles** : la précision du PPP-AR des bases avec de vrais
flux SSR ; la fixation RTK sur le banc STN/STN2/STN3/STN4 après les corrections du 1/11 (déployées,
résultat non relu) ; la combinaison de vrais fournisseurs SSR (aucun branché : identifiants
nécessaires) ; l'atmosphère régionale sur de vraies bases.

**Point faible connu** : dans l'essai de bout en bout, le ZWD publié par le champ régional sort de
sa fourchette (0,08–0,16 m) environ une fois sur cinq.

## Chantiers proposés, par ordre

### 1. Validation sur données réelles (préalable à tout le reste)

Sans elle, les chantiers suivants optimisent un moteur jugé seulement sur le simulateur.

- **Banc RTK** (ligne de base nulle, résultat attendu : quelques mm quelles que soient l'antenne,
  l'atmosphère et les orbites) : relire les rapports déjà écrits sur le serveur d'essai dans `essais/rtk-*.txt`
  et l'état des liaisons (`GET /api/v1/bases/{mp}/rtk`). Lecture seule, compatible avec la
  campagne.
- **PPP des bases contre une référence indépendante** : enregistrement d'une base
  (`gnss-ppp record`, après la campagne), conversion RINEX (`gnss-ppp convert`), traitement par
  `gnss-ppp post` avec produits IGS finaux, comparé à un service PPP en ligne et au résultat de la
  campagne PPP d’un agent (écarts seulement, jamais de coordonnée dans les rapports). Les produits
  IGS (SP3, CLK, BIA, ATX) doivent être fournis en pièces jointes : le réseau de la session ne
  joint pas leurs serveurs.
- Sortie : un tableau d'écarts par base et par méthode, et la liste des défauts trouvés. C'est ce
  tableau qui ordonne la suite.

### 2. Fiabilité des fixations (fausses fixations)

La surveillance automatique peut dégrader ou mettre en quarantaine une base sur la foi d'une
solution fixée. Une fausse fixation doit donc être rare et détectée.

- Validation des entiers au-delà du test du ratio : taux de réussite du bootstrapping (probabilité
  de succès de LAMBDA), test sur les résidus après fixation, contrôle de cohérence entre arcs.
- Fix-and-hold seulement après validation ; reprise propre après un saut non détecté.
- Essais en simulation avec pièges : multitrajet, sauts d'un demi-cycle non signalés, satellite
  bas, éphéméride fausse.
- Probabilité de bonne fixation publiée avec chaque solution, prise en compte par la surveillance
  avant toute action automatique.

### 3. GLONASS dans la fixation

Exclu aujourd'hui (biais inter-fréquences propres à chaque fabricant). Sur une ligne de base entre
récepteurs de même marque, ou avec un étalonnage par paire de récepteurs, les doubles différences
GLONASS peuvent être fixées : plus de satellites, fixation plus rapide et plus sûre. Étalonnage
estimable sur le banc (même antenne).

### 4. Fournisseurs SSR réels

Brancher un ou deux flux réels (IGS RTS, CNES, BKG) : conventions (RTCM SSR 1057–1068 contre IGS
SSR, biais de phase 1265–1270 du CNES, datums d'horloge), comportement de la combinaison avec de
vrais écarts. Identifiants fournis par l'exploitant hors base de données ; lecture seule.

### 5. Atmosphère régionale

- Stabiliser le ZWD publié (défaut une fois sur cinq dans l'essai de bout en bout).
- Au-delà du champ plan : gradients d'ordre supérieur, STEC par satellite ; activer la contrainte
  de ZWD quand les bases fixées sont anciennes.
- À faire après le chantier 1 : le gain se mesure sur de vraies bases.

### 6. Plus tard

Lignes de base longues (> 60 km : ionosphère estimée plutôt que contrainte) ; multitrajet par
station (cartes de résidus) ; durée des essais du moteur (145 s en mise au point : faire tourner
les plus lourds en `--release`).

## Répartition proposée

| Quand | Modèle | Travail |
| --- | --- | --- |
| Avant mercredi | Opus 5.5 | ce plan ; relire les rapports du banc si tu les colles ; préparer les essais de pièges du chantier 2 (scénarios du simulateur) |
| Mercredi 4/11 | Fable 5.1 xhigh, max si besoin | chantier 2 (validation des entiers) et chantier 3 (GLONASS) : le calcul difficile ; chantier 1 dès que les données réelles sont là |
| Après le 6/11 | selon les résultats | enregistrements réels, produits IGS, fournisseurs SSR réels (chantiers 1 et 4) |

## Ce qu'il faut de ta part

- Les rapports du banc déjà présents sur le serveur d'essai : `ls essais/ && cat essais/rtk-*.txt` (lecture
  seule ; ils ne contiennent que des écarts).
- Après la campagne : l'accord pour enregistrer une ou deux bases quelques heures, et les produits
  IGS des jours concernés en pièces jointes.
- Pour le chantier 4 : le choix des fournisseurs SSR et leurs identifiants, déposés par toi sur le
  le serveur d'essai (jamais transmis ici).

## Contraintes

Rien sur le serveur d'essai ni sur les flux réels pendant la campagne PPP (fin le 6/11, 13:20:56 UTC) ; pas de
crtk.net ni de caster de production ; aucune coordonnée privée dans les rapports, seulement des
écarts.
