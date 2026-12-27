# R7. Événements pour le rover (niveau `device`)

**Objet.** Prévenir un rover **avant** qu'il ne perde son fixe, ou lui dire pourquoi il l'a perdu :
la base qu'il utilise se dégrade, change de coordonnée, est basculée par NEAR, ou un message de
l'opérateur concerne sa zone.

## Point d'accès

`GET /api/v1/rover/events?after=<seq>&wait_s=30` — portée `session:read`. Mêmes règles que les
événements des stations (document 11) : lecture longue (≤ 60 s), curseur contigu,
`oldest_available_seq`, `last_seq`, `retention_days` (7 jours pour les rovers), `hub_instance_id`,
`410 events_expired` et `409 cursor_ahead` avec resynchronisation explicite.

## Types

| Type | Quand | Ce que le rover peut faire |
| --- | --- | --- |
| `base_degraded` | la base servie passe en `degraded`, `poor` ou devient muette > 10 s | prévenir l'utilisateur ; demander un conseil (R4) |
| `base_restored` | retour à `active` / `good` | — |
| `base_quarantined` | quarantaine (position douteuse, flux corrompu) | changer de base |
| `base_switched` | NEAR a choisi une autre base (déplacement) | normal ; noter le changement dans le relevé |
| `reference_changed` | nouvelle coordonnée de référence de la base servie (génération +1) | **important pour un relevé** : les points avant et après ne sont plus dans la même référence |
| `out_of_coverage` | ligne de base au-delà du seuil NEAR (50 km d’origine, réglable) | prévenir |
| `operator_message` | message de l'opérateur pour une zone ou pour tous | afficher |

Exemple (fictif) :

```json
{ "seq": 41, "at_utc": "2026-11-02T08:03:10.000Z", "type": "reference_changed",
  "severity": "warning", "session_id": "s-7f3a…", "mountpoint": "CT01",
  "reference_generation": { "from": 3, "to": 4 },
  "message": "coordonnée de référence de CT01 mise à jour (écart 0,012 m)" }
```

## Règles

- Aucun événement ne contient la position du rover.
- Un événement décrit un constat du hub, jamais un ordre.
- Les événements d'un appareil ne concernent que ses sessions et les messages publics.

## Côté hub

**Implémenté le 2/11** (`crates/hub/src/api/rover_events.rs`, migration 0021) : surveillance toutes
les 10 s des sessions ouvertes des appareils (NTRIP et passerelle) ; types `base_degraded` (état
`degraded`, santé `poor` ou base muette depuis plus de 10 s), `base_quarantined`, `base_restored`,
`base_switched`, `reference_changed`, `out_of_coverage`. Séquence contiguë par appareil,
rétention 7 jours, `409 cursor_ahead`, `410 events_expired`. À la première observation d'une session,
seul ce qui est déjà anormal est signalé. `operator_message` **ajouté le 2/11** :
`POST /api/v1/rover-messages` (opérateur) avec une seule cible, `mountpoints` (appareils servis en
ce moment par ces bases), `zone` (`lat`, `lon`, `radius_km` ≤ 2000, ramenée aux bases publiques
qu'elle contient : la position des rovers n'est jamais utilisée) ou `all` (tous les appareils non
révoqués) ; `severity` `info`, `warning` ou `critical` ; message de 1 à 500 caractères, rendu tel
quel avec `data.scope`. Vérifié dans
`scripts/e2e.sh` (base servie rétrogradée puis rétablie par un opérateur : `base_degraded` puis
`base_restored`, séquence contiguë, aucune position).

**Ajouté le 4/11** : pour une session d'appareil ouverte par la passerelle WebSocket (R5), les
mêmes événements sont aussi poussés dans la liaison en trames texte `{"event": {…}}` (dans les
5 s), de sorte qu'une application web n'a pas besoin d'un second canal ; la lecture longue
`GET /rover/events` reste la voie des applications natives et le journal de référence.

**Ajouté le 13/12/2026, hub C seulement** (chantier 16 des données de la maquette Vigie) : un
opérateur peut **retirer** un message déjà envoyé, si un administrateur a allumé le réglage
« Retrait des messages aux rovers » (Système › Serveur › Conservation ; **éteint par défaut**).
Allumé, le hub note chaque message envoyé et les appareils qui l'ont reçu (gardés 182 jours au
plus ; l'éteindre efface tout). Le retrait n'est pas un nouveau type d'événement : chaque appareil
qui a reçu le message, et dont c'est encore le **dernier** message de l'opérateur, reçoit un nouvel
`operator_message` qui le remplace, gravité `info`, `data.withdrawn` à `true`, texte
« Message de l'opérateur retiré : « extrait » » (80 premiers caractères du message retiré). Une
application qui garde le dernier message de l'opérateur l'affiche donc sans changement ; une
application qui veut le reconnaître lit `withdrawn`. Un appareil qui a reçu un message plus récent
n'est pas dérangé ; un appareil révoqué ne reçoit rien. Le hub Rust répond 404 à ces routes.

| route | droit | réponse |
|---|---|---|
| `GET /api/v1/rover-messages/settings` | personnel | `{enabled, origin ("reglage" ou "defaut"), default_enabled (false), retention_days, setting_unreadable}` |
| `PUT /api/v1/rover-messages/settings` `{enabled}` | administrateur | le même document ; éteindre efface tout ; journal de modération (`rover_messages_retrait_on` / `_off`) |
| `GET /api/v1/rover-messages/history?limit=` (1 à 500, 100 par défaut) | opérateur | `{enabled, retention_days, messages: [{id, created_at_utc, created_by, message, severity, scope, mountpoints, sent_to, withdrawn_at_utc, withdrawn_by, withdrawn_to}]}`, du plus récent au plus ancien |
| `DELETE /api/v1/rover-messages/{id}` | opérateur | `{id, targets, withdrawn_to}` : appareils notés, appareils prévenus ; 409 si le réglage est éteint ou le message déjà retiré, 404 s'il est inconnu (ou purgé) ; journal de modération (`rover_message_withdrawn`, détails `{targets, to_notify}`), écrit avec le retrait dans une même transaction avant de prévenir le moindre appareil : un échec de la base jusque-là répond 500 sans rien envoyer ni retirer |

La réponse de `POST /api/v1/rover-messages` ne change pas (celle du hub Rust).
