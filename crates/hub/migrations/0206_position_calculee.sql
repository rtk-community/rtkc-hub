-- Position calculée par la Station (contrat docs/contrat-api/24-position-calculee.md), PROPRE AU
-- HUB C : la Station envoie la position qu'elle a calculée, le hub la compare à ce que les bases
-- voisines mesurent. Rien n'est adopté ni corrigé. 400 jours au plus par base, effacé avec la base.
-- Le hub Rust crée la table mais n'y écrit jamais.
CREATE TABLE station_computed_positions (
    id               BIGSERIAL PRIMARY KEY,
    mountpoint       TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    idem_key         TEXT NOT NULL,
    body_sha256      TEXT NOT NULL,
    computation_id   TEXT NOT NULL,
    received_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    kind             TEXT NOT NULL CHECK (kind IN ('applied', 'monitoring')),
    -- Le corps reçu, champs vérifiés (les coordonnées sont nulles si « retained » est faux).
    data             JSONB NOT NULL,
    check_state      TEXT CHECK (check_state IN ('pending', 'measured', 'agrees', 'disagrees',
                                                 'not_checkable', 'reference_mismatch')),
    check_reason     TEXT CHECK (check_reason IN ('no_neighbour', 'neighbour_unverified',
                                                  'frame_unsupported', 'too_far')),
    neighbours_used  INTEGER,
    horizontal_m     DOUBLE PRECISION,
    up_m             DOUBLE PRECISION,
    checked_at       TIMESTAMPTZ,
    tried_at         TIMESTAMPTZ, -- dernier essai sans mesure, pour un tour équitable
    UNIQUE (mountpoint, idem_key),
    UNIQUE (mountpoint, computation_id)
);
CREATE INDEX station_computed_positions_mp ON station_computed_positions (mountpoint, received_at DESC);
CREATE INDEX station_computed_positions_attente ON station_computed_positions (id) WHERE check_state = 'pending';
