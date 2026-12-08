-- Serveur (matériel, système, réseau, conteneurs) : relevés de l'agent hub-host toutes les 30 s.
CREATE TABLE host_metrics (
    id              BIGSERIAL PRIMARY KEY,
    at              TIMESTAMPTZ NOT NULL DEFAULT now(),
    cpu_pct         DOUBLE PRECISION,
    load_1          DOUBLE PRECISION,
    temp_c          DOUBLE PRECISION,
    mem_used_pct    DOUBLE PRECISION,
    swap_used_pct   DOUBLE PRECISION,
    disk_used_pct   DOUBLE PRECISION,
    net_rx_bps      DOUBLE PRECISION,
    net_tx_bps      DOUBLE PRECISION,
    throttled       BOOLEAN,
    -- Détail : conteneurs (cpu, mémoire), interfaces, disques, base de données.
    data            JSONB NOT NULL DEFAULT '{}'::jsonb
);
CREATE INDEX host_metrics_at ON host_metrics USING BRIN (at);

-- Dernier état complet (inventaire, mises à jour disponibles, demandes d'action).
CREATE TABLE host_state (
    id              INTEGER PRIMARY KEY CHECK (id = 1),
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    inventory       JSONB NOT NULL DEFAULT '{}'::jsonb,
    updates         JSONB NOT NULL DEFAULT '{}'::jsonb,
    -- Demande d'action de l'opérateur (upgrade | reboot | prune) exécutée par l'hôte.
    request         TEXT,
    requested_by    TEXT,
    requested_at    TIMESTAMPTZ,
    -- Transmise à l'agent (une seule fois) ; close par le résultat de l'hôte.
    request_sent_at TIMESTAMPTZ,
    last_action     JSONB
);
INSERT INTO host_state (id) VALUES (1);
