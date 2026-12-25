-- psql -X -v ON_ERROR_STOP=1 -f tests/station_position.sql (base éphémère)
BEGIN;
CREATE SCHEMA essai_station;
SET LOCAL search_path = essai_station,pg_catalog;
CREATE TABLE bases (mountpoint text, ref_x float8, ref_y float8, ref_z float8,
    ref_source text, ref_point text, ref_frame text, arp_height_m float8, state text);
CREATE TABLE base_rtk_links (mountpoint text, reference text, updated_at timestamptz, at timestamptz,
    status text, de float8, dn float8, du float8);
CREATE TABLE base_network (mountpoint text, verdict text, identifiable bool, de float8, dn float8, du float8);
CREATE TABLE logged (kind text, data jsonb);
CREATE FUNCTION station_event(text,text,text,text,jsonb) RETURNS bigint LANGUAGE plpgsql AS $$
BEGIN INSERT INTO logged VALUES ($2,$5); RETURN 1; END $$;
CREATE FUNCTION station_new_generation(text,text,text) RETURNS bigint LANGUAGE sql AS $$SELECT 2::bigint$$;
\ir ../../../crates/hub/migrations/0195_station_position.sql
CREATE TRIGGER position AFTER UPDATE ON bases FOR EACH ROW EXECUTE FUNCTION station_on_base_update();
CREATE TRIGGER verdict AFTER INSERT OR UPDATE ON base_network FOR EACH ROW EXECUTE FUNCTION station_on_network();
INSERT INTO bases VALUES ('T',6378137,0,0,'manual','arp','ITRF2020',0,'active');
SET LOCAL hub.actor='test';
UPDATE bases SET ref_x=ref_x+3,ref_y=1,ref_z=2;
INSERT INTO base_rtk_links SELECT 'T',n,now(),now()-age,'fixed',1,0,0 FROM
 (VALUES ('A',interval '1 second'), ('A',interval '2 seconds'), ('B',interval '3 seconds'),
 ('C',interval '11 minutes'), ('D',interval '-1 minute'), ('E',NULL)) AS x(n,age);
INSERT INTO base_network VALUES ('T','moved',true,1,0,0);
UPDATE base_network SET de=2;
DO $$
BEGIN
 ASSERT (SELECT count(*) FROM logged)=2;
 ASSERT (SELECT data @> '{"reference_generation":2,"source":"manual","by":"test","offset_enu_m":[1,2,3]}' FROM logged WHERE kind='reference_changed');
 ASSERT (SELECT data @> '{"method":"network","neighbours":2,"identifiable":true,"verdict":"moved"}' AND abs(extract(epoch FROM (data->>'measured_at_utc')::timestamptz - now()) + 1) < 0.002 FROM logged WHERE kind='position_verdict');
END $$;
TRUNCATE base_rtk_links;
UPDATE base_network SET verdict='ok';
UPDATE bases SET ref_frame='ETRF2000', ref_z=42;
DO $$
BEGIN
 ASSERT (SELECT count(*) FROM logged WHERE kind='position_verdict' AND NOT data ? 'measured_at_utc' AND NOT data ? 'neighbours')=1;
 ASSERT (SELECT count(*) FROM logged WHERE kind='reference_changed' AND NOT data ? 'offset_enu_m')=1;
END $$;
ROLLBACK;
