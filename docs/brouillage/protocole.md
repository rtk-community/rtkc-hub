# Détection d'interférences et de leurres au niveau des mesures : protocole

Fichier commité **seul, avant toute mesure et avant la première ligne de code du détecteur**. Branche
`travail/brouillage` (empilée sur `travail/reel-2`), PR en brouillon, aucune fusion. Règles : réglage, puis
gel par un commit « gel : », puis **une seule** épreuve ; deux tâches de calcul au plus ; estimation en heures
donnée au propriétaire avant tout calcul de plus d'une heure ; aucun accès réseau hors RGP et BKG ; données
hors Git. **Toute modification de ce protocole après avoir vu un résultat de l'épreuve brûle l'épreuve.**

## 1. Ce que le VBS+ peut faire, et ce qu'il ne peut pas faire

Le VBS+ reçoit des **mesures déjà calculées** par les récepteurs (code, phase, Doppler, rapport signal/bruit).

- Il **ne peut pas atténuer** un brouillage : cela se traite avant la corrélation, dans le récepteur et son
  antenne. Rien dans cette mission ne rend un récepteur plus robuste.
- Il **peut détecter et protéger** : reconnaître qu'un flux de mesures est dégradé ou incohérent, écarter une
  base brouillée ou leurrée, refuser d'afficher une position fixée quand les mesures du rover sont dégradées,
  alerter, journaliser.

Il ne sera écrit nulle part que le VBS+ « résiste au brouillage », ni qu'il fait mieux qu'un récepteur à
atténuation intégrée. **Aucune émission radio** n'est faite ni demandée : tout est simulé sur des mesures
enregistrées.

## 2. Indicateurs (partie 1)

Tous se calculent à partir des observations seules (RINEX ou RTCM, mêmes structures), d'un récepteur à la fois
sauf le dernier. Chacun est choisi parce qu'il répond à une famille de scénarios, et sa limite est dite.

| | Indicateur | Ce qu'il lit | Pourquoi | Limite connue d'avance |
|---|---|---|---|---|
| **S** | Chute commune du rapport signal/bruit | pour chaque signal, sa valeur moins sa médiane des dix minutes précédentes ; l'indicateur est la **médiane de ces chutes sur tous les satellites** | un brouilleur baisse tous les satellites à la fois ; un satellite qui se couche n'en baisse qu'un | un brouilleur faible (quelques dB) ressemble à un arbre ou à la pluie ; le récepteur peut annoncer un rapport faux |
| **N** | Satellites perdus et sauts de cycle par époque | part des satellites suivis à l'époque précédente qui disparaissent ; part dont la phase saute (drapeau de verrouillage, ou saut de la combinaison sans géométrie et de la différence phase − Doppler) | pertes de poursuite et rafales de sauts | un masque réel (passage d'un obstacle) fait la même chose côté rover |
| **C** | Divergence code − phase | (a) bruit : écart-type sur les satellites de la variation d'une époque à l'autre de code − phase ; (b) commun : médiane sur les satellites de code − phase **sans ionosphère** (deux fréquences), suivie dans le temps | (a) rafales de bruit ; (b) une pseudodistance qui dérive sans que la phase suive | (b) demande deux fréquences et plusieurs minutes : le code sans ionosphère est bruité |
| **H** | Horloge du récepteur | variation commune à tous les satellites de la phase d'une époque à l'autre, moins sa tendance récente : saut ; et écart entre l'horloge vue par le code et par la phase | saut d'horloge, leurre de temps | **une dérive commune au code et à la phase est une dérive d'horloge** : un récepteur seul ne peut pas la distinguer de son propre oscillateur, et elle s'annule dans un calcul différentiel. Les sauts d'une milliseconde entière, que certains récepteurs font d'eux-mêmes, sont reconnus et tolérés |
| **R** | Résidus de la solution (type RAIM) | résidus de code par satellite, horloge retirée, autour de la position connue (base) ou de la position ajustée à chaque époque (rover) ; et les mêmes sur la phase différenciée dans le temps | un retard ajouté sur un ou plusieurs satellites | il faut de la redondance (au moins six satellites) ; un leurre qui déplace **tous** les satellites de façon cohérente ne laisse pas de résidu |
| **B** | Cohérence entre bases | ce que la veille livrée calcule déjà : déplacement apparent de chaque base vu par ses voisines, désaccord d'un satellite entre bases | une base entière leurrée (elle « bouge »), un satellite faux sur une seule base | pour les bases seulement ; un leurre qui toucherait toutes les bases de la même façon n'est pas vu |

Combinaison : chaque indicateur a un seuil et une durée de confirmation ; le détecteur d'un récepteur rend un
état (**sain**, **dégradé**, **incohérent**) et la cause. Dégradé ou incohérent : une base est écartée du réseau,
un rover n'affiche plus de position fixée. Le retour est automatique quand tous les indicateurs sont revenus
sous leur seuil pendant une durée de retour.

**Plancher de bruit.** Pour chaque indicateur, le plancher est mesuré sur des jours calmes réels (§ 5) : c'est la
valeur que l'indicateur ne dépasse que **une époque sur mille** sur une station saine (quantile 99,9 %), donnée
par type de récepteur. **Aucun seuil ne peut être placé sous ce plancher.** Le rapport donne, pour chaque
indicateur, le plancher, le seuil gelé et leur rapport.

Le détecteur est un module nouveau, **éteint par défaut** ; les réglages livrés de la veille ne changent pas.

## 3. Scénarios simulés au-dessus de vraies mesures (partie 2)

Les mesures réelles d'un récepteur (base ou rover) sont modifiées pendant un intervalle ; le reste du réseau
n'est pas touché. Modèles, simples et dits comme tels :

**Brouillage** (les mesures sont dégradées)

| Scénario | Modèle appliqué aux mesures | Paramètres tirés au sort |
|---|---|---|
| J1 chute du rapport signal/bruit | le rapport annoncé baisse de X dB sur tous les signaux ; un bruit blanc est ajouté au code et à la phase pour que leur écart-type suive la loi du bruit thermique (0,3 m et 1 mm à 45 dB-Hz, multipliés par 10^((45 − rapport)/20)) ; un signal dont le rapport tombe sous 25 dB-Hz est perdu, et sa phase reprend avec un saut de cycle à la fin | X = 6, 12 ou 20 dB (trois séries) ; durée de 30 s à 10 min ; instant ; récepteur |
| J2 rafales de bruit | bruit blanc de 1 à 5 m sur le code et de 1 à 5 cm sur la phase de tous les satellites, **sans** baisse du rapport annoncé | amplitude ; durée de 5 à 60 s ; instant ; récepteur |
| J3 perte de satellites | la moitié des satellites (tirés au sort), puis tous, n'ont plus de mesure ; saut de cycle à la reprise | deux séries (moitié, tous) ; durée de 10 s à 5 min ; instant ; récepteur |
| J4 rafales de sauts de cycle | à chaque époque de la rafale, 1 à 4 satellites reçoivent un saut de −20 à +20 cycles sur une fréquence ; une fois sur deux le récepteur l'annonce (drapeau), une fois sur deux non | durée de 10 à 120 s ; instant ; récepteur |

**Leurre** (les mesures restent propres mais sont fausses)

| Scénario | Modèle | Paramètres tirés au sort |
|---|---|---|
| L1 dérive commune d'une pseudodistance | la même rampe est ajoutée au **code** de tous les satellites, la phase n'est pas touchée | pente de 1, 5 ou 20 cm par minute (trois séries) ; durée de 10 à 30 min ; instant ; récepteur |
| L2 saut d'horloge | le même saut est ajouté au code et à la phase de tous les satellites, à une époque | taille de 3 m à 3 km (10 ns à 10 µs), tirée sur une échelle logarithmique ; jamais une milliseconde entière ; instant ; récepteur |
| L3 retard sur un satellite | un retard constant est ajouté au code et à la phase d'un satellite, pendant 1 à 10 min | retard de 3, 10 ou 30 m ; satellite au-dessus de 20° ; instant ; récepteur |
| L4 retard sur plusieurs satellites | comme L3, sur 2 à 4 satellites, retards différents | idem |
| L5 une base entière leurrée | les mesures de la base sont celles d'une antenne qui s'éloigne : même déplacement appliqué à tous ses satellites (code et phase), les autres bases saines | vitesse de 1, 5 ou 20 cm par minute, direction horizontale tirée au sort, durée de 5 à 20 min ; base ; instant |

Rapporté **sans critère**, parce que la théorie dit d'avance que c'est invisible pour un récepteur seul : L1 avec
la phase qui suit le code (c'est une dérive d'horloge).

**Nombre d'instances.** Pour chaque scénario et chaque intensité : **100 instances sur une base et 100 sur un
rover** (L5 : bases seulement), paramètres tirés par une graine notée (réglage : 2411 ; épreuve : 2412). Soit 20
séries (7 de brouillage, 13 de leurre) et 3 700 instances pour l'épreuve.

Ce que ces modèles ne sont pas : un vrai brouilleur déforme la corrélation, sature l'étage d'entrée, fait
réagir le contrôle de gain ; un vrai leurre sophistiqué garde code, phase, Doppler et puissance cohérents. Les
mesures RINEX ne contiennent ni le gain ni le spectre : aucun indicateur interne de récepteur n'est simulé.

## 4. Deux niveaux de mesure

- **Niveau 1, le détecteur seul, toutes les instances.** Le détecteur lit le flux du récepteur touché (et, pour
  l'indicateur B, la veille lit les sept bases). Fenêtre : trente minutes avant l'événement, l'événement, dix
  minutes après. Donne les taux et les délais de détection, et le délai de retour.
- **Niveau 2, le service complet, sur une partie.** Le banc entier (veille, cœur réseau, quatre voies, les deux
  rovers d'évaluation) :
  - côté rover : les 100 instances de chaque série, posées sur les rovers des passages (jusqu'à huit rovers par
    passage, chacun son événement) ; donne les fausses fixations affichées pendant un événement détecté ;
  - côté base : **100 passages en tout**, tirés au sort parmi les instances « base » de toutes les séries (au
    moins cinq par série), une base touchée par passage ; donne l'effet sur le service. Ce critère est donc jugé
    toutes séries confondues, pas par série : c'est une limite de budget, dite ici.

## 5. Jours et réseaux (partie 4)

| Rôle | Jour, réseau | A déjà servi ? |
|---|---|---|
| **Plancher de bruit et réglage** | Alsace, 14 novembre 2026 (jour 318), calme | oui : jeu de mise au point des missions « réel » 1 et 2 |
| Plancher de bruit, second jour calme | Alsace, 13 janvier 2026 (jour 013) | oui : mission « réel » 1 |
| **Épreuve, une seule fois** | Languedoc, 27, 30 et 31 octobre 2026 (jours 300, 303, 304), calmes | oui : jours d'épreuve de la mission « réel » 2 (sujets A à F). **Jamais** utilisés pour régler quoi que ce soit du présent détecteur |
| **Épreuve, une seule fois** | Languedoc, 16 et 17 novembre 2026 (jours 320, 321), plus agités | idem |

Aucun jour neuf n'est téléchargé. Le réglage se fait sur l'Alsace du 14 novembre seulement (planchers, seuils,
durées, 50 instances par série, graine 2411). Le gel est un commit dont le message commence par « gel : » ; il
contient le code, les seuils et ce protocole inchangé. L'épreuve du Languedoc est jouée **une fois** après ce
commit, avec le binaire construit à ce commit ; elle n'est pas rejouée, quel que soit le résultat. Un défaut de
l'outil de mesure (pas du détecteur) trouvé pendant l'épreuve est corrigé, dit au rapport, et l'épreuve
concernée est marquée comme rejouée.

Fausses alarmes : tous les récepteurs des cinq jours du Languedoc (8 bases, 20 rovers), journées entières,
sans scénario. Pour l'indicateur B : les huit réseaux de sept bases, comme au sujet D de la mission « réel » 2.

## 6. Critères chiffrés (partie 3), fixés ici

Une instance est **détectée** si le détecteur du récepteur touché quitte l'état « sain » entre le début de
l'événement et sa fin plus 30 secondes. Chaque taux est donné avec son intervalle de Clopper-Pearson à 95 % ;
le critère porte sur le **taux observé**, la borne basse est donnée à côté.

| Critère | Énoncé | Séries |
|---|---|---|
| **T1** détection des événements francs | au moins **95 %** | J1 à 12 et 20 dB ; J3 (moitié, tous) ; J4 ; L2 ; L3 et L4 à 10 et 30 m ; L5 à 5 et 20 cm/min |
| **T2** détection des événements faibles | au moins **80 %** | J1 à 6 dB ; J2 ; L1 à 5 et 20 cm/min ; L3 et L4 à 3 m ; L5 à 1 cm/min |
| **T3** détection du leurre le plus lent | au moins **50 %**, et l'erreur cumulée à la détection est donnée | L1 à 1 cm/min |
| **T4** délai de détection | médiane, 90 % et 95 % donnés pour chaque série ; critère : **95 % des détections en moins de 10 s** pour J1 à 12 et 20 dB, J3, J4 et L2 | |
| **T5** fausses alarmes | au plus **0,1 par récepteur et par jour** sur les jours sans scénario, bases et rovers séparément, tous indicateurs réunis ; borne haute à 95 % donnée | cinq jours du Languedoc |
| **T6** pas de fausse fixation affichée | pendant un événement **détecté** sur un rover, **aucune** époque de fausse fixation affichée (fixée, fausse de plus de 5 cm en plan ou 10 cm en hauteur, et non retenue par le détecteur), pour chacun des deux rovers d'évaluation ; les fausses fixations des événements **non détectés** sont comptées à part | niveau 2, côté rover |
| **T7** retour au service | après la fin de l'événement, le détecteur revient à « sain » en moins de **60 s** dans 95 % des cas ; le délai jusqu'à la première position fixée (rover) ou jusqu'au retour de la base dans un triangle est donné sans critère | niveaux 1 et 2 |
| **T8** service continu | sur les 100 passages « base » : la base touchée est écartée dans au moins **95 %** des cas détectés ; les rovers reçoivent une correction à au moins **99,9 %** des époques ; les épisodes de fausse fixation du VBS+ sont comptés contre les mêmes passages sans scénario (donné sans critère) | niveau 2, côté base |

Pire cas : le rapport donne, pour chaque série, l'instance la plus défavorable (non détectée ou détectée le
plus tard) et ce qu'elle a coûté au rover.

## 7. Qualité du code

gcc-14 et clang-18 en `-std=c23 -Wall -Wextra -Wpedantic -Werror`, ASan et UBSan sur tous les essais, fuzz du
détecteur, outil de mutation sur le code nouveau, un essai par fonction et par scénario simulé.

## 8. Ce que le rapport devra dire

Compilé, testé, mesuré, non fait, pire cas. Et ce que ces mesures **ne disent pas** : aucun brouillage réel,
aucun récepteur réel soumis à un brouilleur, aucun indicateur interne de récepteur (contrôle de gain, spectre),
puisque RINEX ne les contient pas ; aucune conclusion sur un récepteur à atténuation intégrée. Il se terminera
par ce que le propriétaire pourrait enregistrer pour compléter (indicateurs de brouillage des récepteurs, banc
conduit autorisé).

## 9. Précisions du 27 novembre 2026, avant le gel et avant l'épreuve

Écrites après deux passes de réglage sur le seul jour de réglage (Alsace, 14 novembre). Aucun jour d'épreuve
n'a été ouvert. **Aucun critère du § 6 n'est changé.**

1. **Mise en route du détecteur (niveau 1).** Le détecteur apprend ses seuils sur chaque station ; il lui faut
   jusqu'à cinquante minutes après son démarrage (vingt-cinq pour la référence de l'écart code − phase, puis le
   retard et les dix tranches de l'apprentissage). Avec la seule fenêtre de trente minutes du § 4, le niveau 1
   mesurerait un détecteur encore en train de démarrer, ce qui flatte la détection des leurres lents sur les
   stations bruitées (seuils encore à leur minimum) : vu au réglage. Le détecteur lit donc, **sans scénario,
   jusqu'à deux heures avant l'événement** (jamais la veille : moins de deux heures si l'événement est tôt dans
   la journée), puis l'événement et les dix minutes d'après. Ce qui est jugé ne change pas : détection entre le
   début de l'événement et sa fin plus 30 s ; une instance dont le détecteur n'est pas « sain » à l'époque qui
   précède l'événement est écartée, et le nombre d'instances écartées est donné.
2. **Unité de fausse alarme (T5).** Une alarme est une sortie de l'état « sain » (un épisode), quelle que soit
   sa durée. T5 est jugé **à la lettre**, sur tous les épisodes. Donné à côté, sans critère : le compte sans
   les épisodes qui commencent à une époque où le fichier ne contient **aucune mesure** de la station (époque
   manquante). Le détecteur ne peut pas distinguer une époque manquante de la perte de tous les satellites
   (J3 « tous »), qu'il doit voir (T1). Par ailleurs une alarme sans scénario posé n'est pas forcément fausse :
   une vraie perturbation, un jour réputé calme, serait comptée comme fausse alarme. Je ne peux pas le savoir.
3. **Modèle L3 et L4.** Il reste celui du § 3 (retard posé d'un coup). Le rapport dira qu'il est flatteur : le
   saut de phase qu'il crée se voit à l'époque même ; un retard installé progressivement ne se verrait pas ainsi.
4. **Charge de la machine.** Consigne du propriétaire postérieure à ce protocole : **un seul** calcul à la
   fois, à priorité basse (au lieu de « deux tâches au plus »).

## 10. Précisions du 28 novembre 2026, avant le gel et avant l'épreuve

Écrites à la fin du réglage (neuf passes et le service complet, sur le seul jour de réglage). Aucun jour
d'épreuve n'a été ouvert. **Aucun critère ni aucun seuil du § 6 n'est changé.** Elles disent comment l'épreuve
est jouée et lue, pour qu'aucun choix ne reste à faire après avoir vu un résultat.

1. **Découpage.** L'épreuve est jouée en six morceaux, chacun une seule fois, graine 2412, binaire du commit
   « gel : » : (a) fausses alarmes du détecteur, 28 récepteurs, cinq jours entiers ; (b) niveau 1, 3 700
   instances (jour, récepteur et instant tirés au sort parmi les cinq jours, les 8 bases et les 20 rovers) ;
   (c) niveau 1 des séries L5 avec la veille, 300 instances ; (d) niveau 2 côté rover, 1 700 instances ;
   (e) niveau 2 côté base, 100 passages (cinq par série) et leurs témoins sans scénario ; (f) fausses alarmes de
   l'indicateur B, huit réseaux, cinq jours entiers, veille seule en continu. Un morceau interrompu par un arrêt
   de la machine reprend à la ligne suivante : ce n'est pas une rejoue.
2. **Lecture de T1 à T4.** Chaque série est jugée seule, bases et rovers séparément ; un critère est tenu si
   toutes ses séries le tiennent. La détection est comptée à la lettre (§ 6) ; à côté, sans critère : les
   détections survenues avant la fin de l'événement (la fin brutale d'un scénario peut sonner à elle seule).
3. **L5 et l'indicateur B.** Le détecteur d'une base seule ne peut pas voir qu'elle se déplace lentement ;
   c'est l'indicateur B du § 2 qui en est chargé. Les séries L5 sont donc jugées sur le morceau (c) : les sept
   bases d'un réseau, la veille et les détecteurs branchés, sans rover. Une instance y est détectée si, entre le
   début de l'événement et sa fin plus 30 s, la veille écarte la base touchée ou son détecteur quitte « sain » ;
   elle est écartée du compte si la base est déjà hors service à l'époque qui précède. Le déplacement de la base
   à la détection est donné. Les mêmes séries lues par le détecteur seul (morceau b) sont données à côté, sans
   critère. Limite dite d'avance : la veille écarte aussi des bases saines (mission « réel » 2) ; une exclusion
   tombée pendant l'événement pour une autre raison compte comme une détection, je ne peux pas les séparer.
4. **Fausses alarmes (T5).** Rovers : épisodes du détecteur par rover et par jour (morceau a). Bases, tous
   indicateurs réunis : épisodes du détecteur par base et par jour (morceau a) **plus** exclusions par la veille
   par base et par jour (morceau f : chaque exclusion d'une base, sans scénario, sur les jours-base joués des 40
   journées-réseau). Les deux termes sont donnés séparément, avec la part du temps où une base est écartée.
5. **Niveau 2 (T6, T7, T8).** Une fausse fixation est celle de la voie VBS+, pour chacun des deux rovers
   d'évaluation. Une instance posée sur un récepteur déjà en alarme à l'époque qui précède, ou qui n'a rien pu
   modifier, est écartée du compte et dénombrée. T7 est jugé toutes séries confondues, au niveau 1 (bases et
   rovers séparément) et au niveau 2 côté rover ; le détail par série est donné. T8 : un passage est détecté si
   le détecteur de la base ou la veille réagit entre le début de l'événement et sa fin plus 30 s ; la base est
   « écartée » si elle est hors du réseau pendant au moins une époque de l'événement (la part de l'événement
   pendant laquelle elle l'est est donnée à côté) ; les époques sans correction sont celles de la voie VBS+,
   comptées sur toute la fenêtre notée des 100 passages.

## 11. Précision du 3 décembre 2026, avant le gel et avant l'épreuve : report sur le dépôt de référence

Décision du propriétaire du 29/11/2026 : cette mission est reportée sur le dépôt de référence
`rtk-community/rtkc-hub`, avant son gel, sur une branche partie de `main` à jour, le protocole commité seul
d'abord. C'est fait le 03/12/2026 : branche `travail/interferences-leurres`, ce protocole en premier commit,
seul, puis les commits de la mission dans leur ordre d'origine, mêmes fichiers.

- **Aucun critère n'est changé**, ni les jours de réglage, ni les jours d'épreuve.
- **Les mesures faites jusqu'au 28/11/2026 l'ont été sur l'ancien dépôt** (non publié), dont le
  `main` était en retard. Elles ne comptent que comme **essais d'outil et de réglage** ; le journal
  `docs/brouillage/reglage.md` les garde telles quelles, avec cette réserve.
- **Avant le gel**, sur cette base : les contrôles du code sont rejoués (gcc-14 et clang-18 sans avertissement,
  essais, ASan et UBSan, fuzz) ; le dernier état du réglage (fausses alarmes et détection sur le jour de
  réglage) est rejoué et comparé au journal ; tout écart est écrit.
- **Aucun jour d'épreuve n'a été lu** : l'épreuve n'a jamais été lancée.
- Le `main` de référence porte, depuis le 26/11, un correctif du VBS+ (`src/vp_commune.c`) absent de l'ancienne
  base ; il est gardé.
- Charge du poste, depuis le 01/12/2026 : un seul calcul à la fois, lancé dans `tmux` ; toute interruption est
  notée, avec l'heure et la cause, dans le journal de la mesure.

## 12. Précision du 4 décembre 2026, avant le gel et avant l'épreuve : journées de 24 heures lues par tranches

Le poste n'a plus que 14 Go de mémoire : une journée de 24 heures de veille seule, lue d'un bloc, n'y tient plus
(constaté le 02/12/2026 dans une autre mission). Le morceau (f) de l'épreuve (fausses alarmes de l'indicateur B,
40 journées-réseau) est donc lu **par tranches d'un quart d'heure** (`--tranches 900`, l'option du banc pour les
journées entières). Le binaire, les réglages, les stations, les jours et les durées ne changent pas.

Vérifié avant le gel, sur le jour de réglage : la journée du 14/11/2026 (Alsace, sept bases), jouée d'un bloc le
28/11, rejouée par tranches, donne le même fichier de résultat et les mêmes 9 388 lignes de veille.

**Aucun critère n'est changé.** Décision du propriétaire du 04/12/2026 : la veille de l'épreuve est celle de
`main` (bruit du filtre 6 mm, seuil en plan 2,5 cm). Toute interruption de l'épreuve est notée, avec l'heure et la
cause, dans `docs/brouillage/epreuve-journal.md` ; un morceau interrompu reprend à la ligne suivante, rien de
complet n'est rejoué.
