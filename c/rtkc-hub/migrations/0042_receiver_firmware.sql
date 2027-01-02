-- Firmwares des récepteurs (contrat 18) : dépôt sur le hub (fichier déposé par un administrateur,
-- jamais téléchargé chez un constructeur), ordres de mise à jour par base, état rapporté par la
-- Station. Le manifeste de chaque firmware est signé par la clé Ed25519 du hub (contrat 17).
CREATE TABLE receiver_firmwares (
    id               BIGSERIAL PRIMARY KEY,
    brand            TEXT NOT NULL CHECK (brand IN ('septentrio', 'unicore')),
    product          TEXT NOT NULL,
    version          TEXT NOT NULL,
    file_name        TEXT NOT NULL,
    size             BIGINT NOT NULL,
    sha256           TEXT NOT NULL,
    notes            TEXT NOT NULL DEFAULT '',
    manifest         JSONB NOT NULL,
    signature        TEXT NOT NULL,
    uploaded_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    uploaded_by      BIGINT,
    UNIQUE (brand, product, version)
);

CREATE TABLE receiver_updates (
    id               BIGSERIAL PRIMARY KEY,
    firmware_id      BIGINT NOT NULL REFERENCES receiver_firmwares(id),
    mountpoint       TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    not_before       TIMESTAMPTZ NOT NULL,
    not_after        TIMESTAMPTZ NOT NULL,
    state            TEXT NOT NULL DEFAULT 'planned'
                     CHECK (state IN ('planned', 'served', 'downloading', 'running', 'installed',
                                      'failed', 'refused', 'cancelled')),
    reason           TEXT,
    before_version   TEXT,
    after_version    TEXT,
    created_at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    created_by       BIGINT,
    served_at        TIMESTAMPTZ,
    reported_at      TIMESTAMPTZ,
    updated_at       TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX receiver_updates_mp ON receiver_updates(mountpoint, created_at DESC);
-- Un seul ordre en cours par base.
CREATE UNIQUE INDEX receiver_updates_one_active ON receiver_updates(mountpoint)
    WHERE state IN ('planned', 'served', 'downloading', 'running');
