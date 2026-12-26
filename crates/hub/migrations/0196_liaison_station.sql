-- Une inscription ne modifie pas les bases déjà présentes.
CREATE TABLE base_attente (
    mountpoint text PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    since timestamptz NOT NULL DEFAULT now(),
    apres_position boolean NOT NULL DEFAULT false,
    recu_1005 timestamptz,
    x_1005 double precision,
    y_1005 double precision,
    z_1005 double precision
);

CREATE VIEW bases_en_attente AS
SELECT a.mountpoint, a.since, a.apres_position FROM base_attente a
JOIN bases b USING (mountpoint) WHERE b.state = 'validation';

CREATE TABLE station_cles (
    station_pub text NOT NULL,
    pipeline text NOT NULL,
    mountpoint text NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    created_at timestamptz NOT NULL DEFAULT now(),
    last_at timestamptz NOT NULL DEFAULT now(),
    revoked_at timestamptz,
    PRIMARY KEY (station_pub, pipeline)
);
CREATE INDEX station_cles_base ON station_cles(mountpoint);
ALTER TABLE pairing_requests ADD COLUMN attente_longue boolean NOT NULL DEFAULT false;
