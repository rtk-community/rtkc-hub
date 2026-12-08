# PPP-RTK pour les rovers éloignés de tout réseau : note de conception (étape C)

Note du 7/12/2026, **à relire**. Aucun code. Réponses du propriétaire du 7/12 aux § 15 et 16 ;
corrections de la relecture indépendante (commit `52f5f2a0`) et précision de la règle « jamais de
silence » au § 17 ; seconde relecture (`6617b709`) au § 19 ; dernières réponses du propriétaire au
§ 20. Critère de l'étape 3 confirmé (§ 13). Prochaine étape : accord écrit du propriétaire sur
cette note, puis étape 4 (protection contre l'atmosphère troublée), avant toute épreuve.

Lu pour l'écrire : `c_port/ppp-rtk/src/pr_etat.c`, `pr_modele.c`, `pr_message.c`,
`docs/ppp-rtk/resultats.md`, les définitions des mesures de `docs/vbs-plus/resultats.md`, le banc
VBS+ (`vp_voies.c`, option `--ppp-rtk`), `crates/gnss-engine/src/atmo.rs`,
`crates/hub/migrations/0006_atmo.sql`, `crates/hub/src/ssr.rs`, `docs/ginan-ppp-ssr-regional.md`,
la description et la liste de fichiers de la PR #167 ; dans le caster C (`rtk-community/caster`,
notre code) : `src/ntrip/near.c`, `src/near/near.h`, les réglages `vbs.vbs_min_km` /
`vbs_max_km`, `docs/contrats/ntrip.md` § 7.1. Le principe du choix de la source par distance est
repris de la mission (la note elle-même n'est pas dans le dépôt).

Étiquettes : **mesuré** (sorti du banc, toujours simulé ici), **déduit**, **supposé**,
**inconnu**. Aucune donnée réelle, aucun contact extérieur.

**Vocabulaire des chiffres** (définitions de `docs/vbs-plus/resultats.md`) : *époques fixées* =
part des époques où le rover se dit fixé ; *fausse fixation* = **une époque** fixée à plus de 5 cm
en plan ou 10 cm en hauteur de la vérité. Les nombres de fausses fixations de cette note sont donc
des **époques**, pas des incidents.

## 1. Le problème

Un rover à plus de 50 km de toute base n'a rien qui lui convienne :

- NEAR (base la plus proche) : trop loin pour fixer sûrement (banc : 2 à 9 % d'époques fixées,
  avec des fausses fixations, **mesuré**, `resultats.md` § 7) ;
- VBS+ : le code seul au-delà de 50 km (0 % fixé, **mesuré**).

Le propriétaire veut un choix de la source selon la distance du rover (GGA) : base proche, puis
VBS+, puis PPP-RTK, puis « aucune source fiable », décidé dans le caster seul, réglable dans le
back-office, éteint par défaut. Cette note ne traite que la **zone PPP-RTK** et son branchement
à cet aiguillage ; l'aiguillage lui-même est une autre étape (le VBS+ est validé sur le réel avant).

## 2. Les briques qui existent

| Brique | Où | En service |
|---|---|---|
| Base la plus proche selon GGA, avec marge (NEAR) | caster C `src/near`, caster actuel, hub | oui (actuel, hub) |
| Aiguillage base proche / VBS selon `vbs_min_km`, `vbs_max_km` | caster C | non (éteint, essayé avec un faux caster) |
| Atmosphère régionale (STEC, ZWD) tirée du PPP des bases | `atmo.rs`, table `base_atmo` (0006) | oui, partiel, éteint par défaut |
| Combinaison d'orbites et d'horloges SSR de fournisseurs | `ssr.rs`, `gnss-ssr` (Rust) | sert le PPP des bases, aucun rover |
| Modèle régional d'atmosphère en C | `pr_modele.c` (5 essais) | banc |
| État du réseau et **station virtuelle d'état** | `pr_etat.c` (essais de bout en bout) | banc |
| Messages du flux d'état régional (forme B, non retenue) | `pr_message.c` | banc |
| Régime « station d'état » du VBS+ (`--ppp-rtk secours|partout|loin`) | `vp_voies.c` | banc, livré éteint |
| Publication d'un flux sur son propre point de montage, hors NEAR | caster C | possible |

## 3. Ce qui manque pour servir un rover (forme A)

1. **Une garde contre l'atmosphère troublée.** C'est le premier sujet de sécurité. Au banc, dans
   un trou, la station d'état fait passer les fausses fixations de 0 à **424 époques** par fort
   gradient et de 7 à **639 époques** par ionosphère agitée (**mesuré**, `resultats.md` § 6.3,
   36 passages, mode « secours »). L'incertitude annoncée par le réseau ne voit pas ce défaut (au
   centre d'un anneau de bases, une courbure de l'ionosphère ne se lit pas sur les bases :
   explication **supposée**). Meilleure garde essayée (incertitude médiane ≤ 8 mm) : encore
   2 passages moins bons sur 36 : **échec** (décision du propriétaire, § 15).
2. **Le producteur d'état** : un programme à part, en C (§ 9). `pr_etat` ne tourne aujourd'hui
   qu'au banc, sur des bases simulées mises au niveau commun des ambiguïtés par le VBS+
   (`vp_niveau`) ; ce niveau commun doit exister dans le producteur.
3. **Le point de montage `LOIN`** et une **liste de points de montage « PPP-RTK »** que NEAR et le
   VBS écartent toujours (aujourd'hui, NEAR n'écarte que si « SSR » est écrit dans le format : une
   faute de frappe suffit). Deux petites PR du caster arrivent sur l'exclusion : je ne les refais
   pas. Le **contrôle de distance à la demande directe** de `LOIN` (§ 11) reste à faire.
4. **Le repli en code seul** (§ 10) et l'**indisponibilité explicite** (§ 12) dans le producteur
   et le caster.
5. **Tout passage réel**, et le comportement des vrais récepteurs au passage phase → code seul →
   phase (**inconnu**, § 10).

Ne sont **pas** des prérequis de la forme A, donc hors de cette liste : le numéro de message privé
(4090, forme B seulement) et un rover qui lit le flux d'état régional (forme B seulement).

## 4. Risque de double correction d'horloge (à vérifier en premier)

**Ce que fait `pr_etat` aujourd'hui** (lu dans `pr_etat.c`, `mesurer_base`) : pour chaque base, il
**mesure** l'écart d'horloge (médiane, sur les satellites, des codes moins la distance calculée),
puis calcule le modèle à l'instant vrai `t - écart`. La station virtuelle est fabriquée à
l'instant vrai du pivot (`etat->t - horloge_pivot_s`). Il ne suppose donc pas l'écart : il le
relit dans les mesures.

**Ce que change #167** (description de la PR, code non relu ici) : la veille rend des mesures
« propres » entièrement ramenées à l'instant nominal (géométrie **et** terme d'horloge commun),
au-delà de 1 µs. Au banc, `pr_etat` reçoit justement ces mesures propres (`vp_veille_propre`).

**Mon avis (déduit, non mesuré)** :

- Si les mesures sont **entièrement** ramenées, `pr_etat` relira un écart proche de zéro et
  calculera à l'instant nominal : **pas de double correction**, la seconde devient nulle d'elle-même.
- Le risque réel est le cas **intermédiaire** : géométrie ramenée mais terme d'horloge laissé dans
  le code (c'est ce que lit la veille en interne, d'après #167). `pr_etat` relirait alors 60 à
  120 µs et déplacerait une seconde fois la géométrie : jusqu'à **8 cm par satellite**, l'ordre de
  grandeur déjà trouvé au banc.
- Cas plus discret : **un seul satellite** resté partiellement corrigé alors que les autres sont
  ramenés. La médiane reste sous 1 µs, la garde ci-dessous ne le voit pas, et ce satellite porte
  seul l'erreur.
- Sous 1 µs, #167 ne ramène rien et `pr_etat` corrige seul ; cohérent.

**Garde décidée** (§ 16) : si l'écart relu dépasse 1 µs sur des mesures annoncées ramenées,
`pr_etat` refuse l'époque et l'écrit au journal. **Codée avec son essai seulement après la fusion
de #94 et #167.**

**Essai prévu** (rouge puis vert, `c_port/ppp-rtk/tests`, après #94 et #167), scène où le pivot a
100 µs d'écart :

1. station d'état fabriquée depuis des mesures brutes et depuis des mesures ramenées : mêmes
   phases au millimètre près ;
2. mesures à géométrie seule ramenée passées sans le dire : l'époque est refusée (garde) ;
3. **un seul satellite** laissé à moitié corrigé (géométrie ramenée, pas son terme d'horloge), les
   autres entièrement ramenés : l'essai relève l'écart de ce satellite à la vérité et doit
   **échouer** tant que rien ne le détecte. Ce qui le détectera (écart de ce satellite au reste
   de l'accord, déjà testé par le rejet à 4 écarts-types et 2 cm de `pr_etat` ?) est à établir
   par l'essai lui-même, pas supposé.

## 5. Format du flux et rovers

**Décidé (§ 15) : forme A seulement.** Les formes B et C restent ici pour mémoire.

| | A. Station d'état (observations) — retenue | B. Flux d'état régional (SSR) | C. SSR global seul (PPP-AR) |
|---|---|---|---|
| Envoyé | observations RTCM 3 MSM à la position du rover, comme une base | horloge, biais de code et de phase par satellite, atmosphère régionale | orbites, horloges, biais, VTEC global |
| Messages | 1005/1006 + MSM (normalisés) | IGS SSR 4076 + privé (4090 provisoire) | RTCM SSR 1057–1068 / 1265–1267 ou IGS SSR 4076 |
| Lu par | **compatibilité prévue avec les rovers RTK** (messages normalisés), **à confirmer par modèle et micrologiciel** | aucun récepteur du commerce connu de nous (**à vérifier**) ; notre moteur, rover à écrire | RTKLIB-explorer, notre moteur ; récepteurs : à vérifier |
| GGA | obligatoire (une station par rover) | inutile | inutile |
| Débit | 374 à 600 o/s **par rover** (**mesuré**) | 1 010 à 1 138 o/s **pour la région** (**mesuré**) | quelques centaines d'o/s (**supposé**) |
| 1re fixation, départ à froid | **16 à 20 s** (**mesuré**, médiane, rover RTK du banc servi par la station d'état, `resultats.md` § 7) | **jamais mesurée** (aucun rover ne lit ce flux) | 10 à 30 min, ordre connu du PPP-AR (**supposé**) |

Le temps de fixation de la forme A n'a **pas** été mesuré sous le protocole de `AGENTS.md` § 4 ter
ni par tranche de distance : l'étape 3 le refait (§ 13).

Rovers courants (de mémoire, **à vérifier** sur les documentations des constructeurs ; aucune
recherche extérieure faite) : l'UM980 fait du RTK sur observations RTCM et n'accepte pas
d'atmosphère régionale en espace d'état ; pour le F9P, l'affirmation « PPP-RTK seulement en
SPARTN » est **à vérifier** ; le mosaic : lecture de SSR RTCM à vérifier.

**SPARTN** : format d'un service commercial ; l'écrire nous-mêmes poserait une question de licence
à vérifier, et ce n'est pas du RTCM : il faudrait le mode « flux brut » du caster, pas encore fait
(`ntrip.md` § 7.1 : jusqu'à 1 s de retard, ou bloqué). La forme A est en trames RTCM : elle n'est
**pas** touchée par cette limite (**déduit**).

**Changement de source en cours de connexion : interdit** (§ 16). Au banc, la station d'état garde
la position annoncée et les phases au niveau commun, et le rover du banc passe de l'une à l'autre
sans repartir (**mesuré**, `resultats.md` § 5) ; un vrai récepteur : **inconnu**, essai sur l'UM980
plus tard, avec l'accord écrit du propriétaire.

## 6. Orbites et horloges : deux modes (décision du propriétaire)

**Radiodiffusées d'abord** (§ 15). Le mode précis viendra plus tard, après accord écrit sur la
liste des hôtes et des flux.

| | Radiodiffusées (seul mode prévu au départ) | Précises temps réel (plus tard) |
|---|---|---|
| Source | éphémérides reçues par les bases ; rien à télécharger | flux SSR publics, **après accord écrit** du propriétaire |
| Erreur d'orbite | dans le terme d'horloge de chaque satellite ; ce qui reste au rover grandit avec la distance au réseau | corrigée à part |
| Effet au rover (ordre de grandeur, **déduit**) | erreur d'orbite × distance / 20 000 km : 1 m d'erreur → 5 mm à 100 km, 1 cm à 200 km | négligeable à ces distances |
| Coût | aucun de plus | un ou deux flux de quelques centaines d'o/s, un client NTRIP, la combinaison (en C : à écrire) |
| Panne | éphémérides absentes ou périmées pour un satellite | flux muet, vieux, ou en désaccord avec les radiodiffusées |
| Réponse | satellite retiré ; moins de 7 satellites → § 12 | radiodiffusées, en marquant la discontinuité (§ 12), journal et alerte |

**Hôtes candidats** pour plus tard (rien n'a été lu, noms **à vérifier**) : le caster de produits de
l'IGS (BKG), le caster du CNES, Galileo HAS (inscription demandée). **crtk.net** : seulement s'il
porte un flux SSR, en lecture seule, 8 flux au plus, jamais STN*. Proposition : un seul
fournisseur, un ou deux flux.

## 7. D'où vient l'atmosphère

La conception retient l'atmosphère **calculée par RTK Community** sur son réseau (`pr_modele` en C,
`atmo.rs` en Rust). Aucun produit public d'atmosphère n'a été étudié pour cette note. C'est
l'atmosphère qui décide au-delà de 50 km, et c'est elle qui échoue par fort gradient (§ 3).

## 8. Précision et coût : ce qui est mesuré, et rien de plus

Deux mesures différentes, à ne pas mélanger (toutes **simulées**, temps calme) :

| Mesure | Quoi | Résultat |
|---|---|---|
| Essai de bout en bout `t_etat` (`resultats.md` § 3) | **un passage**, rover dans un trou à 53 km de toute base, parti à froid, 600 époques | **407 époques fixées sur 600 (67,8 %)**, 0 fausse fixation ; pire erreur **2,1 cm en plan, 2,2 cm en hauteur** |
| Campagne, trous par temps calme (`resultats.md` § 6.3) | 9 passages, mode « secours », rovers repartant à froid toutes les 10 min | **84,7 %** d'époques fixées, 0 fausse fixation ; par tranche : **50–75 km 83,9 %**, **75–100 km 85,0 %** |

Par fort gradient et par ionosphère agitée : non tenu (§ 3). **Aucun chiffre n'est proposé pour le
réel** tant que rien n'y est mesuré. Le mode d'orbite ne change la précision qu'au-delà d'environ
100 km (§ 6, **déduit**) ; à mesurer.

Coût en calcul (**supposé**, jamais mesuré en temps processeur) : l'état se calcule une fois par
époque pour toute la région, quel que soit le nombre de rovers ; une station d'état par rover
coûte l'ordre d'une station virtuelle du VBS+. L'étape 3 le relève.

## 9. Branchement au caster (décidé le 7/12)

- **Un seul endroit décide : le caster C** (`rtk-community/caster`). Le hub fournit les réglages
  et l'état.
- **Forme A seulement** : station d'état en observations RTCM 3 (1005/1006 + MSM).
- **Producteur d'état : un programme à part, en C**, qui lit les bases, calcule l'état, fabrique la
  station d'état à la position de chaque rover, et la publie au caster comme une source locale
  (127.0.0.1). Le caster choisit, sert, contrôle.
- **Point de montage `LOIN`**, nom réglable. **Le nom servi et l'exclusion de NEAR et du VBS
  viennent d'un même réglage** : renommer `LOIN` change les deux ensemble, sans fenêtre où le
  nouveau nom serait servi sans être exclu (essai : renommer, puis vérifier que NEAR et le VBS
  écartent le nouveau nom et plus l'ancien).
- **Jamais dans NEAR par défaut.**
- **Orbites radiodiffusées d'abord.**

### Réglages du back-office

Onglet « Rovers éloignés (PPP-RTK) », avec une aide par réglage.

**« Éteint par défaut » ne veut pas dire « l'exploitant peut l'allumer maintenant »** : tant
qu'aucune garde contre l'atmosphère troublée n'a passé la règle des fausses fixations, le service
reste **indisponible** ; l'interrupteur est affiché grisé, avec cette raison, et ne peut pas être
activé.

| Réglage | Valeur de départ | Recommandé | Raison |
|---|---|---|---|
| PPP-RTK (interrupteur) | éteint, **grisé** | éteint | aucune garde ne passe la règle (§ 3) ; rien de mesuré sur le réel |
| Nom du point de montage | `LOIN` | `LOIN` | décision du propriétaire |
| Frontière de la zone | 50 km | à déterminer au banc puis sur le réel | 50 km : limite du plan des bases du VBS+ au banc ; ce n'est pas une mesure du PPP-RTK |
| Marge (hystérésis) | à déterminer au banc | à déterminer au banc | aucune mesure |
| Durée minimale d'invalidité avant fin de session | à déterminer au banc | à déterminer au banc | aucune mesure |
| Âge maximal des données | 10 s | 10 s | décision du propriétaire ; à vérifier au banc |
| Délai sans GGA valable | à déterminer au banc | à déterminer au banc | aucune mesure |
| Satellites minimum (phase) | 7 | 7 | réglage du banc (`resultats.md` § 5), pas une preuve |
| Incertitude ionosphérique maximale par satellite | 4,9 cm | 4,9 cm | réglage du modèle (`resultats.md` § 2), insuffisant par fort gradient |
| Orbites | radiodiffusées | radiodiffusées | décision du propriétaire ; rien à télécharger |

## 10. Repli en code seul : qui le produit, avec quelles données

**Règle du propriétaire (§ 17)** : tant qu'un flux valide existe, on le sert ; on ne sert jamais un
flux jugé non fiable ; quand aucune observation fraîche et cohérente ne peut être fabriquée, le
point de montage devient explicitement indisponible.

**Qui produit le code seul** : le **producteur d'état** lui-même, et lui seul. Quand la phase n'est
plus fiable (garde atmosphère, moins de 7 satellites sûrs en phase, discontinuité), il peut
fabriquer la station d'état **sans phase** (MSM avec phases marquées absentes).

**Règle unique de repli** (le § 12 y renvoie, sans autre règle) : un code seul n'est servi pour une
époque que si **toutes** ces conditions sont remplies **pour cette époque** :

1. codes d'**au moins une base utilisable** (vivante, non écartée), âge ≤ 10 s ;
2. **éphémérides radiodiffusées valables** pour chaque satellite servi ; un satellite sans
   éphéméride valable n'est pas servi ; s'il reste moins de 4 satellites, rien n'est servi ;
3. **termes de code de l'état de cette époque**, âge ≤ 10 s ;
4. **pivot valide** : l'état a été construit avec le pivot en place ; aucun terme issu d'un état
   invalidé n'est jamais réutilisé.

Si une seule condition manque : **indisponibilité explicite** (§ 12). La phase demande, en plus,
les conditions de la phase (garde atmosphère, 7 satellites sûrs, incertitude, garde d'horloge).

**Âge** : mesuré depuis **l'époque des données** (heure GPS des codes de base et de l'état qui ont
servi), comparée à l'heure courante ; jamais depuis l'heure de réception. C'est le **producteur**
qui le vérifie, parce que lui seul sait quelles données ont servi. **La date d'un MSM récent ne
prouve pas la fraîcheur des données qui ont servi à le fabriquer** : le contrôle du caster sur
l'époque des MSM et sur le silence de la source est une seconde barrière, pas une preuve.

| Exemple | Réponse |
|---|---|
| Codes d'une base frais, état frais, éphémérides valables, pivot valide, phase refusée par la garde | code seul |
| Codes d'une base frais, mais **termes de code du producteur vieux de 15 s** | **indisponibilité explicite** |
| **Éphémérides absentes** (aucun satellite servable) | **indisponibilité explicite** |
| **Pivot disparu**, seuls termes disponibles issus de l'état invalidé | **indisponibilité explicite** |
| Toutes les bases muettes depuis plus de 10 s | **indisponibilité explicite** |

**Si le producteur s'arrête** (programme mort, source locale muette) : **personne** ne peut plus
fabriquer d'observations pour la position du rover. Le caster ne fabrique rien lui-même :
**indisponibilité explicite** (§ 12), pas de code seul.

**Comportement du récepteur : inconnu tant qu'il n'est pas mesuré.** Un rover qui passe de
phase à code seul puis revient à la phase peut garder des entiers faux : au banc, dans le pire
passage du mode « secours », **52 époques faussement fixées après le retour du triangle**
(`resultats.md` § 6.2). Rien ne dit qu'un UM980 fasse mieux ou moins bien.

**Essai d'acceptation prévu « phase → code seul → reprise »** (au banc d'abord, puis sur un
récepteur réel avec l'accord écrit du propriétaire) : scène simulée, rover servi par `LOIN` ; la
phase est retirée pendant une durée donnée puis rendue. L'essai relève, époque par époque :

1. les **observations émises** (avec ou sans phase, compteurs de discontinuité, âge des données) ;
2. le **statut annoncé par le rover** (fixé, flottant, différentiel, autonome) ;
3. son **erreur vraie** (vérité du simulateur).

Deux choses différentes sont comptées **à part** :

- **ce que le rover affiche** : les époques encore annoncées « fixées » **après la perte de la
  phase** (à partir de la première époque émise sans phase), quelle que soit leur erreur ;
- **l'erreur vraie mesurée** : les époques fixées à plus de 5 cm en plan ou 10 cm en hauteur de la
  vérité (fausses fixations), pendant le code seul ou après la reprise.

Critères, écrits ici avant toute mesure et repris dans le protocole :

- **zéro fausse fixation** (erreur vraie), à toute époque ;
- **persistance de l'affichage « fixé » après la perte de la phase : au plus 5 époques** (5 s à
  1 Hz). Au-delà, l'essai échoue, même si l'erreur vraie reste petite. Décision du propriétaire
  (recommandation retenue) : cette persistance n'est pas admissible au-delà d'un court délai ;
  **5 époques : valeur de départ (§ 20), à confirmer avant le gel**.
  Raison : bien plus court que l'âge maximal de 10 s, et assez long pour qu'un récepteur
  n'ait perdu qu'un ou deux messages de correction ; aucune mesure ne le fonde encore.

## 11. Zone, rover proche et demande directe de `LOIN`

**Principe du propriétaire** (repris tel quel) : un seul endroit décide (le caster) ; distance *d*
à la base vivante la plus proche ; zones base proche, VBS+, PPP-RTK, aucune source fiable ;
frontières réglables avec marge et durée minimale ; ligne de journal à chaque changement ; tout
éteint par défaut ; zone « aucune source fiable » : la meilleure source disponible **valide**, avec
alerte ; seuils mesurés, pas devinés.

**Distance** : *d* se calcule sur les bases **vivantes et non écartées** (une base écartée ne sert
personne et ne rend pas un rover « proche »). Ce doit être le même ensemble pour NEAR, le VBS+ et
`LOIN`, sinon un rover refusé par `LOIN` pourrait être renvoyé vers une base écartée : **à vérifier
dans le caster** au moment du code.

**À la connexion** (première GGA valable) :

| Cas | Résultat attendu |
|---|---|
| *d* ≥ frontière (50 km) | `LOIN` sert la station d'état ; **à 50 km exactement, `LOIN` est servi** (borne incluse) |
| *d* < frontière, même dans la bande de marge | **pas de station d'état.** La marge ne sert qu'à garder une session déjà établie ; à la première connexion il n'y a pas de zone précédente, la frontière stricte s'applique. Le rover reçoit dès le début la source de sa zone (base proche par NEAR, ou VBS+), comme s'il avait demandé NEAR ; si cette source est éteinte ou indisponible : refus explicite, journal |
| Position inutilisable (pas de GGA, qualité 0, invraisemblable) | rien n'est servi ; après le délai sans GGA valable, fin de session propre, journal, alerte |

Ce contrôle s'applique à **la demande directe** de `LOIN`, pas seulement par l'exclusion de NEAR et
du VBS.

**Pendant la connexion** : **aucun changement de source** (§ 16). Mais la **validité** de la
source est réévaluée à chaque nouvelle GGA et à chaque changement d'état d'une base (arrivée,
départ, écartée) :

- *d* passe sous la frontière **moins la marge** : la source devient invalide ;
- *d* reste dans la bande de marge : la session continue (la marge évite les coupures au
  voisinage de 50 km) ; **la marge ne prolonge jamais un état périmé** : l'âge des données (§ 10)
  est contrôlé à part, sans marge ;
- source invalide **pendant plus que la durée minimale** : fin de session propre, ligne de journal
  (heure, source, distance arrondie, motif), alerte ; le rover est invité à se reconnecter (à NEAR
  ou au VBS+). Le caster ne bascule pas lui-même le flux.

**Journal** : heure, ancienne et nouvelle source (ou fin de session), distance, motif ; position
jamais écrite en clair (arrondie à 0,1°, règle RGPD).

## 12. Pannes : une réponse pour chaque cas

Trois réponses possibles, distinctes : **servir la phase**, **servir le code seul** (seulement
selon la règle unique du § 10), **indisponibilité explicite** (fin de session propre, journal, alerte, le rover se reconnecte
à NEAR ou au VBS+). On ne sert jamais un flux jugé non fiable.

| Cas | Comment on le voit | Réponse |
|---|---|---|
| Atmosphère troublée non vue par la garde | rien de sûr aujourd'hui | **service indisponible** (interrupteur grisé, § 9) |
| GGA absente à la connexion | aucune GGA valable | rien n'est servi ; après le délai : indisponibilité explicite |
| GGA absente en cours de session | plus de GGA depuis le délai | indisponibilité explicite (la station d'état serait fabriquée à une position périmée) |
| GGA périmée | heure de la GGA trop vieille par rapport à l'heure GPS | ignorée ; comme une GGA absente |
| GGA invraisemblable | qualité 0, latitude hors ±90°, saut impossible depuis la précédente, hors de la zone couverte par le réseau | ignorée ; comme une GGA absente ; journal |
| Base vivante mais écartée | état de la base | retirée de l'état et du calcul de *d* ; réévaluation de la validité (§ 11) |
| Trop peu de bases pour un satellite (< 5) ou incertitude > 4,9 cm | refus du satellite (`pr_modele`) | satellite retiré de la phase ; moins de 7 satellites sûrs : code seul **si toutes les conditions du § 10 sont remplies**, sinon indisponibilité explicite |
| **Pivot disparu** | le pivot ne parle plus, ou est écarté | **l'état construit avec l'ancien pivot est invalidé immédiatement** (aucune station fabriquée depuis lui) ; nouveau pivot à l'époque suivante, compteurs de discontinuité avancés ; entre les deux, aucun terme de l'état invalidé n'est utilisé : sans état valide, **indisponibilité explicite** (§ 10) |
| Changement de série de phase | compteur de discontinuité | compteur avancé dans les MSM ; effet sur le récepteur **inconnu** (§ 10) |
| Écart d'horloge relu sur des mesures annoncées ramenées (§ 4) | écart > 1 µs | époque refusée, journal (garde codée après #94 et #167) |
| Données trop vieilles | âge depuis l'époque des données > 10 s (codes des bases **ou** termes de l'état) | plus de phase ; code seul **seulement si toutes les conditions du § 10 sont remplies** ; une base fraîche ne suffit pas (exemple : termes de code vieux de 15 s → indisponibilité explicite) |
| Éphémérides absentes | plus aucun satellite servable | **indisponibilité explicite** (§ 10) |
| Producteur d'état arrêté | source locale muette | **indisponibilité explicite** (personne ne fabrique le code seul) |
| Produits précis perdus (plus tard) | âge, désaccord avec les radiodiffusées | retour aux radiodiffusées : le terme d'horloge de chaque satellite change, donc discontinuité marquée et phase coupée jusqu'à la reconvergence ; journal, alerte |
| **Toutes les sources refusées** | ni phase, ni code seul valide, ni source de repli | **indisponibilité explicite**, distincte du code seul valide |

## 13. Mesure avant de coder (étape 3, après l'accord écrit du propriétaire)

### Critère (confirmé par le propriétaire le 7/12, fixé avant toute mesure)

Le critère n'est plus à confirmer : il est **confirmé par le propriétaire**.

- **Époques fixées : au moins 70 % dans chaque tranche au-delà de 50 km** (50–75, 75–100,
  > 100 km), sur l'ensemble des passages par temps calme de la tranche. La tranche < 50 km est
  mesurée et rapportée, sans seuil (`LOIN` ne la sert jamais). *Correction de la version
  `f4d67595`, qui appliquait aussi le seuil à < 50 km.*
- **Un passage individuel sous 70 % ne fait pas échouer à lui seul une tranche** : les 70 % se
  comptent sur l'ensemble des passages de la tranche.
- **Les tranches ne se valident pas les unes les autres** : chaque tranche au-delà de 50 km doit
  atteindre 70 % pour elle-même ; une bonne tranche ne compense pas une mauvaise.
- **Zéro époque faussement fixée, vérifié dans chaque passage**, par toute atmosphère, fort
  gradient compris. Une seule époque fixée à plus de 5 cm en plan ou 10 cm en hauteur de la vérité
  fait échouer l'épreuve.
- **Témoin : le code seul** (DGNSS), pas le VBS+. « Le code seul ne fixe jamais » s'entend du
  **témoin DGNSS démarré sans phase** ; ce n'est **pas** vrai d'un rover qui vient de perdre la
  phase, qui peut rester annoncé « fixé » quelque temps : ce cas est mesuré à part par l'essai
  « phase → code seul → reprise » (§ 10), avec sa limite de persistance (5 époques proposées).

### Nombre de passages par tranche (écrit avant la mesure)

Un **passage** = une scène simulée d'une heure (réseau, atmosphère, graine), rovers repartant à
froid toutes les 10 minutes. Un passage compte pour une tranche si un de ses rovers y reste toute
l'heure.

| Tranche | Calme | Fort gradient | Ionosphère agitée | Total |
|---|---|---|---|---|
| < 50 km | 12 | 12 | 12 | 36 |
| 50–75 km | 12 | 12 | 12 | 36 |
| 75–100 km | 12 | 12 | 12 | 36 |
| > 100 km | 12 | 12 | 12 | 36 |
| **Total** | 48 | 48 | 48 | **144** |

- 12 passages = **12 graines d'épreuve jamais vues** (les graines 1 à 3 des campagnes précédentes
  sont exclues de l'épreuve : elles ont servi au réglage du VBS+ et de la station d'état).
- Avec zéro fausse fixation sur *n* époques fixées, la borne haute à 95 % du taux de fausse
  fixation est d'environ 3 / *n* (règle de trois) ; elle sera écrite par tranche avec le résultat.
- **12 passages sont un minimum** (accepté par le propriétaire). **Un succès sur 12 passages ne
  prouve pas l'absence de défaut** : un défaut qui touche 1 passage sur 4 a encore environ 3 % de
  chances de ne se montrer dans aucun des 12 (0,75¹² ≈ 0,03) ; à 95 % de confiance, zéro échec
  sur 12 n'exclut pas un défaut qui toucherait jusqu'à environ **1 passage sur 5** (22 %).
- **Tranche > 100 km** : le banc actuel place ses rovers à 53 km au plus de la base centrale
  (réseau de 95 km) et les trous jusqu'à 75–100 km ; une scène au-delà de 100 km est **peut-être à
  créer**. Ajouter une scène touche `vp_scene.c`, gelé jusqu'à la fusion de #94 et #167. Si elle
  n'existe pas au moment du protocole, la tranche est déclarée **non mesurée** (jamais extrapolée)
  et l'épreuve échoue pour elle.

### Déroulement (règle du propriétaire et `AGENTS.md` § 4 ter)

1. **Protocole dans un commit seul** : critère ci-dessus, limite de persistance de l'affichage
   « fixé » après la perte de la phase (5 époques, valeur de départ,
   à confirmer avant le gel, § 10), liste des scènes et des graines
   d'épreuve, version du code, commande exacte.
2. **Commit « gel : »** : seuils et graines figés ; plus aucune modification ensuite.
3. **Un seul passage d'épreuve** ; aucun réglage sur l'épreuve. Le résultat est publié tel quel,
   bon ou mauvais.

Mesures relevées en plus du critère : temps de première fixation (médiane des départs à froid),
précision en plan et en hauteur, fausses fixations en époques **et** par épisode avec intervalle de
confiance, l'essai « phase → code seul → reprise » (§ 10), le temps processeur.

**Référence : la vérité du simulateur (piste a).** Ginan ou PRIDE sur données publiques IGS (piste
b) plus tard, après accord. Aucun téléchargement de Ginan ni de PRIDE maintenant.

**Pas d'épreuve avec le code actuel** (décision du propriétaire, § 20). Avec le code actuel et la
meilleure garde connue, la station d'état fixe faux par fort gradient (424 époques en mode
« secours », 3 et 26 avec la garde « médiane 8 mm », **déduit** de `resultats.md` § 6.3) :
l'épreuve unique serait gaspillée. Ordre retenu :

1. **accord écrit du propriétaire sur cette note** ;
2. **étape 4** : développer et régler une **protection contre l'atmosphère troublée**, en C,
   éteinte par défaut, **sur les seules graines de réglage** (jamais sur les graines d'épreuve) ;
3. **protocole** dans un commit seul (dont la limite de persistance, confirmée avant) ;
4. **commit « gel : »** ;
5. **un seul passage d'épreuve**, résultat publié tel quel.

La vérification de la double correction d'horloge (§ 4) se fait après la fusion de #94 et #167.
Rien de l'étape 3 ni aucun code avant l'accord écrit du propriétaire.

## 14. Ce que cette note ne prouve pas

- Rien n'est mesuré sur le réel ; tous les chiffres sont simulés.
- Le comportement des vrais récepteurs (changement de phase à code seul, compteurs de
  discontinuité) est inconnu.
- Ce que lisent les récepteurs du commerce est écrit de mémoire.
- Le risque de double correction d'horloge est un avis, pas une mesure.
- Le coût en calcul n'est pas mesuré.

## 15. Réponses du propriétaire (7/12/2026)

Les numéros sont ceux de la première version de la note (11 questions).

| N° | Question | Réponse |
|---|---|---|
| 1 | Note « choix de la source par distance » | principe de la mission, repris aux § 9 à 12 |
| 2 | Forme du flux | **A (station d'état) seulement** pour l'instant, pas de B |
| 3 | Nom et dépôt | **`LOIN`**, nom réglable dans le back-office ; **caster C** (`rtk-community/caster`) |
| 4 | Où calculer l'état | **programme à part, en C**, qui publie l'état comme une source locale |
| 5 | Produits publics | oui, **plus tard** ; d'abord les radiodiffusées ; hôtes et flux listés avant tout accès |
| 6 | Rover trop proche | **renvoyé vers NEAR ou le VBS+** ; seuil réglable, **50 km** au départ |
| 7 | Repli | **code seul (DGNSS) avec alerte** ; âge maximal **10 s**, réglable (précisé au § 17) |
| 8 | Critère de l'étape 3 | **validé** : 70 % par tranche au-delà de 50 km (mesure aussi à < 50 km, sans seuil), zéro époque faussement fixée dans chaque passage, fort gradient compris, témoin code seul (§ 13) |
| 9 | Arbitre | **piste (a)** d'abord ; (b) plus tard sur données IGS, après accord |
| 10 | Téléchargement de Ginan ou PRIDE | **non**, pas maintenant |
| 11 | Garde contre l'atmosphère troublée | le PPP-RTK **reste éteint** tant qu'aucune garde ne passe la règle des fausses fixations (2 cas sur 36 : échec) |

## 16. Réponses du propriétaire aux deux questions suivantes (7/12/2026)

| N° | Question | Réponse |
|---|---|---|
| 1 | Changement de flux en cours de connexion | **interdit pour l'instant** : le rover change de source seulement à la reconnexion ; l'essai sur l'UM980 viendra plus tard, avec l'accord écrit du propriétaire |
| 2 | Garde d'horloge dans `pr_etat` (§ 4) | **oui, avec son essai**, mais seulement **après la fusion de #94 et #167** ; pas codée avant |

## 17. Relecture indépendante du 7/12 et précision de la règle « jamais de silence »

**Décision du propriétaire** : quand aucune observation fraîche et cohérente ne peut être
fabriquée, le point de montage devient **explicitement indisponible** (fin de session propre,
ligne de journal, alerte ; le rover se reconnecte à NEAR ou au VBS+). On ne sert jamais un flux
jugé non fiable. Tant qu'un flux valide existe, on le sert. Cette décision remplace l'ancienne
lecture « jamais de silence » et l'ancien point « à confirmer » sur le repli en cours de connexion.

| Point de la relecture | Où c'est traité |
|---|---|
| 1. Qui produit le code seul, âge depuis l'époque des données, essai « phase → code seul → reprise », récepteur inconnu | § 10 |
| 2. Tableau complet des pannes | § 12 |
| 3. Validité réévaluée pendant la connexion, fin de session si durablement invalide, marge sans état périmé | § 11 |
| 4. Demande directe de `LOIN`, renommage, cas à 50 km, dans la bande de marge, position inutilisable | § 9, § 11 |
| 5. Chiffres séparés, lecture des 70 %, témoin code seul, époques de fausse fixation, temps de fixation | en tête, § 3, § 5, § 8, § 13 |
| 6. Récepteurs : compatibilité prévue, à confirmer | § 5 |
| 7. « Éteint » ≠ activable ; raison de chaque recommandation ; 4090 et rover lecteur hors des manques | § 3, § 9 |
| 8. Essai de la garde d'horloge avec un seul satellite partiellement corrigé | § 4 |

## 18. Critère de l'étape 3 validé (7/12/2026)

Le propriétaire valide : 70 % d'époques fixées à chaque tranche au-delà de 50 km (tranches de mesure < 50, 50–75, 75–100, > 100 km ; < 50 km rapportée sans seuil, voir § 13) ;
zéro époque faussement fixée dans chaque passage, fort gradient compris ; témoin : le code seul.
Nombre de passages par tranche écrit avant la mesure (§ 13). Protocole dans un commit seul, puis un
commit « gel : », un seul passage d'épreuve. Pas d'étape 3 avant l'accord écrit du propriétaire.

## 19. Seconde relecture indépendante (sur `6617b709`)

| Point | Où c'est traité |
|---|---|
| 1. Affichage « fixé » et erreur vraie comptés à part ; persistance limitée à 5 époques (proposition, à valider) ; « le code seul ne fixe jamais » = témoin démarré sans phase | § 10, § 13 |
| 2. § 10 règle unique de repli ; exemples (termes vieux de 15 s, éphémérides absentes, pivot disparu) ; un MSM récent ne prouve pas la fraîcheur | § 10, § 12 |
| 3. Critère confirmé ; un passage sous 70 % ne fait pas échouer une tranche ; pas de compensation entre tranches ; zéro fausse fixation par passage | § 13 |
| 4. Atmosphère : seulement « la conception retient l'atmosphère calculée par RTK Community » | § 7 |

## 20. Réponses du propriétaire (7/12/2026, recommandations retenues)

| N° | Sujet | Réponse |
|---|---|---|
| 1 | Persistance de l'affichage « fixé » après perte de la phase | **5 époques**, valeur de départ, **à confirmer avant le gel** |
| 2 | Nombre de passages | **12 par tranche et par atmosphère, comme minimum** ; un succès sur 12 ne prouve pas l'absence de défaut (§ 13) |
| 3 | Épreuve avec le code actuel | **non**. D'abord l'étape 4 : protection contre l'atmosphère troublée, en C, éteinte par défaut, réglée sur les graines de réglage, après l'accord écrit du propriétaire sur la note ; puis protocole, gel, un seul passage d'épreuve |
| 4 | Tranche < 50 km | **sans seuil**, mesurée et rapportée seulement |
