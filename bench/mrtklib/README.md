# Banc gnss-engine / MRTKLIB

Le moteur GNSS du projet (`crates/gnss-engine`, servi par `gnss-ppp`) a été validé surtout en boucle
fermée sur son propre simulateur. Ce banc traite **les mêmes fichiers réels** avec `gnss-ppp` et avec
[MRTKLIB](https://github.com/h-shiono/MRTKLIB) (BSD-2, v0.7.17 épinglée dans `Dockerfile`, différente de la v0.7.19 du service `vbsd` ;
voir `THIRD_PARTY.md`), puis compare
les deux solutions entre elles et à une **référence externe** calculée par un troisième logiciel
(Bernese pour le GSI, combinaison IGS).

Protocole, seuils et résultats : [`docs/validation/moteur-vs-mrtklib.md`](../../docs/validation/moteur-vs-mrtklib.md).

## Fichiers

| Fichier | Rôle |
| --- | --- |
| `ppp.sh` | PPP statique d'un même RINEX par les deux moteurs, puis `compare.py` |
| `compare.py` | taux de fixation, convergence, écart à la référence (moyenne finale), écart entre moteurs ; code de sortie 1 si un seuil est dépassé |
| `jeux/geonet-3034.sh` | jeu 1, sans téléchargement : GEONET 3034, 2 h, données et produits fournis par MRTKLIB |
| `jeux/igs.sh` | jeu 2, avec Internet : une station IGS, un jour, produits CODE finaux, référence SINEX IGS |
| `jeux/base-nulle-54.sh` | jeu 3 : ligne de base nulle du banc de la station d'essai (récepteurs sur la même antenne), flux lus sur le caster en lecture seule |
| `jeux/lignes-de-base.sh` | jeu 4, avec Internet : lignes de base réelles de 1 à 140 km entre stations RGP / EPN (chantier C-4, étape 1) |
| `jeux/lignes-de-base.json` | catalogue du jeu 4 : paires, jours, adresses de téléchargement |
| `jeux/lignes-de-base-simule.sh` | essai hors ligne du jeu 4 : une paire simulée par `gnss-sim` (reproductible), les deux vrais moteurs, GPS seul, Galileo seul et les deux ; échoue si gnss-engine fixe faux ou tard. Second argument `network` : la même paire sortie de `gnss-sim network`, sous une atmosphère commune qui varie avec le lieu ([`bench/reseau`](../reseau/README.md)) |
| `lignes_de_base.py` | le jeu 4 lui-même : téléchargement, vérification des stations, calcul, tableaux par distance, carte de densité (`distances`) |
| `rtcm1005.py` | position d'une base (1005/1006) dans un enregistrement RTCM |
| `test_banc.py`, `test_lignes_de_base.py` | essais des scripts, sans moteur ni réseau : `python3 -m unittest discover -s bench/mrtklib -p "test_*.py"` |
| `Dockerfile` | les deux moteurs, `gnss-sim` et les scripts dans une image |

## Lancer

Avec Docker (PC, le serveur d'essai), depuis la racine du dépôt :

```bash
docker build -f bench/mrtklib/Dockerfile -t rtkc-banc-mrtklib .
docker run --rm -v "$PWD/resultats:/resultats" rtkc-banc-mrtklib jeux/geonet-3034.sh /resultats/geonet-3034
docker run --rm -v "$PWD/resultats:/resultats" -e WORK=/resultats/igs-zim2 rtkc-banc-mrtklib jeux/igs.sh ZIM200CHE 2026 021
```

Sans Docker : `GNSS_PPP=…/gnss-ppp MRTK=…/mrtk MRTKLIB_SRC=…/MRTKLIB bench/mrtklib/jeux/geonet-3034.sh`.

Chaque essai écrit dans son dossier : `gnss.csv`, `gnss.json`, `mrtk.pos`, `mrtk.toml`, `resultat.json`,
`resultat.md`.

## Points d'attention

- **MRTKLIB a besoin de `-ts` et `-te`.** Sans borne de fin, sur le jeu GEONET, il ne fixe aucune
  ambiguïté (son choix automatique des signaux porte sur tout le fichier). `ppp.sh` passe toujours les deux.
- Les OSB.BIA officiels de CODE contiennent du Latin-1 (« Jäggi ») : `gnss-ppp` les lit depuis le
  lot 1 (`textfile::read_lossy`) ; avant, il les refusait.
- **Jeux 2 et 3 non encore exécutés** : les URL de `jeux/igs.sh` et l'image Docker sont à confirmer au premier
  essai (le bac à sable où le banc a été écrit n'a pas accès aux serveurs IGS ni à Docker).

## Jeu 4 : lignes de base réelles (chantier C-4, étape 1)

But : savoir si le calcul RTK du moteur (`gnss_engine::baseline`, servi par `gnss-ppp ppk`) tient sur
de **vraies** lignes de base, avant de construire le RTK réseau dessus
([`docs/rtk-reseau.md`](../../docs/rtk-reseau.md), § 6 et § 7). Jusqu'ici il n'avait été éprouvé
qu'au simulateur (12 km) et sur la ligne de base nulle de la station d'essai. **Ce jeu ne change pas le moteur** : il
mesure. La décision D1 (« le moteur est-il assez sain ? ») se prendra sur ses tableaux.

**État : écrit et essayé hors ligne, pas encore lancé sur de vraies données** (le bac à sable où il a
été écrit n'atteint pas les archives GNSS). Le premier passage réel reste à faire depuis le PC.

### Ce que le jeu fait

Pour chaque paire de stations (base → rover) du catalogue, chaque jour, en GPS seul, Galileo seul puis
les deux, en mode statique puis cinématique :

1. il télécharge les fichiers RINEX 3 à 30 s des deux stations, les éphémérides radiodiffusées,
   l'ANTEX `igs20` et les coordonnées publiées (SINEX hebdomadaire de l'EPN ; pour une station que
   l'EPN n'a pas, SINEX journalier de l'IGS ou, à défaut, de CODE) ;
2. il **vérifie** chaque station et écrit `preparation.md` (voir « À vérifier ») ;
3. il découpe le jour en sessions de 2 h, chacune avec un départ à froid, et lance sur chaque session
   `gnss-ppp ppk --base-obs … --rover-obs …` et `mrtk post` (RTK), avec les mêmes fichiers, le même
   masque (15°) et la même position publiée de la base ;
4. il compare chaque position à la position **publiée** du rover et range les mesures par distance
   dans `resultat.md` et `resultat.json`.

| Mesure | Définition |
| --- | --- |
| Taux de fixation | époques fixées ÷ époques communes aux deux fichiers (une époque sans position compte comme non fixée : le dénominateur est le même pour les deux moteurs) |
| Fausses fixations | époques **déclarées fixées** à plus de 5 cm en plan ou 10 cm en hauteur de la position publiée (`--seuil-h`, `--seuil-v`) |
| Première fixation | délai entre la première époque de la session et la première époque fixée : médiane et maximum sur les sessions ; nombre de sessions jamais fixées, et de sessions dont la première fixation était fausse |
| Biais plan / hauteur | médiane des écarts des époques fixées (insensible à quelques fausses fixations) |
| Dispersion plan / hauteur | écart-type robuste autour de cette médiane |
| Max plan / hauteur | pire écart d'une époque fixée |

Réglages des moteurs :

- **gnss-engine** : `gnss-ppp ppk` lit maintenant deux RINEX (`--base-obs`, `--rover-obs`, `--nav`,
  `--atx`, `--systems`, `--elev`, `--start`, `--end`). `--q 0` en statique ; `--q 1500` en cinématique
  (position libre à chaque époque). Les hauteurs d'antenne viennent des en-têtes RINEX : la base est
  prise à son repère publié, le rover est rendu à son repère. Les calibrations ANTEX ne sont appliquées
  que si **les deux** antennes sont connues ; un radôme non calibré prend la calibration du même type
  sans radôme (signalé).
- **MRTKLIB** : `conf/benchmark/rtk.toml` (fix-and-hold), adaptée par `conf_mrtk` : statique ou
  cinématique sans dynamique, trois fréquences choisies par MRTKLIB (`frequency = "l1+2+3"` au lieu de
  signaux imposés, qui excluraient un récepteur suivant une autre variante), pas de masque de rapport
  signal sur bruit (gnss-engine n'en a pas), antennes et hauteurs lues dans les en-têtes (`type = "*"`).
  Atmosphère selon la distance : sous 20 km, Klobuchar et Saastamoinen (profil « courte ») ; au-delà,
  ionosphère et troposphère estimées (profil « longue », `--seuil-long-km`, `--profil-mrtk`).
- Éphémérides **radiodiffusées** pour les deux, comme le RTK du hub en temps réel.

### Paires et jours choisis

Critère : des stations **à la fois dans le RGP et dans l'EPN**. Leurs coordonnées sont publiées chaque
semaine dans le SINEX combiné de l'EPN, en ITRF2020 à la date des mesures (le repère des
éphémérides), au millimètre près, par un calcul indépendant de nos deux moteurs. Leurs fichiers
sont sur l'archive BKG, dont les adresses ont déjà servi au jeu 2. Une station du RGP hors EPN n'a pas
de coordonnées dans ce SINEX : ses coordonnées RGF93 des fiches de l'IGN sont dans un autre repère,
qui tourne lentement par rapport à l'ITRF2020 (jusqu'à ≈ 15 mm d'écart sur une ligne de 100 km) ; il
faut donc les fournir converties (voir plus bas).

| Classe | Paire | Distance attendue | Où | Pourquoi |
| --- | --- | --- | --- | --- |
| contrôle | TLSE → TLSG | ≈ 1,3 km | Toulouse | à 1 km tout doit tomber au millimètre : un écart vient du banc (antenne, hauteur, coordonnées), pas de la distance |
| 10 km | TLSE → TLMF | ≈ 9 km | Toulouse | |
| 30 km | MARS → AXPV | ≈ 24 km | Marseille → Aix-en-Provence | la paire EPN la plus proche d'Avignon et de Nîmes (65 à 85 km) |
| 30 km | NICA → GRAS | ≈ 25 km, 1 100 m de dénivelé | Nice → plateau de Calern | cas difficile voulu : la troposphère diffère beaucoup aux deux bouts ; il éprouve la hauteur |
| 60 km | LROC → CHIZ | ≈ 63 km | La Rochelle → Chizé | aucune paire EPN à 60 km trouvée dans le Sud |
| 100 km | SJDV → PUYV | ≈ 112 km | Lyon → Le Puy-en-Velay | |
| 100 km | MARS → GRAS | ≈ 137 km, 1 250 m de dénivelé | Marseille → Calern | au-delà de la cible : montre la tendance |

Stations, distances et dénivelés sont donnés **de mémoire** (aucun accès aux archives à la
rédaction) : le premier passage les confirme ou les corrige (section suivante). Le banc calcule la
vraie distance sur les coordonnées publiées.

Jours : **2026-285** (lundi 12/10/2026) et **2026-299** (lundi 26/10/2026, le jour du banc IGS du
jeu 2, pour recouper avec ses résultats PPP). Deux jours à deux semaines d'écart, assez anciens pour
que les SINEX hebdomadaires soient publiés (sinon le jeu prend celui d'une semaine précédente : une
station bouge de moins de 1 mm par semaine).

**Limite assumée.** Seule MARS → AXPV est en Provence. Autour d'Avignon et de Nîmes, où sont les bases
d'essai Centipède, les stations du RGP ne sont pas dans l'EPN. Le catalogue liste des **remplaçantes**
(`"remplacantes"`), calculées seulement si on les nomme (`--paire AXPV-CHRN`) : d'autres paires EPN au
cas où une station manque, et quatre paires régionales autour de Châteaurenard (CHRN, ≈ 9 km
d'Avignon), Saint-Michel-l'Observatoire (MICH) et Montpellier (MTPL). Ces trois codes sont donnés
**de mémoire** : à confirmer, et leurs coordonnées publiées sont à fournir (`--snx FICHIER` si l'IGN
publie un SINEX du RGP, ou `--coordonnees FICHIER.csv` avec des lignes `station,x,y,z` en ITRF2020 à
la date des mesures). Le moteur sait passer du RGF93 à l'ITRF2020 (`gnss_engine::frames`), mais
aucune commande ne le propose encore pour une liste de coordonnées : à ajouter si ces stations sont
retenues.

Autre limite : ce sont des récepteurs géodésiques à 30 s. Le jeu juge le calcul entre bases ; pour
juger un rover (et un vrai délai de première fixation) il faudra du 1 Hz, et pour les UM980, F9P et
mosaic du réseau, des enregistrements Centipède.

### À vérifier au premier passage

Le catalogue a été écrit **sans accès aux archives**. `preparation.md` le dit pour chaque jour ; rien
n'est calculé pour une paire tant qu'il manque un fichier ou une coordonnée.

| Quoi | Où le lire | Que faire si ça cloche |
| --- | --- | --- |
| Chaque station a son RINEX du jour | colonne « Époques » (2880 pour un jour complet) ; « RINEX introuvable » sinon | corriger l'adresse dans `jeux/lignes-de-base.json` (`sources.obs`), ou prendre une remplaçante |
| Adresses de l'arbre EUREF de BKG, du RGP (`data_v3/…/data_30`) et du SINEX de l'EPN | lignes « téléchargé » / « absent » au début du journal | les adresses IGS de BKG sont sûres (jeu 2) ; les autres sont des hypothèses à corriger |
| Chaque station est dans un SINEX | colonne « Publiée » (fichier et date des coordonnées) | essayer l'autre jour ou une remplaçante, ou donner un SINEX à la main (`--snx FICHIER`) |
| Les deux stations d'une paire viennent du même SINEX | colonne « Publiée » | sinon le dire dans les résultats : EPN et IGS sont dans le même repère, à quelques millimètres près |
| Distance publiée proche de celle du catalogue | tableau des paires (« distance publiée … catalogue ≈ … ») | corriger `km_approx` et la classe ; la vraie distance est celle du tableau |
| Récepteur, antenne et radôme de chaque station | colonnes « Récepteur », « Antenne » | noter les marques : une paire de marques différentes éprouve l'appariement des signaux |
| Calibration de l'antenne dans `igs20.atx` | colonne « Calibration » : `exacte`, `sans radôme` (les deux moteurs prennent alors la calibration du même type sans radôme ; gnss-engine le signale : `antenna_calibration` = `no_radome` dans `gnss.json`, et un message dans `gnss.log`) ou `absente` | `sans radôme` : le dire dans les résultats (quelques millimètres possibles en hauteur) ; `absente` d'un côté : gnss-engine n'applique **aucune** calibration à la paire : la remplacer |
| Calibrations individuelles de l'EPN (`epn_20.atx`) | non lues par le banc | le SINEX les utilise peut-être : quelques millimètres en hauteur ; le dire dans les résultats |
| Hauteur d'antenne | colonne « Hauteur » et lignes `antenna1` / `antenna2` en tête d'un `mrtk.pos` | la paire de contrôle TLSE → TLSG doit tomber au millimètre pour les deux moteurs |
| Signaux retenus par gnss-engine | `signaux_gnss_engine` dans `resultat.json` (ex. `G1C G2W E1C E5Q`, ou `E1X/C` pour deux variantes appariées) | une constellation absente de la liste n'a pas été utilisée |
| Réglages réellement pris par MRTKLIB | en-tête d'un `mrtk.pos` (`pos mode`, `ionos opt`, `navi sys`, `ref pos`) | |

### État du moteur à connaître avant de lire les chiffres

Le banc écrit dans `resultat.md` le commit du dépôt qui a calculé, et prévient si les sources étaient
modifiées. À la rédaction (`main` à `50acd55`) :

- **#86 est dans `main`** (une fixation partielle n'est plus publiée comme fixée). La paire simulée
  du banc montre ce qu'elle change : avant elle, en GPS seul ou Galileo seul, à 8,7 km, gnss-engine
  annonçait « fixé » pendant une à trois minutes après sa première fixation alors que la position
  n'était pas encore déterminée (jusqu'à 17 cm en plan et 27 cm en hauteur, 3 % de fausses
  fixations en statique) ; avec elle, plus aucune en statique.
- **Corrections du 10/11/2026** (branche `travail/moteur-corrections-banc`, détail et chiffres :
  [`docs/validation/moteur-vs-mrtklib.md`](../../docs/validation/moteur-vs-mrtklib.md), « Défauts
  du moteur corrigés ») : simulateur reproductible (les mêmes graines redonnent les mêmes
  fichiers) ; calibration d'antenne sans radôme en repli ; première fixation plus tôt en PPK ;
  et « fixée » exige une position précise (écart-type annoncé ≤ 5 cm en plan et 10 cm en hauteur) :
  les fausses fixations qui restaient en cinématique en une seule constellation, toutes à quatre
  satellites, ont disparu de la paire simulée. À confirmer sur données réelles.
- **#89 est en attente** (variations de centre de phase des satellites ; biais de hauteur GPS du
  PPP). Entre deux stations proches l'effet s'annule presque : peu de changement attendu ici, à
  vérifier en lançant le banc avant et après.

Réglages du moteur qui pèsent sur la lecture :

- Délai de première fixation de `gnss-ppp ppk` : corrigé le 10/11/2026. L'arc minimal n'est plus
  de 10 époques quelle que soit la cadence (4,5 min à 30 s) mais de 10 s et deux époques, et le
  seuil de variance des ambiguïtés candidates, le vrai frein, passe de 0,25 à 1 cycle² en PPK :
  première fixation vers la 2e ou la 3e époque à 30 s en GPS + Galileo (MRTKLIB : dès la première).
  `gnss.json` donne la cadence et l'arc retenus (`interval_s`, `min_arc_epochs`).
- La ligne de base ne modélise pas la marée terrestre différentielle (±3,5 mm en hauteur à 60 km,
  ±8 mm à 137 km), tient la troposphère relative serrée (écart-type de départ plafonné à 5 cm, plafond
  atteint vers 25 km ; pas de pentes) et l'ionosphère différentielle à 2 ppm de la distance : à
  surveiller sur NICA → GRAS (dénivelé) et au-delà de 60 km. Rien n'a été changé : ce qu'il
  faudrait, et comment le valider sur ce jeu, est listé dans
  [`docs/validation/moteur-vs-mrtklib.md`](../../docs/validation/moteur-vs-mrtklib.md), « E ».
- Radôme non calibré : gnss-engine prend désormais, comme MRTKLIB, la calibration du même type sans
  radôme, et le signale (corrigé le 10/11/2026 ; avant, la paire n'avait aucune calibration).

### Marche à suivre (un agent, PC avec Docker et Internet)

Depuis la racine du dépôt, sur la branche à mesurer. Compter **environ 45 minutes** la première
fois : 15 min d'image, 5 min de téléchargement (≈ 150 Mo), 15 à 25 min de calcul (≈ 1 000 sessions,
réparties sur tous les cœurs) ; ≈ 1 Go de disque dans `resultats/`. Ces durées sont des
**estimations** (mesurées sur des fichiers simulés, plus petits que les vrais) : noter les durées
réelles au premier passage. Les fois suivantes, les téléchargements sont gardés.

1. Image, avec le commit du moteur :

   ```bash
   docker build -f bench/mrtklib/Dockerfile --build-arg MOTEUR_COMMIT="$(git rev-parse HEAD)" -t rtkc-banc-mrtklib .
   ```

2. Essais des scripts, sans moteur ni réseau (10 s) ; ils doivent tous passer :

   ```bash
   docker run --rm rtkc-banc-mrtklib -c "python3 -m unittest discover -s /banc -p 'test_*.py'"
   ```

3. Essai hors ligne sur une paire simulée (1 min) : il prouve que l'image contient le bon `gnss-ppp`
   et que toute la chaîne tourne. Il doit finir par « essai simulé : réussi ».

   ```bash
   docker run --rm -v "$PWD/resultats:/resultats" rtkc-banc-mrtklib jeux/lignes-de-base-simule.sh /resultats/lignes-de-base-simule
   ```

   **Piège connu du cache Docker** : une image pouvait resservir un ancien `gnss-ppp`. #90 (dans
   `main`) le corrige ; sur une branche plus ancienne, ou par précaution, le banc vérifie quand même
   et s'arrête sur « binaire trop ancien ». Dans ce cas :
   `docker builder prune -f --filter type=exec.cachemount`, puis refaire l'étape 1.

4. Téléchargement et vérification seuls, puis **lire `resultats/lignes-de-base/preparation.md`** avec
   le tableau « À vérifier » ci-dessus. Corriger le catalogue si besoin et relancer (les fichiers déjà
   là sont gardés). Le second `-v` fait lire le catalogue du dépôt : une correction s'applique sans
   refaire l'image.

   ```bash
   docker run --rm -v "$PWD/resultats:/resultats" -v "$PWD/bench/mrtklib/jeux:/banc/jeux" -e WORK=/resultats/lignes-de-base rtkc-banc-mrtklib jeux/lignes-de-base.sh preparer
   ```

5. Essai rapide sur la paire de contrôle (2 min), pour voir les deux moteurs au millimètre avant de
   tout lancer :

   ```bash
   docker run --rm -v "$PWD/resultats:/resultats" -v "$PWD/bench/mrtklib/jeux:/banc/jeux" -e WORK=/resultats/lignes-de-base rtkc-banc-mrtklib jeux/lignes-de-base.sh --paire TLSE-TLSG --jour 2026-299 --sessions-max 3
   ```

6. Tout le catalogue :

   ```bash
   docker run --rm -v "$PWD/resultats:/resultats" -v "$PWD/bench/mrtklib/jeux:/banc/jeux" -e WORK=/resultats/lignes-de-base rtkc-banc-mrtklib jeux/lignes-de-base.sh
   ```

7. Résultats : `resultats/lignes-de-base/resultat.md` (tableaux), `resultat.json` (tout),
   `preparation.md`, et par cas `cas/<paire>/<jour>/<mode>/<systèmes>/s<NN>/` (`gnss.csv`, `gnss.json`,
   `mrtk.pos`, journaux). Pour les verser au dépôt : copier `resultat.md`, `resultat.json` et
   `preparation.md` dans `bench/mrtklib/resultats/lignes-de-base-<AAAAMMJJ>/` avec un `README.md` qui
   dit ce qui a été lancé, sur quel commit, et ce que disent les chiffres. Ne pas verser `donnees/`
   ni `cas/`.

8. Pour comparer deux états du moteur (avant et après #89, par exemple) : copier le dossier
   `resultats/lignes-de-base/donnees` dans un nouveau dossier `resultats/lignes-de-base-apres-89/`,
   puis refaire les étapes 1 et 6 sur l'autre branche avec `-e WORK=/resultats/lignes-de-base-apres-89` :
   rien n'est retéléchargé, et les deux passages portent sur les mêmes fichiers.

Sans Docker (Linux) : `GNSS_PPP=… MRTK=… MRTKLIB_SRC=… bench/mrtklib/jeux/lignes-de-base.sh --work DOSSIER`
(`pip install hatanaka` pour lire les fichiers `.crx`).

Options utiles : `--jour AAAA-JJJ`, `--paire NOM`, `--systemes "G E G,E"`, `--modes statique`,
`--session-h 2`, `--sessions-max N`, `--taches N`, `--seuil-h`, `--seuil-v`. Les étapes peuvent se
lancer seules : `jeux/lignes-de-base.sh preparer`, `calculer`, `resumer` (refait les tableaux du
dernier calcul du dossier, par exemple avec d'autres seuils, sans relancer les moteurs).

### Stations publiques du RGP : `jeux/lignes-de-base-rgp.json`

Pour des lignes et des triangles de 22 à 60 km autour de Montpellier et de Marseille (ajouté le
12/11/2026). Neuf stations dont le RGP publie les fichiers (AGDE, MTP2, SET1, STMR, PALI, MARS,
EXL2, AXPV, MICH) ; AVGN, GAJN, SGIL, LESA, MNTP… sont dans la solution de l'IGN mais leurs
fichiers ne sont pas publics. Référence : solution quotidienne de l'IGN (`DCAL_AAJJJ0.SNX`),
calculée avec `igs14.atx` (le banc applique `igs20.atx`). L'IGN n'a pas publié celle du
2026-299 : seul le 285 a une référence ; pour la fermeture des triangles (`bench/reseau`,
`coeur.py reel`), donner celle du 285 avec `--snx`.

```bash
docker run --rm -v "$PWD/resultats:/resultats" -e WORK=/resultats/rgp rtkc-banc-mrtklib jeux/lignes-de-base.sh --catalogue jeux/lignes-de-base-rgp.json --jour 2026-285
```

**Hauteur d'antenne contrôlée.** Le banc lit l'excentricité de chaque station dans le SINEX
(`SITE/ECCENTRICITY`, hauteur de l'antenne au-dessus du point publié) et la compare à la hauteur
de l'en-tête RINEX (le repère des positions des moteurs). Au-delà de 1 cm d'écart, la station
est signalée dans `preparation.md` et ses paires ne sont **pas calculées**, tant que le décalage
n'est pas inscrit dans `"reperes"` du catalogue avec sa source ; il est alors appliqué (et
vérifié au centimètre contre l'écart constaté). Cas trouvé le 11/11/2026 : SET1, antenne publiée
comme point de référence (excentricité nulle), 0,50 m au-dessus du repère dans le RINEX ; les
deux moteurs étaient à −0,50 m en hauteur, et le cœur réseau ne fixait plus la voie étroite sur
ses liaisons.

### Carte de densité : distances entre stations d'un ensemble

`jeux/lignes-de-base.sh distances` lit un SINEX ou un CSV (`nom,lat,lon[,h][,famille]` ou
`nom,x,y,z[,famille]`) et donne, pour l'ensemble et par famille de récepteurs, la distance de chaque
station à sa plus proche voisine (minimum, médiane, 90 %, maximum), puis les paires proches de
chaque distance cible (`--cibles 10,30,60,100`). Deux usages :

- choisir ou confirmer des paires du banc autour d'Avignon, dans le SINEX de l'EPN déjà téléchargé :

  ```bash
  docker run --rm -v "$PWD/resultats:/resultats" rtkc-banc-mrtklib jeux/lignes-de-base.sh distances /resultats/lignes-de-base/donnees/2026-299/reference.snx --centre 43.95,4.81 --rayon 300
  ```

- mesurer la densité du réseau par famille de récepteurs, depuis une liste des bases du hub (l'autre
  moitié de l'étape 1 du C-4) :

  ```bash
  python3 bench/mrtklib/lignes_de_base.py distances bases.csv --cibles 10,30,60
  ```

La liste des bases du hub n'est pas dans le dépôt : l'exporter (nom, latitude, longitude, modèle de
récepteur) demande l'accord du propriétaire (question 3 de `docs/rtk-reseau.md`). **Cette carte du
réseau réel reste donc à faire.**
