# Répétition du temps réel

Rejoue un jour public du RGP comme si les stations émettaient en direct, sur ce PC, dans Docker.
Le rapport est dans `docs/vrs/repetition-temps-reel.md`.

Rien ne sort de la machine : tous les conteneurs sont sur un réseau Docker interne, sans accès à
l'extérieur. Le caster est celui du hub, sans son bloc `proxy` (qui lit crtk.net).

## Ce qui tourne

| Conteneur | Rôle |
|---|---|
| `db`, `backoffice`, `caster` | la pile du hub : base de données, back-office (il déclare les bases et écrit les fichiers du caster), caster NTRIP |
| `positions`, `pilote` | préparation : positions des stations lues dans les fichiers, bases déclarées au back-office, horloge simulée |
| `rejeu` | les fichiers RINEX de toutes les stations sauf la cible, publiés comme des bases NTRIP au rythme de l'horloge |
| `reseau` | le cœur réseau et la station virtuelle en continu, branchés sur le caster comme l'est vbsd |
| `mobile` | le rover : les mesures de la cible, une GGA, la station virtuelle reçue du caster (mountpoint `VBS`) et la base réelle la plus proche |
| `mobile-tuile` | le même rover, servi à la tuile de 0,05° (mountpoint `VBST`) |

Les trois derniers sont le même binaire : `gnss-vrs repetition rejeu|reseau|mobile`.

## Lancer

```bash
python bench/vrs/telecharger.py DONNEES          # fichiers publics (IGN, BKG, IGS)
cargo build --release -p gnss-vrs                # sous Linux, ou dans le conteneur rust:1
docker build -f deploy/docker/caster.Dockerfile -t rtkc-rep/caster:main .
docker build -f deploy/docker/hub.Dockerfile -t rtkc-rep/hub:main .

REP_BIN=target/release/gnss-vrs REP_DONNEES=DONNEES REP_RACINE=SORTIES \
  bench/vrs/repetition/lancer.sh 2h-set1 SET1 8 2
# avec une base coupée 5 min au bout d'une heure :
REP_BIN=… REP_DONNEES=… REP_RACINE=… bench/vrs/repetition/lancer.sh coupure SET1 8 2 AGDE:3600:300

python bench/vrs/repetition/bilan.py SORTIES/2h-set1 hors-ligne.json
```

`hors-ligne.json` vient de
`gnss-vrs preuve --reseau rgp --jour 2026-285 --donnees DONNEES --creneaux 8 --heures 2 --json hors-ligne.json`.

## Ce que mesurent les fichiers de sortie

- `reseau.csv`, une ligne par époque calculée : bases présentes, attente des bases, temps de
  calcul, délai depuis l'époque GNSS, satellites fermés, et la décision du service à la position
  de la cible (`sonde`), qu'un rover soit connecté ou non.
- `mobile.csv`, une ligne par époque et par voie : état (fixé, flottant, sans correction, repli
  du caster sur la base proche), délai d'arrivée de la correction, écart au point connu.
- `bilan.json` : le compte du rover, avec les seuils du banc (5 cm en plan, 10 cm en hauteur).
- `charge.csv` : processeur et mémoire de chaque conteneur, toutes les 30 s.
- `point-*.txt`, `reprises.csv`, `rejoue.csv` : voir « Reprise après une coupure ».

## Reprise après une coupure de la machine

Une mise à jour de l'application Docker, un redémarrage de Windows ou une coupure de courant
n'obligent plus à tout recommencer.

- **Point de reprise.** Le service et chaque rover écrivent toutes les 5 s au plus
  `point-reseau.txt`, `point-mobile.txt`, `point-mobile-tuile.txt` : l'heure des données atteinte
  et l'heure du PC. Leur journal est forcé sur le disque juste avant.
- **Relance automatique.** Au retour de Docker, la pile du hub revient seule
  (`restart: unless-stopped`), ainsi que le rejeu, le service et les rovers s'ils n'avaient pas
  fini (`restart: on-failure`). `lancer.sh` attend que Docker réponde à nouveau ; s'il a été tué
  avec la machine, on le relance avec les mêmes arguments et `REP_REPRENDRE=1`.
- **Comment l'état est retrouvé.** Le moteur ne sait pas enregistrer son état (entiers, filtres).
  Les programmes le reconstruisent : ils repartent ensemble du début de la fenêtre,
  `REP_RATTRAPAGE` fois plus vite (20 par défaut : 12 h de données en 36 min), jusqu'au point de
  reprise, puis reprennent le rythme normal. Les journaux sont gardés ; rien n'y est réécrit.
  Une époque restée sans correction au premier passage le reste au rattrapage.
- **La coupure est notée à part.** `reprises.csv` : dernier point écrit avant la coupure,
  heure du redémarrage, durée de l'arrêt, point de reprise, durée de données rejouée.
  `rejoue.csv` : par programme, la fin du rattrapage et le nombre de lignes recalculées
  identiques ou différentes des lignes d'origine. `bilan.py` en fait un tableau séparé
  (« Coupures de la machine »), avec le temps perdu en tout.

Vérifier qu'un passage coupé donne le même résultat qu'un passage sans coupure :

```bash
python bench/vrs/repetition/comparer.py SORTIES/passage-coupe SORTIES/passage-temoin
```

Les temps mesurés (délais, attente, calcul) ne sont pas comparés : ils changent d'un passage à
l'autre. Les délais du bilan restent ceux du premier passage, pas ceux du rattrapage.

Si un seul programme tombe (sans coupure de Docker), il est relancé et entraîne les autres dans
la même reprise : un rover ne peut pas retrouver seul les corrections déjà passées.

## Station témoin

Une base réelle, retirée du calcul du réseau, reçoit en continu la station virtuelle comme un
rover ; si elle fixe faux, ou avec un biais, la zone (le triangle qui la contient) est retirée du
service et une alerte est levée. Conception et résultats : `docs/vrs/station-temoin.md`.

```bash
REP_TEMOIN=SET1 bash bench/vrs/repetition/lancer.sh temoin-sete SET1 8 3
# Essai : faire monter l'antenne d'AGDE de 20 cm de 8 h 30 à 9 h 30 (position déclarée inchangée)
REP_TEMOIN=SET1 REP_DEPLACER=AGDE:1800:0.20,AGDE:5400:-0.20 bash bench/vrs/repetition/lancer.sh …
```

- La base témoin est publiée sur le caster mais n'entre pas dans le cœur. Dans le banc elle est
  souvent la cible, où se trouve aussi le rover : le pilote la déclare au hub à une position
  lointaine, pour que le caster ne la serve jamais comme « base la plus proche ». Le service lit
  sa vraie position dans son flux (1005).
- Sorties : `temoin.csv` (une ligne par époque du témoin : zone, fixée, écart est / nord /
  haut, fausse, zone retirée) et `alertes.csv` (retraits et retours). `bilan.py` en fait la
  section « Station témoin ».
- Un rover servi dans une zone retirée est renvoyé au caster, qui le sert de la base la plus
  proche ; une nouvelle demande reçoit 404, règle `TEMOIN`.
- Le filtre du témoin repart de zéro au retrait de sa zone, puis au plus tous les
  `--temoin-relance-s` (900 s) tant qu'elle reste retirée et qu'il voit encore une erreur.
- Surveillance des bases par leurs voisines (`docs/vrs/bases-deplacees.md`) : une base dont
  l'antenne saute de plus de 10 cm est mise de côté 2,5 minutes après (alerte, règle `BASE`),
  réintégrée après 30 minutes de calme. `--surveillance-bases non` l'éteint ;
  `--bases-position-auto oui|non` applique ou non la nouvelle position (jumeau : oui) ;
  `--bases-stable-s` et `--bases-calme-s` raccourcissent ses durées pour un essai ;
  `--bases-ecartees FICHIER` publie la liste des bases mises de côté (le hub les marque
  `no-near` dans la table du caster) ; `--liaisons-surveillance A-B,…` et
  `--stations-surveillance NOM,…` ajoutent des liaisons de surveillance seulement (bases du bord).
  Jumeau :
  `--deplacer-plan STATION:début:est_m:nord_m` déplace une antenne à plat.
- `--temoin-biais-site FICHIER` : biais connu du site du témoin (une carte par direction de
  satellite, apprise chaque jour, gardée dans FICHIER) retiré de sa mesure sans filtre, sur
  laquelle se juge alors le biais (moyenne de 30 minutes). Voir `docs/vrs/station-temoin.md`.
- Le jumeau hors ligne fait la même chose en quelques secondes : `gnss-vrs repetition jumeau …
  --temoin oui --journal-temoin T.csv --alertes A.csv [--deplacer AGDE:3600:0.20]`.

## Limites

- Les fichiers publics sont à 30 s : une époque toutes les 30 s d'horloge.
- Le temps est celui du PC : les délais mesurés ne comptent ni le réseau mobile du rover ni la
  liaison des bases au caster. La latence d'une base est simulée (`--latence-s`, 0,1 s).
- Reprise : le passé est recalculé, pas rechargé. Une coupure à la 20e heure d'un passage de
  24 h coûte une heure de rattrapage, pas 20 h.
- Reprise : le **service** est retrouvé à l'identique (à 30 s, essai du 14/11/2026 : 59 lignes
  sur 59 comme le passage sans coupure). Le **rover simulé** ne l'est pas toujours : il peut
  sortir du rattrapage dans un autre état (16 époques fixées au lieu de 20 sur 30 min) et
  repartir de zéro une fois. C'est un défaut de l'outil de banc, pas du service ; après une
  coupure, juger le rover sur la partie après la reprise, ou relancer le passage. À 1 Hz, deux
  passages sans coupure diffèrent déjà entre eux : « identique » n'y est pas un critère.
- Ce service en direct est un outil d'essai. Il ne remplace ni vbsd ni `gnss-vrs ecoute`.
