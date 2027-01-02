/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <string.h>
#include "outils_routes.h"
#include "positions.h"
#include "query.h"
#include "routes.h"
#include "rtk.h"

#define OBSERVATIONS \
	"WITH clients AS (SELECT mountpoint,count(*) n FROM sessions WHERE kind='client' AND ended_at IS NULL GROUP BY mountpoint), " \
	"sample AS ( " \
	" SELECT b.mountpoint,b.state base_state,w.since,b.last_seen_at,b.rtk_enabled neighbours_on,b.ppp_enabled satellite_on, " \
	" coalesce(a.n,0) rovers, w.verdict,w.confidence,w.updated_at>=now()-interval '10 minutes' recent, " \
	" b.ref_x IS NOT NULL AND b.ref_y IS NOT NULL AND b.ref_z IS NOT NULL reference, " \
	" w.evidence->'ppp_n' solutions,w.evidence->'ppp_off_ratio' ratio, " \
	" CASE w.evidence->>'pos_source' WHEN 'réseau' THEN 'network' WHEN 'rtk' THEN 'rtk' WHEN 'ppp' THEN 'ppp' END source, " \
	" w.evidence->'ppp_dh_med' horizontal_m,w.evidence->'ppp_du_med' up_m, " \
	" CASE WHEN p.fixed AND p.at>now()-interval '10 minutes' AND p.at<=now() THEN sqrt(p.de*p.de+p.dn*p.dn) END ppp_horizontal_m, " \
	" CASE WHEN r.fixed AND r.at>now()-interval '10 minutes' AND r.at<=now() THEN sqrt(r.de*r.de+r.dn*r.dn) END rtk_horizontal_m, " \
	" CASE WHEN p.sigma_e>=0 AND p.sigma_n>=0 THEN sqrt(p.sigma_e*p.sigma_e+p.sigma_n*p.sigma_n) END ppp_sigma_h, " \
	" CASE WHEN r.sigma_u>=0 THEN r.sigma_u END rtk_sigma_u, " \
	" p.status ppp,r.status rtk,r.status='no_reference' AND r.detail='" MH_RTK_SAME_SITE "' same_site, " \
	" p.fixed AND p.at>now()-interval '10 minutes' AND p.at<=now() ppp_live, " \
	" r.fixed AND r.at>now()-interval '10 minutes' AND r.at<=now() rtk_live, " \
	" p.detail LIKE 'aucune correction SSR reçue sur %' OR NOT EXISTS " \
	" (SELECT 1 FROM sessions s JOIN ssr_config c ON s.mountpoint=coalesce(nullif(c.ppp_mountpoint,''),c.output_mountpoint) " \
	" WHERE s.kind IN ('source','source_fetcher') AND s.ended_at IS NULL) no_ssr, " \
	" strpos(lower(b.mountpoint),lower($1))>0 matches, " \
	" CASE w.evidence->>'pos_source' WHEN 'rtk' THEN r.at WHEN 'ppp' THEN p.at WHEN 'réseau' THEN n.updated_at END measured_at, " \
	" CASE w.evidence->>'pos_source' WHEN 'rtk' THEN r.de WHEN 'ppp' THEN p.de WHEN 'réseau' THEN n.de END de, " \
	" CASE w.evidence->>'pos_source' WHEN 'rtk' THEN r.dn WHEN 'ppp' THEN p.dn WHEN 'réseau' THEN n.dn END dn, " \
	" CASE w.evidence->>'pos_source' WHEN 'rtk' THEN r.du WHEN 'ppp' THEN p.du WHEN 'réseau' THEN n.du END du " \
	" FROM bases b LEFT JOIN base_watch w USING(mountpoint) LEFT JOIN base_ppp_state p USING(mountpoint) " \
	" LEFT JOIN base_rtk_state r USING(mountpoint) LEFT JOIN base_network n USING(mountpoint) " \
	" LEFT JOIN clients a USING(mountpoint) WHERE b.state IN ('active','degraded','quarantine') " \
	") " \
	"SELECT row_to_json(s),s.measured_at>now()-interval '10 minutes' AND s.measured_at<=now() AND " \
	" CASE source WHEN 'rtk' THEN rtk_live WHEN 'ppp' THEN ppp_live ELSE source='network' END " \
	"FROM sample s ORDER BY mountpoint LIMIT 100002 "

static bool flag(json_t *row, const char *k)
{
	return json_is_true(json_object_get(row,k));
}

static int state_id(const char *state)
{
	if (!state)
		return -1;
	if (!strcmp(state,"attention"))
		return MH_POS_STATES;
	for (int i = 0; i < MH_POS_STATES; ++i)
		if (!strcmp(state,mh_pos_names[i]))
			return i;
	return -2;
}

static json_t *positions(mh_db *db, const char *search, int filter, int limit, int offset, bool points)
{
	PGresult *cfg = mh_q(db,"SELECT json_build_object('generated_at',now(),'threshold_m',move_warn_m,"
		"'watch',json_build_object('enabled',enabled,'demote_on_move',auto_degrade AND "
		"EXISTS(SELECT FROM base_rules WHERE code='deplacee' AND enabled)),"
		"'mass_move',EXISTS(SELECT FROM alerts WHERE key='fleet:position' AND resolved_at IS NULL),"
		"'rtk_neighbours',(SELECT rtk_neighbours FROM ssr_config LIMIT 1),"
		"'ssr_age_s',(SELECT min(ssr_age_s) FROM base_ppp_state WHERE fixed AND at>now()-interval '10 minutes' "
		"AND at<=now() AND ssr_age_s>=0 AND ssr_age_s<'Infinity'::float8),"
		"'rtk_max_km',(SELECT rtk_max_km FROM ssr_config LIMIT 1)) FROM watch_config WHERE id=1",0,nullptr,nullptr);
	json_t *doc = mh_db_ok(cfg) && PQntuples(cfg)==1 ? json_loads(PQgetvalue(cfg,0,0),0,nullptr) : nullptr;
	PQclear(cfg);
	if (!doc)
		return nullptr;
	bool enabled = flag(json_object_get(doc,"watch"),"enabled");
	double threshold = json_number_value(json_object_get(doc,"threshold_m"));
	const char *v[] = {search};
	PGresult *rows = mh_q(db,OBSERVATIONS,1,v,nullptr);
	if (!mh_db_ok(rows) || PQntuples(rows) > 100001) {
		PQclear(rows);
		json_decref(doc);
		return nullptr;
	}
	int n = PQntuples(rows), nr = 0, np = 0, obs_r = 0, obs_p = 0, alerts = 0, dots = 0;
	int totals[MH_POS_STATES] = {0}, selected = 0;
	json_t *buckets[MH_POS_STATES] = {0}, *plot[2] = {json_array(),json_array()};
	for (int i=0; i<MH_POS_STATES; ++i)
		buckets[i] = json_array();
	bool ok = true;
	for (int i=0; i<n; ++i) {
		json_t *row = json_loads(PQgetvalue(rows,i,0),0,nullptr);
		if (!row) {
			ok = false;
			break;
		}
		json_object_set_new(row,"measured",json_boolean(mh_db_bool(rows,i,1)));
		if (!json_is_string(json_object_get(row,"source"))) {
			json_object_set_new(row,"horizontal_m",json_null());
			json_object_set_new(row,"up_m",json_null());
		}
		mh_pos_verdict result = mh_position(row,threshold,enabled);
		int k = (int)result.state;
		++totals[k];
		alerts += result.check_1005;
		nr += flag(row,"neighbours_on");
		np += flag(row,"satellite_on");
		obs_r += flag(row,"neighbours_on") && flag(row,"rtk_live");
		obs_p += flag(row,"satellite_on") && flag(row,"ppp_live");
		if ((k == MH_MOVED || k == MH_IN_PLACE) && json_is_number(json_object_get(row,"de")) &&
		    json_is_number(json_object_get(row,"dn"))) {
			++dots;
			json_t *a = plot[k == MH_MOVED ? 0 : 1];
			if (points && json_array_size(a)<1500)
				ok &= !json_array_append_new(a,json_pack("[OOOOs]",json_object_get(row,"mountpoint"),
					json_object_get(row,"de"),json_object_get(row,"dn"),json_object_get(row,"du"),mh_pos_names[k]));
		}
		bool chosen = filter == -1 || filter == k || (filter == MH_POS_STATES && (k <= MH_PENDING || result.check_1005));
		if (chosen && flag(row,"matches")) {
			++selected;
			if (json_array_size(buckets[k]) < (size_t)(offset+limit)) {
				const char *hidden[] = {"matches","confidence","verdict","reference","recent","solutions","ratio",
					"measured","no_ssr","ppp","rtk","rtk_live","ppp_live"};
				for (size_t j=0; j<sizeof hidden / sizeof *hidden; ++j)
					json_object_del(row,hidden[j]);
				json_object_set_new(row,"state",json_string(mh_pos_names[k]));
				json_object_set_new(row,"reason",result.reason ? json_string(result.reason) : json_null());
				json_object_set_new(row,"check_1005",json_boolean(result.check_1005));
				ok &= !json_array_append(buckets[k],row);
			}
		}
		json_decref(row);
	}
	PQclear(rows);
	json_t *items = json_array(), *tot = json_pack("{s:i}","all",n);
	size_t skip = (size_t)offset;
	for (int k=0; k<MH_POS_STATES; ++k) {
		ok &= !json_object_set_new(tot,mh_pos_names[k],json_integer(totals[k]));
		size_t j;
		json_t *row;
		json_array_foreach(buckets[k],j,row) {
			if (skip)
				--skip;
			else if (json_array_size(items)<(size_t)limit)
				ok &= !json_array_append(items,row);
		}
		json_decref(buckets[k]);
	}
	for (size_t j=0; j<json_array_size(plot[1]) && json_array_size(plot[0])<1500; ++j)
		ok &= !json_array_append(plot[0],json_array_get(plot[1],j));
	json_decref(plot[1]);
	json_t *out = json_pack("{s:o,s:i,s:i,s:i,s:o,s:i,s:o,s:i,s:{s:{s:i,s:i},s:{s:i,s:i}}}",
		"items",items,"items_total",selected,"limit",limit,"offset",offset,"points",plot[0],"points_total",dots,
		"totals",tot,"check_1005",alerts,"methods","neighbours","requested",nr,"observed",obs_r,
		"satellite","requested",np,"observed",obs_p);
	if (!ok || json_object_update(doc,out)) {
		json_decref(doc);
		doc = nullptr;
	}
	json_decref(out);
	return doc;
}

void mh_h_c_seul_positions(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (!mh_auth_user(c,db,&u)) {
		mh_qfield f[] = {{.name="state",.type=MH_Q_STR},{.name="q",.type=MH_Q_STR},
			{.name="limit",.type=MH_Q_I64},{.name="offset",.type=MH_Q_I64},{.name="points",.type=MH_Q_I64}};
		if (mh_staff(c,&u) && !mh_query_deny(c,f,5)) {
			int filter = state_id(f[0].s);
			int64_t limit = f[2].present ? f[2].i : 50, offset = f[3].i;
			size_t chars = 0;
			for (size_t i=0; i<f[1].len; ++i)
				chars += ((unsigned char)f[1].s[i] & 0xc0) != 0x80;
			if (filter == -2 || (f[0].present && strlen(f[0].s) != f[0].len) ||
			    (f[1].present && (!chars || chars>100 || strlen(f[1].s) != f[1].len)) ||
			    limit<1 || limit>200 || offset<0 || offset>100000 || f[4].i<0 || f[4].i>1)
				mh_api_error(c,MH_E_BAD_REQUEST,nullptr,"paramètres de position invalides",0);
			else {
				json_t *doc = positions(db,f[1].present ? f[1].s : "",filter,(int)limit,(int)offset,
							!f[4].present || f[4].i==1);
				if (doc) {
					mh_resp_header(&c->resp,"cache-control","no-store");
					mh_resp_json(c,200,doc);
				} else
					mh_api_error(c,MH_E_INTERNAL,nullptr,nullptr,0);
			}
		}
		mh_qfields_free(f,5);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db,db);
}
