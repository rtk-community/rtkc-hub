# Pack API rover — notice d'intégration (v1, 7 novembre 2026)

Pour qui : toute application qui veut des corrections centimétriques du réseau RTK Community et un
peu plus — application de terrain, PWA, drone, tracteur, robot, logiciel de post-traitement.

Ce pack contient :

| Fichier | Rôle |
| --- | --- |
| `LISEZMOI.md` | cette notice : quoi appeler, dans quel ordre, et comment se comporter |
| `openapi-rover-v1.yaml` | la description machine de toutes les routes (OpenAPI 3.1), relue contre le code du hub (dans le dépôt : `docs/contrat-api-rover/`) |
| `exemples/rtkc_rover.py` | client prêt à copier, sans dépendance (Python 3.9+) : API, NTRIP 2 avec GGA, reprises |
| `exemples/exemples.sh` | les mêmes appels en `curl`, pour essayer à la main |

Le contrat complet (douze documents R1 à R12, qui font foi) est dans `docs/contrat-api-rover/` du
dépôt. Cette notice en donne l'essentiel dans l'ordre où une application en a besoin.

---

## 1. Deux canaux, trois niveaux d'accès

Un rover parle au réseau par **deux canaux** :

1. **NTRIP** (port 2101, ou 443 en TLS) : les corrections RTCM 3. C'est ce qu'utilisent déjà SW Maps,
   QField, Lefebure, les drones et les tracteurs. Rien de nouveau à apprendre.
2. **API HTTPS** `https://<hub>/api/v1/rover/…` : **facultative**. Elle sert à choisir la base, à
   comprendre une perte de fixe, à être prévenu d'un problème et à récupérer les données de
   post-traitement.

| Niveau | Comment | Ce qu'il ouvre |
| --- | --- | --- |
| **Anonyme** | rien | bases publiques, base conseillée, ticket WebSocket |
| **Appareil** | `Authorization: Bearer rv1.<id12>.<secret32>` | ma session, mes événements, RINEX et PPK, effacement de mes données |
| **Application de flotte** | `Authorization: Bearer ra1.<id12>.<secret32>` | créer, lister, révoquer **ses** appareils (jamais leurs sessions) |

Le jeton d'appareil et ses identifiants NTRIP propres (`rv-…`) sont rendus **une seule fois**, à la
création. Une application de flotte les reçoit pour chaque appareil. Le propriétaire d'un compte du
hub les obtient dans l'interface. Le hub n'en garde que l'empreinte : un appareil perdu se révoque
seul, sans toucher aux autres.

**Règle d'or** : un jeton ne voyage que dans l'en-tête `Authorization`. Jamais dans une URL (`401
token_in_url`), ni dans un journal, ni dans une capture d'écran.

---

## 2. Démarrage en cinq minutes

```bash
HUB=https://hub.example.org

# 1. Ce que ce hub sait faire (masquer dans l'application ce qui n'est pas dans rover.features).
curl -s "$HUB/api/v1/meta" | jq .rover

# 2. Base conseillée pour ma position (la position n'est ni gardée ni journalisée).
curl -s "$HUB/api/v1/rover/advice?lat=45.12&lon=3.45" | jq '.recommended, .warnings'

# 3. Corrections : NTRIP sur le point de montage conseillé (souvent NEAR), avec une GGA.
python3 exemples/rtkc_rover.py --hub "$HUB" ntrip NEAR 45.12 3.45 --secondes 20
```

La réponse du point 2 ressemble à :

```json
{
  "recommended": { "mountpoint": "NEAR", "resolves_to": "CT01", "baseline_km": 4.2, "kind": "near" },
  "alternatives": [ { "mountpoint": "CT01", "baseline_km": 4.2, "health": "good", "usable": true } ],
  "reasons": ["nearest_healthy"],
  "warnings": [],
  "stale_after_s": 120
}
```

- `recommended` à `null` : aucune base utilisable ; voir `warnings` (`out_of_coverage`).
- `long_baseline` : plus de 20 km ; le fixe RTK sera plus long à venir et moins sûr.
- `vbs_available` dans `reasons` : une station virtuelle (`VBS`) est servie ici.

---

## 3. Les corrections

### NTRIP (le cas général)

- **NTRIP 2** de préférence (`Ntrip-Version: Ntrip/2.0`), réponse en transfert par morceaux.
- `User-Agent: NTRIP <VotreApplication>/<version>` : le hub classe les sessions et répond mieux aux
  questions d'assistance.
- **GGA obligatoire pour `NEAR` et `VBS`** : la première dans l'en-tête (`Ntrip-GGA:`) ou dans les
  10 s, puis toutes les **10 s** (inutile d'en envoyer plus d'une par seconde). Le caster s'en sert pour choisir
  la base la plus proche et en changer quand vous roulez. Une position approchée suffit.
- Pour une base nommée (`CT01`), la GGA reste conseillée : elle donne au hub l'âge de vos
  corrections et vos pertes de fixe, d'où des diagnostics utiles (§ 4).
- Identifiants : ceux de l'appareil (`rv-…`) si vous en avez, sinon ceux publiés par le réseau.

Reconnexion NTRIP (R11) : se reconnecter après 30 s sans données, même si la connexion semble encore
ouverte (une fermeture faite pendant une coupure de réseau n'arrive pas au rover). Attendre 2 s, puis doubler jusqu'à 5 min, avec une gigue (±50 %). Ne
jamais se reconnecter en boucle serrée : un caster coupe les clients trop pressants.

### WebSocket (navigateur, PWA)

Un navigateur ne sait pas ouvrir un socket TCP NTRIP. Le hub sert une passerelle :

1. `POST /api/v1/rover/ws-ticket`, avec le jeton d'appareil (facultatif) : ticket de 30 s, à usage
   unique ;
2. `wss://<hub>/api/v1/rover/ntrip/<point>?ticket=<ticket>`, sous-protocole `ntrip.v2.rtkc` ;
3. le hub envoie une **trame RTCM entière par message binaire** ; le rover envoie ses **GGA en
   messages texte** (somme de contrôle obligatoire).

Codes de fermeture : `1008` (GGA absente ou message invalide), `1011` (caster indisponible ou muet
30 s), `4404` (point de montage inconnu), `4401` (jeton révoqué).

Lisez la liaison sans arrêt : un client qui ne lit plus est déconnecté sans trame de fermeture
(256 Kio en attente, ou 30 s sans que rien ne parte vers lui). Un client qui lit beaucoup plus
lentement que le flux n'arrive (quelques ko/s) peut l'être aussi : prévoyez la reconnexion.

---

## 4. Ce que le hub sait de ma session (appareil)

```bash
curl -s -H "Authorization: Bearer $RTKC_TOKEN" "$HUB/api/v1/rover/session" | jq .
```

Pour chaque session ouverte de l'appareil, le hub indique :
- la base **réellement servie** (sous `NEAR`, celle que le caster a choisie) et sa santé ;
- la ligne de base et l'âge des corrections ;
- dans `corrections.verdict`, où se perd le retard : `ok`, `base` (déjà en retard à la base) ou
  `transport` (retard entre le caster et vous, souvent le réseau mobile).

Il ne rend **jamais** votre position. Lecture toutes les 10 s au plus.

### Événements (lecture longue)

```bash
curl -s -H "Authorization: Bearer $RTKC_TOKEN" "$HUB/api/v1/rover/events?after=0&wait_s=30"
```

La requête attend jusqu'à 30 s (60 au plus) qu'un événement arrive, puis on la relance aussitôt
avec `after` = dernier `seq` lu.

Événements :
- `base_degraded`, `base_restored`, `base_quarantined` ;
- `base_switched` : `NEAR` a changé de base ;
- `reference_changed` : la coordonnée de la base a changé. **Les points relevés avant et après ne
  sont plus dans la même référence.**
- `out_of_coverage` ;
- `operator_message`.

Un événement est un constat, jamais un ordre : c'est l'application qui décide de changer de base.

Reprise après une coupure :
- `410 events_expired` : repartir de `oldest_available_seq - 1` ;
- `409 cursor_ahead` : le hub a été réinitialisé (voir `hub_instance_id`) ; repartir de `last_seq`.

Le client Python gère les deux.

---

## 5. Post-traitement (PPK)

**RINEX de la base sur une période** (24 h et 14 400 époques au plus, soit 4 h à 1 s ou 24 h à 6 s,
dans la durée de conservation de l'archive du hub, 20 demandes par jour et par appareil) :

```bash
curl -s -X POST "$HUB/api/v1/rover/rinex" \
  -H "Authorization: Bearer $RTKC_TOKEN" -H "Idempotency-Key: $(uuidgen)" \
  -H 'content-type: application/json' \
  -d '{"mountpoint":"CT01","from_utc":"2026-11-02T07:30:00Z","to_utc":"2026-11-02T08:30:00Z","interval_s":1,"systems":["GPS","GAL","GLO","BDS"],"format":"rinex3"}'
```

Sans `interval_s`, le pas est de 1 s jusqu'à 4 h et de 30 s au-delà. Pour 24 h à 1 s, faire six demandes
de 4 h.

Le hub répond `202` avec un travail (`job_id`, `state`, `poll_after_s`). Suivre
`GET /rover/rinex/{job}` toutes les `poll_after_s` secondes jusqu'à `done` (ou `partial`), puis
`GET /rover/rinex/{job}/files`.

Le **reçu** contient :
- la coordonnée de référence de la base (ARP, ECEF), indispensable au calcul ;
- son antenne ;
- la couverture et les lacunes ;
- les empreintes SHA-256 de `obs.rnx` et `nav.rnx`.

Les fichiers se téléchargent avec le même jeton et restent disponibles 24 h.

**Calcul par le hub** : `POST /rover/ppk?mountpoint=CT01` avec le journal RTCM 3 brut du rover en
corps (32 Mio et 6 h au plus) et une `Idempotency-Key`. Le hub rend un travail, puis
`GET /rover/ppk/{job}/positions.csv` : positions époque par époque, ambiguïtés fixées ou non. Le
journal décrit votre trajectoire : il est gardé 24 h avec le résultat, jamais en base de données.

Un journal RTCM 3 ne porte pas sa date. **Donnez-la si vous la connaissez** : `&near=2026-12-24` (ou des
secondes Unix). Sinon le hub la lit dans les éphémérides du journal, ou suppose la dernière semaine
écoulée et le dit (`summary.date`, `source` = `supposée`).

**Idempotence** : une même clé avec le même corps rejoue le même travail
(`Idempotent-Replayed: true`). La même clé avec un autre corps est refusée
(`422 idempotency_conflict`). Une nouvelle demande prend une nouvelle clé.

---

## 6. Erreurs, quotas, reprises

Toute erreur est du JSON :

```json
{ "error": "trop de requêtes", "code": "quota_exceeded", "retryable": true, "retry_after_s": 12, "request_id": "…" }
```

| Situation | Que faire |
| --- | --- |
| `retry_after_s` présent | attendre exactement cette durée (elle prime sur tout calcul de recul) |
| `retryable: true` sans délai (500, 502, 503, réseau) | 2 s, puis doubler jusqu'à 300 s, avec gigue |
| `retryable: false` (400, 401, 403, 404, 422) | ne pas répéter la même requête ; corriger |
| `401 token_in_url` | le jeton était dans l'URL : le mettre dans `Authorization` |
| `403 wrong_audience` | jeton d'une autre famille (station, application) sur une route d'appareil |
| `403 rinex_not_allowed` | base arrêtée ou fermée aux rovers |
| `422 rinex_too_large` | plus de 14 400 époques : réduire la période ou augmenter le pas, comme le dit le message |

**Quotas** (R11) :
- 60 requêtes par minute et par adresse IP. Plusieurs téléphones derrière la même adresse mobile
  (CGNAT) partagent ce quota.
- En plus, 30 requêtes par minute et par appareil.

**Cadences conseillées** :

| Route | Cadence |
| --- | --- |
| bases | toutes les 60 s |
| conseil | à la demande, 1 par minute en continu |
| session | toutes les 10 s |
| événements | lecture longue continue |

**Champs inconnus** : les ignorer. Une version mineure n'ajoute que des champs ou des routes.

Chaque réponse porte `api_version`, `hub_instance_id`, `observed_at_utc` et `stale_after_s` (durée
de validité) : n'affichez pas comme « actuelle » une réponse plus vieille que cela.

---

## 7. Ce que le hub garde de vous (R10)

- **Positions** :
  - arrondies (100 m, puis 10 m) et seulement là où passent au moins trois sessions ;
  - arrondies à 0,1° en fin de session ;
  - conservation limitée.
- **Rien n'est rendu par l'API** : ni votre position, ni votre nom NTRIP. Les coordonnées des
  bases sont arrondies à 0,01°.
- **Effacement** : `POST /rover/devices/{id}/erase` (jeton de l'appareil, portée `privacy:erase`)
  efface tout de suite les sessions et événements de l'appareil.

---

## 8. Ce que l'API ne promet pas (R8)

Les réponses disent l'âge des corrections, la santé de la base, sa génération de référence et la
distance. Elles aident l'application à décider. Elles ne garantissent pas la position du rover et
ne remplacent ni les contrôles du récepteur ni, pour un drone, les règles de l'aviation civile et
le pilote automatique.

---

## 9. Liste de contrôle avant publication

- [ ] HTTPS vérifié (certificat public, nom DNS), jamais de HTTP clair hors boucle locale.
- [ ] Jeton seulement dans `Authorization`, stocké chiffré sur l'appareil, jamais journalisé.
- [ ] GGA à la connexion puis toutes les 10 s pour `NEAR` et `VBS`.
- [ ] Reconnexion NTRIP avec recul (2 s → 5 min) et gigue.
- [ ] `retry_after_s` respecté ; `retryable: false` jamais répété.
- [ ] Lecture longue des événements avec reprise sur `after`, gestion de `410` et `409`.
- [ ] `reference_changed` affiché à l'utilisateur (les relevés avant et après diffèrent).
- [ ] Champs inconnus ignorés ; `rover.features` de `/meta` respecté.
- [ ] `Idempotency-Key` neuve par demande RINEX ou PPK.
- [ ] `User-Agent` qui nomme l'application et sa version.

---

## 10. Le client Python en bref

```python
from rtkc_rover import ClientRover, ntrip

hub = ClientRover("https://hub.example.org", jeton=os.environ.get("RTKC_TOKEN"))
c = hub.conseil(45.12, 3.45)
point = c["recommended"]["mountpoint"] if c["recommended"] else None

for seq, ev in hub.evenements(apres=dernier_seq_lu):   # boucle sans fin, reprises comprises
    if ev["type"] == "reference_changed":
        prevenir_utilisateur(ev["message"])

travail = hub.attendre_travail(hub.demander_rinex("CT01", "2026-11-02T07:30:00Z", "2026-11-02T08:30:00Z"))
recu, fichiers = hub.telecharger_rinex(travail["job_id"], "ppk/")   # empreintes vérifiées
```

En ligne de commande : `python3 exemples/rtkc_rover.py --help`.
