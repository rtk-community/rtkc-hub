-- Atmosphère régionale (PPP-RTK) : ZWD et ionosphère oblique extraits du PPP de chaque base fixée,
-- combinés par gnss-ssr en un champ régional publié en message VTEC dans le flux SSR combiné.

CREATE TABLE base_atmo (
    mountpoint      TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    t_gps_s         DOUBLE PRECISION NOT NULL,
    lat             DOUBLE PRECISION NOT NULL,
    lon             DOUBLE PRECISION NOT NULL,
    h               DOUBLE PRECISION NOT NULL,
    zhd             DOUBLE PRECISION NOT NULL,
    zwd             DOUBLE PRECISION NOT NULL,
    zwd_sigma       DOUBLE PRECISION NOT NULL,
    -- [{sat, az, el, lat_pp, lon_pp, mf, stec_tecu, sigma_tecu}]
    slants          JSONB NOT NULL
);

ALTER TABLE ssr_config ADD COLUMN atmo_enabled BOOLEAN NOT NULL DEFAULT false;
-- Le PPP des bases applique la contrainte ionosphérique du message VTEC reçu (PPP-RTK).
ALTER TABLE ssr_config ADD COLUMN ppp_iono_constraint BOOLEAN NOT NULL DEFAULT false;
ALTER TABLE ssr_state ADD COLUMN atmo JSONB;
