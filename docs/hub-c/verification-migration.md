# Vérification de la migration du hub C

Référence de départ : 2eebb4b4

Une ligne par fichier C compilable. Les chemins Rust courts partent de crates/hub/src/. Les références indiquent où comparer le comportement. Les résultats du premier lot figurent dans la passation ci-dessous.

| Source C | Référence Rust ou piste à instruire |
| --- | --- |
| `advice.c` |  `api/station.rs` |
| `agent_auth.c` |  `api/agent.rs` |
| `ai.c` |  `ai.rs` |
| `antex.c` |  `ppp.rs` |
| `archive.c` |  `archive.rs` |
| `archive_log.c` |  `archive.rs` |
| `archive_w.c` |  `archive.rs` |
| `auth.c` |  `auth.rs` |
| `b64.c` | À identifier |
| `bootstrap.c` |  `bin/backoffice.rs` |
| `buf.c` | À identifier |
| `castercfg.c` |  `castercfg.rs` |
| `chrono.c` | À identifier |
| `comptes.c` |  `api/invitations.rs`,  `auth.rs` |
| `config.c` |  `config.rs` |
| `db.c` |  `db.rs` |
| `dns.c` |  `dns_probe.rs`,  `dns_vault.rs` |
| `engine_pur.c` |  `api/engine.rs` |
| `ephstream.c` |  `ephstream.rs` |
| `fleet.c` |  `fleet.rs` |
| `fleet_db.c` |  `fleet.rs` |
| `fond.c` |  `bin/backoffice.rs` |
| `frontal.c` |  `frontal.rs` |
| `frontal_fond.c` |  `frontal.rs` |
| `garde.c` |  `garde.rs` |
| `gz.c` | À identifier |
| `host.c` |  `api/host.rs` |
| `host_agent.c` |  `bin/hub_host.rs` |
| `host_main.c` |  `bin/hub_host.rs` |
| `hostfs.c` |  `bin/hub_host.rs` |
| `http.c` | À identifier |
| `hubctl.c` |  `bin/hubctl.rs` |
| `journal.c` | À identifier |
| `json.c` | Bibliothèque Rust `serde_json` (réécriture JSON) |
| `local_ctl.c` |  `crates/local_control.rs` |
| `log.c` | À identifier |
| `mail.c` | À identifier |
| `main.c` |  `bin/backoffice.rs` |
| `mapi.c` |  `mapi.rs` |
| `markdown.c` | À identifier |
| `mcp.c` |  `bin/mcp.rs` |
| `mcp_http.c` |  `bin/mcp.rs` |
| `mcp_json.c` |  `bin/mcp.rs` |
| `mcp_main.c` |  `bin/mcp.rs` |
| `mcp_url.c` |  `bin/mcp.rs` |
| `mfa.c` |  `mfa.rs` |
| `migrate.c` |  `db.rs` |
| `notify.c` |  `alerts.rs` |
| `ntrip.c` | À identifier |
| `outils_routes.c` | À identifier |
| `pem.c` | À identifier |
| `poller.c` |  `poller.rs` |
| `poller_main.c` |  `poller.rs` |
| `ppk.c` |  `ppk.rs` |
| `publiques.c` | À identifier |
| `publiques_bilan.c` | À identifier |
| `qc.c` |  `qc.rs` |
| `qc_main.c` |  `bin/gnss_qc.rs` |
| `qr.c` | À identifier |
| `query.c` | À identifier |
| `quotas.c` | À identifier |
| `reports.c` |  `reports.rs` |
| `resp.c` | À identifier |
| `rinex_outils.c` | À identifier |
| `router.c` | À identifier |
| `routes_agent.c` |  `api/agent.rs` |
| `routes_bases.c` |  `api/bases.rs` |
| `routes_bases_w.c` |  `api/bases.rs` |
| `routes_caster.c` | À identifier |
| `routes_comptes.c` | À identifier |
| `routes_core.c` |  `api/core.rs` |
| `routes_decipede.c` |  `api/decipede.rs` |
| `routes_decipede_fw.c` |  `api/decipede.rs` |
| `routes_dns.c` |  `api/dns_credentials.rs` |
| `routes_engine.c` |  `api/engine.rs` |
| `routes_enrol.c` | À identifier |
| `routes_help.c` |  `api/help.rs` |
| `routes_host.c` |  `api/host.rs` |
| `routes_inspect.c` | À identifier |
| `routes_pairing.c` |  `api/pairing.rs` |
| `routes_probes.c` | À identifier |
| `routes_public_casters.c` |  `api/public_casters.rs` |
| `routes_receivers.c` |  `api/receivers.rs` |
| `routes_register.c` | À identifier |
| `routes_reports.c` |  `api/reports.rs` |
| `routes_resources.c` |  `api/resources.rs` |
| `routes_rinex_portal.c` |  `api/rinex_portal.rs` |
| `routes_rover_apps.c` |  `api/rover_apps.rs` |
| `routes_rover_devices.c` |  `api/rover_devices.rs` |
| `routes_rover_events.c` |  `api/rover_events.rs` |
| `routes_rover_ppk.c` |  `api/rover_ppk.rs` |
| `routes_rover_public.c` |  `api/rover.rs` |
| `routes_rover_rinex.c` |  `api/rover_rinex.rs` |
| `routes_rover_ws.c` |  `api/rover_ws.rs` |
| `routes_rovers.c` |  `api/rovers.rs` |
| `routes_search.c` |  `api/search.rs` |
| `routes_series.c` | À identifier |
| `routes_sessions.c` | À identifier |
| `routes_ssr.c` | À identifier |
| `routes_static.c` | À identifier |
| `routes_station.c` |  `api/station.rs` |
| `routes_station_advice.c` |  `api/station.rs` |
| `routes_station_tokens.c` | À identifier |
| `routes_station_w.c` |  `api/station.rs` |
| `routes_stats.c` | À identifier |
| `routes_survey.c` |  `api/survey.rs` |
| `routes_table.c` | À identifier |
| `routes_updates.c` |  `api/updates.rs` |
| `routes_updates_st.c` |  `api/updates.rs` |
| `routes_users.c` | À identifier |
| `routes_vbs.c` |  `api/vbs.rs` |
| `routes_vpn.c` | À identifier |
| `routes_ws.c` |  `streams.rs` |
| `rover_bases.c` | À identifier |
| `rover_fond.c` |  `rover_watch.rs` |
| `rover_gga.c` | À identifier |
| `rover_gw.c` | À identifier |
| `rover_ws.c` |  `api/rover_ws.rs` |
| `rovers.c` |  `rovers.rs` |
| `rtcm_inspect.c` | À identifier |
| `serde.c` | À identifier |
| `server.c` | À identifier |
| `service_probe.c` |  `service_probe.rs` |
| `sky.c` |  `sky.rs` |
| `sourcetable.c` | À identifier |
| `statics_carte.c` | À identifier |
| `station.c` | À identifier |
| `storage_inventory.c` |  `crates/storage_inventory.rs` |
| `storage_lease.c` |  `crates/storage_lease.rs` |
| `text.c` | À identifier |
| `tls.c` |  `tls.rs` |
| `transform.c` |  `transform.rs` |
| `transform_main.c` |  `bin/gnss_transform.rs` |
| `updates.c` |  `updates.rs` |
| `vbs.c` |  `vbs.rs` |
| `virtuels.c` | À identifier |
| `vpn.c` |  `vpn.rs` |
| `watch.c` |  `watch.rs` |
| `watch_db.c` |  `watch.rs` |
| `ws.c` | À identifier |

## Passation du 6 décembre 2026

Le seul lot exécuté est le lot 1. Les deux implémentations ont reçu les mêmes entrées fabriquées sur la révision `2eebb4b4`. Le banc appelle les traitements internes. La couverture porte sur les lignes exécutables du fichier C avec GCC 14, optimisation `-O1`. Une comparaison est une opération du banc, plusieurs opérations pouvant concerner une même piste rover.

| Module | Données comparées | Comparaisons | Réponses différentes | Couverture gcov |
| --- | --- | ---: | ---: | ---: |
| `json.c` | Lecture et réécriture avec serde_json | 44 156 | 0 | 80,84 % |
| `rovers.c` | Heures GGA, pistes, compteurs, logiciel | 94 664 | 21 | 95,57 % |
| `reports.c` | Rapports reçus et contexte | 7 000 | 0 | 95,87 % |
| `watch.c` | Indices de surveillance | 6 000 | 0 | 96,36 % |
| `fleet.c` | Télémétrie de plusieurs stations | 6 000 | 0 | 83,14 % |

Le lot 1 a été mesuré sans commit « gel : » séparé. Pour la reprise, enregistrer le protocole et les critères avant de mesurer (§ 4 ter du dépôt).

Total : 157 820 comparaisons. Pour `fleet.c`, un essai supplémentaire en C a porté la couverture de 79,31 % à 83,14 %. Il vérifie que deux stations voient les mêmes totaux et que seule la station concernée est désignée dans l’événement. Les essais JSON excluent notamment les clés en double et les entiers hors du domaine de 64 bits.

| Qui a raison | Preuve | Issue |
| --- | --- | --- |
| Comportement du C retenu par le propriétaire | Sur 322 lectures d’heure GGA, le C ignore 21 heures illisibles pour lesquelles l’oracle Rust signale une panique. L’effet sur un hub Rust en service reste à établir. | [#190](https://github.com/rtk-community/rtkc-hub/issues/190) |

### Rejouer le lot 1

Utiliser une copie de travail jetable sous Linux qui contient le pilote de la [PR #187](https://github.com/rtk-community/rtkc-hub/pull/187), avec les dépendances de compilation du hub, GCC et gcov 14, Clang 18, Rust et Python 3. Depuis la racine du dépôt :

```sh
cd c/rtkc-hub
export CARGO_TARGET_DIR="$(mktemp -d)"
cargo build --manifest-path oracle/Cargo.toml --release --offline
sh banc/migration_lot01.sh "$CARGO_TARGET_DIR/release/hub-auth-oracle"
```

Le cache Cargo doit contenir les dépendances pour fonctionner hors ligne. À la révision mesurée, la construction initiale avec `--locked` refusait le verrou de l’oracle. Dans la copie jetable, Cargo a remplacé `axum-server 0.9.0` par `0.9.2`. La comparaison finale a utilisé l’oracle reconstruit avec ce verrou régénéré. Ne pas publier ce changement de dépendance avec le lot.

Les quatre cibles existantes ont achevé chacune 61 secondes de fuzz avec une limite demandée de 60 secondes. Depuis le même répertoire, voici les commandes pour recréer les deux graines fabriquées et isoler les corpus :

```sh
set -eu
corpus=$(mktemp -d)
for cible in fuzz_json fuzz_net fuzz_updates fuzz_fleet; do
    make FUZZ_CC=clang-18 "build/$cible"
    mkdir "$corpus/$cible"
    printf '%s' '[{"diagnoses":[]}]' > "$corpus/$cible/tableau"
    printf '%s' '{"type":"Net","message":"exemple"}' > "$corpus/$cible/objet"
    "build/$cible" -max_total_time=60 "$corpus/$cible"
done
```

### Méthode de reprise par lots de cinq

1. Choisir cinq modules et vérifier les fichiers réservés dans les PR ouvertes. Retrouver la fonction Rust et ses appelants. Une référence dans l’inventaire reste une piste jusqu’à la comparaison.
2. Sur la même révision, envoyer les mêmes entrées fabriquées aux deux versions. Fixer la graine et compter les réponses effectivement reçues des deux côtés. Consigner, par module, les cas, les écarts et les limites de l’essai.
3. Pour chaque lecteur réseau ou navigateur, vérifier quelles fonctions les cibles de fuzz atteignent. Ajouter une cible et des graines si nécessaire, avec un fichier Make séparé pour chaque nouvelle cible. Exécuter chaque cible pendant au moins 60 secondes. Le branchement au Makefile commun attend le signal du propriétaire.
4. Partir de compteurs gcov vierges. Mesurer chaque fichier C séparément. Viser plus de 80 % de lignes exécutées. En dessous du seuil, lire les lignes manquées et ajouter des essais qui vérifient un résultat observable, puis remesurer. Le pilote du lot 1 échoue pour une valeur strictement inférieure à 80 %.
5. Pour chaque différence, consigner le comportement retenu, la preuve et l’issue du dépôt privé. Livrer une PR par lot avec la commande, les versions et les résultats effectivement obtenus.

### Modules initialement sans correspondance Rust

L’inventaire initial comptait 48 sources marquées « À identifier ». Pour `json.c`, le lot 1 a depuis utilisé la bibliothèque Rust `serde_json` comme référence pour la réécriture JSON. Les 47 autres associations restent à instruire.

`b64.c`, `buf.c`, `chrono.c`, `gz.c`, `http.c`, `journal.c`, `json.c`, `log.c`, `mail.c`, `markdown.c`, `ntrip.c`, `outils_routes.c`, `pem.c`, `publiques.c`, `publiques_bilan.c`, `qr.c`, `query.c`, `quotas.c`, `resp.c`, `rinex_outils.c`, `router.c`, `routes_caster.c`, `routes_comptes.c`, `routes_enrol.c`, `routes_inspect.c`, `routes_probes.c`, `routes_register.c`, `routes_series.c`, `routes_sessions.c`, `routes_ssr.c`, `routes_static.c`, `routes_station_tokens.c`, `routes_stats.c`, `routes_table.c`, `routes_users.c`, `routes_vpn.c`, `rover_bases.c`, `rover_gga.c`, `rover_gw.c`, `rtcm_inspect.c`, `serde.c`, `server.c`, `sourcetable.c`, `statics_carte.c`, `station.c`, `text.c`, `virtuels.c`, `ws.c`

### Suivi des livraisons

Les PR [#179](https://github.com/rtk-community/rtkc-hub/pull/179) (banc du frontal) et [#180](https://github.com/rtk-community/rtkc-hub/pull/180) (régression de [#124](https://github.com/rtk-community/rtkc-hub/issues/124)) sont fusionnées. La correction des fausses alertes du contrôle des secrets, [#197](https://github.com/rtk-community/rtkc-hub/pull/197), est également fusionnée. La passation est portée par [#186](https://github.com/rtk-community/rtkc-hub/pull/186). Le banc [#187](https://github.com/rtk-community/rtkc-hub/pull/187) est sorti du brouillon pour la CI et la relecture. Le suivi de la différence GGA reste ouvert dans [#190](https://github.com/rtk-community/rtkc-hub/issues/190).

### Essai de l'alerte « hub:qc_stalled » (#171)

Fait : `tests/test_qc_demarrage.c` est lancé par `make check` (ASan/UBSan) et `make valgrind`, sur une
base PostgreSQL jetable (`tools/base_jetable.sh`). Décision du propriétaire du 8/12/2026 : le délai de
5 minutes du hub C quand `stream_qc` est vide est gardé (écart voulu avec le Rust, issue #163, déclaré
dans `banc/regles.json`) ; seuls les comptes « bases surveillées » et « bases vivantes » sont alignés
sur `check_hub_services` du Rust (séparés ; une base en quarantaine ou archivée qui émet compte comme
vivante). L'essai vérifie les deux.
