-- Pression « dérivée » : certaines sources (Open-Meteo, relevé du 16/12/2026) ne mesurent pas la
-- pression de surface, elles la calculent depuis la pression au niveau de la mer, la température et
-- l'altitude de leur modèle de terrain. Le drapeau est rangé avec la valeur et affiché tel quel, jamais
-- mêlé à elle. PROPRE AU HUB C. Effacé avec la ligne (éteindre, changer de module, purge).
ALTER TABLE meteo_obs
    ADD COLUMN p_derivee BOOLEAN NOT NULL DEFAULT false;
