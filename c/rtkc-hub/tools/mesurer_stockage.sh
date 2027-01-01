# Campagne séparée des cas de bord. La grappe, le port et les données viennent de l’essai QC.
# Le schéma reste celui du produit. Une heure fermée n’est comptée qu’une fois.
echo "== Mesures par base et par jour sur une copie jetable"
git -C "$ICI" rev-parse HEAD
sql -c "SELECT version(),current_setting('TimeZone'),current_setting('block_size')"
sql <<SQL
INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite)
SELECT 'Q' || b, '$REF+00'::timestamptz - make_interval(mins => k), 60,
       (SELECT jsonb_agg(jsonb_build_object('sv','G'||i,'az', (k+i*30)%360, 'el', (i*7+k)%90,
            'cnr',jsonb_build_object('1C',32+(i+k)%14,'2W',30+(i+b+k)%12),
            'slips',((i+k)%97=0)::int) ORDER BY i) FROM generate_series(1,12) i),
       jsonb_build_object('cadence_s', 1+(k%7)*0.001, 'jitter_s', (k%20)*0.01,
             'bursts',55+k%6,'pattern_share',0.95,
             'sigqc', jsonb_build_object('mp_rms_sys_m',jsonb_build_object('G',0.1+(k%6)*0.01),
                    'phases',120,'slips',k%2,'observed',98,'expected',100))
  FROM generate_series($JOURS*1440,1,-1) k, generate_series(1,$BASES) b;
CREATE TEMP TABLE controle AS SELECT mountpoint, date_trunc('hour',at) AS heure,
    count(*) AS n,sum(bytes) AS volume,sum(frames) AS trames,round(avg(score)) AS note
    FROM stream_qc GROUP BY 1,2;
CREATE TABLE temoin_qc AS TABLE controle;
CREATE TABLE temoin_ciel AS SELECT mountpoint,date_trunc('hour',at) AS heure, count(*) AS n,
    sum((suite->'sigqc'->>'observed')::int) AS obs, sum((suite->'sigqc'->>'slips')::int) AS sauts
    FROM stream_sky GROUP BY 1,2;
CREATE TABLE dernier_ciel AS SELECT DISTINCT ON (mountpoint) * FROM stream_sky ORDER BY mountpoint,at DESC;
SQL
taille() {
  local table=$1
  sql -c "VACUUM FULL $table" -c "ANALYZE $table"
  sql -c "SELECT '$table', count(*), min(at), max(at), coalesce((SELECT sum(pg_total_relation_size(relid)) FROM pg_partition_tree('$table') WHERE isleaf), pg_total_relation_size('$table')),
           round(coalesce((SELECT sum(pg_total_relation_size(relid)) FROM pg_partition_tree('$table') WHERE isleaf), pg_total_relation_size('$table'))::numeric / ($BASES * $JOURS * 1048576),5) FROM $table"
}
echo "table|lignes|début|fin|octets|Mio/base/jour"
taille stream_qc
taille stream_sky
# Interrompre la commande quand une ligne ancienne l’empêche de finir.
ligne=$(sql -c "SELECT min(id) FROM stream_sky WHERE at < $COUPE")
empreinte() { sql -c "SELECT md5(string_agg(md5(s::text),'' ORDER BY id)) FROM stream_sky s"; }
temoin=$(empreinte)
sql -c "BEGIN" -c "SELECT id FROM stream_sky WHERE id=$ligne FOR UPDATE" -c "SELECT pg_sleep(110)" -c "COMMIT" >/dev/null 2>&1 &
teneur=$!
for _ in $(seq 1 100); do
  [ "$(sql -c "SELECT count(*) FROM pg_stat_activity WHERE query='SELECT pg_sleep(110)' AND state='active'")" = 1 ] && break
  sleep 0.1
done
SKY_DETAIL_DAYS=2 "$HUBCTL" purge >"$T/coupe.out" 2>&1 &
purge=$!
attente=0
for _ in $(seq 1 300); do
  attente=$(sql -c "SELECT count(*) FROM pg_stat_activity WHERE query LIKE 'WITH ciel%' AND wait_event_type='Lock'")
  if [ "$attente" = 1 ] || ! kill -0 "$purge" 2>/dev/null; then break; fi
  sleep 0.1
done
sql -c "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE query LIKE 'WITH ciel%' AND wait_event_type='Lock'" >/dev/null
rc=0
wait "$purge" || rc=$?
sql -c "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE query='SELECT pg_sleep(110)'" >/dev/null
wait "$teneur" 2>/dev/null || true
[ "$attente" = 1 ] && [ "$rc" != 0 ] && [ "$(empreinte)" = "$temoin" ] || { echo "Arrêt et retour arrière non prouvés"; exit 1; }
echo "Coupure du résumé du ciel en cours de transaction, aucune modification."
SKY_DETAIL_DAYS=2 QC_DETAIL_DAYS=2 "$HUBCTL" purge
taille stream_qc
taille stream_sky
sql <<SQL
DO \$\$
BEGIN
 IF EXISTS (SELECT * FROM dernier_ciel EXCEPT SELECT * FROM stream_sky)
   OR EXISTS (SELECT * FROM temoin_qc EXCEPT SELECT mountpoint,date_trunc('hour',at),
     sum(coalesce((health_detail#>>'{resume_horaire_hub,lignes}')::int,1)),sum(bytes),sum(frames),round(avg(score))
     FROM stream_qc GROUP BY 1,2)
   OR EXISTS (SELECT * FROM temoin_ciel EXCEPT SELECT mountpoint,date_trunc('hour',at),count(*),
     sum((x->'sigqc'->>'observed')::int),sum((x->'sigqc'->>'slips')::int)
     FROM stream_sky, LATERAL jsonb_array_elements(coalesce(suite->'resume_horaire_hub',jsonb_build_array(suite))) x
     GROUP BY 1,2)
   OR EXISTS (SELECT 1 FROM stream_sky WHERE at < $COUPE GROUP BY mountpoint,date_trunc('hour',at) HAVING count(*)<>1)
   OR EXISTS (SELECT 1 FROM stream_sky WHERE at >= $COUPE AND suite ? 'resume_horaire_hub')
   THEN RAISE EXCEPTION 'Une heure ou un dernier instantané diffère'; END IF;
END \$\$;
SELECT 'Heures résumées',count(*),sum(jsonb_array_length(suite->'resume_horaire_hub')) FROM stream_sky
 WHERE suite ? 'resume_horaire_hub';
SQL
apres=$(empreinte)
SKY_DETAIL_DAYS=2 QC_DETAIL_DAYS=2 "$HUBCTL" purge
[ "$(empreinte)" = "$apres" ]
echo "Seconde purge identique. Totaux par heure et derniers instantanés conservés."
