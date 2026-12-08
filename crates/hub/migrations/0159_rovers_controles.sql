-- Interrupteurs des contrôles automatiques des rovers (hub C seulement). Une ligne par contrôle réglé ; sans ligne, le contrôle est allumé (défaut). Le hub
-- Rust ne lit ni n'écrit cette table.
CREATE TABLE rover_controls (
    code TEXT PRIMARY KEY CHECK (code IN ('saut_position', 'gga_invalides', 'gga_absente', 'gga_trop_frequente',
                                          'hors_couverture', 'position_fixe', 'sessions_multiples', 'reconnexions')),
    enabled BOOLEAN NOT NULL DEFAULT true,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_by BIGINT REFERENCES users(id) ON DELETE SET NULL
);
