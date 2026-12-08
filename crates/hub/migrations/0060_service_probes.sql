-- Rovers de contrôle : le hub se connecte comme un rover client (par l'adresse publique quand elle
-- est configurée), à intervalle régulier, et mesure ce qui est réellement servi sur un point de
-- montage : délai de connexion, première trame, âge des corrections, satellites. Les sondes VBS
-- (0004) jugent le flux d'une tuile en continu par le caster interne ; celles-ci jugent le service
-- rendu, de bout en bout, par cycles courts.

CREATE TABLE service_probes (
    id              BIGSERIAL PRIMARY KEY,
    name            TEXT NOT NULL UNIQUE,
    mountpoint      TEXT NOT NULL,
    -- Position annoncée (GGA) : envoyée seulement si latitude et longitude sont données
    -- (nécessaire aux points de montage NEAR et VBS).
    lat             DOUBLE PRECISION,
    lon             DOUBLE PRECISION,
    alt             DOUBLE PRECISION,
    -- Passer par l'adresse publique du caster (celle des rovers) quand elle est configurée.
    via_public      BOOLEAN NOT NULL DEFAULT true,
    enabled         BOOLEAN NOT NULL DEFAULT true,
    interval_s      INTEGER NOT NULL DEFAULT 60 CHECK (interval_s BETWEEN 30 AND 3600),
    -- Dernier état (écrit par gnss-qc à chaque cycle).
    state           TEXT CHECK (state IN ('ok', 'degraded', 'down')),
    state_since     TIMESTAMPTZ,
    last_at         TIMESTAMPTZ,
    last_public     BOOLEAN,          -- le dernier cycle est-il passé par l'adresse publique ?
    last_endpoint   TEXT,             -- hôte:port joint au dernier cycle
    last_error      TEXT,
    last_reasons    JSONB,            -- motifs du classement, en clair
    failures        INTEGER NOT NULL DEFAULT 0,   -- cycles non satisfaisants d'affilée
    successes       INTEGER NOT NULL DEFAULT 0,   -- cycles satisfaisants d'affilée
    alert_open      BOOLEAN NOT NULL DEFAULT false,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    CHECK ((lat IS NULL) = (lon IS NULL)),
    CHECK (lat IS NULL OR (lat BETWEEN -90 AND 90 AND lon BETWEEN -180 AND 180))
);

CREATE TABLE service_probe_results (
    id              BIGSERIAL PRIMARY KEY,
    probe_id        BIGINT NOT NULL REFERENCES service_probes(id) ON DELETE CASCADE,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    ok              BOOLEAN NOT NULL,
    state           TEXT NOT NULL CHECK (state IN ('ok', 'degraded', 'down')),
    public_path     BOOLEAN NOT NULL,  -- faux : caster interne, l'adresse publique n'a pas été essayée
    endpoint        TEXT,
    connect_ms      INTEGER,           -- jusqu'à la réponse du caster (TCP, TLS, en-tête)
    first_frame_ms  INTEGER,           -- de la réponse du caster à la première trame RTCM valide
    frames          INTEGER NOT NULL DEFAULT 0,
    bytes           BIGINT NOT NULL DEFAULT 0,
    crc_errors      INTEGER NOT NULL DEFAULT 0,
    epochs          INTEGER NOT NULL DEFAULT 0,
    latency_ms_avg  DOUBLE PRECISION,  -- âge des corrections à la réception
    latency_ms_max  DOUBLE PRECISION,
    sats            JSONB,             -- satellites par constellation (G, R, E, C…)
    has_1005        BOOLEAN NOT NULL DEFAULT false,
    station_id      INTEGER,           -- identifiant de station de la 1005/1006 reçue
    served_by       TEXT,              -- base connue dont la position est servie, si reconnue
    error           TEXT,
    reasons         JSONB
);
CREATE INDEX service_probe_results_probe_at ON service_probe_results (probe_id, at DESC);
CREATE INDEX service_probe_results_at ON service_probe_results (at);
