# R11. Cadences, reconnexion et quotas des rovers

**Objet.** Des milliers de rovers, souvent derrière la même adresse mobile : qu'aucun ne sature le
caster ni l'API, et que tous reviennent seuls après une coupure, sans tempête de reconnexions.

## NTRIP

| Situation | Conduite |
| --- | --- |
| GGA | à la connexion, puis toutes les 10 s ; **au plus 1 par seconde** (au-delà : signalement `gga_trop_frequente`) |
| Coupure, fin de flux, 30 s sans données | reprise après 2 s au moins, puis recul : délai = max(2 s, min(60 s, 2 s × 2^n) × gigue), gigue uniforme [0,5 ; 1,0] ; remise à zéro après 60 s de session stable |
| Rover qui n'envoie rien (pas de GGA) | la règle des 30 s sans données est indispensable : si le réseau est coupé, le caster ferme la connexion au bout de 2 minutes (`dead_peer_timeout`), le frontal TLS au bout de 30 s en général, et le rover ne reçoit pas cette fermeture |
| `401` | arrêt ; nouvel essai toutes les 10 min au plus ; message à l'utilisateur |
| `404` ou sourcetable rendue | point de montage inconnu : ne pas insister (5 min), proposer `NEAR` ou un conseil (R4) |
| Plusieurs sessions | au plus `ROVER_MAX_SESSIONS_PER_IP` (10 par défaut) depuis une adresse ; au-delà : signalement, puis refus décidé par l'opérateur |
| Reconnexions | au plus `ROVER_MAX_RECONNECTS_10MIN` (30) en 10 min depuis une adresse ; au-delà : signalement `reconnexions` |

## API

| Ressource | Cadence conseillée | `stale_after_s` |
| --- | --- | --- |
| `bases` (R3) | 60 s | 60 |
| `advice` (R4) | à la demande, 1 par minute au plus en continu | 120 |
| `session` (R6) | 10 s | 20 |
| `events` (R7) | lecture longue continue ; recul seulement sur erreur | 120 |
| `rinex` (R9) | suivi d'un travail : `poll_after_s` du hub | — |

| Quota | Valeur |
| --- | --- |
| public, par adresse | 60 requêtes par minute |
| appareil, par jeton | 30 requêtes par minute |
| application, par jeton | 600 requêtes par minute pour la gestion de la flotte |
| dépassement | `429` avec `Retry-After` ; `retry_after_s` prime sur la gigue |

Erreurs `retryable: true` sans délai (500, 502, 503, réseau) : recul standard (base 2 s, plafond
300 s) ; `retryable: false` : ne pas répéter la même requête (document 7 des stations).

## Côté hub

Signalements de cadence et de reconnexion en place (opérateur). **Quotas implémentés le 2/11** sur
toutes les routes `/api/v1/rover/…` : seau à jetons **par adresse pour toutes les requêtes**
(60 par minute, avec ou sans jeton) et, en plus, **par appareil** (30 par minute), compté seulement
après vérification du jeton : un jeton forgé n'ouvre pas de nouveau quota et ne peut pas épuiser
celui d'un autre appareil (revue de sécurité du 2/11). `429 quota_exceeded` avec `Retry-After`.
Plusieurs rovers derrière une même adresse mobile (CGNAT) partagent les 60 requêtes par minute. L'adresse est celle de la connexion TCP vue par le back-office : avec les ports
publiés par Docker (NAT), c'est en principe l'adresse réelle du client (à vérifier sur votre installation : les connexions venues de la machine elle-même passent par le relais de Docker et partagent une adresse) ; derrière un mandataire inverse, on lui
fait confiance explicitement (**ajouté le 2/11**) : `HUB_TRUSTED_PROXIES` liste ses adresses ou
réseaux CIDR ; pour leurs seules connexions, l'adresse du client est prise dans `X-Forwarded-For`,
de droite à gauche, en sautant les mandataires de confiance (une adresse forgée à gauche par le
client n'est pas retenue ; l'en-tête venu d'ailleurs est ignoré). Même règle pour l'empreinte des
rapports anonymes (document 15). Les contrôles de sécurité (HTTPS obligatoire, mode sans
authentification) restent fondés sur la connexion. Publication dans `meta` **ajoutée le 2/11** :
`rover.quotas` (`per_address_per_min`, `per_device_per_min`) et `station_quota_per_min`. Quotas
d'application : `quota_per_min` de chaque application (R2), compté après vérification du jeton
`ra1`.
