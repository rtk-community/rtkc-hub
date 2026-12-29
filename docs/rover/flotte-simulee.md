# Flotte de rovers simulés

`gnss-sim flotte` lance de quelques rovers à **10 000 rovers** simulés en même temps. Chacun se
comporte comme un vrai client d'un métier donné : il se connecte au caster, envoie sa position
(GGA), reçoit les corrections, perd le signal sous un pont ou dans un tunnel, se reconnecte.
On s'en sert pour **éprouver le service** (le caster, NEAR, VBS, le hub), comme le feraient de
vrais clients, sans aucun matériel.

## Ce que la flotte mesure, et ce qu'elle ne mesure pas

Elle mesure, pour chaque rover, puis par métier et pour toute la flotte :

- le **temps de connexion** (jusqu'à la réponse « 200 » du caster) ;
- le **temps jusqu'à la première trame RTCM** ;
- les **octets** reçus et le **nombre de trames par type** (1005, 1074…) ;
- l'**âge des corrections** : heure GPS de réception moins l'époque des messages MSM (GPS,
  Galileo, QZSS, BeiDou ; pas GLONASS). L'horloge de la machine doit être à l'heure ;
- les **changements de base** NEAR ou VBS : l'identifiant de station de la 1005 qui change
  (« bascules de base »), et la position de la base qui bouge de plus de 10 m (VBS) ;
- les **coupures** voulues par le scénario (tunnels, zones blanches), les **reconnexions** et
  leur durée (de la nouvelle tentative à la première trame reçue) ;
- les **erreurs** par genre : `auth_401`, `montage_404`, `connexion_refusee`, `delai_connexion`,
  `fin_flux` (le caster a coupé), `silence` (plus rien reçu pendant 30 s), etc. ;
- l'empreinte du simulateur lui-même (mémoire, processeur), la limite de descripteurs, et
  l'état de la machine (processeur, mémoire libre) à chaque palier de charge.

Les temps sont donnés en **centiles** : p50 (la moitié des rovers fait mieux), p95, p99.

Elle **ne mesure pas la précision** : le simulateur ne fait **aucun calcul RTK**. La qualité
annoncée dans les GGA (autonome, flottant, fixe) est inventée à partir des événements du
scénario (arbres, haies, tunnels). Les corrections reçues sont seulement comptées et datées.

## Les métiers simulés

Chaque rover tire ses valeurs dans les intervalles ci-dessous, avec un générateur à **graine** :
avec la même graine, on rejoue exactement la même journée (mêmes trajets, mêmes coupures).
Le temps peut être **accéléré** (`echelle_temps`) : à ×10, une journée de tracteur de 6 h dure
36 min. Les corrections du caster, elles, arrivent toujours au rythme réel.

| Métier | Ce qu'il fait | Vitesse | Séance | GGA | Événements |
| --- | --- | --- | --- | --- | --- |
| `geometre` | marche d'un point à l'autre (15 à 150 m), stationne 30 s à 3 min sur chaque point, change parfois la hauteur de canne (1,5 à 2,5 m) ; reste sur un chantier de 150 à 400 m | 1 à 1,5 m/s | 1 à 4 h | 1 s | ~4 masques/h (arbres, bâtiments) de 20 s à 2 min : retombe en flottant ou autonome, puis revient en fixe ; ~0,5 reconnexion/h |
| `tracteur` | guidage, autoguidage : passes parallèles le long d'une ligne AB, écartées de 3 à 6 m, longues de 300 à 800 m, demi-tours en bout de champ | 2,2 à 3,5 m/s (8 à 12,6 km/h) | 4 à 10 h | 1 s (option `gga_hz` = 5 ou 10) | pertes brèves (2 à 10 s) près des haies en bout de champ ; rare zone blanche (0,1/h) |
| `moissonneuse` | passes de 9 à 12 m | 1 à 2 m/s | 6 à 12 h | 1 s | arrêt de 1 à 3 min pour vider la trémie toutes les 8 à 12 min |
| `pulverisateur` | passes de 24 à 36 m (rampe) | 3 à 5 m/s | 2 à 6 h | 1 s | remplissage de cuve de 10 à 20 min toutes les 45 à 90 min |
| `voiture` | relevé routier : route sinueuse sur des dizaines de km, feux rouges ; traverse les zones de plusieurs bases (bascules NEAR/VBS) | 13 à 36 m/s | 30 min à 2 h | 1 à 5 s | ~3 tunnels/h de 5 s à 1 min (plus de position ; une fois sur deux la connexion tombe aussi), ~6 ponts/h |
| `train` | voie peu courbe, gares tous les 10 à 30 km | 22 à 45 m/s | 1 à 3 h | 1 à 2 s | ~4 tunnels/h de 10 s à 1 min 30 |
| `bateau` | cap qui varie lentement, houle de ±0,8 m | 3 à 12 m/s | 2 à 8 h | 1 à 2 s | rare perte du réseau mobile au large (30 s à 5 min) |
| `drone` | décollage, montée à 2-4 m/s jusqu'à 100-120 m, quadrillage de lignes de 200 à 600 m espacées de 30 à 60 m, retour, atterrissage | 8 à 15 m/s | 15 à 30 min | 0,2 s (5 Hz) | se présente comme une passerelle MAVLink (`GPS_RTCM_DATA`) dans le User-Agent |
| `avion` | ULM, avion léger : roulage, montée à 300-3000 m, longues branches droites de 100 à 200 km, virages à 3°/s, descente | 40 à 70 m/s | 1 à 2 h | 1 s | bascules de base fréquentes ; perte du réseau en altitude (~1/h) |
| `navire` | cargo, ferry : longues routes droites, antenne à 15-40 m, houle de ±1 m | 5 à 12 m/s | 4 à 12 h | 1 s | perte du réseau mobile au large (~0,5/h, 1 à 15 min) |
| `drone_marin` | bateau sans équipage : lignes de sonde de 200 m à 1 km espacées de 10 à 50 m, antenne à 0,5-1,5 m de l'eau, clapot | 1,5 à 3 m/s | 2 à 6 h | 1 s | ~6 masques/h (vagues, quais), rare perte du réseau ; passerelle MAVLink |
| `drone_agricole` | épandage : vol à 2-5 m, passes de 100 à 400 m espacées de 4 à 9 m, retour, atterrissage | 3 à 8 m/s | 8 à 20 min | 0,2 s (5 Hz) | ~3 masques/h (haies) ; passerelle MAVLink |
| `helicoptere` | inspection de lignes, relevé laser : lignes de 2 à 8 km à 50-300 m de haut, retour, atterrissage | 20 à 45 m/s | 1 à 2 h | 1 s | ~2 masques/h, perte du réseau (~0,5/h) |
| `engin` | bulldozer, niveleuse : va-et-vient de 30 à 120 m sur un chantier | 0,8 à 2,5 m/s | 4 à 9 h | 1 s | masques près des bâtiments (5 à 40 s) ; arrêts de 30 s à 5 min |
| `pieton` | promenade dans un rayon de 300 à 800 m | 1 à 1,5 m/s | 30 min à 2 h | 1 s | masques occasionnels |
| `statique` | point fixe (base de contrôle) | 0 | 1 à 4 h | 1 s | rares masques |

Au démarrage, chaque rover passe quelques secondes en autonome, puis 10 à 40 s en flottant,
puis en fixe. Pendant un tunnel, il n'envoie plus de GGA.

Les anciens profils de `gnss-sim rover` (statique, pieton, agricole, vehicule, drone, fige,
saut) ne changent pas. Les nouveaux noms marchent aussi avec `gnss-sim rover`
(`… NEAR 43.95 4.81 600 tracteur`) ; `metier:drone` force le drone de métier.

## Le fichier de flotte

Exemple complet : [`deploy/demo/flotte-exemple.toml`](../../deploy/demo/flotte-exemple.toml)
(géomètres, tracteurs, moissonneuses, pulvérisateurs, voitures, drones, ULM, bateaux).

Tous les métiers ensemble, 10 000 rovers sur terre, en mer et en l'air :
[`deploy/demo/flotte-tous-metiers.toml`](../../deploy/demo/flotte-tous-metiers.toml).

```toml
[caster]
hote = "127.0.0.1"
port = 2101
utilisateur = "centipede"
mot_de_passe = "centipede"

[flotte]
graine = 42               # même graine = même journée
echelle_temps = 10        # temps accéléré ×10
duree_max_s = 7200        # plafond d'une séance (secondes simulées)
connexions_par_s = 20     # montée en charge
rapport = "rapport-flotte"    # rapport-flotte.json et rapport-flotte.md
# detail = "rovers.jsonl"     # une ligne par rover, facultatif
# paliers = [100, 500, 1000, 2000, 5000, 10000]
# palier_duree_s = 300

[[groupe]]
scenario = "tracteur"
nombre = 20               # 20 tracteurs…
centre = [44.05, 4.95]
rayon_km = 15             # … tirés au hasard dans un rayon de 15 km
montage = "NEAR"          # ou "VBS", ou le nom d'une base
gga_hz = 10               # facultatif
etalement_s = 60          # départs étalés sur une minute
```

Un groupe peut avoir ses propres `utilisateur` et `mot_de_passe`, sa `graine`, son
`decalage_s` (départ retardé). Le fichier peut aussi être en JSON (même structure).

## Lancer la flotte

Toujours contre un caster **de test** : la démo locale, un caster de banc, ou le faux caster
fourni. **Jamais contre crtk.net** (refusé par le programme) **ni contre le caster d'un client**
sans l'accord du propriétaire.

1. Sans aucun vrai caster, avec le faux caster de banc (neuf bases autour d'Avignon, montages
   `NEAR`, `VBS`, `BASE11` à `BASE33`) :

   ```sh
   gnss-sim caster-factice 127.0.0.1:2101 &
   gnss-sim flotte deploy/demo/flotte-exemple.toml
   ```

2. Contre la démo locale (`scripts/demo.sh`, caster sur le port 2101) : même commande ; la
   démo n'a qu'une base `CT01`, il n'y aura donc pas de bascule NEAR.

Le rapport s'affiche en Markdown et s'écrit dans `rapport-flotte.json` et `rapport-flotte.md`.

Options utiles : `--echelle 60`, `--duree-max 3600`, `--connexions-par-s 100`,
`--rapport chemin/prefixe`, `--detail rovers.jsonl`.

## Essais de charge (jusqu'à 10 000 rovers)

Lancer des milliers de rovers, c'est un **essai de charge du caster et du hub**. Il ne se fait
que sur une installation de test (la démo en Docker sur un PC, un banc comme la CI). **Jamais
sur le Raspberry Pi d'essai, ni sur crtk.net, ni sur un caster de production sans l'accord
explicite du propriétaire.** Le programme refuse crtk.net, et refuse plus de 50 rovers vers un
caster qui n'est pas local (machine, réseau privé, nom de service Docker) sans l'option
`--accord-proprietaire`.

### Montée par paliers

```toml
[flotte]
paliers = [100, 500, 1000, 2000, 5000, 10000]
palier_duree_s = 300
```

La flotte monte à 100 rovers, tient 5 min, note les centiles (connexion, première trame, âge des
corrections), les erreurs, le débit, le processeur et la mémoire de la machine ; puis passe à
500, etc. Le rapport montre ainsi **à partir de quand** les temps et l'âge des corrections se
dégradent. En mode paliers, les rovers restent connectés jusqu'à la fin (leur séance ne
s'arrête pas).

### Garde de sécurité (active par défaut)

La flotte **s'arrête d'elle-même** si la machine sature :

- processeur de la machine au-dessus de **85 %** pendant **30 s** (`--max-cpu`, `--fenetre-cpu`) ;
- mémoire disponible sous **15 %** (`--max-mem`) ;
- en option, un processus surveillé (le caster), par numéro (`--cible-pid`) ou par nom
  (`--cible-nom caster`) : mémoire au-delà de `--cible-rss-max-mo`, processeur au-delà de
  `--cible-cpu-max` (en % d'un cœur) pendant la même fenêtre.

À l'arrêt : plus aucune nouvelle connexion, toutes les connexions se ferment en quelques
secondes, le rapport est écrit avec la raison (« arrêt de sécurité : … ») et le nombre de
rovers connectés à ce moment (c'est la **capacité mesurée**), et le programme sort avec le
**code 3**. `--sans-garde` la coupe (à éviter). Les mêmes réglages existent dans la section
`[garde]` du fichier. Les seuils s'appliquent à la machine qui lance la flotte : si le caster
tourne sur la même machine, c'est bien lui qui est protégé.

### Descripteurs de fichiers

Chaque rover ouvre une connexion. Au départ, la flotte lit la limite (`RLIMIT_NOFILE`), la
relève jusqu'à la limite dure si besoin, et **refuse de partir** avec un message clair si les
rovers n'y tiennent pas (`ulimit -n 20000`, ou `LimitNOFILE=` pour un service). Si le caster
est sur la même machine, il lui faut aussi un descripteur par rover.

### Empreinte mesurée du simulateur

Une tâche légère par rover (pas de fil d'exécution par rover), un tampon de 1 Kio, seuls les
en-têtes RTCM sont lus. Mesures sur un PC de développement (4 cœurs, binaire `--release`,
faux caster dans un autre processus, mélange tracteurs 1 Hz, voitures, géomètres, temps réel) :

| Rovers connectés | Mémoire du simulateur | Débit reçu | Processeur de la machine (simulateur + faux caster) |
| --- | --- | --- | --- |
| 1 000 | 11 Mo | 59 Ko/s | 47 % (montée en charge en cours) |
| 5 000 | 28 Mo | 284 Ko/s | 54 % (montée en charge en cours) |
| 10 000 | 49 Mo (pic 51 Mo) | 572 Ko/s | 24 % (régime établi) |

Soit environ **5 Kio par rover**. Sur l'essai complet (100 s, montée à 1 000 connexions/s puis
paliers de 30 s), le simulateur a pris 26 s de processeur, un quart d'un cœur en moyenne ; le
faux caster 23 s et 33 Mo. Connexion et première trame : quelques millisecondes en local
(p99 ≤ 20 ms) ; aucune erreur. L'essai automatique `mille_rovers_empreinte` (1 000 rovers et le
faux caster dans le même processus, binaire de mise au point, temps ×10) vérifie qu'on reste
sous 64 Kio par rover ; il mesure environ 12 Kio, faux caster compris.

### Tous les métiers ensemble (29 décembre 2026)

`GRILLE=france FLOTTE=… ./scripts/charge-caster.sh`, palier de 45 s, machine d'essai de 4 cœurs, vrai caster C seul (ni hub, ni
base de données), 36 bases simulées sur la France, 10 000 rovers de 16 métiers à 500 connexions par seconde :

| Erreurs | Première trame (p50 / p95 / p99) | Âge des corrections (p99) | Caster | Simulateur |
| --- | --- | --- | --- | --- |
| 0 | 0 / 3 / 58 ms | 0,7 s | 27 % d'un cœur au plus, 45 Mo | 27 % d'un cœur, 29 Mo |

Ce palier court ne dit rien d'une journée entière, d'un vrai réseau, ni du hub complet.

### Limites attendues, honnêtement

- **Le simulateur** tient 10 000 rovers sur un PC ordinaire (voir ci-dessus). Le temps accéléré
  multiplie le nombre de GGA par seconde : pour un essai de charge, garder `echelle_temps = 1`.
- **Le caster** : chaque rover est une connexion TCP qui reçoit les corrections et envoie une
  GGA par seconde. Mesuré sur un PC de 4 cœurs : le vrai caster C a tenu 10 000 rovers sans
  erreur, avec un tiers d'un cœur et 57 Mo (essai de charge du caster,
  `scripts/charge-caster.sh`).
- **Le Raspberry Pi d'essai** : ce n'est **pas** une machine d'essai de charge (4 cœurs ARM, carte
  SD, réseau domestique). On n'y lance pas de flotte sans l'accord du propriétaire ; et même
  avec, on commence par quelques dizaines de rovers, avec la garde active et
  `--cible-nom caster`.
- **Le réseau** : 10 000 connexions vers une même adresse et un même port utilisent 10 000 ports
  locaux ; la plage par défaut de Linux (~28 000) suffit.
- **L'horloge** : l'âge des corrections compare l'heure de la machine à l'époque des trames. Une
  machine mal réglée donne des âges faux (voire négatifs).

## Où est le code

- `crates/hub/src/sim_scenarios.rs` : les métiers (trajectoires, arrêts, masques, coupures).
- `crates/hub/src/sim_flotte/` : la flotte (`mod.rs`), le client NTRIP allégé et le décodeur
  RTCM (`client.rs`), le rapport (`rapport.rs`), la garde de sécurité (`garde.rs`), le faux
  caster (`faux_caster.rs`) et les essais (`essais.rs`).
- `crates/hub/src/bin/gnss_sim.rs` : les commandes `flotte`, `caster-factice` et `rover`.
