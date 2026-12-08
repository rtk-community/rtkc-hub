# Feuille de route « précision » (3 novembre 2026, pour la séance du 4/11)

Demande du propriétaire (3/11, 03:52) : moteurs GNSS à la pointe, correction de la proposition de
un agent, réseau régional SSR, position absolue en temps réel, synergie de plusieurs récepteurs
(constellations complémentaires, signal le plus propre), « une nouvelle source de positionnement au
millimètre ». Ce document dit ce qui est réaliste, dans quel ordre, et avec quel modèle
(Opus high par défaut ; xhigh ou max, ou Fable, pour les points durs : `docs/audit-fable.md` § 9).

## 0. Ce qui est physiquement atteignable

| Produit | Précision réaliste (matériel bas coût, antenne calibrée, bon site) |
| --- | --- |
| RTK temps réel sur une base proche | 1 cm + 1 ppm en plan, 2 cm en hauteur (relatif à la base) |
| PPP-SSR temps réel (IGS, Galileo HAS) | quelques cm après convergence (15–30 min ; quelques minutes avec atmosphère régionale) |
| PPP statique 24 h, produits finaux | ≈ 5 mm en plan, ≈ 1 cm en hauteur (absolu, ITRF2020) |
| Ligne de base statique 24 h vers une station RGP/EUREF | quelques mm, directement en RGF93 |
| **Solutions journalières ajustées en réseau, séries temporelles** | **répétabilité millimétrique en plan, quelques mm en hauteur, au bout de quelques semaines** |

Le millimètre **en temps réel et en absolu** n'est pas atteignable avec ce matériel (antenne,
multitrajet, troposphère, marées terrestres de plusieurs cm). Le millimètre s'obtient sur des
**moyennes journalières en réseau** : c'est la « nouvelle source » proposée au § 4.

## 1. Fait le 3/11 (nuit)

- Hub : lecture des messages 1300/1302 (repère annoncé par le fournisseur SSR, alerte s'il diffère
  d'IGS20) ; lecteur SSR durci sur les deux cas limites d’un agent (paquet complété tard avec son
  époque d'origine refusé ; correction plus ancienne qui ne remplace jamais une plus récente ;
  tramage remis à zéro à chaque reconnexion), compteurs visibles dans l'interface.
- `gnss-ppp survey` : levé absolu depuis des RINEX (validation sur données réelles).
- Station : jusqu'à trois casters par récepteur dans l'édition Station (comme RTKBase), filtre et
  **profil d'antenne par caster** (ADVNULLANTENNA vers Centipède avec 1005 au centre de phase L1,
  antenne réelle vers le hub), déclaration automatique de l'antenne réelle au hub (document 12),
  état de chaque caster dans la télémétrie.
- Station, jalon 3 : profils u-blox X20P et Unicore UM980/UM982 générés et relus par des
  récepteurs simulés ; `--print-profile` pour relecture, rien n'est envoyé.
- Dossier « base expérimentale SSR » : antennes, récepteurs, configuration pour l'absolu, cahier
  des charges du site, supports mural et sol (OpenSCAD, impression 3D, découpe laser).

## 2. Moteurs GNSS (`gnss-engine`)

État : PPP / PPP-AR (SSR et produits), combinaison SSR, lignes de base, réseau, atmosphère.

| Chantier | Pourquoi | Modèle |
| --- | --- | --- |
| Fiabilité des fixations : LAMBDA avec résolution partielle, test du rapport et des résidus, fix-and-hold validé, refus motivé | une fausse fixation = coordonnée fausse publiée | **fait le 3/11** (Opus max) : voir `moteur.md`, « Fiabilité des fixations » |
| Ionosphère différentielle des lignes de base en Gauss–Markov (a priori + temps de corrélation) au lieu d'une contrainte répétée à chaque époque | le flottant devient trop confiant, la cohérence dérive avec le temps ; risque sur les lignes longues | **fait le 3/11** (biais vertical de 5,7 cm vu par la CI ; ≤ 7 mm ensuite, `moteur.md`) |
| PPP non combiné (ionosphère estimée), biais OSB par signal, L5/E5a/E6 | exploite les récepteurs quadri-bande ; prépare le PPP-RTK | Opus xhigh |
| Détection des sauts de cycle (Melbourne-Wübbena, géométrie libre, TurboEdit) et des sauts d'horloge de récepteur | robustesse avec les récepteurs bas coût | Opus high |
| Intégrité : niveaux de protection, alerte quand l'erreur probable dépasse le seuil | ce que R8 promet aux rovers | Opus xhigh |
| Marées terrestres solides et polaires dans le PPP statique | indispensable sous le centimètre en hauteur | Opus high |

## 3. Proposition d’un agent (hybride RTK + PPP-SSR) : corrections à vérifier

Code dans l'archive (lecture seule). Points de revue, du plus probable au moins probable :

1. **Repères** : le PPP-SSR sort en IGS20 (ITRF2020, époque d'observation), la base RTK est en
   RGF93/ETRF2000 : mélanger sans transformation donne ≈ 60 cm d'écart en France. Correction :
   tout ramener dans un repère (chaîne `gnss-engine::frames`) avant toute fusion.
2. **Antenne** : ADVNULLANTENNA (Centipède) place la base au centre de phase L1, le PPP à l'ARP :
   ≈ 6 cm en hauteur avec l'ANT3B. Correction : PCO explicites, une seule référence (ARP).
3. **Époques et latence** : solutions non synchronisées (RTK à 1 Hz, PPP retardé).
4. **Pondération** : des RMS empiriques au lieu des covariances ; fusion par filtre de Kalman avec
   covariances complètes, et test de cohérence (écart RTK − PPP comparé à sa variance) avant fusion.
5. **Convergence** : le PPP non convergé ne doit pas tirer le RTK fixé.

Modèle : **Opus max ou Fable** pour la revue ; Opus high pour la réécriture.

### Revue du 3/11 (Opus max)

Le code de l'hybride n'est pas dans les archives transmises : le lot remis exclut explicitement
`work/externe-*` et le moteur d’un agent. La revue porte donc sur les cinq points ci-dessus, confrontés
à ce que le moteur du hub fait désormais, et fixe les **conditions d'acceptation** que le code de
un agent devra remplir quand il sera fourni (en lecture seule, comme le reste).

| Point | Constat | Ce que le hub fournit | Condition d'acceptation pour l'hybride |
| --- | --- | --- | --- |
| Repères | confirmé : ≈ 1 m d'écart ITRF2020/ETRF2000 en 2026 (≈ 2,5 cm/an) | `frames` (EPSG 10586, vérifié), chaîne PPP → repère de la base, ligne de base en ITRF2020 avec référence convertie, réseau dans un repère commun, diagnostic « référence exprimée dans l'autre repère » | toute fusion dans un seul repère et à une seule époque, déclarés dans la sortie ; essai : base déclarée en ETRF2000, PPP en ITRF2020, écart final < 1 cm |
| Antenne | confirmé : ADVNULLANTENNA = centre de phase L1, le PPP modélisé = ARP ; ≈ 6 cm en hauteur | `ref_point` (`arp`, `apc_l1`, `marker`), solutions PPP et RTK ramenées au point de la référence, PCO L1 de l'antenne réelle | une seule référence de point, PCO explicites, refus si l'antenne réelle est inconnue et que les deux sources ne sont pas au même point |
| Époques | à vérifier dans le code : RTK à 1 Hz, PPP retardé (SSR) | solutions datées en temps GPS, moyenne glissante sur fixations solides | appariement par époque GPS, tolérance de latence explicite, jamais d'extrapolation silencieuse |
| Pondération | RMS empiriques probables | covariances complètes (`Solution.cov`), facteurs de variance qui rendent le modèle de bruit honnête | fusion par covariances, test de cohérence (écart RTK − PPP rapporté à sa covariance, χ² à 3 degrés) avant fusion |
| Convergence | à vérifier | `solid_fix` (fixée, σh < 2 cm, σu < 5 cm) et bilan `ar` (taux de réussite, cohérence, satellites écartés, raison des refus) | le PPP n'entre dans la fusion que fixé et solide ; une fixation partielle n'y entre pas |

Tant que ces conditions ne sont pas vérifiées sur le code, aucune coordonnée issue de l'hybride ne
doit être adoptée comme référence d'une base.

### Revue du code d’un agent (archive du 3/11, 11 h)

Le complément `09-externe` contient enfin le code : banc LAMBDA Rust 0.16.6-agent.1, raccord à
MRTKLIB (`*_feedback.c` : LAMBDA externe par socket, avec reconstruction vérifiée de â et
Q depuis l'état du filtre), couplage « LabHybrid » (`bancs-raccord/hybrid_ci_lab.py`) et variante
« SSR temporel » (historique des biais par satellite). Tout reste marqué « laboratoire » par
un agent : ni production, ni fixation annoncée en sortie, ni rétroaction sur les filtres.

| Condition | LabHybrid d’un agent | Repris dans le moteur (`gnss-engine::hybrid`, 3/11) |
| --- | --- | --- |
| Repères | étiquettes identiques exigées, aucune transformation : sûr par refus si l'étiquette est honnête, faux sinon | passage par ITRF2020 à l'époque de mesure puis vers le repère de sortie ; essai ETRF2000 + ITRF2020 : < 1 cm |
| Points | étiquette « repère RINEX + ANTEX public », identique exigée | ARP, centre de phase L1, repère : déplacement par excentrements, branche écartée sans eux |
| Époques | **remplie** : même époque GPS, âge ≤ 1 s, générations, pas de rejeu | idem, tolérance et âge explicites, PPP décalé écarté (jamais extrapolé) |
| Pondération | intersection de covariances à poids fixe 0,5 ; veto à 25 sur une enveloppe 2(Pa + Pb), soit un χ² vrai ≈ 50 à corrélation nulle : très permissif | χ² à 3 degrés (α = 0,001, seuil 16,3) sur Pa + Pb + plancher de 5 mm, puis intersection au poids de trace minimale ; essai à erreurs corrélées : covariance non optimiste |
| Convergence | PPP flottant (statut 6) et RTK flottant admis | branches solides seulement (fixées, σh < 2 cm, σu < 5 cm), fixation partielle refusée, PPP flottant sur option |

Autres reprises :

- **Recherche LAMBDA** : la correction d’un agent (rayon resserré sur le coût du second candidat)
  est ce que fait déjà notre recherche (comme RTKLIB). Ses 9 cas publics de dimension 12 sont
  devenus un essai du moteur (`tests/lambda_public.rs`) : mêmes deux meilleurs candidats que
  MLAMBDA à 1e-7 près, en 36 à 111 pas (de 719 à 2 673 nœuds pour le solveur corrigé d’un agent,
  plus de 100 000 avant).
- **SSR temporel** : en post-traitement, un agent applique à chaque époque le biais en vigueur à
  cette époque, et bloque sur une contradiction. Notre lecteur suit le flux dans l'ordre (pas
  d'anticipation) ; il écarte désormais les contradictions (même époque, autre valeur) et ne
  mêle plus orbite, horloge et biais de sources ou de jeux (IOD SSR) différents (cas d'une bascule
  entre sources SSR).
- Le raccord par socket (LAMBDA externe) n'a pas d'équivalent à reprendre : le moteur du hub fait
  sa résolution lui-même, avec validation et refus motivé.

Reste à qualifier, comme le note un agent : précision absolue sur données réelles (levé de STN),
et un usage du couplage dans le hub (suivi d'une base par PPP et par RTK à la fois).

## 4. La « nouvelle source » : solutions journalières RTK Community (proposition)

Précisée le 3/11 dans `solutions-journalieres.md` (ce qui existe, chaîne nocturne, leviers du
millimètre, prochaines étapes) ; premier jet : `gnss_engine::series` (vitesse, sauts, jours
aberrants).

Chaque nuit, le hub calcule, pour toutes les bases suivies (Centipède et réseau expérimental) :

1. un PPP statique 24 h par base (produits rapides, puis finaux) ;
2. un **ajustement en réseau** (lignes de base entre bases voisines + rattachement à des stations
   RGP/EUREF de coordonnées publiées), ambiguïtés fixées ;
3. des **séries temporelles** par base : position journalière, vitesse estimée, sauts détectés
   (changement d'antenne, choc sur le support), alertes.

Ce que cela apporte : une coordonnée de référence millimétrique et vérifiée en continu pour chaque
base, la détection automatique des supports qui bougent, et une base solide pour le RTK de tout le
réseau. C'est ce que fait EUREF pour ses stations ; personne ne le fait pour un réseau amateur.
Briques déjà présentes : levé absolu, `network.rs`, archive RTCM, conversion RINEX.
Modèle : conception **Fable** (stratégie d'ajustement, rattachement, détection de sauts) ;
réalisation Opus high.

## 5. Réseau régional : à ne pas rouvrir pour l'instant

Le concepteur de RTK Community a tenté de recalculer orbites et horloges (SSR complet) pendant 15 jours
sur un supercalculateur, sans résultat satisfaisant. Côté VBS Centipède, les essais rapportés dans
les essais rapportés par l'équipe du VBS Centipède (octobre 2026) concluent aussi : orbites finales injectées dans la synthèse VBS,
aucun gain mesurable en doubles différences (décision de ne pas ingérer de SSR) ; un flux PPP-RTK
issu du réseau n'apporte rien de plus que le VBS, seulement un service dégradé là où le VBS
refuse ; le HAS reçu ne porte pas de biais de phase (PPP flottant seulement). L'atmosphère
régionale ne reste utile que pour **accélérer la convergence du PPP** du hub (levés, surveillance
des bases), pas pour les rovers. Priorité basse.

## 6. Plusieurs récepteurs sur une antenne (séparateur)

1. **Contrôle croisé** (réalisable tout de suite, Opus high) : deux récepteurs sur la même antenne
   forment une ligne de base nulle ; les doubles différences doivent valoir zéro au bruit près.
   Tout écart signale un récepteur défaillant, un séparateur ou un câble.
2. **Constellations complémentaires** : prendre chaque constellation chez le récepteur qui la reçoit
   le mieux. Une double différence n'utilise qu'une constellation à la fois : l'horloge et les biais
   de chaque récepteur s'éliminent **si toute une constellation vient du même récepteur**. Risques :
   époques non simultanées, sauts d'horloge différents, rovers qui font des doubles différences
   entre constellations. À n'activer que sur un point de montage expérimental.
3. **Le signal le plus propre** : choisir par satellite le meilleur signal entre récepteurs suppose
   d'estimer et de retirer l'écart d'horloge et de biais entre récepteurs. La ligne de base nulle le
   donne exactement : la station peut construire un **récepteur virtuel** corrigé. C'est l'idée
   la plus neuve de la liste, et la plus délicate.
   Modèle : **Opus max ou Fable** pour 2 et 3.

4. **Site de référence à deux antennes** (1 ou 2 sites) : ligne de base courte permanente (1–5 m)
   suivie en continu par le hub (alerte au millimètre si un support bouge), banc de calibration
   relative des antennes bon marché (rotations de 90°, composante verticale du PCO sur L5/E5/E6),
   séparation du multitrajet. Le cap n'a pas d'intérêt pour une base fixe. Deux récepteurs simples
   plutôt qu'un récepteur bi-antenne, dont la seconde antenne ne sort souvent pas de RTCM brut.
   Modèle : Opus high (suivi), Opus xhigh (calibration relative).

## 6 bis. Récepteurs du réseau (retours d'exploitation Centipède, relus le 3/11)

- **Défaut du UM980** : biais de code GPS L2 P(Y) (C2W) propre à chaque unité, non calibré en
  usine, qu'aucune réinitialisation n'efface (3,24 m d'étalement sur la flotte) ; un décalage de
  34 cm d'une variable interne a aussi été vu au redémarrage. Sans effet en simple base ;
  bloquant pour le VRS/VBS, qui se rabat sur L2C (C2X, ~28 satellites GPS sur 32) : portée VBS
  13–30 km avec des UM980, 30–60 km avec des mosaic-X5, F9P inutilisables. Les micrologiciels
  20739 et 25621 **ne corrigent pas** le défaut (propriétaire, 3/11) ; un ticket est ouvert
  chez Unicore. Le UM982 n'utilise pas P(Y) : meilleur choix pour le VBS tant que le défaut
  dure ; sinon le UM980 reste le plus complet de la famille, et le X20P est jugé moins bon.
- Hub : le choix des signaux du VBS appartient à `vbsd` (recettes « L2C
  preferred ») ; le hub lui fournit le bon modèle et le bon micrologiciel de chaque base. Fait le
  3/11 : quand la 1033 manque, le récepteur **déclaré par Station de RTK Community** (document 12) est
  repris dans `base_cache.json` avant la sourcetable. Fait le 3/11 : dans le contrôle réseau du
  hub (lignes de base entre bases), la bande 2 GPS d'une base UM980 (1033, sinon modèle déclaré)
  prend L2C (`2L`/`2X`/`2S`) et ne retombe sur L2W qu'en son absence ; le détail de la liaison
  l'indique. Essai : biais de +1,5 m sur le L2W de B, L2C absent sur un tiers des satellites →
  L2C retenu, solution fixée à quelques mm. Le PPP n'est pas modifié : un biais de code propre au
  récepteur, commun à tous les satellites, y est absorbé par l'ionosphère et l'horloge, et passer
  à L2C demanderait des biais de code C2L/C2X que toutes les sources SSR ne publient pas.
- mosaic-G5 P6 : techniquement au-dessus du mosaic-X5 ; à vérifier pour une base (RTCM en mode
  base, journalisation brute, micrologiciel). Profil Septentrio fait le 3/11 (jalon 3) :
  `--print-profile septentrio_mosaic` (position fixe en ECEF par `setStaticPosCartesian`, ou
  moyenne automatique ; MSM, 1005, éphémérides, 1230, 1033), relu par un récepteur simulé ; noms
  de groupes de `setRTCMv3Interval` à confirmer sur le guide du micrologiciel avant tout envoi.

## 7. Boucle station ↔ hub

Fait : station → hub (état de chaque caster, antenne réelle déclarée, télémétrie, rapports).
À concevoir mercredi : hub → station, toujours **proposé puis accepté par le propriétaire** :
conseil de flux appliqué en un clic (document 10), nouvelle coordonnée adoptée après levé
(document 9), décalage de centre de phase fourni par l'ANTEX du hub au lieu d'une saisie manuelle.
Modèle : **Fable** pour le contrat, Opus high pour la réalisation.

## 8. Ordre proposé pour le 4/11

1. Fable : fiabilité des fixations, revue, conception des solutions journalières (§ 4).
2. Opus xhigh : PPP non combiné et OSB ; chaîne des repères partout (avec 1300/1302).
3. Opus high : contrôle croisé de deux récepteurs, sauts de cycle, marées, profils Septentrio.
4. Fable si le quota le permet : atmosphère régionale (§ 5), récepteur virtuel (§ 6.3).
