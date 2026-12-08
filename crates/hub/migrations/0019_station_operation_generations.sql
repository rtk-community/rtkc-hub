-- Consultation sans effet d'une écriture (document 6) : générations au moment de l'effet, pour que
-- la station vérifie qu'un acquittement retrouvé se rapporte bien à son intention d'origine.
ALTER TABLE station_idempotency ADD COLUMN source_generation BIGINT;
ALTER TABLE station_idempotency ADD COLUMN reference_generation BIGINT;
