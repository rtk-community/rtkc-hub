# Réseau simulé et cœur réseau hors ligne (chantier C-4, étapes 2 et 3)

Deux outils ici : le **réseau simulé** (étape 2, ci-dessous) et le **banc du cœur réseau**
(étape 3, [plus bas](#cœur-réseau-hors-ligne-étape-3)), qui fait tourner le calcul entre bases
sur le simulateur puis sur les données réelles du banc « lignes de base ».

`gnss-sim network` fabrique un réseau de bases et de rovers qui voient **les mêmes satellites et
la même atmosphère**, et écrit à côté des mesures la **vérité** de chacune. C'est le terrain
d'essai du futur cœur réseau ([`docs/rtk-reseau.md`](../../docs/rtk-reseau.md), § 7 bis) : ce
qu'il retrouvera entre les bases doit être ce que le simulateur a écrit.

Comme tout ce qui sort du simulateur, cela prouve la **mécanique**, pas la performance : celle-ci
ne se juge que sur des données réelles (banc « lignes de base », `bench/mrtklib`).

## Fichiers

| Fichier | Rôle |
| --- | --- |
| `verite.py` | lit `truth.json` et résume le réseau : récepteurs, ce qui diffère entre deux bases, écart de chaque rover au plan de trois bases. Avec `--max-plan-mm`, refait l'essai « champ plan retrouvé » sans aucun code du simulateur |
| `test_verite.py` | essais de `verite.py`, sans simulateur : `python3 -m unittest discover -s bench/reseau -p "test_*.py"` |
| `coeur.py` | banc du cœur réseau : essai d'acceptation sur le simulateur (`simule`), coût du calcul (`cout`), passage sur les données réelles du jeu 4 (`reel`, `resumer`) |
| `test_coeur.py` | essais de `coeur.py`, sans moteur ni simulateur (mêmes commandes que ci-dessus) |
| `jeux/reseau-reel-simule.sh` | répétition hors ligne du passage sur données réelles : les dix stations du jeu 4, simulées, rangées comme les vraies |

Le simulateur lui-même est dans `crates/gnss-engine/src/simatmo.rs` (atmosphère), `simnet.rs`
(réseau, vérité) et `crates/hub/src/bin/gnss_sim.rs` (commande). Ses essais d'acceptation
tournent dans `cargo test` (`crates/gnss-engine/tests/sim_network.rs`).

## Exemples

Dans le dépôt, `gnss-sim` se lance par `cargo run -p rtkc-hub --bin gnss-sim -- network …` ;
dans l'image du banc (`bench/mrtklib/Dockerfile`), il est installé sous le nom `gnss-sim`.

**1. Le réseau par défaut** : triangle de 50 km, un rover fixe, une heure à 30 s, journée calme.

```bash
gnss-sim network /tmp/reseau
python3 bench/reseau/verite.py /tmp/reseau
```

Le dossier contient `B001.obs`, `B002.obs`, `B003.obs`, `ROV1.obs` (RINEX 3.04), `brdc.nav`
(éphémérides), `truth.json` (la vérité) et `coordonnees.csv` (repères vrais des récepteurs fixes).
Extrait du résumé (les chiffres sont ceux de cet exemple) :

```
| Paire | km | Ionosphère sur L1 | Orbite | Humidité au zénith | Part sèche au zénith |
| B001-B002 | 50.0 | 61.9 / 128.3 | 5.3 / 12.1 | -0.0 | 0.1 |
| Rover | Bases | Satellites comparés | Moyenne quadratique | Maximum |
| ROV1 | B002 B003 B001 | 1742 | 0.111 | 0.372 |
```

Lecture : entre deux bases à 50 km, l'ionosphère diffère de 6 cm en moyenne et jusqu'à 13 cm
(en double différence, sur L1) ; un plan passant par les trois bases redonne celle du rover à
0,4 mm près. C'est ce que le RTK réseau exploite.

**2. L'essai d'acceptation « champ plan retrouvé »**, refait depuis les fichiers : rayons
parallèles (le champ est alors exactement plan pour chaque satellite), aucune mesure bruitée.

```bash
gnss-sim network /tmp/plan 900 30 5 net=triangle:60 rover=ROV1:4,-7 iono_rays=parallel noise=0
python3 bench/reseau/verite.py /tmp/plan --max-plan-mm 0.001     # « champ plan : retrouvé »
```

**3. Un réseau plus grand, un rover qui roule, une bosse ionosphérique qui passe.**

```bash
gnss-sim network /tmp/bosse 7200 30 1 lat=43.6 lon=1.4 h=150 net=grid:3x3:40 \
  rover=TRAC:-10,-8:line:8:60:5 iono_bump=4:-80,0:30:120,0
python3 bench/reseau/verite.py /tmp/bosse
```

Neuf bases espacées de 40 km autour de Toulouse ; un tracteur à 8 m/s qui fait des allers-retours
de 5 km vers le nord-est ; une bosse de 4 TECU et 30 km de rayon qui part de 80 km à l'ouest et
avance vers l'est à 120 km/h. Le plan des trois bases les plus proches ne suffit plus pour les
satellites dont le trajet traverse la bosse : le résumé montre jusqu'à 7 mm d'écart (0,3 mm en
moyenne). Une bosse placée juste au-dessus du réseau, en rayons parallèles, donne plusieurs
centimètres (essai `couche_mince_et_champ_courbe`).

**4. Deux bases au même endroit**, plus une troisième à 30 km :

```bash
gnss-sim network /tmp/jumelles base=JUM1:0,0 base=JUM2:0,0 base=LOIN:30,0 noise=0
python3 bench/reseau/verite.py /tmp/jumelles    # JUM1-JUM2 : 0,0 partout
```

**5. La paire du banc « lignes de base », sous l'atmosphère commune**, avec les deux vrais moteurs
(gnss-engine et MRTKLIB) :

```bash
bench/mrtklib/jeux/lignes-de-base-simule.sh /tmp/banc-reseau network    # « essai simulé : réussi »
```

`gnss-ppp ppk` lit aussi les fichiers directement, la position de la base se copiant de
`coordonnees.csv` :

```bash
gnss-ppp ppk --base-obs /tmp/reseau/B001.obs --rover-obs /tmp/reseau/ROV1.obs \
  --nav /tmp/reseau/brdc.nav --base-pos 4563284.5164,383633.0891,4424822.4983 --q 0 --csv /tmp/rov1.csv
```

## Options de `gnss-sim network`

`gnss-sim network <dossier> [durée_s interval_s seed] [clé=valeur…]` ; par défaut 3600 s, 30 s,
graine 1. Les distances sont en kilomètres autour du centre, vers l'est puis vers le nord.

| Option | Effet | Défaut |
| --- | --- | --- |
| `lat=` `lon=` `h=` | centre du réseau (degrés, mètres) | Avignon, 87,3 m |
| `net=triangle:<côté>` | trois bases en triangle équilatéral | triangle de 50 km si rien n'est demandé |
| `net=grid:<nx>x<ny>:<pas>` | maillage régulier | — |
| `net=sparse:<nx>x<ny>:<pas>` | maillage irrégulier, une base sur cinq absente (tiré de la graine) | — |
| `base=<NOM>:<est>,<nord>[,<h>]` ou `base=<NOM>@<lat>,<lon>[,<h>]` | une base placée à la main (répétable) ; `:arp_h=<m>` ajoute une hauteur d'antenne | — |
| `rover=<NOM>:…` | un rover, placé comme une base, fixe, ou `:line:<m/s>:<azimut°>[:<longueur_km>]` (aller-retour), ou `:circle:<rayon_m>:<période_s>` | un rover fixe `ROV1` si rien n'est demandé |
| `iono=<VTEC>[:<est>:<nord>[:<dérive>]]` | ionosphère au centre (TECU), pentes (TECU/100 km), dérive (TECU/h) | `15:0.5:-1:1` |
| `iono_bump=<TECU>:<est>,<nord>:<rayon>[:<v_est>,<v_nord>]` | bosse (ou creux) qui se déplace, vitesse en km/h | aucune |
| `iono_wave=<TECU>:<longueur_km>:<période_min>:<azimut°>` | onde qui se propage | aucune |
| `iono_rays=shell\|parallel` | `shell` : couche mince réaliste ; `parallel` : champ plan exactement plan (acceptation) | `shell` |
| `tropo=<ZWD_m>[:<est>:<nord>[:<amplitude_m>:<période_s>]]` | humidité au zénith au centre, pentes (mm/100 km), variation lente | `0.12:5:3:0.02:21600` |
| `tropo_p=<hPa>[:<est>:<nord>]` | écart de pression (1 hPa ≈ 2,3 mm au zénith), pentes en hPa/100 km | `0` |
| `tropo_grad=<nord_mm>:<est_mm>` | pentes troposphériques en azimut | `0:0` |
| `orbit_errors=0\|1` | orbites et horloges vraies décalées des éphémérides (jusqu'à 2 à 3 m), communes à tous | `1` |
| `noise=0` ou `noise=<code_m>:<phase_m>` | bruit de mesure au zénith | `0.3:0.002` |
| `slips=<s>` | un saut de cycle par récepteur toutes les `<s>` secondes | aucun |
| `systems=GERC` | constellations (G GPS, E Galileo, R GLONASS, C BeiDou) | `GE` |

Les mêmes arguments redonnent les mêmes fichiers, octet pour octet.

## Lire `truth.json`

Un seul objet JSON, sur une ligne. Ce qu'il faut pour s'y retrouver :

```python
import json
v = json.load(open("/tmp/reseau/truth.json"))
v["center"], v["plane_radius_km"]        # coordonnées planes : est = R·cos(lat0)·(lon − lon0), nord = R·(lat − lat0)
v["atmosphere"]                          # le champ simulé (angles en radians)
r = v["receivers"][0]                    # un récepteur
r["name"], r["role"], r["east_km"], r["north_km"], r["h_m"], r["ecef"], r["arp_h_m"], r["moving"]
e = r["epochs"][0]                       # une époque : t_s secondes après le début
e["ecef"], e["clock_s"], e["zhd_m"], e["zwd_m"]
s = e["sats"][0]                         # un satellite
s["sat"], s["az_deg"], s["el_deg"]
s["stec_tecu"]                           # ionosphère oblique ; retard en mètres sur la fréquence f : 40.3e16 * STEC / f**2,
                                         # ajouté au code, retranché à la phase
s["tropo_m"]                             # retard troposphérique oblique total
s["orbit_m"]                             # distance au satellite vrai moins distance au satellite des éphémérides
s["range_m"], s["sat_clock_m"]           # distance géométrique vraie, horloge vraie du satellite (m)
s["windup_cycles"], s["amb"]             # enroulement de phase, ambiguïté entière par signal : {"1C": -1234, …}
```

Une mesure de code vaut `range_m + c·clock_s − sat_clock_m + tropo_m + retard ionosphérique`, plus
un biais constant par satellite et par signal, plus le bruit ; la phase (en mètres) vaut la même
chose avec le retard ionosphérique retranché, plus `λ·(amb + windup_cycles)`. En Rust :
`gnss_engine::simnet::NetworkTruth::from_json`.

Taille : environ 0,6 Mo par récepteur et par heure à 30 s ; à 1 Hz, près de 18 Mo.

## Limites

- Bruit blanc seulement : pas de multitrajet, pas de biais de code propre à chaque unité, pas de
  récepteurs de marques différentes dans un même réseau.
- Pas de panne toute faite dans les fichiers (base muette, base déplacée, entier faux). L'étape 3
  en fabrique trois dans ses essais (`netrtk_sim.rs` : base muette, entier faux injecté, saut de
  cycle non signalé) ; la base déplacée viendra avec l'observatoire (étape 5).
- Fichiers seulement : aucun flux vers un caster.
- L'atmosphère par défaut est un choix raisonnable, pas une mesure.
- Les coordonnées planes ne sont pas tout à fait des kilomètres vrais : 0,3 % d'écart au centre,
  près de 1 % à 60 km au nord ou au sud. Les distances réelles entre bases sont affichées par
  `gnss-sim network` et par `verite.py`.

## Cœur réseau hors ligne (étape 3)

Le cœur réseau (`crates/gnss-engine/src/netrtk.rs`) prend plusieurs bases de **position connue**,
les relie en triangles, et pour chaque liaison : fixe les ambiguïtés en deux étages (voie large,
puis voie étroite), vérifie que chaque triangle « ferme » (la somme des entiers autour d'un
triangle doit être nulle, sinon l'un d'eux est faux), et en tire par satellite ce que
l'atmosphère met entre les deux bases : une part **ionosphère** et une part **troposphère et
orbite**, avec leur incertitude. Le principe, les résultats et les limites sont dans
[`docs/rtk-reseau.md`](../../docs/rtk-reseau.md), § 7 ter.

La commande est `gnss-net` (`crates/hub/src/bin/gnss_net.rs`) : elle lit des fichiers, calcule,
et écrit un bilan JSON. `coeur.py` la lance et range les bilans en tableaux.

```bash
# Sur un dossier de gnss-sim network : tout est trouvé seul, la vérité aussi.
gnss-sim network /tmp/reseau 3600 30 1 net=grid:3x3:60
gnss-net --dir /tmp/reseau --json /tmp/reseau/bilan.json --corrections /tmp/reseau/corrections.csv

# Sur des fichiers quelconques (RINEX 3, non compressés).
gnss-net --obs A.rnx --obs B.rnx --obs C.rnx --nav brdc.rnx --coords coordonnees.csv --atx igs20.atx
```

Sur la sortie d'erreur, un résumé : par liaison, la part des satellites dont chaque étage est
fixé et le délai de première fixation ; les fermetures contrôlées et non nulles ; avec la vérité
du simulateur, les entiers faux et l'écart des corrections ; le coût. Le fichier
`corrections.csv` donne les corrections de chaque époque (en double différence : chaque
satellite moins le plus haut), avec la colonne `ferme` (1 : le satellite ferme dans un triangle).
Options : `gnss-net --help`, ou l'en-tête de `gnss_net.rs`.

### Trois essais sans Internet

```bash
export GNSS_NET=target/release/gnss-net GNSS_SIM=target/release/gnss-sim   # après cargo build --release --bin gnss-net --bin gnss-sim

python3 bench/reseau/coeur.py simule --work /tmp/banc-reseau/simule    # « essai simulé : réussi »
python3 bench/reseau/coeur.py cout   --work /tmp/banc-reseau/cout      # coût à 1 Hz, 10 et 30 bases
bench/reseau/jeux/reseau-reel-simule.sh /tmp/banc-reseau/reel-simule   # « répétition simulée : réussie »
```

- `simule` : sept réseaux (triangle de 30 km, maillage de 60 km, maillage à trous, ionosphère
  agitée, troposphère contrastée, sauts de cycle, 1 Hz). Réussi si **aucun entier n'est faux**,
  si **toutes les fermetures sont nulles** et si les corrections sont celles de la vérité (écart
  toujours sous 4,5 fois l'incertitude annoncée ; 15 mm en moyenne quadratique sur l'ionosphère,
  20 mm sur la part troposphère et orbite). Tableau dans `acceptation.md`. Les mêmes réseaux sont
  essayés par `cargo test -p gnss-engine --test netrtk_sim`, avec en plus les pannes (entier faux
  injecté, saut non signalé, base muette).
- `cout` : temps de calcul par époque et mémoire, à 1 Hz. Tableau dans `cout.md`.
- `reseau-reel-simule.sh` : prouve que le passage sur données réelles lit bien le dossier du
  jeu 4. Les positions des stations y sont approchées et l'atmosphère simulée : ses chiffres ne
  disent **rien** des vraies stations.

### Marche à suivre sur les données réelles (un agent, PC avec Docker)

Les fichiers sont ceux du jeu 4 (`bench/mrtklib`, banc « lignes de base ») : dix stations RGP / EPN
(TLSE, TLSG, TLMF, MARS, AXPV, GRAS, LROC, CHIZ, BRMF, PUYV), RINEX à 30 s, éphémérides
radiodiffusées, ANTEX et coordonnées publiées. S'ils sont déjà dans `resultats/lignes-de-base`,
rien n'est retéléchargé. Compter une vingtaine de minutes, dont quinze pour l'image.

1. Image (elle contient maintenant `gnss-net` et ce dossier, sous `/banc-reseau`) :

   ```bash
   docker build -f bench/mrtklib/Dockerfile --build-arg MOTEUR_COMMIT="$(git rev-parse HEAD)" -t rtkc-banc-mrtklib .
   ```

2. Les essais sans Internet ; chacun doit finir par « OK », « réussi » ou « réussie » :

   ```bash
   docker run --rm rtkc-banc-mrtklib -c "python3 -m unittest discover -s /banc-reseau -p 'test_*.py'"
   docker run --rm -v "$PWD/resultats:/resultats" rtkc-banc-mrtklib -c "python3 /banc-reseau/coeur.py simule --work /resultats/reseau-simule"
   docker run --rm -v "$PWD/resultats:/resultats" rtkc-banc-mrtklib /banc-reseau/jeux/reseau-reel-simule.sh /resultats/reseau-reel-simule
   ```

3. Si le dossier du jeu 4 n'existe pas encore : le préparer (téléchargement, ≈ 150 Mo), et lire
   `resultats/lignes-de-base/preparation.md` comme pour le jeu 4.

   ```bash
   docker run --rm -v "$PWD/resultats:/resultats" -v "$PWD/bench/mrtklib/jeux:/banc/jeux" -e WORK=/resultats/lignes-de-base rtkc-banc-mrtklib jeux/lignes-de-base.sh preparer
   ```

4. Le passage : toutes les stations préparées, tous les jours, par sessions de 2 h (douze départs
   à froid par jour), liaisons jusqu'à 150 km.

   ```bash
   docker run --rm -v "$PWD/resultats:/resultats" -e WORK=/resultats/lignes-de-base rtkc-banc-mrtklib -c "python3 /banc-reseau/coeur.py reel"
   ```

5. Résultat : `resultats/lignes-de-base/reseau/resultat.md` (tableaux) et `resultat.json` (tout :
   le bilan de chaque session) ; par session, `reseau/<jour>/sNN.json` et `sNN.log`. Pour le verser
   au dépôt : copier `resultat.md` et `resultat.json` dans
   `bench/reseau/resultats/reel-<AAAAMMJJ>/`, avec un `README.md` qui dit le commit et ce que
   disent les chiffres. Ne pas verser `donnees/`.

6. Variantes utiles, à verser aussi si elles apprennent quelque chose (changer `WORK` n'est pas
   nécessaire : chaque passage remplace `reseau/` ; copier le dossier avant) :
   `--session-h 24` (le jour d'une traite : tenue des entiers dans la durée), `--systemes G` ou
   `--systemes E` (une constellation), `--max-km 50` (sans les longues liaisons),
   `--stations TLSE,TLSG,TLMF` (un triangle), `--jour 2026-299`, `--sessions-max 2` (essai rapide).
   `python3 /banc-reseau/coeur.py resumer` refait les tableaux sans recalculer.

Sans Docker (Linux) : `cargo build --release --bin gnss-net`, puis
`GNSS_NET=target/release/gnss-net python3 bench/reseau/coeur.py reel --work resultats/lignes-de-base`.

### Lire le résultat

Sur des données réelles il n'y a pas de vérité. Trois choses jugent le calcul :

- **La fermeture des triangles, par étage.** C'est le chiffre de la décision D2. « Non fermés »
  compte les satellites × époques où les entiers ont passé toute la validation et où pourtant
  le triangle ne ferme pas : un entier au moins était faux. Attendu : zéro en voie large ; en
  voie étroite, zéro ou presque, et **c'est la question posée**.
- **Les non comparables** (colonne du même nom) : satellites × époques dont les trois côtés ont
  un entier, mais formés de paires de fréquences différentes (Galileo E1 + E5a sur un côté,
  E1 + E5b sur un autre). Leurs entiers de voie large n'ont pas la même longueur d'onde : leur
  somme n'a pas de sens, ils ne sont ni contrôlés ni additionnés. Le cœur choisit **une** paire
  par constellation pour tout le réseau (`band_plan` dans `netrtk.rs`, indiquée sous le titre
  « Fermeture ») ; il ne reste des non comparables que si aucune paire n'est commune à toutes
  les bases. Avant cette règle (12/11/2026), ces triangles comptaient comme « non fermés » : sur
  le réseau du RGP, 80 des 128 non-fermetures de voie large venaient de là.
  Même chose pour le **code GPS L2** : un récepteur suit L2 P(Y) (`L2W`) et L2C (`L2X`, `L2L`,
  `L2S`) par deux boucles distinctes, dont les entiers diffèrent d'un nombre de cycles propre à
  chaque satellite. Le cœur choisit donc **un** code L2 pour tout le réseau (`l2_plan` dans
  `netrtk.rs`, indiqué sous le titre « Fermeture ») : L2W si toutes les bases l'enregistrent
  (en-tête RINEX) et qu'aucun récepteur n'y est douteux (UM980), sinon L2C si toutes l'ont,
  sinon aucun. Sans code commun, un triangle où une base entre par L2W d'un côté et par L2C de
  l'autre est « non comparable ». Avant cette règle (13/11/2026), chaque liaison prenait à sa
  première époque le code vu sur le plus de satellites, et ces triangles donnaient des groupes
  « sans majorité » repris à chaque époque.
  **Version fine (par défaut)** : une base qui suit réellement l'autre code sur nettement plus
  de satellites (au moins une fois et demie, compté sur ses mesures) le prend, sur toutes ses
  liaisons ; une liaison entre deux bases de codes différents combine les deux. La fermeture
  reste exacte, parce que chaque base entre dans tous ses côtés par le même signal. Cas réel :
  EXL2 (RGP) déclare L2W mais ne le suit que sur un tiers de ses satellites ; elle passe en
  L2C, écrit sous le titre « Fermeture » (« Bases sur un autre code »). Pour comparer :
  `coeur.py reel --code-l2 declare` (règle simple) ou `--code-l2 suivi` (version fine), soit
  `gnss-net --l2 declare|suivi`.
- **Les groupes sans majorité** (colonne « Sans majorité », par constellation) : satellites ×
  époques où les trois côtés ont un entier et la même paire de fréquences, mais où, dans la
  constellation, aucune somme n'est majoritaire (au moins trois satellites, tous en désaccord).
  Le cœur ne sait pas lequel est faux : il met tout le groupe en doute, le reprend et retire ses
  corrections. Ces cas n'entrent ni dans les contrôles ni dans les non fermés ; jusqu'au
  12/11/2026 ils n'apparaissaient nulle part (banc réel : 698 en GPS sur le RGP, 21 sur l'EPN,
  tous dans des triangles dont les côtés ne suivent pas le même code L2, L2W sur l'un et L2C
  sur l'autre). Attendu : zéro ; un chiffre élevé dans une seule constellation désigne un
  mélange de signaux, pas des entiers faux.
- **Trop peu de satellites** (colonne du même nom, par constellation) : satellites × époques
  où les trois côtés ont un entier et la même paire de fréquences, mais où la constellation n'a
  qu'un ou deux satellites dans ce cas. Avec moins de trois, aucune majorité n'est possible : ils
  ne sont ni contrôlés ni repris, et leurs corrections ne sont pas certifiées. C'est normal au
  début d'une session (les premiers entiers fixés) ; un chiffre élevé sur un triangle dit que la
  fermeture y contrôle peu.
- **Les entiers relâchés** (colonne « Relâchés ») : maintenus puis abandonnés par la
  surveillance. Quelques-uns sont normaux (mesures abîmées, satellite bas) ; beaucoup sur une
  liaison disent que la voie étroite s'y fixe mal.
- **La part fixée et le délai, par distance.** Ce que le réseau pourrait servir, et quand.

Ce que ce jeu ne peut pas dire : il n'a que **deux triangles** (Toulouse : 1, 9 et 9 km ;
Marseille, Aix, Calern : 24, 131 et 137 km, avec 1 250 m de dénivelé). Les liaisons LROC-CHIZ
(63 km) et BRMF-PUYV (113 km) sont seules : on y lit la part fixée et les entiers relâchés, pas
la fermeture. Pour des triangles de 30 à 60 km, il faut ajouter des stations du RGP et fournir
leurs coordonnées (voir « Paires et jours choisis » dans `bench/mrtklib/README.md`). Et ce sont
des récepteurs géodésiques à 30 s : rien sur les UM980, F9P et mosaic du réseau.
