# R12. Transport public et erreurs

**Objet.** Les rovers viennent d'internet, depuis des téléphones et des engins qui ne connaissent pas
l'autorité de certification privée du hub. L'API des rovers prend donc un chemin différent de celui
des stations.

## Transport

| | Stations (document 13) | Rovers |
| --- | --- | --- |
| Adresse | IP numérique, réseau local ou tunnel | **nom DNS public** du hub |
| Certificat | AC propre au hub, remise hors bande | **certificat reconnu** par les systèmes (Let's Encrypt par exemple) |
| Port | 8443 | 443 (HTTPS), le même nom que le NTRIP en TLS |
| HTTP clair | refusé hors boucle locale | refusé (redirection interdite pour l'API ; `426 https_required`) |

- TLS 1.2 au moins, 1.3 conseillé ; HSTS sur le nom de l'API.
- NTRIP en TLS sur 443 (comme `crtk.net`) et API rover sur le même nom : l'aiguillage se fait par
  le chemin (`/api/v1/rover/…`) ou par un nom dédié (`api.<domaine>`), au choix de l'exploitation.
- Le rover **ne** reçoit **jamais** l'AC privée des stations, et un jeton de station n'est jamais
  accepté sur les routes de rover (et inversement : `403 wrong_audience`).

## Erreurs

Format du document 5 des stations, sans changement :

```json
{ "error": "jeton révoqué", "code": "token_revoked", "retryable": false,
  "retry_after_s": null, "request_id": "eaKUeZ6HUj…" }
```

Codes propres aux rovers :

| Code | HTTP | Sens |
| --- | --- | --- |
| `out_of_coverage` | 200 (avertissement dans le conseil) | aucune base à portée |
| `mountpoint_unknown` | 404 | base inconnue |
| `rinex_not_allowed` | 403 | base arrêtée ou fermée aux rovers (RINEX, PPK) |
| `rinex_unavailable` | 503 | enregistrement des mesures arrêté sur ce hub |
| `disk_reserve` | 507 | disque du hub presque plein : RINEX et PPK refusés, réessayer plus tard (`Retry-After`) ; texte anglais dans `error_en` |
| `disk_missing` | 503 | disque des enregistrements du hub absent (`error_en` aussi) |
| `rinex_out_of_retention` | 410 | période au-delà de la rétention |
| `rinex_too_large` | 422 | plus de 14 400 époques (4 h à 1 s, 24 h à 6 s) : réduire la période ou augmenter le pas |
| `zone_too_large` | 422 | polygone de conseil trop grand |
| `ticket_invalid` | 401 | ticket WebSocket consommé ou expiré |
| `wrong_audience` | 403 | jeton d'une autre famille (station, application) |
| `quota_exceeded` | 429 | quota atteint (`Retry-After`) |
| `https_required` | 426 | requête en HTTP clair |

## Côté hub

**Fait le 7/11** : frontal public (`deploy/frontal/`, profil compose `public`, `install.sh --vps
--nom-ntrip= --nom-api= --courriel-acme=`, mode d'emploi dans `docs/deploiement-vps.md` §4). Un
seul écouteur 443, aiguillé par le nom (SNI) : le nom de l'API sert les routes des rovers et les
pages publiques, tout autre nom le NTRIP en TLS. Certificat Let's Encrypt pour les deux noms,
renouvelé et rechargé sans coupure ; port 80 : défis ACME et `426 https_required`.
L'administration et l'API des stations ne passent jamais par ce frontal. Reste à l'exploitation :
les noms DNS et le premier certificat sur le vrai serveur.
