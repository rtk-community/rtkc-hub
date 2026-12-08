# Station C : instantané de la parité avec la Station Rust

Sortie du Rust de la Station, étape 1 (voir `station-sortie-du-rust.md`). Ce fichier garde la
trace des dernières preuves de parité **tant que la Station Rust existe encore**. Une fois
`crates/station*` retirés (étape 3), les cibles de parité ne tournent plus : elles le disent
(« PARITÉ NON LANCÉE ») au lieu de réussir en silence, et ce fichier reste la référence.

- Date : 16/12/2026, machine d’un agent (Ubuntu 24.04, gcc-14, clang-18), tout sur 127.0.0.1.
- Code mesuré : commit `affcb4acc` (branche `travail/sans-rust-station-1-autonome`, au-dessus de
  `origin/main` du 16/12/2026).
- Station Rust de référence : `crates/station-core` et `crates/station` du même commit, compilés
  avec Rust 1.100.1 (`scripts/separation-station/depot/rust-toolchain.toml`), `--release --locked`.
- Outil : `c_port/tools/station_instantane.sh <dossier>`, qui lance chaque `test-station-<module>`,
  garde son journal, compte et hache le corpus, puis l'efface avant le module suivant.

## Résultat par module

Chaque cible fait : oracle Rust, puis corpus, puis programme d'essai C qui compare au bit près ;
ensuite, pour les modules qui en ont, les bancs qui lancent la Station Rust et la Station C côte à
côte sur 127.0.0.1 et comparent leurs réponses. Tous les modules sortent en code 0 et donnent
« RÉSULTAT : IDENTIQUE ».

| Module | Cible | Lignes du corpus | Empreinte sha256 du corpus | Parité au bit près | Contrôles propres au C | Bancs (Rust et C côte à côte, 127.0.0.1) |
| --- | --- | ---: | --- | --- | --- | --- |
| socle | `test-station-socle` (code 0) | 746437 | `81804dc0e62b5082…` | 746437 cas, 0 écart | 64261, 0 échec | — |
| reseau | `test-station-reseau` (code 0) | 184300 | `9ba67cf750b5222d…` | 184300 cas, 0 écart | 11468, 0 échec | banc API : 826 comparaisons, 0 écarts; banc alertes : 94 comparaisons, 0 écarts; banc hub : 187 comparaisons, 0 écarts |
| rinex | `test-station-rinex` (code 0) | 1076 | `f525715071c3d646…` | 1076 cas, 0 écart | 208, 0 échec | — |
| chaines | `test-station-chaines` (code 0) | 22000 | `79489b3daa6ea46b…` | 22000 cas, 0 écart | 22, 0 échec | banc chaînes : 82 comparaisons, 0 écarts |
| diag | `test-station-diag` (code 0) | 30737 | `a6a68d0ca1111768…` | 30737 cas, 0 écart | 99, 0 échec | banc point 6 : 482 comparaisons, 0 écarts |
| miseenroute | `test-station-miseenroute` (code 0) | 30400 | `4b78ca6c9cde7446…` | 30400 cas, 0 écart | 8, 0 échec | banc mise en route : 345 comparaisons, 0 écarts |
| appairage | `test-station-appairage` (code 0) | 48000 | `badd264563ea8772…` | 48000 cas, 0 écart | 351, 0 échec | banc des routes d'écriture : 336 comparaisons, 0 écarts |
| cli | `test-station-cli` (code 0) | 49000 | `b3a3a67e29cff79b…` | 49000 cas, 0 écart | 18, 0 échec | banc exécutable : 1780 comparaisons, 0 écarts; banc firmware : 280 comparaisons, 0 écarts; banc baux : 43 comparaisons, 0 écarts |
| majour | `test-station-majour` (code 0) | — | — | 82556 cas, 0 écart | 12, 0 échec | banc mises à jour (update::run) : 77 comparaisons, 0 écarts; banc mise à jour manuelle (manualupd) : 139 comparaisons, 0 écarts; banc firmware : 176 comparaisons, 0 écarts; banc récepteur (receiver_job) : 193 comparaisons, 0 écarts; banc maintenance (firmware depuis la page) : 55 comparaisons, 0 écarts |
| antennes | `test-station-antennes` (code 0) | — | — | — | — | banc antennes : 144 vérifications, 0 échec ; st_antex 187 et st_antennes 99 vérifications, 0 échec ; 20 001 fichiers comparés, 0 écart |

<details><summary>socle : 85 fonctions, 746437 cas identiques, 0 écart</summary>

Pour `majour` et `antennes`, le corpus passe par un tube (pas de fichier à hacher). Le premier
essai de `majour` a été arrêté de l'extérieur pendant la compilation de l'oracle (code 2,
sans écart) ; il a été relancé seul, avec le résultat ci-dessus.

## Détail par fonction


| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `sj_parse` | 80050 | 0 |
| `st_backoff` | 6000 | 0 |
| `st_capacity_evaluate` | 12000 | 0 |
| `st_capacity_current` | 4000 | 0 |
| `st_capacity_meminfo` | 4000 | 0 |
| `st_redact_text` | 30000 | 0 |
| `st_redact_secret_name` | 6000 | 0 |
| `st_redact_json` | 6000 | 0 |
| `st_reports_scrub` | 30000 | 0 |
| `st_reports_fingerprint` | 6000 | 0 |
| `st_reports_hour_filter` | 3000 | 0 |
| `st_reports_body` | 2000 | 0 |
| `st_position_report` | 24016 | 0 |
| `st_unicode` | 4352 | 0 |
| `st_state` | 6000 | 0 |
| `st_note_switch` | 2000 | 0 |
| `st_autonomous` | 3000 | 0 |
| `st_sky` | 48 | 0 |
| `st_fluxhist` | 1500 | 0 |
| `st_fluxhist_points` | 2 | 0 |
| `st_sigqual_window_ms` | 9 | 0 |
| `st_sigqual` | 16 | 0 |
| `st_etats` | 600 | 0 |
| `st_hub_meaning` | 3000 | 0 |
| `st_lifecycle` | 6000 | 0 |
| `st_fmt_ms` | 3000 | 0 |
| `st_boot_ms` | 1000 | 0 |
| `st_toml_parse` | 45015 | 0 |
| `st_config_parse` | 30015 | 0 |
| `st_config_validate` | 40148 | 0 |
| `st_socket_addr` | 6034 | 0 |
| `st_check_remote` | 3000 | 0 |
| `st_public_key_valid` | 3000 | 0 |
| `st_debug_str` | 4000 | 0 |
| `st_garde_host` | 8000 | 0 |
| `st_garde_origin` | 8000 | 0 |
| `st_garde_per_address` | 3000 | 0 |
| `st_garde_oubli` | 3000 | 0 |
| `st_token_hash` | 2000 | 0 |
| `st_position_view` | 6000 | 0 |
| `st_files` | 2500 | 0 |
| `st_ubx_key` | 4000 | 0 |
| `st_ubx_valset_frames` | 4000 | 0 |
| `st_ubx_valset_items` | 4160 | 0 |
| `st_ubx_diff` | 1500 | 0 |
| `st_ubx_backup_load` | 2000 | 0 |
| `st_ubx_find_valget` | 3000 | 0 |
| `st_mode_load` | 3000 | 0 |
| `st_secret` | 600 | 0 |
| `st_records` | 3000 | 0 |
| `st_local_peer` | 4000 | 0 |
| `st_rfc3339` | 20000 | 0 |
| `st_observation_age` | 8000 | 0 |
| `st_against_hub` | 12000 | 0 |
| `st_fmt_enu` | 4000 | 0 |
| `st_check_declaration` | 6000 | 0 |
| `st_shifted` | 5995 | 0 |
| `st_correction_journal` | 1500 | 0 |
| `st_correction_rewrite` | 4000 | 0 |
| `st_te_rt` | 20029 | 0 |
| `st_te_ops` | 11598 | 0 |
| `st_advice_find` | 6000 | 0 |
| `st_advice_rewrite` | 4000 | 0 |
| `st_advice_journal` | 1000 | 0 |
| `st_settings_rewrite` | 12000 | 0 |
| `st_settings_apply` | 3565 | 0 |
| `st_settings_ssr` | 2625 | 0 |
| `st_settings_files` | 2000 | 0 |
| `st_idna_map` | 20000 | 0 |
| `st_idna` | 30000 | 0 |
| `st_url` | 40000 | 0 |
| `st_check_url` | 48000 | 0 |
| `st_intent_journal` | 3000 | 0 |
| `st_intent_pure` | 6000 | 0 |
| `st_digest` | 500 | 0 |
| `st_chrono_utc` | 20000 | 0 |
| `st_key_audit` | 3000 | 0 |
| `st_keyrot_state` | 3000 | 0 |
| `st_kjournal` | 1500 | 0 |
| `st_rinex_names` | 6000 | 0 |
| `st_rinex_frames` | 3000 | 0 |
| `st_rinex_spool` | 360 | 0 |
| `st_rinex_period` | 200 | 0 |
| `st_rinex_inventory` | 600 | 0 |
| `st_rinex_journal` | 400 | 0 |

</details>

<details><summary>reseau : 43 fonctions, 184300 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `st_mon_stat` | 4000 | 0 |
| `st_mon_meminfo` | 4000 | 0 |
| `st_mon_netdev` | 4000 | 0 |
| `st_mon_throttled` | 2000 | 0 |
| `st_mon_cond` | 12000 | 0 |
| `st_mon_hist` | 3000 | 0 |
| `st_snmp_oid` | 6000 | 0 |
| `st_snmp_validate` | 4000 | 0 |
| `st_snmp_decresp` | 4000 | 0 |
| `st_snmp_objects` | 1500 | 0 |
| `st_snmp_answer` | 18000 | 0 |
| `st_auth_verify` | 3000 | 0 |
| `st_auth_basic` | 3000 | 0 |
| `st_auth_hash` | 300 | 0 |
| `st_auth_cookie` | 3000 | 0 |
| `st_auth_check` | 400 | 0 |
| `st_auth_sessions` | 600 | 0 |
| `st_serde_ssr` | 6000 | 0 |
| `st_pair_norm` | 6000 | 0 |
| `st_serde_login` | 6000 | 0 |
| `st_serde_report` | 6000 | 0 |
| `st_serde_delete` | 6000 | 0 |
| `st_serde_logout` | 6000 | 0 |
| `st_ntf_smtp` | 4000 | 0 |
| `st_ntf_url` | 3000 | 0 |
| `st_ntf_validate` | 8000 | 0 |
| `st_ntf_admit` | 3000 | 0 |
| `st_pipe_proc` | 4000 | 0 |
| `st_mail_mbox` | 5000 | 0 |
| `st_mail_build` | 4000 | 0 |
| `st_smtp_resp` | 6000 | 0 |
| `st_smtp_login` | 1500 | 0 |
| `st_smtp_read` | 3000 | 0 |
| `st_smtp_data` | 3000 | 0 |
| `st_mail_display` | 3000 | 0 |
| `st_hub_url` | 4000 | 0 |
| `st_hub_redact` | 4000 | 0 |
| `st_hub_retry` | 4000 | 0 |
| `st_hub_events` | 5000 | 0 |
| `st_hub_cursor` | 3000 | 0 |
| `st_hub_range` | 3000 | 0 |
| `st_hub_meta` | 3000 | 0 |
| `st_hub_gen` | 2000 | 0 |

</details>

<details><summary>rinex : 6 fonctions, 1076 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `srx_run` | 24 | 0 |
| `srx_run_long` | 1 | 0 |
| `srx_fluxhist` | 150 | 0 |
| `srx_etats` | 600 | 0 |
| `srx_sigqual` | 1 | 0 |
| `srx_declare` | 300 | 0 |

</details>

<details><summary>chaines : 6 fonctions, 22000 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `sc_hotplug` | 4000 | 0 |
| `sc_route` | 2500 | 0 |
| `sc_complete` | 3000 | 0 |
| `sc_lcaster` | 6000 | 0 |
| `sc_sink` | 500 | 0 |
| `sc_receivers` | 6000 | 0 |

</details>

<details><summary>diag : 46 fonctions, 30737 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `sd_pilier_window` | 16 | 0 |
| `sd_pilier` | 24 | 0 |
| `sd_serde_action` | 3000 | 0 |
| `sd_serde_storage` | 9000 | 0 |
| `sd_logs` | 60 | 0 |
| `sd_lower` | 4000 | 0 |
| `sd_power` | 9 | 0 |
| `sd_watchdog` | 12 | 0 |
| `sd_notify` | 8 | 0 |
| `sd_info` | 40 | 0 |
| `sd_storage` | 80 | 0 |
| `sd_smart` | 400 | 0 |
| `sd_storage_cmd` | 15 | 0 |
| `sd_storage_reply` | 17 | 0 |
| `sd_bk_slug` | 312 | 0 |
| `sd_bk_ours` | 200 | 0 |
| `sd_bk_recipients` | 12 | 0 |
| `sd_bk_archive` | 40 | 0 |
| `sd_bk_run` | 30 | 0 |
| `sd_ag_family` | 29 | 0 |
| `sd_ag_noms` | 16 | 0 |
| `sd_ag_sidereal` | 2000 | 0 |
| `sd_ag_bank` | 200 | 0 |
| `sd_ag_window` | 500 | 0 |
| `sd_ag_cn0` | 300 | 0 |
| `sd_ag_outkind` | 12 | 0 |
| `sd_ag_learned` | 49 | 0 |
| `sd_ag_engine` | 48 | 0 |
| `sd_ag_report0` | 1 | 0 |
| `sd_ag_fleet` | 3035 | 0 |
| `sd_dg_kline` | 3000 | 0 |
| `sd_dg_kjournal` | 400 | 0 |
| `sd_dg_kdmesg` | 900 | 0 |
| `sd_dg_dur` | 400 | 0 |
| `sd_dg_text` | 300 | 0 |
| `sd_dg_net` | 60 | 0 |
| `sd_dg_netchecks` | 600 | 0 |
| `sd_dg_mount` | 300 | 0 |
| `sd_dg_power` | 400 | 0 |
| `sd_dg_boots` | 400 | 0 |
| `sd_dg_bootparse` | 19 | 0 |
| `sd_dg_frlabel` | 6 | 0 |
| `sd_dg_storage` | 120 | 0 |
| `sd_dg_rx` | 120 | 0 |
| `sd_dg_serial` | 7 | 0 |
| `sd_dg_msm` | 240 | 0 |

</details>

<details><summary>miseenroute : 10 fonctions, 30400 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `sm_rxl_new` | 3000 | 0 |
| `sm_rxl_parse` | 4000 | 0 |
| `sm_rxl_reply` | 3000 | 0 |
| `sm_rxl_fichier` | 400 | 0 |
| `sm_rtk_enabled` | 3000 | 0 |
| `sm_rtk_import` | 6000 | 0 |
| `sm_mean_std` | 3000 | 0 |
| `sm_os_parse` | 4000 | 0 |
| `sm_os_sim` | 2000 | 0 |
| `sm_os_kernel` | 2000 | 0 |

</details>

<details><summary>appairage : 12 fonctions, 48000 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `sa_code` | 6000 | 0 |
| `sa_pub` | 2000 | 0 |
| `sa_sign` | 3000 | 0 |
| `sa_verify` | 3000 | 0 |
| `sa_decision` | 3000 | 0 |
| `sa_poll` | 6000 | 0 |
| `sa_explain` | 4000 | 0 |
| `sa_fingerprint` | 4000 | 0 |
| `sa_extra` | 4000 | 0 |
| `sa_paired` | 4000 | 0 |
| `sa_invitation` | 5000 | 0 |
| `sa_claim` | 4000 | 0 |

</details>

<details><summary>cli : 6 fonctions, 49000 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `scl_toml` | 20000 | 0 |
| `scl_build` | 8000 | 0 |
| `scl_add` | 3000 | 0 |
| `scl_apply` | 6000 | 0 |
| `scl_sniff` | 8000 | 0 |
| `scl_survey` | 4000 | 0 |

</details>

<details><summary>majour : 32 fonctions, 82556 cas identiques, 0 écart</summary>

| Fonction | Identiques | Écarts |
| --- | ---: | ---: |
| `smj_upd_identity` | 2 | 0 |
| `smj_upd_canonical` | 3000 | 0 |
| `smj_upd_keyvalid` | 3000 | 0 |
| `smj_upd_verify` | 3000 | 0 |
| `smj_upd_announce` | 4000 | 0 |
| `smj_upd_binary` | 3000 | 0 |
| `smj_upd_apply` | 1500 | 0 |
| `smj_upd_start` | 600 | 0 |
| `smj_mu_rte` | 3000 | 0 |
| `smj_mu_extract` | 9005 | 0 |
| `smj_mu_state` | 700 | 0 |
| `smj_mu_install` | 520 | 0 |
| `smj_fw_parse` | 6000 | 0 |
| `smj_fw_report` | 1500 | 0 |
| `smj_fw_suf` | 1203 | 0 |
| `smj_fw_proc` | 5000 | 0 |
| `smj_fwu_product` | 3000 | 0 |
| `smj_fwu_version` | 4000 | 0 |
| `smj_fwu_packet` | 1500 | 0 |
| `smj_fwu_report` | 1500 | 0 |
| `smj_fwu_pkg` | 1202 | 0 |
| `smj_fwu_proc` | 3000 | 0 |
| `smj_rx_name` | 2000 | 0 |
| `smj_rx_order` | 4000 | 0 |
| `smj_rx_job` | 4000 | 0 |
| `smj_rx_result` | 4000 | 0 |
| `smj_rx_auth` | 2624 | 0 |
| `smj_rx_managed` | 2000 | 0 |
| `smj_rx_queue` | 1200 | 0 |
| `smj_rx_readfw` | 800 | 0 |
| `smj_rx_results` | 1500 | 0 |
| `smj_rx_pending` | 1200 | 0 |

</details>

## Ce que l'instantané ne remplace pas

- **Les corpus ne sont pas commités** : près de 2,8 Go en tout. L'empreinte sha256 permet de
  vérifier qu'un corpus régénéré par le même oracle est le même.
- **Les écarts voulus restent des écarts** :
  - la Station C est « tout pro » (`docs/migration-c/ecarts-station-tout-pro.md`) ;
  - `/ui/bibliotheques.json` donne les bibliothèques C vraiment liées, avec leur licence
    (`c_port/station-reseau/bibliotheques-c.tsv`), au lieu des crates du `Cargo.lock`. Le banc API
    vérifie la forme de la réponse C au lieu de la comparer au Rust.
- **Sans la Station Rust**, `make test-station-c` (branché sur `test-station`, `normes-station`,
  `asan-station` et `valgrind-station` quand `crates/station-core` manque) lance les mêmes
  programmes d'essai avec `--c-seul`, plus `station-reseau/banc/seul.py` (30 contrôles de bout en
  bout sur la Station C seule). Les contrôles propres au C y sont moins nombreux qu'ici, car une
  partie d'entre eux tourne à l'intérieur du traitement du corpus :

  | Programme | Contrôles C avec corpus (ci-dessus) | Contrôles C en `--c-seul` |
  | --- | ---: | ---: |
  | station (socle) | 64261 | 178 |
  | reseau | 11468 | 162 |
  | rinex | 208 | 208 |
  | chaines | 22 | 22 |
  | diag | 99 | 27 |
  | miseenroute | 8 | 8 |
  | appairage | 351 | 351 |
  | cli | 18 | 18 |
  | majour | 12 | 12 |

## Essais Rust de la Station (dernière CI de `main`)

Ces essais vivent dans les crates Rust et partiront avec elles. Dernière exécution verte : CI de
`main`, exécution 49835971905 (commit `45a45ff5d`, travail 153556367251).

| Essais | Réussis | Ignorés |
| --- | ---: | ---: |
| `station-core` (bibliothèque) | 404 | 9 |
| `station-core` `tests/horodatage_formats.rs` | 13 | 0 |
| `station-core` `tests/horodatage_local.rs` | 1 | 0 |
| `station` `tests/assistant.rs` | 1 | 0 |
| **Total** | **419** | **9** |
| hub `tests/liaison_station.rs` (dépend de `station-core`) | 14 | 8 |

Leur comportement est couvert par les corpus ci-dessus (même entrées, même sorties au bit près) et
par les contrôles propres au C. Les essais du hub qui lancent la Station Rust (`liaison_station.rs`,
et côté C `verif-station-autonome`, `chaine`, `chaine-corrections`) devront être repris contre la
Station C avant l'étape 3 : voir `station-sortie-du-rust.md`.
