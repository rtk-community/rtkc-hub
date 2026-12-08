# Audit de la conservation des données (hub C, Station C, outils)

État : **constat du 08/12/2026, sur le commit `1fb4fb1a` de `main`. Aucun code n'est modifié.**
Ce document mesure et rapporte ; chaque correction proposée serait une PR à part.

Règle du propriétaire vérifiée ici :

1. **conservation de 6 mois au plus** (183 jours dans cette note ; fixé à **182 jours** par la
   décision D1 du 08/12/2026, § 7) ;
2. **purge à borne stricte** ;
3. **aucun identifiant ni donnée personnelle dans les journaux**.

Mots employés :

- **borne stricte** : après un passage de la purge, il ne reste rien de plus vieux que la limite,
  à la seconde près. Une purge « au jour près » ou « en nombre de fichiers » n'est pas stricte ;
- **ESSAYÉ** : prouvé par un essai sur des données fabriquées, sur 127.0.0.1 ;
  **LU** : constaté en lisant le code ; **SUPPOSÉ** : déduit, pas vérifié ;
- chemins abrégés : `H/` = `c/rtkc-hub/src/`, `M/` = `crates/hub/migrations/`,
  `S/` = `c_port/`.

## 1. Résumé

**La règle n'est pas respectée aujourd'hui.** Les purges qui existent marchent comme écrit (25
purges essayées, § 4), mais :

- **beaucoup de données ne sont jamais purgées**, dont des adresses IP : 6 tables du hub, les
  sessions de l'interface de la Station, les copies de sa configuration, les copies de la base
  faites lors d'une montée de PostgreSQL ;
- **aucun réglage n'est plafonné à 6 mois** : on peut demander 100 ans au hub, 11 millions
  d'années à la Station, et les positions des rovers peuvent être gardées 366 jours ;
- **aucune durée ne se règle dans le back-office** : tout passe par le fichier `.env` ;
- **les journaux contiennent des identifiants** : adresse IP complète, nom de compte, texte tapé
  dans le champ « identifiant » (donc parfois un mot de passe tapé au mauvais endroit), et le mot
  de passe généré du compte `admin` au premier démarrage ;
- **les journaux eux-mêmes n'ont pas de durée** : ils sont bornés en taille (5 × 10 Mo), pas en
  temps.

Bons points : aucun mot de passe ni jeton de configuration (`DATABASE_URL`, `JWT_SECRET`,
`MAPI_PASSWORD`) n'est sorti dans les journaux pendant les essais ; les jetons d'API ne sont gardés
que sous forme d'empreinte ; la position d'un rover est bien arrondie à 0,1° à la fin de sa session ;
le frontal n'écrit aucun journal d'accès ; aucun secret réel ni adresse IP publique réelle n'a été
trouvé dans les fichiers commités.

Compte des écarts : **11 graves, 19 moyens, 12 mineurs** (§ 6). Les décisions attendues du
propriétaire sont regroupées au § 7 (celles du 08/12/2026 y sont inscrites).

## 2. Périmètre et méthode

**Couvert** : le hub C (`c/rtkc-hub/`, 7 programmes), le schéma PostgreSQL qu'il utilise
(`M/`, 90 tables), la Station C (`S/station*/`, `deploy/station/`), les outils et le déploiement
(`deploy/`, `scripts/`, `tools/`, `docker-compose*.yml`, `.github/workflows/`, résultats commités
de `bench/`).

**Pas couvert** (à dire clairement) : le caster C (dépôt `rtk-community/caster`, hors mission), le
hub Rust et la Station Rust (le Rust sort ; les purges du hub C en sont la copie), le rover et
l'application Android, `c/rtkc-net`, les volumes de Ginan, `data/records` et `data/surveys`
(écrits par d'autres programmes que le hub C), et tout ce que la salle blanche interdit de lire.
Rien n'a été lancé sur le serveur d'essai ni sur la station d'essai, aucune connexion vers l'extérieur.

**Méthode** :

- inventaire par lecture, en quatre lots (tables, fichiers et journaux du hub, Station, outils) ;
- hub C construit tel quel (`make`, gcc-14, sans avertissement) et lancé sur 127.0.0.1 avec une
  base PostgreSQL 16 jetable et des secrets factices reconnaissables ;
- pour chaque purge : un enregistrement fabriqué **5 secondes avant** la limite et un autre
  **5 secondes après** (ou la veille, le jour même et le lendemain quand la purge travaille au
  jour), puis la vraie purge du dépôt (`mh-hubctl purge`, `mh-poller`, `mh_archive_purge`,
  `st_output_purge`, `find` de `backup.sh`, `purger()` de l'endurance) ;
- journaux : des requêtes porteuses de marqueurs factices (compte `jean.essai`, adresses de
  documentation `198.51.100.x` et `203.0.113.x`, faux mots de passe, faux jetons), puis recherche de
  ces marqueurs dans les journaux **et** dans une copie complète de la base.

Les scripts d'essai sont restés hors du dépôt (PR de documentation seule) ; leurs sorties utiles
sont recopiées au § 4.

## 3. Inventaire

Colonnes : donnée / où / durée réelle (valeur par défaut) / qui purge / borne stricte / identifiant
ou donnée personnelle.

### 3.1 Hub C : base PostgreSQL

La purge de la base est `mh_db_purge` (`H/watch_db.c:805-870`). `mh-poller` la lance à son
démarrage puis **toutes les heures** (`H/poller.c:1794-1806`) ; `hubctl purge` la lance à la main.
Toutes ses comparaisons sont `colonne < now() − durée` (`H/sql_rust.h:3138-3183`,
`H/watch_db.c:812-853`). Réglages : `RETENTION_DAYS` (30 par défaut, `H/config.c:541`),
`ROVER_TRACK_HOURS` (24), tous deux par variable d'environnement seulement.

**a) Tables purgées**

| Donnée | Table | Durée réelle (défaut) | Qui purge | Borne stricte | Identifiant |
|---|---|---|---|---|---|
| Trace fine des positions des rovers | `gga_points` | 24 h + 1 h au plus ; **réglable jusqu'à 366 jours** | `H/watch_db.c:812` | oui, à la seconde (ESSAYÉ) | **oui** : position précise, liée à la session |
| Connexions NTRIP des rovers | `sessions` (`kind='client'`), `rover_sessions` par cascade | 30 j + 1 h | `H/watch_db.c:843` | oui (ESSAYÉ) | **oui** : IP, port, logiciel, empreinte du compte, position arrondie à 0,1° à la fermeture (`H/poller.c:1209-1214`) ; altitudes non arrondies |
| Connexions des sources (Stations) | `sessions` (autres) | **120 j** (4 × 30) | `H/watch_db.c:846` | oui (ESSAYÉ) | **oui** : IP et logiciel de la Station |
| Alertes résolues | `alerts` | **120 j** après résolution | `H/watch_db.c:849` | oui (ESSAYÉ) | **oui** pour les alertes de sécurité (IP, nom tapé), voir G2 |
| Signalements de rover clos | `rover_flags` | **120 j** après clôture | `H/watch_db.c:852` | oui (ESSAYÉ) | **oui** : IP |
| Contrôle qualité, ciel, trafic, télémétrie, PPP, RTK, hybride, réseau, machine, sondes | `stream_qc`, `stream_sky`, `traffic`, `telemetry`, `base_ppp`, `base_rtk`, `base_hybrid`, `base_network_history`, `host_metrics`, `service_probe_results` | 30 j + 1 h | `H/watch_db.c:830-841` | oui (ESSAYÉ, les 10) | non |
| Événements de l'API des Stations | `station_events` | 30 j + 1 h | `H/watch_db.c:840` | oui (ESSAYÉ) | non (acteur `operator` / `hub`) |
| Rapports d'erreur | `error_reports` | 30 j + 1 h | `H/watch_db.c:831` | oui (ESSAYÉ) | **parfois** : nom de compte dans le texte (M8), point de montage, empreinte courte de l'IP |
| Réponses déjà données aux Stations | `station_idempotency` | 7 j + 1 h, fixe | `H/watch_db.c:815` | oui (ESSAYÉ) | non |
| Événements d'un appareil rover | `rover_events` | 7 j + 1 h, fixe | `H/rover_fond.c:562-564` | oui (ESSAYÉ) | identifiant d'appareil |
| Suivi d'une session de rover en cours | `rover_watch` | fin de session + 10 s | `H/rover_fond.c:152` | sans objet | identifiant d'appareil |
| Couverture VBS | `vbs_coverage` | refaite à chaque calcul | `H/vbs.c:1800` | sans objet | non |

« + 1 h » : la purge passe une fois par heure ; si `mh-poller` est arrêté, rien n'est purgé.

**b) Tables jamais purgées, qui grossissent** (aucune suppression par âge dans le code ; LU pour
toutes, ESSAYÉ pour celles marquées *)

| Donnée | Table | Identifiant |
|---|---|---|
| Adresses d'où chaque compte s'est connecté | `login_seen` * | **IP**, compte |
| Sessions du navigateur (même révoquées) | `user_sessions` * | **IP, navigateur**, compte |
| Journal de modération | `moderation_log` * | **IP et logiciel du rover coupé** (`H/routes_rovers.c:278`), préfixes IP, comptes, motif libre |
| Blocages d'adresses (même levés ou échus) | `ip_blocks` * | **IP** |
| Appareils Décipède vus | `decipede_seen` *, `decipede_served` | **IP**, identifiant du matériel |
| Demandes d'appairage (même closes) | `pairing_requests` | **IP**, position approchée et nom de la Station |
| Alertes jamais résolues, dont **toutes** les alertes de sécurité | `alerts` * | **IP, nom de compte, texte tapé** (G2) |
| Sessions, signalements jamais fermés | `sessions`, `rover_flags` * | IP |
| Questions posées à l'IA et réponses | `ai_requests` * | texte libre, compte |
| Demandes RINEX et PPK d'un rover (les fichiers partent après 24 h, pas la ligne) | `rinex_jobs` *, `ppk_jobs` * | appareil, plages horaires d'activité |
| Appareils rover révoqués, preuves d'effacement | `rover_devices`, `rover_erasures` * | appareil, propriétaire |
| Liens « mot de passe oublié » | `password_resets` | compte, empreinte du lien |
| Invitations et jetons de Station (même révoqués) | `station_invitations`, `station_invitation_batches`, `station_tokens` | empreintes, compte créateur |
| Positions successives des bases | `base_positions` | position d'une base (souvent un domicile) |
| Suivi divers sans personne | `station_generations`, `ssr_source_daily`, `station_updates`, `update_rollouts`, `receiver_updates`, `error_report_status`, `agent_proposals`, `abs_surveys`, `failover_requests`, `resource_applications`, `storage_applications`, `update_key_rotations`, `station_reference_declarations` | numéro ou nom de compte dans certaines |

**c) Tables d'état** (une ligne par objet, remplacée ou effacée avec l'objet ; pas de durée à
tenir) : `users`, `bases`, `benches`, `settings`, `transform_rules`, `vpn_peers`,
`vbs_coordinates`, `vbs_probes`, `ssr_sources`, `ssr_config`, `ssr_state`, `ssr_source_state`,
`watch_config`, `base_watch`, `base_atmo`, `base_*_state`, `base_rtk_links`, `base_network`,
`host_state`, `hub_instance`, `station_state`, `station_metadata`, `station_advice_state`,
`station_versions`, `rover_apps`, `ai_agents`, `ai_budget`, `decipede_network`, `update_releases`,
`receiver_firmwares`, `user_recovery_codes`, `ginan_state`, `public_casters`,
`public_caster_mountpoints`, `dns_credentials`, `resource_policy`, `service_probes`.
À noter : `bases.source_password`, `bases.remote_password`, `ssr_sources.password`,
`ssr_config.*_password` et `transform_rules.target_password` sont **en clair** (M2, ESSAYÉ pour
`bases.source_password`).

### 3.2 Hub C : fichiers

| Donnée | Où | Durée réelle (défaut) | Qui purge | Borne stricte | Identifiant |
|---|---|---|---|---|---|
| Archive RTCM des bases locales | `HUB_ARCHIVE_DIR/<base>/AAAAMMJJ/` | éteinte par défaut (`HUB_ARCHIVE_DAYS=0`) ; sinon N jours **+ jusqu'à 1 jour** + 1 h ; aucun plafond | `mh_archive_purge`, `H/archive_w.c:355-393`, chaque heure par `mh-qc` | **non** : au jour UTC (ESSAYÉ) ; **plus aucune purge si le réglage repasse à 0** (`H/qc_main.c:1698`, LU) | position de la base |
| Fichiers des travaux RINEX | `HUB_ARCHIVE_DIR/_jobs/<id>/` | 24 h après la fin + 1 h, fixe | `purge_jobs`, `H/rover_fond.c:520-552` | oui, à la seconde (ESSAYÉ) | lié à un appareil |
| Fichiers des travaux PPK (`rover.rtcm3`, `positions.csv`) | idem | 24 h après la fin + 1 h ; **jamais** si le travail ne finit pas (M18) | idem | oui quand elle passe (ESSAYÉ) | **oui : positions du rover** |
| Fenêtres de maintenance | `MH_MAINTENANCE_DIR/fenetres.jsonl` | **jamais purgé** | personne (`H/fenetres.c:619-725`) | — | **nom du compte**, motif libre ; fichier lisible par tous |
| Fichiers du caster (`source.auth`, `blocklist`, `sourcetable.dat`) | `CASTER_CONFIG_DIR` | refaits depuis la base chaque minute | `H/castercfg.c:750-786` | sans objet | comptes des sources, **IP bloquées** |
| Table de la passerelle WebSocket | `_jobs/.passerelle-ws` | 7 j, nettoyée seulement quand une session se crée | `H/rover_gw.c:191-194` | non (paresseuse) | identifiant d'appareil |
| Anciennes clés de signature | `HUB_UPDATES_DIR/signing.key.prev-*` | **jamais purgées** | personne (`H/updates.c:148`) | — | non (clé privée) |
| Versions de Station et firmwares publiés | `HUB_UPDATES_DIR` | jusqu'à suppression à la main | back-office | — | non |
| Restes après plantage (`*.tmp-*`, `.part`) | divers | jamais | personne | — | parfois des empreintes |
| Journal du hub | sortie d'erreur, captée par Docker | **5 × 10 Mo par service, aucune durée** (`docker-compose.yml:103-107`) | Docker, par taille | **non** | **oui**, voir § 5 |

### 3.3 Station C

| Donnée | Où | Durée réelle (défaut) | Qui purge | Borne stricte | Identifiant |
|---|---|---|---|---|---|
| Enregistrements RTCM et RINEX | `<dir>/AAAAMMJJ/` (`keep_days`) | 30 j + jusqu'à 1 jour ; **aucun plafond** (0 à 4 294 967 295 acceptés ; la page propose jusqu'à 3 650) | `st_output_purge`, `S/station-rinex/src/st_rinex_run.c:825`, **seulement quand une trame arrive** (`S/station-chaines/src/st_chaines.c:1840`) | **non** : au jour UTC, 32 jours au plus par passage (ESSAYÉ) | position précise de la base |
| Sessions de l'interface | `secrets/sessions.json` | **aucune fin** (16 au plus ; cookie de 400 jours) | personne (`S/station-reseau/src/st_uiauth.c:825-851`) | — (ESSAYÉ : acceptée à + 3 650 jours) | **IP complète, navigateur** |
| Copies de la configuration avant chaque changement | `station.toml.avant-*` | **jamais purgées** | personne (`S/station/src/st_files.c:688`) | — | **position précise, comptes, adresse e-mail, adresses de notification** |
| Journaux `reglages`, `advice`, `corrections`, `firmware`, `backups` (`.jsonl`) | dossier de la Station | **jamais purgés**, sans taille maximale | personne | — (ESSAYÉ : lignes de 2018 gardées) | réglages changés (comptes, adresses) |
| Historique des états | `journal-etats.jsonl` | 500 lignes, **pas d'âge** | réécriture (`S/station/src/st_etats.c:244`) | non (ESSAYÉ : ligne de 2020 gardée) | textes d'erreur |
| Journaux d'envoi et d'alertes | `push.jsonl`, `notifications.jsonl` | jusqu'à 8 Mio, puis plus rien n'est écrit ; jamais vidés | personne | — | nom de la station |
| Sauvegardes chiffrées | `[backup] dir` ou distant | 14 archives × 24 h ; **jusqu'à 365 × 168 h ≈ 7 ans** | `S/station-diag/src/st_backup.c:1340-1343, 1513-1517` | non : en **nombre** (LU) | recopient `secrets/` (sessions avec IP) et les fichiers jamais purgés |
| Appairage et corrections | `secrets/enrollment-<id>.json`, `correction-intents/` | **jamais effacés** | personne | — | clé privée ; point de montage |
| Historiques de mise à jour | `bin/history/`, `receiver/history/` | jamais purgés | personne | — | non |
| Journal du service | journald (ou Docker 5 × 10 Mo) | **aucune durée fixée** par l'installation | système, par taille | non | **IP des visiteurs et des rovers** (§ 5.2) |
| Journal en mémoire, historiques de surveillance | mémoire | 2 000 lignes ; 24 h | écrasement | sans objet | comme le journal |
| Rapport de diagnostic exporté | produit à la demande | non gardé | — | — | **oui**, mal masqué (G7) |

### 3.4 Outils et déploiement

| Donnée | Où | Durée réelle (défaut) | Qui purge | Borne stricte | Identifiant |
|---|---|---|---|---|---|
| Copie quotidienne de la base, en clair | `backups/hub-*.sql.gz` | « 14 jours » annoncés, **15 à 16 réels** ; `BACKUP_KEEP_DAYS` sans plafond | `deploy/backup.sh:45` (`find -mtime +14`) | **non** (ESSAYÉ) | **toute la base** |
| Copies d'une montée de PostgreSQL | `backups/hub-pgNN-avant-montee-*.dump`, `*.globals.sql`, volume `…-pgNN-DATE` | **jamais purgées** | personne (`deploy/postgres/monter-postgresql.sh:227-266, 330`) | — (ESSAYÉ : le `find` ne les voit pas) | **toute la base en clair + empreinte du mot de passe `hub`** |
| Sauvegarde chiffrée | `backups/chiffrees/`, distant | 14 archives ; purge sautée si l'archivage échoue | `deploy/host/rtkc-hub-backup.sh:97, 106-107` | non : en nombre (LU) | toute la base, chiffrée |
| Mesures d'endurance (le serveur d'essai et écoute de la station d'essai) | `mesures-AAAA-MM-JJ.csv` | 46 jours | `deploy/endurance/common.py:49-52`, `ecoute-54/journal.py:224-235` | au jour (ESSAYÉ) | non |
| Incidents, rapports et bilans d'endurance | `incidents.csv`, `rapport-*.md`, `bilan-*.md` | **jamais purgés** | personne | — | **nom du compte** qui a déclaré une fenêtre |
| Fenêtres et maintenances déclarées | `fenetres.jsonl`, `journal.jsonl` | **jamais purgés** | personne | — | **nom du compte** |
| Journaux Docker de tous les services | `/var/lib/docker/containers/` | 5 × 10 Mo, **aucune durée** | Docker | non | hub : oui (§ 5) ; caster : journal d'accès, contenu **non lu** (salle blanche) |
| journald de la machine | `/var/log/journal` | **aucune durée fixée** | personne en routine | non | compte `sudo`, code de l'assistant de la Station |
| Fichiers laissés sur le Pi par les scripts | `~/rapports-rtkc-*.json`, `~/raccordement-station/`, `essais/` | **jamais purgés** | personne | — | clé privée WireGuard dans `raccordement-station` |
| Artefacts de CI | GitHub | 3, 7 ou 30 jours ; **non fixé** pour `banc-moteur.yml:94` et `fuzz.yml:88` | GitHub | oui | non |
| Résultats de bancs commités | `bench/**/resultats/` | pour toujours (Git) | — | — | coordonnées au millimètre de l'antenne de la station d'essai (M15) |
| Certificats et compte Let's Encrypt | volume `frontal-certs` | sans fin | personne | — | adresse e-mail de contact |

## 4. Essais de borne

Tous sur 127.0.0.1, données fabriquées. « −5 s » = enregistrement plus vieux que la limite de
5 secondes (il doit partir) ; « +5 s » = plus jeune de 5 secondes (il doit rester).

### 4.1 Purge de la base du hub C (`mh-hubctl purge`)

Deux lignes par table, puis la purge (0,02 s). Essai fait avec `RETENTION_DAYS=183`, puis avec la
valeur par défaut (30).

```
18 lignes supprimées
table                    colonne      limite     restant : écart à la limite
gga_points               at           24 h       4 s
station_idempotency      created_at   7 j        4 s
stream_qc                at           183 j      4 s
telemetry, base_ppp, base_rtk, base_hybrid, base_network_history,
stream_sky, host_metrics, station_events, service_probe_results : 4 s
error_reports            last_at      183 j      4 s
traffic                  minute       183 j      4 s
sessions(client)         ended_at     183 j      4 s
sessions(source)         ended_at     732 j      4 s
alerts(résolues)         resolved_at  732 j      4 s
rover_flags(fermés)      closed_at    732 j      4 s
jamais fermés, vieux de 3 ans, encore là : sessions=1 alerts=1 rover_flags=1
```

Lecture : dans les 18 cas, la ligne « −5 s » est partie et la ligne « +5 s » est restée (il lui
reste 4 s). **Ces 18 purges sont à borne stricte.** Mais :

- avec 183 jours, trois d'entre elles gardent **732 jours** (4 fois le réglage) ;
- ce qui n'est jamais fermé ou résolu ne part jamais, même vieux de 3 ans ;
- valeurs du réglage : `0` et `-5` → « au moins 1 jour attendu, séries et sessions non purgées »
  (la purge s'arrête presque entièrement) ; `100000` → accepté sans un mot (ramené à 36 500 jours) ;
- `ROVER_TRACK_HOURS=8784` (366 jours) → accepté, borne tenue à 366 jours.

### 4.2 Purge horaire des rovers (`mh-poller`)

```
rover_events (limite 7 j) restants, écart à la limite : -1 s
dossiers _jobs restants (1 = fini depuis 24 h + 5 s, 2 = 24 h − 5 s) : ppk2 rinex2
lignes rinex_jobs restantes : rinex1 rinex2 ; ppk_jobs : ppk1 ppk2
vieux de 3 ans, encore là après la purge : login_seen = 1, user_sessions = 1,
  moderation_log = 1, ip_blocks = 1, ai_requests = 1, decipede_seen = 1,
  rover_erasures = 1, alerts (sécurité) = 1
```

Lecture : la purge à 7 jours et celle des fichiers à 24 h sont strictes (le « −1 s » est la ligne
« +5 s », lue 6 secondes plus tard : elle partira au passage suivant). Les **lignes** des travaux
restent alors que leurs fichiers sont partis. Les huit tables du bas ne sont purgées par rien.

### 4.3 Archive RTCM du hub C (`mh_archive_purge`, appelée par un petit programme hors dépôt)

```
maintenant = 2026-12-08 12:00:00 UTC, 183 jours, limite exacte = 2026-06-08 12:00:00 UTC
2 dossiers de jour effacés ; restants : 20260608 20260609
à 23:59:59 UTC, restants : 20260608 20260609   (le 08/06 00:00 a alors 183 j 23 h 59 min 59 s)
à 00:00:00 UTC le lendemain, restants : 20260609
```

Lecture : la purge travaille **au jour entier**. Une donnée peut rester **un jour de plus** que le
réglage. Pas stricte.

### 4.4 Station C (`st_output_purge` et sessions, programme d'essai hors dépôt)

```
[purge] 30 j, midi : limite calculée=20261108 ; 20261107 EFFACÉ ; 20261108 GARDÉ ; 20261109 GARDÉ
[purge] 30 j, 2026-12-08 23:59:59 : 20261108 GARDÉ
[purge] 30 j, 2026-12-09 00:00:00 : 20261108 EFFACÉ
[purge] 183 j : 20260607 EFFACÉ ; 20260608 GARDÉ ; 20260609 GARDÉ
[purge] jour 20200101 avec un sous-dossier, keep 30 -> GARDÉ
[purge] 40 jours de 2020 périmés, une passe : 8 restent
[config] keep_days = 0, 183, 184, 3650, 4294967295 : lecture acceptée, validation 0
[sessions] jeton présenté à +182, +183, +184, +401, +3650 j : ACCEPTÉ
[etats] une ligne de 2020 gardée ; [jsonl] reglages.jsonl : lignes de 2018, 2019, 2020 gardées
```

Lecture : même défaut qu'au § 4.3 (au jour, donc jusqu'à un jour de trop), plus trois autres :
32 jours au plus par passage, un jour qui contient un sous-dossier n'est jamais effacé, et aucun
plafond. Les sessions n'expirent jamais.

### 4.5 Outils

```
== deploy/backup.sh:45 : find -name 'hub-*.sql.gz' -mtime +14 -delete
restent : hub-age-335h  hub-age-336h  hub-age-359h  hub-pg16-avant-montee-ancien.dump (400 jours)
== deploy/endurance/common.py:49-52 (maintenant 2026-12-08 12:00 UTC, limite 2026-10-24)
restent : incidents.csv, mesures-2026-10-24.csv, mesures-2026-10-25.csv
== deploy/endurance/ecoute-54/journal.py purger()
restent : mesures-2026-10-24.csv, mesures-2026-10-25.csv
```

Lecture : une copie de la base vieille de 359 h (presque 15 jours) est encore là alors que 14 jours
sont annoncés ; la copie de montée de PostgreSQL, vieille de 400 jours, n'est pas vue par la
purge. L'endurance garde 46 jours de mesures, au jour près ; `incidents.csv` reste.

### 4.6 Purges non essayées

- Sauvegardes chiffrées du hub et de la Station : il faut une clé `age` et une vraie archive.
  Preuve par lecture (borne en nombre).
- journald et Docker : pas de machine réelle. Preuve par lecture des fichiers de déploiement.
- Les trois cas où un fichier PPK reste pour toujours (M18) : lus, pas provoqués.

## 5. Identifiants trouvés dans les journaux

### 5.1 Hub C, journaux produits par les essais

`mh-backoffice`, `mh-poller`, `mh-qc`, `mh-transform`, `mh-host` et `mh-hubctl` lancés avec
`MH_LOG=debug`. Le journal part sur la sortie d'erreur sans aucun masquage (`H/log.c:55-69`) ; les
avertissements et erreurs sont aussi copiés dans la table `error_reports`
(`H/journal.c:158-209`), où seules les adresses IPv4 publiques sont masquées.

| # | Ce qui est écrit (valeurs d'essai) | Ligne de code | Où cela reste |
|---|---|---|---|
| J1 | `compte « admin » créé ; mot de passe généré, affiché une seule fois : <mot de passe>` | `H/bootstrap.c:63-66` | journal du conteneur |
| J2 | `Rafale d'échecs de connexion (adresse 198.51.100.21)` | `H/routes_comptes.c:66, 740-748`, écrit par `H/comptes.c:270` | journal **et** table `alerts`, jamais purgée |
| J3 | `Rafale d'échecs de connexion (compte « jean.essai », dernière adresse 198.51.100.21)` ; même ligne avec `compte « MDP-TAPE-DANS-LE-NOM-FACTICE »` quand un mot de passe est tapé dans le champ identifiant | `H/routes_comptes.c:750-758`, `H/comptes.c:270` | journal et `alerts` |
| J4 | `Identifiant piège « root » essayé depuis 198.51.100.22` | `H/routes_comptes.c:875-883`, `H/comptes.c:270` | journal et `alerts` |
| J5 | `Connexion de l'administrateur « admin » depuis une adresse jamais vue : 198.51.100.23` | `H/routes_comptes.c:786-796`, `H/comptes.c:270` | journal et `alerts` ; l'adresse va aussi dans `login_seen` et `user_sessions` |
| J6 | `compte admin : tous les appareils déconnectés (2)` | `H/routes_comptes.c:1110` | journal et `error_reports` |
| J7 | `GET /api/v1/decipede/JETON-DECIPEDE-FACTICE-555/config.json -> 404` (niveau `debug` seulement) | `H/server.c:191` | journal |
| J8 | `requête refusée : nom d'hôte « essai-hote.invalid » inattendu` (une ligne par requête, sans limite) | `H/router.c:183` | journal et `error_reports` |

Recherche des marqueurs dans la copie de la base après ces essais : adresses `198.51.100.x` dans
`alerts` (7 lignes), `login_seen` (2), `user_sessions` (2) ; `jean.essai` et le faux mot de passe
tapé dans le champ identifiant dans `alerts` ; le mot de passe NTRIP généré à l'inscription d'une
base, **en clair** dans `bases`.

**Cherchés et non trouvés** (bon point) : `DATABASE_URL` et son mot de passe, `JWT_SECRET`,
`MAPI_PASSWORD`, les faux mots de passe envoyés à la connexion, les jetons `Bearer`, le jeton d'API
rendu à l'inscription (gardé sous forme d'empreinte), l'adresse e-mail et la position envoyées à
l'inscription (absentes du journal).

**Lus dans le code, pas déclenchés** (même gravité que J2 à J6) : nom de compte et IP après une
réinitialisation de mot de passe (`H/routes_comptes.c:1468`) ; nom de compte à une demande d'oubli,
sans être connecté (`:1376`) ; nom de compte à la fermeture d'une session et au changement de mot
de passe (`:1072`, `:1193`) ; compte qui déclare ou annule une fenêtre de maintenance
(`H/routes_maintenance.c:167, 201`) ; nom et IP d'une Station à l'appairage
(`H/routes_pairing.c:799-805, 1115-1122`) ; IP d'une source refusée hors tunnel
(`H/poller.c:661-664`) ; IP d'un appareil qui balaye les ports (`H/routes_host.c:120-153`) ;
erreurs PostgreSQL recopiées en entier, dont les lignes `DETAIL` peuvent citer des valeurs
(`H/resp.c:315`, SUPPOSÉ).

**Non reproduit** : un `DATABASE_URL` mal formé qui ferait écrire son mot de passe par la
bibliothèque PostgreSQL (`H/db.c:50-57`). Avec cinq adresses mal formées, `mh-hubctl check` n'a
rien écrit du tout en 40 secondes et ne s'est pas arrêté : pas de fuite vue, mais ce silence est
lui-même à regarder (m12).

### 5.2 Station C

`st_log` écrit le message en clair sur la sortie d'erreur, donc dans journald
(`S/station-diag/src/st_system.c:248-262`) ; seule la copie gardée en mémoire masque les codes de
l'assistant. ESSAYÉ : une ligne d'essai `ntrip://u:factice@192.0.2.10/M` ressort telle quelle.
Aucun appel trouvé qui écrive un mot de passe, un jeton entier ou une position (LU, 146 appels).
Appels qui écrivent une adresse IP complète (LU) :

| Ce qui est écrit | Ligne de code |
|---|---|
| `connexion : session ouverte pour <IP> (appareil <id>)` | `S/station-reseau/src/st_api.c:308` |
| `connexion : lien de réinitialisation envoyé (demande de <IP>)` | `S/station-reseau/src/st_api.c:502` |
| `caster local … : rover <IP:port> sur <point de montage>` | `S/station-chaines/src/st_chaines.c:1332` |
| `caster local … : rover <IP:port> parti` | `S/station-chaines/src/st_chaines.c:1299` |
| `serveur tcp … : client <IP:port>` | `S/station-chaines/src/st_chaines.c:1560` |
| `relais du récepteur : connexion de <IP> refusée (ouvert pour <IP>)` | `S/station-appairage/src/st_webrelay.c:187` |
| `relais vers l'interface du récepteur <IP> ouvert pour <IP>` | `S/station-appairage/src/st_webrelay.c:272` |

### 5.3 Outils

Aucun `set -x`, aucun `curl -v`. Trouvé (LU) :

| Ce qui est écrit | Ligne de code |
|---|---|
| `Compte : admin / <mot de passe généré>` à la fin de l'installation (donc dans tout journal de la session, dont la CI) | `deploy/install.sh:494` |
| nom du compte Linux ou du back-office qui déclare une fenêtre, recopié dans `incidents.csv`, les rapports et les courriels | `deploy/maintenance-fenetre.sh:74`, `deploy/endurance/fenetres.py:67-68`, `collect.py:257-258` |
| mots de passe passés en argument de commande (visibles un instant dans la liste des processus) | `scripts/rapports-export.sh:19`, `rtk-reel.sh:37`, `essai-pi.sh:30`, `station-raccordement.sh:37`, `api-station-banc.sh:32`, `H/hubctl.c:345, 400` |
| code de l'assistant de la Station relu dans journald | `deploy/station/install.sh:596-607` |

## 6. Écarts

Chaque écart : preuve, correction proposée, décision attendue. Toute correction suit les règles du
dépôt : C23, éteinte ou neutre par défaut quand elle change un comportement, un sujet par PR,
essai rouge avant et vert après.

### 6.1 Graves

**G1. Hub : des adresses IP gardées sans fin dans six tables.**
Preuve : § 3.1 b, § 4.2 (lignes de 3 ans encore là), § 5.1 (adresses d'essai retrouvées dans
`login_seen` et `user_sessions`).
Correction : ajouter ces tables à `mh_db_purge` (`login_seen` sur `last_seen` ; `user_sessions` sur
`revoked_at` ou `last_seen` ; `ip_blocks` levés ou échus ; `decipede_seen` sur `last_seen_at` ;
`pairing_requests` closes ; `moderation_log` sur `at`), avec un essai de borne par table.
Décision : durée du journal de modération (voir D3) ; le reste suit la règle des 6 mois.

**G2. Hub : les alertes de sécurité écrivent l'adresse IP et le texte tapé dans le champ
« identifiant », dans le journal et dans la base, et ne sont jamais purgées.**
Preuve : § 5.1 J2 à J5 ; un mot de passe tapé au mauvais endroit est ressorti en clair ; aucune
résolution automatique des alertes de connexion n'a été trouvée (LU), et seules les alertes résolues sont purgées (§ 4.2).
Correction : ne plus écrire le texte tapé pour un compte qui n'existe pas (dire « compte inconnu ») ;
tronquer l'adresse dans le message (par exemple `198.51.100.x`) et garder l'adresse entière
seulement dans `login_seen`, purgée ; purger aussi les alertes non résolues trop vieilles.
Décision : D4.

**G3. Le mot de passe généré du compte `admin` part en clair dans le journal.**
Preuve : § 5.1 J1 (hub C) ; `deploy/install.sh:494` (installation). Le commentaire du code dit
« jamais par le journal », mais la sortie d'erreur **est** le journal du conteneur.
Correction : écrire ce mot de passe dans un fichier lisible par root seul, effacé à la première
connexion, et n'afficher que son chemin ; ou obliger `ADMIN_PASSWORD` au premier démarrage.
Décision : D5.

**G4. Station : les sessions de l'interface n'expirent jamais et gardent l'adresse IP et le
navigateur.**
Preuve : § 4.4 (acceptée à + 3 650 jours), `S/station-reseau/src/st_uiauth.c:770-771, 825-851`.
Correction : refuser et effacer une session non vue depuis N jours (N ≤ 183, réglable) ; ne garder
que le début de l'adresse.
Décision : D2 (durée).

**G5. Station : une copie complète de la configuration est gardée à chaque changement, pour
toujours.**
Preuve : `S/station/src/st_files.c:688` (LU). Ces copies contiennent la position précise, les
comptes, l'adresse e-mail et les adresses de notification.
Correction : garder les N dernières copies et rien au-delà de 183 jours.
Décision : nombre de copies à garder (proposé : 10).

**G6. Station : la purge des enregistrements ne tourne que si des trames arrivent.**
Preuve : `S/station-chaines/src/st_chaines.c:1840`, `S/station-rinex/src/st_rinex_run.c:1466`
(LU). Récepteur débranché, sortie coupée ou dossier changé : plus aucune purge. S'y ajoutent
(§ 4.4) : 32 jours au plus par passage, jour avec sous-dossier jamais effacé.
Correction : purge au démarrage et par minuterie, indépendante du flux ; message quand un jour ne
peut pas être effacé.
Décision : aucune (défaut à corriger).

**G7. Station : le rapport de diagnostic exporté annonce « aucun jeton » mais laisse passer des
identifiants.**
Preuve : ESSAYÉ par le programme de masquage : adresse e-mail, noms de compte, adresse de
notification avec jeton dans le chemin, `key=…`, adresses IP, identifiant Telegram
(`S/station-diag/src/st_diag.c:1590, 1684-1687`).
Correction : masquer ces champs par leur nom, les adresses IP et les chemins d'adresse de
notification ; corriger la phrase d'annonce tant que ce n'est pas fait.
Décision : aucune.

**G8. Outils : les copies faites lors d'une montée de PostgreSQL ne sont jamais purgées.**
Preuve : § 4.5 (fichier de 400 jours non vu par la purge) ;
`deploy/postgres/monter-postgresql.sh:227-266, 330`. Base entière en clair, plus l'empreinte du
mot de passe `hub`, plus une copie du volume.
Correction : faire entrer ces fichiers dans la purge de `backup.sh` (délai court, par exemple
30 jours) et rappeler le volume à supprimer dans l'alerte du back-office.
Décision : D6. **Action réelle** : le serveur d'essai a été monté le 01/12/2026 ; ces copies y sont
probablement encore (SUPPOSÉ, pas regardé : rien n'est fait sur le serveur d'essai sans accord).

**G9. Les journaux n'ont pas de durée, seulement une taille.**
Preuve : `docker-compose.yml:103-107`, `deploy/station/docker-compose.yml:33-37`, aucun réglage
journald dans `deploy/` (LU). Sur un hub peu chargé, 50 Mo de journal couvrent bien plus de
6 mois. Ces journaux contiennent des adresses IP (§ 5) et, pour le caster, un journal d'accès dont
le contenu n'a pas été lu (salle blanche).
Correction : limite de durée côté machine (`MaxRetentionSec` de journald, et pilote de journal
Docker `journald` ou purge planifiée), une fois les identifiants retirés (G2, M7).
Décision : D7. La PR #214 (journal de la station d'essai, 30 jours) va dans le même sens.

**G10. Aucun réglage de durée n'est plafonné à 6 mois.**
Preuve : § 4.1 (`RETENTION_DAYS=100000` accepté ; trois tables à 4 fois le réglage, donc au-delà
de 6 mois dès 46 jours) ; `ROVER_TRACK_HOURS` jusqu'à 366 jours pour la trace précise des rovers
(`H/watch_db.c:707`) ; `HUB_ARCHIVE_DAYS` sans plafond (`H/config.c:544`) ; `keep_days` de la
Station jusqu'à 4 294 967 295 (§ 4.4) ; `BACKUP_KEEP_DAYS` et `BACKUP_KEEP` sans plafond ;
sauvegardes de la Station jusqu'à 7 ans.
Correction : plafond commun de 183 jours, appliqué **après** le facteur 4 ; une valeur plus grande
est ramenée à 183 avec un avertissement.
Décision : D1 (plafond dur, ou dépassement possible par un réglage explicite et journalisé,
comme le prévoit `AGENTS.md` § 5).

**G11. Hub : après un changement de réglage, des données restent sans purge.**
Preuve : l'archive RTCM n'est plus purgée dès que `HUB_ARCHIVE_DAYS` repasse à 0
(`H/qc_main.c:1698`, LU) ; `RETENTION_DAYS` inférieur à 1 arrête presque toute la purge (§ 4.1) ;
la purge s'arrête à la première erreur (`H/watch_db.c:830-855`, LU). `AGENTS.md` § 5 demande
l'inverse : désactiver une conservation efface ce qui était gardé.
Correction : purger l'archive même éteinte ; refuser de démarrer avec une durée invalide ;
continuer la purge table par table malgré une erreur et la signaler.
Décision : aucune.

### 6.2 Moyens

| # | Écart | Preuve | Correction proposée | Décision |
|---|---|---|---|---|
| M1 | Hub : lignes des travaux RINEX et PPK, appareils révoqués, preuves d'effacement, questions à l'IA jamais purgés | § 4.2 | purge par âge (travaux : avec leurs fichiers ; IA : 183 j) | durée des preuves d'effacement (D3) |
| M2 | Hub : mots de passe NTRIP et SSR en clair dans la base, donc dans toutes les copies | § 5.1, § 3.1 c | chiffrer au repos, ou n'en garder que l'empreinte quand le hub n'a pas à les renvoyer | D8 |
| M3 | Hub : archive RTCM gardée jusqu'à un jour de trop | § 4.3 | purger à l'heure (fichiers `HH`) | aucune |
| M4 | Station : enregistrements gardés jusqu'à un jour de trop | § 4.4 | idem, à l'heure | aucune |
| M5 | Station : cinq journaux `.jsonl` jamais purgés, historique des états sans âge | § 4.4 | purge par âge à chaque ajout | aucune |
| M6 | Station : sauvegardes jusqu'à 7 ans, qui recopient sessions et fichiers jamais purgés | § 3.3 | plafond en durée ; ne pas sauvegarder `sessions.json` | D2 |
| M7 | Station : adresses IP complètes dans journald (7 appels) | § 5.2 | tronquer l'adresse à l'écriture | D4 |
| M8 | Hub : noms de compte dans le journal et dans `error_reports` | § 5.1 J6 et suite | écrire le numéro du compte, pas son nom | D4 |
| M9 | Copies de la base gardées 15 à 16 jours au lieu de 14 | § 4.5 | `-mmin` au lieu de `-mtime`, ou corriger la promesse | aucune |
| M10 | Sauvegardes chiffrées bornées en nombre ; purge sautée si l'archivage échoue | § 3.4 | borne en durée en plus du nombre ; purger même après un échec | aucune |
| M11 | Endurance : incidents, rapports, fenêtres jamais purgés, avec le nom du compte | § 3.4, § 4.5 | purge à 183 j ; rôle à la place du nom ; `fenetres.jsonl` non lisible par tous | aucune |
| M12 | Hub : sessions, alertes et signalements jamais fermés ne partent jamais | § 4.1 | fermer ou purger d'office au-delà de la durée | aucune |
| M13 | Hub : avec `MH_LOG=debug`, le jeton Décipède du chemin est écrit | § 5.1 J7 | masquer les segments secrets du chemin | aucune |
| M14 | Aucune durée ne se règle dans le back-office ; `ROVER_TRACK_HOURS` et `QC_DETAIL_DAYS` n'y sont même pas affichés | § 3.1 | onglet « Conservation » : chaque durée, son aide, le choix recommandé marqué avec sa raison | D9 |
| M15 | Coordonnées au millimètre de l'antenne de la station d'essai et résultats tirés de 3 flux de crtk.net commités dans `bench/mrtklib/resultats/base-nulle-54-20261110/` | LU (27 fichiers) | à retirer ou arrondir avant toute publication du dépôt | D10 |
| M16 | Hub : supprimer un compte peut échouer (`resource_policy.updated_by`), et son nom reste dans `abs_surveys`, `alerts.acked_by`, `host_state` | LU (`M/0055`) | `ON DELETE SET NULL` ; numéro à la place du nom | aucune |
| M17 | Hub : `fenetres.jsonl` jamais purgé, avec le nom du compte, lisible par tous | `H/fenetres.c:619-725` | comme M11 | aucune |
| M18 | Hub : fichiers PPK (positions d'un rover) gardés pour toujours si le travail est coupé par un redémarrage, jamais lancé, ou si son inscription en base échoue | `H/routes_rover_ppk.c:382-413`, `H/sql_rust.h:2923` (LU, pas provoqué) | au démarrage, clore les travaux PPK en cours ; balayer les dossiers `_jobs` sans ligne en base | aucune |
| M19 | Fichiers laissés sur le Pi par les scripts, dont une clé privée WireGuard ; artefacts de CI `banc-moteur` et `fuzz` sans durée | § 3.4 | effacement en fin de script ; `retention-days` dans les deux flux | aucune |

### 6.3 Mineurs

| # | Écart | Preuve |
|---|---|---|
| m1 | La purge du hub passe une fois par heure : une donnée vit jusqu'à 1 h de plus, et plus si `mh-poller` est arrêté | `H/poller.c:1794` |
| m2 | Altitudes et distance à la base non arrondies dans le bilan d'une session de rover | `M/0003:14` |
| m3 | Pseudonymes faibles : empreinte courte de l'IP dans `error_reports`, empreinte sans sel du compte NTRIP dans `sessions` | `H/routes_reports.c:113-117`, `H/poller.c:1268` |
| m4 | L'API des Stations annonce « 30 jours » en dur, quel que soit le réglage | `H/routes_station.c:838` |
| m5 | Une requête avec un mauvais nom d'hôte écrit une ligne à chaque fois, sans limite : quelqu'un peut remplir le journal et en chasser les lignes utiles | § 5.1 J8 |
| m6 | Mots de passe passés en argument de commande (scripts et `hubctl`) | § 5.3 |
| m7 | Station : `push.jsonl` et `notifications.jsonl` cessent d'écrire à 8 Mio ; fichiers `.jsonl` protégés seulement par le réglage du service | `S/station/src/st_rinex.c:1069` |
| m8 | Anciennes clés de signature, historiques de mise à jour, restes après plantage jamais effacés | § 3.2, § 3.3 |
| m9 | 75 mentions des adresses `192.0.2.8` et `192.0.2.54` et numéros USB des récepteurs dans le dépôt ; à retirer avant publication | LU |
| m10 | `bench/mrtklib/jeux/base-nulle-54.sh:31-32` vise crtk.net par défaut | LU |
| m11 | Le résultat de la purge de `rover_events` est ignoré ; le nettoyage des cumuls publics n'est appelé nulle part | `H/rover_fond.c:564`, `H/publiques_bilan.c:536-549` |
| m12 | `mh-hubctl` reste muet et ne s'arrête pas quand `DATABASE_URL` est mal formé | § 5.1 |

## 7. Décisions du propriétaire

**Décisions prises le 08/12/2026** (les autres questions restent ouvertes) :

| # | Décision du propriétaire (08/12/2026) |
|---|---|
| D1 | **Plafond dur de 6 mois, soit 182 jours**, pour tout ce qui porte un identifiant (adresse IP, compte, position de rover). Personne ne peut le dépasser ; le réglage ne se fait qu'à la baisse. Ce chiffre de 182 jours remplace le « 183 jours » écrit ailleurs dans cette note. |
| D3 | Journal de modération, blocages d'adresses et preuves d'effacement : **6 mois comme le reste**. |
| D4 | Dans les journaux et les alertes : **adresse IP tronquée et numéro de compte** à la place du nom. |
| D5 | Mot de passe du premier démarrage : **dans un fichier lisible par root seul, effacé à la première connexion, jamais dans un journal**. |
| D11 | **Une PR par écart, en commençant par les identifiants en clair.** Ordre retenu pour le hub C : 1. le mot de passe généré du compte `admin` ne va plus dans le journal (G3, D5) ; 2. adresse IP complète, nom de compte et texte tapé dans le champ « identifiant » hors des journaux et des alertes de sécurité (G2, M8, D4) ; 3. purge des 6 tables qui gardent des adresses IP et expiration des sessions de la Station, plafond de 182 jours réglable à la baisse dans le back-office (G1, G4, G10, D1). |

Suivi des corrections :

| Écart | Correction | État |
|---|---|---|
| G3 (hub C) | mot de passe généré écrit dans un fichier privé (0600), effacé à la première connexion de « admin », jamais affiché ni journalisé (`H/premier_mdp.c`, `H/bootstrap.c`, essai `make essai-premier-mdp`) | fait pour le hub C. **Reste** : le hub Rust (en service) l'affiche toujours, et `deploy/install.sh:494` affiche toujours le mot de passe en fin d'installation |
| G2, M8 (hub C) | adresse abrégée (`198.51.100.x`, `2001:db8:1234::x`), « compte n° N » et « compte inconnu » dans le journal, dans `alerts` (clé et message), dans `error_reports` et dans les courriels d'alerte : rafales d'échecs, identifiant piège, administrateur depuis une nouvelle adresse, compte administrateur créé ou promu, mot de passe changé ou réinitialisé, sessions fermées, fenêtres de maintenance, pare-feu de l'hôte, appairage d'une Station, source hors tunnel (`H/garde.c` `mh_ip_tronquee`, essai `make essai-journaux-d4`) | fait pour le hub C. **Reste** : le hub Rust (en service) écrit toujours l'adresse entière et le nom ; la purge des alertes non résolues trop vieilles (G2, dernière ligne) est faite par la PR des purges (ligne G1, G10) ; la Station (M7) n'est pas touchée ici. **À trancher** : l'alerte du pare-feu ne donne plus que `192.168.77.x` pour un appareil suspect du réseau local, ce qui ne suffit plus à le retrouver dans la liste de la box |
| G1, G2 (fin), G10 (hub C) | plafond dur de 182 jours (`MH_CONSERVATION_MAX_JOURS`, `H/conservation.c`), borne stricte : une ligne plus vieille que 182 jours est effacée, une ligne de 181 jours est gardée. Purgés au plafond par le hub C seul, à chaque passage du poller : `login_seen`, `user_sessions` (dernière activité ou fermeture), `ip_blocks` levés ou échus (un blocage actif est gardé), `decipede_seen`, `pairing_requests` closes ou échues, `moderation_log`, et les alertes **non résolues** ouvertes depuis plus de 182 jours (plus que la durée réglée, mais 30 jours au moins : décision du propriétaire du 10/12/2026) (une condition qui dure plus de 6 mois rouvre son alerte au passage suivant). `RETENTION_DAYS` au-delà de 182 est ramené à 182 avec un avertissement au journal ; les durées longues (4 × `RETENTION_DAYS`) sont plafonnées aussi. Réglage dans le back-office, onglet « Conservation » (`GET`/`PUT /api/v1/conservation`, clé `conservation:jours` de la table `settings`, de 1 à 182 jours, à la baisse seulement ; 182 recommandé), aide au § 23 du manuel. Essais : `make essai-conservation`, `tests/test_conservation.c`, `fuzz/fuzz_conservation.c`, banc (`banc/conservation.py`, contrôlé par `banc/essai_conservation_banc.py`) | fait pour le hub C. **Reste** : le hub Rust (en service) ne purge pas ces tables ; les sessions de la Station (G4) viennent dans la PR suivante ; la bascule (`MH_BASC_CONSERVATION_MAX`) et le relevé CSP (`MH_CSP_RELEVE_JOURS`) sont ramenés à 182 jours à part (ligne suivante) ; `QC_DETAIL_DAYS` (G11) n'est pas traité |
| D1 (contrôle de bascule, relevé CSP) | plafond ramené de 183 à 182 jours, borne stricte, jamais 183 : `MH_BASC_CONSERVATION_MAX` (`H/bascule.h`) et le script `deploy/bascule/controle-bascule.sh` (réglage `conservation_jours` de 1 à 182, 182 recommandé ; un relevé de plus de 182 jours est périmé), `MH_CSP_RELEVE_JOURS` (`H/csp_releve.h`, un jour plus ancien qu'aujourd'hui − 182 jours est supprimé). Essais rouges puis verts : `test_bascule`, `test_csp_releve`, `essai-controle-bascule.sh`, `make essai-bascule`, `make verif-csp`, `test-hub-bascule-ui.cjs`, `test-hub-csp.cjs` | fait pour le hub C et le script. Un fichier `reglages.conf` écrit avant avec `conservation_jours=183` est refusé (message « hors de 1 à 182 ») : à réenregistrer depuis le back-office |

Précision sur « lisible par root seul » : dans le conteneur, le hub ne tourne pas sous root mais
sous le compte de service `rtkc`. Le fichier est en 0600 et appartient à ce compte : seuls ce
compte et root peuvent le lire. Sur la machine, il est dans `data/tls/` (dossier des clés du hub).

**Questions encore ouvertes :**

| # | Question | Proposition |
|---|---|---|
| D2 | Durée des sessions (back-office et Station) et des sauvegardes | sessions : 30 jours sans activité ; sauvegardes : 30 jours |
| D6 | Autoriser une lecture seule sur le serveur d'essai pour voir si les copies de la montée du 01/12 y sont encore, puis leur suppression ? | oui, lecture d'abord |
| D7 | Durée des journaux des machines (Docker, journald) | 30 jours, comme la proposition de la PR #214 pour la station d'essai |
| D8 | Mots de passe NTRIP des bases en clair dans la base : chiffrer, ou accepter ? | chiffrer au repos |
| D9 | Créer l'onglet « Conservation » du back-office (hub C seulement) | oui ; valeurs recommandées : 30 jours pour les séries, 24 h pour la trace des rovers |
| D10 | Résultats du banc de la station d'essai commités (coordonnées au millimètre, dérivés de crtk.net) : les laisser tant que le dépôt est privé, ou les retirer maintenant ? | les arrondir avant l'audit de publication |

## 8. Ce qui n'est pas prouvé

- Le contenu du journal d'accès du caster (salle blanche) : il part dans le journal Docker, sans
  durée ; il faudrait une capture en boîte noire au banc.
- Tout ce qui se passe sur de vraies machines : durée réelle de journald sur le serveur d'essai et la station d'essai,
  présence des copies de montée de PostgreSQL sur le serveur d'essai, fichiers laissés par les scripts.
- Le hub Rust et la Station Rust (en service aujourd'hui) : non essayés. Les purges du hub C en
  sont la copie requête par requête ; les écarts de la base valent donc très probablement pour le
  Rust (SUPPOSÉ).
- Le caster C, le rover, `c/rtkc-net`, Ginan, `data/records`, `data/surveys` : hors périmètre.
- Les lignes de journal « lues, pas déclenchées » du § 5.1, et les trois cas de M18.
- Le contenu exact de quelques champs libres (`telemetry.data`, `station_metadata.doc`,
  `ppk_jobs.summary`, en-têtes RINEX).
- Les essais existants du dépôt (`make check`, `make test-station-*`) n'ont pas été relancés : cet
  audit ne change aucun code.
- Les sorties du § 4.4 et le masquage du rapport de diagnostic (G7) viennent d'un seul passage
  d'essai, pas d'une contre-épreuve indépendante.
