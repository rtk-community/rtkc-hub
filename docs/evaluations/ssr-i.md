# Évaluation de « ssr-i » (forme B) face à la note PPP-RTK

Date : 07/12/2026. Note de documents seulement : aucun code de ssr-i n'est importé dans ce dépôt.

## Ce qu'est ssr-i

ssr-i est une bibliothèque C23 du propriétaire, d'environ 5 600 lignes. Elle a été produite avec un agent, d'après la réponse du propriétaire, et serait sous licence AGPL-3.0-or-later. C'est le projet appelé « SSR-X du labo ».

C'est une **forme B** au sens de `docs/ppp-rtk/conception-rovers-eloignes.md` : un flux unique pour tout le réseau, lu par un rover qui calcule lui-même sa position. Ce flux porte :

- les orbites, les horloges et les biais ;
- l'ionosphère par krigeage, avec son incertitude ;
- la troposphère.

Côté rover, ssr-i fournit :

- un filtre en différences simples, par constellation ;
- le choix du lien : autonome, DGPS, PPP, PPP-RTK, VRS ou RTK ;
- un « bureau » de service ;
- un fichier texte d'échange, SSRT/1.

**Provenance.** Réponse de l'auteur, transmise par le propriétaire le 07/12/2026 : ssr-i a été écrit par un agent Build, dans une session sur le PC du propriétaire. À la question « le caster d'origine, vbsd, PRIDE ou Ginan ont-ils servi ? », l'auteur a répondu **non** pour les quatre : aucun n'était dans son dossier de travail, qui ne contenait que ssr-i, et rien n'a été lu, copié ni traduit.

**Limite de cette réponse :** elle couvre seulement le dossier de travail et la session. Elle **ne couvre pas ce que le modèle a pu voir pendant son entraînement**. Aucun fichier de ssr-i ne porte d'en-tête SPDX. Je n'ai trouvé dans le code aucun nom, commentaire ni identifiant venant de ces projets, mais cela ne prouve pas l'absence de dérivation.

## Comment l'archive a été traitée

- Seuls `src/`, `include/`, `tests/`, `docs/*.md`, `CMakeLists.txt` et `Makefile` ont été extraits, dans un dossier neuf hors du dépôt.
- Aucun `.exe`, `.obj`, `node_modules/` ni `.git/` n'a été extrait ni lancé.
- Tout a tourné en local. Aucune donnée réelle n'a été utilisée.

## 1. Preuves rejouées

| Contrôle | Résultat |
|---|---|
| gcc-14, `-std=c23 -Wall -Wextra -Wpedantic -Werror -pedantic-errors -O2` | 0 avertissement |
| Même chose, plus `-D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE -pie -Wconversion -Wshadow -Wdouble-promotion -Wnull-dereference` | 0 avertissement |
| clang-18, mêmes options de base | 0 avertissement |
| Essais (`tests/essai.c`), gcc-14 et clang-18 | « Tous les essais passent. » |
| ASan + UBSan, avec gcc-14 puis avec clang-18, fuites comprises | 0 diagnostic |
| valgrind `--leak-check=full --errors-for-leak-kinds=all` | 0 erreur, 0 octet perdu |

**Ce qui ne s'est pas rejoué :**

- la construction par CMake et par `make test` du projet : j'ai compilé directement les mêmes fichiers avec les mêmes options ;
- la branche MSVC (Windows) ;
- le Storybook (JavaScript), qui n'a pas été extrait.

## 2. Relecture et fuzz

### Cibles de fuzz (libFuzzer + ASan + UBSan, 60 s chacune, avec graines)

Les graines couvrent : fichier correct, CRLF, ligne coupée, en-tête MZ, shebang, octet nul, nom de signal trop long, mot inconnu, 16 puis 17 bases, base en double, fichier de 3 Mo.

- **`fz_ssrt`** : lecteur SSRT/1, puis aller-retour lire → écrire → relire, puis krigeage. Elle **a trouvé un défaut** en moins de 60 s : un fichier accepté n'est plus relisible une fois réécrit (défaut L1).
- **`fz_krig`** : krigeage ionosphérique, avec des bases proches, des doublons et des sigmas nuls. 8,3 millions d'essais sans défaut. La moyenne et le sigma restent finis, et le sigma ne dépasse pas celui du champ.

ssr-i n'a pas d'autre lecteur d'octets venus du réseau ou d'un fichier. Le flux SSR n'est qu'une structure C en mémoire : il n'existe ni décodeur RTCM ni décodeur réseau.

Les cibles, les graines et les programmes de reproduction sont recopiés, en texte seulement (non compilés), dans l'annexe `docs/evaluations/ssr-i-annexe.md`.

### Défauts du lecteur SSRT/1, tous confirmés par un essai

Ce que le lecteur fait bien :

- il refuse l'octet nul, les octets hors ASCII, l'en-tête MZ, le shebang, les lignes de plus de 255 caractères, les noms trop longs et les mots inconnus ;
- il refuse une 17ᵉ base ;
- il accepte la ligne finale sans saut de ligne.

| N° | Défaut | Effet |
|---|---|---|
| L1 | Aucune borne sur les valeurs (un résidu de 10⁵³ m passe ; la menace -7 / 10³⁰⁰ passe) | Le fichier réécrit ne se relit plus (trouvé par le fuzz) |
| L2 | Les mots en trop en fin de ligne sont ignorés en silence | `base 1 2 3 0.01 0.004 999 n'importe quoi` est accepté. Une colonne décalée passe sans erreur |
| L3 | Doublons acceptés : `datum` deux fois (le dernier gagne), deux bases au même endroit | Une erreur de fusion de fichiers passe sans bruit |
| L4 | Sigma négatif et noyau négatif acceptés à la lecture | Refusés plus tard par le bureau et le krigeage, mais pas par `ssr_bureau_armer_reseau` pour le sigma d'une base |
| L5 | `strtod` dépend de la langue du système | Si un programme appelle `setlocale` en français, « 0.15 » ne se lit plus |
| L6 | Aucune taille maximale de fichier | La lecture reste linéaire, mais rien ne borne la taille du fichier |

### Défauts du calcul, confirmés par un programme d'essai, rejoués deux fois

| N° | Gravité | Où | Défaut | Constaté |
|---|---|---|---|---|
| C1 | **grave** | `filtre.c:303-315` | Les entiers mémorisés restent valables quand la référence change parce que le satellite de référence a perdu son biais | Faux entiers 17/33/46 au lieu de 13/26/39 ; erreur de position de **0,805 m** pour un sigma annoncé de **4 mm** |
| C2 | **grave** | `iono.c:65`, `filtre.c:111` | Un indice de menace NaN vaut « pas de menace » | Satellite **FIXE** au lieu de MENACE. Avec un indice infini : fixation autorisée et sigma NaN |
| C3 | **grave** | `utilisateur.c` (~609), `iono.c` | Aucun contrôle de finitude sur la phase, l'horloge, les biais, la troposphère ni le vTEC | Statut OK, position **NaN**, sigma horizontal fini (1 à 10 cm), classe de service annoncée |
| C4 | **grave** | `filtre.c:328-335`, 79, 205 | La position NaN est mémorisée. Une phase NaN masque aussi les sauts de cycle | Le filtre reste **bloqué en erreur** à toutes les époques suivantes, même avec des mesures saines |
| C5 | moyen | `utilisateur.c` (contraintes voie large) | Un satellite menacé reçoit quand même des contraintes entières de voie large (poids 10⁶) | 8 voies larges avec ou sans menace |
| C6 | moyen | `reseau.c:273` | `nb_biais` n'est pas comparé au maximum (160) | UBSan : lecture hors du tableau |
| C7 | moyen | `cascade.c:79-80` | Quand aucune paire n'est utile, le calcul prend `phases[0]` et `phases[1]`, même inutilisables | Voie extra-large « FIXÉE » sur deux signaux déclarés inutilisables. Seulement par l'appel direct |
| C8 | faible | `lien.c:7-9` | Un relief NaN est traité comme un terrain plat | Lien RTK et absolu possible au lieu d'un refus |
| C9 | faible | `geodesie.c` | Un vent de phase NaN ou un astre à l'infini donnent un résultat NaN avec statut OK | — |

Points vérifiés sans défaut trouvé :

- pivots de Cholesky nuls ou non finis refusés ;
- bornes `nb ≤ MAX` dans l'utilisateur, la qualité, les sauts et le krigeage ;
- signaux hors plage refusés ;
- porte entière robuste à NaN.

Il y a un point commun : **une valeur non finie dans le flux n'est presque jamais refusée à l'entrée**, et elle peut produire une solution fausse, présentée comme bonne (C2, C3). Pour un flux diffusé à tout un réseau, c'est le défaut le plus important : une seule valeur corrompue touche tous les rovers.

## 3. Confrontation au critère de la note

### Critère et protocole, écrits avant toute mesure

Le critère est celui de la note, sans changement (l. 368-382) :

- au moins **70 %** d'époques fixées dans chaque tranche 50-75, 75-100 et > 100 km, sur les passages par temps calme ;
- **zéro** époque faussement fixée (plus de 5 cm en plan ou 10 cm en hauteur) dans chaque passage, fort gradient et ionosphère agitée compris ;
- le témoin est le code seul ;
- la vérité est la position du simulateur du banc (`ge_simnet`), écrit indépendamment de ssr-i ;
- les passages durent 1 h, avec un départ à froid toutes les 10 min et 12 graines par tranche et par atmosphère. Les graines 1 à 3 sont réservées au réglage.

Il n'y a qu'un seul passage d'épreuve, et aucun réglage sur l'épreuve.

### Résultat : mesure non faite, le banc ne le permet pas

Raisons exactes :

1. **Le banc produit des observations de stations, pas un flux SSR.**
   - `c_port/vbs-plus/banc` (`vp_scene_creer`) fournit des `ge_epoch_obs` par récepteur.
   - La sortie de `c_port/ppp-rtk` (`pr_etat`) mêle horloge, orbite et entiers dans un seul terme par satellite. Elle n'a **pas de correction d'orbite séparée**, et son ionosphère n'est connue qu'à un décalage près par station et par constellation.
   - ssr-i attend, par satellite, une orbite absolue (position, vitesse et trois composantes avec sigma), une horloge, des biais et une ionosphère par base avec son sigma.
2. **ssr-i n'est pas un rover complet.**
   - Le solveur reçoit **seulement la phase**, sans le code (`SsrObservation` n'a pas de champ code).
   - Il attend de l'appelant l'élévation, l'azimut et le sigma de chaque mesure.
   - Il ne lit pas d'éphémérides radiodiffusées.
   - Le **témoin « code seul » ne peut donc pas tourner dans ssr-i** : il devrait venir du banc, par exemple de `ge_baseline` en code seul.
3. **La tranche > 100 km n'existe pas au banc** : les rovers sont au plus à 53 km du centre (note, l. 406-410). Elle serait « non mesurée », donc en échec, pour ssr-i comme pour la forme A.
4. Le banc n'a **ni scintillation, ni saut de cycle côté rover**. Le filtre de ssr-i ne serait donc pas éprouvé sur ces points, alors que C4 montre qu'ils sont fragiles.

### Plus petit ajout proposé (non fait)

Un programme nouveau, par exemple `c_port/ssr-i-banc/banc_externe.c`, qui ne modifie aucun fichier du banc :

1. Lier `vp_scene.c` et `vp_mesures.c`, comme le fait déjà le Makefile de `c_port/ppp-rtk`.
2. Faire sortir de la scène les **vraies** corrections SSR d'orbite et d'horloge du simulateur (`ge_sim_truth_ssr_messages` existe, mais `ge_network_run` ne l'expose pas). Cela demande soit une petite fonction d'accès dans le simulateur, à décider, soit de reconstituer le flux à partir des stations par un producteur à écrire, qui serait alors lui-même à évaluer.
3. Par époque :
   - construire le `SsrFlux` à partir des 7 bases ;
   - calculer l'élévation et l'azimut à partir des éphémérides ;
   - passer la phase du rover à `ssr_filtre_epoque` ;
   - noter le résultat avec `vp_noter_solution` et `vp_noter_depart` ;
   - repartir à froid toutes les 600 s.
4. Ajouter une voie témoin en code seul.

**Attention.** Avec les vraies corrections du simulateur, l'essai mesure le rover de ssr-i **dans un monde où le producteur est parfait**. Il ne mesure pas la forme B de bout en bout. Une comparaison juste avec la forme A demande les deux producteurs.

## 4. Ce qui est prouvé, ce qui ne l'est pas

**Prouvé :**

- le code compile sans avertissement avec gcc-14 et clang-18 ;
- ses propres essais passent, sans fuite ni comportement indéfini détecté ;
- le krigeage résiste au fuzz pendant 60 s.

**Non prouvé :**

- **aucune précision sur le ciel** : les scènes des essais sont fabriquées avec les fonctions du solveur, comme le dit honnêtement `docs/evaluation.md` de ssr-i ;
- aucun taux de fixation ni de faux fixe mesuré sur une vérité indépendante ;
- la provenance du code.

**Défauts trouvés :** 4 graves (C1 à C4), dont deux donnent une **position fausse annoncée comme précise** ; 3 moyens ; 2 faibles ; 6 dans le lecteur SSRT/1.

## 5. Avis

**À ce jour, la forme A (station d'état) reste le bon choix.** ssr-i est un travail sérieux et bien organisé, et c'est une bonne base d'**étude** pour la forme B. Mais il ne la remplace pas aujourd'hui :

- **il ne marche pas avec les récepteurs du réseau** : un UM980 lit des observations RTCM, pas un flux SSRT/1 avec un solveur à embarquer. La forme B suppose un rover qui fait tourner ssr-i (un Pi par exemple) ;
- ce n'est pas encore un rover complet : pas de code, pas d'éphémérides, élévations fournies par l'appelant ;
- quatre défauts graves touchent justement la sûreté (zéro faux fixe) ;
- rien n'est mesuré sur une vérité indépendante.

Proposition, si le propriétaire veut garder la forme B en réserve :

1. réponse écrite sur la provenance ;
2. corriger C1 à C4 et L1 à L3, avec un essai rouge avant et vert après pour chacun ;
3. décider de l'ajout au banc décrit au § 3 ;
4. mesurer une seule fois, selon le protocole ci-dessus.

Rien de tout cela n'est commencé.

## 6. Décisions du propriétaire (07/12/2026)

1. **Forme A conservée.**
2. **Forme B mise en attente**, à rouvrir quand l'auteur de ssr-i aura corrigé les quatre défauts graves (C1 à C4).
3. **Pas d'ajout au banc maintenant** : le § 3 reste une proposition.
4. Rien n'est importé dans le dépôt en dehors de cette note et de son annexe de texte.
