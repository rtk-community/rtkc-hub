-- Situation de l'antenne d'une base, PROPRE AU HUB C (données des maquettes Vigie, chantier 9) :
-- toit, mât au sol, pylône, littoral, montagne, en mer, mobile. Saisie par le propriétaire de la
-- base ou l'équipe (PUT /api/v1/bases/{mp}/situation) ; rien n'est collecté sans saisie, aucune
-- donnée personnelle. Le hub Rust crée la table mais n'y écrit jamais. Sans ligne : situation non
-- renseignée. Suit la base (effacée avec elle).
CREATE TABLE base_situation (
    mountpoint  TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    situation   TEXT NOT NULL CHECK (situation IN
                    ('roof', 'ground_mast', 'pylon', 'coast', 'mountain', 'offshore', 'mobile')),
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);
