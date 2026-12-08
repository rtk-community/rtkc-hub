-- API des stations v1 (docs/contrat-api) : instance du hub, jetons de station, générations de
-- source et de référence, numéro de fenêtre QC, événements contigus, métadonnées déclarées.
-- Les compteurs sont tenus par des déclencheurs : aucun service ne peut changer l'état d'une base
-- sans que la station puisse l'apprendre, et aucun compteur ne repart silencieusement.

-- Identité de cette instance du hub (nouvelle base de données = nouvelle instance : les curseurs et
-- générations d'une station ne valent plus).
CREATE TABLE hub_instance (
    id          BOOLEAN PRIMARY KEY DEFAULT true CHECK (id),
    instance_id UUID NOT NULL DEFAULT gen_random_uuid(),
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);
INSERT INTO hub_instance DEFAULT VALUES;

-- Jetons de station « st1.<token_id>.<secret> » : seule l'empreinte argon2 du secret est gardée.
CREATE TABLE station_tokens (
    token_id     TEXT PRIMARY KEY,
    mountpoint   TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    secret_hash  TEXT NOT NULL,
    scopes       TEXT[] NOT NULL DEFAULT ARRAY['status:read'],
    created_at   TIMESTAMPTZ NOT NULL DEFAULT now(),
    created_by   BIGINT REFERENCES users(id) ON DELETE SET NULL,
    expires_at   TIMESTAMPTZ,
    revoked_at   TIMESTAMPTZ,
    last_used_at TIMESTAMPTZ
);
CREATE INDEX station_tokens_mp ON station_tokens(mountpoint);

-- Compteurs par base.
CREATE TABLE station_state (
    mountpoint           TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    source_generation    BIGINT NOT NULL DEFAULT 0,
    reference_generation BIGINT NOT NULL DEFAULT 0,
    qc_seq               BIGINT NOT NULL DEFAULT 0,
    last_qc_at           TIMESTAMPTZ,
    event_seq            BIGINT NOT NULL DEFAULT 0
);

-- Historique des générations (source : session de la source ou reprise du flux lu par le hub ;
-- référence : coordonnée de référence retenue par le hub).
CREATE TABLE station_generations (
    mountpoint  TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    kind        TEXT NOT NULL CHECK (kind IN ('source', 'reference')),
    generation  BIGINT NOT NULL,
    started_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    ended_at    TIMESTAMPTZ,
    reason      TEXT NOT NULL,
    PRIMARY KEY (mountpoint, kind, generation)
);

-- Événements rendus aux stations : numérotation contiguë par base.
CREATE TABLE station_events (
    mountpoint  TEXT NOT NULL REFERENCES bases(mountpoint) ON DELETE CASCADE,
    seq         BIGINT NOT NULL,
    at          TIMESTAMPTZ NOT NULL DEFAULT now(),
    type        TEXT NOT NULL,
    severity    TEXT NOT NULL CHECK (severity IN ('info', 'warning', 'critical')),
    message     TEXT NOT NULL,
    data        JSONB NOT NULL DEFAULT '{}'::jsonb,
    PRIMARY KEY (mountpoint, seq)
);
CREATE INDEX station_events_at ON station_events USING BRIN (at);

-- Métadonnées déclarées par la station (document 12).
CREATE TABLE station_metadata (
    mountpoint  TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    doc         JSONB NOT NULL,
    revision    BIGINT NOT NULL DEFAULT 1,
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);

ALTER TABLE stream_qc ADD COLUMN seq BIGINT;

INSERT INTO station_state (mountpoint) SELECT mountpoint FROM bases ON CONFLICT DO NOTHING;

-- Événement suivant d'une base (verrou de ligne : numéros contigus, annulés avec la transaction).
CREATE FUNCTION station_event(mp TEXT, typ TEXT, sev TEXT, msg TEXT, dat JSONB) RETURNS BIGINT
LANGUAGE plpgsql AS $$
DECLARE s BIGINT;
BEGIN
    INSERT INTO station_state (mountpoint) VALUES (mp) ON CONFLICT DO NOTHING;
    UPDATE station_state SET event_seq = event_seq + 1 WHERE mountpoint = mp RETURNING event_seq INTO s;
    INSERT INTO station_events (mountpoint, seq, type, severity, message, data)
        VALUES (mp, s, typ, sev, msg, COALESCE(dat, '{}'::jsonb));
    RETURN s;
END $$;

-- Nouvelle génération (source ou référence).
CREATE FUNCTION station_new_generation(mp TEXT, k TEXT, why TEXT) RETURNS BIGINT
LANGUAGE plpgsql AS $$
DECLARE g BIGINT;
BEGIN
    INSERT INTO station_state (mountpoint) VALUES (mp) ON CONFLICT DO NOTHING;
    IF k = 'source' THEN
        UPDATE station_state SET source_generation = source_generation + 1 WHERE mountpoint = mp
            RETURNING source_generation INTO g;
    ELSE
        UPDATE station_state SET reference_generation = reference_generation + 1 WHERE mountpoint = mp
            RETURNING reference_generation INTO g;
    END IF;
    UPDATE station_generations SET ended_at = now()
        WHERE mountpoint = mp AND kind = k AND ended_at IS NULL;
    INSERT INTO station_generations (mountpoint, kind, generation, reason) VALUES (mp, k, g, why);
    RETURN g;
END $$;

-- Base créée : compteurs.
CREATE FUNCTION station_on_base_insert() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    INSERT INTO station_state (mountpoint) VALUES (NEW.mountpoint) ON CONFLICT DO NOTHING;
    RETURN NEW;
END $$;
CREATE TRIGGER station_base_insert AFTER INSERT ON bases
    FOR EACH ROW EXECUTE FUNCTION station_on_base_insert();

-- Base modifiée : état de modération, référence.
CREATE FUNCTION station_on_base_update() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE g BIGINT; sev TEXT;
BEGIN
    IF NEW.state IS DISTINCT FROM OLD.state THEN
        sev := CASE NEW.state WHEN 'quarantine' THEN 'critical' WHEN 'degraded' THEN 'warning'
                              WHEN 'archived' THEN 'warning' ELSE 'info' END;
        PERFORM station_event(NEW.mountpoint, 'state_changed', sev,
            'état de la base : ' || OLD.state || ' → ' || NEW.state,
            jsonb_build_object('from', OLD.state, 'to', NEW.state,
                               'by', NULLIF(current_setting('hub.actor', true), '')));
    END IF;
    IF (NEW.ref_x, NEW.ref_y, NEW.ref_z, NEW.ref_source)
       IS DISTINCT FROM (OLD.ref_x, OLD.ref_y, OLD.ref_z, OLD.ref_source) THEN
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
CREATE TRIGGER station_base_update AFTER UPDATE ON bases
    FOR EACH ROW EXECUTE FUNCTION station_on_base_update();

-- Session de source (bases locales) : nouvelle génération de source.
CREATE FUNCTION station_on_session() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    IF NEW.kind = 'source' AND NEW.mountpoint IS NOT NULL
       AND EXISTS (SELECT 1 FROM bases WHERE mountpoint = NEW.mountpoint AND origin = 'local') THEN
        PERFORM station_new_generation(NEW.mountpoint, 'source', 'source_connected');
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
CREATE TRIGGER station_session AFTER INSERT ON sessions
    FOR EACH ROW EXECUTE FUNCTION station_on_session();

-- Fenêtre QC : numéro +1 par fenêtre ; pour les bases lues sur un autre caster, la reprise du flux
-- après plus de 60 s de silence ouvre une nouvelle génération de source.
CREATE FUNCTION station_on_qc() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE st station_state%ROWTYPE; org TEXT;
BEGIN
    -- Sondes VBS et autres flux qui ne sont pas des bases : pas de compteurs.
    SELECT origin INTO org FROM bases WHERE mountpoint = NEW.mountpoint;
    IF NOT FOUND THEN
        RETURN NEW;
    END IF;
    INSERT INTO station_state (mountpoint) VALUES (NEW.mountpoint) ON CONFLICT DO NOTHING;
    SELECT * INTO st FROM station_state WHERE mountpoint = NEW.mountpoint FOR UPDATE;
    IF org IS DISTINCT FROM 'local'
       AND (st.last_qc_at IS NULL OR NEW.at - st.last_qc_at > interval '60 seconds') THEN
        PERFORM station_new_generation(NEW.mountpoint, 'source', 'stream_resumed');
    ELSIF org = 'local' AND st.source_generation = 0 THEN
        PERFORM station_new_generation(NEW.mountpoint, 'source', 'first_seen');
    END IF;
    UPDATE station_state SET qc_seq = qc_seq + 1, last_qc_at = NEW.at
        WHERE mountpoint = NEW.mountpoint RETURNING qc_seq INTO NEW.seq;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
CREATE TRIGGER station_qc BEFORE INSERT ON stream_qc
    FOR EACH ROW EXECUTE FUNCTION station_on_qc();

-- Alertes concernant une base.
CREATE FUNCTION station_on_alert() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    IF NEW.mountpoint IS NULL OR NOT EXISTS (SELECT 1 FROM bases WHERE mountpoint = NEW.mountpoint) THEN
        RETURN NEW;
    END IF;
    IF TG_OP = 'INSERT' THEN
        PERFORM station_event(NEW.mountpoint, 'alert_opened', NEW.level, NEW.message,
            jsonb_build_object('alert', NEW.key, 'level', NEW.level));
    ELSIF OLD.resolved_at IS NULL AND NEW.resolved_at IS NOT NULL THEN
        PERFORM station_event(NEW.mountpoint, 'alert_closed', 'info', 'alerte close : ' || NEW.message,
            jsonb_build_object('alert', NEW.key, 'level', NEW.level));
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
CREATE TRIGGER station_alert AFTER INSERT OR UPDATE ON alerts
    FOR EACH ROW EXECUTE FUNCTION station_on_alert();

-- Verdict de l'ajustement réseau.
CREATE FUNCTION station_on_network() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    IF TG_OP = 'INSERT' OR NEW.verdict IS DISTINCT FROM OLD.verdict
       OR NEW.identifiable IS DISTINCT FROM OLD.identifiable THEN
        PERFORM station_event(NEW.mountpoint, 'position_verdict',
            CASE NEW.verdict WHEN 'moved' THEN 'warning' ELSE 'info' END,
            'contrôle réseau : ' || NEW.verdict,
            jsonb_build_object('verdict', NEW.verdict, 'identifiable', NEW.identifiable,
                               'offset_enu_m', jsonb_build_array(round(NEW.de::numeric, 4),
                                   round(NEW.dn::numeric, 4), round(NEW.du::numeric, 4))));
    END IF;
    RETURN NEW;
EXCEPTION WHEN OTHERS THEN
    -- L'API des stations ne doit jamais bloquer le cœur du hub.
    RAISE WARNING 'API des stations (%): %', TG_NAME, SQLERRM;
    RETURN NEW;
END $$;
CREATE TRIGGER station_network AFTER INSERT OR UPDATE ON base_network
    FOR EACH ROW EXECUTE FUNCTION station_on_network();
