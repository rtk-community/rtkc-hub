-- Règles automatiques des bases (hub C seulement ; décision D7 du propriétaire du 16/12/2026,
-- « coder le manque » ; page Vigie Bases › Modération). Le hub Rust ne lit ni n'écrit ces tables.
--
-- base_rules : une ligne par règle réglée ; sans ligne, la règle est ÉTEINTE (règle du propriétaire :
-- les nouveautés sont désactivées par défaut ; l'administrateur les allume dans la page Bases ›
-- Modération). Une ligne « enabled = true » allume la règle.
CREATE TABLE base_rules (
    code TEXT PRIMARY KEY CHECK (code IN ('muette', 'deplacee', 'hors_plaque', 'altitude', 'mobile', 'mer')),
    enabled BOOLEAN NOT NULL DEFAULT false,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_by BIGINT REFERENCES users(id) ON DELETE SET NULL
);

-- Bases rétrogradées par la règle « muette » : la règle ne rétablit que ce qu'elle a fait. La ligne
-- disparaît au retour de la base, ou dès que quelqu'un d'autre change son état. Aucune donnée
-- personnelle.
CREATE TABLE base_rule_actions (
    mountpoint TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    code TEXT NOT NULL CHECK (code IN ('muette')),
    prior_state TEXT NOT NULL CHECK (prior_state IN ('active')),
    at TIMESTAMPTZ NOT NULL DEFAULT now()
);
