# Hub et moteur VBS : ce que le hub montre et ce qu'il attend

Cette page décrit **seulement la partie hub** de l'intégration du moteur VBS (station de référence
virtuelle). Le code du moteur lui-même (le programme `vbsd`, ses correctifs et ses outils)
**n'est pas dans ce dépôt**. Le dépôt fournit la recette de son image
(`deploy/vbsd/Dockerfile`, qui le télécharge à un commit épinglé, sans correctif) et le
lanceur du conteneur (`deploy/vbsd/`). Le service `vbsd` du `docker-compose.yml` reste derrière le
profil `vbs-moteur`, que seul `deploy/vbsd/installer.sh` emploie : une panne du moteur n'arrête ni
l'installation ni la mise à jour du hub.

Le hub reste compatible avec un `vbsd` qui ne connaît rien de ce qui suit : tout ce que le hub lit en
plus est **facultatif**. Quand le moteur ne le fournit pas, Vigie écrit « non disponible avec ce
moteur », jamais une valeur supposée.

## État observé dans Vigie (Réseau › NEAR et VBS › VBS)

La carte « État du service » ne dit plus « Allumé » sur la seule foi de l'interrupteur. Sa pastille
et la carte « État observé » montrent séparément ce que le hub constate :

| Ligne | Ce que le hub vérifie |
|---|---|
| Programme vbsd installé | le fichier `VBSD_BIN` existe, est un fichier ordinaire et exécutable |
| Interrupteur | le réglage de Vigie (ou `VBS_ENABLE` comme valeur de départ) |
| Moteur, arrêts imprévus, versions | ce que le lanceur écrit dans `moteur-etat.json` (voir plus bas) |
| Fichiers de référence écrits par le hub | `base_cache.json` et `coordinates.json` présents dans `VBS_CONFIG_DIR` |
| vbsd connecté au caster | nombre de flux de bases que `vbsd` tire en ce moment du caster |
| Rapport du moteur | âge du rapport `runtime.json`, s'il existe (voir plus bas) |
| Qualité des positions | toujours « non vérifiée » : aucun état de service ne prouve une précision |

Ordre de la pastille : programme absent, conteneur du moteur arrêté ou moteur en panne (erreur), fichiers
non écrits (erreur), moteur pas encore en marche, puis l'état donné par le rapport du moteur s'il y en a
un, sinon « vbsd connecté au caster » (au moins un flux tiré), « En marche, aucun rover » (`vbsd` ne tire
de flux que pour un rover connecté) ou « vbsd ne tire aucun flux ». La carte de l'interrupteur dit « Allumé (réglage) » : c'est le
réglage, pas l'état du service.

Une réponse HTTP 200 d'un rover sur le point de montage VBS peut correspondre à un préchauffage ou
au relais d'une base physique : vérifier le flux avec un rover témoin.

## Ce que le hub lit du lanceur

Le lanceur fourni écrit `moteur-etat.json` dans `VBS_ETAT_DIR` (sans cette variable : dans le dossier de `VBSD_BIN`) à chaque changement, et au moins toutes les 20 s.
`GET /api/v1/vbs` en tire la clé `engine` :

- `state` : `absent` (programme non installé), `unknown` (lanceur qui n'écrit pas ce fichier), `invalid`,
  `silent` (rien depuis plus de 60 s : conteneur arrêté), `off`, `waiting` (références du hub attendues),
  `starting`, `running` (il répond sur son port), `failed` (arrêté de lui-même, sera relancé) ;
- `age_s`, `started_at`, `falls` (arrêts imprévus depuis le dernier allumage), `exit_code`, `cause`,
  `version` et `mrtklib` (commits compilés). Aucune position, aucune adresse.

L'adresse du conteneur et l'heure de son lancement sont ajoutées en commentaire au bloc `vbs:` du caster :
le caster ne cherche l'adresse de `vbsd` qu'à la lecture de sa configuration, et la relit donc quand le
moteur est installé ou recréé après lui.

## Ce que le hub lit du moteur (facultatif)

### Rapport d'état `runtime.json`

Lu dans le même dossier (`VBS_ETAT_DIR/runtime.json`), au plus 16 Kio, sans suivre de
lien symbolique. `GET /api/v1/vbs` (personnel seulement) ajoute la clé `runtime` :

- `state` : `disabled` (VBS éteint), `missing_binary`, `unknown` (aucun rapport : cas d'un `vbsd`
  qui n'en écrit pas), `invalid` (rapport illisible, incohérent ou daté de plus de 1 s dans le
  futur), `stale` (rapport de plus de 8 s), `configuration_pending` (références appliquées différentes de celles
  publiées par le hub), puis `ready`, `synthesizing`, `passthrough`, `mixed`, `degraded` ;
- `position_quality` : toujours `unverified` ;
- s'il est valide : âge, capacité (`limits`, `usage`), modes par tuile et par connexion, génération
  de références appliquée et demandée, âge maximal admis des observations, époques rejetées,
  exigence du centre dans l'enveloppe des bases, capacités annoncées (`zones`, `live_gnss_age`,
  `reference_reload` : vrai, faux, ou `null` si le moteur ne les donne pas) et, si présentes, une
  liste fermée de mesures (charge, préchauffage, refus de capacité, signaux GPS, étages de fixation
  EWL/WL/NL). Aucune autre clé n'est recopiée : en particulier aucune position.

Un processus en panne parmi plusieurs (`workers` > `healthy_workers`) met l'état à `degraded`.

### Distances dans `vbsd --decide`

Si le moteur écrit une ligne `distances: <rover→base> <rover→famille> <rover→centre> <rayon> <famille>`,
`GET /api/v1/vbs/decide` ajoute `rover_base_km`, `rover_family_km`, `rover_virtual_km`,
`cluster_radius_km` et `selected_family`. Sans cette ligne, ces champs valent `null` et Vigie
l'écrit. L'outil « Décision pour une position » est une simulation sur les fichiers du moteur : il
ne mesure pas la précision.

### Références appliquées (moteur supervisé)

Si un lien `VBS_ETAT_DIR/applied` pointe vers `ref-<empreinte>/`, `--decide` lit les fichiers de
cette génération (et ajoute `--require-inside-hull` si le fichier `inside-hull` y existe). Sans ce
lien, et sans fichier `supervised`, le comportement est celui d'avant : fichiers de `VBS_CONFIG_DIR`
et zones en service.

## Ce que le hub écrit en plus

- `reference-manifest.json` dans `VBS_CONFIG_DIR`, après `base_cache.json` et `coordinates.json` :
  empreintes SHA-256 des deux fichiers tels qu'ils sont publiés et leur génération (empreinte des
  deux empreintes). Un moteur qui l'ignore n'est pas gêné.
- Les écritures de ces fichiers sont sérialisées (verrou sur le dossier), pour qu'un ancien rendu
  n'écrase pas le suivant.

## Carte de couverture : ce que le hub en dit (`GET /api/v1/vbs/coverage/assessment`)

Les tuiles de la carte sont la décision de `vbsd --decide` au moment du calcul (table
`vbs_coverage`, route `GET /api/v1/vbs/coverage`, inchangée). Le hub C ajoute une lecture, propre
à lui (personnel seulement), que Vigie applique à la carte sans rien réécrire en base :

- **Âge du calcul** : date (`computed_at`) et âge (`age_s`). Au-delà de `VBS_COVERAGE_STALE_H`
  heures (**12 par défaut**), le calcul est « périmé » (`stale`) et Vigie l'écrit en bandeau. Raison
  du défaut : mh-poller refait le calcul au moins toutes les 6 h quand `vbsd` est là, plus tôt si
  les fichiers changent ; deux tours manqués veulent dire que le calcul ne se refait plus. Réglage
  accepté : plus de 0 et 8 760 h au plus, sinon le hub refuse de démarrer.
- **État de `vbsd`** (`engine`) : `disabled` (VBS éteint), `missing` (programme absent),
  `not_observed` (programme présent, mais ni flux de base tiré du caster ni rapport frais du moteur :
  le hub ne le voit pas en marche, sans pouvoir dire qu'il est arrêté) ou `running`. Éteint ou absent,
  ou calcul périmé, la carte est un **ancien calcul** (`historical`) : bandeau, tuiles pâlies, et
  « Ancien calcul » dans l'infobulle de chaque tuile.
- **Bases du calcul** (`bases`) : chaque base de rôle `master` ou `aux` dans la grappe d'au moins
  une tuile (à défaut, son maître), avec sa position (coordonnées de `vbsd` d'abord, sinon celles de
  la table des bases ; `null` si inconnue, jamais inventée), le nombre de tuiles servies et son état
  **actuel** : `active`, `silent` (aucune donnée depuis `VBS_LIVE_AFTER_S` secondes, 180 par défaut,
  le même seuil que celui des bases « en direct » du VBS), `quarantine`, `archived`, ou `unknown`
  (plus dans la table). Vigie les dessine sur la carte : active en vert, muette tiretée orange, en
  quarantaine tiretée rouge, archivée grise et barrée ; une base sans position est comptée dans la
  légende. Une tuile « station virtuelle » dont **aucune** base du calcul n'est active n'est plus
  couverte par le VBS : statut `near`, raison `bases_inactive` (les bases de chaque tuile sont dans
  `used`).
- **Portée** (`max_km`) : une tuile dont le centre est à plus de `VBS_COVERAGE_MAX_KM` km
  (**28 par défaut**) de **toute** base active de position connue est hors couverture (`out`,
  raison `too_far` ; `no_active_base` s'il n'y a plus aucune base active). Chaque tuile porte
  `active_km`, la distance de son centre à la base active la plus proche (toutes les bases actives
  de la table, pas seulement celles du calcul). Origine du défaut : 28 km est la portée du moteur en
  base simple donnée par le propriétaire pour cette carte ; aucune autre valeur de cette portée
  n'existe dans les fichiers du hub. Ne pas confondre avec `vbs_max_km: 60` du caster
  (`deploy/caster/caster-vbs.yaml`, aiguillage des rovers vers `vbsd`) ni avec
  `ROVER_MAX_DISTANCE_KM` (50 km d’origine, réglable dans NEAR pour le conseil au rover). Réglage accepté : plus de 0 et
  500 km au plus, sinon le hub refuse de démarrer. Avant, les décisions de `vbsd` étaient montrées
  sans aucune limite de distance : une tuile très loin de toute base pouvait rester « station
  virtuelle ».
- **Mer** (`sea_mask`) : le dépôt a déjà des fonds de carte (Natural Earth, domaine public :
  `monde.json` simplifié à 12 km puis `pays/<pays>.json` à 3 km près des côtes, embarqués dans le
  hub ; ceux qui servent au milieu des rovers et à la règle « mer » des bases). Une tuile « station
  virtuelle » dont le **centre** tombe en mer à plus de 4 km d'une côte (la marge du fond) ne propose
  plus de station virtuelle : statut `near`, raison `sea` (le caster servirait la base la plus
  proche). Près d'une côte, le milieu est incertain et rien ne change ; sans fond de carte,
  `sea_mask` vaut `false` et rien ne change non plus. Aucun téléchargement : seuls les fichiers déjà
  livrés servent. Limite : c'est le centre de la tuile qui compte ; une tuile côtière dont le centre
  est en mer peut couvrir un bout de terre.
- **Ordre des règles** : décision « hors couverture » de `vbsd` gardée ; puis portée (`too_far`,
  `no_active_base`) ; puis mer (`sea`) ; puis bases du calcul (`bases_inactive`).
- **Statut de chaque tuile** : `status` (`vbs` station virtuelle, `near` base la plus proche, `out`
  hors couverture), avec `engine_status` (la décision de `vbsd` telle quelle) et `why` (raison d'un
  écart, `null` sinon).

## Bases témoins (`VBS_WITNESSES`)

Liste de points de montage (noms exacts, séparés par des virgules, sans espaces), vide par défaut.
Une base témoin reste visible dans le hub, mais elle est exclue des fichiers du moteur, avec le motif
« station témoin exclue du calcul VBS » : elle peut servir de mesure indépendante.

## Essais côté hub

```sh
make -C c/rtkc-hub test-vbs-runtime            # lecture du rapport, empreintes, rendu Vigie FR/EN
make -C c/rtkc-hub test-vbs-runtime-valgrind
make -C c/rtkc-hub essai-vbs-vigie             # de bout en bout, faux vbsd, base jetable
make -C c/rtkc-hub test-vbs-couverture         # lecture de la carte de couverture, rendu Vigie FR/EN
make -C c/rtkc-hub test-vbs-couverture-valgrind
make -C c/rtkc-hub essai-vbs-couverture        # de bout en bout, tuiles écrites en base, base jetable
make -C c/rtkc-hub essai-vbs-decide            # vbsd --decide : fichiers et options (applied, supervised, inside-hull), faux vbsd
```

Ces essais n'utilisent jamais un vrai moteur : ils vérifient ce que le hub lit, écrit et affiche.
Ils ne disent rien de la précision, de la tenue en charge ni des pertes de FIX, qui demandent des
campagnes sur le moteur réel.
