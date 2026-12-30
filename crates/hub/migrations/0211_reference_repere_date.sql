-- Repère, date et vitesse de la position de référence (hub C seulement ; docs/hub-c/point-reference.md).
--
-- 1. Date (année décimale : 2019.0 est le 1er janvier 2019) et vitesse (mètres par an, X, Y et Z, dans le
--    repère de la base) de la position de référence. NULL = inconnue ; la vitesse va toujours avec une date.
-- 2. Toute position écrite porte un repère explicite : sans repère donné, celui qui est en vigueur dans
--    le hub (REF_FRAME), que le hub note dans `settings` à chaque démarrage (repere_reference.c). Il y
--    remplit aussi, une fois, le repère des bases existantes : une requête SQL ne connaît pas REF_FRAME.
-- 3. Une position ou un repère changé efface l'ancienne date et l'ancienne vitesse, quel que soit
--    l'auteur du changement. Les nouvelles s'écrivent ensuite, dans une deuxième requête.
--
-- Une seule fonction pour tous les endroits qui écrivent une position (création, saisie, 1005, adoption,
-- alignement, correction automatique). Elle ne se déclenche que si l'écriture nomme ces colonnes.
--
-- Retour arrière (hub arrêté) : DROP TRIGGER bases_reference_avant ON bases ; DROP FUNCTION
-- bases_reference_avant() ; ALTER TABLE bases DROP COLUMN ref_epoch, DROP COLUMN ref_vx, DROP COLUMN
-- ref_vy, DROP COLUMN ref_vz ; DELETE FROM settings WHERE key = 'bases:repere_defaut' ; DELETE FROM
-- _sqlx_migrations WHERE description = 'reference repere date'. Les repères écrits restent.
ALTER TABLE bases
    ADD COLUMN ref_epoch DOUBLE PRECISION,
    ADD COLUMN ref_vx DOUBLE PRECISION,
    ADD COLUMN ref_vy DOUBLE PRECISION,
    ADD COLUMN ref_vz DOUBLE PRECISION,
    ADD CONSTRAINT bases_ref_epoch_vraisemblable
        CHECK (ref_epoch IS NULL OR (ref_x IS NOT NULL AND ref_epoch BETWEEN 1980 AND 2200)),
    -- Aucune plaque ne dépasse 0,2 m par an ; 0,5 m refuse une saisie en millimètres.
    ADD CONSTRAINT bases_ref_vitesse_vraisemblable
        CHECK (num_nulls(ref_vx, ref_vy, ref_vz) = 3
               OR (num_nulls(ref_vx, ref_vy, ref_vz, ref_epoch) = 0
                   AND abs(ref_vx) <= 0.5 AND abs(ref_vy) <= 0.5 AND abs(ref_vz) <= 0.5));

CREATE FUNCTION bases_reference_avant() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    IF NEW.ref_x IS NOT NULL AND COALESCE(btrim(NEW.ref_frame), '') = '' THEN
        SELECT s.value->>'frame' INTO NEW.ref_frame FROM settings s
         WHERE s.key = 'bases:repere_defaut' AND s.value->>'frame' IN ('ETRF2000', 'ITRF2020');
    END IF;
    IF TG_OP = 'UPDATE'
       AND ((NEW.ref_x, NEW.ref_y, NEW.ref_z) IS DISTINCT FROM (OLD.ref_x, OLD.ref_y, OLD.ref_z)
            OR (COALESCE(btrim(OLD.ref_frame), '') <> '' AND NEW.ref_frame IS DISTINCT FROM OLD.ref_frame)) THEN
        NEW.ref_epoch := NULL;
        NEW.ref_vx := NULL;
        NEW.ref_vy := NULL;
        NEW.ref_vz := NULL;
    END IF;
    RETURN NEW;
END $$;

CREATE TRIGGER bases_reference_avant
    BEFORE INSERT OR UPDATE OF ref_x, ref_y, ref_z, ref_frame ON bases
    FOR EACH ROW EXECUTE FUNCTION bases_reference_avant();
