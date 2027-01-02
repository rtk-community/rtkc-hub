ALTER TABLE public_casters ADD COLUMN dns_credential_id TEXT REFERENCES dns_credentials(id) ON DELETE RESTRICT;
CREATE INDEX public_casters_dns_credential_idx ON public_casters(dns_credential_id);
