-- Repère des coordonnées de référence et levé absolu des bases.
--
-- ref_frame : repère des coordonnées déclarées (ETRF2000 pour RGF93 v2b / ETRS89, ITRF2020).
-- NULL = repère du réseau (variable REF_FRAME, ETRF2000 par défaut). Les solutions PPP (IGS20 ≈
-- ITRF2020) sont exprimées dans ce repère avant toute comparaison : sans cela, une base ETRF2000
-- paraît déplacée d'environ un mètre en 2026.
ALTER TABLE bases ADD COLUMN ref_frame TEXT;

-- Antenne réelle (nom ANTEX) quand le flux déclare ADVNULLANTENNA ou un nom faux, et hauteur de
-- l'ARP au-dessus du repère (m). Servent aux calculs seulement : le flux n'est pas modifié.
ALTER TABLE bases ADD COLUMN antenna_real TEXT;
ALTER TABLE bases ADD COLUMN arp_height_m DOUBLE PRECISION;

-- Levé absolu : enregistrement du flux puis PPP statique avec les produits IGS précis.
CREATE TABLE abs_surveys (
    id              BIGSERIAL PRIMARY KEY,
    mountpoint      TEXT NOT NULL,
    created_by      TEXT,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    starts_at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    ends_at         TIMESTAMPTZ NOT NULL,
    -- recording → waiting_products → computing → done (rapid) → done (final) ; failed ; cancelled
    status          TEXT NOT NULL DEFAULT 'recording',
    detail          TEXT,
    file            TEXT,
    bytes           BIGINT NOT NULL DEFAULT 0,
    epochs          BIGINT NOT NULL DEFAULT 0,
    antenna         TEXT,
    arp_height_m    DOUBLE PRECISION,
    products        TEXT,           -- 'rapid' ou 'final' (produits du dernier calcul)
    product_files   JSONB,
    next_try_at     TIMESTAMPTZ,
    -- Résultat : ITRF2020 à l'époque moyenne, ETRF2000 (RGF93 v2b), ARP et centre de phase L1.
    result          JSONB,
    computed_at     TIMESTAMPTZ,
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX abs_surveys_mp ON abs_surveys (mountpoint, created_at DESC);

-- Antenne retenue par le hub : l'antenne réelle déclarée dans le back-office passe avant tout
-- (Centipède diffuse ADVNULLANTENNA), puis la règle du document 12.
CREATE OR REPLACE FUNCTION base_antenna(mp TEXT, rcv JSONB) RETURNS TEXT LANGUAGE sql STABLE AS $$
    SELECT COALESCE(
        (SELECT NULLIF(btrim(b.antenna_real), '') FROM bases b WHERE b.mountpoint = mp),
        CASE
        WHEN COALESCE(split_part(upper(btrim(rcv->>'antenna')), ' ', 1), '') NOT IN ('', 'ADVNULLANTENNA', 'NONE')
            THEN rcv->>'antenna'
        ELSE COALESCE(
            (SELECT rpad(btrim(m.doc->'antenna'->>'igs_type'), 16)
                    || lpad(COALESCE(NULLIF(btrim(m.doc->'antenna'->>'radome'), ''), 'NONE'), 4)
               FROM station_metadata m
              WHERE m.mountpoint = mp AND btrim(COALESCE(m.doc->'antenna'->>'igs_type', '')) <> ''),
            rcv->>'antenna')
        END)
$$;
