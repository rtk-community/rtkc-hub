# Outils retenus pour le hub (décision du 01/12/2026)

Le propriétaire a retenu le 01/12/2026 les outils donnés comme nécessaires par le recensement du
même jour. Le détail des outils du caster et l'étape où chacun entre sont dans le dépôt du caster
(`docs/outils-retenus.md`). Ce document dit ce que cette décision veut dire **pour le hub**, en
partant de ce que le hub a déjà.

Rien n'est installé par ce document : chaque outil arrive dans sa propre PR, avec ses preuves.

## Déjà dans le hub

Le recensement les présentait comme nouveaux ; ils sont déjà là.

| Besoin | Déjà en place | Suite |
|---|---|---|
| Passage ITRF ↔ ETRF à la bonne époque | Code de géodésie du relevé (`espace-rover/releve/src/repere.rs`, `geodesie.rs`) : RGF93 v2b = ETRF2000 époque 2019.0, ITRF2020 | **PROJ** (MIT) seulement comme référence d'essai : comparer nos transformations à PROJ sur des points connus, sans l'ajouter au hub |
| Calcul GNSS de précision | **Ginan** 4.1.4 : calcul SSR régional (`scripts/veille-outils.toml`, `docker-compose.yml`), piloté par le service de secours (`deploy/failover/ginan_*`), plan dans `docs/ginan-ppp-ssr-regional.md`. La surveillance des positions des bases n'existe pas encore : elle est prévue (`docs/station/retours-30-11.md`, point 9) | S'en servir pour la correction automatique de la position de référence (`docs/station/retours-30-11.md`, point 9) ; **PRIDE PPP-AR** (GPL-3.0, programme à part) seulement comme contrôle indépendant, si Ginan ne suffit pas |
| Cartes | **Leaflet** 1.9.4 (BSD-2-Clause), dans le back-office | Garder Leaflet. MapLibre (BSD-3-Clause) seulement si des cartes vectorielles deviennent utiles |
| Frontal TLS | **nginx** (`deploy/frontal`) : termine TLS, aiguille, et passe l'adresse du client au caster par PROXY v1 | HAProxy seulement s'il apporte plus (contrôle de santé, répartition entre plusieurs casters) ; keepalived seulement entre deux machines d'un même site : le secours entre sites est piloté par le hub (`deploy/failover/README.md`) |
| Métriques | Format Prometheus déjà exposé (caster, patch 0008 ; QC du hub) | Ajouter **VictoriaMetrics** et **Grafana** à l'installation pour les garder et les afficher |

## À ajouter

- **Grafana** (AGPL-3.0) et **VictoriaMetrics** (Apache-2.0), **node_exporter** (Apache-2.0) :
  graphiques et tableaux de bord du hub entier, dans le Docker Compose, sans rien d'ouvert sur
  Internet par défaut.
- **Authelia** (Apache-2.0) : connexion unique et double facteur devant le back-office.
- **PgBouncer** (ISC) : connexions PostgreSQL du back-office.
- **nftables et fail2ban** (GPL-2.0) : plafonds de connexions par IP et bannissement après des
  échecs d'identification répétés.

## À évaluer avant de décider

Chacun reçoit un essai réel ou une mesure, puis une recommandation au propriétaire :

- **CrowdSec** (MIT), en local seulement, comparé à fail2ban ;
- **Valkey** (BSD-3-Clause), seulement si un cache sert vraiment ;
- **pyrtcm, pyubx2, pysbf2** (BSD-3-Clause), dans les essais et outils (SBF du mosaic-X5) ;
- **Anubis** (G-Nut), contrôle de qualité des RINEX, licence à vérifier d'abord.

## Écartés

- **gfzrnx** : pas libre, licence payante en exploitation.
- **Redis 8** : licence RSAL, SSPL ou AGPL selon le cas.
- **pgcat** : à l'arrêt depuis 2025.
