# Contrat : API d'administration (`/adm/api/v1/…`) et métriques

État : étape 2 (contrats), 27/11/2026. Ce que le hub lit et envoie (`crates/hub/src/mapi.rs`,
`poller.rs`) et ce que l'ancien caster répond. Méthode et notation des preuves (banc NN, sonde pN) :
voir `sourcetable.md` en tête. Le service sera écrit à l'étape 6 ; le format JSON devra rester
identique, seule l'authentification change (objectif 4).

## 1. Accès et authentification

- Servie sur toute écoute **sans** `no_adm: true`. Sur une écoute `no_adm`, `/adm/…` répond
  `404 Not Found` (journal « administration API refused on this listener », banc 06 p1).
- Rechargement (SIGHUP) : une connexion déjà ouverte suit le `no_adm` de son écoute tel que la
  nouvelle configuration le donne ; écoute retirée de la configuration : plus d'administration sur
  ses connexions encore ouvertes (`404`). Comportement de l'ancien caster non relevé sur ce point.
- Compte : l'entrée de `source.auth` dont la clé est `admin_user` (défaut « admin »), voir
  `auth.md` § 3.3.
- **Identifiants dans l'URL** : `GET /adm/api/v1/net?user=admin&password=…` ; pour `POST`, dans
  le corps `application/x-www-form-urlencoded` (`user=admin&password=…&id=3`). C'est ce que fait
  le hub. **Défaut** (objectif 4) : le mot de passe passe dans l'URL (journaux de mandataires,
  historique) ; l'ancien caster ne le recopie pas dans son journal d'accès (`GET /adm/api/v1/net
  HTTP/1.1`, banc 06), mais tout intermédiaire le peut. Ce caster acceptera un en-tête
  (`Authorization`) et gardera l'ancienne forme en option, le temps de la transition.
- Les paramètres ne sont **pas décodés** : `password=adminpw%2Dbanc` et `password=adminpw+banc`
  sont refusés (401) alors que le mot de passe est `adminpw-banc` (p10). Un mot de passe
  d'administration contenant `&`, `=`, `%`, `+` ou un espace est donc inutilisable avec l'ancien caster.
- `POST` avec les identifiants dans l'URL ou en `Authorization: Basic` : `400 Bad Request` (p10).
- `GET /adm/api/v1/net` avec `Authorization: Basic` **juste** : `404` ; avec un `Basic` faux :
  `401` (p10). Seule l'ancienne interface `/adm/net` accepte `Basic` (banc 06 e5 : 200 et le même
  JSON) ; sans compte elle répond `401` avec `WWW-Authenticate: Basic realm="/adm"` (e4).

| Erreur | Réponse | Preuve |
|---|---|---|
| sans identifiants (GET) | `401 Unauthorized` + `WWW-Authenticate: Basic realm="/adm"` | p10 |
| mauvais mot de passe | `401 Unauthorized` (sans `WWW-Authenticate`) | banc 06 e1 ; p10 |
| chemin inconnu (`/adm/api/v1/inconnu`, `/adm/api/v1/`, `/adm/`, `/api/v1/net`) | `404 Not Found` | banc 06 e2 ; p10 |
| mauvaise méthode (`GET …/reload`, `GET …/drop`, `POST …/net`, `POST …/sourcetables`) | `405 Method Not Allowed` | banc 06 e3 ; p10 |
| `POST /adm/api/v1/sync` sans jeton | `401` | banc 06 e6 |

Toutes les réponses portent `Server`, `Date`, `Ntrip-Version: Ntrip/2.0` ; les réponses JSON
`Content-Type: application/json`, `Content-Length` et `Connection: close`.

### 1.1 Ce caster (lot `api-json`, 04/12/2026)

Les § 1 à § 3 sont servis (`src/admin/api.c` : lecture des paramètres et écriture du JSON ;
`src/ntrip/api.c` : accès, relevé de l'état, `reload`, `drop`). Banc 05 et 06 : identiques
(`make banc ECARTS=1`), avec deux écarts écrits dans `banc/ecarts-voulus.txt` (`sent_bytes` d'un
client : l'en-tête `Server` de ce caster a 4 octets de plus ; `GET /adm/api/v1/metrics`, éteint
par défaut, metrics.md § 1).

Deux clés de caster.yaml (caster-yaml.md) ; **sans elles, l'accès est celui de l'ancien caster** :

| Clé | Défaut | Effet |
|---|---|---|
| `admin_header_auth` | `false` | `true` : `Authorization: Basic` (utilisateur et mot de passe du compte) **ou** `Authorization: Bearer <mot de passe du compte>` admis sur toutes les pages, `GET` et `POST` (corps sans identifiants). Échec : `401` avec `WWW-Authenticate`, journal « administration authentication failed ». |
| `admin_url_credentials` | `true` | `false` : identifiants dans l'adresse ou le corps refusés (`401` sans `WWW-Authenticate`, journal « administration credentials in the URL or body refused »), même justes. |

- Bearer : le jeton **est** le mot de passe du compte d'administration (pas de jeton à part, pas
  de nouvelle clé secrète) ; même contrôle que Basic sans le nom d'utilisateur.
- **Un seul contrôle** pour toutes les pages d'administration (fusion de la PR 64, 05/12/2026) :
  celui de `/adm/net` (`admin_controler`, `src/ntrip/api.c`) sert aussi `metrics` et `virtual`
  (`src/ntrip/admin.c`) et l'API Protobuf (§ 7). `Basic` toujours ; `Bearer` avec
  `admin_header_auth: true` ; une identité lue mais fausse compte pour le bannissement
  (`acces_echec`), une `Authorization` illisible non. Seule la forme du refus reste propre à ces
  pages : `WWW-Authenticate` seulement quand l'en-tête manque (`metrics.md` § 1), pas sur une
  identité fausse (`/adm/net`, lui, garde la forme de l'ancien caster).
- `admin_url_credentials: false` sans `admin_header_auth: true` est refusé au chargement de
  caster.yaml (plus aucun accès à l'API).
- En-tête admis et présent : il décide seul ; un `user=` ou `password=` resté dans l'adresse ou
  le corps est ignoré (pas un refus).
- Paramètre en double (`user=a&user=b`) : **le premier compte** (comme la lecture de l'ancien caster,
  `api_parametre`) ; un élément sans `=` est ignoré.
- Corps d'un `POST` : 4096 octets au plus (`Content-Length`) ; au-delà, `413 Content Too Large`
  sans rien lire ni allouer.
- Jamais de mot de passe au journal ; identifiants copiés puis effacés (`OPENSSL_cleanse`), corps
  d'un `POST` effacé dès le contrôle fait. Seule la comparaison du **contenu** est en temps
  constant (`CRYPTO_memcmp`, nom d'utilisateur compris) : la longueur du nom et celle du mot de
  passe peuvent se deviner au temps de réponse (comparaison refusée tout de suite si les
  longueurs diffèrent ; empreinte calculée sur le mot de passe reçu). Un échec compte pour le
  bannissement (`ban_failures`) ; une adresse bannie ne reçoit plus un octet (connexion retenue
  puis fermée, `docs/extensions/acces.md`), compte juste compris.
- Page au-delà de 64 Mio : `503`, journal « admin page too large » (pas une alerte mémoire).
- Échec par identifiants de l'adresse ou du corps : rien au journal, comme l'ancien caster (banc 06 e1).
- `drop` ferme sans ligne au journal (comme l'ancien caster) ; l'événement de fin porte la raison
  `coupure_admin` (evenements.md) ; les métriques la comptent dans `autre` (metrics.md § 4.2 :
  raison hors de la liste ; laissée à une PR des métriques, pour ne pas toucher les lignes de la
  PR 61). Une connexion
  sortante vers un caster VBS et la connexion de la requête elle-même ne sont pas coupées
  (`{"result": 0}`).
- Après `reload` et `drop`, la connexion reste ouverte comme chez l'ancien caster, mais **bornée** :
  60 s au plus, ce qui arrive ensuite est jeté. Le `reload` de l'API n'écrit pas « Reloading
  configuration » (banc 05 ; SIGHUP l'écrit) ; caster.yaml refusé : `{"result": -1}` (forme de
  l'ancien caster non relevée).

## 2. Points d'entrée utilisés par le hub

### 2.1 `GET /adm/api/v1/net` — connexions

Objet JSON : une entrée par connexion ouverte, **clé = identifiant décimal en texte**. Banc 06
a1 (une source, un rover avec GGA, la requête d'administration elle-même) :

```json
{ "2": { "local": { "ip": "127.0.0.1", "port": 24100 }, "ip": "127.0.0.1", "port": 59896, "id": 2,
         "received_bytes": 269, "sent_bytes": 0, "type": "source", "wildcard": false,
         "mountpoint": "BASE1",
         "tcp_info": { "rtt": 22, "rttvar": 10, "snd_mss": 32768, "rcv_mss": 536,
                       "last_data_recv": 456, "rcv_wnd": 65483 },
         "start": "2026-11-27T20:03:45.612Z" },
  "3": { "local": { "ip": "127.0.0.1", "port": 24100 }, "ip": "127.0.0.1", "port": 59908, "id": 3,
         "received_bytes": 212, "sent_bytes": 438, "type": "client", "wildcard": false,
         "mountpoint": "BASE1", "user_agent": "NTRIP banc", "source_virtual": false,
         "position": { "lat": 48.86000061035156, "lon": 2.3600001335144043 },
         "gga": { "count": 1, "bad_count": 0, "date": "2026-11-27T20:03:46.113Z", "utc": "120000.00",
                  "quality": 1, "nsats": 12, "hdop": 0.8999999761581421, "alt": 100.0 },
         "tcp_info": { … }, "start": "2026-11-27T20:03:46.113Z" },
  "5": { "local": { "ip": "127.0.0.1", "port": 24101 }, …, "type": "adm", "wildcard": false, … } }
```

| Champ | Type | Présent | Sens |
|---|---|---|---|
| `id` | entier | toujours | identifiant de connexion (le même que la clé ; celui de `drop`) |
| `type` | texte | toujours | `source`, `client`, `adm` (observés) |
| `ip`, `port` | texte, entier | toujours | pair (adresse remplacée par PROXY/X-Forwarded-For) |
| `local` | objet `{ip, port}` | toujours | écoute qui a reçu la connexion |
| `received_bytes`, `sent_bytes` | entiers | toujours | |
| `wildcard` | booléen | toujours | source acceptée par l'entrée `*` de source.auth (p3 : `JOKER1` → true) |
| `mountpoint` | texte | source, client | point de montage demandé (`NEAR`, `VBS` pour un virtuel) |
| `user_agent` | texte | si envoyé | |
| `user` | texte | rover avec `Authorization: Basic` lisible (forme lue par le hub ; capturée au banc `06-api-admin`, écart voulu face à la référence enregistrée : `banc/ecarts-voulus.txt`) | nom annoncé, **non vérifié** (patch 0005 ; le hub n'en garde qu'une empreinte et relie par lui l'appareil d'un rover à sa session). Avec le contrôle des rovers (`rover_auth_file`) : le compte accepté. Sans lui : le nom de l'en-tête tel quel, lu dès la requête ; le mot de passe n'est jamais gardé. Absent sans `Authorization`, avec un autre schéma (`Bearer`…) ou un Basic illisible. Avant la PR de ce changement, rendu seulement avec le contrôle des rovers : le hub ne retrouvait pas les sessions (essai « api-json » de `tests/service.py`) |
| `source_virtual` | booléen | client | point de montage virtuel |
| `virtual_mountpoint` | texte | client d'un virtuel, base choisie | base servie (`BASE1`) ou flux VBS (`46.000000/4.840000/147.0?c=3.1`, forme lue par le hub) |
| `distance_km` | réel | idem | distance à la base servie (p15 : 1.3312626953125) |
| `position` | `{lat, lon}` réels | après une GGA valide | réels simple précision convertis (48.86000061035156) |
| `gga` | objet | après une GGA valide | `count`, `bad_count` (entiers), `date` (ISO 8601 UTC, ms), `utc` (texte de la GGA), `quality`, `nsats` (entiers), `hdop`, `alt` (réels), `diff_age` (réel, s'il y en a un — non observé) |
| `vbs` | objet `{active, attached_s, retry_after_s}` | client d'un point de montage VBS | lu par le hub (patch 0003) ; non capturé au banc |
| `tcp_info` | objet | toujours | `rtt`, `rttvar` (µs), `snd_mss`, `rcv_mss`, `last_data_recv` (ms), `rcv_wnd` |
| `start` | texte ISO 8601 UTC, ms, `Z` | toujours | ouverture |

Le hub lit `id`, `type`, `ip`, `port`, `received_bytes`, `sent_bytes`, `mountpoint`,
`user_agent`, `user`, `wildcard`, `start`, `tcp_info.rtt`, `position`, `source_virtual`,
`virtual_mountpoint`, `distance_km`, `gga.*`, `vbs.*` (tous facultatifs sauf `id` et `type`).

### 2.2 `GET /adm/api/v1/rtcm` — statistiques par point de montage

Banc 06 a2 :

```json
{ "BASE1": { "types": "1004,1005,1077", "packets": 6, "bytes": 235, "last_packet": 1795809826,
             "counts": { "1005": 1, "1077": 3, "1004": 2 },
             "pos": { "x": 42015393976, "y": 1724238334, "z": 47796736995,
                      "lat": 48.849998474121094, "lon": 2.3499999046325684, "alt": 100.00001789070666,
                      "date": "2026-11-27T20:03:46.113Z" } } }
```

`types` : types RTCM vus, croissants, séparés par des virgules ; `packets`, `bytes` : entiers ;
`last_packet` : secondes Unix ; `counts` : objet type → nombre (ordre des clés non trié) ;
`pos` : dernière 1005/1006, ECEF en 0,1 mm (entiers), position géographique, date de réception.
Sans source : `{ }` (p10). Le hub accepte aussi `null` et lit `types`, `pos` et, s'ils existent,
`msg_counts`, `last_1005_age_s`, `last_packet_age_s` (non servis par cette référence).

### 2.3 `GET /adm/api/v1/sourcetables`

Tableau, une table par origine (banc 06 a5 ; p11 avec un proxy) :

```json
[ { "host": "LOCAL", "port": 0, "tls": false, "pullable": false, "priority": 90,
    "mountpoints": { "BASE1": { "str": "STR;BASE1;Paris;RTCM 3.3;…;9600;",
                                "lat": 48.849998474121094, "lon": 2.3499999046325684,
                                "virtual": false }, … } },
  { "host": "127.0.0.1", "port": 25790, "tls": false, "pullable": true, "priority": 20,
    "fetch_time": "2026-11-27T20:15:48.133Z", "mountpoints": { … } } ]
```

La table `LOCAL` contient **toutes** les lignes STR du fichier (vivantes ou non, `no-near`
compris), pas seulement celles servies par `GET /` ; `str` est la ligne telle qu'écrite, sans fin
de ligne ; `virtual` vaut `true` pour un champ 12 ≠ 0. L'ordre des clés de `mountpoints` n'est
pas trié dans la table amont (ordre interne). Le hub accepte un tableau ou un objet
`{nom: table}` et lit `host`, `port`, `mountpoints.*.{str, lat, lon, virtual}`.

### 2.4 `POST /adm/api/v1/reload`

Corps `user=…&password=…` (le banc ajoute `&x=`). Réponse `200`, `{"result": 0}\n`
(`Content-Length: 14`) ; relit caster.yaml et les fichiers comme SIGHUP (banc 05). **La connexion
reste ouverte** après la réponse malgré `Connection: close` (banc 05 a1 : `[DÉLAI, toujours
ouverte]`) : défaut de l'ancien caster, sans effet pour le hub (il lit selon `Content-Length`).

### 2.5 `POST /adm/api/v1/drop`

Corps `user=…&password=…&id=N`. Réponse `200`, `{"result": 1}\n` si la connexion `N` a été
coupée (banc 06 d1 : le rover r1 reçoit EOF), `{"result": 0}\n` sinon (id inconnu, non
numérique ou absent, p10). Même défaut : connexion laissée ouverte après la réponse.

## 3. Autres points d'entrée de l'ancien caster (non utilisés par le hub)

| Chemin | Réponse observée |
|---|---|
| `GET /adm/api/v1/metrics` | Prometheus, `text/plain; version=0.0.4; charset=utf-8` (§ 4) |
| `GET /adm/api/v1/livesources` | `{ "LOCAL": { "hostname": "vm", "serial": 1, "start_date": "…", "endpoints": [ ], "livesources": { "BASE1": { "mountpoint": "BASE1", "state": "RUNNING", "type": "DIRECT", "nsubscribers": 1, "npackets": 6 } } } }` (banc 06 a4) |
| `GET /adm/api/v1/nodes` | `{ }` sans nœud (banc 06 a6) |
| `GET /adm/api/v1/mem` | `{"err": "no malloc stats available"}` (p10) |
| `POST /adm/api/v1/sync` | synchronisation entre nœuds, jeton `syncer_auth` ; 401 sans jeton (banc 06 e6) |
| `GET /adm/net` | ancienne interface, `Authorization: Basic`, même JSON que `/net` (banc 06 e5) |

## 4. Métriques Prometheus (`GET /adm/api/v1/metrics`)

Ce que sert l'ancien caster. Ce que sert ce caster (étape 7 : éteinte par défaut, identifiants en
en-tête seulement, plus de séries) : [`metrics.md`](metrics.md).

**Ajouts de ce caster** (toutes les séries de `metrics.md` § 3.3 et § 3.4, écrites après celles
de l'ancien caster, qui gardent leurs noms et leurs étiquettes) ; ceux de `docs/outils-retenus.md`
(connexions, débits, refus, file des événements) :

| Demande d'`outils-retenus.md` | Séries |
|---|---|
| connexions | `caster_connections{type}` (avec `vbs`, `other`), `caster_connections_closed_total{type}`, `caster_connections_accepted_total`, `caster_vbs_upstream_connections`, `caster_virtual_rovers{served_by}` |
| débits | `caster_received_bytes_total{type}`, `caster_sent_bytes_total{type}` (sources, rovers, casters VBS) ; par base : `caster_rtcm_bytes_total{mountpoint}` |
| refus | `caster_access_refusals_total{reason}`, `caster_http_error_responses_total{code}`, `caster_banned_connections_total`, `caster_bans_total`, `caster_alerts_total{reason}` (plafond `max_clients`) |
| file des événements | `caster_events_socket_queued_bytes`, `caster_events_sent_total`, `caster_events_dropped_total`, `caster_events_dropped_by_reason_total{reason}`, `caster_events_socket_connected` |
| (hors liste) historique et GELF | `caster_history_lines_total`, `caster_history_errors_total`, `caster_gelf_sent_total`, `caster_gelf_dropped_total` ([`../extensions/historique-gelf.md`](../extensions/historique-gelf.md)) |

`caster_rtcm_messages_total{mountpoint,type}` (dernière famille ci-dessous) n'est pas servie par
ce caster (`metrics.md` § 3.2, décision laissée au propriétaire).

Mêmes identifiants que l'API. Banc 06 a3 (corps complet) :

```
# HELP caster_uptime_seconds Time since the caster started.
# TYPE caster_uptime_seconds gauge
caster_uptime_seconds 1
# HELP caster_connections Open connections by type.
# TYPE caster_connections gauge
caster_connections{type="source"} 1
caster_connections{type="client"} 1
caster_connections{type="adm"} 1
# HELP caster_clients Clients connected to each mountpoint.
# TYPE caster_clients gauge
caster_clients{mountpoint="BASE1"} 1
# HELP caster_rtcm_packets_total RTCM packets received from each mountpoint since the caster started.
# TYPE caster_rtcm_packets_total counter
caster_rtcm_packets_total{mountpoint="BASE1"} 6
# HELP caster_rtcm_bytes_total RTCM bytes received from each mountpoint since the caster started.
# TYPE caster_rtcm_bytes_total counter
caster_rtcm_bytes_total{mountpoint="BASE1"} 235
# HELP caster_rtcm_last_packet_age_seconds Seconds since the last RTCM packet of each mountpoint.
# TYPE caster_rtcm_last_packet_age_seconds gauge
caster_rtcm_last_packet_age_seconds{mountpoint="BASE1"} 0
# HELP caster_rtcm_messages_total RTCM packets of each message type received from each mountpoint.
# TYPE caster_rtcm_messages_total counter
caster_rtcm_messages_total{mountpoint="BASE1",type="1004"} 2
caster_rtcm_messages_total{mountpoint="BASE1",type="1005"} 1
caster_rtcm_messages_total{mountpoint="BASE1",type="1077"} 3
```

Fins de ligne `\n` seules. Sans identifiants : 401 (p10).

## 5. Inconnu ou non établi

- Forme exacte de `vbs` dans `/net` et de `diff_age` (non capturés au banc ; formes lues par le
  hub).
- Champ `type` d'une connexion sortante (proxy, VBS) dans `/net`.
- Comportement en *pipeline* (deux requêtes d'administration dans le même envoi) : l'ancien caster
  répond `Connection: keep-alive` à la première et n'a pas répondu à la seconde dans le délai
  d'observation (p10).
- `/adm/api/v1/sync` avec jeton, `nodes` avec nœuds : non observés (pas de pair simulé).
- Formes choisies par ce caster sans preuve de l'ancien caster : connexion en attente (requête pas
  encore lue) écrite `client` ; connexion sortante VBS absente de `/net` ; `serial` de
  `/livesources` augmenté à chaque base ajoutée ou retirée ; `livesources` et `rtcm` dans l'ordre
  des noms ; `/` non échappé dans les textes, octet non UTF-8 écrit `\u00XX` ; réel non fini
  écrit `null` ; `sent_bytes` d'une source : 0 (comme au banc), d'un client : en-têtes et
  données envoyés ; `received_bytes` : tout ce qui est reçu, requête comprise ; pour une base servie
  par un relais amont (étape 9), tout ce qui est reçu de l'amont, statut et en-têtes de sa réponse
  compris (avant décodage chunked).

## 6. Ajout de ce caster : état des points de montage virtuels (`GET /adm/api/v1/virtual`)

État : étape 7 (02/12/2026). Besoin du propriétaire du 02/12/2026 : montrer NEAR dans le
back-office du hub (NEAR : base la plus proche choisie par la GGA du rover ; NEAR4 : la même en
MSM4 ; VBS). Absent de l'ancien caster : l'ancien caster ne donne que `virtual_mountpoint` et `distance_km`
par connexion dans `/net` (§ 2.1). Code : `src/ntrip/admin.c` (aiguillage et accès, communs avec
la page des métriques), `src/ntrip/virtuels.c` (relevé), `src/admin/virtuels.c` (JSON) ; essais : `tests/test_virtuels.c`, `tests/virtuels.py`, fuzz
`fuzz_virtuels`. Nom du chemin à confirmer (PR).

### 6.1 Allumage et accès

- **Éteint par défaut** (règle du propriétaire : une fonction nouvelle est éteinte par défaut).
  Clé `virtual_api: true` de `caster.yaml` (booléen, défaut `false`), relue au rechargement
  (SIGHUP) : l'effet est immédiat. Éteint : `GET /adm/api/v1/virtual` reçoit la même réponse
  qu'avant (point de montage inconnu : `404 Not Found` en HTTP et en NTRIP 2, la sourcetable pour
  un client NTRIP 1).
- Allumé : servi sur toute écoute **sans** `no_adm: true` ; sur une écoute `no_adm`, `404`.
- `GET` seulement ; les paramètres de l'adresse sont ignorés.
- **Accès : le compte d'administration** (§ 1 : l'entrée de `source.auth` dont la clé est
  `admin_user`), par l'en-tête **`Authorization: Basic` seulement** (ou `Bearer` avec
  `admin_header_auth: true`, § 1.1), comme la page des métriques (`metrics.md` § 1, PR 38) : le
  mot de passe dans l'adresse n'est pas accepté (objectif 4).
- Même module que la page des métriques (`src/ntrip/admin.c`) : chaque refus (`401`, `404` sur
  une écoute `no_adm`, `503` si la mémoire manque) compte dans
  `caster_http_error_responses_total{code}` (`metrics.md` § 4.3), une réponse servie compte comme
  connexion de type `adm`, et chaque bascule d'un rover dans `caster_near_switches_total`
  (`metrics.md` § 4.5 : même point d'appel que `switches` et `last_reason` ci-dessous).

| Cas | Réponse |
|---|---|
| sans `Authorization` | `401 Unauthorized` + `WWW-Authenticate: Basic realm="/adm"` |
| `Authorization` illisible | `401 Unauthorized` |
| utilisateur ou mot de passe faux, identifiants dans l'adresse, pas de compte d'administration | `401 Unauthorized` ; un mot de passe faux compte pour le bannissement (`ban_failures`) |
| adresse bannie | fermée sans réponse |
| écoute `no_adm` | `404 Not Found` |
| juste | `200 OK`, `Content-Type: application/json`, `Content-Length`, `Cache-Control: no-store`, `Connection: close` |

Même durée de réponse que le compte d'administration existe ou non (`metrics.md` § 1).

### 6.2 Réponse

Un objet, toujours avec toutes ses clés (une valeur absente s'écrit `null`) :

```json
{ "mountpoints": [
    { "name": "NEAR",  "type": "near", "in_sourcetable": true,  "rtcm_filter": null, "rovers": 2,
      "rovers_previous_filter": 0 },
    { "name": "NEAR4", "type": "near", "in_sourcetable": true,
      "rtcm_filter": { "pass": [1005, 1006],
                       "convert": [ { "types": [1077, 1087], "conversion": "msm7_4" } ] },
      "rovers": 1, "rovers_previous_filter": 0 },
    { "name": "VBS",   "type": "vbs",  "in_sourcetable": false, "rtcm_filter": null, "rovers": 1,
      "rovers_previous_filter": 0 } ],
  "mountpoints_total": 3,
  "rovers": [
    { "id": 16, "mountpoint": "NEAR", "served_by": "base", "base": "BASE2", "distance_km": 392.1,
      "choice_time": "2026-12-02T16:40:12.338Z", "switches": 1, "last_reason": "base_ecartee",
      "user": null },
    { "id": 18, "mountpoint": "VBS", "served_by": "base", "base": "BASE2", "distance_km": 26.7,
      "choice_time": "2026-12-02T16:40:12.338Z", "switches": 1, "last_reason": "vbs_repli",
      "user": null },
    { "id": 20, "mountpoint": "NEAR", "served_by": "none", "base": null, "distance_km": null,
      "choice_time": null, "switches": 0, "last_reason": null, "user": null } ],
  "rovers_total": 3,
  "bases": [
    { "mountpoint": "BASE2", "near_candidate": true,  "exclusion": null,  "rovers": 3, "virtual_rovers": 3 },
    { "mountpoint": "SSR1",  "near_candidate": false, "exclusion": "ssr", "rovers": 0, "virtual_rovers": 0 } ],
  "bases_total": 2,
  "truncated": false }
```

(Les espaces et retours à la ligne sont ajoutés ici pour la lecture : la réponse n'en a pas, et
finit par un seul `\n`.)

**`mountpoints`** : les points de montage virtuels, rangés par nom (ordre des octets) — chaque
ligne STR virtuelle de la sourcetable (champ 12 ≠ 0), et chaque `vbs_mountpoint` de
`caster.yaml`, avec ou sans ligne STR (ntrip.md § 6 : servi même sans elle).

| Champ | Type | Sens |
|---|---|---|
| `name` | texte | point de montage |
| `type` | `near` ou `vbs` | `vbs` : nommé par un élément `vbs` de `caster.yaml` (il l'emporte sur la ligne STR) ; sinon `near` |
| `in_sourcetable` | booléen | une ligne STR le publie |
| `rtcm_filter` | objet ou `null` | l'élément `rtcm_filter` de `caster.yaml` dont `apply` le nomme (`caster-yaml.md`) : `pass` (types transmis), `convert` (liste de `{types, conversion}`, `conversion` : `msm7_3` ou `msm7_4`). C'est la configuration lue, celle que suivent les rovers arrivés depuis le dernier rechargement ; un rover déjà connecté garde le filtre de son arrivée (`rtcm-filtre.md`), voir `rovers_previous_filter` |
| `rovers` | entier | rovers connectés sur ce point de montage (tous, même au-delà de la borne de la liste) |
| `rovers_previous_filter` | entier | parmi eux, ceux qui suivent encore le filtre d'une configuration précédente (arrivés avant un rechargement qui a changé, retiré ou ajouté le `rtcm_filter` de ce point) ; mêmes règles, ou aucun filtre de part et d'autre : non comptés. Exception : si la mémoire manque au rechargement des filtres (`Can't reload rtcm_filter: out of memory`), `rtcm_filter` montre le filtre lu mais les rovers, nouveaux compris, gardent les filtres d'avant, et ce compte reste à 0 |

**Après un rechargement** (SIGHUP) qui retire un point de montage virtuel (ligne STR virtuelle
ôtée de la sourcetable, ou `vbs_mountpoint` ôté de `caster.yaml`), un rover encore connecté sur
ce point reste listé dans `rovers` (avec ce `mountpoint`) et compté dans `rovers_total`, mais il
n'est compté dans **aucun** `mountpoints[].rovers` : le point n'est plus listé. La somme des
`mountpoints[].rovers` peut donc être plus petite que `rovers_total`.

**`rovers`** : chaque rover connecté sur un point de montage virtuel (flux en cours), rangés par
identifiant croissant.

| Champ | Type | Sens |
|---|---|---|
| `id` | entier | identifiant de connexion (le même que `/net` et `drop`) |
| `mountpoint` | texte | point de montage demandé (`NEAR`, `NEAR4`, `VBS`…) |
| `served_by` | `base`, `vbs` ou `none` | abonné à une base vivante ; servi par une connexion vers le caster VBS ; aucun des deux (pas encore de GGA valide, aucune base candidate, ou admise pour ce compte avec `near_respect_rights`, base partie ou écartée sans autre candidate). `vbs` s'affiche **dès que la connexion vers le caster VBS est lancée**, avant qu'elle soit établie et avant le premier octet reçu : le rover a déjà quitté sa base et ne reçoit rien tant que le caster VBS n'a rien envoyé ; si cette connexion échoue, il repasse à `base` (`last_reason` : `vbs_repli`) |
| `base` | texte ou `null` | base servie (`served_by: base` seulement ; le flux VBS n'est pas nommé : son chemin porte la position du rover) |
| `distance_km` | réel ou `null` | distance du rover à la base servie, en km **arrondie à 0,1** (`%.1f`), calculée à la demande depuis la position du dernier calcul NEAR et la position de la base dans la sourcetable (même formule que le choix, ntrip.md § 2.3) ; `null` sans base servie ou sans position de base lisible |
| `choice_time` | texte ou `null` | heure du dernier choix (premier abonnement ou dernière bascule), UTC, `AAAA-MM-JJTHH:MM:SS.mmmZ` (horloge du système) ; `null` avant le premier |
| `switches` | entier | bascules : changements de base (ou vers le VBS, ou depuis lui) **après** le premier choix |
| `last_reason` | texte ou `null` | raison de la dernière bascule, liste fermée de `rover.bascule` (`evenements.md` § 4.3) : `base_plus_proche`, `base_ecartee`, `vbs`, `vbs_repli`, `vbs_sortie` (sortie de la fenêtre du VBS ; auparavant `base_ecartee`) ; aussi, sans bascule de plus, la raison d'un arrêt sans autre base (`served_by: none`, `base_ecartee`, `ntrip.md` § 2.3) ; `null` sinon |
| `user` | texte ou `null` | compte accepté par le contrôle des rovers (`rover_auth_file`, `docs/extensions/acces.md`), le même nom que `user` de `/net` (§ 2.1) ; `null` sans contrôle des rovers |

**Jamais** la position du rover, sa GGA, son adresse IP ni son port, ni le chemin de sa
connexion VBS (qui porte sa position) : la position d'un rover n'est écrite qu'au journal
général, ligne `dist_table` et quatre lignes VBS (`journaux.md` § 4 ter). Un rover servi sans
contrôle des rovers n'a pas de compte : sa
ligne ne dit rien de qui il est, sauf son identifiant de connexion.

**`bases`** : chaque base vivante (source connectée, flux VBS exclus), rangées par nom.

| Champ | Type | Sens |
|---|---|---|
| `mountpoint` | texte | point de montage de la base |
| `near_candidate` | booléen | candidate au choix NEAR maintenant (ntrip.md § 2.3) |
| `exclusion` | texte ou `null` | pourquoi elle ne l'est pas, dans l'ordre où le choix les regarde : `emergency_stop` (arrêt d'urgence posé par l'API Protobuf, [`admin-protobuf.md`](admin-protobuf.md) § 4.2 ; n'apparaît que si `protobuf_api` est allumée et un arrêt posé), `ppp_rtk` (point de montage écrit dans `ppp_rtk_mountpoints`, extension, [`ntrip.md`](ntrip.md) § 2.3 ; quelle que soit la ligne STR), `not_in_sourcetable` (source acceptée par l'entrée `*` de `source.auth`, sans ligne STR), `virtual_line` (sa ligne STR est virtuelle), `no_near` (champ 19), `ssr` (« SSR » dans le format, champ 4), `no_position` (position de la ligne STR illisible ou hors bornes) ; `null` si candidate |
| `rovers` | entier | abonnés (tous, rovers des bases nommées compris) |
| `virtual_rovers` | entier | dont rovers d'un point de montage virtuel |

**Totaux et bornes** : `mountpoints_total`, `rovers_total` et `bases_total` comptent tout ce qui
existe ; les listes en donnent au plus **1 000** points de montage, **10 000** rovers et **10 000**
bases, et le corps au plus **8 Mio** (une entrée qui ne tient plus est omise, avec toutes les
suivantes). `truncated` vaut `true` dès qu'une entrée est omise.

**Échappement** : les noms viennent de la configuration ou du réseau (point de montage d'une
source acceptée par le joker, compte). Dans une chaîne, tout octet hors de 0x20-0x7E, `"` et `\`
s'écrivent `\u00XX` (deux chiffres hexadécimaux minuscules), comme les événements
(`evenements.md` § 3) : la réponse est de l'ASCII, toujours un JSON valide, et deux noms
différents ne donnent jamais la même chaîne. Un nom UTF-8 se relit octet par octet (le hub
décode `\u00XX` en octet 0xXX, puis l'UTF-8).

### 6.3 Coût

Rien n'est ajouté par octet, par paquet ni par GGA : la réponse est calculée à la demande, en un
passage sur les connexions et un sur les bases (et leurs abonnés). Seul l'abonnement d'un rover
virtuel à une base (premier choix ou bascule) note en plus l'heure, un compteur et la raison
(`virtuels_noter_choix`, qui compte aussi la bascule pour les métriques). Mesures pour 10 000
rovers virtuels et 1 000 bases (binaire d'essai `-O1`, machine de développement x86, essais
« coût » de `tests/test_virtuels.c`, 02/12/2026) : **écriture seule** du JSON, environ **7,5 ms**
(corps de 2,0 Mo) ; **page entière** (relevé dans l'état du service, distance de chaque rover
comprise, puis écriture : ce que paie la boucle à chaque requête), environ **9,6 ms** (meilleur
de 5 ; corps de 1,9 Mo). Non mesuré sur Raspberry Pi.

**Mémoire d'une réponse** : environ **la taille du corps**, 8 Mio au plus (mesure : corps de
8,3 Mo, essai « taille » de `tests/test_virtuels.c` repris seul, pic de mémoire résidente
+8,3 Mio ; 03/12/2026). Le tampon, doublé en écrivant, est ramené à la taille du corps, puis
confié à la sortie de la connexion **sans copie** (`evbuffer_add_reference`) et libéré quand
le dernier octet est parti ou la connexion fermée. Avant (relecture du 03/12/2026) : tampon
gardé à sa capacité (16 Mio pour ce corps), puis copié dans la sortie (16 Mio demandés par
libevent) : 32 Mio alloués, pic résident +16,2 Mio. Même envoi pour la page des métriques.

**Envoi d'une grosse réponse** : le corps entier (8 Mio au plus) est confié d'un coup à la sortie
de la connexion, puis la connexion se termine (`connexion_terminer`) : la réponse doit être
**partie en entier** en `ntripsrv_default_write_timeout` secondes (60 par défaut, ou si la clé
vaut 0) — délai **total**, compté depuis la fin de l'écriture de la page, pas un délai par octet
(un client qui lit au goutte-à-goutte ne la garde pas plus longtemps). Au-delà, la connexion est
fermée et le client reçoit un corps plus court que son `Content-Length`. Pour 2 Mo en 60 s, il
faut lire à 35 ko/s au moins ; pour 8 Mio, 140 Kio/s.

### 6.4 Décisions laissées au propriétaire

- Nom du chemin (`/adm/api/v1/virtual`) et de la clé (`virtual_api`).
- `user` : le compte du contrôle des rovers est donné, comme `user` dans `/net` ; à retirer si
  le back-office ne doit pas le recevoir ici.
- Identifiants en en-tête seulement (comme la page des métriques) : le hub doit envoyer
  `Authorization: Basic` pour ce chemin.

## 7. API d'administration en Protobuf (`POST /adm/api/pb/v1`)

Contrat complet : [`admin-protobuf.md`](admin-protobuf.md) (lot `api-protobuf`, PR 64). Ce
paragraphe dit ce qu'elle partage avec l'API JSON ci-dessus.

- **Éteinte par défaut** (`protobuf_api: true` et `protobuf_api_state_file`, lues au démarrage
  seulement). Éteinte, `POST /adm/api/pb/v1` suit l'ancien chemin (une source NTRIP 2 refusée) :
  rien ne change pour l'API JSON, d'un octet.
- **Accès** : le contrôle de l'API JSON (§ 1.1, `admin_controler`), par l'en-tête seulement :
  `Basic`, ou `Bearer` avec `admin_header_auth: true` ; jamais d'identifiants dans l'adresse
  (une adresse avec `?` : `400`). Identité fausse : `401`, comptée pour le bannissement ; sans
  en-tête : `401` avec `WWW-Authenticate: Basic realm="/adm"`. Aucun autre chemin
  d'authentification.
- **Écoutes** : comme l'API JSON, `404` sur une écoute `no_adm` (même ligne « administration API
  refused on this listener »). En plus, le client doit être **sur la machine même et direct**
  (`127.0.0.0/8` ou `::1`, sans PROXY ni en-tête de relais) : `403` sinon, sur une écoute en
  clair comme en TLS (ouvrir l'API aux autres machines par TLS : décision du propriétaire
  attendue, `admin-protobuf.md` § 9).
- **Rechargement** : `appliquer_revision` recharge comme SIGHUP et `POST …/reload` (§ 2.4), à
  contrôle optimiste (révision et identifiant de démarrage attendus). Le journal des révisions
  de l'API Protobuf note les trois origines : `SIGNAL`, `API` (Protobuf), `API_JSON`
  (`POST /adm/api/v1/reload`).
- **Relais amont** : une base servie par un relais (`relay`) est une `source` dans `/net`
  (§ 2.1) ; quarantaine et arrêt d'urgence s'y appliquent comme à une source (le relais ne se
  reconnecte pas à l'amont pendant une quarantaine).
- **Métriques** : une requête Protobuf compte comme connexion `adm`, ses refus dans
  `caster_http_error_responses_total{code}` (`405`, `411`, `415` dans `other`) ; les coupures
  ont leurs étiquettes `quarantaine` et `arret_urgence` (`metrics.md` § 4.2, § 4.3).
- `drop` (§ 2.5) et quarantaine sont deux choses : `drop` coupe une connexion (raison
  `coupure_admin`), la source peut revenir aussitôt ; la quarantaine refuse le point de montage
  jusqu'à sa levée, et tient au redémarrage (fichier d'état).
