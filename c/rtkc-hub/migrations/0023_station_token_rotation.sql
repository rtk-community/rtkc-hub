-- Rotation des jetons de station avec chevauchement de 24 h (document 2) et avis à la station
-- (événement token_rotation_due, document 11).
ALTER TABLE station_tokens ADD COLUMN rotated_to TEXT;
ALTER TABLE station_tokens ADD COLUMN rotation_notified_at TIMESTAMPTZ;
