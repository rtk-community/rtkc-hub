# R4. Base conseillée pour un point ou une zone (public)

**Objet.** Répondre à « sur quelle base me brancher ici, et sinon laquelle ? » avant de partir — un
chantier, un champ, un vol de drone — et l'expliquer, au lieu de laisser le rover deviner dans la
sourcetable.

## Points d'accès (niveau `public`)

- `GET /api/v1/rover/advice?lat=<°>&lon=<°>` — pour un point.
- `POST /api/v1/rover/advice` avec un polygone GeoJSON (≤ 200 sommets, ≤ 2 500 km²) — pour une zone
  de mission ; sans effet, pas d'idempotence nécessaire.

La position envoyée n'est **ni conservée ni journalisée** au-delà d'un arrondi à 0,1° pour les
statistiques de couverture (R10).

## Réponse (valeurs fictives)

```json
{
  "api_version": "1.0", "hub_instance_id": "8f0c…", "time_scale": "UTC",
  "observed_at_utc": "2026-11-02T08:00:00.000Z", "stale_after_s": 120,
  "recommended": { "mountpoint": "NEAR", "resolves_to": "CT01", "baseline_km": 7.4, "kind": "near" },
  "alternatives": [
    { "mountpoint": "CT01", "baseline_km": 7.4, "kind": "real", "health": "good", "state": "active",
      "fresh": true, "usable": true },
    { "mountpoint": "VBS", "baseline_km": 0.0, "kind": "virtual", "available": true },
    { "mountpoint": "CT07", "baseline_km": 23.9, "kind": "real", "health": "fair" }
  ],
  "zone": { "max_baseline_km": 12.1, "bases_used": ["CT01", "CT04"] },
  "reasons": ["nearest_healthy", "vbs_available"],
  "warnings": []
}
```

## Raisons et avertissements codés

| Code | Sens |
| --- | --- |
| `nearest_healthy` | base saine la plus proche |
| `nearest_degraded_skipped` | une base plus proche a été écartée (dégradée, quarantaine, position douteuse) |
| `nearest_signal_degraded_skipped` | la base la plus proche est saine mais ses signaux sont hors des seuils IGS (multitrajet, sauts de cycle, complétude) ; une base propre à moins de 5 km de détour est nommée |
| `vbs_available` | une base virtuelle est disponible ici |
| `long_baseline` (avertissement) | ligne de base au-delà de 20 km : fixe plus lent, précision moindre |
| `out_of_coverage` (avertissement) | aucune base en deçà de la distance réglée dans NEAR (50 km d’origine, `ROVER_MAX_DISTANCE_KM`) |
| `zone_split` (avertissement) | la zone demande deux bases : changement de base en cours de mission |

## Règles

- **Conseil seulement** : le rover reste libre de son choix ; le hub ne réserve rien.
- `NEAR` reste la recommandation par défaut quand le rover envoie sa GGA : le caster choisit alors
  lui-même au fil du déplacement (R5).
- Les distances sont calculées sur les coordonnées de référence ; elles ne sont pas des précisions.

## Côté hub

**Implémenté le 2/11** : `GET /api/v1/rover/advice?lat=&lon=` et `POST /api/v1/rover/advice` (corps
`{"lat","lon"}` ou `{"zone": polygone GeoJSON}`), réponses `Cache-Control: no-store`. Une base est
« utilisable » (`usable`) si elle est fraîche, `active` ou `validation`, de santé `good`, `fair` ou
`unknown`, et si le réseau ne la dit pas déplacée. `NEAR` n'est recommandé que si la base la plus
proche est utilisable (le caster prendrait sinon une base dégradée) ; sinon la base saine la plus
proche est nommée (`nearest_degraded_skipped`). Disponibilité VBS : tuile servie de la couverture
calculée par le hub à moins d'un pas de grille. Zone : sommets et grille intérieure (≈ 50 × 50
points), `max_baseline_km` = pire distance à la base saine la plus proche. La trace HTTP du
back-office ne garde que le chemin des requêtes, jamais leurs paramètres (vérifié dans
`scripts/e2e.sh`).

**Ajouté le 4/11** : la qualité par signal de la dernière minute analysée (`signal_quality` :
`good`, `degraded`, `unknown`) est donnée pour chaque base et chaque alternative. Une base saine
mais `degraded` cède la place à une base `good` qui n'allonge la ligne de base que de 5 km au plus
(`nearest_signal_degraded_skipped`) ; entre deux bases dégradées ou inconnues, la plus proche reste
conseillée.
