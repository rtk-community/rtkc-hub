# R3. Carte des bases et état du réseau (public)

**Objet.** Donner à une application ce que la sourcetable ne dit pas : la base est-elle vivante,
fraîche, saine, quels signaux diffuse-t-elle — pour qu'un rover choisisse en connaissance de cause.

## Points d'accès (niveau `public`)

- `GET /api/v1/rover/bases?bbox=<lon_min>,<lat_min>,<lon_max>,<lat_max>` — au plus 500 bases par
  réponse, `next` pour la suite.
- `GET /api/v1/rover/bases/{mountpoint}` — une base.

## Réponse (valeurs fictives)

```json
{
  "api_version": "1.0", "hub_instance_id": "8f0c…", "time_scale": "UTC",
  "observed_at_utc": "2026-11-02T08:00:00.000Z", "stale_after_s": 60,
  "bases": [
    {
      "mountpoint": "CT01", "network": "local", "kind": "real",
      "approx": { "lat": 45.12, "lon": 3.45, "precision_deg": 0.01 },
      "state": "active", "health": "good", "fresh": true, "age_s": 1.2,
      "systems": ["GPS", "GLO", "GAL", "BDS"], "signals": ["L1", "L2", "L5", "E1", "E5b"],
      "messages": [1005, 1077, 1087, 1097, 1127, 1230],
      "reference_generation": 3, "position_verdict": "stable",
      "served_by_near": true, "signal_quality": "good",
      "reference_frame": "ETRF2000", "reference_point": "arp"
    }
  ]
}
```

| Champ | Sens |
| --- | --- |
| `kind` | `real` (base physique), `relay` (base suivie d'un autre caster), `corrections` (flux sans observations : SSR, éphémérides — jamais conseillé à un rover), `virtual` (VBS, PPP ; à venir) |
| `approx` | position **arrondie à 0,01°** (≈ 1 km) : assez pour choisir, jamais la coordonnée de la base |
| `state` | `active`, `degraded`, `quarantine`, `offline` (vocabulaire du hub) |
| `health` | `good` (score QC ≥ 80), `fair` (≥ 50), `poor`, `unknown` (pas de fenêtre QC depuis 2 min), tiré du QC (document 3 des stations) |
| `fresh`, `age_s` | dernière fois que le hub a vu la source vivante sur le caster (sondage du caster et fenêtres QC de 10 s) ; `fresh` faux au-delà de 30 s |
| `reference_generation` | change quand la coordonnée de référence de la base change (document 4) |
| `position_verdict` | contrôle de position du réseau : `stable`, `moved`, `ambiguous`, `unknown` (document 9) |
| `served_by_near` | la base peut être choisie par NEAR (exclue si quarantaine ou trop dégradée ; avec le hub C, aussi si un opérateur l’a retirée de NEAR, si son antenne a bougé, ou si elle est réservée). Quand tout le réseau est réservé, NEAR ne donne à un compte que les bases de sa liste : cette clé ne connaît pas le compte |
| `reference_frame` | repère de la coordonnée émise par la base : le sien s'il est déclaré, sinon celui du réseau (`ETRF2000` = RGF93 v2b / ETRS89 ; `ITRF2020`). Une position RTK du rover est dans ce repère : l'enregistrer avec chaque point (lot rover R5, 7/11) |
| `reference_point` | point auquel se rapporte cette coordonnée : `arp`, `apc_l1` (centre de phase L1 : bases Centipède qui annoncent ADVNULLANTENNA ; la hauteur du rover doit alors aller à son propre centre de phase L1) ou `marker` (repère au sol) |

Les bases en quarantaine restent listées (avec leur état) pour qu'un rover branché en direct
comprenne pourquoi il ne reçoit plus rien.

## Règles

- Aucune coordonnée précise, aucun propriétaire, aucun identifiant ni adresse de station.
- `stale_after_s` : 60 s ; lecture conseillée toutes les 60 s au plus (R11).
- Cache HTTP public possible (`Cache-Control: public, max-age=15`).

## Côté hub

**Implémenté le 2/11** (`crates/hub/src/api/rover.rs`) : `GET /api/v1/rover/bases` (filtre `bbox`,
pagination `after`/`next`, 500 bases au plus) et `GET /api/v1/rover/bases/{mountpoint}` ; bases
locales et suivies (`origin` local ou proxy), non archivées ; les bases lues sur un caster externe
(bancs cachés) ne sont pas publiques. Vérifié dans `scripts/e2e.sh` (aucun mot de passe, propriétaire
ni coordonnée de référence dans la réponse ; positions arrondies).
