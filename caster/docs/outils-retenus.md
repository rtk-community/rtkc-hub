# Outils retenus pour la charge et les fonctions en plus

**Décision du propriétaire du 01/12/2026**, prise sur le recensement des outils fait le même jour
(licence vérifiée à la source, version, entretien) : il retient tout ce que le recensement donnait
comme nécessaire. Grafana sert aux graphiques et aux tableaux de bord, et sans doute au reste de
la surveillance. Ce document dit **à quelle étape** de `docs/conception.md` § 5 chaque outil
entre. Rien n'est installé ni intégré par ce document : chaque outil arrive dans la PR de son
étape, avec ses preuves (`AGENTS.md` § 3).

Règles qui ne changent pas :

- licences compatibles avec l'AGPL-3.0 ;
- un outil sous GPL tourne comme programme à part, jamais lié au caster ;
- aucun service en ligne obligatoire : tout tourne chez l'exploitant ;
- une panne d'un outil de surveillance ou de répartition n'arrête jamais le service NTRIP
  (note des modules, § 1).

## Pour le caster

| Outil | Licence | Ce qu'il fait | Étape |
|---|---|---|---|
| Métriques Prometheus étendues, sur `GET /adm/api/v1/metrics` (déjà au contrat, `docs/contrats/admin-api.md` § 4) | AGPL-3.0 (la nôtre) | Plus de compteurs (connexions, débits, refus, file des événements), écrits ici : la seule bibliothèque C existante est abandonnée depuis 2020 | 7 |
| protobuf-c | BSD-2-Clause | API d'administration en Protobuf (note des modules, § 3) | 7 |
| VictoriaMetrics, node_exporter | Apache-2.0 | Garde les mesures du caster et de la machine ; léger, tourne sur un Raspberry Pi | 7, dans l'installation du hub |
| Grafana | AGPL-3.0 | Graphiques et tableaux de bord (caster, machine, ClickHouse) ; tableaux livrés avec l'installation | 7, dans l'installation du hub |
| WAMR | Apache-2.0 WITH LLVM-exception | Moteur WebAssembly, **retenu le 04/12/2026** après le banc (`extensions/wasm-moteur.md`) : interprète rapide avec compteur d'instructions ; wasm3 (MIT) écarté (ne borne pas le temps d'une boucle) | 8 |
| HAProxy | GPL-2.0-or-later | **À comparer au frontal nginx déjà en place** (`deploy/frontal` du hub : TLS, puis PROXY v1 vers le caster) : retenu seulement s'il apporte plus (contrôle de santé, répartition entre plusieurs casters) | 9 |
| keepalived | GPL-2.0-or-later | Adresse IP flottante entre deux machines **d'un même site** seulement. Ce n'est pas le secours de l'étape 11 : la machine de secours peut être n'importe où dans le monde, la bascule est pilotée par le hub (décision du propriétaire, `deploy/failover/README.md` du hub) | 9, si deux machines sur un même site |
| Protocole PROXY | spécification libre | Le caster lit déjà PROXY v1 (`docs/contrats/ntrip.md`, `src/net/adresse.c`), ce que le frontal nginx envoie. PROXY v2 seulement si HAProxy est retenu et l'exige | 9, si besoin |
| toxiproxy, tc netem | MIT, GPL-2.0 | Essais de pannes : latence, coupures, pertes entre le caster, ses relais et NATS | 9 |
| Générateur de charge NTRIP, écrit ici en C sur libevent | AGPL-3.0 (la nôtre) | Des milliers de rovers simulés (NTRIP 1 et 2, GGA, débit et latence mesurés). Aucun outil libre ne le fait. | 10 |
| perf, bpftrace, bcc, heaptrack | GPL-2.0, Apache-2.0, LGPL-2.1+ | Où le caster passe son temps et sa mémoire sous charge (outils de banc, pas livrés) | 10 |
| Réglages du noyau (files d'attente, mémoires TCP, fichiers ouverts) | — | Écrits dans l'installation, mesurés au banc | 10 |
| kTLS (OpenSSL) | Apache-2.0 | À mesurer seulement, surtout sur Raspberry Pi (pas d'accélération AES sur Pi 4) | 10 |
| AFL++ | AGPL-3.0 (outil de banc, pas livré) | Fuzzing longue durée des lecteurs, déjà en place (`make afl`) ; s'étend à chaque nouveau lecteur | en cours |

## Pour le hub (dépôt `rtk-community/rtkc-hub`)

Détail dans le dépôt du hub (`docs/outils-retenus-hub.md`). Le hub a déjà sa géodésie ITRF/ETRF, son frontal nginx (TLS, puis PROXY v1 vers le caster),
Ginan (calcul SSR régional, piloté par le service de secours), des cartes Leaflet et des métriques au format Prometheus :
PROJ n'y sert que de référence d'essai, Ginan servira aussi la correction automatique de position (PRIDE
PPP-AR seulement en contrôle), Leaflet est gardé. À ajouter au hub : Grafana, VictoriaMetrics, node_exporter,
Authelia, PgBouncer, nftables et fail2ban.

## À évaluer (décision du propriétaire du 01/12/2026)

Le propriétaire veut regarder ceux-ci, puis décider après essai. Chaque évaluation donne une
mesure ou un essai réel, et une recommandation : adopter ou non.

| Outil | Licence | Ce qu'on évalue | Où |
|---|---|---|---|
| kTLS (OpenSSL) | Apache-2.0 | Gain de processeur et de mémoire sous forte charge TLS, x86 et Raspberry Pi ; fonctionne-t-il avec les bufferevents OpenSSL de libevent ? | caster, étape 10 |
| k6, vegeta | AGPL-3.0, MIT | Charge sur l'API d'administration et la sourcetable (HTTP), à côté du générateur NTRIP écrit ici | caster, étapes 7 et 10 |
| CrowdSec | MIT (moteur) | Listes de blocage à partir des journaux du caster et du hub, **en local seulement** (son service central est un service en ligne) ; comparaison avec fail2ban | hub |
| Pyroscope | AGPL-3.0 | Profilage en continu du caster au banc de charge | caster, étape 10 |
| Valkey | BSD-3-Clause | Un cache sert-il à quelque chose (compteurs, sessions du back-office) ? Si non, rien n'est ajouté | hub |
| pyrtcm, pyubx2, pysbf2 | BSD-3-Clause | Lecture RTCM, u-blox et Septentrio dans les essais et outils (SBF du mosaic-X5) | hub, Station, essais |
| Anubis (G-Nut) | GPL-3.0 (à confirmer) | Qualité des RINEX (multitrajet, sauts de cycle), comme programme à part ; licence à vérifier d'abord | hub |

## Écartés

- **gfzrnx** : pas libre, licence payante en exploitation.
- **Redis 8** : licence RSAL, SSPL ou AGPL selon le cas ; si un cache devient utile, Valkey
  (BSD-3-Clause).
- **pgcat** : à l'arrêt depuis 2025.
- **tsung** : pas de version depuis 2023.
- **io_uring** : libevent ne le gère pas. epoll suffit jusqu'à 100 000 connexions surtout
  inactives ; à revoir seulement si le banc de l'étape 10 le montre.
