-- Index couvrants et partiels pour éliminer les lectures disque (Heap Fetches) sur Raspberry Pi 5.
CREATE INDEX IF NOT EXISTS idx_stream_qc_mp_at_fullcover
    ON stream_qc (mountpoint, at DESC)
    INCLUDE (bytes, msg_counts, pos_dev_m, latency_ms_avg, frames, crc_errors, window_s, epochs, sats);

CREATE INDEX IF NOT EXISTS idx_stream_qc_at_desc
    ON stream_qc (at DESC);

CREATE INDEX IF NOT EXISTS idx_station_generations_mp_started
    ON station_generations (mountpoint, started_at DESC, generation DESC);

CREATE INDEX IF NOT EXISTS idx_base_ppp_at
    ON base_ppp (at);

CREATE INDEX IF NOT EXISTS idx_base_ppp_mp_at
    ON base_ppp (mountpoint, at DESC)
    WHERE fixed AND de IS NOT NULL;

CREATE INDEX IF NOT EXISTS idx_base_rtk_mp_ref_at
    ON base_rtk (mountpoint, reference, at DESC)
    WHERE fixed AND de IS NOT NULL;

CREATE INDEX IF NOT EXISTS idx_sessions_active_mp
    ON sessions (mountpoint)
    WHERE ended_at IS NULL AND kind = 'client';

CREATE INDEX IF NOT EXISTS idx_sessions_active_vmp
    ON sessions (virtual_mountpoint)
    WHERE ended_at IS NULL AND kind = 'client';

CREATE INDEX IF NOT EXISTS idx_sessions_source_mp_started
    ON sessions (mountpoint, started_at DESC)
    WHERE kind = 'source';

CREATE INDEX IF NOT EXISTS idx_decipede_served_mp_at
    ON decipede_served (mountpoint, served_at DESC);

ALTER TABLE station_state SET (fillfactor = 70);
ALTER TABLE sessions SET (fillfactor = 70);
