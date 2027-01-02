CREATE TABLE dns_credentials (
 id TEXT PRIMARY KEY,
 provider TEXT NOT NULL CHECK(provider IN ('cloudflare','ovh')),
 zone TEXT NOT NULL,
 sealed TEXT NOT NULL,
 revision BIGINT NOT NULL DEFAULT 1 CHECK(revision>0),
 created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
 UNIQUE(provider,zone)
);
