-- Appairage d'une Station (contrat 20) : demande, code comparé, acceptation par un opérateur.
-- Le jeton en clair n'y reste que jusqu'à la confirmation de la Station ou l'expiration.
CREATE TABLE pairing_requests (
    id            TEXT PRIMARY KEY,
    -- opened → pending → accepted → done ; refused ; expired
    state         TEXT NOT NULL CHECK (state IN ('opened','pending','accepted','done','refused','expired')),
    station_pub   TEXT NOT NULL,
    commitment    TEXT NOT NULL,
    station_nonce TEXT,
    hub_nonce     TEXT NOT NULL,
    ca_fp         TEXT NOT NULL,
    code          TEXT,
    name          TEXT NOT NULL DEFAULT '',
    edition       TEXT NOT NULL DEFAULT '',
    version       TEXT NOT NULL DEFAULT '',
    proposed      TEXT[] NOT NULL DEFAULT '{}',
    peer_ip       TEXT NOT NULL,
    mountpoint    TEXT,
    token         TEXT,
    token_id      TEXT,
    scopes        TEXT[],
    decided_by    TEXT,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    expires_at    TIMESTAMPTZ NOT NULL,
    reveal_before TIMESTAMPTZ NOT NULL
);
CREATE INDEX pairing_requests_open ON pairing_requests (state, expires_at);
