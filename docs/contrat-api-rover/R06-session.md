# R6. Ma session vue du hub (niveau `device`)

**Objet.** Qu'un rover qui perd son fixe sache si la cause est **de son côté** (ciel, antenne,
liaison) ou **du côté du réseau** (base muette, base basculée, base dégradée, GGA non reçue) — ce
qu'aucune application ne peut savoir seule aujourd'hui.

## Point d'accès

`GET /api/v1/rover/session` — portée `session:read`. Rend les sessions **de cet appareil** seulement
(au plus 4 simultanées).

## Réponse (valeurs fictives)

```json
{
  "api_version": "1.0", "hub_instance_id": "8f0c…", "time_scale": "UTC",
  "observed_at_utc": "2026-11-02T08:00:00.000Z", "stale_after_s": 20,
  "sessions": [
    {
      "session_id": "s-7f3a…", "since_utc": "2026-11-02T07:41:12Z", "transport": "ntrip",
      "requested_mountpoint": "NEAR", "served_mountpoint": "CT01", "served_kind": "real",
      "base": { "fresh": true, "age_s": 0.9, "health": "good", "reference_generation": 3 },
      "baseline_km": 7.4,
      "gga": { "last_age_s": 4.1, "quality": "fixed", "valid_10min": 61, "rejected_10min": 0 },
      "bytes_served": 1834020, "class": "pieton",
      "flags": []
    }
  ]
}
```

| Champ | Sens |
| --- | --- |
| `served_mountpoint` | base réellement servie (sous `NEAR` ou `VBS`, celle que le caster a choisie) |
| `base.*` | état de cette base maintenant (R3) |
| `baseline_km` | distance entre la dernière GGA reçue et la base servie, arrondie à 0,1 km |
| `gga.quality` | qualité **annoncée par le rover** dans sa GGA ; le hub ne la vérifie pas |
| `class` | classement de la session par le hub (`statique`, `pieton`, `agricole`, `vehicule`, `drone`…) |
| `flags` | signalements en cours : `gga_absente`, `gga_invalides`, `gga_trop_frequente`, `saut_position`, `hors_couverture`, `reconnexions` |

## Règles

- La session ne rend **pas** la position du rover (le rover la connaît mieux que le hub), seulement
  des distances et des qualités.
- Un appareil ne voit jamais la session d'un autre, même d'une même application.
- `stale_after_s` 20 s ; lecture toutes les 10 s au plus (R11).

## Côté hub

**Implémenté le 2/11** : `GET /api/v1/rover/session` (jeton d'appareil, portée `session:read`).
Champs servis : ceux de l'exemple, sauf `gga.last_age_s` (remplacé par `gga.correction_age_s`,
âge des corrections annoncé dans la GGA), plus `gga.count`, `gga.rejected`, `gga.fix_losses` et
`base.state`, `base.position_verdict`. `transport` vaut `websocket` pour une session de la
passerelle. Vérifié dans `scripts/e2e.sh` (`scripts/rover-device-check.py`) : session NTRIP v2
retrouvée sur NEAR, sans la position du rover ni son nom NTRIP dans la réponse.

**Ajouté le 4/11** : `corrections` par session — `age_s` (GGA), `base_latency_s` (latence du flux
de la base servie, mesurée par le hub) et `verdict` : `ok` (≤ 3 s), `base` (le retard est déjà
dans le flux de la base : base ou amont), `transport` (il naît entre le caster et le rover, ou
dans le rover), `unknown`. Le rover sait ainsi si changer de base ou de réseau a un sens.
