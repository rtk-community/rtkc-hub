-- Qualité du choix d'un module de sources météo dont la réponse couvre plusieurs points (la station
-- voisine de la cellule pour Météo-France), PROPRE AU HUB C : rangée avec la valeur, jamais mêlée à
-- elle. Toutes les colonnes restent nulles pour un module « par point » (Open-Meteo). L'identifiant de
-- station est celui de la source (une station publique, pas une base de l'installation). Effacées avec
-- la ligne (éteindre, changer de module, purge).
ALTER TABLE meteo_obs
    ADD COLUMN choix_station  TEXT CHECK (choix_station IS NULL OR choix_station ~ '^[A-Za-z0-9]{0,15}$'),
    ADD COLUMN choix_dist_km  DOUBLE PRECISION CHECK (choix_dist_km IS NULL OR choix_dist_km BETWEEN 0 AND 20100),
    ADD COLUMN choix_age_s    INTEGER CHECK (choix_age_s IS NULL OR choix_age_s >= 0),
    ADD COLUMN choix_ecart_alt_m DOUBLE PRECISION,
    ADD COLUMN choix_origine  TEXT CHECK (choix_origine IS NULL OR choix_origine IN ('source', 'relief_ign'));
