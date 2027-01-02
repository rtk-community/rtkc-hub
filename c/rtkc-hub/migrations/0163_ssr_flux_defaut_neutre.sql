-- Nom par défaut du flux SSR combiné publié par le hub (ssr_config.output_mountpoint) : un nom
-- neutre, « SSR00HUB0 », au lieu du nom d'un vrai flux en service. Seule la valeur PAR DÉFAUT
-- change : la ligne de ssr_config est créée au premier démarrage, après les migrations (db.rs,
-- bootstrap.c), et prend donc ce défaut sur une installation neuve. Une installation déjà en
-- service garde sa ligne et la valeur qu'elle a, quelle qu'elle soit (aucun UPDATE ici).
ALTER TABLE ssr_config ALTER COLUMN output_mountpoint SET DEFAULT 'SSR00HUB0';
