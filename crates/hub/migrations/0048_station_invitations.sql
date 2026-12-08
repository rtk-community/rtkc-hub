-- Operator provisions hashes only; invitation bearer secrets stay in the provisioning pack.
CREATE TABLE station_invitation_batches (
 id TEXT PRIMARY KEY,
 body_sha256 TEXT NOT NULL,
 created_by BIGINT,
 created_at TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE TABLE station_invitations (
 id TEXT PRIMARY KEY,
 batch_id TEXT NOT NULL REFERENCES station_invitation_batches(id),
 station_id TEXT NOT NULL,
 mountpoint TEXT NOT NULL REFERENCES bases(mountpoint),
 secret_sha256 TEXT NOT NULL UNIQUE,
 scopes TEXT[] NOT NULL,
 state TEXT NOT NULL DEFAULT 'issued' CHECK(state IN ('issued','claimed','confirmed','revoked','expired')),
 created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
 expires_at TIMESTAMPTZ NOT NULL,
 revoked_at TIMESTAMPTZ,
 station_pub TEXT,
 token_id TEXT,
 receipt_token TEXT,
 receipt_until TIMESTAMPTZ
);
CREATE UNIQUE INDEX station_invitation_pending_identity ON station_invitations(station_id) WHERE state IN ('issued','claimed');
CREATE INDEX station_invitation_list ON station_invitations(id);
CREATE INDEX station_invitation_expiry ON station_invitations(expires_at) WHERE state IN ('issued','claimed');
