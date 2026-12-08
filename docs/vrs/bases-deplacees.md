# Bases déplacées : le cœur les voit seul

18 novembre 2026. Décision du propriétaire : le cœur réseau doit détecter seul une base dont
l'antenne a bougé. Dans l'essai de la station témoin (#236), l'antenne d'AGDE montée de 20 cm a
donné une heure de station virtuelle fausse de 11 cm, vue seulement par le témoin.

Règle demandée : au moins trois liaisons d'accord, saut de plus de 10 cm, confirmé en
2,5 minutes, base mise de côté avec une alerte, réintégrée après 30 minutes de calme. Nouvelle
position stable : appliquée d'office dans le jumeau seulement ; en exploitation, proposée à
l'administrateur et appliquée après son accord.

## En dix lignes

- Une base qui bouge fausse toutes les corrections de ses triangles, et ses triangles ferment
  toujours : son erreur est la même sur ses deux liaisons de chaque triangle. La fermeture ne la
  voit pas ; la géométrie, si.
- À chaque époque, sur chaque liaison, la variation depuis l'époque précédente de la phase sans
  ionosphère moins la géométrie donne, par moindres carrés, la variation du décalage entre les
  deux bases (est, nord, haut). En 30 s, le retard humide ne bouge pas : la hauteur se lit bien.
  Cette phase ne dépend pas des entiers, que le cœur peut changer au moment du saut.
- **Saut** : au moins trois liaisons de la base voient, à la même époque, plus de 10 cm dans la
  même direction. **Confirmation** 2,5 minutes après : le niveau (variations cumulées) tient, et
  l'ajustement du réseau (`network.rs`) désigne bien cette base.
- **Mise de côté** : alerte, et le service retire les zones (triangles) qui la contiennent, comme
  le fait la station témoin (règle `BASE`). Le cœur continue de suivre ses liaisons.
- **Retour** : saut inverse confirmé. **Réintégration** après 30 minutes de calme.
- **Nouvelle position** : suivie sans coupure et sans retour pendant une heure, la base
  déclarée plus le saut est proposée. Le jumeau l'applique (`NetCore::deplacer_station`) ; le
  service l'écrit dans l'alerte et attend l'administrateur.
- **Suivi perdu** (le cœur a défixé ses liaisons plus de 10 minutes) : on ne sait plus où elle
  est. Elle reste de côté, une alerte le dit, rien n'est proposé : c'est à l'administrateur de
  décider. Des liaisons qui se relisent ne prouvent pas un retour (voir « À 1 Hz »).
- Banc : antenne d'AGDE montée de 20 cm, ou déplacée de 15 cm vers l'est, ou de 12 cm en
  diagonale : **mise de côté 2,5 minutes après**, sans témoin, à 30 s comme à 1 Hz.
- Sans panne, 24 h, trois cibles, dix jours, et les 40 cas RGP : voir « Sans panne ».

## Mesure avant le code

Sonde `gnss-vrs humide --sauts` (#246, branche de mesure) : la variation d'une époque à l'autre,
par liaison, sur les dix jours du banc RGP (10 bases, 455 000 liaisons × époques) et sur
l'antenne d'AGDE montée de 20 cm à 8 h 30 puis redescendue à 9 h 30.

| | Pire bruit, 10 jours sans panne | AGDE 20 cm |
| --- | --- | --- |
| Variation commune à ≥ 3 liaisons, sur l'époque | 13 cm (3D : 16 cm) | 20 cm (retour : 17 cm) |
| Même chose, et marche maintenue 2,5 min | 8 cm (3D : 9 cm) | 18 cm (retour : 13 cm) |

Mesuré directement (sans différence d'époque), le décalage d'une liaison se confond avec le
retard humide : ±10 cm de bruit en hauteur sur 10 minutes. Avec deux liaisons seulement, quatre
fausses alertes en dix jours : la règle des trois liaisons est nécessaire.

## Code

- `gnss-engine/src/bases.rs` : `SurveillanceBases` (variations, saut, confirmation avec
  `network::adjust`, mise de côté, retour, nouvelle position, réintégration), réglages
  `ReglagesBases`.
- `gnss-engine/src/netrtk.rs` : `NetCore::deplacer_station` (nouveau repère, liaisons de la base
  reparties de zéro, compteurs gardés).
- `gnss-vrs` : le service et le jumeau (`repetition/reseau.rs`) surveillent les bases à chaque
  époque, retirent les zones d'une base mise de côté (règle `BASE`), écrivent les alertes dans la
  sortie d'erreur et dans `alertes.csv` ; la preuve (`preuve.rs`) aussi (compteurs
  `alertes_bases` et `ecartees` du JSON).
- Options : `--surveillance-bases non` (l'éteindre), `--bases-position-auto oui|non` (jumeau :
  oui par défaut ; service : non), `--bases-stable-s` et `--bases-calme-s` (durées, à
  raccourcir pour un essai seulement), `--bases-ecartees FICHIER` (liste publiée pour le hub,
  voir plus bas). Banc : `--deplacer-plan STATION:début:est_m:nord_m` (jumeau),
  à côté de `--deplacer STATION:début:montée_m`.

Essais (`bases.rs`) : `une_base_qui_monte_de_vingt_centimetres_est_mise_de_cote_puis_reintegree`,
`un_deplacement_a_plat_est_vu_et_la_nouvelle_position_est_proposee`,
`le_bruit_et_un_saut_d_une_seule_epoque_ne_mettent_rien_de_cote`,
`des_liaisons_defixees_apres_le_saut_retardent_la_confirmation_sans_l_empecher`,
`une_remise_a_zero_apres_le_saut_n_efface_pas_ce_qui_a_ete_vu`,
`suivi_perdu_la_base_reste_de_cote_et_l_alerte_le_dit`,
`le_suivi_d_une_liaison_enjambe_un_trou_court_pas_un_long`,
`une_constellation_d_un_seul_satellite_est_laissee_de_cote`,
`a_un_hertz_la_marche_confirmee_est_jugee_a_six_centimetres`,
`la_variation_retrouve_le_deplacement_et_ignore_l_horloge` ;
`deplacer_une_base_relance_ses_liaisons_seulement` (`netrtk.rs`) ;
`un_deplacement_a_plat_raccourcit_selon_l_azimut` (`temoin.rs`) ;
`une_demande_dans_la_zone_d_une_base_mise_de_cote_recoit_la_regle_base`,
`les_durees_de_la_surveillance_des_bases_se_reglent` (`repetition/reseau.rs`).

## Bases déplacées (jumeau, 12 octobre, 8 h – 14 h, sans témoin)

La cible du jumeau est MARS : AGDE garde ses trois voisines (SET1, MTP2, STMR).

| Essai | Mise de côté | Ensuite |
| --- | --- | --- |
| AGDE +20 cm à 8 h 30, redescendue à 9 h 30 | 8 h 32 min 30 (saut lu : +222 mm en hauteur) | revenue à 9 h 32 min 30, réintégrée dès que ses trois liaisons se relisent |
| AGDE +20 cm à 8 h 30, restée | 8 h 32 min 30 | nouvelle position à 9 h 30 (+222 mm), appliquée, réintégrée à 10 h |
| AGDE 15 cm vers l'est à 8 h 30, revenue à 9 h 20 | 8 h 32 min 30 (+146 mm est, 6 mm nord) | suivi perdu : reste de côté, alerte |
| AGDE 15 cm vers l'est à 8 h 30, restée | 8 h 32 min 30 | suivi perdu : reste de côté, alerte |
| AGDE 8,5 cm est + 8,5 cm nord (12 cm) à 8 h 30, revenue à 9 h 30 | 8 h 32 min 30 (+84 est, +90 nord, +15 haut) | suivi perdu : reste de côté, alerte |
| AGDE 7 cm est + 7 cm nord (9,9 cm) | non vue | sous le seuil de 10 cm |
| SET1 cible (AGDE n'a plus que deux voisines) | non vue | il faut trois liaisons : le témoin reste la garde |

Ce que montrent ces essais :
- le saut est vu à l'époque même ; la mise de côté tombe 2,5 minutes après, quel que soit le
  sens du déplacement ;
- en hauteur, le cœur garde ses liaisons : le retour et la nouvelle position se lisent ;
- à plat, le cœur défixe les liaisons de la base déplacée : la confirmation attend qu'elles se
  relisent (au plus 10 minutes), puis le suivi se perd. La base reste de côté et l'alerte le
  dit. Avant le 18 novembre au soir, des liaisons relues dix minutes valaient « revenue » :
  c'était faux à 1 Hz (ci-dessous), la règle est retirée aux deux cadences ;
- la position proposée est le saut confirmé : à 2 cm près en hauteur dans l'essai (+222 mm pour
  +200 mm). Le cumul des variations, lui, dérive sur une heure (+427 mm) : il ne sert qu'à
  savoir si le suivi tient.

## À 1 Hz (12 octobre, 8 h – 10 h, 9 bases : les seules heures à 1 Hz téléchargées)

Jumeau à 1 Hz, cibles SET1, AXPV et MARS.

| | 30 s (dix jours) | 1 Hz (deux heures) |
| --- | --- | --- |
| Pire bruit, variation commune à ≥ 3 liaisons, sur l'époque | 13 cm | 7 cm |
| Pire bruit de la marche confirmée 2,5 min après | 9 cm | 4 cm |

Deux réglages changent à 1 Hz (époques au plus toutes les 5 s) ; le saut reste à 10 cm :
- **marche confirmée jugée à 6 cm** au lieu de 10 : la moyenne porte sur 150 époques au lieu de
  5, son bruit ne dépasse pas 4 cm, et un retour de 12 cm n'était lu que 9 cm ;
- **une mesure de plus que d'inconnues suffit** au lieu de deux, et une constellation qui n'a
  qu'un satellite est laissée de côté : juste après un saut à plat, la liaison AGDE–STMR n'a
  plus que cinq satellites GPS et un Galileo, et la confirmation attendait en vain. À 30 s,
  cette marge réduite donnait de fausses mises de côté : elle y reste de deux.

| Essai à 1 Hz (AGDE, à 8 h 30, cible MARS) | Mise de côté | Ensuite |
| --- | --- | --- |
| Sans panne, trois cibles | aucune | |
| +12 cm en hauteur, redescendue à 9 h 30 | 8 h 32 min 30 (+144 mm lus) | revenue à 9 h 32 min 30 |
| +12 cm en hauteur, restée | 8 h 32 min 30 | nouvelle position (+144 mm) à 9 h 30 |
| 12 cm vers l'est, revenue ou restée | 8 h 32 min 30 (+113 mm est) | suivi perdu : reste de côté, alerte |
| 12 cm en diagonale, revenue ou restée | 8 h 32 min 30 (+85 est, +89 nord) | suivi perdu : reste de côté, alerte |
| 9,9 cm en diagonale | non vue | sous le seuil |

Ce que le 1 Hz a montré de plus :
- **le cœur refixe les liaisons d'une base restée déplacée de 12 cm à plat.** Avec l'ancienne
  règle, elle était déclarée « revenue » dix minutes après, puis réintégrée, à tort. D'où la
  règle prudente : suivi perdu, la base reste de côté ;
- **piste essayée et retirée : suivre la phase brute** (tous les satellites mesurés, fixés ou
  non), pour ne plus dépendre des entiers du cœur. À 1 Hz elle voyait les retours à plat et
  proposait les nouvelles positions. À 30 s elle n'est pas prête : sur les 30 journées sans
  panne, EXL2 et STMR donnaient de fausses mises de côté (sauts de 15 cm à 1 m communs à leurs
  liaisons, cause non établie : peut-être l'horloge de leur récepteur), et le suivi se coupait
  quand la référence vieillissait. À reprendre à part, avec ses propres mesures.

Limite : deux heures seulement à 1 Hz. « Zéro fausse alerte » y est vrai, mais sur 7 200
époques par cible, contre dix jours à 30 s.

## Sans panne

- **Jumeau 24 h, trois cibles (SET1, AXPV, MARS), dix jours** (30 journées) : **aucune base mise
  de côté**.
- **RGP 40 cas** (`gnss-vrs preuve --reseau rgp`, dix jours), même moteur avec et sans la
  surveillance : identiques, 40 cas servis, 18 781 époques servies, 15 144 fixées,
  **0 fausse fixation**, 0 alerte de base.

Moteur de ces essais : celui de cette branche plus #219, #220 et #223.

## Ce qui reste

- **1 Hz** : seuils mesurés sur **deux heures seulement** (12 octobre, 8 h – 10 h, les seules
  heures à 1 Hz téléchargées). À confirmer sur des journées entières : voir ci-dessous.
- **Suivi perdu après un déplacement à plat** : la base reste de côté jusqu'à la décision de
  l'administrateur. Le suivi sur la phase brute le lèverait (voir « À 1 Hz »).
- **Accord de l'administrateur** : le service écrit la position proposée dans l'alerte ; le
  bouton qui l'applique, ou qui remet en service une base au suivi perdu, est à faire au
  back-office du hub. D'ici là, une base de côté ne revient qu'à la relance du service.
- **Bases à deux liaisons** (bord du réseau, ou réseau amputé) : désignables avec une liaison de
  surveillance seulement (section « Bases du bord »), à partir de 20 cm sur le vrai réseau,
  15 cm dans le réseau simulé ; en dessous, le témoin reste leur garde.
- **Dérive lente** (quelques millimètres par jour) : ce n'est pas un saut ; c'est l'ajustement
  quotidien du réseau (`network.rs`) qui la verra.

## Base mise de côté : plus jamais « la plus proche » (18 novembre au soir)

Défaut relevé à la relecture de #248 : pendant qu'une base était de côté, le caster pouvait
encore la servir comme base la plus proche (`NEAR`, et repli de la station virtuelle). Il ne
savait pas qu'elle avait bougé.

- **Le service publie la liste.** `gnss-vrs repetition reseau --bases-ecartees FICHIER` écrit
  le nom des bases mises de côté, un par ligne, à chaque changement (fichier provisoire puis
  renommage : jamais de liste à moitié écrite). Vide au départ du service.
- **Le hub marque ces bases.** Réglage `VRS_BASES_ECARTEES` (le chemin du même fichier, dans
  un dossier partagé ; non réglé par défaut : rien n'est lu). À chaque tour de son poller
  (une minute), le hub relit la liste et écrit `no-near` sur la ligne de ces bases dans la
  table du caster (`castercfg::mark_set_aside`), puis fait recharger le caster.
- **Le caster les écarte du choix.** C'est son patch 0006, déjà en place : une ligne
  `no-near` n'est jamais choisie comme base la plus proche. La base reste listée et servie à
  qui la demande par son nom.
- **Le caster quitte une base marquée (patch 0017, nouveau).** L'essai de bout en bout a montré
  que le 0006 ne suffisait pas : un rover déjà servi par la base y restait, parce que le caster
  garde la base courante tant qu'elle est en ligne et la plus proche. Le patch ajoute une
  condition : la base courante doit encore être éligible. Une dizaine de lignes dans
  `ntripsrv.c`, loin de celles que modifient #199, #210 et #244.
- **Retour** : la base réintégrée sort de la liste, le hub retire la marque au tour suivant.

Essais :
- `les_bases_mises_de_cote_sont_publiees_pour_le_hub` (`repetition/reseau.rs`) ;
- `base_mise_de_cote_par_le_vrs_marquee_no_near` (`hub/src/castercfg.rs`) ;
- `test_keep_current_base` (essais unitaires du caster, `tests.c`) ;
- de bout en bout, vrai caster : `scripts/e2e-repli-vrs.sh` (PR de l'essai du repli). Un rover
  sur `NEAR`, à 0,9 km de la base V4, est servi par V4. V4 monte de 20 cm : mise de côté.
  **Avec le caster d'avant, l'essai échoue** (le rover reste servi par V4) ; **avec le patch
  0017, il passe** (rover servi par V2 trois à cinq secondes après la mise de côté, de nouveau par V4
  après sa réintégration).

Limites :
- **Délais.** Hub : jusqu'à une minute (le tour du poller) entre la mise de côté et la marque.
  Caster : il ne recalcule la base d'un rover immobile que toutes les deux minutes (dix
  secondes pour un rover qui avance ; un rover replié depuis la station virtuelle est recalculé
  à chaque nouvel essai de celle-ci, une minute). Au pire : trois minutes après la mise de
  côté, qui tombe elle-même 2,5 minutes après le saut. Dans l'essai de bout en bout, le rôle
  du hub est tenu par le script, à la seconde.
- **La lecture par le hub n'est pas essayée de bout en bout** : la fonction qui marque la
  table l'est (essai ci-dessus), les trois lignes qui lisent le fichier à chaque tour du
  poller ne le sont pas (il faudrait la base de données de `scripts/e2e.sh`).
- **Service arrêté** : la liste reste telle quelle, la base reste écartée du choix. **Service
  relancé** : il repart sans rien savoir, la liste est vidée (comme les zones retirées :
  c'est la limite déjà notée, tant que l'état n'est pas gardé d'une relance à l'autre).
- **Base demandée par son nom** : toujours servie. Un rover qui la choisit lui-même n'est pas
  protégé.
- Le service VRS n'est pas encore branché au hub en service réel (rien sur le serveur d'essai) : le
  réglage est prêt, le dossier partagé reste à déclarer dans `docker-compose.yml` le jour du
  déploiement.

## Mesure à 1 Hz sur des journées entières (préparée, à lancer après le 18 décembre)

Décision du propriétaire (18/11) : l'échantillon à 1 Hz ne fait que deux heures ; la mesure sur
des journées entières se fera **après la fin de l'endurance (18/12)**, à partir des RINEX à 1 Hz
**de nos bases**, archivés par le hub. Rien n'est lancé ni téléchargé d'ici là.

Ce qui est prêt (PR de l'essai du repli, qui apporte `--simule`) :

- `bench/vrs/repetition/bases-1hz-journees.sh SORTIE TRANCHE…` : le jumeau, base par base
  retirée tour à tour, sans panne puis avec une antenne déplacée de 12 cm (hauteur, est,
  diagonale) et de 9,9 cm ; un conteneur à la fois, mémoire limitée, il attend que Docker soit
  libre (un agent compris) ; `bilan.csv` à la fin, et le nombre de passages sans panne qui ont mis
  une base de côté (attendu : 0).
- Chaque tranche est un dossier de **deux heures** (une journée à 1 Hz ne tient pas en mémoire
  d'un bloc ; douze tranches par jour) : un `<BASE>.obs` par base (export RINEX du hub, page
  RINEX d'une base ou `GET /bases/<base>/rinex`), `brdc.nav` de la même période, et
  `coordonnees.csv` (`station,x,y,z` : la position déclarée de chaque base au hub).
- `--atx igs20.atx` (variable `ATX`) pour calibrer les vraies antennes.

À vérifier le jour venu, avant de lancer :
- **Au moins cinq bases** dans les exports, dont une qui garde trois voisines (condition de la
  surveillance) ; avec nos bases actuelles, ce n'est peut-être pas le cas : il faudra ajouter
  des stations publiques à 1 Hz (téléchargement, accord à demander) ;
- l'en-tête des RINEX exportés nomme bien l'antenne et sa hauteur ;
- l'accord du propriétaire pour sortir ces fichiers du hub (le serveur d'essai) vers le PC.

## Bases du bord : des liaisons de surveillance seulement (19 novembre)

Décision du propriétaire (19/11) : pour chaque base qui a moins de trois voisines, ajouter des
liaisons **de surveillance seulement** vers des stations plus lointaines, pour que la règle
« trois liaisons d'accord, saut de plus de 10 cm » puisse la désigner. Ces liaisons ne servent
**jamais** à ce qui est servi aux rovers.

### Comment

- `NetConfig::surveillance_links` (paires de bases) : des liaisons ajoutées après le maillage,
  traitées comme les autres (entiers, variations), mais dans **aucun triangle**. Or la station
  virtuelle ne se calcule qu'à partir des triangles : ce qui est servi ne change pas. Aucune
  longueur maximale.
- `NetConfig::surveillance_only` (noms de stations) : des stations hors du maillage, qui ne
  servent qu'à ces liaisons (par exemple une station publique lointaine).
- Service et jumeau : `--liaisons-surveillance AGDE-PALI,…` et `--stations-surveillance NOM,…`
  (noms courts, quatre lettres). Le service écrit chaque liaison ajoutée au démarrage.
- Essais : `une_liaison_de_surveillance_ne_change_pas_le_maillage` (`netrtk.rs` : mêmes
  triangles, même maillage, la liaison ajoutée n'est dans aucun triangle, la base du bord passe
  à trois liaisons) et `les_liaisons_de_surveillance_se_lisent` (`repetition/reseau.rs`).

### Stations utilisées

Quand Sète est la cible, AGDE n'a que deux voisines : MTP2 (50 km) et STMR (79 km). Aucune autre
station du banc n'est entre 40 et 80 km d'AGDE : la plus proche ensuite est PALI (109 km).

Décision du propriétaire (19/11) : télécharger des stations publiques du RGP à 40 – 80 km
d'AGDE, pour les seules journées du banc. D'après le SINEX quotidien du RGP, les candidates sont
NARB (Narbonne, 42 km), PARD (Pardailhan, 54 km), YSCN (55 km), LEZI (56 km) et HOLA (77 km) ;
MNTP est à côté de MTP2. Sur le serveur de l'IGN, **NARB n'est pas publiée en fichiers
journaliers à 30 s** (dix réponses 404) ; **PARD l'est** : c'est la plus courte disponible.

- **Source** : serveur du Réseau GNSS Permanent de l'IGN,
  `https://rgpdata.ign.fr/pub/data_v3/AAAA/JJJ/data_30/` (fichiers
  `PARD00FRA_R_AAAAJJJ0000_01D_30S_MO.crx.gz`), téléchargés le 19/11/2026 par
  `bench/vrs/telecharger_bord.py`.
- **Licence** : « Les données et les produits disponibles sur les serveurs du Réseau GNSS
  Permanent (RGP) sont diffusés sous Licence Ouverte » (mentions légales du RGP,
  `https://rgp.ign.fr/INFORMATIONS/mentions_legales.php`, consultées le 19/11/2026). Mention de
  la source : IGN, Réseau GNSS Permanent.
- **Téléchargement** : les dix journées du banc seulement (dont le 12 octobre), un fichier à la
  fois, 30 s au moins entre deux demandes, arrêt prévu à la première réponse 403 ou 429 (il n'y
  en a eu aucune). Dix fichiers PARD de 2,4 Mo ; pour NARB, dix demandes refusées en 404, plus
  une demande de la liste du jour 285 pour trouver ce qui est publié. Jamais RESIF.
- PARD : récepteur Trimble NetR9, antenne TRM41249.00 TZGD. Elle n'entre pas dans le maillage
  (`--stations-surveillance PARD`, réseau de banc `rgp-bord`).

Dans le réseau simulé, deux stations de surveillance seulement ont été ajoutées à 50 et 68 km de
la base du bord V4.

### Résultats

Déplacement de l'antenne en hauteur, à 11 h (vrai réseau, 12 octobre, cible Sète) ou 3 h après
le début (simulé) ; délai jusqu'à la mise de côté.

| Base du bord | Liaisons de surveillance | 10 cm | 15 cm | 20 cm | 25 cm |
| --- | --- | --- | --- | --- | --- |
| AGDE (vrai) | aucune | non vue | non vue | non vue | non vue |
| AGDE (vrai) | **AGDE–PARD (54 km)** | non vue | non vue | **2,5 min** (+195 mm lus) | **2,5 min** (+243 mm), puis suivi perdu |
| AGDE (vrai) | AGDE–PALI (109 km) | non vue | non vue | 2,5 min (+217 mm) | 2,5 min (+247 mm), puis suivi perdu |
| AGDE (vrai) | AGDE–PALI et AGDE–MARS (153 km) | non vue | non vue | 2,5 min | 2,5 min, puis suivi perdu |
| V4 (simulé) | aucune | non vue | non vue | non vue | non vue |
| V4 (simulé) | V4–LOI1 (50 km) | non vue | **2,8 min** (+175 mm lus) | **2,8 min** | **2,8 min** |
| V4 (simulé) | V4–LOI1 et V4–LOI2 (68 km) | non vue | 2,8 min | 2,8 min | 2,8 min |

**Fausses alertes** :
- **30 journées sans panne** (Sète, Aix et Marseille cibles, dix jours de 24 h à 30 s), avec
  AGDE–PARD : **aucune base mise de côté** ; avec AGDE–PALI : aucune non plus ;
- vrai réseau 6 h sans déplacement, avec AGDE–PARD ; avec AGDE–PALI et AGDE–MARS : aucune ;
- réseau simulé 9 h sans déplacement, avec les deux liaisons : aucune.

**Liaison retenue : AGDE–PARD (54 km)**, la plus courte qui donne zéro fausse alerte.

### Ce que cela veut dire

- Une base du bord devient **désignable** : en 2,5 minutes, comme une base à trois voisines,
  sans aucune fausse alerte sur les 30 journées.
- **10 cm n'est jamais vu** (seuil du saut à 10 cm : le cas limite, comme 9,9 cm plus haut).
- **15 cm n'est pas vu sur le vrai réseau**, ni avec la liaison de 54 km ni avec celle de
  109 km ; il l'est dans le simulé (liaison de 50 km). Cause : voir « Pourquoi 15 cm n'est pas
  vu » ci-dessous.
- Une deuxième liaison longue ne change rien ici.
- À 25 cm sur le vrai réseau, le suivi se perd ensuite (comme pour les déplacements à plat) :
  la base reste de côté, l'administrateur décide.

### Pourquoi 15 cm n'est pas vu (sonde du 19 novembre)

Jumeau du 12 octobre, cible Sète, antenne d'AGDE montée de 15 cm à 11 h 00 min 00, avec une
sonde locale (branche `mesure/quinze-cm`, jamais proposée) qui écrit à chaque époque la
variation lue sur chaque liaison d'AGDE (est / nord / haut, mm, orientée vers AGDE) et l'étape
de la règle. Avec AGDE–PARD :

| Heure | MTP2 (50 km) | STMR (79 km) | PARD (54 km) | > 10 cm | Étape |
| --- | --- | --- | --- | --- | --- |
| 10 h 59 min 30 | −9 / −3 / +1 | −11 / +2 / −23 | +12 / −3 / +38 | 0 | normale |
| **11 h 00 min 00** | −12 / −2 / **+126** | +4 / +10 / **+133** | −9 / +1 / **+111** | **3** | saut vu, accord des 3 liaisons (+126 mm en hauteur) : suspecte |
| 11 h 00 min 30 | +8 / +4 / −7 | −1 / −4 / −32 | +2 / +2 / +7 | 0 | suspecte |
| 11 h 01 min 00 | −8 / −15 / −14 | +2 / +0 / +15 | +9 / −2 / +32 | 0 | suspecte |
| 11 h 01 min 30 | +12 / +4 / +33 | −5 / −7 / −34 | −6 / +5 / −42 | 0 | suspecte |
| 11 h 02 min 00 | −15 / −17 / +27 | +4 / +2 / +18 | +6 / +3 / −3 | 0 | suspecte |
| 11 h 02 min 30 | −14 / −6 / −16 | −9 / −5 / −3 | −4 / −11 / +34 | 0 | **confirmation : marches +159, +98, +151 mm en hauteur** |
| 11 h 03 min 00 | +14 / +11 / +30 | +3 / +1 / +45 | +11 / +0 / +24 | 0 | normale : le saut est oublié |

- **Étape qui échoue : la confirmation à 2,5 min.** La marche d'AGDE–STMR vaut 98 mm, sous les
  100 mm demandés ; l'ajustement du réseau n'est même pas consulté.
- Avec AGDE–PALI, tout est pareil : marches +159 (MTP2), **+98 (STMR)**, +173 (PALI) mm, échec
  au même endroit. Sans liaison de surveillance, AGDE n'a que deux liaisons lues : il n'y a pas
  d'accord à trois.
- À 20 cm (même passage) : marches +226, +144, +195 mm, accord, l'ajustement désigne AGDE seule
  (192 mm, les autres bases sous 21 mm) : mise de côté.

**Conclusion.**
1. À 15 cm, le saut est vu à l'époque même, sur les trois liaisons d'AGDE (+111 à +133 mm).
2. Il échoue à la confirmation à 2,5 min : la marche d'AGDE–STMR (79 km, liaison du maillage) ne vaut que 98 mm pour 100 mm demandés.
3. Sur cette liaison, le bruit d'une époque à 30 s (±3 cm) lui retire environ 5 cm (de même à 20 cm : 144 mm lus) ; c'est dans le bruit de la marche mesuré sur les dix jours (jusqu'à 9 cm).
4. La liaison de surveillance n'y est pour rien (PARD lit +151 mm, PALI +173 mm) ; sa longueur non plus.
5. Le seuil de 10 cm laisse donc peu de marge à 15 cm sur le vrai réseau à 30 s ; aucun seuil n'est changé ici (décision du propriétaire).

### Limites

- Une seule base du bord réelle (AGDE), une seule journée de déplacements (le 12 octobre), un
  seul passage par cas.
- Le choix des liaisons est manuel (option du service) ; rien ne les propose seul.
- En service, la station publique doit arriver en temps réel au hub (flux NTRIP de l'IGN ou
  autre) : rien de cela n'est fait ; ici, ce sont des fichiers d'archive.
