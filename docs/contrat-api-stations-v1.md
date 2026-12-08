# Contrat d'API stations v1 — proposition

**Historique (31/10/2026).** Le texte en vigueur est [contrat-api/](contrat-api/README.md) :
les routes y sont marquées implémentées. La phrase « rien n'est implémenté côté hub », plus bas,
est celle du 31 octobre, plus à jour. Ce fichier reste le résumé d'origine, il n'est pas un second contrat.

Réponse à la demande transmise par Gnssd le 31/10/2026 (contrat versionné, authentification,
santé et fraîcheur des flux, identités et générations, erreurs JSON, idempotence, reconnexion).

**Texte de référence** (document partagé, commentable) : https://assistant.ai/artifact/D9rkxxACMTvcMubBS3SzV3

**Depuis le 31/10 au soir, à la demande, les sept points sont proposés séparément**, chacun
relisible et acceptable seul : [contrat-api/](contrat-api/README.md). Ce fichier n'est plus que le résumé.

Statut : **proposition**. Aucun appel ne sera ajouté à RTKBase avant revue et essais locaux ; rien n'est
implémenté côté hub avant accord. Essais prévus sur le serveur d'essai uniquement (simulateur `gnss-sim`, flux du banc via
crtk.net), aucun sur la station d'essai ni pendant la campagne PPP protégée (fin le 6/11/2026 13:20:56 UTC).

## Résumé

| Point | Proposition |
| --- | --- |
| 1. Version | `/api/v1/station/...` ; ajouts compatibles dans v1 (le client ignore l'inconnu) ; incompatible → `/api/v2` en parallèle ≥ 6 mois ; `Api-Version`, `Deprecation`/`Sunset`, `GET /api/v1/meta` |
| 2. Authentification | jeton par station `Bearer st1.<token_id>.<secret>`, portées `status:read` (défaut, sans POST) et `telemetry:write` ; empreinte argon2 seulement côté hub ; rotation 24 h ; transport WireGuard ou HTTPS ; jamais dans une URL |
| 3. Santé et fraîcheur | `GET /api/v1/station/status` : `observed_at_utc`, `seq`, `stale_after_s`, dernière trame, âge, octets, types avec dernière réception, latence avec `gps_utc_offset_s` déclaré, 1005 vs STR, écart à la référence (sans ses coordonnées), score |
| 4. Générations | (point de montage, génération) ; génération = identifiant unique du hub, nouvelle à chaque session de source ; compteurs remis à zéro ; `/station/generations` |
| 5. Erreurs | toujours JSON `{error, code, retryable, retry_after_s, request_id}`, `Cache-Control: no-store`, `X-Request-Id`, `Retry-After` |
| 6. Idempotence | `Idempotency-Key` sur POST (24 h, rejeu à l'identique, 422 si corps différent) ; `sample_id` pour la télémétrie ; inscription rejouée sans secrets ; `If-Match` génération |
| 7. Reconnexion | source NTRIP : reprise ≥ 5 s, 409 → attendre ≥ 15 s (le caster libère une session morte après 60 s), recul exponentiel avec gigue plafonné à 120 s, 401 → 10 min, 404 → 5 min ; client d'API : `Retry-After`, plafond 300 s, 30 req/min |
| Temps | UTC ISO 8601 à la ms avec `Z`, `time_scale: "UTC"`, aucun +18 s implicite |
