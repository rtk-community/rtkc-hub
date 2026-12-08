-- Retrait du type d'usage déclaré par l'appareil (hub C seulement) : les colonnes kind_declared et
-- kind_declared_at de rover_devices, créées par la migration 0158, ne servent plus (la route
-- PUT /api/v1/rover/kind et le champ « kind_declared » sont retirés ; il ne reste que le type
-- deviné, calculé à la lecture et jamais gardé). Le hub Rust ne les a jamais lues ni écrites.
-- La migration 0158 n'est pas modifiée (une base qui l'a appliquée garde son empreinte) : le retrait
-- se fait ici, sur une base existante comme sur une base neuve. RGPD : effacer ces colonnes efface
-- aussi les mots déjà déclarés, rien n'en est gardé ailleurs.
ALTER TABLE rover_devices DROP COLUMN IF EXISTS kind_declared;
ALTER TABLE rover_devices DROP COLUMN IF EXISTS kind_declared_at;
