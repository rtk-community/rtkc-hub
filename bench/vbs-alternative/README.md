# Banc « station virtuelle à moyenne distance »

Compare, sur les mêmes fichiers et avec le même rover, cinq façons de donner une base à un rover
situé à 5, 10, 18, 23, 28, 33, 42, 50 ou 57 km de la base la plus proche :

| Voie | Ce que le rover reçoit |
|---|---|
| A | la vraie base la plus proche, seule |
| B | la station virtuelle de vbsd amont (commit `0810713`), recette servie |
| C, C2… | celle de vbsd avec les patchs du back-office (PR #256) et ses options |
| D0 | celle de vbsd amont + le correctif minimal (`patches/vbsd-alternative/0001`) |
| D | celle de vbsd amont + correctif + état du réseau à entiers fixés (`0001` et `0002`) |
| E | celle de gnss-vrs, le service du dépôt |
| F0 … F18 | VBS RTK Community (`gnss-vrs tuiles`) : la station virtuelle de la tuile du rover, le rover étant à 0, 1, 2, 3, 6… 18 km du centre ; au-delà de 2 cm d'écart prévu, sa propre station (`docs/vbs/vbs-rtkc.md`) |
| Fs… , Fb… | le même sans contrôle de pente ; et avec la hauteur interpolée des bases |

Le rapport, les résultats et leurs limites sont dans
`docs/vbs/alternative-moyenne-distance.md`.

**Tout est simulé.** Le serveur de l'IGN n'est pas joignable depuis la machine où ce banc a été
écrit : aucune donnée réelle n'a été téléchargée. Le simulateur donne une vérité exacte ; il ne
dit pas ce que valent de vraies bases.

## Fichiers

| Fichier | Rôle |
|---|---|
| `banc.py` | les cas, les passages, les voies ; lance tout et range un `bilan.json` par cas ; `--tableau` écrit les tableaux Markdown |
| `realisme.py` | relit un réseau simulé et y met ce que le simulateur n'a pas : deux fréquences seulement, multitrajet du code et de la phase, antennes non calibrées, familles mélangées |
| `nav_galileo.py` | recule l'instant de référence des éphémérides Galileo du simulateur (MRTKLIB, donc vbsd, refuse une éphéméride datée après la mesure) sans changer l'orbite |
| `ddcomp.py` | compare les observations fabriquées aux observations vraies de la cible : écart en double différence, satellite par satellite et fréquence par fréquence, sans arrondi (la vérité du simulateur donne les ambiguïtés) |
| `rover.py` | note un passage du rover contre la position vraie (fixation, fausses fixations, plan, hauteur, première fixation) |
| `rover-mrtklib.toml` | réglages du second rover, celui de MRTKLIB (`mrtk post`) |
| `tableaux.py` | tableaux du rapport : par groupe de distance et par atmosphère (`distance`), observations fabriquées (`fabrique`) |
| `resultats/simule-20261119/` | les tableaux du passage du 19/11/2026 |
| `tuiles.py` | VBS RTK Community : agrégation des voies F par taille de tuile (`tailles`), rover qui roule (`roule`), coût pour 10, 100 et 1 000 rovers (`charge`) |
| `test_banc.py` | essais des scripts, sans simulateur ni moteur : `python3 -m unittest discover -s bench/vbs-alternative -p "test_*.py"` |

## Programmes à construire

```bash
# 1. Le dépôt : simulateur, rover, service VRS (dont « gnss-vrs repetition fabrique »).
cargo build --release -p gnss-vrs -p rtkc-hub --bin gnss-vrs --bin gnss-sim --bin gnss-ppp

# 2. MRTKLIB au commit du banc bench/mrtklib (v0.7.17, pas celui de vbsd.Dockerfile, en v0.7.19),
#    et vbsd au commit épinglé de deploy/docker/vbsd.Dockerfile
#    (paquets : cmake, gcc, liblapack-dev, libblas-dev, git).
git init MRTKLIB && (cd MRTKLIB && git fetch --depth 1 https://github.com/h-shiono/MRTKLIB.git \
    f4d5a02c2ed954f5f90d5ddb94b9ec4cac5fc12c && git checkout FETCH_HEAD \
    && cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j4)
for arbre in amont variante alt; do
  git init vbsd-$arbre && (cd vbsd-$arbre \
    && git fetch --depth 1 https://github.com/philippebourcier/millipede-vbs-service.git \
       081071364d6a9316c9919f8f0cae96cf8ee5a2e7 && git checkout FETCH_HEAD)
done
(cd vbsd-variante && for p in pilotage-et-sur-mesure 0099-tropmodel-master-azel-ordinary-kriging \
    0100-dem-antex-reload-testdata; do git apply ../../patches/vbsd/$p.patch; done)   # branche de la PR #256
(cd vbsd-alt && git apply ../../patches/vbsd-alternative/0001-*.patch \
    ../../patches/vbsd-alternative/0002-*.patch)
for arbre in amont variante alt; do
  make -C vbsd-$arbre/vbs-engine MRTKLIB_DIR="$PWD/MRTKLIB" -j4 tools/vbs_pipeline
done
make -C vbsd-alt/vbs-engine MRTKLIB_DIR="$PWD/MRTKLIB" test     # essais C, dont test_netstate
```

`outils.json` donne les chemins :

```json
{"gnss_sim": "target/release/gnss-sim", "gnss_ppp": "target/release/gnss-ppp",
 "gnss_vrs": "target/release/gnss-vrs", "mrtk": "MRTKLIB/build/mrtk",
 "vbsd_amont": "vbsd-amont/vbs-engine/tools/vbs_pipeline",
 "vbsd_variante": "vbsd-travail/vbs-engine/tools/vbs_pipeline",
 "vbsd_alt": "vbsd-alt/vbs-engine/tools/vbs_pipeline"}
```

Sans la ligne `mrtk`, le second rover n'est pas lancé.

## Lancer

```bash
python3 bench/vbs-alternative/banc.py --travail TRAVAIL --outils outils.json            # 9 cas, 2 passages
python3 bench/vbs-alternative/banc.py --travail TRAVAIL --tableau                       # tableaux
# une difficulté du parc à la fois, un dossier par variante :
python3 bench/vbs-alternative/banc.py --travail TRAVAIL-antennes --variante antennes --outils outils.json --cas m18,m23,m28,m33
```

Compter 15 à 20 s par voie et par cas sur un PC (quatre cœurs : deux passages en parallèle,
`--passages 1` et `--passages 2`), 5 Go de disque pour les neuf cas à deux passages.

VBS RTK Community (voies F, après les voies A à E ; vbsd n'est pas nécessaire pour elles) :

```bash
python3 bench/vbs-alternative/banc.py --travail TRAVAIL --outils outils.json --passages 1,2,3 \
    --cas m18,m23,m28,m33 --voies A,B,C,E,F0,F1,F2,F3,F6,F9,F12,F15,F18,Fs1,Fs2,Fs3,Fs6,Fs9
python3 bench/vbs-alternative/tuiles.py tailles --travail TRAVAIL       # par taille de tuile
python3 bench/vbs-alternative/banc.py --travail TRAVAIL-parc --variante parc --outils outils.json \
    --cas m18,m23,m28,m33 --passages 1,2,3 --voies A,B,C,E,F0,F6,Fs3,Fs6  # familles mêlées
python3 bench/vbs-alternative/tuiles.py roule --travail ROULE --outils outils.json
python3 bench/vbs-alternative/tuiles.py roule --travail ROULE --tableau
python3 bench/vbs-alternative/tuiles.py charge --travail CHARGE --outils outils.json
python3 bench/vbs-alternative/tuiles.py charge --travail CHARGE --tableau
```

## Ce que fait un cas

1. `gnss-sim network` : la cible au centre, la base la plus proche (« MAIT ») à la distance du
   cas, quatre autres bases plus loin autour (16 à 110 km), 75 minutes à 1 Hz, GPS et Galileo.
   Passage 1 : atmosphère calme du simulateur. Passages 2 et 3 : ionosphère plus forte et
   inclinée, une onde qui traverse le réseau, troposphère inclinée.
2. `nav_galileo.py`, puis `realisme.py` : deux fréquences (L1 + L2C, E1 + E5b), multitrajet.
3. Chaque voie fabrique sa base dès le début du fichier. Le rover, lui, n'est noté qu'après
   15 minutes (`--chauffe`), comme un rover qui se connecte à un service déjà en route :
   un passage d'une heure pour la fixation et la précision, puis six départs à froid de dix
   minutes pour la première fixation.
4. `ddcomp.py` compare les observations fabriquées à celles de la cible, sur la même heure.

Les voies D et E utilisent `gnss-vrs repetition fabrique` (ajouté par ce chantier) : il fait
tourner le cœur réseau du dépôt sur les fichiers et écrit la station virtuelle de gnss-vrs
(`E-vrs.obs`) et l'état du réseau rapporté à la base maîtresse (`etat-reseau.csv`), que le
vbsd modifié lit avec `--net-state`.

## Données réelles (non fait ici)

Sur un PC qui joint `rgpdata.ign.fr` (fichiers publics, Licence Ouverte), la même comparaison
se fait à la main avec les jeux de `bench/vrs/telecharger.py` :

```bash
gnss-vrs repetition fabrique --donnees DONNEES --jour 2026-285 --reseau rgp --cible SET1 \
    --sortie E-vrs.obs --etat etat.csv --maitre AGDE
vbs_pipeline --mode emit --nav DONNEES/2026-285/nav.rnx --vbs X,Y,Z --interval 30 \
    --base AGDE.rnx,x,y,z --base MTP2.rnx,x,y,z … --net-state etat.csv --out D-vbs.obs
gnss-ppp ppk --base-obs D-vbs.obs --rover-obs SET1.rnx --nav … --base-pos X,Y,Z --atx igs20.atx
```

Les positions sont celles du point de référence de l'antenne (ARP) ; les noms des bases dans
l'état sont ceux des en-têtes RINEX (`MARKER NAME`). **Cette marche à suivre n'a pas été
essayée** : elle est écrite d'après le code, à vérifier au premier passage.
