-- Retour arrière, hub arrêté, dans une transaction après sauvegarde.
-- Recréer station_on_base_update() avec la définition de 0191, puis
-- station_on_network() avec celle de 0016 (CREATE OR REPLACE FUNCTION).
-- DROP FUNCTION station_reference_enu(bases, bases);
-- DELETE FROM _sqlx_migrations WHERE version = 195;
-- Valider la transaction avant de relancer la version précédente.
-- Compléments facultatifs de l'API Station. Même point et même repère pour les deux positions.
CREATE FUNCTION station_reference_enu(a bases, b bases) RETURNS jsonb
LANGUAGE plpgsql IMMUTABLE STRICT AS $$
DECLARE
    dx float8 := b.ref_x-a.ref_x;
    dy float8 := b.ref_y-a.ref_y;
    dz float8 := b.ref_z-a.ref_z;
    p float8 := sqrt(a.ref_x*a.ref_x + a.ref_y*a.ref_y);
    theta float8;
    phi float8;
    lambda float8;
    radial float8;
BEGIN
    IF dx IS NULL OR dy IS NULL OR dz IS NULL OR p < 1
       OR NULLIF(btrim(a.ref_frame), '') IS NULL OR a.ref_point IS NULL
       OR a.ref_frame IS DISTINCT FROM b.ref_frame OR a.ref_point IS DISTINCT FROM b.ref_point
       OR (a.ref_point='marker' AND a.arp_height_m IS DISTINCT FROM b.arp_height_m) THEN
        RETURN NULL;
    END IF;
    -- Latitude géodésique de la référence initiale (ellipsoïde WGS84).
    theta := atan2(a.ref_z * 6378137.0, p * 6356752.314245);
    phi := atan2(a.ref_z + 42841.3115133 * sin(theta)^3, p - 42697.6727072 * cos(theta)^3);
    lambda := atan2(a.ref_y, a.ref_x);
    radial := dx*cos(lambda) + dy*sin(lambda);
    RETURN jsonb_build_array(round((-dx*sin(lambda)+dy*cos(lambda))::numeric,4),
            round((dz*cos(phi)-radial*sin(phi))::numeric,4),
            round((radial*cos(phi)+dz*sin(phi))::numeric,4));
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
            jsonb_build_object('reference_generation', g, 'source', NEW.ref_source)
            || jsonb_strip_nulls(jsonb_build_object(
               'by', NULLIF(current_setting('hub.actor', true), ''),
               'offset_enu_m', station_reference_enu(OLD, NEW))));
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;

CREATE OR REPLACE FUNCTION station_on_network() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
    neighbours int;
    measured timestamptz;
BEGIN
    IF TG_OP = 'INSERT' OR NEW.verdict IS DISTINCT FROM OLD.verdict
       OR NEW.identifiable IS DISTINCT FROM OLD.identifiable THEN
        SELECT count(DISTINCT reference), max(at)
          INTO neighbours, measured
          FROM base_rtk_links
         WHERE mountpoint = NEW.mountpoint AND status = 'fixed' AND reference IS NOT NULL
           AND reference <> NEW.mountpoint AND at <= now()
           AND at > now() - interval '10 minutes'
           AND de IS NOT NULL AND dn IS NOT NULL AND du IS NOT NULL;
        PERFORM station_event(NEW.mountpoint, 'position_verdict',
            CASE NEW.verdict WHEN 'moved' THEN 'warning' ELSE 'info' END,
            'contrôle réseau : ' || NEW.verdict,
            jsonb_build_object('verdict', NEW.verdict, 'identifiable', NEW.identifiable,
                               'offset_enu_m', jsonb_build_array(round(NEW.de::numeric, 4),
                                   round(NEW.dn::numeric, 4), round(NEW.du::numeric, 4)))
            || jsonb_strip_nulls(jsonb_build_object('method', 'network', 'neighbours', NULLIF(neighbours, 0),
                  'measured_at_utc', to_char(measured AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS.MS"Z"'))));
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
