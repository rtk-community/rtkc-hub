# R1. Périmètre, version et niveaux d'accès

**Objet.** Qu'une application de rover sache ce que le hub lui offre, sans deviner, et que l'API
puisse évoluer sans casser les rovers déjà en service (qui restent des années sur le terrain).

## Chemins et version

- Préfixe : `/api/v1/rover/…`. La version majeure est dans le chemin ; une v2 coexistera au moins
  12 mois avec la v1.
- En-tête de réponse `Api-Version: 1.0` (mineure incluse). Une mineure n'ajoute que des champs ou
  des routes ; un client **ignore les champs inconnus**.
- `GET /api/v1/meta` (public, existe déjà) gagne une entrée `rover` :

```json
{
  "api_version": "1.0", "supported": ["v1"], "time_scale": "UTC",
  "rover": {
    "levels": ["public", "device"],
    "features": ["bases", "advice", "session", "events", "rinex"],
    "ntrip": { "port": 2101, "tls_port": 443, "near_mountpoint": "NEAR", "vbs_mountpoint": "VBS" },
    "websocket": false
  }
}
```

`features` ne liste que ce qui est **en service** sur ce hub ; une application masque le reste.

## Trois niveaux d'accès

| Niveau | Qui | Accès | Exemples |
| --- | --- | --- | --- |
| `public` | tout rover, sans compte | lectures sans donnée personnelle | carte des bases (R3), base conseillée (R4), état d'une base |
| `device` | un appareil enregistré (jeton `rv1`, R2) | sa propre session et ses événements | R6, R7, R9 |
| `application` | un développeur pour une flotte (R2) | ses appareils, émission d'identifiants par appareil | drones, engins agricoles |

Un niveau n'ouvre jamais les données d'un autre utilisateur (R10).

## Ce que l'API ne fait pas

- Elle ne remplace pas NTRIP : les corrections passent par le caster (R5).
- Elle ne commande rien : ni le récepteur, ni le choix d'une base imposé au rover.
- Elle ne certifie aucune précision (R8).

## Côté hub

À faire : préfixe `/api/v1/rover`, entrée `rover` de `meta`. Le reste par document.

Le champ `rover.ntrip.near_mountpoint` vaut `null` si NEAR est éteint. Sélectionner alors une base par son nom.
