-- Données des pages Rovers de Vigie (hub C seulement).
-- Colonnes écrites par le hub C ; le hub Rust ne les lit ni ne les écrit.

-- Description d'une application de flotte (« suivi de flotte », « travaux pratiques »…) : texte
-- court, sans caractère de commande, saisi par un opérateur.
ALTER TABLE rover_apps ADD COLUMN description TEXT
    CHECK (description IS NULL OR char_length(description) BETWEEN 1 AND 120);

-- Type d'usage déclaré par l'appareil lui-même (jeton rv1, PUT /api/v1/rover/kind) : une clé des
-- règles du type (« drone », « agricole »…). Pas une donnée personnelle de plus : un mot choisi
-- par l'utilisateur dans son application, effacé avec l'appareil.
ALTER TABLE rover_devices ADD COLUMN kind_declared TEXT
    CHECK (kind_declared IS NULL OR kind_declared ~ '^[a-z0-9_]{1,23}$');
ALTER TABLE rover_devices ADD COLUMN kind_declared_at TIMESTAMPTZ;
