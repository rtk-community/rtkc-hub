# Hub en C — 1. Inventaire

Phase 1 de la « porte de sortie » demandée par le propriétaire : pouvoir proposer un jour le hub
à un projet qui refuse le Rust. Ce document compte **ce qu'il y aurait à convertir**, module par
module. L'architecture proposée est dans [architecture.md](architecture.md), l'estimation et
l'ordre de conversion dans [estimation.md](estimation.md).

Les chiffres sont produits par `c/rtkc-hub/tools/inventaire.py` (relançable :
`python3 c/rtkc-hub/tools/inventaire.py . --md`) sur `main` du 19 novembre 2026. Le rôle,
la classe et le type de chaque module sont écrits à la main dans ce script ; le reste (lignes,
essais, requêtes SQL, paquets Rust) est compté automatiquement.

## Ce qu'il faut retenir

- `crates/hub` compte **63 678 lignes** (sources et essais), plus 4 paquets dont il dépend :
  `ntrip` (1 209), `pairing-protocol` (251), `gnss-codec` (5 439) et surtout **`gnss-engine`
  (36 410)**, que la consigne ne citait pas mais dont le hub se sert (PPP, RTK, levé, PPK, ciel).
- Le **service indispensable** (bases, flux, caster, comptes, alertes, API des stations) tient en
  **≈ 17 500 lignes hors essais**, dont 1 600 de « socle » (serveur, configuration, base de
  données) qui ne se convertissent pas ligne à ligne mais se remplacent par un socle C.
- **Le service indispensable n'a presque pas besoin du moteur GNSS** : il ne lui emprunte que
  quatre petites choses (lecture d'un fichier ANTEX, trois seuils de qualité, le nom d'un système
  de référence, un type de coordonnées). Les 36 000 lignes du moteur ne servent qu'aux fonctions
  « utiles » (PPP, RTK, levé absolu, PPK, combinaison SSR).
- Toutes les dépendances Rust ont un équivalent C sous licence compatible avec l'AGPL-3.0 du hub
  (tableau ci-dessous). Un seul point d'attention : `libxcrypt` (LGPL, lien dynamique, déjà exigée
  par le caster d'origine) pour le format de mot de passe du fichier `source.auth`.
- Essais Rust existants : 328 dans le hub (dont 39 d'intégration dans `crates/hub/tests/`),
  18 dans `ntrip`, 51 dans `gnss-codec`, 268 dans `gnss-engine`. Les essais d'intégration
  (`liaison_station.rs`, `audit_exterieur.rs`, `securite_comptes.rs`) parlent au hub par HTTP :
  ils pourront être rejoués **tels quels** contre le hub C.

## Classes

| Classe | Sens | Modules | Lignes | dont hors essais | Essais Rust |
|---|---|---:|---:|---:|---:|
| **I** — indispensable | sans lui, pas de service : bases, flux, caster, comptes, alertes, API des stations | 37 | 20 689 | 17 468 | 134 |
| **U** — utile | apporte de la valeur, mais le réseau tourne sans : QC, PPP, RTK, levé, rovers, VBS, mises à jour… | 56 | 71 795 | 51 145 | 446 |
| **A** — accessoire | outils d'essai et d'aide : simulateurs, IA, serveur MCP, pages annexes | 15 | 10 202 | 6 995 | 50 |

(Les paquets `ntrip`, `pairing-protocol`, `gnss-codec` et `gnss-engine` sont comptés dans ces
classes ; `gnss-codec` est coupé en deux : sa partie essentielle en I, ses messages SSR et
transformations de systèmes de référence en U.)

## Types de travail

Le temps de conversion dépend moins du nombre de lignes que de la nature du code :

| Type | Sens | Comment on prouve l'équivalence |
|---|---|---|
| **S** — socle | serveur HTTP, configuration, connexion PostgreSQL, erreurs, routeur | remplacé par le socle C (pas de conversion ligne à ligne) |
| **L** — logique pure | lecture de jetons, de trames, règles, calculs simples | oracle Rust ligne à ligne, comme pour `mh_auth` (fait) |
| **H** — routes HTTP + SQL | une route lit la requête, interroge la base, répond en JSON | mêmes requêtes HTTP aux deux hubs, mêmes réponses JSON, même état en base |
| **N** — service réseau | boucles de fond, NTRIP, TLS, courriel, WebSocket | faux caster et faux serveurs, même horloge, même état final |
| **E** — calcul GNSS | moteur numérique (PPP, RTK, éphémérides) | mêmes fichiers, écarts numériques bornés (comme le cœur réseau, PR #266) |
| **T** — outil | simulateurs, outils en ligne de commande | sorties comparées |

## Équivalents C proposés et licences

| Paquet Rust | Rôle | Équivalent C | Licence |
|---|---|---|---|
| axum, tower-http | serveur HTTP, routes, limites | libevent 2.1 (bufferevents) + analyseur HTTP **llhttp** + routeur maison | BSD-3 (libevent, déjà dans le caster d'origine), MIT (llhttp) |
| axum `ws` | WebSocket | code maison RFC 6455 (≈ 500 lignes, fuzzé) | BSD-2 (le nôtre) |
| tokio | tâches asynchrones | boucle libevent + groupe de fils (pthreads) | BSD-3 |
| rustls, axum-server, tokio-rustls, webpki-roots | TLS serveur et client | **OpenSSL 3** (`libevent_openssl`), magasin de certificats du système | Apache-2.0 |
| sqlx (PostgreSQL) | base de données, migrations | **libpq** + lecteur de migrations compatible sqlx | PostgreSQL (permissive) |
| serde, serde_json | JSON | **jansson** (le caster emploie json-c, MIT, possible aussi) | MIT |
| argon2 | mots de passe | **libargon2** (implémentation de référence) | CC0 ou Apache-2.0 |
| jsonwebtoken | jetons de session | OpenSSL HMAC + ≈ 150 lignes (prouvé : `c/rtkc-hub`) | Apache-2.0 |
| ring | SHA-256, HMAC, Ed25519, chiffrement | OpenSSL 3 (EVP) | Apache-2.0 |
| rcgen, x509-parser, pem | certificats des stations | OpenSSL 3 (X509, PEM) | Apache-2.0 |
| reqwest | client HTTP (webhooks, Telegram, caster) | **libcurl** | curl (type MIT) |
| lettre | courriel SMTP | libcurl (SMTP) | curl |
| chrono, time | dates | `time.h` + ≈ 200 lignes (RFC 3339) | — |
| uuid, rand | identifiants, aléa | `getrandom(2)` | — |
| rand_distr | lois de probabilité (simulateurs) | ≈ 30 lignes (Box-Muller) | — |
| flate2 | gzip | zlib | zlib |
| pulldown-cmark | page Aide (Markdown) | cmark | BSD-2 |
| x25519-dalek | clés WireGuard | OpenSSL X25519 | Apache-2.0 |
| qrcode | QR code de la double authentification | QR-Code-generator (Nayuki), **pas** libqrencode (LGPL) | MIT |
| toml | fichiers de flotte (simulateur) | tomlc99 | MIT |
| sha-crypt | `source.auth` du caster | `crypt_r` de libxcrypt (déjà exigée par le caster) | LGPL-2.1 (lien dynamique) |
| base64, urlencoding | encodages | maison (prouvé : `c/rtkc-hub/src/b64.c`) | BSD-2 |
| tracing | journal | journal maison (stderr, GELF comme le caster) | — |
| rtcm-rs (via gnss-codec) | décodage RTCM complet en JSON | décodeur RTCM 3 de RTKLIB/MRTKLIB | BSD-2 |
| nalgebra (via gnss-engine) | matrices | fonctions matricielles de RTKLIB, ou LAPACK | BSD-2, BSD-3 |

## Tableau complet

Colonnes : classe (I/U/A), type (S/L/H/N/E/T), rôle, lignes totales, lignes hors essais (ce qui
suit `#[cfg(test)]` est compté comme essai), nombre d'essais Rust, nombre de requêtes SQL
(`sqlx::query…`), paquets Rust employés, équivalents C.

| Module | Classe | Type | Rôle | Lignes | dont hors essais | Essais | SQL | Paquets Rust | Équivalent C |
|---|---|---|---|---:|---:|---:|---:|---|---|
| `src/ai.rs` | A | N | « Demander à l’assistant IA » : appel à un modèle d’IA. | 327 | 213 | 2 | 2 | reqwest, serde_json, sqlx, tokio | jansson, libcurl, libevent + pthreads, libpq |
| `src/alerts.rs` | I | N | Alertes : ouverture idempotente, résolution, webhook, Telegram, courriel. | 572 | 532 | 2 | 13 | lettre, reqwest, serde_json, sqlx | jansson, libcurl, libcurl (SMTP), libpq |
| `src/api/agent.rs` | A | H | Comptes IA : missions d'analyse, propositions. | 969 | 944 | 1 | 38 | axum, chrono, ring, serde_json, sqlx, tokio | OpenSSL, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/bases.rs` | I | H | Bases, bancs d'essai, séries QC, positions, télémétrie. | 1341 | 1266 | 3 | 38 | axum, chrono, gnss-engine, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/branding.rs` | A | H | Sous-titre affiché à côté du nom du hub. | 79 | 79 | 0 | 3 | axum, serde_json, sqlx | jansson, libevent (evhttp), libpq |
| `src/api/core.rs` | I | H | Connexion, comptes, vue d'ensemble, état du caster, WebSocket. | 1049 | 978 | 2 | 25 | axum, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq |
| `src/api/decipede.rs` | U | H | Stations Decipede (contrat 16). | 917 | 756 | 6 | 11 | axum, chrono, gnss-engine, ring, serde_json, sqlx, tokio | OpenSSL, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/dns_credentials.rs` | U | H | Inventaire des identifiants DNS (administrateur). | 200 | 181 | 1 | 13 | axum, serde_json, sqlx, uuid | getrandom, jansson, libevent (evhttp), libpq |
| `src/api/engine.rs` | U | H | Routes PPP et SSR. | 1057 | 1029 | 1 | 35 | axum, chrono, ntrip, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/failover.rs` | U | H | Commande de bascule, auditée. | 110 | 90 | 1 | 4 | axum, serde_json, sqlx, uuid | getrandom, jansson, libevent (evhttp), libpq |
| `src/api/help.rs` | A | H | Page Aide : manuel Markdown rendu en HTML. | 163 | 122 | 2 | 0 | axum, pulldown-cmark | cmark, libevent (evhttp) |
| `src/api/host.rs` | U | H | État du serveur (matériel, système, conteneurs). | 717 | 648 | 3 | 14 | axum, chrono, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/invitations.rs` | U | H | Invitations d'opérateurs. | 340 | 340 | 0 | 17 | axum, base64, chrono, ring, serde_json, sqlx, tokio | OpenSSL, jansson, libevent (evhttp), libevent + pthreads, libpq, maison, time.h |
| `src/api/mfa.rs` | I | H | Routes de la double authentification. | 432 | 412 | 1 | 21 | axum, chrono, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/mod.rs` | I | S | Routeur HTTP /api/v1 : 170 routes, WebSocket, fichiers statiques. | 603 | 603 | 0 | 0 | axum, tower-http | libevent (evhttp) |
| `src/api/ops.rs` | I | H | Exploitation : sessions, carte, statistiques, alertes, relais. | 549 | 549 | 0 | 18 | axum, chrono, gnss-codec, ntrip, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/pairing.rs` | I | H | Appairage d'une Station (contrat 20). | 1005 | 983 | 1 | 21 | axum, base64, chrono, rand, ring, serde_json, sqlx, tokio | OpenSSL, getrandom, jansson, libevent (evhttp), libevent + pthreads, libpq, maison, time.h |
| `src/api/pairing_auto.rs` | I | H | Validation automatique de l'appairage d'une nouvelle base. | 730 | 564 | 7 | 22 | axum, serde_json, sqlx | jansson, libevent (evhttp), libpq |
| `src/api/password.rs` | I | H | Mot de passe oublié (jeton à usage unique, courriel). | 226 | 216 | 1 | 4 | axum, chrono, ring, serde_json, sqlx | OpenSSL, jansson, libevent (evhttp), libpq, time.h |
| `src/api/privacy.rs` | A | H | Page publique « Vie privée ». | 92 | 92 | 0 | 0 | axum | libevent (evhttp) |
| `src/api/public_casters.rs` | U | H | Catalogue des casters publics. | 449 | 397 | 2 | 20 | axum, serde_json, sqlx | jansson, libevent (evhttp), libpq |
| `src/api/receivers.rs` | U | H | Firmwares des récepteurs (contrat 18). | 1020 | 565 | 2 | 30 | axum, chrono, ring, serde_json, sqlx, tokio | OpenSSL, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/reports.rs` | U | H | Réception des rapports d'erreur (stations, rovers, applis). | 371 | 371 | 0 | 3 | axum, chrono, ring, serde_json, sqlx, uuid | OpenSSL, getrandom, jansson, libevent (evhttp), libpq, time.h |
| `src/api/resources.rs` | U | H | Budget de ressources Ginan souhaité. | 341 | 294 | 2 | 17 | axum, serde_json, sqlx, uuid | getrandom, jansson, libevent (evhttp), libpq |
| `src/api/rinex_portal.rs` | U | H | Portail RINEX du back-office. | 290 | 275 | 1 | 0 | axum, chrono, flate2, gnss-engine, serde_json, tokio | jansson, libevent (evhttp), libevent + pthreads, time.h, zlib |
| `src/api/rover.rs` | U | H | API publique des rovers (carte des bases, R3, R4). | 852 | 711 | 8 | 2 | axum, chrono, gnss-codec, serde_json, sqlx | jansson, libevent (evhttp), libpq, time.h |
| `src/api/rover_apps.rs` | U | H | Applications de flotte (R2, R11). | 288 | 275 | 1 | 6 | axum, chrono, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/rover_devices.rs` | U | H | Appareils de rover, quotas (R2, R6). | 861 | 795 | 5 | 18 | axum, chrono, ring, serde_json, sqlx, tokio | OpenSSL, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/rover_events.rs` | U | H | Événements des appareils de rover (R7). | 591 | 421 | 4 | 12 | axum, chrono, gnss-codec, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/rover_ppk.rs` | U | H | Service PPK (R9 bis) : dépôt du journal, calcul. | 427 | 427 | 0 | 12 | axum, chrono, gnss-engine, ring, serde_json, sqlx, tokio, uuid | OpenSSL, getrandom, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/rover_rinex.rs` | U | H | RINEX de la base pour le post-traitement (R9). | 526 | 526 | 0 | 12 | axum, chrono, gnss-engine, ring, serde_json, sqlx, tokio, uuid | OpenSSL, getrandom, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/rover_ws.rs` | U | N | Passerelle WebSocket des rovers (R5). | 425 | 392 | 3 | 1 | axum, base64, gnss-codec, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, maison |
| `src/api/rovers.rs` | I | H | Rovers : sessions en cours, détail, statistiques. | 457 | 457 | 0 | 15 | axum, serde_json, sqlx | jansson, libevent (evhttp), libpq |
| `src/api/search.rs` | U | H | Moteur de recherche du back-office. | 513 | 503 | 1 | 11 | axum, ntrip, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq |
| `src/api/station.rs` | I | H | API des stations v1 (contrats 1 à 15) : jetons st1, santé, réglages. | 3071 | 2750 | 10 | 67 | axum, chrono, gnss-codec, gnss-engine, serde_json, sqlx, tokio, uuid | getrandom, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/storage.rs` | U | H | Tâches de stockage locales, auditées. | 39 | 39 | 0 | 2 | axum, serde_json, sqlx | jansson, libevent (evhttp), libpq |
| `src/api/survey.rs` | U | H | Routes du levé absolu. | 225 | 225 | 0 | 10 | axum, gnss-engine, serde_json, sqlx | jansson, libevent (evhttp), libpq |
| `src/api/updates.rs` | U | H | Mises à jour des stations (contrat 17) : plans, suivi. | 1124 | 1124 | 0 | 44 | axum, chrono, ring, serde_json, sqlx, tokio | OpenSSL, jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/api/vbs.rs` | U | H | Routes de la station virtuelle. | 397 | 397 | 0 | 14 | axum, chrono, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq, time.h |
| `src/archive.rs` | U | E | Archive RTCM des bases et production de RINEX. | 457 | 393 | 2 | 0 | chrono, flate2, gnss-engine | time.h, zlib |
| `src/auth.rs` | I | L | Mots de passe argon2, jetons JWT, rôles (CONVERTI : c/rtkc-hub). | 451 | 323 | 3 | 1 | argon2, axum, chrono, jsonwebtoken, rand, sqlx, tokio, urlencoding | OpenSSL HMAC, getrandom, libargon2, libevent (evhttp), libevent + pthreads, libpq, maison, time.h |
| `src/bin/backoffice.rs` | I | S | Programme principal : HTTP, HTTPS des stations, tâches de fond. | 180 | 180 | 0 | 0 | axum, axum-server, ring, rustls, sqlx, tokio | OpenSSL, libevent (evhttp), libevent + pthreads, libpq |
| `src/bin/gnss_net.rs` | A | E | Cœur réseau hors ligne (CONVERTI : c/rtkc-net, `mnet-gnss-net`). | 977 | 776 | 2 | 0 | gnss-engine, serde_json | jansson |
| `src/bin/gnss_ppp.rs` | U | E | Service PPP / PPP-AR temps réel et hors ligne. | 2843 | 2466 | 8 | 3 | chrono, gnss-codec, gnss-engine, ntrip, serde_json, sqlx, tokio | jansson, libevent + pthreads, libpq, time.h |
| `src/bin/gnss_qc.rs` | U | N | Service de contrôle qualité temps réel des bases. | 1045 | 1045 | 0 | 15 | chrono, gnss-codec, ntrip, serde_json, sqlx, tokio | jansson, libevent + pthreads, libpq, time.h |
| `src/bin/gnss_sim.rs` | A | T | Simulateur de bases et rovers pour essais. | 2360 | 1723 | 6 | 0 | chrono, gnss-codec, gnss-engine, ntrip, rand, serde_json, tokio | getrandom, jansson, libevent + pthreads, time.h |
| `src/bin/gnss_ssr.rs` | U | E | Service de combinaison SSR. | 729 | 729 | 0 | 4 | gnss-codec, gnss-engine, ntrip, serde_json, sqlx, tokio | jansson, libevent + pthreads, libpq |
| `src/bin/gnss_transform.rs` | U | N | Relais transformateur : lit, transforme, republie. | 250 | 250 | 0 | 4 | gnss-codec, gnss-engine, ntrip, serde_json, sqlx, tokio | jansson, libevent + pthreads, libpq |
| `src/bin/hub_host.rs` | U | N | Agent hub-host : relève le matériel de l'hôte. | 679 | 51 | 3 | 0 | libc, reqwest, serde_json, tokio | jansson, libc, libcurl, libevent + pthreads |
| `src/bin/hubctl.rs` | U | T | Outil d'exploitation en ligne de commande. | 195 | 195 | 0 | 5 | libc, serde_json, sqlx, tokio | jansson, libc, libevent + pthreads, libpq |
| `src/bin/mcp.rs` | A | T | Serveur MCP pour agents (un agent…) (CONVERTI : c/rtkc-hub, `mh-mcp`). | 465 | 393 | 2 | 0 | reqwest, serde_json | jansson, libcurl |
| `src/castercfg.rs` | I | N | Écrit sourcetable.dat, source.auth, blocklist du caster. | 553 | 442 | 7 | 8 | ntrip, ring, sha-crypt, sqlx, tokio | OpenSSL, libevent + pthreads, libpq, libxcrypt |
| `src/clientip.rs` | I | L | Adresse réelle du client derrière les proxys de confiance. | 161 | 114 | 1 | 0 | axum | libevent (evhttp) |
| `src/config.rs` | I | S | Configuration par variables d'environnement (.env). | 373 | 349 | 2 | 0 | reqwest | libcurl |
| `src/db.rs` | I | S | Connexion PostgreSQL avec reprise, migrations, premier démarrage. | 281 | 264 | 1 | 17 | sqlx, tokio | libevent + pthreads, libpq |
| `src/dns_probe.rs` | U | N | Sonde DNS en lecture seule. | 280 | 133 | 4 | 0 | reqwest, ring, serde_json, tokio | OpenSSL, jansson, libcurl, libevent + pthreads |
| `src/dns_vault.rs` | U | L | Identifiants DNS chiffrés. | 84 | 59 | 2 | 0 | base64, rand, ring | OpenSSL, getrandom, maison |
| `src/ephstream.rs` | U | L | Flux d'éphémérides du réseau (1019, 1020, 1042…). | 165 | 117 | 1 | 0 | gnss-codec |  |
| `src/error.rs` | I | S | Erreurs de l'API converties en réponses JSON {"error": …}. | 127 | 127 | 0 | 0 | axum, serde_json, sqlx | jansson, libevent (evhttp), libpq |
| `src/failover_control.rs` | U | L | Commandes de bascule validées. | 15 | 15 | 0 | 0 | serde_json | jansson |
| `src/fleet.rs` | U | H | Agent réseau interne : contrôle et suivi. | 462 | 358 | 3 | 3 | chrono, serde_json, sqlx | jansson, libpq, time.h |
| `src/frontal.rs` | U | N | Surveillance du certificat du frontal public (443) (CONVERTI : c/rtkc-hub, `src/frontal.c`). | 295 | 224 | 2 | 0 | chrono, rcgen, ring, rustls, serde_json, sqlx, tokio, x509-parser | OpenSSL, OpenSSL X509, jansson, libevent + pthreads, libpq, time.h |
| `src/garde.rs` | I | L | Sécurité par défaut : qui peut administrer sans compte (audit F-01 à F-04). | 385 | 242 | 5 | 0 | axum | libevent (evhttp) |
| `src/ginan.rs` | U | E | Ginan en mode réseau (PPP-SSR régional). | 1011 | 749 | 8 | 12 | chrono, gnss-engine, serde_json, sqlx | jansson, libpq, time.h |
| `src/hybrid.rs` | U | E | Couplage RTK + PPP des bases suivies. | 525 | 407 | 1 | 2 | chrono, gnss-engine, serde_json, sqlx | jansson, libpq, time.h |
| `src/lib.rs` | I | S | Liste des modules de la bibliothèque. | 65 | 65 | 0 | 0 |  |  |
| `src/mapi.rs` | I | N | Client de l'API d'administration du caster d'origine. | 364 | 245 | 6 | 0 | reqwest, serde_json, tokio | jansson, libcurl, libevent + pthreads |
| `src/mfa.rs` | I | L | Double authentification (TOTP, codes de secours, QR code). | 265 | 205 | 3 | 0 | base64, qrcode, rand, ring | OpenSSL, QR-Code-generator (nayuki), getrandom, maison |
| `src/pairing_proof.rs` | I | L | Réexport des preuves d'appairage (paquet pairing-protocol). | 2 | 2 | 0 | 0 | pairing-protocol |  |
| `src/poller.rs` | I | N | Boucles de fond : sessions (5 s), sourcetables (60 s), positions. | 656 | 626 | 1 | 15 | chrono, gnss-codec, ntrip, reqwest, serde_json, sqlx, tokio | jansson, libcurl, libevent + pthreads, libpq, time.h |
| `src/ppk.rs` | U | E | Post-traitement cinématique (PPK). | 1088 | 581 | 8 | 0 | chrono, gnss-codec, gnss-engine, serde_json | jansson, time.h |
| `src/ppp.rs` | U | E | PPP temps réel sur les bases : réglages, solutions. | 868 | 676 | 7 | 9 | chrono, gnss-engine, serde_json, sqlx | jansson, libpq, time.h |
| `src/public_caster_snapshot.rs` | U | H | Projection cohérente d'un caster public. | 203 | 140 | 4 | 3 | serde_json, sqlx | jansson, libpq |
| `src/qc.rs` | U | L | Contrôle qualité d'un flux RTCM par fenêtres. | 473 | 346 | 2 | 0 | gnss-codec |  |
| `src/redundancy.rs` | U | L | Lecture du rapport du contrôleur de redondance. | 265 | 199 | 3 | 0 | libc, serde_json | jansson, libc |
| `src/reports.rs` | U | H | Rapports d'erreur reçus, masquage des secrets. | 564 | 472 | 6 | 1 | ring, serde_json, sqlx, tokio, uuid | OpenSSL, getrandom, jansson, libevent + pthreads, libpq |
| `src/rover_watch.rs` | I | H | Suivi des rovers par le poller (alimente l'évaluation). | 355 | 355 | 0 | 6 | chrono, serde_json, sqlx | jansson, libpq, time.h |
| `src/rovers.rs` | I | L | Évaluation des rovers d'après leurs trames GGA. | 718 | 554 | 11 | 0 | gnss-codec, serde_json | jansson |
| `src/rtk.rs` | U | E | Contrôle des bases par lignes de base RTK depuis leurs voisines. | 696 | 483 | 1 | 15 | chrono, gnss-engine, serde_json, sqlx | jansson, libpq, time.h |
| `src/securite.rs` | I | H | Journal des connexions et alertes de sécurité. | 317 | 256 | 3 | 3 | chrono, sqlx | libpq, time.h |
| `src/service_probe.rs` | U | N | Rover de contrôle : se connecte comme un client et mesure. | 1224 | 614 | 17 | 0 | chrono, gnss-codec, ntrip, tokio | libevent + pthreads, time.h |
| `src/service_probe_api.rs` | U | H | Rovers de contrôle : base de données et routes. | 843 | 548 | 3 | 16 | axum, gnss-codec, serde_json, sqlx, tokio | jansson, libevent (evhttp), libevent + pthreads, libpq |
| `src/sessions.rs` | I | H | Sessions du navigateur (cookie), empreinte SHA-256 en base. | 222 | 200 | 1 | 7 | axum, chrono, ring, serde_json, sqlx | OpenSSL, jansson, libevent (evhttp), libpq, time.h |
| `src/sim_flotte/client.rs` | A | T | Client NTRIP allégé de la flotte. | 520 | 413 | 4 | 0 | base64, gnss-codec, tokio | libevent + pthreads, maison |
| `src/sim_flotte/essais.rs` | A | T | Essais de la flotte contre un faux caster. | 276 | 0 | 5 | 0 | tokio | libevent + pthreads |
| `src/sim_flotte/faux_caster.rs` | A | T | Faux caster NTRIP en mémoire. | 328 | 311 | 1 | 0 | base64, gnss-codec, tokio | libevent + pthreads, maison |
| `src/sim_flotte/garde.rs` | A | T | Garde de sécurité des essais de charge. | 416 | 290 | 5 | 0 | libc | libc |
| `src/sim_flotte/mod.rs` | A | T | Flotte de rovers simulés (essais de charge). | 1274 | 13 | 5 | 0 | chrono, gnss-codec, libc, serde_json, tokio, toml | jansson, libc, libevent + pthreads, time.h, tomlc99 |
| `src/sim_flotte/rapport.rs` | A | T | Rapport de la flotte simulée. | 569 | 523 | 2 | 0 |  |  |
| `src/sim_scenarios.rs` | A | T | Scénarios des rovers simulés. | 1387 | 1103 | 13 | 0 |  |  |
| `src/sky.rs` | U | E | Ciel d'une base : azimut/élévation, qualité par signal. | 859 | 561 | 9 | 0 | gnss-codec, gnss-engine, serde_json | jansson |
| `src/ssr.rs` | U | E | Combinaison de flux SSR : configuration, sources, états. | 637 | 538 | 3 | 10 | chrono, gnss-engine, ntrip, serde_json, sqlx | jansson, libpq, time.h |
| `src/state.rs` | I | S | État partagé du back-office (pool PostgreSQL, configuration). | 19 | 19 | 0 | 0 | sqlx, tokio | libevent + pthreads, libpq |
| `src/streams.rs` | I | L | Où lire le flux d'un mountpoint (caster local ou externe). | 51 | 51 | 0 | 1 | ntrip, rand, sqlx | getrandom, libpq |
| `src/survey.rs` | U | E | Levé absolu d'une base (24 h d'enregistrement, PPP). | 938 | 807 | 4 | 10 | chrono, flate2, gnss-engine, ntrip, reqwest, serde_json, sqlx, tokio | jansson, libcurl, libevent + pthreads, libpq, time.h, zlib |
| `src/sync.rs` | I | S | Verrous sans panique en cascade. | 57 | 35 | 1 | 0 |  |  |
| `src/textfile.rs` | U | L | Lecture des fichiers de produits GNSS. | 41 | 18 | 1 | 0 |  |  |
| `src/tls.rs` | I | N | HTTPS de l'API des stations : autorité de certification, certificats. | 523 | 387 | 4 | 0 | pem, rcgen, ring, serde_json, x509-parser | OpenSSL, OpenSSL PEM, OpenSSL X509, jansson |
| `src/transform.rs` | U | L | Règles du relais transformateur RTCM, trame par trame. | 561 | 343 | 6 | 0 | gnss-codec, gnss-engine, serde_json | jansson |
| `src/updates.rs` | U | L | Manifeste signé Ed25519, découpage d'un plan en lots. | 621 | 420 | 4 | 0 | base64, chrono, rand, ring, serde_json | OpenSSL, getrandom, jansson, maison, time.h |
| `src/vbs.rs` | U | H | Station virtuelle : ce que lit le service VBS, suivi. | 1075 | 923 | 7 | 8 | chrono, gnss-codec, ntrip, serde_json, sqlx, tokio | jansson, libevent + pthreads, libpq, time.h |
| `src/vpn.rs` | I | N | Tunnel WireGuard bases ↔ caster (clés X25519, pairs). | 131 | 109 | 1 | 2 | base64, rand, sqlx, tokio, x25519-dalek | OpenSSL X25519, getrandom, libevent + pthreads, libpq, maison |
| `src/watch.rs` | I | H | Surveillance automatique des bases : diagnostic par règles. | 876 | 792 | 2 | 15 | chrono, serde_json, sqlx | jansson, libpq, time.h |
| `tests/audit_exterieur.rs` | - | - | Essai d'intégration (réutilisé en boîte noire contre le hub C). | 482 | 0 | 9 | 0 | axum, gnss-codec, gnss-engine, reqwest, serde_json, sqlx, tokio | jansson, libcurl, libevent (evhttp), libevent + pthreads, libpq |
| `tests/flotte_empreinte.rs` | - | - | Essai d'intégration (réutilisé en boîte noire contre le hub C). | 87 | 0 | 1 | 0 | tokio | libevent + pthreads |
| `tests/liaison_station.rs` | - | - | Essai d'intégration (réutilisé en boîte noire contre le hub C). | 2950 | 0 | 21 | 17 | axum, axum-server, base64, chrono, gnss-codec, pem, rand, reqwest, ring, rustls, serde_json, sqlx, tokio, uuid | OpenSSL, OpenSSL PEM, getrandom, jansson, libcurl, libevent (evhttp), libevent + pthreads, libpq, maison, time.h |
| `tests/securite_comptes.rs` | - | - | Essai d'intégration (réutilisé en boîte noire contre le hub C). | 719 | 0 | 8 | 13 | axum, reqwest, serde_json, sqlx, tokio, uuid | getrandom, jansson, libcurl, libevent (evhttp), libevent + pthreads, libpq |
| `crates/ntrip` | I | N | Client, source et sourcetable NTRIP v1/v2, TCP ou TLS. | 1209 | 735 | 18 | 0 | base64, rustls, tokio, tokio-rustls, webpki-roots | OpenSSL, libevent + pthreads, magasin CA système, maison |
| `crates/pairing-protocol` | I | L | Preuves d'appairage (contrat 20) : SHA-256, base64. | 251 | 99 | 4 | 0 | axum, ring | OpenSSL, libevent (evhttp) |
| `crates/gnss-codec (partie essentielle)` | I | L | Trames RTCM3 et CRC, 1005/1006/1033, GGA, géodésie, temps GNSS. | 2062 | 1382 | 33 | 0 | rtcm-rs, serde_json | décodeur RTCM (RTKLIB), jansson |
| `crates/gnss-codec (SSR, systèmes de référence)` | U | L | Messages SSR, transformations entre systèmes de référence (relais transformateur). | 3314 | 2255 | 18 | 0 | rtcm-rs, serde_json | décodeur RTCM (RTKLIB), jansson |
| `crates/gnss-engine` | U | E | Moteur GNSS : PPP, RTK, lignes de base, produits IGS, simulation. | 36410 | 23249 | 268 | 0 | gnss-codec, nalgebra, rand, rtcm-rs, serde_json | décodeur RTCM (RTKLIB), getrandom, jansson, matrices (RTKLIB) |

## Remarques

- `src/bin/gnss_net.rs` (cœur réseau hors ligne) est classé accessoire ici parce qu'il est **déjà
  en cours de conversion en C** par un autre chantier (PR #266, #273), avec la version Rust pour
  oracle. Le programme entier est maintenant `mnet-gnss-net` (`c/rtkc-net`, voir son README) :
  0 écart avec le Rust sur les réseaux de `gnss-sim network`, coût et mémoire mis à part.
- `src/api/station.rs` est le plus gros fichier (3 071 lignes, 67 requêtes SQL) : c'est le cœur de
  l'API des stations et le plus long morceau de l'étape 4.
- Le routeur (`src/api/mod.rs`) déclare environ 170 routes ; les 62 migrations SQL
  (`crates/hub/migrations/`, 2 019 lignes) restent **inchangées** et communes aux deux versions.
