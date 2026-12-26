-- NEAR, base par base (hub C seulement ; docs/hub-c/near-bases.md).
--
-- NEAR sert toutes les bases d'origine : une base sans ligne ici est servie. Une ligne dit pourquoi
-- elle ne l'est plus :
--   excluded, reason, excluded_at   retirée par un opérateur (motif facultatif, 80 caractères) ;
--   moved_at                        retirée par le hub, antenne déplacée d'après la surveillance.
-- Dans les deux cas la base reste ouverte à qui la demande par son nom. Table à part : les lignes de
-- `bases` et leur JSON restent ceux du hub Rust, qui ignore cette table.
--
-- Retour arrière (hub arrêté) : DROP TABLE base_near ;
--   DELETE FROM _sqlx_migrations WHERE version = 192. Toutes les bases reviennent alors dans NEAR.
CREATE TABLE base_near (
    mountpoint  TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE ON UPDATE CASCADE,
    excluded    BOOLEAN NOT NULL DEFAULT false,
    reason      TEXT CHECK (char_length(reason) BETWEEN 1 AND 80),
    excluded_at TIMESTAMPTZ,
    moved_at    TIMESTAMPTZ,
    CHECK (excluded = (excluded_at IS NOT NULL)),
    CHECK (excluded OR reason IS NULL)
);
