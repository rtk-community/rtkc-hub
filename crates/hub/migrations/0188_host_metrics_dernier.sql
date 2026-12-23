-- Relevés du serveur : le dernier relevé se lit par un index (hub C).
-- L'accueil, la page Serveur et la page Ressources lisent « le relevé le plus récent »
-- (ORDER BY at DESC LIMIT 1). host_metrics n'avait qu'un index BRIN sur « at », qui ne sert pas un
-- tri : toute la table était lue et triée à chaque lecture (un relevé toutes les 30 s, avec son
-- détail en JSON, gardés des semaines). L'index BRIN reste pour les lectures par période.
CREATE INDEX IF NOT EXISTS host_metrics_at_tri ON host_metrics (at DESC);
