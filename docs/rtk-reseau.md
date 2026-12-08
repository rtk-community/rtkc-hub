# RTK réseau : stations virtuelles (chantier C-4) — document de conception

**Statut : stratégie validée par le propriétaire (D0, 10/11/2026).** Le cœur réseau du hub vient
en complément de `vbsd`, qui reste le VBS de production. Les deux procédés étant complémentaires,
(décision du propriétaire). Les
questions 2 à 8 du § 8 restent ouvertes. Rédigé le 10/11/2026 à partir de `main` (32ee9de). Les passages marqués « Détail
technique » s'adressent aux développeurs ; le reste se lit sans eux. **Avancement** : l'étape 2
(simulateur de réseau) est réalisée, voir le § 7 bis ; l'étape 3 (cœur réseau hors ligne) est
écrite et acceptée sur le simulateur, voir le § 7 ter. Il lui reste à passer sur les données
réelles, ce qui seul permettra la décision D2.

## En bref

Le RTK réseau consiste à utiliser **plusieurs bases à la fois** pour fabriquer, à côté du rover, une
base « virtuelle » débarrassée des erreurs dues à la distance. En relisant le dépôt et la
documentation de `vbsd`, le constat de départ change : **`vbsd` est déjà un vrai moteur de station
virtuelle** (calcul en réseau, interpolation, mesures synthétiques), mesuré sur un réseau réel. Le
vrai écart avec Leica Spider et Trimble Pivot n'est donc pas « avoir une station virtuelle » ; c'est
(1) **fixer complètement les ambiguïtés entre bases** (aujourd'hui `vbsd` s'arrête à mi-chemin, ce qui
limite sa portée à 13–40 km avec des UM980 et lui interdit les grappes mixtes), (2) un **contrôle
d'intégrité en temps réel**, et (3) des **indices de qualité par rover**. La proposition : garder
`vbsd` comme VBS de production, et construire dans le hub un **cœur réseau** par étapes, en
commençant par ce qui sert même si on ne sert jamais un rover avec (banc de mesure sur données
réelles, puis surveillance du réseau), avec **trois points d'arrêt** où le propriétaire décide de
continuer ou non. Rien ne garantit qu'on fera mieux que `vbsd` : les limites physiques qu'il a
mesurées s'appliquent aussi à nous. Avant tout, le moteur doit être éprouvé sur de vraies lignes de
base, car il montre aujourd'hui deux défauts non expliqués (hauteur GPS, fixation GPS + Galileo).

## 1. Ce que c'est, et pourquoi

Un rover RTK se compare à une base. Plus la base est loin, plus l'air traversé par les signaux
diffère entre les deux (ionosphère, troposphère), et plus le rover a du mal à trouver ses
« entiers » (les ambiguïtés). Le danger n'est pas seulement de ne pas fixer : c'est de **fixer faux
en affichant une précision centimétrique**. `vbsd` l'a mesuré : vers 20–35 km, un récepteur
bifréquence peut passer plus de la moitié du temps sur une fixation fausse (THEORY §9.4).

Le RTK réseau mesure ces erreurs **entre les bases**, dont on connaît la position, puis les retire
pour le rover. Trois façons de livrer le résultat :

| Technique | Ce que reçoit le rover | Messages RTCM 10403.3 | Remarques |
| --- | --- | --- | --- |
| **VRS / VBS** (station virtuelle) | une base ordinaire, placée près de lui | 1005/1006 + observations (MSM) | marche avec **tous** les rovers et toutes les constellations ; le rover doit envoyer sa position (GGA) |
| **MAC** (maître-auxiliaires) | une base réelle + les écarts mesurés vers ses voisines | 1014 à 1017 (GPS), 1037 à 1039 (GLONASS) | le rover fait lui-même l'interpolation ; **pas de message normalisé pour Galileo ni BeiDou** |
| **FKP** (pentes) | une base réelle + des pentes est-ouest et nord-sud | 1034 (GPS), 1035 (GLONASS) | même limite : GPS et GLONASS seulement |

S'y ajoutent les messages de résidus réseau (1030 GPS, 1031 GLONASS : un indicateur de qualité) et
1032 (position de la base physique derrière une station virtuelle).

**Ce que proposent Spider et Pivot** (d'après leurs documents publics, non vérifié en détail ici) :
Trimble Pivot sert surtout du VRS ; Leica Spider surtout du MAC (« MAX ») et une station
individualisée (« i-MAX », l'équivalent du VRS) ; les deux ajoutent une surveillance de l'intégrité
du réseau et des indices ionosphériques. Leurs réseaux utilisent des récepteurs géodésiques tous
semblables, des antennes calibrées, et des bases espacées de 50 à 70 km (ordre de grandeur
couramment cité, pas une mesure de notre part).

**Ce que le réseau y gagne**, si cela marche :

- une **portée plus grande** entre bases (moins de zones blanches, moins de bases à installer) ;
- une **précision plus régulière** loin d'une base, et surtout **moins de fixations fausses** ;
- un **indicateur de confiance par rover**, que le RTK simple ne peut pas donner ;
- une surveillance des bases beaucoup plus fine (un réseau qui « ferme » au millimètre voit tout de
  suite une base qui déraille).

## 2. L'existant : inventaire honnête

### Dans le dépôt

| Brique | Fichier | Ce qu'elle fait | Ce qu'elle ne fait pas |
| --- | --- | --- | --- |
| Ajustement réseau | `crates/gnss-engine/src/network.rs` | dit **quelle base a bougé**, à partir des lignes de base déjà calculées (déplacements, gradient conjugué, repondération) | aucune ambiguïté, aucune atmosphère, aucune correction : ce n'est **pas** du RTK réseau, malgré son nom |
| Atmosphère régionale | `crates/gnss-engine/src/atmo.rs` | tire du PPP de chaque base l'ionosphère et l'humidité, ajuste un champ **plan** régional, toutes les 30 s, pour accélérer le PPP du hub | pas de correction par satellite utilisable en RTK ; dépend du PPP et de flux SSR ; niveau fixé par le code |
| Ligne de base RTK | `crates/gnss-engine/src/baseline.rs` | calcule la position d'une base depuis une voisine, ambiguïtés fixées ; gère les récepteurs de marques différentes et le défaut L2 des UM980 (`l2w_unreliable`) | éprouvée **au simulateur à ≈ 12 km seulement** ; estime une position (inutile entre bases connues) ; pas de pentes troposphériques ; ionosphère « petite » par hypothèse (2 ppm) |
| Fixation validée | `ar.rs`, `lambda.rs` | chaîne de contrôles (taux de réussite, cohérence, ratio, résidus) ; zéro fausse fixation sur les bancs | pas de cascade par combinaisons longues (voie extra-large, voie large) ni de fermeture de triangles. *Depuis l'étape 3 (§ 7 ter) : cascade voie large → voie étroite et fermeture existent, dans `netrtk.rs`.* |
| Encodeur MSM7 | `crates/gnss-engine/src/obs.rs` (`encode_msm7`) ; 1005, 1033 et 1230 dans `crates/gnss-codec/src/station.rs` | écrit des observations RTCM | la phase est omise au-delà d'un certain écart (`obs.rs:725`, correction prévue par C-2) |
| Simulateur | `crates/gnss-engine/src/sim.rs`, `crates/hub/src/bin/gnss_sim.rs` | bases cohérentes, doublure de `vbsd` (contrat du caster), rover qui envoie sa GGA | ionosphère : une simple pente est-ouest (heure locale) ; humidité **identique partout** ; bruit blanc ; pas de réseau de bases en une commande ; le rover simulé **ne calcule pas** de position. *Depuis l'étape 2 (§ 7 bis) : atmosphère commune, réseau en une commande et mesures de rover existent ; le bruit reste blanc.* |
| Intégration VBS | `crates/hub/src/vbs.rs`, `docs/vbs.md`, `patches/caster/0001-vbs-serving-hook.patch`, `deploy/docker/vbsd.Dockerfile` | prépare les fichiers de `vbsd`, montre ses décisions, pose des sondes, compare « servi » et « repli » | aucun calcul : le hub ne reproduit aucune règle de `vbsd` |
| Supervision RTK | `crates/hub/src/rtk.rs`, `crates/hub/src/bin/gnss_ppp.rs` (`rtk_supervisor`) | un abonnement par base partagé entre liaisons, une tâche par liaison | — (réutilisable tel quel) |
| PPK | `crates/hub/src/ppk.rs` | position d'un rover par ligne de base, après coup | — (servira de « rover d'essai ») |

`docs/moteur.md` (« Périmètre et choix ») dit d'ailleurs : moteur VRS/MAC **non développé**.

### `vbsd` (tiers : Philippe Bourcier, BSD-3, avec MRTKLIB BSD-2)

Lu dans ses `SPEC.md` et `THEORY.md`, au commit épinglé par le hub (0810713, 31/10/2026). **Ce qu'il
fait déjà** : un filtre par liaison maître → auxiliaire (sans inconnue de position, avec pentes
troposphériques), la fixation en réseau des combinaisons longues (voie extra-large, voie large), la
fermeture des triangles, l'interpolation par collocation ancrée au maître, la synthèse des mesures
(MSM7 + 1005 par tuile de ≈ 10 km), le passage direct de la base la plus proche pendant les trois
minutes de démarrage, et des **règles de service mesurées** sur un vrai réseau (leave-one-out sur
plusieurs jours). C'est un travail sérieux et honnête sur ses limites.

**Ce qu'il ne fait pas, d'après sa propre documentation :**

- **La dernière étape de fixation (voie étroite) n'est pas active.** Le niveau de l'ionosphère est
  donc donné par le code, pas par la phase ; il reste des erreurs de 15 à 56 cm sur certains
  satellites (THEORY §7.4). C'est la cause principale des limites qui suivent. L'auteur écrit qu'il
  manque « un test d'acceptation de la voie étroite qui rejette les entiers faux » (§3.3).
- **Enveloppes étroites** : UM980/UM982 de 13 à 40 km (30 km d'après notre feuille de route), sans
  correction ionosphérique sur GPS ; mosaic-X5 de 28 à 60 km ; **jamais** de grappe mixte ni tout-F9P.
- **Rien, en cours de service, ne prédit une fixation fausse** (SPEC §10) : les règles sont décidées
  d'avance. Nous n'y avons pas vu de contrôle permanent par une station témoin.
- Pas de MAC ni de FKP, pas d'indice de qualité par rover.

### Conclusion de l'inventaire

Refaire en Rust ce que `vbsd` fait déjà **n'apporterait rien** au réseau. Ce qui manque vraiment,
chez nous comme chez lui, tient en trois points : fixer complètement les entiers entre bases de façon
sûre, contrôler le résultat en continu, et dire à chaque rover ce que vaut ce qu'il reçoit.

## 3. Choix proposé, et pourquoi

1. **Station virtuelle (VRS), pas MAC ni FKP.** Les messages MAC et FKP normalisés n'existent que
   pour GPS et GLONASS ; or le réseau repose sur Galileo et BeiDou (le GPS L2 des UM980 est
   défaillant, GLONASS est exclu des fixations). De plus, à notre connaissance, les récepteurs bon
   marché (F9P, UM980) n'exploitent pas ces messages (à vérifier par modèle). Le MAC pourra venir
   plus tard pour des clients équipés Leica ou Trimble : ce sont **les mêmes corrections**, envoyées
   brutes au lieu d'être interpolées.
2. **`vbsd` reste le VBS de production.** Le moteur du hub le **complète**, il ne le remplace pas
   d'office. Il vit à côté, sur un point de montage expérimental séparé, désactivé par défaut.
3. **Commencer par ce qui est utile de toute façon** : (a) un banc de mesure sur données réelles,
   (b) un **observatoire du réseau** dans le hub (entiers entre bases, fermetures, état de
   l'atmosphère, station témoin), qui surveille les bases et peut aussi contrôler ce que sert `vbsd`.
   La station virtuelle « maison » ne vient qu'ensuite, **si les mesures montrent un gain**.
4. **Le pari technique, clairement désigné** : réussir la fixation complète entre bases (voie
   étroite) grâce à la chaîne de validation d'`ar.rs`, plus stricte que le seul test du ratio. Si
   cela marche, l'ionosphère est connue au millimètre au lieu du décimètre : les grappes mixtes, le
   GPS des UM980 et une portée plus grande deviennent envisageables. **Si cela ne marche pas, on
   s'arrête** : on garde l'observatoire et on transmet nos mesures à l'auteur de `vbsd`.

**Réutilisé** : le filtre et la fixation validée du moteur, la supervision par liaison du hub, le
contrat caster ↔ `vbsd` (le bloc `vbs:` du caster est une liste : un second service peut être
branché sur un autre point de montage **sans nouveau patch**, à confirmer par un essai), la
doublure `gnss-sim vbsd`, les sondes et statistiques VBS du hub, le document de coordonnées de
`vbsd`, le banc MRTKLIB, et les **leçons mesurées de `vbsd`**, reprises comme exigences (§ 4).

## 4. Architecture

```
bases réelles ──(NTRIP, via le caster)──► service « gnss-vrs » (nouveau, désactivé par défaut)
                                            1. tri des mesures (sauts, signaux)        par base
                                            2. filtre réseau, entiers, fermeture       par liaison, par triangle
                                            3. corrections par satellite               par liaison
                                            4. station témoin (contrôle permanent)     par grappe
                                            5. interpolation à la position du rover    par tuile
                                            6. station virtuelle : MSM7 + 1005         par tuile
rover ──GGA──► caster ──(même contrat que vbsd)──► gnss-vrs ──RTCM──► caster ──► rover
                  └── refus (404), doute ou panne : base la plus proche (NEAR), comme aujourd'hui
```

**Principe de sûreté : dans le doute, on ne sert pas.** Le rover reçoit soit une station virtuelle
entièrement vérifiée, soit la base réelle la plus proche, telle quelle. Jamais un entre-deux.

| Composant | Rôle, en clair | Choix proposé |
| --- | --- | --- |
| Maillage | relier les bases en triangles (Delaunay), par famille de récepteurs et par repère | bases de confiance seulement (présentes dans le document de coordonnées) ; arêtes trop longues écartées |
| Filtre réseau | suivre, pour chaque liaison, l'écart d'atmosphère entre deux bases | positions **connues** (pas d'inconnue de position), une valeur d'ionosphère par satellite, troposphère avec pentes |
| Entiers et fermeture | fixer les ambiguïtés entre bases, du plus facile au plus difficile, et vérifier que chaque triangle « ferme » à zéro | cascade voie extra-large → voie large → voie étroite ; un triangle n'est **validé** que si ses trois côtés sont fixés et ferment |
| Corrections | par satellite et par liaison : une part ionosphère (« dispersive »), une part troposphère et orbite (« non dispersive ») | servies seulement si elles **réduisent** l'erreur en leave-one-out (test de la bonne taille, THEORY §9.6) |
| Station témoin | une base réelle, laissée hors du calcul, sert de rover de contrôle : on prédit ses corrections et on compare à ce qu'elle mesure | écart trop grand : la grappe est retirée du service ; c'est notre réponse à « rien ne prédit une fixation fausse » |
| Interpolation | estimer la correction à l'endroit du rover | plan ancré au maître (simple, sert de référence) **et** krigeage (collocation) ; le choix se fait à la mesure |
| Synthèse | fabriquer les observations de la base virtuelle à partir de celles du maître | MSM7 + 1005 virtuel + 1033/1230 du maître ; un satellite sans correction valide n'est **pas** émis |
| Indices par rover | dire ce que vaut le service à cet endroit | mode servi (virtuel / base directe), distance, nombre de satellites corrigés, âge, incertitude d'interpolation, résidu de la station témoin ; résumé en vert / orange / rouge dans le back-office et l'API |

**Cadences visées** (objectifs, à mesurer) : tout le réseau suivi à cadence lente (30 s) pour rester
« tiède » et alimenter l'observatoire ; passage à 1 Hz des seules grappes où un rover est présent ;
observations virtuelles à 1 Hz ; 1005 répété comme sur une base ordinaire. Un réseau tiède devrait
éviter l'attente de trois minutes au premier rover (hypothèse à vérifier).

**Latence** (objectif) : la station virtuelle part dès l'arrivée de l'époque du maître, avec les
corrections déjà en mémoire (âge maximal de quelques secondes, à régler) ; on n'attend pas les
auxiliaires. Cible : âge des corrections vu du rover inférieur à 2 s, mesuré par le rover de contrôle
du chantier C-1.

**Où cela tourne, et coût** (estimations, pas des mesures) : une ligne de base coûte aujourd'hui
≈ 1,1 ms par époque sur x86, 2 à 3 fois plus sur un Pi 5 (`docs/moteur.md`). Un maillage en
triangles compte environ 3 liaisons par base. À 30 s, 150 bases ne prendraient que quelques pour cent d'un cœur. À 1 Hz, une
grappe active (une dizaine de liaisons) prendrait de l'ordre de 3 % d'un cœur de Pi 5 : le serveur d'essai
tiendrait une dizaine ou une vingtaine de grappes actives, pas tout le réseau ; un VPS de 8 cœurs
tiendrait tout le réseau à 1 Hz. À mesurer à l'étape 3, avant tout déploiement. *Mesuré à
l'étape 3 (§ 7 ter) : ≈ 17 µs par liaison et par époque sur x86, soixante fois moins que cette
estimation ; 30 bases à 1 Hz prendraient moins de 0,5 % d'un cœur de Pi 5.*

**Pannes et replis**

| Situation | Réaction |
| --- | --- |
| Une base se tait, saute ou envoie des mesures abîmées | ses liaisons sortent du calcul ; les triangles touchés ne sont plus validés |
| Un triangle ne ferme plus, un entier est perdu ou refait | corrections de ce triangle retirées ; le rover est prévenu de la discontinuité (indicateur de verrouillage remis à zéro) |
| La station témoin contredit les corrections | grappe retirée du service, alerte dans le hub |
| Une base a bougé (verdict de `network.rs`) ou n'est plus dans le document de coordonnées | base exclue du maillage |
| Rover hors de l'enveloppe mesurée, hors du triangle, trop peu de satellites corrigés, grappe mixte non qualifiée | refus (404 avec le motif) : le caster sert la base la plus proche |
| Démarrage d'une grappe | base la plus proche, telle quelle, jusqu'à validation complète |
| Le service tombe ou ne répond pas | le caster replie sur NEAR (à prouver par un essai de bout en bout) |
| Orage ionosphérique | les fermetures et la station témoin se dégradent d'elles-mêmes : repli |

### Détail technique (pour les développeurs)

- **Modèle** : simples différences entre stations (pas de satellite de référence, corrections
  continues), sans état de position ; états : horloge par constellation (avec la dérivée
  1 − ρ̇/c, THEORY §9.1), ΔZTD, deux gradients (Chen–Herring, fortement contraints), ionosphère
  oblique par satellite, ambiguïtés par satellite et bande. Le filtre actuel (`ppp.rs`, réutilisé
  par `baseline.rs`) n'a pas de gradients et contraint l'ionosphère vers zéro (2 ppm) : à étendre
  dans un module à part (`gnss-engine::netrtk`), sans toucher au PPP ni aux lignes de base du hub.
- **Fixation** : doubles différences formées au moment de fixer ; cascade ordonnée par longueur
  d'onde réelle ; covariance gonflée pour la recherche à 1 Hz (erreurs corrélées dans le temps) ;
  chaîne d'`ar.rs` (cohérence χ², ratio une seule fois, résidus) appliquée à chaque étage ; aucun
  entier « déduit » d'un précédent n'est accepté sans contrôle propre (faiblesse relevée en THEORY
  §3.1). Fermeture entière sur chaque triangle, par satellite et par bande. Limite connue : la
  fermeture ne voit pas une erreur commune aux trois côtés (gradient troposphérique) ; c'est le
  rôle de la station témoin.
- **Corrections** : après fixation complète, l'ionosphère en double différence vient de la phase
  (combinaison sans géométrie), et le terme non dispersif de la combinaison sans ionosphère, par
  satellite : ce sont les grandeurs des messages 1015 et 1016. Sans voie étroite, on retombe sur le
  niveau donné par le code : même plafond que `vbsd`.
- **Interpolation** : plan pondéré (Wanninger 1995 ; Dai et al. 2003) et collocation à covariance
  exponentielle ancrée au maître (valeur nulle connue au maître). Le terme de hauteur de la
  troposphère est **modélisé**, seul le résidu est interpolé. Le levier géométrique (hors de
  l'enveloppe convexe) est calculé et sert de garde.
- **Synthèse** : mesures du maître translatées au point virtuel (géométrie refaite avec le temps
  de trajet propre au point, Sagnac), plus les corrections interpolées ; tout terme ajouté est
  connu en mètres, donc les ambiguïtés du rover restent entières. Essai « ligne de base nulle » :
  corrections nulles au point du maître → mesures identiques au bit MSM près, relues par un
  décodeur indépendant. 1005 en coordonnées conventionnelles sans marée, calcul sur la position
  déplacée par la marée (THEORY §9.9). Masque de sortie plus haut que le masque du réseau (25°
  chez `vbsd`). Identifiant de station différent d'une tuile à l'autre.
- **Tuiles** : une synthèse par tuile et non par rover (coût, vie privée, comparaison directe avec
  `vbsd`) ; les indices de qualité, eux, sont calculés à la position exacte de la GGA.
- **Service** : binaire `gnss-vrs` dans `crates/hub/src/bin`, conteneur et profil Compose propres,
  joignable du seul caster, parlant le contrat de `vbsd` (`GET /<lat>/<lon>/<alt>`, 404 avec
  `X-VBS-Rule` et `X-VBS-Reason`).

## 5. Risques et inconnues

| Risque | Ce qu'on sait | Parade |
| --- | --- | --- |
| **Le moteur n'est pas prouvé sur données réelles** | En PPP sur trois stations IGS (jour 2026-299) : hauteur GPS seule à −42 / −45 mm (déjà présente sans fixation, pire sans calibration d'antenne, cause ouverte), fixation GPS + Galileo de 9 à 12 % contre 68 à 72 % pour MRTKLIB ; en revanche zéro fausse fixation (résultats sur les branches `travail/banc-igs-resultats` et `lot6/moteur-ar`, pas encore dans `main`) | **prérequis** : étape 1 ci-dessous. Ces défauts sont vus en PPP ; entre deux bases, beaucoup d'erreurs s'annulent et ils peuvent disparaître… ou non : on ne le sait pas, il faut le mesurer. Si la cause touche la troposphère, elle fausserait les corrections en hauteur (`vbsd` a connu −12,6 cm ainsi) |
| Coordonnées des bases | 7 à 9 mm d'écart changent les entiers (THEORY §5.3) ; la cohérence compte plus que l'exactitude | une seule source : le document de coordonnées importé pour `vbsd`. **Aucune coordonnée issue du PPP du moteur** tant que le biais de hauteur n'est pas expliqué |
| Défaut C2W des UM980 | biais de code GPS L2 propre à chaque unité (3,24 m d'étalement), non corrigé par les micrologiciels ; le calibrer depuis L2C n'a pas aidé `vbsd` | L2C partout (déjà fait dans `baseline.rs`) ; la voie large GPS ne passe jamais par ce code ; l'UM980 reste un cas à part tant que la voie étroite n'est pas prouvée |
| Récepteurs mélangés | `vbsd` : une grappe mixte n'a **jamais** battu la base la plus proche ; F9P imprévisibles | commencer par des grappes homogènes ; le mixte seulement si la fixation complète le rend mesurablement sûr |
| Densité réelle du réseau | **aucune donnée dans le dépôt**. Indices : `vbsd` exige 4 bases de confiance dans 120 km ; 267 UM980 recensés dans son étude | étape 1 : carte des distances entre bases par famille, tirée de la base du hub et de la couverture VBS (`/vbs/coverage`) |
| La voie étroite ne se fixe pas de façon sûre | c'est le point où `vbsd` s'est arrêté, après un essai qui dégradait le rover (98 % → 13 % de fixations) | point d'arrêt D2 ; pas de service sans elle si elle n'apporte rien de plus que `vbsd` |
| Le simulateur est trop gentil | il partage les conventions du moteur (`docs/validation/moteur-vs-mrtklib.md`) | il sert à prouver la mécanique, jamais la performance ; celle-ci ne se juge que sur données réelles |
| Charge du Pi 5 | estimations seulement | cadence lente par défaut, 1 Hz à la demande, mesure à l'étape 3, VPS si besoin |
| Licences | hub AGPL-3.0, `vbsd` BSD-3, MRTKLIB BSD-2 : compatibles ; on peut s'inspirer de `vbsd` en le citant | prévenir son auteur et lui rendre nos mesures (courtoisie, et cohérence avec `docs/pr-amont.md`, qui dit que le hub ne développe pas de version concurrente) |
| Deux moteurs à entretenir | coût réel et durable | c'est pourquoi le plan prévoit de s'arrêter si le gain n'est pas net |

**Et la décision « réseau régional : à ne pas rouvrir » (feuille de route, § 5) ?** Elle porte sur
autre chose : recalculer orbites et horloges (SSR complet) et envoyer du PPP-RTK aux rovers. Le
C-4 ne le rouvre pas : aucune orbite, aucune horloge, aucun flux SSR ; seulement des différences
entre bases de position connue, et un rover inchangé. `vbsd` a d'ailleurs mesuré que les orbites
précises n'apportent rien ici (THEORY §9.11). L'esprit de cette décision reste le nôtre : ne pas
dépenser des semaines sans gain mesuré, d'où les points d'arrêt.

## 6. Validation

**1. Simulateur (prouve que la mécanique est juste).** `gnss-sim` doit d'abord apprendre :

- une **atmosphère commune à plusieurs bases**, qui varie dans l'espace : pente ionosphérique nord-sud
  et est-ouest, onde ionosphérique qui se déplace, humidité variable selon le lieu et l'altitude,
  pentes troposphériques ;
- un **réseau en une commande** (`gnss-sim network` : triangle, maillage régulier, maillage
  « réaliste » avec trous) et un **rover dont les mesures sont produites**, pas seulement la GGA ;
- des défauts réalistes : bruit corrélé dans le temps (multitrajet), biais de code propre à chaque
  unité (défaut UM980), coordonnées fausses de quelques millimètres, sauts de cycle, base muette.

Scénarios : champ plan (l'interpolation doit être exacte), champ courbe, orage, base qui tombe,
base déplacée de 1 cm, grappe mixte, rover au bord puis hors du triangle, entier faux injecté
(la fermeture et la station témoin doivent le voir), service coupé (repli NEAR).

*État au 10/11/2026 : les deux premiers points sont faits (§ 7 bis). Du troisième, seuls les sauts
de cycle existent ; le reste, et les scénarios de panne, viendront avec les étapes qui les jugent.*

**2. Données réelles publiques rejouées (seul juge de la performance).**

- **RGP (IGN)** : le plus réaliste. Fichiers RINEX journaliers à 30 s, publics et gratuits ; des
  fichiers horaires à 1 s existent aussi (stations couvertes et durée de conservation à vérifier).
  Le 30 s suffit pour juger le cœur réseau ; il faut du 1 s pour juger un rover.
- **EUREF (EPN)** : 30 s publics ; du 1 Hz pour une partie des stations seulement.
- **IGS** : stations trop éloignées pour un réseau RTK ; utile seulement au banc du moteur.
- Limite à dire : ce sont des récepteurs géodésiques. Le comportement des UM980, F9P et mosaic du
  réseau ne se verra que sur des **enregistrements Centipède**, avec l'accord du propriétaire.

Méthode : **leave-one-out**, comme `vbsd` (on retire une base réelle, on fabrique sa station
virtuelle depuis ses voisines, on compare à ses vraies mesures), puis un rover rejoué par deux
moteurs indépendants (notre PPK et MRTKLIB). Les mêmes fichiers passent aussi par les outils de
`vbsd` (`vbs_loo`, `vbs_pipeline`) pour une comparaison directe.

**Mesures et critères proposés** (à ajuster avec le propriétaire ; l'échelle est celle de `vbsd`,
pour pouvoir comparer) :

| Mesure | Critère proposé |
| --- | --- |
| Fausses fixations au simulateur | **zéro**, tous scénarios |
| Fermeture des triangles (données réelles) | part d'entiers qui ne ferment pas : publiée par étage ; aucune correction servie depuis un triangle non fermé |
| Erreur de correction en leave-one-out | publiée par distance (10 à 100 km) ; doit être plus petite que l'erreur sans correction |
| Rover : temps « conforme » (fixé, ≤ 2,5 cm en plan) | supérieur à celui de la base la plus proche, **jour par jour** |
| Rover : temps « nuisible » (> 10 cm) | jamais plus que la base la plus proche ; moins de 1 % ; aucun épisode de plus de 120 s |
| Taux de fixation, délai de première fixation | au moins ceux de la base la plus proche |
| Précision selon la distance à la base la plus proche | courbes publiées, plan et hauteur séparés |
| Intégrité | chaque panne injectée entraîne le repli avant qu'un rover simulé ne fixe faux |
| Face à `vbsd`, mêmes données | publié tel quel, gain ou non |

**3. Point de montage expérimental**, désactivé par défaut, distinct de `VBS`, d'abord visité par
les seules sondes du hub et le rover de contrôle (C-1). **Rien sur les flux réels, le serveur d'essai ou la station d'essai
sans le propriétaire.**

## 7. Plan de réalisation

Une PR par étape, chacune avec son essai d'acceptation. Les durées sont des **estimations** en
temps de travail d'agent, hors relecture et hors attente de données.

| N° | Étape | Essai d'acceptation | Effort estimé | Décision |
| --- | --- | --- | --- | --- |
| 0 | Ce document | relu et validé | fait | **D0** : accord sur la stratégie — **validé le 10/11/2026 (en complément de `vbsd`)** |
| 1 | **Prérequis moteur** : banc « lignes de base réelles » (paires RGP ou EPN à 10, 30, 60, 100 km ; GPS, Galileo, les deux ; comparaison à MRTKLIB et aux coordonnées publiées) + carte de densité du réseau. Aucun changement du moteur | le banc tourne, résultats publiés : taux de fixation, fausses fixations, biais de hauteur par distance | ≈ 1 semaine | **D1** : le moteur est-il assez sain ? Sinon, attendre les corrections (C-2, diagnostic du lot 6) |
| 2 | Simulateur réseau (atmosphère commune, `gnss-sim network`, rover mesuré) | champ plan retrouvé exactement ; deux bases voient la même atmosphère | **fait le 10/11/2026**, branche `travail/c4-simulateur-reseau`, à relire (§ 7 bis) | — |
| 3 | Cœur réseau **hors ligne** (filtre, cascade, fermeture, corrections), sur fichiers ; mesure du coût | simulateur : zéro entier faux, fermetures nulles ; RGP : taux de fermeture par étage | **écrit le 11/11/2026**, branche `travail/c4-coeur-reseau`, à relire (§ 7 ter) : simulateur accepté, coût mesuré ; **données réelles à passer** sur le PC | **D2** : la voie étroite se fixe-t-elle de façon sûre ? Sinon arrêt du volet « service », on garde l'observatoire. *Pas encore décidable : voir § 7 ter* |
| 4 | Interpolation + leave-one-out sur données réelles, comparaison à `vbsd` | tableau erreur de correction / distance ; plan contre krigeage | 1 à 2 semaines | **D3** : gain net sur la base la plus proche et sur `vbsd` ? Sinon arrêt, mesures transmises à l'auteur de `vbsd` |
| 5 | Observatoire dans le hub (états en base, page du back-office, alertes, station témoin), **sans servir de rover** | bout en bout simulé : base déplacée et entier faux signalés | 1 à 2 semaines | — (utile même sans la suite) |
| 6 | Synthèse hors ligne (MSM7, 1005), ligne de base nulle, rover rejoué par deux moteurs. Dépend du correctif MSM7 de C-2 | identique au bit près en ligne de base nulle ; critères du § 6 | ≈ 2 semaines | — |
| 7 | Service `gnss-vrs` et point de montage expérimental, désactivés par défaut ; indices par rover | `scripts/e2e.sh` : rover servi, refusé, replié, service coupé | 1 à 2 semaines | **D4** : essais sur flux réels, avec le propriétaire |
| 8 | Essais réels (enregistrements Centipède, puis sondes, puis un rover du propriétaire) | critères du § 6 sur le vrai réseau | à définir ensemble | mise en service ou non |

Total estimé : deux à trois mois si tout passe, avec trois sorties propres (D1, D2, D3). Les étapes
1, 2 et 5 gardent leur valeur même si le reste est abandonné.

## 7 bis. Étape 2 : le simulateur de réseau (fait le 10/11/2026)

**En bref.** Le simulateur sait maintenant fabriquer, en une commande, un réseau de bases et des
rovers qui voient **les mêmes satellites et la même atmosphère**, et il écrit à côté des mesures
la **vérité** de chacune (ce que l'ionosphère, la troposphère et l'erreur d'orbite y ont mis,
satellite par satellite). Le futur cœur réseau pourra donc être jugé terme par terme : ce qu'il
retrouve doit être ce que le simulateur a écrit. L'essai d'acceptation du plan est tenu : un champ
plan est retrouvé exactement, et deux bases au même endroit voient la même atmosphère. **Aucun
changement du moteur** ; les mesures des commandes existantes (`files`, `world`, `f9p`, `mosaic`)
sont inchangées au bit près. Comme le dit le § 5, cela prouve la mécanique, pas la performance.

### Ce qui a été construit

| Brique | Fichier | En clair |
| --- | --- | --- |
| Atmosphère commune | `crates/gnss-engine/src/simatmo.rs` | un seul champ, fonction du lieu et de l'heure, que tous les récepteurs interrogent. **Ionosphère** : une valeur au centre, une pente est et une pente nord, une dérive dans le temps, et au choix une bosse qui se déplace et une onde qui se propage. **Troposphère** : pression (part « sèche ») et humidité qui varient avec le lieu, humidité qui décroît avec l'altitude, pentes en azimut. Aucun tirage au hasard |
| Réseau | `crates/gnss-engine/src/simnet.rs` | N bases (triangle, maillage régulier, maillage irrégulier « à trous », ou placées à la main) et M rovers (fixes, en ligne droite aller-retour, en cercle). Mêmes orbites, mêmes horloges et mêmes **erreurs d'orbite radiodiffusée** pour tous (on peut les couper) ; chaque récepteur garde ses biais, ses ambiguïtés, son horloge et son bruit |
| Vérité | `truth.json` (structure `NetworkTruth`) | positions à chaque époque, retards zénithaux, et pour chaque satellite : contenu ionosphérique oblique, retard troposphérique, distance, horloge du satellite, effet de l'erreur d'orbite, enroulement de phase, **ambiguïtés entières** de chaque signal |
| Commande | `gnss-sim network` (`crates/hub/src/bin/gnss_sim.rs`) | écrit un RINEX d'observations par récepteur, la navigation commune, la vérité, et les repères vrais au format du banc « lignes de base ». Mêmes arguments, mêmes fichiers, octet pour octet |

### Lancer

```bash
# Sans option : triangle de 50 km, un rover fixe, une heure à 30 s, journée calme.
gnss-sim network /tmp/reseau

# Neuf bases espacées de 40 km autour de Toulouse, un tracteur qui fait des allers-retours de 5 km,
# une bosse ionosphérique de 4 TECU qui traverse le réseau d'ouest en est : deux heures à 30 s.
gnss-sim network /tmp/reseau 7200 30 1 lat=43.6 lon=1.4 h=150 net=grid:3x3:40 \
  rover=TRAC:-10,-8:line:8:60:5 iono_bump=4:-80,0:30:120,0

# L'essai d'acceptation « champ plan » : rayons parallèles, aucune mesure bruitée.
gnss-sim network /tmp/plan 900 30 5 net=triangle:60 rover=ROV1:4,-7 iono_rays=parallel noise=0
```

Toutes les options sont décrites en tête de `crates/hub/src/bin/gnss_sim.rs` ; des exemples
commentés et la lecture de la vérité sont dans [`bench/reseau/README.md`](../bench/reseau/README.md).

Le dossier contient `<NOM>.obs` (un RINEX 3.04 par récepteur, sa hauteur d'antenne dans
l'en-tête), `brdc.nav`, `truth.json` et `coordonnees.csv`. Ce sont des fichiers ordinaires :
`gnss-ppp ppk`, MRTKLIB ou le banc « lignes de base » les lisent sans rien savoir du simulateur.

### Ce que les essais prouvent

Tous tournent dans `cargo test` (`crates/gnss-engine/tests/sim_network.rs`, et les essais
`network_*`, `banc_*` et `rover_*` de `gnss_sim.rs`). Les chiffres sont ceux mesurés le 10/11/2026.

| Essai | Ce qu'il prouve | Mesuré |
| --- | --- | --- |
| `mesures_egales_a_la_somme_des_termes_de_la_verite` | chaque mesure de code et de phase est exactement la somme des termes écrits dans la vérité ; l'ionosphère retarde le code et avance la phase, plus fort sur les fréquences basses ; les biais des satellites sont communs à tous les récepteurs | reste constant à mieux que 1 µm sur 6 récepteurs |
| `champ_plan_retrouve_exactement` (**acceptation**) | l'ionosphère entre deux bases, tirée des **seules mesures** de trois façons, est celle de la vérité ; le plan des trois bases redonne la valeur de chaque rover (dans le triangle, en mouvement, et hors du triangle), satellite par satellite ; l'humidité de même | ≈ 7 000 doubles différences à 0,03 µm près (pour une ionosphère différentielle allant jusqu'à 18 cm à 60 km) ; interpolation à 0,02 µm près |
| `couche_mince_et_champ_courbe` | avec la vraie géométrie de la couche ionosphérique, un champ plan n'est retrouvé par un plan qu'à **0,5 mm** près à 60 km entre bases (limite physique de l'interpolation par plan) ; une bosse de 4 TECU n'est pas retrouvée par un plan | 0,46 mm ; 7,7 cm avec la bosse |
| `deux_bases_au_meme_endroit_voient_la_meme_atmosphere` (**acceptation**) | deux récepteurs différents au même point : vérité identique au bit près, codes égaux en double différence, phases égales à un entier près, celui de la vérité ; une base à 49 km voit autre chose | code : 0,004 µm ; phase : 6·10⁻⁸ cycle ; à 49 km : jusqu'à 37 cm |
| `erreurs_d_orbite_communes` | les erreurs d'orbite (jusqu'à 2 m) sont les mêmes pour tous et ne pèsent que quelques millimètres entre deux bases ; elles disparaissent quand on les coupe | 5 mm à 60 km |
| `memes_graines_meme_reseau`, `network_fichiers_reproductibles_et_coherents` | mêmes graines : mêmes mesures, même vérité, mêmes fichiers octet pour octet ; l'ionosphère relue **dans les fichiers RINEX** est celle de la vérité | 0,5 mm (la précision d'écriture du RINEX) |
| `banc_lignes_de_base_sur_une_paire_de_network` | le banc « lignes de base » passe sur une paire sortie de `gnss-sim network` (les deux stations du banc simulé, 8,7 km, sous l'atmosphère commune) : mêmes sessions et mêmes seuils que le script | fixation 90 / 82 / 97 % en statique et 64 / 58 / 98 % en cinématique (GPS, Galileo, les deux), **aucune fausse fixation** |
| `rover_mobile_de_network_retrouve_par_ppk` | les mesures d'un rover qui roule donnent, par PPK depuis une base à 4 km, la trajectoire écrite dans la vérité | 172 époques fixées sur 181, à 5 mm en plan et 14 mm en hauteur au pire |

Le banc complet, avec MRTKLIB, a aussi été lancé sur cette paire
(`bench/mrtklib/jeux/lignes-de-base-simule.sh <dossier> network`) : « essai simulé : réussi », avec
les mêmes chiffres pour gnss-engine que l'essai Rust.

### Ce qui n'est pas fait

- **Bruit blanc seulement.** Pas de bruit corrélé dans le temps (multitrajet), pas de biais de code
  propre à chaque unité façon UM980, pas de grappe mixte (tous les récepteurs suivent les mêmes
  signaux).
- **Pannes** (base muette, base déplacée, coordonnées fausses de quelques millimètres, entier faux
  injecté) : elles se fabriquent à partir des fichiers (retirer des époques, décaler une
  coordonnée) et seront écrites avec les étapes 3 à 5, qui doivent les détecter.
- **Fichiers seulement** : `gnss-sim network` ne pousse pas de flux vers un caster. Le temps réel
  viendra avec l'étape 7.
- Le fichier de vérité pèse environ 0,6 Mo par récepteur et par heure à 30 s (2,4 Mo pour quatre
  récepteurs pendant une heure) ; à 1 Hz, compter près de 18 Mo par récepteur et par heure.
- La valeur par défaut de l'atmosphère (15 TECU, pente de 1,1 TECU par 100 km, 12 cm d'humidité)
  est un **choix raisonnable, pas une mesure** : elle ne dit rien de l'ionosphère réelle d'un jour
  donné.

### Détail technique (pour les développeurs)

- **Coordonnées planes du réseau** : est = R·cos(lat₀)·(lon − lon₀), nord = R·(lat − lat₀),
  R = 6371 km, autour du centre du réseau (`Atmosphere::plane_km`). Elles sont linéaires en
  latitude et longitude : un champ « plan » l'est exactement, et la formule est écrite dans
  `truth.json` (`center`, `plane_radius_km`). Ce ne sont pas tout à fait des kilomètres vrais
  (0,3 % d'écart au centre, près de 1 % à 60 km au nord ou au sud) : `gnss-sim network` affiche
  les distances réelles entre bases.
- **Ionosphère** : VTEC(est, nord, t) sur une couche mince à 450 km, STEC = VTEC × obliquité,
  retard = 40,3·10¹⁶·STEC/f², ajouté au code et retranché à la phase. Deux géométries
  (`iono_rays=`) : `shell`, réaliste, où chaque récepteur a son point de percée et son obliquité ;
  `parallel`, pour l'acceptation, où tous voient le satellite dans la direction où le voit le
  centre du réseau. Dans ce second cas, un champ plan donne pour chaque satellite un retard
  **exactement** plan en fonction de la position du récepteur, ce que suppose l'interpolation par
  plan du § 4. Avec `shell`, l'écart (0,5 mm à 60 km) vient de l'obliquité, qui change avec
  l'élévation d'un récepteur à l'autre.
- **Troposphère** : ZHD de Saastamoinen à la hauteur du récepteur, multiplié par
  (1 + Δp/1013,25) ; ZWD = (plan + variation lente) × exp(−(h − h₀)/2000 m) ; projection de Niell
  à l'élévation vraie de chaque récepteur ; pentes en azimut de Chen et Herring. Le retard
  **oblique** n'est donc jamais exactement plan (hauteurs, élévations) : c'est le retard humide au
  zénith, ramené à la hauteur du centre, qui l'est, et c'est ce que l'essai vérifie. D'où la règle
  du § 4 : modéliser le terme de hauteur, n'interpoler que le résidu.
- **Instant** : le champ est interrogé à l'instant nominal de l'époque, le même pour tous ; la
  géométrie reste celle de l'instant vrai de réception de chaque récepteur. Deux récepteurs au
  même endroit dont les horloges diffèrent de 10 µs voient donc les mêmes retards zénithaux au bit
  près, et des retards obliques égaux à 0,2 µm près.
- **Vérité** : `NetworkTruth::from_json` relit le fichier (chaque nombre à son dernier bit près,
  la lecture décimale de `serde_json` n'étant pas exacte au bit). `plane_weights` donne les poids
  du plan de trois bases en un point. `SimWorld::generate_with_truth` rend la même vérité pour un
  récepteur seul, y compris sans atmosphère commune.
- **« Exactement »** signifie au micromètre : une pseudodistance de 20 000 km en double précision
  est connue à 4 nm près, et une double différence de combinaisons en cumule une dizaine.
- **Graines** : `seed` fixe les satellites, leurs biais et leurs erreurs d'orbite ; chaque
  récepteur a pour graine son rang dans le réseau (1, 2, 3…). L'atmosphère n'a pas de graine.
  `net=sparse` tire ses bases de `seed`.

## 7 ter. Étape 3 : le cœur réseau hors ligne (écrit le 11/11/2026)

**En bref.** Le hub sait maintenant, sur des fichiers, faire le calcul que `vbsd` ne termine
pas : entre des bases de position connue, **fixer toutes les ambiguïtés** (voie large, puis voie
étroite), vérifier que **chaque triangle ferme**, et en tirer pour chaque satellite ce que
l'atmosphère met entre deux bases, séparé en une part ionosphère et une part troposphère et
orbite, chacune avec son incertitude. Sur le simulateur de l'étape 2, l'essai d'acceptation est
tenu sur sept réseaux : **aucun entier faux, toutes les fermetures nulles**, corrections égales à
la vérité à leur incertitude près. Le coût est très faible : 30 bases à 1 Hz prennent un
millième d'un cœur de serveur. **Mais la question de la décision D2 reste ouverte** : le
simulateur est trop gentil (bruit blanc, pas de multitrajet, récepteurs tous semblables) pour
dire si la voie étroite se fixe de façon sûre sur de vraies stations. Le banc qui le dira est
écrit et répété hors ligne ; il doit tourner sur le PC, où sont les fichiers réels. Rien n'a été
changé au moteur existant (`ar.rs`, `baseline.rs`, `ppp.rs`).

### Ce qui a été construit

| Brique | Fichier | En clair |
| --- | --- | --- |
| Cœur réseau | `crates/gnss-engine/src/netrtk.rs` (nouveau module) | maillage des bases en triangles, une liaison par côté ; pour chaque liaison, la cascade voie large → voie étroite, la validation, le maintien des entiers ; la fermeture de chaque triangle ; les corrections par satellite et par liaison, et leur somme le long d'un chemin (corrections d'une base par rapport à une base maîtresse) |
| Validation | `netrtk::validate_integers` | la chaîne de contrôles d'`ar.rs`, reprise avec les mêmes réglages (`ArConfig`) et les mêmes motifs de refus (`ArRefusal`), sur un vecteur d'ambiguïtés quelconque : taux de réussite, recherche complète, cohérence, ratio. `ar.rs` lui-même n'est pas modifié (il est lié au filtre de position) |
| Commande | `gnss-net` (`crates/hub/src/bin/gnss_net.rs`) | lit un RINEX par base, les éphémérides, les coordonnées publiées et l'ANTEX ; écrit un bilan (par liaison, par triangle, coût, écarts à la vérité du simulateur) et, si on le demande, les corrections de chaque époque |
| Banc | `bench/reseau/coeur.py`, `jeux/reseau-reel-simule.sh` | essai d'acceptation sur le simulateur, mesure du coût, passage sur les données réelles du jeu 4, tableaux |
| Essais | `crates/gnss-engine/tests/netrtk_sim.rs` (11 essais), essais de `netrtk.rs` et de `gnss_net.rs`, `bench/reseau/test_coeur.py` | dans `cargo test` et `python3 -m unittest` |

### Comment cela marche

1. **Tout ce qui se calcule est retiré des mesures** de chaque base : distance au satellite,
   horloge du satellite, marée terrestre, troposphère d'un modèle, antenne. Il reste l'horloge du
   récepteur, l'atmosphère hors modèle et les ambiguïtés.
2. **Voie large.** Une combinaison de la phase et du code (Melbourne-Wübbena) ne contient plus ni
   distance ni atmosphère, seulement une ambiguïté de 86 cm de longueur d'onde (75 cm en
   Galileo). Elle est bruitée par le code : on la moyenne satellite par satellite, et l'entier
   n'est fixé que quand la moyenne est assez sûre. Compter 6 à 7 minutes au simulateur.
3. **Voie étroite.** La voie large connue, la phase « sans ionosphère » ne garde qu'une ambiguïté
   de 10,7 cm. Un petit filtre par liaison suit l'humidité de l'air au-dessus de chaque base et
   ces ambiguïtés ; LAMBDA propose les entiers. C'est l'étage difficile : 10,7 cm, c'est peu
   devant les erreurs de troposphère et d'orbite d'une longue liaison.
4. **Validation, à chaque étage**, par la chaîne d'`ar.rs`. Puis un entier n'est **maintenu**
   qu'après avoir été validé identique pendant trois époques et une minute. Un entier maintenu
   reste surveillé : si ses mesures s'en écartent, il est relâché.
5. **Fermeture.** En tournant autour d'un triangle, la somme des entiers d'un satellite doit
   être nulle (comparée à celle des autres satellites). Sinon l'un des trois est faux : les
   corrections de ce satellite ne sortent pas, et ses ambiguïtés sont reprises sur les côtés
   qu'aucun autre triangle ne confirme.
6. **Corrections.** Avec les entiers, la phase mesure au millimètre ce qui sépare les deux
   bases : la part **dispersive** (ionosphère, sur la première fréquence) et la part **non
   dispersive** (troposphère et orbite). Chaque valeur sort avec son écart-type et la mention
   « fermé » ou non. Ce sont les grandeurs que l'étape 4 interpolera.

### Résultats sur le simulateur

Essai d'acceptation par les fichiers (`python3 bench/reseau/coeur.py simule`, le 11/11/2026).
Bruits simulés : 30 cm sur le code et 2 mm sur la phase au zénith ; erreurs d'orbite de 2 à 3 m ;
une heure à 30 s sauf mention. Les écarts des corrections sont des moyennes quadratiques, en
double différence, époque par époque, sans lissage, tous satellites au-dessus de 10° ; entre
parenthèses, la grandeur vraie qu'il fallait retrouver.

| Réseau | Bases / liaisons / triangles | Liaisons (km) | Entiers faux | Fermetures non nulles : voie large | voie étroite | Ionosphère : écart (vraie), mm | Troposphère et orbite : écart (vraie), mm | Tout fixé après (min) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Triangle de 30 km, journée calme | 3 / 3 / 1 | 30 | 0 sur 5 662 | 0 sur 1 187 | 0 sur 1 119 | 11,9 (24) | 16,4 (70) | 10 |
| Maillage de 60 km, journée calme | 9 / 16 / 8 | 60 à 85 | 0 sur 29 228 | 0 sur 9 369 | 0 sur 8 534 | 11,7 (53) | 16,4 (147) | 11 |
| Maillage irrégulier à trous, pas de 50 km | 10 / 16 / 7 | 35 à 97 | 0 sur 29 308 | 0 sur 8 240 | 0 sur 7 539 | 11,9 (49) | 16,9 (135) | 10 |
| Maillage de 60 km, ionosphère agitée (40 TECU, forte pente, bosse de 4 TECU, onde) | 6 / 9 / 4 | 60 à 85 | 0 sur 15 714 | 0 sur 4 204 | 0 sur 3 711 | 11,7 (321) | 16,3 (140) | 10 |
| Triangle de 30 km, troposphère contrastée (humidité et pression en pente) | 3 / 3 / 1 | 30 | 0 sur 5 620 | 0 sur 1 184 | 0 sur 1 123 | 11,9 (24) | 16,5 (65) | 10 |
| Triangle de 30 km, un saut de cycle par récepteur toutes les 5 min | 3 / 3 / 1 | 30 | 0 sur 3 986 | 0 sur 845 | 0 sur 713 | 10,6 (22) | 14,7 (43) | 12 |
| Triangle de 30 km à 1 Hz, un quart d'heure | 3 / 3 / 1 | 30 | 0 sur 16 388 | 0 sur 5 105 | 0 sur 3 301 | 9,7 (17) | 13,5 (27) | 9 |

Les sept sont **acceptés**. « Tout fixé après » : délai médian, depuis un départ à froid, avant
que quatre satellites au moins aient leurs deux étages fixés sur une liaison.

Lecture : sur 106 000 entiers comparés à la vérité, aucun n'est faux, et sur 56 000 fermetures
contrôlées aucune n'est non nulle. Les écarts de 12 et 16 mm sont le bruit de phase simulé,
amplifié par les combinaisons ; ils valent 0,45 fois ce que le cœur annonce (il suppose 3 mm de
bruit de phase, le simulateur en met 2) et ne dépassent jamais 2,7 fois l'incertitude annoncée.
Un entier faux déplacerait la correction d'un bloc de 10,7 cm ou plus.

Les mêmes réseaux passent dans `cargo test` (`netrtk_sim.rs`), avec en plus :

| Essai | Ce qu'il prouve |
| --- | --- |
| `entier_faux_injecte_vu_par_la_fermeture` | un entier faussé d'un cycle à la main (voie étroite, puis voie large) est signalé par la fermeture **à l'époque même** ; ses corrections ne sortent pas ; le satellite est repris et fixé de nouveau, juste |
| `saut_d_un_cycle_non_signale` | un saut d'un cycle sur les deux fréquences à la fois, que rien ne signale (le cas le plus discret : 5 cm sur la phase sans géométrie, rien sur la voie large), est vu par le filtre de voie étroite ; aucun entier faux ne sort |
| `base_muette` | une base se tait cinq minutes : ses liaisons repartent de zéro, les autres continuent |
| `corrections_par_base_depuis_une_base_maitresse` | la somme des corrections le long d'un chemin de deux liaisons est bien ce que la vérité met entre les deux bases |
| `sauts_de_cycle` | un saut par récepteur toutes les cinq minutes : des époques perdues (57 % de satellites fixés au lieu de 76 %), aucun entier faux |

Essais plus durs, lancés à la main, tous **sans aucun entier faux** : bruit doublé (60 cm et
4 mm : écarts de 19 et 27 mm), six heures d'affilée (128 000 entiers), liaisons de 100 à 150 km,
orage ionosphérique (80 TECU, bosse de 15 TECU), les dix stations du jeu 4 à leurs positions
approchées (jusqu'à 137 km et 1 250 m de dénivelé). Avec un bruit triplé (6 mm de phase pour
3 supposés), le cœur ne fixe plus rien : il prend le bruit pour des sauts de cycle. C'est le
bon sens du défaut (rien de faux), mais cela dit que le bruit supposé devra être réglé sur de
vraies mesures.

**Ce que ces résultats ne disent pas.** Le simulateur partage les conventions du cœur, son
bruit est blanc, ses récepteurs sont tous les mêmes, ses antennes parfaites. Il prouve que la
mécanique est juste (formules, signes, entiers, fermeture, corrections), **pas** que la voie
étroite se fixe sur de vraies stations. À 137 km, il fixe encore sans faute : aucun réseau réel
ne le fera aussi facilement.

### Coût mesuré

`python3 bench/reseau/coeur.py cout`, le 11/11/2026, sur un cœur de serveur (Xeon à 2,3 GHz),
réseaux réguliers de 40 km, un quart d'heure à 1 Hz, GPS et Galileo :

| Bases | Liaisons | Triangles | Temps par époque | Par liaison et par époque | Part d'un cœur à 1 Hz | Mémoire prise par le calcul | Entiers faux |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 10 | 17 | 8 | 0,29 ms | 17 µs | 0,03 % | 0,4 Mo | 0 sur 88 950 |
| 30 | 69 | 40 | 1,11 ms | 16 µs | 0,11 % | 1,2 Mo | 0 sur 356 222 |

Soit ≈ 17 µs par liaison et par époque à 1 Hz (≈ 40 µs à 30 s, où chaque époque fixe davantage).
Un Pi 5 est 2 à 3 fois plus lent (`docs/moteur.md`) : **30 bases à 1 Hz y prendraient moins de
0,5 % d'un cœur**, et ≈ 1 Mo de mémoire. C'est une estimation par règle de trois, pas une
mesure sur le Pi. C'est aussi 60 fois moins que l'estimation du § 4 (1,1 ms par liaison) : le
cœur réseau n'a pas d'inconnue de position et son filtre est petit. La charge du Pi n'est donc
pas un obstacle, même pour tout le réseau à 1 Hz. (La commande `gnss-net` garde tous les fichiers
en mémoire, 15 Mo par base pour un quart d'heure à 1 Hz : c'est la lecture hors ligne, pas le
calcul ; un service en temps réel ne garde que l'époque courante.)

### Données réelles : le banc est prêt, les chiffres manquent

Cette session de travail n'a pas accès aux fichiers réels. Le passage est écrit
(`coeur.py reel`), répété hors ligne sur les dix stations du jeu 4 simulées et rangées comme les
vraies (`jeux/reseau-reel-simule.sh` : « répétition simulée : réussie »), et la marche à suivre
pour un agent est dans [`bench/reseau/README.md`](../bench/reseau/README.md). Il donnera,
par sessions de deux heures : le **taux de fermeture par étage** (le critère du § 6), les entiers
relâchés, la part fixée et le délai par distance, les motifs de refus de la validation.

Limite du jeu, à connaître avant de lire ses chiffres : il n'a que **deux triangles**, un très
court (Toulouse : 1, 9 et 9 km) et un très long (Marseille, Aix, Calern : 24, 131 et 137 km).
Aucun triangle de 30 à 60 km, la taille qui compte pour le réseau.

### Ce qui reste pour la décision D2

« La voie étroite se fixe-t-elle de façon sûre ? » Réponse aujourd'hui : **oui sur le simulateur,
inconnue sur le réel.** Pour décider :

1. **Passer le banc sur le jeu 4** (un agent, une vingtaine de minutes). Critère proposé :
   aucune fermeture non nulle en voie large ; en voie étroite, aucune sur le triangle de
   Toulouse, et sur les liaisons de plus de 20 km une part fixée et un nombre d'entiers relâchés
   qui se lisent sans ambiguïté. Une seule fermeture non nulle en voie étroite est un entier
   faux que toute la validation a laissé passer : c'est le chiffre à regarder en premier.
2. **Ajouter des triangles de 30 à 60 km** : trois ou quatre stations du RGP autour d'une paire
   existante, avec leurs coordonnées publiées. Sans eux, la fermeture ne juge pas la distance
   utile.
3. **Régler sur le réel** ce que le simulateur ne peut pas régler : bruit de phase supposé,
   durée de corrélation, seuils de saut de cycle. Et regarder les motifs de refus.
4. Attendre les corrections du moteur en cours sur une autre branche (éphémérides Galileo,
   #121) : le cœur réseau calcule la position des satellites avec `eph.rs` ; une position
   Galileo fausse ne s'annule pas tout à fait entre deux bases.

Ce que la fermeture ne voit pas, par construction, et qu'il faudra juger autrement (étape 4,
station témoin) : une erreur commune aux trois côtés d'un triangle, et un saut de cycle côté
station, qui entre avec des signes opposés dans les deux liaisons de la base et s'annule dans la
somme (c'est le filtre de voie étroite qui le voit, essai `saut_d_un_cycle_non_signale`).

### Ce qui n'est pas fait

- **Pentes troposphériques** (prévues au § 4) : pas d'état de pente dans le filtre. Au
  simulateur, des pentes communes au réseau ne gênent pas ; le réel dira s'il les faut.
- **Deux fréquences seulement** par constellation (GPS L1/L2, Galileo E1/E5a ; BeiDou possible,
  éteint par défaut ; GLONASS exclu). Pas de voie extra-large à trois fréquences.
- **Pas de lissage** des corrections ni de satellite de référence commun à tout le réseau : les
  corrections sortent époque par époque, par liaison ; l'étape 4 en aura besoin.
- **Surcharge océanique** non modélisée (quelques millimètres entre une station côtière et une
  station à 60 km dans les terres).
- **Récepteurs de marques différentes** : les signaux communs sont choisis par liaison et le GPS
  L2 P(Y) des UM980 est écarté comme dans `baseline.rs`, mais rien n'a été essayé, faute de
  simulateur ou de fichiers.
- **Temps réel** : le cœur traite déjà époque par époque (`NetCore::process`), mais seule la
  lecture de fichiers existe. L'observatoire du hub est l'étape 5.

### Détail technique (pour les développeurs)

- **Par liaison, en simples différences entre stations** ; doubles différences formées au
  moment de fixer et pour éliminer l'horloge dans le filtre. Une seule éphéméride par satellite
  pour tout le réseau à une époque donnée (sinon un changement d'éphéméride entre deux bases
  mettrait des mètres dans la différence).
- **Voie large** : moyenne de Melbourne-Wübbena par arc ; variance de la moyenne = max(variance
  empirique, variance du modèle) / n efficace, n efficace = min(n, 1 + durée / 30 s) (erreurs de
  code tenues pour corrélées sur 30 s : à 1 Hz on ne va pas plus vite qu'à 30 s) ; biais commun
  des récepteurs estimé sur les entiers déjà maintenus ; `validate_integers` ; surveillance
  (écart de plus de 0,4 cycle et de 4 σ à la médiane).
- **Voie étroite** : états = retard humide au zénith hors modèle à chaque bout (a priori commun
  10 cm, différence 1 cm + 0,5 ppm + 2 cm par km de dénivelé, marche aléatoire 10⁻⁴ m/√s) et une
  ambiguïté flottante par satellite ; mesure = phase sans ionosphère − c·f₂/(f₁² − f₂²)·N_large,
  en double différence par constellation ; bruit gonflé de (30 s / cadence) à cadence rapide.
  Recherche : covariance augmentée du terme d'orbite (1 m × longueur / 22 000 km). Maintien :
  trois époques et 60 s au même entier, puis contrainte à 0,001 cycle. Surveillance : moyenne
  glissante du résidu (3 cm ou 4 σ).
- **Entiers en simple différence, d'origine arbitraire par constellation et par liaison** : le
  satellite de référence peut changer sans rien refaire. La fermeture compare donc la somme
  autour du triangle à sa valeur la plus fréquente parmi les satellites (il en faut trois, dont
  une majorité d'accord).
- **Corrections** : ionosphère = (L1 − L2 − λ₁N₁ + λ₂N₂) / ((f₁/f₂)² − 1) ; non dispersif =
  phase sans ionosphère − λ_étroite·N₁ − c·f₂/(f₁² − f₂²)·N_large, plus la troposphère du modèle.
  Elles portent un terme commun à tous les satellites d'une constellation (horloges et biais des
  récepteurs), qui disparaît entre deux satellites (`LinkEpoch::double_differences`).
- **Piège de Galileo E1/E5a** : un cycle de voie large y vaut 2,95 cycles de voie étroite. Une
  voie large fausse d'un cycle y passe presque pour un entier de voie étroite (écart de
  0,05 cycle) et fausserait l'ionosphère de 56 cm. En GPS L1/L2 le rapport est 3,53 et l'erreur
  se voit. D'où la moyenne longue de la voie large, et sa fermeture propre.
- **Enroulement de phase** : non modélisé ; entre deux bases à 100 km il vaut moins d'un
  millième de cycle, et sa partie entière se fond dans l'ambiguïté (la comparaison à la vérité
  en tient compte).

## 8. Questions pour le propriétaire

1. **Stratégie** : d'accord pour garder `vbsd` en production et construire le cœur réseau du hub
   d'abord comme outil de mesure et de surveillance ?
2. **Données** : peut-on utiliser des enregistrements Centipède (archive du hub, banc de la station d'essai), ou
   seulement des données publiques (RGP) pour commencer ? Quelle région pour les premiers essais ?
3. **Réseau réel** : peut-on tirer de la base du hub la carte des bases par famille de récepteur,
   pour connaître les distances réelles et choisir les grappes d'essai ?
4. **Priorité** : d'accord pour faire de l'étape 1 (moteur éprouvé sur de vraies lignes de base) un
   préalable, quitte à attendre les corrections du moteur ?
5. **Critères** : l'échelle de `vbsd` (conforme ≤ 2,5 cm, nuisible > 10 cm) convient-elle ? Quel
   usage compte le plus : guidage agricole (plan) ou topographie (hauteur) ?
6. **Machine** : le service doit-il tenir sur le serveur d'essai (Pi 5), ou un VPS est-il acceptable ?
7. **MAC / FKP** : un utilisateur les demande-t-il (récepteurs Leica ou Trimble) ? Sinon ils restent
   hors du plan.
8. **Documents** : `docs/pr-amont.md` et `docs/moteur.md` disent aujourd'hui que le hub ne développe
   pas de moteur VRS. Les mettre à jour si ce plan est validé ?

## Sources

- RTCM Standard 10403.3 (2016) : messages 1005/1006, 1014–1017, 1030–1032, 1034–1035, 1037–1039, MSM.
- Wanninger, L. (1995), *Improved ambiguity resolution by regional differential modelling of the
  ionosphere*, ION GPS-95 (interpolation par plan).
- Wübbena, G. et al. (1996), *Reducing distance dependent errors for real-time precise DGPS
  applications by establishing reference station networks*, ION GPS-96 (FKP).
- Vollath, U. et al. (2000), *Multi-base RTK positioning using virtual reference stations*, ION GPS
  2000 (VRS).
- Euler, H.-J. et al. (2001), *Study of a simplified approach in utilizing information from permanent
  reference station arrays*, ION GPS 2001 (MAC).
- Dai, L., Han, S., Wang, J., Rizos, C. (2003), *Comparison of interpolation algorithms in
  network-based GPS techniques*, Navigation 50(4).
- Teunissen, P. J. G. (1995), *The least-squares ambiguity decorrelation adjustment*, Journal of
  Geodesy 70 (LAMBDA).
- `millipede-vbs-service` (Philippe Bourcier), `SPEC.md` et `THEORY.md`, commit 0810713 : tous les
  chiffres attribués à `vbsd` en viennent ; nous ne les avons pas remesurés.
- Dans le dépôt : `docs/feuille-de-route-precision.md` (§ 5, § 6, § 6 bis), `docs/vbs.md`,
  `docs/moteur.md`, `docs/validation/moteur-vs-mrtklib.md`, `docs/pr-amont.md`, et le code cité au § 2.
