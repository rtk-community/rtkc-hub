-- Desired configuration is not an assertion that a public listener exists.
CREATE TABLE public_casters (
 id TEXT PRIMARY KEY,
 domain TEXT NOT NULL UNIQUE,
 plain_port INTEGER NOT NULL UNIQUE CHECK(plain_port BETWEEN 1024 AND 65535),
 tls_port INTEGER NOT NULL CHECK(tls_port BETWEEN 1 AND 65535 AND tls_port <> 80 AND tls_port <> plain_port),
 contact_email TEXT NOT NULL,
 desired_state TEXT NOT NULL DEFAULT 'suspended' CHECK(desired_state IN ('enabled','suspended','absent')),
 observed_state TEXT NOT NULL DEFAULT 'unconfigured' CHECK(observed_state IN ('unconfigured','checking','dns_pending','certificate_pending','serving','suspended','removing','removed','error')),
 revision BIGINT NOT NULL DEFAULT 1 CHECK(revision>0),
 applied_revision BIGINT NOT NULL DEFAULT 0 CHECK(applied_revision>=0 AND applied_revision<=revision),
 certificate_expires_at TIMESTAMPTZ,
 last_error_code TEXT,
 renewal_requested BOOLEAN NOT NULL DEFAULT false,
 created_at TIMESTAMPTZ NOT NULL DEFAULT now(),
 updated_at TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE TABLE public_caster_mountpoints (
 caster_id TEXT NOT NULL REFERENCES public_casters(id) ON DELETE CASCADE,
 mountpoint TEXT NOT NULL REFERENCES bases(mountpoint),
 PRIMARY KEY(caster_id,mountpoint)
);
