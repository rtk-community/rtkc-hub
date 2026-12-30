# Bibliothèques clientes des rovers

Deux bibliothèques d'un seul fichier, sans dépendance, pour développer soi-même des applications
qui parlent au Hub de RTK Community : cartes de bases, base conseillée, suivi des événements, RINEX pour
le post-traitement (PPK), flux de corrections RTCM 3 (NTRIP et WebSocket).

| Langage | Fichier | Prérequis | Essais |
| --- | --- | --- | --- |
| Python | [`python/rtkc_rover.py`](python/rtkc_rover.py) | Python 3.9+, bibliothèque standard seulement | `cd clients/python && python3 -m unittest -v` |
| JavaScript | [`js/rtkc-rover.mjs`](js/rtkc-rover.mjs) | navigateur ou Node 18+ (`fetch` natif ; WebSocket natif : navigateur, Node 22+) | `cd clients/js && node test.mjs` |

Contrat de référence : [`docs/contrat-api-rover/openapi-rover-v1.yaml`](../docs/contrat-api-rover/openapi-rover-v1.yaml)
(documents R01 à R12 dans [`docs/contrat-api-rover/`](../docs/contrat-api-rover/README.md)). Les
bibliothèques n'exposent que des routes et des champs que le hub sert réellement.

## Installation

On peut copier le fichier dans un projet. On peut aussi installer le Python en local
(`pip install clients/python`) ou déclarer le JavaScript (`clients/js/package.json`,
`"private": true`). Ni l'un ni l'autre n'est publié (pas de PyPI, pas de npm).

```sh
cp clients/python/rtkc_rover.py mon_projet/     # Python
cp clients/js/rtkc-rover.mjs    mon_projet/     # JavaScript
```

L'adresse du hub est celle de l'exploitation (`https://hub.example.org` ci-dessous est fictive) ;
`/api/v1` est ajouté seul. Le HTTP en clair est refusé hors boucle locale (R12). Les jetons ne
voyagent que dans `Authorization`, jamais dans l'URL.

## Correspondance des méthodes

| Route | Python (`RoverClient`) | JavaScript (`RoverClient`) | Niveau |
| --- | --- | --- | --- |
| `GET /meta` | `meta()` | `meta()` | anonyme |
| `GET /rover/bases` | `bases(bbox, after)`, `bases_all()` | `bases({bbox, after})`, `basesAll()` | anonyme |
| `GET /rover/bases/{mp}` | `base(mp)` | `base(mp)` | anonyme |
| `GET`/`POST /rover/advice` | `advice(lat, lon)`, `advice_post()`, `advice_zone(zone)` | `advice()`, `advicePost()`, `adviceZone(zone)` | anonyme |
| `POST /rover/ws-ticket` | `ws_ticket()` | `wsTicket()` | anonyme ou appareil |
| `GET /rover/ntrip/{mount}` (WebSocket) | (utiliser NTRIP) | `wsNtrip(mount, {...})` | ticket |
| `GET /rover/session` | `session()` | `session()` | appareil |
| `GET /rover/events` | `events()`, `events_iter()` | `events()`, `eventsIter()` | appareil |
| `GET`/`POST /rover/devices` | `devices()`, `device_create(name)` | `devices()`, `deviceCreate(name)` | application ou compte |
| `DELETE /rover/devices/{id}` | `device_revoke(id)` | `deviceRevoke(id)` | application ou compte |
| `POST /rover/devices/{id}/erase` | `device_erase(id)` | `deviceErase(id)` | appareil, application ou compte |
| `POST /rover/rinex` | `rinex_create(...)` | `rinexCreate({...})` | appareil |
| `GET /rover/rinex/{job}` | `rinex_status(job)`, `rinex_wait(job)` | `rinexStatus(job)` | appareil |
| `GET /rover/rinex/{job}/files` | `rinex_files(job)` | `rinexFiles(job)` | appareil |
| `GET /rover/rinex/{job}/files/{name}` | `rinex_download(job, name, dest)` | `rinexDownload(job, name)` | appareil |

Aussi, côté Python : `ntrip_stream(...)`, `ntrip_reconnecting(...)`, `gga_sentence()`, `msg_type()`,
`crc24q()` ; côté JavaScript : `RtcmFramer`, `ggaSentence()`, `msgType()`, `crc24q()`.
Toute erreur du hub (`{error, code, retryable, retry_after_s, request_id}`) devient une
`RtkcError` (`status`, `code`, `retryable`, `retry_after_s` / `retryAfterS`, `request_id` /
`requestId`) ; une coupure réseau donne `status 0`, `code "network"`, `retryable` vrai.

## Exemples

### Base conseillée (Python)

```python
from rtkc_rover import RoverClient

hub = RoverClient("https://hub.example.org")
c = hub.advice(45.12, 3.45)                      # un point
if c["recommended"]:
    print(c["recommended"]["mountpoint"], c["recommended"]["baseline_km"], "km", c["warnings"])
z = hub.advice_zone([(3.0, 45.0), (3.2, 45.0), (3.2, 45.1), (3.0, 45.1)])   # une parcelle
print(z["zone"]["max_baseline_km"], "zone_split" in z["warnings"])
```

Le conseil est indicatif : le hub ne réserve rien. La position envoyée n'est ni conservée ni journalisée.

### Suivi des événements (Python)

```python
hub = RoverClient("https://hub.example.org", token="rv1.<id12>.<secret32>")
dernier = charger_curseur()                       # à vous : mémoriser le dernier seq traité
for ev in hub.events_iter(after=dernier):
    print(ev["seq"], ev["type"], ev["severity"], ev["mountpoint"])
    enregistrer_curseur(ev["seq"])
```

`events_iter` rejoue la lecture longue sans fin, attend `retry_after_s` sur `429`, applique le recul
de R11 sur les erreurs `retryable` sans délai, reprend seul sur `410 events_expired` et remonte
`409 cursor_ahead` (vérifiez `hub_instance_id` avant de repartir de `last_seq`).
En JavaScript : `for await (const ev of hub.eventsIter({ after, signal })) { … }`.

### RINEX pour le post-traitement PPK (Python)

```python
hub = RoverClient("https://hub.example.org", token="rv1.<id12>.<secret32>")
job = hub.rinex_create("CT01", "2026-11-02T07:30:00Z", "2026-11-02T08:30:00Z",
                       interval_s=1, systems=["GPS", "GAL", "GLO", "BDS"])
etat = hub.rinex_wait(job["job_id"])              # suit poll_after_s
if etat["state"] in ("done", "partial"):
    recu = hub.rinex_files(job["job_id"])["receipt"]
    print(recu["coverage_pct"], recu["reference"])    # coordonnée de référence de la base
    hub.rinex_download(job["job_id"], "obs.rnx", dest="obs.rnx")
    hub.rinex_download(job["job_id"], "nav.rnx", dest="nav.rnx")
```

Période de 24 h et 14 400 époques au plus (4 h à 1 s, 24 h à 6 s ; sinon `422 rinex_too_large`) ; 20 demandes par 24 h et par appareil ; une clé `Idempotency-Key` est
générée pour vous (passez `idempotency_key=` pour rejouer une demande sans consommer de quota).
Contrôlez les fichiers avec `receipt.sha256`. La fonction n'existe que si `rinex` figure dans
`meta()["rover"]["features"]`.

### Lecture d'un flux NTRIP (Python)

```python
from rtkc_rover import ntrip_reconnecting, gga_sentence, msg_type

position = {"lat": 45.12, "lon": 3.45, "h": 420.0}          # mise à jour par votre récepteur
gga = lambda: gga_sentence(position["lat"], position["lon"], position["h"])
for trame in ntrip_reconnecting("hub.example.org", 2101, "NEAR",
                                user="rv-…", password="…", gga=gga, gga_every_s=10):
    envoyer_au_recepteur(trame)                               # trame RTCM 3 entière, CRC vérifié
    print(msg_type(trame))
```

`ntrip_stream` fait une seule connexion (NTRIP v2, `chunked` géré, trames corrompues ignorées) ;
`ntrip_reconnecting` ajoute la reconnexion de R11. `NEAR` et `VBS` exigent une GGA.
Pour du TLS : `tls=True` (certificat vérifié ; le port TLS n'est pas encore publié par le hub).

### WebSocket dans le navigateur (JavaScript)

```html
<script type="module">
  import { RoverClient, ggaSentence, msgType } from "./rtkc-rover.mjs";

  const hub = new RoverClient("https://hub.example.org");   // anonyme, ou { token: "rv1…" }
  const ws = await hub.wsNtrip("NEAR", {
    onFrame: (trame) => envoyerAuRecepteur(trame),            // Uint8Array, une trame RTCM 3
    onClose: ({ code, error }) => console.log("fermé", code, error), // ex. 1008 gga_required
  });
  const position = () => ggaSentence(lat, lon, hauteur);
  ws.sendGga(position());                                     // dans les 10 s pour NEAR et VBS
  setInterval(() => ws.sendGga(position()), 10000);
</script>
```

`wsNtrip` demande un ticket (`POST /rover/ws-ticket`, usage unique, 30 s) puis ouvre
`/rover/ntrip/{mount}?ticket=…` avec le sous-protocole `ntrip.v2.rtkc`. Le hub envoie des
messages binaires (une trame par message) et n'accepte en retour que des phrases GGA en texte.
Avec un jeton d'appareil dans le client, la session est rattachée à l'appareil (visible par
`session()` et `events()`). Sous Node 18 à 21, passez `{ WebSocket }` du paquet `ws`.
La reconnexion est à votre charge : voir ci-dessous.

## Bon usage

**Cadences et quotas (R11).** 60 requêtes par minute et par adresse pour toutes les routes
`/rover/…` (partagées entre rovers derrière une même adresse mobile), 30 par minute et par appareil.
Lecture conseillée : `bases` toutes les 60 s, `advice` à la demande (1 par minute en continu),
`session` toutes les 10 s, `events` en lecture longue, RINEX selon `poll_after_s`. Sur `429`,
respectez `retry_after_s` : il prime sur toute gigue.

**GGA.** Une à la connexion puis toutes les 10 s ; jamais plus d'une par seconde
(sinon signalement `gga_trop_frequente`).

**Reconnexion avec recul.** Coupure, fin de flux ou 30 s sans donnée : attendre
`max(2 s, min(60 s, 2 s × 2^n) × gigue [0,5 ; 1,0])`, remettre à zéro après 60 s de session
stable. NTRIP `401` : ne pas insister (10 min) ; `404` ou table des sources : point de montage
inconnu (5 min, proposer `NEAR`). Erreurs `retryable: true` sans délai : 2 s doublé jusqu'à 300 s ;
`retryable: false` : ne jamais répéter la même requête. `ntrip_reconnecting`, `events_iter` et
`eventsIter` appliquent ces règles ; `backoff_delay` / `backoffDelay` les expose pour le reste.

**Vie privée (R10).** Une position de rover est une donnée personnelle. Ne journalisez jamais
une GGA, une latitude ou une longitude (ni dans vos journaux, ni dans vos rapports d'erreur), ni
un jeton ou un mot de passe NTRIP ; ces bibliothèques n'écrivent rien dans les journaux. Les
réponses du hub ne contiennent jamais la position d'un rover. Offrez un bouton d'effacement
(`device_erase` / `deviceErase`, effet immédiat). Stockez `token` et `ntrip.password` (rendus une
seule fois par `device_create`) dans un coffre, pas dans le code ni dans l'URL.

**Ignorez les champs inconnus** : une version mineure du contrat n'ajoute que des champs ou des routes.

## Essais

```sh
cd clients/python && python3 -m unittest -v     # faux hub HTTP et faux caster NTRIP locaux
cd clients/js && node --check rtkc-rover.mjs && node test.mjs
```

Les essais n'utilisent aucun réseau externe ni aucun secret réel (jetons fictifs `rv1.abcdefghijkl.FAUX`).
