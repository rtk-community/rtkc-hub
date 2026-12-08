-- Vie privée des rovers (R10) : effacement d'un appareil. On ne garde de l'appareil effacé que son
-- identifiant, son rattachement (compte ou application) et la date, pour qu'une nouvelle demande
-- soit reconnue (effacement idempotent). Portée privacy:erase donnée aux appareils existants.
CREATE TABLE rover_erasures (
    device_id   TEXT PRIMARY KEY,
    owner_id    BIGINT,
    app_id      TEXT,
    erased_at   TIMESTAMPTZ NOT NULL DEFAULT now()
);

UPDATE rover_devices SET scopes = array_append(scopes, 'privacy:erase')
 WHERE NOT ('privacy:erase' = ANY(scopes));
