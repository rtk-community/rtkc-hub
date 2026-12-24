# Architecture

```
 Bases RTKBase ──NTRIP (ou tunnel WireGuard 10.88.0.0/24)──▶ ┌──────────────────────────┐ ──NTRIP──▶ Rovers
 crtk.net (Centipède) ◀──proxy à la demande───────────────── │ caster C23 du projet     │            (NEAR)
                                                            └──────────┬───────────────┘
                     API admin /adm/api/v1 (réseau Docker interne)      │ flux NTRIP
             ┌───────────────────────────┬───────────────────────────┼─────────────────────┐
             ▼                           ▼                           ▼                     ▼
      backoffice (C23)             gnss-qc (QC 10 s)         gnss-transform (relais)   gnss-sim (essais)
  API, WS, front, alertes,     latence, satellites, bandes,   réécriture 1005/1006,     gnss-ppp (PPP-AR bases)
  sessions, trafic, config     1005/1033/1230, score, banc    filtres → mountpoint _C   gnss-ssr (combinaison SSR)
  du caster, WireGuard
             └──────────────────────────────┬───────────────────────────┘
                                            ▼
                                   PostgreSQL 19 (+ sauvegarde quotidienne)
```

- **VBS** : `vbsd` (millipede-vbs-service) est un service à part, atteint par le caster seulement
  (`GET /<lat>/<lon>/<alt>` + GGA) ; il tire les bases physiques du caster en NTRIP
  ordinaire. Le hub lui écrit `base_cache.json` et `coordinates.json` (volume partagé ; le lanceur du
  conteneur envoie SIGHUP au moteur quand le manifeste `reference-manifest.json` change) et lance
  son `--decide` pour la décision et la couverture ([integration-vbs-rtkc.md](integration-vbs-rtkc.md)).
- **Le caster reste le seul serveur NTRIP.** Le hub lit son état par l'API admin, génère
  `sourcetable.dat` et `source.auth` depuis la base de données puis demande un rechargement. Le QC et le
  relais sont des clients et des sources NTRIP ordinaires.
- **Rust** pour tout le code nouveau : `gnss-codec` (RTCM3, MSM, SSR, IGS SSR, géodésie), `ntrip`
  (client/source asynchrones), `gnss-engine` (orbites, SSR, modèles, PPP/PPP-AR, combinaison,
  post-traitement, simulateur : [moteur.md](moteur.md)), `rtkc-hub` (services). Le C reste
  limité au fork du caster.
- **Moteur GNSS** : `gnss-ppp live` suit les bases `ppp_enabled` (PPP-AR avec les corrections SSR
  d'un mountpoint du caster, écart à la référence, adoption) ; `gnss-ssr` combine des flux SSR et
  publie un IGS SSR sur le caster, comme une source ordinaire.
- **Événements** : le QC et le relais ouvrent ou résolvent des alertes en base et publient sur
  `pg_notify('hub_events')` ; le back-office relaie vers les WebSocket et envoie seul les notifications.
- **Connexions internes** repérées par leur user-agent `NTRIP RtkcHub-internal` et exclues des
  statistiques d'usage.
- **PostgreSQL standard**, sans extension (coordonnées en double précision, index BRIN, purge horaire
  au-delà de `RETENTION_DAYS`) : rien de spécifique à installer sur le Pi.

## Modèle de données

`users`, `bases` (origine `local` / `proxy` / `remote`, état, référence ECEF, banc, QC, VPN),
`base_positions`, `sessions`, `traffic` (minute × mountpoint), `gga_points` (1/min, qualité, satellites,
altitude, vitesse), `rover_sessions` (évaluation d'une session client), `rover_flags` (signalements),
`ip_blocks`, `moderation_log`, `stream_qc` (fenêtres de 10 s), `alerts` (une ouverte par clé),
`transform_rules`, `vpn_peers`, `telemetry`, `benches`, `settings`, `vbs_coordinates` (document de
référence importé), `vbs_probes`, `vbs_coverage`, `base_ppp_state` et `base_ppp` (PPP des bases),
`ssr_sources`, `ssr_source_state`, `ssr_config`, `ssr_state` (combinaison SSR).

Le suivi des rovers tourne dans le back-office (`rover_watch.rs`, à chaque collecte de 5 s) ; la
classification est une fonction pure (`rovers.rs`), testée sans base de données.

## Moteur GNSS

Les phases 5 à 8 de l'audit (SSR, PPP/PPK post-traité, combinaison SSR et PPP-AR) sont des services du
même workspace ([moteur.md](moteur.md)). La correction réseau pour les rovers est celle de la station
virtuelle `vbsd` ([integration-vbs-rtkc.md](integration-vbs-rtkc.md)) : le hub lui fournit ses entrées (positions de référence, dont
celles adoptées depuis le PPP, scores) et la validation, plutôt qu'un moteur concurrent.

## Agent serveur (`hub-host`)

Conteneur `host` (`network_mode: host`, `pid: host`, `/` monté en lecture seule sur `/host`, socket
Docker en lecture, `./data/host` en écriture). Il ne fait que lire : /proc (processeur, mémoire,
réseau, montages), /sys (température, état des interfaces), la socket Docker (conteneurs, stats),
et les fichiers déposés par le script hôte (`updates.json`, `action-result.json`). Il envoie ses
relevés à `POST /api/v1/host/report` (jeton `HOST_AGENT_TOKEN`) et écrit la demande d'action
rendue par le back-office dans `data/host/request`, que seul le script hôte (root, minuteur
systemd) exécute. Les métriques vont dans `host_metrics` (rétention commune), l'état courant dans
`host_state`.
