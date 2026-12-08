-- Correction automatique de la position déclarée d'une base dont l'antenne a bougé et s'est
-- stabilisée (surveillance automatique) : désactivée par défaut.
ALTER TABLE watch_config ADD COLUMN auto_correct BOOLEAN NOT NULL DEFAULT false;
-- Durée de stabilité du nouvel écart avant correction (heures).
ALTER TABLE watch_config ADD COLUMN correct_after_h DOUBLE PRECISION NOT NULL DEFAULT 6;
