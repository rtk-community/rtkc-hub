# Hub et moteur VBS : ce que le hub montre et ce qu'il attend

Cette page décrit **seulement la partie hub** de l'intégration du moteur VBS (station de référence
virtuelle). Le moteur lui-même (le programme `vbsd`, son image Docker, ses correctifs et ses outils)
**n'est pas fourni dans ce dépôt** : il se fournit à part. Le service `vbsd` du `docker-compose.yml`
reste derrière le profil `vbs` pour qu'il ne soit ni construit ni lancé sans ce moteur.

Le hub reste compatible avec un `vbsd` qui ne connaît rien de ce qui suit : tout ce que le hub lit en
plus est **facultatif**. Quand le moteur ne le fournit pas, Vigie écrit « non disponible avec ce
moteur », jamais une valeur supposée.

## État observé dans Vigie (Réseau › VBS)

La carte « État du service » ne dit plus « Allumé » sur la seule foi de l'interrupteur. Sa pastille
et la carte « État observé » montrent séparément ce que le hub constate :

| Ligne | Ce que le hub vérifie |
|---|---|
| Programme vbsd installé | le fichier `VBSD_BIN` existe, est un fichier ordinaire et exécutable |
| Interrupteur | le réglage de Vigie (ou `VBS_ENABLE` comme valeur de départ) |
| Fichiers de référence écrits par le hub | `base_cache.json` et `coordinates.json` présents dans `VBS_CONFIG_DIR` |
| vbsd connecté au caster | nombre de flux de bases que `vbsd` tire en ce moment du caster |
| Rapport du moteur | âge du rapport `runtime.json`, s'il existe (voir plus bas) |
| Qualité des positions | toujours « non vérifiée » : aucun état de service ne prouve une précision |

Ordre de la pastille : programme absent (erreur), fichiers non écrits (erreur), puis l'état donné
par le rapport du moteur s'il y en a un, sinon « vbsd connecté au caster » (au moins un flux tiré)
ou « vbsd ne tire aucun flux ». La carte de l'interrupteur dit « Allumé (réglage) » : c'est le
réglage, pas l'état du service.

Une réponse HTTP 200 d'un rover sur le point de montage VBS peut correspondre à un préchauffage ou
au relais d'une base physique : vérifier le flux avec un rover témoin.

## Ce que le hub lit du moteur (facultatif)

### Rapport d'état `runtime.json`

Lu dans le dossier du programme (`dirname(VBSD_BIN)/runtime.json`), au plus 16 Kio, sans suivre de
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

Si un lien `dirname(VBSD_BIN)/applied` pointe vers `ref-<empreinte>/`, `--decide` lit les fichiers de
cette génération (et ajoute `--require-inside-hull` si le fichier `inside-hull` y existe). Sans ce
lien, et sans fichier `supervised`, le comportement est celui d'avant : fichiers de `VBS_CONFIG_DIR`
et zones en service.

## Ce que le hub écrit en plus

- `reference-manifest.json` dans `VBS_CONFIG_DIR`, après `base_cache.json` et `coordinates.json` :
  empreintes SHA-256 des deux fichiers tels qu'ils sont publiés et leur génération (empreinte des
  deux empreintes). Un moteur qui l'ignore n'est pas gêné.
- Les écritures de ces fichiers sont sérialisées (verrou sur le dossier), pour qu'un ancien rendu
  n'écrase pas le suivant.

## Bases témoins (`VBS_WITNESSES`)

Liste de points de montage (noms exacts, séparés par des virgules, sans espaces), vide par défaut.
Une base témoin reste visible dans le hub, mais elle est exclue des fichiers du moteur, avec le motif
« station témoin exclue du calcul VBS » : elle peut servir de mesure indépendante.

## Essais côté hub

```sh
make -C c/rtkc-hub test-vbs-runtime            # lecture du rapport, empreintes, rendu Vigie FR/EN
make -C c/rtkc-hub test-vbs-runtime-valgrind
make -C c/rtkc-hub essai-vbs-vigie             # de bout en bout, faux vbsd, base jetable
```

Ces essais n'utilisent jamais un vrai moteur : ils vérifient ce que le hub lit, écrit et affiche.
Ils ne disent rien de la précision, de la tenue en charge ni des pertes de FIX, qui demandent des
campagnes sur le moteur réel.
