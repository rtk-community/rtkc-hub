# Essai de charge du caster (10 novembre 2026)

Le **vrai caster C** du hub a été mis à l'épreuve en local avec la
flotte de rovers simulés (`gnss-sim flotte`, voir [docs/rover/flotte-simulee.md](../rover/flotte-simulee.md)),
par paliers de 100 à 10 000 rovers. Tout tournait sur une seule machine, en boucle locale
(127.0.0.1) : **aucun autre caster n'a été visé** (ni crtk.net, ni le serveur d'essai, ni la station d'essai).

**En bref : le caster a tenu 10 000 rovers connectés en même temps, sans aucune erreur,
avec un tiers d'un cœur de processeur et 57 Mo de mémoire.** L'essai s'est arrêté à la fin
des paliers prévus, pas sur une limite. La seule dégradation visible à 10 000 : la connexion
la plus lente passe de quelques millisecondes à 100 ms (p99) pendant la montée en charge.

## La machine

| | |
| --- | --- |
| Processeur | 4 cœurs virtuels Intel Xeon à 2,1 GHz (machine virtuelle) |
| Mémoire | 16 Go (15,7 Gio), sans swap |
| Système | Linux 6.18 |
| Descripteurs de fichiers | 20 000 par processus (limite dure, impossible à relever ici) |
| File d'attente TCP (`somaxconn`) | 4 096 |
| Ports locaux | 32 768 à 60 999 (28 232 ports) |

La machine était **partagée** avec d'autres travaux (compilations Rust d'autres sessions).
Voir plus bas « La garde de sécurité » : c'est ce qui a interrompu les six premiers essais.

## Le montage

- **Caster** : le fork du dépôt, construit avec `make caster`,
  exactement comme l'image Docker de production (`deploy/docker/caster.Dockerfile`) :
  options `-g`, **sans optimisation** (`-O`), et lancé **sans `-t`**, donc sur **un seul fil
  d'exécution** (comme la commande de l'image).
- **Écoute** : 127.0.0.1:12201.
- **Montages** : `NEAR` (virtuel, ligne de `deploy/caster/sourcetable.header`) et **9 bases**
  `BASE11` à `BASE33`, sur une grille de 3 × 3 autour d'Avignon (43,70 / 43,95 / 44,20 de
  latitude ; 4,45 / 4,80 / 5,15 de longitude, soit environ 28 km entre deux bases voisines).
- **Sources** : 9 `gnss-sim source` (1 Hz : MSM7 GPS, GLONASS, Galileo, BeiDou, 1230 ; 1005,
  1006, 1033 toutes les 10 s), chacune poussée au caster comme une vraie base (NTRIP v2,
  mot de passe dans `source.auth`). Environ 480 octets par seconde et par rover.
- **VBS** : non (il faut `vbsd`).

### Réglages du caster changés par rapport aux valeurs par défaut

| Réglage | Défaut | Essai | Pourquoi |
| --- | --- | --- | --- |
| `queue_size` de l'écoute (file `listen`) | 2 000 | 4 096 | montée à 500 connexions par seconde |
| Quota par adresse IP (`blocklist`) | sans limite si absent | `127.0.0.1 -1` (sans limite) | tous les rovers viennent de 127.0.0.1 |
| `log_level` | INFO | INFO (inchangé) | comme la production |

Le caster **n'a pas de nombre maximal de clients** dans sa configuration : la seule limite est
le quota par adresse IP (fichier `blocklist`) et la limite de descripteurs du processus
(20 000 ici ; 65 536 dans `docker-compose.yml`).

### La flotte

Fichier [`deploy/demo/flotte-charge-caster.toml`](../../deploy/demo/flotte-charge-caster.toml) :
10 000 rovers, temps réel (×1), départs mélangés entre les métiers, 500 connexions par
seconde, paliers de 60 s.

| Métier | Rovers | Montage |
| --- | --- | --- |
| tracteur (1 Hz) | 3 000 | NEAR |
| tracteur en autoguidage (GGA à 10 Hz) | 200 | NEAR |
| géomètre | 1 000 / 250 / 250 | NEAR / BASE11 / BASE33 |
| voiture (relevé routier, tunnels) | 1 500 | NEAR |
| moissonneuse | 800 | NEAR |
| piéton | 700 | NEAR |
| pulvérisateur | 600 | NEAR |
| drone (GGA à 5 Hz) | 500 | NEAR |
| base de contrôle fixe | 500 | BASE22 |
| bateau | 300 | NEAR |
| train | 200 | NEAR |
| ULM | 200 | NEAR |

**Garde de sécurité active**, réglages par défaut (machine au-dessus de 85 % de processeur
pendant 30 s, ou mémoire disponible sous 15 %), plus la surveillance du caster
(`--cible-nom caster --cible-rss-max-mo 1024 --cible-cpu-max 90`) : arrêt si le caster dépasse
1 Go, ou 90 % d'un cœur pendant 30 s (il n'a qu'un fil d'exécution : 90 % d'un cœur, c'est
la saturation).

## Les résultats, palier par palier

Essai complet (essai n° 7, 380 s, fin normale « fin des paliers »). Les temps du simulateur
sont rangés par classes : « 5 » veut dire « 5 ms ou moins », « 1250 » veut dire « entre 1 000
et 1 250 ms ». Le processeur du caster et du simulateur est en **% d'un cœur** (moyenne
pendant le palier, relevé toutes les 5 s) ; celui de la machine en % des 4 cœurs.

| Palier | Connectés | Connexion p50 / p95 / p99 (ms) | 1re trame p50 / p95 / p99 (ms) | Âge des corrections p50 / p95 / p99 (ms) | Erreurs | Caster : processeur | Caster : mémoire | Caster : descripteurs | Simulateur : processeur / mémoire | Machine | Débit vers les rovers |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 100 | 99 | 5 / 5 / 5 | 5 / 900 / 1000 | 1000 / 1000 / 1000 | 0 | 1 % | 13 Mo | 120 | 2 % / 6 Mo | 3 % | 50 Ko/s |
| 500 | 500 | 5 / 5 / 5 | 5 / 500 / 800 | 1000 / 1000 / 1000 | 0 | 4 % | 13 Mo | 520 | 6 % / 8 Mo | 4 % | 248 Ko/s |
| 1 000 | 996 | 5 / 5 / 5 | 5 / 700 / 1000 | 1000 / 1000 / 1000 | 0 | 6 % | 13 Mo | 1 020 | 11 % / 10 Mo | 8 % | 497 Ko/s |
| 2 000 | 1 992 | 5 / 5 / 5 | 5 / 600 / 900 | 1000 / 1000 / 1000 | 0 | 9 % | 16 Mo | 2 015 | 17 % / 15 Mo | 9 % | 987 Ko/s |
| 5 000 | 4 983 | 5 / 5 / 20 | 5 / 600 / 1000 | 1000 / 1000 / 1000 | 0 | 18 % (max 20 %) | 28 Mo | 5 012 | 30 % / 28 Mo | 15 % | 2,4 Mo/s |
| 10 000 | 9 972 | 5 / 30 / 100 (max 200) | 5 / 600 / 1000 | 1000 / 1250 / 1250 | 0 | 32 % (max 36 %) | 57 Mo | 10 005 | 49 % / 50 Mo | 20 % | 4,8 Mo/s |

Sur toute la durée : **0 erreur** de tout genre (ni `connexion_refusee`, ni `delai_connexion`,
ni `fin_flux`, ni `silence`) ; 209 coupures voulues par les scénarios (tunnels, zones
blanches), 133 reconnexions, **toutes réussies**. Aucune ligne d'avertissement ni d'erreur
dans le journal du caster, aucun client coupé pour retard (`dropping due to backlog`).

Comment lire ce tableau :

- **Connectés** un peu sous la cible : ce sont des rovers dans un tunnel ou une zone blanche
  au moment de la mesure (coupure voulue), pas des refus.
- **1re trame** : les rovers en NEAR reçoivent une trame tout de suite (p95 ≤ 12 ms) ; ceux
  branchés sur une base fixe (géomètres sur BASE11/BASE33, bases de contrôle sur BASE22)
  attendent l'époque suivante de la source, jusqu'à 1 s. C'est le rythme des sources, pas le
  caster.
- **Âge des corrections** : il mesure surtout **le moment de la seconde où les sources
  simulées émettent** (chaque source date ses trames de la seconde GPS entière écoulée et les
  envoie à un instant quelconque de la seconde suivante). D'un lancement à l'autre, l'âge
  médian a été de 1 000, 300 ou 100 ms selon ce décalage. Il faut donc comparer les paliers
  **d'un même essai** entre eux. Ici, l'âge moyen par rover sur tout l'essai est de 953 ms
  (médiane), 1 020 ms (p95), 1 038 ms (p99) : le caster ajoute au plus quelques dizaines de
  millisecondes, même à 10 000.
- **Bascules de base** : NEAR a bien changé de base pour les rovers qui se déplacent
  (208 bascules « Switching virtual source from BASExx to BASEyy » dans le journal du caster,
  176 vues par la flotte à travers la position de la base). La colonne « bascules de base »
  du rapport de flotte reste à 0 parce que `gnss-sim source` donne le même identifiant de
  station (42) à toutes les bases simulées.

### Où ça se dégrade

- Jusqu'à **5 000 rovers** : rien de mesurable, sauf la connexion la plus lente (p99) à
  20 ms.
- À **10 000 rovers** : la connexion p95 passe à 30 ms, p99 à 100 ms (max 200 ms), **pendant
  la montée** (500 nouvelles connexions par seconde avec 5 000 déjà servies, sur un seul fil
  d'exécution). L'âge des corrections du p95 passe de la classe « ≤ 1 000 ms » à « ≤ 1 250 ms » :
  quelques pour cent des trames arrivent un peu plus tard. Rien d'autre : pas de refus, pas de
  coupure, pas de retard qui s'accumule.
- Le processeur du caster croît à peu près **linéairement** : environ 3,2 % d'un cœur pour
  1 000 rovers (32 % à 10 000). La mémoire aussi : environ 5 Ko par rover (57 Mo à 10 000,
  dont environ 10 Mo à vide).

### Capacité atteinte et pourquoi l'essai s'est arrêté

**10 000 rovers, fin normale des paliers.** Ni la garde, ni le caster, ni les descripteurs
n'ont limité. Le caster n'a pas atteint sa limite sur cette machine : il restait environ deux
tiers d'un cœur. En prolongeant la droite, un cœur serait plein vers **25 000 à 30 000 rovers**
(estimation, non mesurée) ; avant cela, sur cette machine, on aurait buté sur la limite de
20 000 descripteurs par processus (caster comme simulateur) et sur les 28 000 ports locaux
(tous les rovers venant de la même adresse).

### Répétition : pas de fuite de mémoire

Un second passage directement à 10 000 rovers (60 s) sur le même caster, sans le relancer :
mémoire du caster stable à 53 Mo, pic de mémoire du processus (`VmHWM`) inchangé à 72 Mo,
0 erreur. Une fois tous les rovers partis, le caster garde environ 54 Mo (la mémoire libérée
n'est pas rendue au système, mais elle est réutilisée au passage suivant).

### Ce qui se passe à l'arrêt brutal de 10 000 connexions

Les arrêts de sécurité ont fermé d'un coup jusqu'à 2 000 connexions, et la fin de chaque
essai 10 000 : le caster est resté debout, ses descripteurs sont revenus à 20 (sources et
fichiers), aucune erreur au journal.

## Point d'attention : le volume du journal du caster

Avec `log_level: INFO` (la valeur de production, `deploy/caster/caster.yaml`), **10 000 rovers
en NEAR produisent environ 52 000 lignes par minute, soit 7 Mo par minute** (≈ 10 Go par jour).
80 % sont des lignes `dist_table from (…) closest bases …`, écrites à chaque recalcul de la
base la plus proche (au plus toutes les 10 s par rover, `sourcetable.c`, niveau `LOG_INFO`).

- En Docker (`docker-compose.yml`), le journal est limité à 5 fichiers de 10 Mo : à 10 000
  rovers, il ne garde que **7 minutes d'historique**.
- Sur un Raspberry Pi qui écrirait ce journal sur la carte SD, c'est une usure inutile.

Ce n'est pas une panne. Reproduction : la configuration ci-dessus, 1 000 rovers en NEAR qui
envoient une GGA par seconde, `grep -c dist_table caster.log` sur une minute (≈ 4 200 lignes
pour 1 000 rovers). Piste (non faite ici : on ne modifie pas le caster dans cet essai) : passer
cette ligne au niveau `DEBUG` dans le fork, ou la limiter aux changements de base.

## La garde de sécurité, et un défaut corrigé dans la flotte

Les **six premiers essais** ont été arrêtés par la garde (« processeur de la machine à
91–100 % depuis 30 s »), à 100, 500, 500, 1 000, 500 et 2 000 rovers. La cause n'était **pas**
l'essai : le relevé montre que le caster, le simulateur et les sources utilisaient moins de
10 % de la machine, et que **90 à 97 % venaient d'autres processus** (compilations Rust
d'autres sessions sur la même machine). La garde a fait son travail : elle protège la
machine, quelle que soit la cause. L'essai complet a été lancé une fois la machine calme
(moins de 15 % de processeur pendant 2 minutes) et n'a pas été gêné.

Ces arrêts ont montré un **défaut du rapport de flotte**, corrigé sur cette branche : quand la
garde arrêtait la flotte au milieu d'un palier, la ligne du palier donnait le nombre de rovers
encore connectés **pendant la fermeture** (« 500 rovers, 97 connectés ») au lieu du nombre
connecté au moment de l'arrêt (500, la capacité mesurée). La ligne prend maintenant le
nombre noté à l'arrêt (`sim_flotte/mod.rs`) ; essai automatique
`arret_pendant_un_palier_garde_les_connectes` (`sim_flotte/essais.rs`).

## Estimation pour un Raspberry Pi 5 (non mesuré)

**Ceci est une estimation, pas une mesure** : aucun essai de charge n'a été fait sur un Pi
(ni le serveur d'essai, ni un autre).

- **Processeur** : un cœur Cortex-A76 à 2,4 GHz fait sans doute entre la moitié et les
  quatre cinquièmes du travail d'un cœur de cette machine. Le caster n'utilisant qu'un fil
  d'exécution, 10 000 rovers prendraient de l'ordre de **40 à 65 % d'un cœur du Pi** ; les
  trois autres cœurs restent au hub, à PostgreSQL et au reste.
- **Mémoire** : environ 60 Mo pour 10 000 rovers : négligeable sur un Pi de 4 ou 8 Go.
- **Ce qui limiterait d'abord sur un Pi**, plutôt que le caster :
  - le **réseau montant** : 4,8 Mo/s ici (≈ 38 Mbit/s) avec des flux simulés de 480 octets par
    seconde ; de vrais flux MSM7 quatre constellations font plutôt 1 à 1,5 Ko/s par rover, soit
    **80 à 120 Mbit/s pour 10 000 rovers** ;
  - le **journal** du caster (7 Mo par minute à 10 000 rovers, voir plus haut) ;
  - les **descripteurs** : 65 536 dans `docker-compose.yml`, suffisant ;
  - de vrais rovers sur Internet (réseau mobile, latence, reconnexions en rafale) coûtent plus
    qu'une boucle locale.
- Une hypothèse prudente : **quelques milliers de rovers** sur un Pi 5 sont plausibles côté
  caster ; à vérifier sur un Pi de test, en commençant par quelques dizaines de rovers, garde
  active et `--cible-nom caster`, avec l'accord du propriétaire.

## Ce qui n'a PAS été essayé

- **VBS** (il faut `vbsd`) : seuls NEAR et les bases fixes.
- **TLS** (écoute chiffrée du caster).
- **Le hub** : API, back-office, QC, relais, génération de la sourcetable ; et **PostgreSQL**.
- De **vrais clients** venant d'adresses différentes (tous les rovers venaient de 127.0.0.1,
  sans quota par adresse), à travers un frontal ou Internet.
- Le caster **optimisé** (`-O2`) ou en **plusieurs fils** (`-t`).
- La **durée** : chaque essai a duré quelques minutes, pas des heures (voir
  endurance.md pour les campagnes longues).
- Plus de 9 bases, plus de 10 000 rovers, et le temps accéléré (qui multiplie les GGA).

## Refaire l'essai

Sur une machine de test, jamais vers un autre caster que celui lancé par le script :

```sh
sudo apt-get install -y libcrypt-dev libevent-dev libcyaml-dev libjson-c-dev libssl-dev
cargo build --release -p rtkc-hub --bin gnss-sim
ulimit -n 20000            # au moins 10 100 pour 10 000 rovers
./scripts/charge-caster.sh # caster + 9 sources + flotte par paliers, garde active
```

Le script construit le caster, écrit sa configuration dans un dossier temporaire (ou
`CHARGE_DIR`), lance les 9 sources, vérifie que les 9 bases sont en ligne, puis lance la flotte
(`deploy/demo/flotte-charge-caster.toml`, ou `FLOTTE=autre.toml`) avec
`--cible-nom caster --cible-rss-max-mo 1024 --cible-cpu-max 90`. Il écrit le rapport de flotte
(`rapport-charge-caster.md` et `.json`), le détail par rover, le journal du caster et
`releve.csv` (relevé toutes les 5 s par `scripts/charge-caster-releve.py` : processeur,
mémoire, descripteurs du caster et du simulateur, processeur de la machine et part des autres
processus, connexions établies). Code de sortie 3 : arrêt de sécurité. Si la colonne
`autres_cpu` du relevé est haute au moment de l'arrêt, c'est la machine qui était occupée par
autre chose : relancer quand elle est calme.
