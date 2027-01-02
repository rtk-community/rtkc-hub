-- Historique du déplacement estimé par l'ajustement réseau (un point toutes les 10 minutes par
-- station) : suivi continu de la position des antennes, dérives lentes.
CREATE TABLE base_network_history (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    verdict         TEXT NOT NULL,
    de              DOUBLE PRECISION NOT NULL,
    dn              DOUBLE PRECISION NOT NULL,
    du              DOUBLE PRECISION NOT NULL,
    prior_weight    DOUBLE PRECISION NOT NULL
);
CREATE INDEX base_network_history_mp_at ON base_network_history(mountpoint, at DESC);
