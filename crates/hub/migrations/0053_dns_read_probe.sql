ALTER TABLE dns_credentials ADD COLUMN checked_at timestamptz;
ALTER TABLE dns_credentials ADD COLUMN check_started_at timestamptz;
ALTER TABLE dns_credentials ADD COLUMN check_result text;
ALTER TABLE dns_credentials ADD COLUMN check_ticket text;
