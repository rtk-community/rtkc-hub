-- Moteur GNSS : PPP temps réel sur les bases (contrôle des coordonnées) et combinaison de
-- flux SSR (gnss-ppp, gnss-ssr).

-- Surveillance PPP d'une base : gnss-ppp s'abonne à son flux et calcule sa position en
-- PPP-AR avec les corrections SSR du mountpoint configuré (ssr_config.ppp_mountpoint).
ALTER TABLE bases ADD COLUMN ppp_enabled BOOLEAN NOT NULL DEFAULT false;

-- Dernier état PPP par base.
CREATE TABLE base_ppp_state (
    mountpoint      TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    status          TEXT NOT NULL,          -- connecting | waiting | converging | float | fixed | down | error
    detail          TEXT,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    since           TIMESTAMPTZ NOT NULL DEFAULT now(),
    -- Dernière solution.
    at              TIMESTAMPTZ,
    x               DOUBLE PRECISION,
    y               DOUBLE PRECISION,
    z               DOUBLE PRECISION,
    lat             DOUBLE PRECISION,
    lon             DOUBLE PRECISION,
    h               DOUBLE PRECISION,
    sigma_e         DOUBLE PRECISION,
    sigma_n         DOUBLE PRECISION,
    sigma_u         DOUBLE PRECISION,
    -- Écart à la référence de la base (E, N, U, m), s'il y en a une.
    de              DOUBLE PRECISION,
    dn              DOUBLE PRECISION,
    du              DOUBLE PRECISION,
    n_sat           INTEGER,
    n_obs           INTEGER,
    n_rejected      INTEGER,
    fixed           BOOLEAN,
    ratio           DOUBLE PRECISION,
    rms_code        DOUBLE PRECISION,
    rms_phase       DOUBLE PRECISION,
    ztd_wet         DOUBLE PRECISION,
    epochs          BIGINT,
    -- Moyenne glissante des solutions fixées (pour l'adoption en référence).
    mean_x          DOUBLE PRECISION,
    mean_y          DOUBLE PRECISION,
    mean_z          DOUBLE PRECISION,
    mean_n          INTEGER,
    -- Flux : SSR utilisé, âge des corrections, statistiques de lecture.
    ssr_mountpoint  TEXT,
    ssr_age_s       DOUBLE PRECISION,
    feed            JSONB
);

-- Historique des solutions (une ligne par solution écrite, toutes les ppp_log_interval_s).
CREATE TABLE base_ppp (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    de              DOUBLE PRECISION,
    dn              DOUBLE PRECISION,
    du              DOUBLE PRECISION,
    sigma_e         DOUBLE PRECISION,
    sigma_n         DOUBLE PRECISION,
    sigma_u         DOUBLE PRECISION,
    n_sat           INTEGER,
    fixed           BOOLEAN NOT NULL,
    ratio           DOUBLE PRECISION,
    ztd_wet         DOUBLE PRECISION,
    x               DOUBLE PRECISION,
    y               DOUBLE PRECISION,
    z               DOUBLE PRECISION
);
CREATE INDEX base_ppp_mp_at ON base_ppp(mountpoint, at DESC);

-- Sources SSR (et sources d'éphémérides) lues par gnss-ssr. Aucun identifiant n'est stocké :
-- `auth_env` nomme une variable d'environnement du service (« utilisateur:motdepasse ») que
-- l'exploitant fournit hors base de données. host NULL : mountpoint du caster local.
CREATE TABLE ssr_sources (
    id              BIGSERIAL PRIMARY KEY,
    name            TEXT NOT NULL UNIQUE,
    kind            TEXT NOT NULL DEFAULT 'ssr' CHECK (kind IN ('ssr', 'eph')),
    host            TEXT,
    port            INTEGER,
    mountpoint      TEXT NOT NULL,
    auth_env        TEXT,
    weight          DOUBLE PRECISION NOT NULL DEFAULT 1,
    enabled         BOOLEAN NOT NULL DEFAULT true,
    notes           TEXT NOT NULL DEFAULT '',
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- État de chaque source (écrit par gnss-ssr).
CREATE TABLE ssr_source_state (
    source_id       BIGINT PRIMARY KEY REFERENCES ssr_sources(id) ON DELETE CASCADE,
    status          TEXT NOT NULL,          -- connecting | up | silent | down | error
    detail          TEXT,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    since           TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_rx_at      TIMESTAMPTZ,
    bytes           BIGINT NOT NULL DEFAULT 0,
    frames          BIGINT NOT NULL DEFAULT 0,
    messages        BIGINT NOT NULL DEFAULT 0,
    msg_counts      JSONB,
    n_sats          INTEGER,
    n_orbit         INTEGER,
    n_clock         INTEGER,
    n_code_bias     INTEGER,
    n_phase_bias    INTEGER,
    n_eph           INTEGER,
    age_orbit_s     DOUBLE PRECISION,
    age_clock_s     DOUBLE PRECISION,
    provider_id     INTEGER,
    solution_id     INTEGER,
    -- La variable d'identifiants (auth_env) est-elle fournie au service ? (NULL : aucune demandée)
    auth_present    BOOLEAN,
    -- Comparaison au combiné : décalage d'horloge par constellation (m) et RMS (R, A, C, horloge).
    clock_offset    JSONB,
    rms             JSONB,
    n_used          INTEGER,
    n_rejected      INTEGER
);

-- Configuration (ligne unique) de la combinaison et de la publication.
CREATE TABLE ssr_config (
    id                  INTEGER PRIMARY KEY CHECK (id = 1),
    enabled             BOOLEAN NOT NULL DEFAULT false,
    output_mountpoint   TEXT NOT NULL DEFAULT 'SSRA00RTK0',
    output_password     TEXT NOT NULL,
    update_interval_s   DOUBLE PRECISION NOT NULL DEFAULT 5,
    max_clock_dev_m     DOUBLE PRECISION NOT NULL DEFAULT 0.3,
    max_orbit_dev_m     DOUBLE PRECISION NOT NULL DEFAULT 0.5,
    min_providers       INTEGER NOT NULL DEFAULT 1,
    phase_bias_from     TEXT,               -- nom de la source dont les biais de phase sont repris
    provider_id         INTEGER NOT NULL DEFAULT 0,
    solution_id         INTEGER NOT NULL DEFAULT 0,
    -- PPP sur les bases : mountpoint SSR utilisé (NULL : la sortie combinée), cadence et seuils.
    ppp_mountpoint      TEXT,
    ppp_interval_s      DOUBLE PRECISION NOT NULL DEFAULT 5,
    ppp_log_interval_s  DOUBLE PRECISION NOT NULL DEFAULT 60,
    ppp_offset_warn_m   DOUBLE PRECISION NOT NULL DEFAULT 0.05,
    ppp_ar              BOOLEAN NOT NULL DEFAULT true,
    updated_at          TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- État du combiné (ligne unique, écrit par gnss-ssr).
CREATE TABLE ssr_state (
    id              INTEGER PRIMARY KEY CHECK (id = 1),
    status          TEXT NOT NULL,          -- disabled | waiting | combining | publishing | error
    detail          TEXT,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    since           TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_combined_at TIMESTAMPTZ,
    n_sats          INTEGER,
    n_providers     INTEGER,
    n_eph           INTEGER,
    spread_orbit_m  DOUBLE PRECISION,
    spread_clock_m  DOUBLE PRECISION,
    messages_sent   BIGINT NOT NULL DEFAULT 0,
    bytes_sent      BIGINT NOT NULL DEFAULT 0,
    iod_ssr         INTEGER,
    sats            JSONB
);
