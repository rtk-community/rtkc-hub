-- Repère annoncé par chaque source SSR (RTCM 1300/1302) et comparaison au repère supposé.
ALTER TABLE ssr_source_state
    ADD COLUMN IF NOT EXISTS crs_announced TEXT,
    ADD COLUMN IF NOT EXISTS crs_check TEXT,
    -- Paquets refusés car périmés à l'arrivée, entrées plus anciennes que la correction connue.
    ADD COLUMN IF NOT EXISTS stale_rejected BIGINT NOT NULL DEFAULT 0,
    ADD COLUMN IF NOT EXISTS older_ignored BIGINT NOT NULL DEFAULT 0;
