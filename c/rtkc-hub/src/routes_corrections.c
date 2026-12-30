/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <stdlib.h>
#include <time.h>
#include "host.h"
#include "moteurs.h"
#include "vbs_plus_read.h"
#include "vbs.h"
#include "vbs_runtime.h"
#include "bases_absentes.h"
#include "outils_routes.h"
#include "routes.h"
#include "mh_common.h"
#include "corrections.h"

#define CORR_NETWORK \
	"WITH snap AS ( " \
	" SELECT value - ARRAY['rovers','error','error_at'] doc FROM settings WHERE key='caster:virtual' " \
	"), enabled AS (SELECT * FROM ssr_config LIMIT 1), " \
	"src AS (SELECT count(*) n,count(*) FILTER (WHERE st.status='up') ok " \
	" FROM ssr_sources s LEFT JOIN ssr_source_state st ON st.source_id=s.id WHERE s.enabled AND s.kind='ssr'), " \
	"live AS (SELECT DISTINCT mountpoint FROM sessions WHERE ended_at IS NULL AND kind IN ('source','source_fetcher')), " \
	"net AS ( " \
	" SELECT b.mountpoint,l.mountpoint IS NOT NULL heard " \
	" FROM bases b LEFT JOIN live l USING(mountpoint) WHERE b.state<>'archived' AND NOT " MH_BA_SQL_ABSENTE("b") " " \
	"), summary AS ( " \
	" SELECT count(*) n,count(*) FILTER(WHERE heard) rx, " \
	" CASE WHEN count(*) BETWEEN 1 AND 3 THEN array_agg(mountpoint ORDER BY mountpoint) END names FROM net " \
	"), q AS ( " \
	" SELECT net.mountpoint,msg_counts m FROM net JOIN LATERAL " \
	" (SELECT msg_counts FROM stream_qc WHERE mountpoint=net.mountpoint AND at>now()-interval '10 minutes' " \
	" AND at<=now() ORDER BY at DESC LIMIT 1) v ON true WHERE jsonb_typeof(msg_counts)='object' " \
	"), content AS ( " \
	" SELECT mountpoint, EXISTS(SELECT FROM generate_series(1077,1137,10) i WHERE (m->>i::text)~'^[1-9][0-9]*$') seven, " \
	" EXISTS(SELECT FROM generate_series(1074,1134,10) i WHERE (m->>i::text)~'^[1-9][0-9]*$') four, " \
	" NOT (coalesce(m->>'1005','')~'^[1-9][0-9]*$' OR coalesce(m->>'1006','')~'^[1-9][0-9]*$') missing FROM q " \
	"), eligible AS ( " \
	" SELECT item->>'mountpoint' mp FROM snap, LATERAL jsonb_array_elements( " \
	" CASE WHEN jsonb_typeof(doc->'bases')='array' AND doc->'truncated'='false'::jsonb " \
	" THEN doc->'bases' ELSE '[]'::jsonb END) item WHERE item->'near_candidate'='true'::jsonb " \
	") " \
	"SELECT json_build_object( " \
	" 'at',to_char(now() AT TIME ZONE 'UTC','YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), " \
	" 'snapshot',(SELECT doc FROM snap WHERE octet_length(doc::text)<=8388608), " \
	" 'bases',json_build_object('total',summary.n,'received',rx,'silent',summary.n-rx,'names',names), " \
	" 'content',(SELECT CASE WHEN count(*)>0 THEN json_build_object('measured',count(*), " \
	" 'msm7',count(*) FILTER(WHERE seven),'msm4',count(*) FILTER(WHERE four AND NOT seven), " \
	" 'neither',count(*) FILTER(WHERE NOT seven AND NOT four),'no_position',count(*) FILTER(WHERE missing)) END FROM content), " \
	" 'near_content',(SELECT CASE WHEN count(*)>0 THEN json_build_object('measured',count(*), " \
	" 'msm7',count(*) FILTER(WHERE seven),'msm4',count(*) FILTER(WHERE four AND NOT seven), " \
	" 'neither',count(*) FILTER(WHERE NOT seven AND NOT four),'no_position',count(*) FILTER(WHERE missing)) END FROM content WHERE mountpoint IN (SELECT mp FROM eligible)), " \
	" 'providers',json_build_object('count',src.n,'ok',src.ok,'names',null), " \
	" 'ssr',c.enabled,'ginan',c.ginan_enabled,'output',c.output_mountpoint,'regional',c.ginan_mountpoint, " \
	" 'ssr_status',st.status,'age',greatest(0,floor(extract(epoch FROM now()-st.last_combined_at)))::bigint, " \
	" 'computed',to_char(st.last_combined_at AT TIME ZONE 'UTC','YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), " \
	" 'ginan_status',g.status,'ginan_live',g.stream->'live', " \
	" 'ppp',(SELECT count(*) FROM bases WHERE ppp_enabled AND state<>'archived'), " \
	" 'tr_sources',(SELECT json_build_object('count',count(*),'ok',count(l.mountpoint),'names',null) " \
	" FROM (SELECT DISTINCT source_mount FROM transform_rules WHERE enabled) x LEFT JOIN live l ON l.mountpoint=x.source_mount)) " \
	"FROM summary CROSS JOIN src LEFT JOIN enabled c ON true LEFT JOIN ssr_state st ON true LEFT JOIN ginan_state g ON true "

#define CORR_CLIENTS \
	"WITH near_points AS ( " \
	" SELECT name FROM jsonb_to_recordset($2::jsonb) m(name text,type text) WHERE type IN ('near','near4') " \
	" UNION SELECT 'NEAR' WHERE $3::boolean " \
	"), classified AS ( " \
	" SELECT CASE WHEN s.mountpoint='VBSP' THEN 'vbsp' WHEN s.mountpoint=$1 THEN 'vbs' " \
	" WHEN s.mountpoint IN (SELECT output_mountpoint FROM ssr_config UNION SELECT ginan_mountpoint FROM ssr_config) THEN 'ssr' " \
	" WHEN s.mountpoint IN (SELECT target_mount FROM transform_rules) THEN 'tr' " \
	" WHEN s.mountpoint IN (SELECT name FROM near_points) THEN 'near' " \
	" WHEN s.mountpoint IN (SELECT mountpoint FROM bases WHERE state<>'archived') THEN 'dir' ELSE 'other' END k, " \
	" s.mountpoint, s.vbs_active, CASE WHEN d.at BETWEEN now()-interval '60 seconds' AND now()+interval '5 seconds' " \
	" THEN r.last_quality END q, r.last_diff_age a " \
	" FROM sessions s LEFT JOIN rover_sessions r ON s.id=r.session_id " \
	" LEFT JOIN rover_derniere_position d ON s.id=d.session_id WHERE s.kind='client' AND s.ended_at IS NULL " \
	"), groups AS ( " \
	" SELECT k,json_build_object('total',count(*),'fixed',count(*) FILTER(WHERE q=4), " \
	" 'float',count(*) FILTER(WHERE q=5),'other',count(*) FILTER(WHERE q NOT IN (4,5)), " \
	" 'unknown',count(*) FILTER(WHERE q IS NULL), " \
	" 'fallback',CASE WHEN k='vbs' THEN count(*) FILTER(WHERE vbs_active IS NOT TRUE) END, " \
	" 'age_median_s',round((percentile_cont(0.5) WITHIN GROUP (ORDER BY a) " \
	" FILTER(WHERE q IS NOT NULL AND a>=0 AND a<'Infinity'::float8))::numeric,1)) results, " \
	" count(DISTINCT mountpoint) requested FROM classified GROUP BY k " \
	") " \
	"SELECT json_build_object('groups',(SELECT json_object_agg(k,results) FROM groups), " \
	" 'requested',coalesce((SELECT requested FROM groups WHERE k='dir'),0)) "

/* Relevé du trafic arrêté depuis 5 minutes : on ne sait pas si la règle publie, son état est « ancien ». */
#define CORR_OUTPUTS \
	"WITH points AS ( " \
	" SELECT 'tr' k,target_mount mp,status,status_at FROM transform_rules WHERE enabled " \
	" UNION ALL SELECT 'ssr',output_mountpoint,NULL,NULL FROM ssr_config WHERE enabled " \
	" UNION ALL SELECT 'ssr',ginan_mountpoint,NULL,NULL FROM ssr_config WHERE ginan_enabled " \
	"), minutes AS ( " \
	" SELECT minute FROM traffic_minutes WHERE minute>=now()-interval '24 hours' " \
	"), first_seen AS ( " \
	" SELECT mp,min(t.minute) first FROM points JOIN traffic t ON t.mountpoint=mp " \
	" JOIN minutes USING(minute) GROUP BY mp " \
	"), samples AS ( " \
	" SELECT mp,m.minute,coalesce(t.rx_bytes,0)=0 cut, " \
	" lag(coalesce(t.rx_bytes,0)=0,1,false) OVER(PARTITION BY mp ORDER BY m.minute) previous " \
	" FROM first_seen f JOIN minutes m ON m.minute>=f.first " \
	" LEFT JOIN traffic t ON t.mountpoint=f.mp AND t.minute=m.minute " \
	"), cuts AS ( " \
	" SELECT k,json_build_object('covered_s',count(*)*60,'count',count(*) FILTER(WHERE cut AND NOT previous), " \
	" 'seconds',count(*) FILTER(WHERE cut)*60) stats FROM samples JOIN points USING(mp) GROUP BY k " \
	"), last_two AS (SELECT minute FROM minutes WHERE minute<date_trunc('minute',now()) ORDER BY minute DESC LIMIT 2), " \
	" rules AS ( " \
	" SELECT CASE WHEN status LIKE 'règles%' THEN 'tr_rules' WHEN status LIKE 'en attente%' THEN 'tr_waiting' " \
	" WHEN status<>'' AND status NOT LIKE 'actif%' THEN 'tr_error' " \
	" WHEN coalesce(status,'')='' OR status_at IS NULL OR status_at<now()-interval '180 seconds' " \
	" OR coalesce((SELECT max(minute) FROM minutes)<now()-interval '5 minutes',true) THEN 'tr_stale' " \
	" WHEN (SELECT count(*) FROM last_two m LEFT JOIN traffic t ON t.mountpoint=mp AND t.minute=m.minute " \
	" WHERE coalesce(t.rx_bytes,0)=0)=2 " \
	" AND (SELECT max(started_at) FROM sessions WHERE mountpoint=mp AND kind IN ('source','source_fetcher')) " \
	" <=(SELECT min(minute) FROM last_two) THEN 'tr_no_output' ELSE 'ok' END cause " \
	" FROM points WHERE k='tr' " \
	") " \
	"SELECT json_build_object('cuts',(SELECT json_object_agg(k,stats) FROM cuts), " \
	" 'tr',(SELECT json_object_agg(cause,n) FROM (SELECT cause,count(*) n FROM rules GROUP BY cause) t)) "

static json_t *read_summary(PGresult *r)
{
	json_t *doc = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r,0,0))
		doc = json_loadb(PQgetvalue(r,0,0),(size_t)PQgetlength(r,0,0),JSON_REJECT_DUPLICATES,nullptr);
	PQclear(r);
	return doc;
}

static json_t *report(mh_db *db, const mh_config *cfg, bool privileged)
{
	mh_corr_input in = {.privileged=privileged,.vbs_mount=cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS"};
	in.net = read_summary(mh_q(db,CORR_NETWORK,0,nullptr,nullptr));
	if (!in.net)
		return nullptr;
	json_t *s = json_object_get(in.net,"snapshot");
	json_t *mp = mh_corr_mounts(s);
	char *points = json_dumps(mp,JSON_COMPACT);
	json_decref(mp);
	const char *v[] = {in.vbs_mount,points,json_is_array(json_object_get(s,"mountpoints")) ? "false" : "true"};
	if (points)
		in.clients = read_summary(mh_q(db,CORR_CLIENTS,3,v,nullptr));
	free(points);
	in.traffic = read_summary(mh_q(db,CORR_OUTPUTS,0,nullptr,nullptr));
	in.vbs = mh_vbs_actif(db,cfg);
	mh_vbs_views views = {0};
	char err[256];
	bool valid = in.clients && in.traffic &&
		(!in.vbs || !mh_vbs_bases(db,cfg,&views,err,sizeof err));
	for (size_t i = 0; i < views.n; ++i)
		in.included += views.v[i].included;
	mh_vbs_views_free(&views);
	struct timespec ts;
	timespec_get(&ts,TIME_UTC);
	in.now_ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	double now = (double)in.now_ms / 1000.0;
	const char *dir = cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
	if (in.vbs)
		in.runtime = mh_vbs_runtime(true,mh_vbs_bin_ok(cfg),cfg->vbsd_etat,dir,now);
	const char *state = getenv("MH_VBS_PLUS_STATE");
	if (!state || !*state)
		state = getenv("VBS_PLUS_DIRECT_STATE");
	in.snapshot_ms = mh_virtual_time_ms(s);
	mh_engine_inputs inputs = {.virtuals=s,.virtuals_ms=in.snapshot_ms,.now_ms=in.now_ms};
	if (privileged) {
		inputs.desired = mh_engine_load(getenv("MH_VBS_PLUS_CONFIG"));
		inputs.observed = mh_vbs_plus_read(state && *state ? state : "/var/lib/vbs-direct/state.json",now,-1,0,0);
		mh_vbs_plus_effective(inputs.desired,inputs.observed);
	}
	json_t *engines = mh_engines(&inputs);
	in.near = mh_engine_get(engines,"near");
	in.plus = mh_engine_get(engines,"vbs-plus");
	json_t *doc = valid && engines ? mh_corr_report(&in) : nullptr;
	json_decref(engines);
	json_decref(inputs.desired);
	json_decref(inputs.observed);
	json_decref(in.runtime);
	json_decref(in.net);
	json_decref(in.traffic);
	json_decref(in.clients);
	return doc;
}

void mh_h_c_seul_corrections(mh_ctx *c)
{
	mh_resp_header(&c->resp,"cache-control","no-store");
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (!mh_auth_user(c,db,&u)) {
		if (mh_staff(c,&u)) {
			json_t *doc = report(db,&c->app->cfg,u.role >= MH_ROLE_OPERATOR);
			size_t size = doc ? json_dumpb(doc,nullptr,0,JSON_COMPACT) : 0;
			if (size && size <= 16384)
				mh_resp_json(c,200,doc);
			else {
				json_decref(doc);
				mh_api_error(c,MH_E_INTERNAL,nullptr,nullptr,0);
			}
		}
		mh_user_free(&u);
	}
	mh_db_release(c->app->db,db);
}
