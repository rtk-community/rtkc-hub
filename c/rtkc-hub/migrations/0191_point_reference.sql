-- Point de la position de référence (hub C seulement ; docs/hub-c/point-reference.md).
--
-- 1. Une 1005 donne la position de l'antenne, jamais le repère au sol : quand la déclaration d'une
--    Station la fait prendre comme référence (0041), le point « marker » de l'ancienne référence est
--    effacé dans la même écriture. Sinon le relais ajoutait la hauteur d'antenne à une position qui
--    est déjà celle de l'antenne.
-- 2. Le point « marker » et la hauteur d'antenne déplacent la position diffusée : les changer ouvre
--    une génération de référence et émet `reference_changed`, comme un changement de coordonnées. Une
--    hauteur changée sur une référence à l'antenne ne déplace rien et ne change pas la génération.
-- 3. Bases existantes : même correction que 1 pour les références déjà prises dans une 1005.
-- 4. La moyenne PPP d'une base n'est adoptable que si elle a été calculée avec les réglages de la base
--    au moment de l'adoption : le service PPP les note avec elle (base_ppp_mean_settings).
--
-- Retour arrière (hub arrêté) : recréer base_positions_apply_declaration (0041) et
-- station_on_base_update (0024) ; DROP TABLE base_ppp_mean_settings ; DROP FUNCTION
-- ppp_mean_settings(TEXT) ; DELETE FROM _sqlx_migrations WHERE version = 191. Les points effacés en 3
-- ne reviennent pas.
CREATE OR REPLACE FUNCTION base_positions_apply_declaration() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
    d RECORD;
BEGIN
    IF NEW.source <> 'rtcm1005' THEN
        RETURN NEW;
    END IF;
    SELECT id, reason INTO d FROM station_reference_declarations
     WHERE mountpoint = NEW.mountpoint AND applied_at IS NULL
       AND effective_at > now() - interval '7 days' AND effective_at < now() + interval '1 hour'
     ORDER BY effective_at DESC LIMIT 1;
    IF NOT FOUND THEN
        RETURN NEW;
    END IF;
    PERFORM set_config('hub.actor', 'station', true), set_config('hub.reason', 'reference_declared', true);
    UPDATE bases SET ref_x = NEW.x, ref_y = NEW.y, ref_z = NEW.z, ref_source = 'rtcm1005',
                     ref_point = NULLIF(ref_point, 'marker'), updated_at = now()
     WHERE mountpoint = NEW.mountpoint;
    UPDATE station_reference_declarations SET applied_at = now() WHERE id = d.id;
    -- Alertes devenues sans objet : déplacement, écart attendu, écart PPP.
    UPDATE alerts SET resolved_at = now()
     WHERE resolved_at IS NULL
       AND key IN ('watch:moved:' || NEW.mountpoint, 'watch:declared:' || NEW.mountpoint, 'ppp:offset:' || NEW.mountpoint);
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'déclaration de référence (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;

CREATE OR REPLACE FUNCTION station_on_base_update() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE g BIGINT; sev TEXT;
BEGIN
    IF NEW.state IS DISTINCT FROM OLD.state THEN
        sev := CASE NEW.state WHEN 'quarantine' THEN 'critical' WHEN 'degraded' THEN 'warning'
                              WHEN 'archived' THEN 'warning' ELSE 'info' END;
        PERFORM station_event(NEW.mountpoint, 'state_changed', sev,
            'état de la base : ' || OLD.state || ' → ' || NEW.state,
            jsonb_build_object('from', OLD.state, 'to', NEW.state,
                               'by', COALESCE(NULLIF(current_setting('hub.actor', true), ''), 'hub'),
                               'reason', NULLIF(current_setting('hub.reason', true), '')));
    END IF;
    IF (NEW.ref_x, NEW.ref_y, NEW.ref_z, NEW.ref_source)
       IS DISTINCT FROM (OLD.ref_x, OLD.ref_y, OLD.ref_z, OLD.ref_source)
       OR (NEW.ref_x IS NOT NULL AND 'marker' IN (COALESCE(NEW.ref_point, ''), COALESCE(OLD.ref_point, ''))
           AND (NEW.ref_point, NEW.arp_height_m) IS DISTINCT FROM (OLD.ref_point, OLD.arp_height_m)) THEN
        g := station_new_generation(NEW.mountpoint, 'reference', COALESCE(NEW.ref_source, 'none'));
        PERFORM station_event(NEW.mountpoint, 'reference_changed', 'info',
            'nouvelle référence retenue par le hub (' || COALESCE(NEW.ref_source, 'aucune') || ')',
            jsonb_build_object('reference_generation', g, 'source', NEW.ref_source));
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;

UPDATE bases SET ref_point = NULL WHERE ref_point = 'marker' AND ref_source = 'rtcm1005';

-- Réglages d'une base dont dépend sa moyenne PPP : repère, point, hauteur (sauf si le point est connu et
-- n'est pas le repère au sol : elle ne sert pas), antenne et numéro de série, antenne annoncée quand elle
-- décide du point.
CREATE OR REPLACE FUNCTION ppp_mean_settings(mp TEXT) RETURNS JSONB LANGUAGE sql STABLE AS $$
    SELECT jsonb_build_object(
        'frame', b.ref_frame,
        'point', b.ref_point,
        'height_m', CASE WHEN COALESCE(b.ref_point, '') NOT IN ('arp', 'apc_l1') THEN b.arp_height_m END,
        'antenna', base_antenna(b.mountpoint, b.receiver),
        'serial', b.receiver->>'antenna_serial',
        'announced', CASE WHEN COALESCE(b.ref_point, '') NOT IN ('arp', 'apc_l1', 'marker')
                          THEN b.receiver->>'antenna' END)
      FROM bases b WHERE b.mountpoint = mp
$$;

-- Réglages avec lesquels la moyenne de base_ppp_state a été calculée ; écrits dans la même requête
-- qu'elle. Une moyenne sans ligne ici (d'avant cette migration) n'est pas adoptable. Table à part : les
-- colonnes de base_ppp_state restent celles que le hub Rust connaît.
CREATE TABLE IF NOT EXISTS base_ppp_mean_settings (
    mountpoint TEXT PRIMARY KEY,
    settings   JSONB NOT NULL
);
