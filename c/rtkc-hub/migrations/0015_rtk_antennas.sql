-- Antennes des deux stations d'une liaison RTK : corrigées (modèle ANTEX trouvé) ou non.
ALTER TABLE base_rtk_links ADD COLUMN antennas TEXT;
