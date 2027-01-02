-- Tunnel WireGuard entre les bases (RTKBase) et le caster.
CREATE TABLE vpn_peers (
    mountpoint      TEXT PRIMARY KEY REFERENCES bases(mountpoint) ON DELETE CASCADE,
    address         TEXT NOT NULL UNIQUE,
    public_key      TEXT NOT NULL,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);
-- Une base « VPN obligatoire » ne peut pousser son flux que depuis le tunnel.
ALTER TABLE bases ADD COLUMN vpn_required BOOLEAN NOT NULL DEFAULT false;
