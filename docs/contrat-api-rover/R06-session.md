# R6. Sessions et diagnostic du rover

`GET /api/v1/rover/session` est une lecture HTTPS. L’en-tête
`Authorization: Bearer rv1.<id12>.<secret32>` présente un jeton d’appareil doté de la portée
`session:read`. Le Hub renvoie les quatre sessions ouvertes les plus récentes de cet appareil au
plus. Le rattachement repose sur les identifiants NTRIP de l’appareil ou sur un ticket WebSocket
associé à celui-ci. Une session anonyme n’est pas rattachée par adresse réseau.

Le Hub répond `200` et `sessions: []` lorsqu’aucune session ouverte ne correspond. Vérifiez le
profil d’appareil utilisé pour la connexion NTRIP et le Hub qui observe cette connexion. La durée
de validité indicative vaut 20 s à partir de `observed_at_utc`. Espacer les lectures d’au moins
10 s. Le client Android lit sur demande et affiche l’heure de l’instantané.

## Exemple de réponse

```json
{
  "api_version": "1.0",
  "hub_instance_id": "00000000-0000-4000-8000-000000000001",
  "time_scale": "UTC",
  "observed_at_utc": "2027-01-01T08:00:00.000Z",
  "stale_after_s": 20,
  "device_id": "exemple00001",
  "sessions": [
    {
      "session_id": "s-101",
      "since_utc": "2027-01-01T07:41:12.000Z",
      "transport": "ntrip",
      "requested_mountpoint": "NEAR",
      "served_mountpoint": "BASE-EXEMPLE",
      "served_kind": "real",
      "base": {
        "fresh": true,
        "age_s": 0.9,
        "state": "active",
        "health": "good",
        "reference_generation": 3,
        "position_verdict": "stable"
      },
      "baseline_km": 7.4,
      "gga": {
        "quality": "fixed",
        "correction_age_s": 4.1,
        "count": 61,
        "rejected": 0,
        "fix_losses": 1
      },
      "corrections": {
        "age_s": 4.1,
        "base_latency_s": 3.8,
        "verdict": "base"
      },
      "bytes_served": 1834020,
      "class": "pieton",
      "flags": []
    }
  ]
}
```

| Champ | Sens |
| --- | --- |
| `requested_mountpoint`, `served_mountpoint` | Montage demandé et flux effectivement servi, qui peuvent différer sous `NEAR`. |
| `base` | État de la base publique servie, ou `null`. |
| `baseline_km` | Distance à la base servie selon les données de session, arrondie à 0,1 km si disponible. |
| `gga` | Qualité et âge des corrections annoncés par le rover, ainsi que compteurs de GGA, de rejets et de pertes de fixe observés par le Hub. Les compteurs peuvent être `null`. |
| `corrections.age_s` | Âge des corrections annoncé dans la GGA, ou `null`. |
| `corrections.base_latency_s` | Dernière mesure disponible de la latence du flux de la base dans les deux dernières minutes, arrondie à 0,1 s. |
| `corrections.verdict` | `ok` si l’âge est au plus 3 s. Au-delà, `base` si la latence mesurée en amont atteint au moins l’âge indiqué moins 1 s, sinon `transport` si cette latence est connue. `unknown` si les données nécessaires manquent. |
| `flags` | Alertes actives de la session, par exemple `gga_absente`, `gga_invalides`, `gga_trop_frequente`, `saut_position`, `hors_couverture` ou `reconnexions`. |

Le diagnostic s’appuie sur des observations et ne mesure ni la précision ni l’intégrité de la
position. La réponse ne contient ni coordonnée du rover ni nom NTRIP de l’appareil. L’écran Android
distingue les compteurs d’émission GGA et de réception RTCM du téléphone des observations du Hub.
Les indications d’authentification Galileo éventuellement fournies par le récepteur sont locales et
ne figurent pas dans cette réponse. Voir [R13](R13-signalements.md) pour l’envoi volontaire de
quelques indicateurs.

## Erreurs

- `401` pour un jeton manquant, invalide ou révoqué.
- `403` si la portée `session:read` manque ou si le jeton appartient à une autre famille.
- `429` à l’épuisement du quota. Suivre `Retry-After` lorsqu’il est présent.
- `500` ou `503` si le service ne peut fournir la réponse.
