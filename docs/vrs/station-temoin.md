# Station témoin en ligne

16 novembre 2026. Priorité P1 du comparatif #224 : une base réelle, retirée du calcul, reçoit
en continu la station virtuelle comme un rover ; si son erreur dépasse un seuil, la zone est
retirée du service et une alerte est levée. Conçue dans `gnss-vrs` (`temoin.rs`, service en
continu `repetition reseau`), essayée sur le banc. Rien n'est installé sur le serveur d'essai.

## En dix lignes

- La base témoin est écoutée par le service mais n'entre pas dans le cœur réseau. Le service lui
  sert la station virtuelle à sa position, par les mêmes trames qu'à un rover (1005, 1033,
  MSM7), et calcule sa ligne de base avec le même moteur et les mêmes réglages que le rover du banc.
- Deux critères, sur les époques fixées seulement : **fixations fausses** (3 sur les 10
  dernières au-delà de 5 cm en plan ou 10 cm en hauteur) et **biais** (moyenne des 20 dernières
  au-delà de 3 cm en plan ou 5 cm en hauteur).
- L'un ou l'autre retire la **zone** (le triangle du maillage qui contient le témoin) : les
  rovers qui y sont servis repassent sur la base la plus proche, une nouvelle demande reçoit
  404, règle `TEMOIN`. Une alerte part sur la sortie d'erreur et dans `alertes.csv`.
- La zone revient après 30 minutes sans époque fausse ni biais, et 20 époques justes d'affilée.
- Sans erreur, 24 h à Sète et à Aix : **aucune alerte**.
- Une base dont l'antenne monte de 20 cm sans que ses coordonnées changent : le cœur ne voit
  rien, Sète est servie avec −5 à −10 cm en hauteur ; **le témoin retire la zone 18 minutes après
  en direct**, 27 à 38 minutes dans le jumeau. Ces délais valent pour un témoin démarré 30 minutes
  avant ; avec un filtre de plusieurs heures, bien plus long, ou rien (section « Face à un vrai
  déplacement », 19/11).
- À Marseille, sans erreur injectée, le biais réel de la station virtuelle (−3 cm en médiane,
  jusqu'à −5,5 cm) fait retirer la zone trois fois dans la journée. Décision du propriétaire
  (18/11) : le seuil reste à 5 cm, ce retrait est le bon signal tant que ce biais existe.
  Ce biais vient du site de MARS (#246) : avec le **biais connu du site** (18/11, option
  `--temoin-biais-site`), sur les dix jours du banc, la zone n'est plus retirée qu'une fois en
  dehors de l'apprentissage, pendant un écart propre à Marseille de plusieurs heures (le 285).
- Après une antenne montée puis redescendue, le témoin restait décalé de 2,5 à 4,5 cm pendant
  des heures. Ce n'était pas le cœur : la station virtuelle redevient juste dès que le cœur
  reprend le service. C'était le filtre du témoin, qui avait rangé l'erreur dans son retard
  troposphérique. Il repart maintenant de zéro au retrait de sa zone (18/11).

## Conception

| Élément | Où | Rôle |
| --- | --- | --- |
| `Temoin` | `temoin.rs` | mesures de la base témoin, station virtuelle reçue (trames décodées comme chez un rover), ligne de base, écart à la position diffusée (est, nord, haut) |
| `Garde` | `temoin.rs` | état de chaque zone : fixations fausses, biais, retrait, retour |
| `Surveillance` | `repetition/reseau.rs` | à chaque époque du réseau : sert le témoin, calcule ce qui est prêt, juge, écrit `temoin.csv` et `alertes.csv` |
| refus `TEMOIN` | `repetition/reseau.rs` | un rover servi dans une zone retirée est renvoyé au caster ; une nouvelle demande reçoit 404 |
| `deplacer_antenne` | `temoin.rs` | essai seulement : l'antenne d'une base monte de N m, sa position déclarée ne change pas (`--deplacer` du rejeu et du jumeau) |

Choix :

- **Le témoin juge seulement les époques fixées.** Un rover voit lui-même qu'il est flottant ;
  ce qu'il ne voit pas, c'est une fixation fausse ou décalée.
- **Le biais se lit sur l'écart moyen en est et en nord**, pas sur la moyenne des écarts en
  plan : le bruit autour de zéro ne s'additionne pas.
- **Le témoin continue de recevoir la station virtuelle pendant le retrait** : c'est ce qui
  permet de rendre la zone.
- **Une zone, c'est un triangle.** Seuls les rovers de ce triangle sont touchés.
- **Remise à zéro ciblée du filtre du témoin** : au retrait de sa zone, puis, tant qu'elle
  reste retirée, au plus tous les quarts d'heure s'il voit encore une époque fausse ou un
  biais. Voir « Un décalage qui durait des heures ».
- **Biais connu du site** (`--temoin-biais-site FICHIER`, station par station) : voir la section
  du même nom. Le biais se juge alors sur la mesure sans filtre du témoin, carte du site retirée.
- **Réglages** : `--temoin-biais-plan-m`, `--temoin-biais-haut-m`, `--temoin-retour-s`,
  `--temoin-relance-s`, `--temoin-biais-site` ; les
  autres sont dans `ReglagesTemoin`.

En exploitation (non fait) : choisir une base témoin par grappe (question 4 du comparatif #224),
remonter l'alerte au back-office du hub, publier chaque jour le résultat (P10, P13, P14).

## Essais

### Essais unitaires (`temoin.rs`)

`une_epoque_fausse_isolee_ne_retire_rien`, `trois_fausses_sur_dix_retirent_la_zone_puis_elle_revient`,
`une_fausse_pendant_le_retrait_repousse_le_retour`, `un_biais_de_six_centimetres_retire_la_zone_quatre_non`
(dont du bruit de ±3 cm en plan qui ne doit rien retirer), `une_antenne_qui_monte_raccourcit_code_et_phase`.

### Sans erreur, 24 h, jumeau hors ligne (moteur avec #219, #220, #223)

| Cible = témoin | Époques fixées | Biais sur 20 époques, hauteur : médiane / 95 % / pire | Plan, pire | Alertes |
| --- | --- | --- | --- | --- |
| Sète | 2 321 | 3 / 15 / −20 mm | 10 mm | aucune |
| Aix | 1 969 | 7 / 20 / −28 mm | 13 mm | aucune |
| Marseille | 569 | 30 / 52 / −55 mm | 22 mm | 3 retraits, 3 retours (zone retirée 252 époques sur 803) |

À Sète et à Aix, le seuil de 5 cm laisse 2 cm de marge. À Marseille, le biais est réel : c'est
le −25 mm connu de la station virtuelle (note sur le retard humide), mesuré cette fois par une
base indépendante.

### Antenne d'AGDE qui monte, Sète témoin

| Montée | Ce que fait le cœur | Biais vu par le témoin | Alerte |
| --- | --- | --- | --- |
| 10 cm (jumeau) | rien | jusqu'à −2,6 cm | aucune (sous le seuil) |
| 15 cm (jumeau) | rien | jusqu'à −4,7 cm | aucune (sous le seuil) |
| 20 cm (jumeau) | rien | jusqu'à −7,7 cm | retrait 27 min après |
| 25 cm (jumeau) | refuse une partie des époques | jusqu'à −9,7 cm | retrait 50 min après |
| 30 cm et plus (jumeau, AGDE ou MTP2) | ne ferme plus, refuse la zone | — | inutile : le cœur l'a vue |
| 20 cm, en direct sur le banc | rien | −7,7 cm à 8 h 45, −10,7 cm à 9 h 15 | **retrait 18,5 min après** |

**En direct** (banc complet : caster, hub, rejeu, service, deux rovers ; 12 octobre 8 h – 11 h ;
antenne d'AGDE montée de 20 cm de 8 h 30 à 9 h 30) :

- retrait de la zone AGDE-MTP2-STMR à 8 h 48 min 30 s (biais de −5,1 cm sur 20 époques) ;
- entre 9 h 15 et 9 h 30, la station virtuelle à Sète est fausse de plus de 10 cm (31 époques
  fixées fausses au témoin) : aucun rover ne l'a reçue, la zone était retirée ;
- le rover est passé sur la base la plus proche (AGDE, elle-même déplacée : la surveillance des
  bases par leurs voisines, pas le témoin, est là pour ça) ; aucune fixation fausse au rover ;
- la zone n'est pas revenue avant 11 h : voir ci-dessous.

### Un décalage qui durait des heures : le filtre du témoin, pas le cœur

Antenne d'AGDE montée de 20 cm à 8 h 30 puis redescendue à 9 h 30 (jumeau, 8 h – 14 h, moteur
complet). Avant la correction, le témoin voyait encore −45, −38, −27, −24, −29 mm par
demi-heure après le retour de l'antenne, jusqu'à la fin, et la zone ne revenait qu'à 11 h 36.

**Où était l'ancien état.** Une sonde hors ligne (`gnss-vrs humide`, branche de mesure locale)
compare, satellite par satellite, la station virtuelle à Sète avec la vraie mesure de Sète
remise dans le réseau, et traduit l'écart en erreur de position d'un rover, sans aucun filtre.
Avec et sans le saut d'antenne :

| Demi-heure | Station virtuelle, avec le saut | Sans le saut |
| --- | --- | --- |
| 8 h 30 | −115 mm | +18 mm |
| 9 h | −110 mm | +17 mm |
| 11 h | +21 mm | +21 mm |
| 11 h 30 | +40 mm | +40 mm |
| 12 h 30 | +33 mm | +33 mm |
| 13 h 30 | +45 mm | +47 mm |

Dès que le cœur reprend le service (vers 10 h 30), la station virtuelle est la même, au
millimètre près, que sans le saut : **le cœur ne garde rien**. L'ancien état était dans le
filtre du témoin. Comme celui d'un rover, ce filtre estime un reste de retard troposphérique
qui ne bouge que lentement (marche aléatoire, 2 mm par heure environ). Pendant l'heure fausse,
une partie de l'erreur s'y est rangée, et il la gardait des heures.

**Correction : remise à zéro ciblée.** Le filtre du témoin repart de zéro au retrait de sa zone.
Tant qu'elle reste retirée, il repart encore de zéro au plus tous les quarts d'heure, s'il a vu
une époque fausse ou un biais depuis la dernière fois. Le témoin qui rend la zone a donc commencé
avec une station virtuelle déjà redevenue juste. Essais : `le_filtre_du_temoin_repart_au_retrait_puis_au_plus_tous_les_quarts_d_heure`,
`un_biais_pendant_le_retrait_relance_aussi_le_filtre`, `relancer_le_temoin_repart_d_un_filtre_neuf`.

| Même essai, moteur complet | Sans remise à zéro | Avec |
| --- | --- | --- |
| Remises à zéro | — | 2 (retrait à 9 h 08, puis 9 h 23) |
| Retour de la zone | 11 h 36 | **11 h 01** |
| Époques servies sur 6 h | 401 | **471** |
| Témoin, 11 h – 12 h 30 (médianes par demi-heure) | −45, −38, −27, −24 mm | **+12, +21, +25, +16 mm** |
| Témoin, 13 h – 14 h | −29, −28 mm | −2, −4 mm |

Après la remise à zéro, le témoin lit l'erreur propre de la station virtuelle à Sète (+1 à
+3 cm). Le filtre qui tournait depuis le matin l'avait, lui aussi, en partie absorbée. Sur le
moteur de cette PR seul (sans #219, #220 et #223), même essai : retour à 10 h 08 au lieu de
11 h 23, 551 époques servies au lieu de 402.

Sans erreur injectée, rien ne change à Sète ni à Aix : leur zone n'est jamais retirée, donc
il n'y a pas de remise à zéro. À Marseille (24 h, moteur complet), la zone est toujours retirée
trois fois : c'est le vrai biais du point. Les retraits sont un peu plus courts : 586 époques
servies au lieu de 551.

Ce que ce n'est pas : une détection du saut d'une base dans le cœur. Pendant l'heure fausse,
le cœur a servi une station virtuelle fausse de 11 cm sans la voir ; c'est le témoin qui a
retiré la zone. La surveillance des bases par leurs voisines reste à faire (voir ci-dessous).

### Biais connu du site (Marseille)

Le biais de Marseille vient du site de MARS, pas de l'humidité (`note-retard-humide.md`,
#246) : vue satellite par satellite, l'erreur dépend de la direction du satellite et se
répète chaque jour. Décision du propriétaire (18/11) : le témoin juge son biais sur la mesure
sans filtre et retire l'écart appris du site, affiché, réappris chaque jour, jamais figé, et un
changement brusque reste signalé.

**Pourquoi une mesure sans filtre.** Le filtre du témoin, comme celui d'un rover, range une
partie de l'erreur dans son retard troposphérique, plus ou moins selon son histoire : sa médiane
du jour va de +4 à −33 mm à Marseille. Appris sur lui, le biais serait faux un jour sur deux.
La mesure sans filtre (celle de la sonde `gnss-vrs humide`) donne −13 à −34 mm, stable.

**Pourquoi une carte et pas un décalage.** Retirer un décalage constant de la mesure sans
filtre laisse des moyennes sur 30 minutes jusqu'à 8 cm : l'erreur suit les satellites visibles.
Retirer une carte par direction (cases de 15° en azimut × 5° en élévation), apprise sur les
jours précédents, la ramène sous 5 cm (essai hors ligne sur les dix jours, sauf le 285).

**Comment.** Avec `--temoin-biais-site FICHIER` :
- le service garde un second cœur, qui contient le témoin (la « vérité » de la sonde). À chaque
  époque, l'erreur de la station virtuelle sur chaque satellite (interpolée moins vraie) donne
  la mesure sans filtre ; la carte connue en est retirée satellite par satellite ;
- le biais se juge sur la moyenne de 60 mesures (30 minutes), mêmes seuils (3 cm, 5 cm) ; les
  fixations fausses se jugent toujours sur le filtre (ce sont celles d'un rover) ;
- chaque jour fermé donne sa carte ; la carte connue est la médiane, case par case, des sept
  derniers jours appris, dès qu'il y en a trois. Avant, le témoin juge comme sans l'option ;
- affichage au démarrage, à chaque jour fermé, dans chaque alerte et dans le bilan :
  « biais connu du site : −24 mm en hauteur, 3 mm en plan (médiane de 7 jours, du 2026-285 au
  2026-298, carte de 218 directions), retiré de la mesure du témoin » ;
- garde-fous : un jour qui garde plus de 2 cm en hauteur (1,5 cm en plan) une fois la carte
  retirée n'est pas appris et lève l'alerte « le biais du site a changé » ; au-delà de 4 cm en
  hauteur (2 cm en plan), rien n'est retiré ; le jour courant n'entre jamais dans la carte qui
  le corrige.

Code : `biais_site.rs` ; `Garde::noter_sans_filtre` (`temoin.rs`) ; `Surveillance::mesurer_site`
(`repetition/reseau.rs`). Essais : `les_jours_et_leur_carte_s_ecrivent_et_se_relisent`,
`la_carte_connue_est_la_mediane_des_derniers_jours_appris`,
`un_biais_trop_grand_n_est_jamais_retire`,
`chaque_jour_ferme_donne_sa_carte_et_le_jour_courant_ne_se_corrige_pas_lui_meme`,
`un_changement_brusque_n_est_pas_appris_et_reste_visible`,
`le_biais_sans_filtre_se_juge_sur_trente_minutes_et_les_fausses_sur_le_filtre`.

**Jumeau, MARS témoin, 24 h, les dix jours dans l'ordre** (moteur avec #219, #220, #223 ;
l'historique part vide et se remplit jour après jour) :

| Jour | 276 | 279 | 282 | 285 | 286 | 288 | 291 | 295 | 297 | 298 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Retraits, avant | 0 | 1 | 0 | 3 | 1 | 0 | 0 | 0 | 0 | 0 |
| Retraits, biais du site retiré | 0 | 1 | 0 | 1 | 0 | 0 | 0 | 0 | 0 | 0 |
| Époques servies, avant | 763 | 452 | 628 | 586 | 658 | 961 | 744 | 809 | 937 | 847 |
| Époques servies, après | 763 | 452 | 628 | **758** | **720** | 961 | 744 | 809 | 937 | 847 |
| Mesure sans filtre du jour (mm) | −34 | −13 | −30 | −30 | −31 | −22 | −24 | −19 | −25 | −21 |
| Reste, carte retirée (mm) | — | — | — | −9 | −2 | +1 | 0 | +3 | −3 | −2 |

- Les trois premiers jours sont l'apprentissage : le témoin juge comme avant (le retrait du 279
  est le même).
- Le retrait du 285 (de 11 h 55 à 13 h 59) tombe dans un écart propre à Marseille : de 9 h 30 à
  15 h, la sonde y lit −43 à −125 mm en hauteur, bien au-delà de la carte du site, alors qu'Aix
  ne voit rien. Un rover à Marseille l'aurait-il subi ? Le banc ne le dit pas ; le garde-fou
  « ne pas masquer » le laisse donc visible.
- Fixations fausses du témoin : 1 avant (le 285), 0 après. Sans l'option, Sète et Aix sont
  inchangées (2 585 et 2 069 époques servies sur 24 h, aucun retrait).
- Changement brusque : l'antenne d'AXPV (l'ancre de Marseille) montée de 20 cm toute la journée
  du 298 donne « le biais du site a changé le 2026-298 : il reste −34 mm en hauteur… ; jour non
  appris ». Montée de 6 cm, l'effet à Marseille n'est que de −11 mm : sous les seuils, le jour
  est appris.

## Face à un vrai déplacement : l'âge du filtre du témoin (19 novembre)

Question du propriétaire (relecture de #249) : dans l'essai de bout en bout, un déplacement de
18 à 50 cm ne faisait pas réagir le témoin. Perte de la fixation ? Station virtuelle qui ne
bouge que de quelques millimètres ? Ce qui vient du simulateur, ce qui vaut aussi sur le vrai
réseau. **Aucun seuil n'a été changé.**

### Comment

Le jumeau hors ligne, avec le témoin (`--temoin oui`) et sa **mesure sans filtre**
(`--temoin-biais-site`, ici en apprentissage : elle ne juge rien, elle donne l'écart réel de la
station virtuelle à chaque époque, sans le filtre du témoin). Deux réseaux :
- **simulé** : celui de l'essai du repli (`gnss-sim network`, 4 bases en losange, témoin W) ;
- **vrai** : RGP du 12 octobre à 30 s, Sète (SET1) témoin.

On déplace l'antenne du témoin lui-même (son repère déclaré ne change pas), ou celle d'une base,
la surveillance des bases (#248) éteinte pour ne regarder que le témoin. Et on fait varier
**le temps depuis lequel le filtre du témoin tourne** au moment du déplacement : 30 minutes ou
3 heures. Une option locale (non poussée) applique `--deplacer` à l'antenne du témoin dans le
jumeau. Résultats : `resultats/temoin-deplace/` (hors dépôt).

### Résultats

| Réseau | Déplacement | Filtre du témoin depuis | Écart réel au témoin (sans filtre) | Solution fixée du témoin | Retrait de la zone |
| --- | --- | --- | --- | --- | --- |
| simulé | antenne du témoin +6 cm | 3 h | +60 mm | glisse de 6 à 38 mm en 4 h | aucun en 4 h |
| simulé | antenne du témoin +18 cm | 3 h | +190 mm | plus de fixation pendant 1 h 30 | 1 h 36 après |
| simulé | antenne du témoin +50 cm | 3 h | +480 mm | plus de fixation pendant 3 h | 3 h 24 après |
| simulé | base du bord (V4, deux voisines) +20 cm | 3 h | **−117 mm** | fixée, à −2 mm | aucun ; le cœur refuse (règle `PEU`) 37 min après |
| simulé | base à trois voisines (V1) +20 cm | 3 h | −24 mm | — | inutile : le cœur refuse (`PEU`) dès l'époque suivante |
| simulé | antenne du témoin +18 cm, base du bord +20 cm | déplacés avant la première fixation | +190 / −128 mm | fixée à l'écart réel | dès les premières fixations |
| vrai | antenne de Sète +20 cm | 30 min | +186 mm | suit en quelques minutes | **5 min** après |
| vrai | antenne de Sète +20 cm | 3 h | +190 à +250 mm | glisse de 9 à 55 mm en 1 h 30 | **1 h 47** après |
| vrai | antenne de Sète +50 cm | 30 min | +488 mm | plus de fixation pendant 2 h 45 | 2 h 52 après |
| vrai | AGDE +20 cm | 30 min | −129 mm | atteint −110 mm en 30 min | **25 min** après |
| vrai | AGDE +20 cm | 3 h | **−111 mm** | fixée entre −5 et −18 mm | **aucun en 3 h** ; zone servie 274 époques (2 h 17) |

Sans déplacement, vrai réseau 4 h et simulé 9 h : aucun retrait.

### Pourquoi

Le filtre du témoin est celui du rover du banc, en **position constante** (`PosMode::Static` :
la position n'a aucune marche aléatoire). Au bout de quelques heures, sa position est si sûre
qu'un écart nouveau ne peut plus y entrer. Il part ailleurs :
- **un écart modéré** (jusqu'à 15 ou 20 cm, surtout en hauteur) est rangé peu à peu dans le
  retard troposphérique (qui, lui, a une marche aléatoire, `q_ztd`) et dans les ambiguïtés :
  la solution fixée glisse d'un à deux centimètres par demi-heure, et le biais de 5 cm met une
  heure ou plus à apparaître, ou n'apparaît jamais ;
- **un grand écart** (au-delà de 15 à 20 cm) casse la validation des entiers : le témoin ne
  fixe plus. Or une époque flottante ne juge rien (« un rover voit lui-même qu'il n'est pas
  fixé »). La zone n'est retirée qu'une fois le filtre reconvergé, une à trois heures après.

Les deux réponses à la question sont donc vraies, mais pour le **témoin**, pas pour la station
virtuelle : quand la base du bord monte de 20 cm, la station virtuelle est bien fausse de
12 cm ; c'est la solution du témoin qui ne bouge que de quelques millimètres.
(`docs/vrs/essai-repli.md` disait à tort que la station virtuelle ne bougeait que de 4 mm :
corrigé.)

### Simulateur ou vrai réseau

**Vaut aussi sur le vrai réseau** : l'effet de l'âge du filtre. Sur les données du 12 octobre,
le même déplacement est vu en 5 ou 25 minutes par un filtre de 30 minutes, et en 1 h 47 ou
jamais (en 3 h) par un filtre de 3 heures. Or, en service, le témoin tourne depuis des jours.
**Les délais annoncés plus haut (18,5 minutes en direct, 27 à 38 minutes dans le jumeau) ont été
mesurés avec un filtre de 30 minutes : ils sont optimistes.**

**Propre au simulateur** :
- les mesures simulées sont plus propres que les vraies : le cœur y voit (et refuse) dès 20 cm
  le saut d'une base à trois voisines, là où, sur le vrai réseau, il faut 30 cm (tableau
  « Antenne d'AGDE qui monte ») ;
- l'essai du repli démarrait le témoin bien avant le déplacement, comme ici « 3 h » : il était
  dans le cas défavorable. Ce n'est pas un défaut du simulateur, c'est le cas réel en service.

### Ce qui protège aujourd'hui, et le trou

- Une base à **trois voisines** qui saute de plus de 10 cm : la surveillance des bases (#248) la
  met de côté en 2,5 minutes, sans le témoin.
- Au-delà de 30 cm environ : le cœur refuse de lui-même.
- La **mesure sans filtre** (#247) voit l'écart à l'époque même (+60 mm, −117 mm, −111 mm dans
  le tableau). Elle ne juge qu'après trois jours d'apprentissage du site, sur 30 minutes ; son
  jugement n'est pas essayé ici. Elle s'interrompt quand le cœur de vérité refuse lui-même
  (AGDE, filtre de 3 h : plus de mesure sans filtre 15 minutes après).
- **Le trou** : une base du **bord** (deux voisines) qui bouge de 10 à 25 cm, avec un témoin
  dont le filtre tourne depuis longtemps. La zone peut rester servie, fausse d'une dizaine de
  centimètres, pendant des heures (2 h 17 dans le cas « AGDE, 3 h », surveillance des bases
  éteinte). Un rover dont le filtre est jeune, lui, fixe sur cette erreur.

### Pistes (non faites ; décision du propriétaire)

Essai local d'une seule piste, seuils inchangés :
- **Témoin en position libre** (`PosMode::Kinematic`, q = 1e-5 m²/s) : retrait **1 à
  3,5 minutes** après dans les trois cas « 3 h » (AGDE, antenne de Sète, base du bord simulée).
  Mais, sur le vrai réseau sans déplacement, **une fausse alerte** : un biais de +5,0 cm sur
  20 époques à Sète, zone retirée 30 minutes (la solution libre est plus bruitée). À combiner avec le
  biais connu du site (#247) et à mesurer sur les dix jours avant toute décision.
- **Remise à zéro périodique du filtre du témoin** (par exemple toutes les heures, en dehors
  des retraits), pour qu'il reste jeune : non essayée.
- **S'appuyer sur la mesure sans filtre** (#247), qui ne dépend pas de l'âge du filtre : mesurer
  son délai de retrait, une fois le site appris, dans ces mêmes cas.

### Quatre variantes mesurées (19 novembre) : aucune n'est retenue

Décision du propriétaire : mesurer, sans rien changer en service, quatre façons de garder le
témoin attentif, sur les mêmes cas, filtre démarré **3 h avant** le déplacement. Critère :
**zéro fausse alerte d'abord**, puis le délai le plus court. Seuils inchangés.

| Variante | Réglage |
| --- | --- |
| statique | le témoin d'aujourd'hui (référence) |
| sansfiltre | mesure sans filtre de #247 (`--temoin-biais-site`), site appris jour après jour |
| remise60, remise30 | filtre remis à zéro toutes les 60 ou 30 minutes |
| q05, q1, q2 | position en marche aléatoire lente : 0,5, 1 ou 2 cm par racine d'heure |
| libre | position libre (q = 1e-5 m²/s), comme repère |

Les huit tournent côte à côte dans le même jumeau (mêmes stations virtuelles, même témoin),
avec une option locale non poussée (branche `mesure/temoin-deplace`). Résultats :
`resultats/temoin-variantes/` (hors dépôt).

**Fausses alertes : 30 journées sans panne** (Sète, Aix et Marseille témoins, dix jours de
24 h à 30 s). Le témoin d'aujourd'hui retire déjà trois fois (Sète le 279, Marseille le 279 et
le 291 : un biais de 3 à 5 cm, ou trois fixations fausses) ; ces retraits sont vus par
presque toutes les variantes. La dernière colonne compte ceux **en plus** de ces trois.

| Variante | Retraits | En plus du témoin d'aujourd'hui |
| --- | --- | --- |
| statique | 3 | — |
| sansfiltre | 7 | 4 |
| remise60 | 7 | 6 |
| remise30 | 8 | 7 |
| q05 | 6 | 3 |
| q1 | 8 | 5 |
| q2 | 10 | 8 |
| libre | 14 | 13 |

**Délai d'alerte** après le déplacement. Deux passages : déplacement à l'heure pile (11 h, qui
tombe sur une remise à zéro : cas favorable aux variantes « remise ») et à 11 h 20. « Bord » :
base à deux voisines, que la surveillance par les voisines ne peut pas désigner (AGDE quand
Sète est le témoin ; V4 du réseau simulé). Pour « sansfiltre », le réseau simulé n'a pas les
trois jours d'apprentissage : il y juge comme « statique ».

| Cas | statique | sansfiltre | remise60 | remise30 | q05 | q1 | q2 | libre |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Sète +20 cm, 11 h | 107 min | 9 min | 8 min | 8 min | 26 min | 12 min | 8 min | 1 min |
| Sète +20 cm, 11 h 20 | aucun | aucun | 45 min | 18 min | 39 min | 22 min | 21 min | 1 min |
| AGDE +10 cm (bord), 11 h | aucun | 32 min | 13 min | 13 min | 141 min | 96 min | 77 min | 6 min |
| AGDE +10 cm (bord), 11 h 20 | aucun | 70 min | aucun | 98 min | 126 min | 84 min | 59 min | 52 min |
| AGDE +15 cm (bord), 11 h | aucun | 56 min | 10 min | 10 min | 125 min | 58 min | 20 min | 4 min |
| AGDE +15 cm (bord), 11 h 20 | aucun | 32 min | 50 min | 26 min | 105 min | 39 min | 26 min | 18 min |
| AGDE +20 cm (bord), 11 h | aucun | aucun | 19 min | 19 min | 66 min | 54 min | 26 min | 2 min |
| AGDE +20 cm (bord), 11 h 20 | aucun | 21 min | 30 min | 24 min | 48 min | 33 min | 26 min | 5 min |
| AGDE +25 cm (bord), 11 h | aucun | aucun | 106 min | 106 min | 150 min | 134 min | 116 min | 104 min |
| simulé V4 +10 cm (bord), 11 h | aucun | aucun | 15 min | 15 min | 61 min | 34 min | 20 min | 10 min |
| simulé V4 +10 cm (bord), 11 h 20 | aucun | aucun | 49 min | 24 min | 67 min | 33 min | 21 min | 9 min |
| simulé V4 +15 cm, 11 h | 313 min | 313 min | 14 min | 14 min | 140 min | 66 min | 22 min | 6 min |
| simulé V4 +15 cm, 11 h 20 | aucun | aucun | 38 min | 23 min | 117 min | 104 min | 25 min | 4 min |
| simulé V4 +20 cm, 11 h | aucun | aucun | 12 min | 12 min | aucun | aucun | 18 min | 3 min |
| simulé V4 +20 cm, 11 h 20 | aucun | aucun | 16 min | 320 min | aucun | aucun | aucun | 3 min |
| simulé V4 +25 cm, 11 h | aucun | aucun | 24 min | 24 min | aucun | aucun | aucun | 23 min |
| sans déplacement (vrai 6 h, simulé 9 h) | aucun | aucun | aucun | aucun | aucun | aucun | aucun | 1 retrait (vrai) |

« aucun » : pas de retrait dans les 2 h 40 à 3 h observées après le déplacement (5 h dans le
réseau simulé).

Ce que montrent ces mesures :
- **Aucune variante n'a zéro fausse alerte.** Toutes ajoutent des retraits aux trois du témoin
  d'aujourd'hui : 3 au moins (q05), 13 au plus (libre). Selon le critère du propriétaire,
  **aucune n'est retenue et rien n'est codé.**
- Plus la variante est attentive, plus elle ajoute de retraits : « libre » voit tout en
  quelques minutes mais ajoute 13 retraits ; « q05 », la plus sage, reste lente (40 minutes à
  plus de deux heures) et rate le simulé à 20 cm.
- Les remises à zéro dépendent du moment : favorables quand le déplacement tombe juste à une
  remise (8 à 19 min), bien plus lentes sinon (18 à 98 min, ou rien).
- La mesure sans filtre de #247 voit AGDE de 10 à 20 cm en 21 à 70 minutes, mais ni Sète
  (dont l'antenne bouge : sa mesure sans filtre bouge avec elle), ni AGDE à 25 cm (le cœur de
  vérité refuse lui-même), et elle ajoute 4 retraits.
- Les délais varient beaucoup d'un passage à l'autre (même cas, 20 minutes d'écart) : un seul
  passage par cas, à lire comme des ordres de grandeur.

Ce qui reste vrai : une base du **bord** qui bouge de 10 à 25 cm n'est vue par aucun moyen
sans fausse alerte. La décision est au propriétaire : accepter quelques retraits de plus
(lesquels ?), ou chercher ailleurs (un deuxième témoin près de chaque base du bord, ou des
bases du bord gardées par au moins trois liaisons).

## Ce qui reste

- **Seuil de biais** : gardé à 5 cm (décision du propriétaire, 18/11). À Marseille, le biais du
  site se retire avec `--temoin-biais-site` (section précédente).
- Le cœur de vérité double à peu près le calcul du réseau pour le témoin qui a l'option.
- La mesure du témoin doit arriver avant que le service calcule l'époque (c'est le cas dans le
  jumeau) ; sinon cette époque n'a pas de mesure sans filtre.
- Délai de détection d'un biais : 18 à 50 minutes (moyenne sur 20 époques à 30 s). Plus court
  avec moins d'époques, au prix de fausses alertes : à régler avec un vrai flux.
- **Âge du filtre du témoin** : ces délais valent pour un filtre de 30 minutes ; avec un filtre
  de plusieurs heures, un déplacement de 10 à 25 cm peut n'être vu qu'au bout d'une heure ou
  plus, ou pas du tout (section « Face à un vrai déplacement »). Piste à choisir.
- Reprise après une coupure de la machine : le journal du témoin et ses alertes sont écrits en
  ajout et ne sont pas comparés au rattrapage, comme le journal du service.
- En exploitation : choix des bases témoins, alerte au back-office, publication.
- Surveillance des bases par leurs voisines dans le cœur : faite (`bases-deplacees.md`) ; le
  saut de 20 cm d'AGDE est vu par le cœur 2,5 minutes après, sans témoin, dès que la base a
  trois voisines. Le témoin reste la garde des bases qui n'en ont que deux.
