-- Ciel et signaux par base (gnss-qc, une ligne par minute) : satellites (azimut, élévation, C/N0
-- par signal, pertes de verrouillage) et suite des messages RTCM (séquence par salve, cadence,
-- intervalles par type).
CREATE TABLE stream_sky (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    window_s        INTEGER NOT NULL,
    sats            JSONB NOT NULL,
    suite           JSONB NOT NULL
);
CREATE INDEX stream_sky_mp_at ON stream_sky(mountpoint, at DESC);
CREATE INDEX stream_sky_at ON stream_sky USING BRIN (at);
