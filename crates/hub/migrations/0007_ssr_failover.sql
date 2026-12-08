-- Sources SSR : identifiants propres à la source (comme les bases « remote »), groupes de bascule.
ALTER TABLE ssr_sources ADD COLUMN username TEXT;
ALTER TABLE ssr_sources ADD COLUMN password TEXT;
-- Sources d'un même groupe : une seule est combinée à la fois, celle de plus petite priorité
-- parmi celles qui reçoivent ; bascule automatique quand le flux est coupé ou muet.
ALTER TABLE ssr_sources ADD COLUMN failover_group TEXT;
ALTER TABLE ssr_sources ADD COLUMN priority INTEGER NOT NULL DEFAULT 1;
ALTER TABLE ssr_source_state ADD COLUMN active BOOLEAN NOT NULL DEFAULT false;
