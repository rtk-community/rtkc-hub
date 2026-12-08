-- Valeurs météo publiques reçues par les modules de sources météo (socle commun), PROPRE AU HUB C : le hub Rust crée la table mais n'y écrit jamais.
-- Note de conception : docs/conception/meteo-sources.md (§ 5.5).
--
-- RGPD : rien n'est reçu ni gardé par défaut (tout est éteint, accord par base, aucune adresse de
-- source par défaut). Une ligne est rangée par SOURCE et par CELLULE de grille (jamais la position
-- exacte d'une base, jamais sa hauteur ; la grille est de 0,1° par défaut, jamais plus fine que
-- 0,01°) : aucune colonne ne nomme une base ni un compte. Conservation : 31 jours par défaut
-- (réglage), purge au passage ; éteindre, retirer l'accord de la dernière base de la cellule ou
-- changer de module efface les lignes.
-- Les valeurs sont celles que la source a dites : jamais corrigées, jamais inventées. `kind` ne
-- mélange jamais une mesure de station (obs), une analyse et une prévision de modèle.
CREATE TABLE meteo_obs (
    source    TEXT NOT NULL CHECK (source ~ '^[a-z0-9-]{1,32}$'),
    cell_lat  NUMERIC(5,2) NOT NULL CHECK (cell_lat BETWEEN -90 AND 90),
    cell_lon  NUMERIC(6,2) NOT NULL CHECK (cell_lon BETWEEN -180 AND 180),
    t_valid   TIMESTAMPTZ NOT NULL,
    t_fetch   TIMESTAMPTZ NOT NULL DEFAULT now(),
    kind      TEXT NOT NULL CHECK (kind IN ('obs', 'analyse', 'prevision')),
    p_hpa     DOUBLE PRECISION CHECK (p_hpa IS NULL OR p_hpa BETWEEN 300 AND 1100),
    t_c       DOUBLE PRECISION CHECK (t_c IS NULL OR t_c BETWEEN -90 AND 60),
    rh_pct    DOUBLE PRECISION CHECK (rh_pct IS NULL OR rh_pct BETWEEN 0 AND 100),
    h_ref_m   DOUBLE PRECISION,
    -- 0 bon, 1 douteux (saut de pression impossible), 2 rejeté
    qualite   SMALLINT NOT NULL DEFAULT 0 CHECK (qualite BETWEEN 0 AND 2),
    PRIMARY KEY (source, cell_lat, cell_lon, t_valid)
);
CREATE INDEX meteo_obs_t_fetch ON meteo_obs(t_fetch);
