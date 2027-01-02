-- Rapports d'erreur remontés au hub pour correction (document 15) : erreurs du hub lui-même et
-- rapports des stations, des rovers et des applications, regroupés par empreinte et par heure.
CREATE TABLE error_reports (
    id              BIGSERIAL PRIMARY KEY,
    origin          TEXT NOT NULL CHECK (origin IN ('hub', 'station', 'rover', 'app')),
    reporter        TEXT NOT NULL,
    software        TEXT NOT NULL DEFAULT '',
    version         TEXT NOT NULL DEFAULT '',
    platform        TEXT NOT NULL DEFAULT '',
    level           TEXT NOT NULL CHECK (level IN ('error', 'warning')),
    code            TEXT NOT NULL DEFAULT '',
    message         TEXT NOT NULL,
    context         JSONB NOT NULL DEFAULT '{}',
    fingerprint     TEXT NOT NULL,
    hour            TIMESTAMPTZ NOT NULL,
    count           INTEGER NOT NULL DEFAULT 1,
    first_at        TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_at         TIMESTAMPTZ NOT NULL DEFAULT now(),
    last_report_id  UUID,
    UNIQUE (origin, reporter, fingerprint, hour)
);
CREATE INDEX error_reports_fp ON error_reports(fingerprint, last_at DESC);
CREATE INDEX error_reports_last ON error_reports USING BRIN (last_at);

-- Suivi d'un groupe de rapports par l'équipe (une ligne par empreinte).
CREATE TABLE error_report_status (
    fingerprint  TEXT PRIMARY KEY,
    status       TEXT NOT NULL CHECK (status IN ('open', 'acknowledged', 'fixed', 'ignored')),
    note         TEXT NOT NULL DEFAULT '',
    updated_by   BIGINT REFERENCES users(id) ON DELETE SET NULL,
    updated_at   TIMESTAMPTZ NOT NULL DEFAULT now()
);
