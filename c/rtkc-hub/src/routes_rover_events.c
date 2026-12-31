/*
 * Événements des appareils de rover (crates/hub/src/api/rover_events.rs, contrat R7 : events,
 * operator_message, emit, load_events) et lecture des travaux RINEX des rovers
 * (api/rover_rinex.rs : status, files, download ; la production des RINEX attend le port C du
 * moteur GNSS).
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gnss_codec/gc_geo.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_upd.h"
#include "rinex_job.h"
#include "rover.h"
#include "rover_devices.h"
#include "rover_messages.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

#define RETENTION_DAYS 7

/* rover_events::load_events : tableau JSON, ou nullptr (`*rr` : résultat en erreur, à prendre). */
json_t *mh_rover_load_events(mh_db *db, const char *device, int64_t after, PGresult **err)
{
	char as[32];
	mh_i64s(after, as);
	const char *v[2] = {device, as};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_RE_LOAD, 2, v, nullptr, t);
	*err = nullptr;
	if (!mh_db_ok(r)) {
		*err = r;
		return nullptr;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *sid = json_null();
		if (!PQgetisnull(r, i, 4)) {
			char s[40];
			snprintf(s, sizeof s, "s-%s", PQgetvalue(r, i, 4));
			json_decref(sid);
			sid = json_string(s);
		}
		json_t *e = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "seq", mh_upd_i64(r, i, 0), "at_utc",
				      mh_utc3_cell(r, i, 1), "type", mh_upd_text(r, i, 2), "severity", mh_upd_text(r, i, 3),
				      "session_id", sid, "mountpoint", mh_upd_text(r, i, 5), "message", mh_upd_text(r, i, 7));
		json_t *d = mh_upd_val(r, i, 6);
		if (e && json_is_object(d))
			json_object_update(e, d); /* o.extend(extra) */
		json_decref(d);
		if (!e || json_array_append_new(a, e) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	return a;
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* GET /api/v1/rover/events?after=&wait_s= (appareil, session:read) : lecture longue. Comme pour
 * les événements de station (routes_station.c), le gestionnaire rend son fil de travail et sa
 * connexion à la base entre deux vérifications (mh_ctx_wait) : quota et jeton ne sont vus qu'une
 * fois, et un rover qui attend ne coûte aucun fil (le Rust attend dans une tâche asynchrone). */
typedef struct {
	mh_device d;
	char inst[64];
	int64_t after;
	double deadline;
} ev_wait;

void mh_h_rover_events_events(mh_ctx *c)
{
	ev_wait *w = c->wait_state;
	bool premier = w == nullptr;
	mh_qfield q[2] = {{.name = "after", .type = MH_Q_I64}, {.name = "wait_s", .type = MH_Q_U64}};
	if (premier && !mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return; /* au rappel, l'état est libéré par le serveur, la réponse étant faite */
	if (premier) {
		w = calloc(1, sizeof *w);
		if (!w) {
			mh_station_unavailable(c, nullptr);
			goto fini;
		}
		int dr = mh_device_auth(c, db, &w->d);
		if (dr == 0)
			mh_station_error(c, 401, "token_missing", "jeton d'appareil refusé", -1);
		if (dr != 1 || mh_squery(c, q, 2) != 0 || !mh_device_require(c, &w->d, "session:read"))
			goto fini;
		if (mh_station_instance(c, db, w->inst) != 0)
			goto fini;
		w->after = q[0].present ? q[0].i : 0;
		uint64_t wait = q[1].present ? q[1].u : 30;
		if (wait > 60)
			wait = 60;
		w->deadline = now_s() + (double)wait;
	}
	const char *v[1] = {w->d.id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RE_CURSOR, 1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		goto fini;
	}
	int64_t last = mh_db_i64(r, 0, 0);
	int64_t oldest = PQgetisnull(r, 0, 1) ? last + 1 : mh_db_i64(r, 0, 1);
	PQclear(r);
	if (w->after > last) {
		mh_station_error_details(c, 409, "cursor_ahead",
					 "curseur au-delà du dernier événement : resynchroniser (vérifier hub_instance_id)", -1,
					 json_pack("{s:I, s:I, s:s}", "oldest_available_seq", (json_int_t)oldest, "last_seq",
						   (json_int_t)last, "hub_instance_id", w->inst));
		goto fini;
	}
	if (w->after + 1 < oldest && w->after < last) {
		char m[160];
		snprintf(m, sizeof m, "événements purgés : reprendre à partir de %" PRId64, oldest - 1);
		mh_station_error_details(c, 410, "events_expired", m, -1,
					 json_pack("{s:I, s:I, s:s}", "oldest_available_seq", (json_int_t)oldest, "last_seq",
						   (json_int_t)last, "hub_instance_id", w->inst));
		goto fini;
	}
	if (last > w->after || now_s() >= w->deadline) {
		PGresult *e;
		json_t *events = mh_rover_load_events(db, w->d.id, w->after, &e);
		if (!events) {
			mh_station_unavailable(c, e);
			goto fini;
		}
		json_t *o = json_pack("{s:s, s:s, s:s, s:o, s:i, s:s, s:I, s:I, s:i, s:o}", "api_version", "1.0",
				      "hub_instance_id", w->inst, "time_scale", "UTC", "observed_at_utc", mh_utc_now_json(),
				      "stale_after_s", 120, "device_id", w->d.id, "oldest_available_seq", (json_int_t)oldest,
				      "last_seq", (json_int_t)last, "retention_days", RETENTION_DAYS, "events", events);
		mh_station_reply(c, 200, o);
		goto fini;
	}
	/* Pas encore d'événement ni d'échéance : rappel dans une seconde. */
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
	mh_ctx_wait(c, w, free, 1.0);
	return;
fini:
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
	if (premier)
		free(w);
}

/* POST /api/v1/rover-messages (opérateur) : operator_message aux appareils visés. */
void mh_h_rover_events_operator_message(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field zone[3] = {{.name = "lat", .type = MH_T_F64}, {.name = "lon", .type = MH_T_F64}, {.name = "radius_km", .type = MH_T_F64}};
	mh_field f[5] = {{.name = "message", .type = MH_T_STR},
			 {.name = "severity", .type = MH_T_OPT_STR},
			 {.name = "mountpoints", .type = MH_T_STRVEC, .dflt = true},
			 {.name = "zone", .type = MH_T_OPT_STRUCT, .sub = zone, .nsub = 3, .sub_name = "Zone"},
			 {.name = "all", .type = MH_T_BOOL, .dflt = true}};
	bool parsed = false;
	pub_base *b = nullptr;
	size_t nb = 0;
	char **mps = nullptr;
	size_t *mpl = nullptr, nmp = 0;
	mh_buf arr, msg;
	mh_buf_init(&arr, 0);
	mh_buf_init(&msg, 0);
	PGresult *devs = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "RoverMessage", f, 5) != 0)
		goto done;
	parsed = true;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	size_t a = 0, l = 0;
	mh_trim_unicode(f[0].s, f[0].len, &a, &l);
	if (l == 0 || mh_utf8_chars(f[0].s + a, l) > 500) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "message de 1 à 500 caractères", 0);
		goto done;
	}
	mh_buf_put(&msg, f[0].s + a, l);
	mh_buf_puts(&msg, "");
	const char *sev = f[1].present ? f[1].s : "info";
	if (strcmp(sev, "info") && strcmp(sev, "warning") && strcmp(sev, "critical")) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "gravité : info, warning ou critical", 0);
		goto done;
	}
	bool all = f[4].present && f[4].b;
	int scopes = (int)all + (f[2].nsv > 0) + f[3].present;
	if (scopes != 1) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "une seule cible : all, mountpoints ou zone", 0);
		goto done;
	}
	const char *scope;
	if (all) {
		scope = "all";
	} else if (f[3].present) {
		scope = "zone";
		double zl = zone[0].d, zo = zone[1].d, zr = zone[2].d;
		if (!(zl >= -90.0 && zl <= 90.0) || !(zo >= -180.0 && zo <= 180.0) || !(zr >= 0.0 && zr <= 2000.0)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "zone : lat, lon et radius_km (≤ 2000) valides", 0);
			goto done;
		}
		if (mh_public_bases(c, db, &b, &nb) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "bases publiques", 0);
			goto done;
		}
		mps = calloc(nb + 1, sizeof *mps);
		mpl = calloc(nb + 1, sizeof *mpl);
		if (!mps || !mpl) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		for (size_t k = 0; k < nb; k++)
			if (gc_haversine_km(b[k].lat, b[k].lon, zl, zo) <= zr) {
				mps[nmp] = b[k].mp;
				mpl[nmp++] = strlen(b[k].mp);
			}
	} else {
		scope = "mountpoints";
		for (size_t k = 0; k < f[2].nsv; k++)
			if (memchr(f[2].sv[k], 0, f[2].svl[k])) {
				mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul", 0);
				goto done;
			}
	}
	char **lv = f[3].present ? mps : f[2].sv;
	size_t *ll = f[3].present ? mpl : f[2].svl, nl = f[3].present ? nmp : f[2].nsv;
	if (all) {
		devs = mh_q(db, SQL_RE_MSG_ALL, 0, nullptr, nullptr);
	} else {
		mh_pg_text_array(lv, ll, nl, &arr);
		const char *v[1] = {arr.data ? arr.data : "{}"};
		static const unsigned t[1] = {MH_OID_TEXT_ARRAY};
		devs = mh_qt(db, SQL_RE_MSG_SERVED, 1, v, nullptr, t);
	}
	if (!mh_db_ok(devs)) {
		mh_db_error(c, devs);
		goto done;
	}
	char data[64];
	snprintf(data, sizeof data, "{\"scope\":\"%s\"}", scope);
	for (int i = 0; i < PQntuples(devs); i++)
		if (mh_rover_emit(db, PQgetvalue(devs, i, 0), "operator_message", sev, nullptr, nullptr, data, msg.data) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "événement de rover non écrit", 0);
			goto done;
		}
	mh_info("message aux rovers (%s, %d appareils)", scope, PQntuples(devs));
	/* Hub C seul : noté pour pouvoir le retirer, si le réglage est allumé (rover_messages.h). */
	mh_rmsg_noter(db, u.id, msg.data, sev, scope, all ? nullptr : arr.data, devs);
	json_t *ml = json_array();
	for (size_t k = 0; ml && !all && k < nl; k++)
		if (json_array_append_new(ml, json_stringn(lv[k], ll[k])) != 0) {
			json_decref(ml);
			ml = nullptr;
		}
	if (ml)
		mh_resp_json(c, 200, json_pack("{s:i, s:s, s:o}", "sent_to", PQntuples(devs), "scope", scope, "mountpoints", ml));
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	PQclear(devs);
	if (parsed)
		mh_fields_free(f, 5);
	mh_pub_free(b, nb);
	free(mps);
	free(mpl);
	mh_buf_free(&arr);
	mh_buf_free(&msg);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ travaux RINEX (lecture) */

/* rover_rinex::job_json */
json_t *mh_rinex_job_json(const PGresult *r)
{
	int kf = mh_upd_col(r, "finished_at");
	/* systems : tableau text[] de PostgreSQL (« {GPS,GAL} ») */
	json_t *sys = json_array();
	const char *s = PQgetvalue(r, 0, mh_upd_col(r, "systems"));
	if (*s == '{')
		s++;
	while (sys && *s && *s != '}') {
		const char *e = s;
		while (*e && *e != ',' && *e != '}')
			e++;
		const char *a = s;
		size_t l = (size_t)(e - s);
		if (l >= 2 && a[0] == '"') {
			a++;
			l -= 2;
		}
		if (json_array_append_new(sys, json_stringn(a, l)) != 0) {
			json_decref(sys);
			sys = nullptr;
		}
		s = *e == ',' ? e + 1 : e;
	}
	return sys ? json_pack("{s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:i}", "job_id",
			       mh_upd_text(r, 0, mh_upd_col(r, "id")), "state", mh_upd_text(r, 0, mh_upd_col(r, "state")),
			       "mountpoint", mh_upd_text(r, 0, mh_upd_col(r, "mountpoint")), "from_utc",
			       mh_utc3_cell(r, 0, mh_upd_col(r, "from_utc")), "to_utc",
			       mh_utc3_cell(r, 0, mh_upd_col(r, "to_utc")), "interval_s",
			       mh_upd_f64(r, 0, mh_upd_col(r, "interval_s")), "systems", sys, "error",
			       mh_upd_text(r, 0, mh_upd_col(r, "error")), "created_at_utc",
			       mh_utc3_cell(r, 0, mh_upd_col(r, "created_at")), "finished_at_utc",
			       kf >= 0 && !PQgetisnull(r, 0, kf) ? mh_utc3_cell(r, 0, kf) : json_null(), "poll_after_s", 10)
		   : nullptr;
}

/* Extracteurs communs : limite par adresse, Device (files:request), Path ; puis own_job. */
static PGresult *own_job(mh_ctx *c, mh_db *db, mh_device *d, const char **id, size_t *idl, const char **name,
			 size_t *nl)
{
	int dr = mh_device_auth(c, db, d);
	if (dr == 0)
		mh_station_error(c, 401, "token_missing", "jeton d'appareil refusé", -1);
	if (dr != 1)
		return nullptr;
	if (!(*id = mh_bases_path(c, "job", idl)))
		return nullptr;
	if (name && !(*name = mh_bases_path(c, "name", nl)))
		return nullptr;
	if (!mh_device_require(c, d, "files:request"))
		return nullptr;
	if (memchr(*id, 0, *idl)) {
		mh_station_unavailable(c, nullptr);
		return nullptr;
	}
	const char *v[2] = {*id, d->id};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RJ_OWN, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return nullptr;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_station_error(c, 404, "job_unknown", "travail inconnu", -1);
		return nullptr;
	}
	return r;
}

/* GET /api/v1/rover/rinex/{job} */
void mh_h_rover_rinex_status(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	const char *id;
	size_t idl;
	PGresult *r = own_job(c, db, &d, &id, &idl, nullptr, nullptr);
	if (r) {
		json_t *o = mh_rinex_job_json(r);
		PQclear(r);
		if (o)
			mh_station_reply(c, 200, o);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	}
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/rover/rinex/{job}/files */
void mh_h_rover_rinex_files(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	const char *id;
	size_t idl;
	PGresult *r = own_job(c, db, &d, &id, &idl, nullptr, nullptr);
	if (!r)
		goto out;
	const char *state = PQgetvalue(r, 0, mh_upd_col(r, "state"));
	if (strcmp(state, "done") && strcmp(state, "partial")) {
		char m[96];
		snprintf(m, sizeof m, "travail %s", state);
		PQclear(r);
		mh_station_error(c, 409, "job_not_ready", m, 10);
		goto out;
	}
	/* Travail fini mais marqué expiré (routes_archive.c : mesures effacées). */
	if (!PQgetisnull(r, 0, mh_upd_col(r, "error"))) {
		PQclear(r);
		mh_station_error(c, 410, "file_expired", "fichier expiré ou absent", -1);
		goto out;
	}
	/* Base arrêtée depuis la demande : ses fichiers déjà préparés ne sont plus remis. */
	if (mh_rinex_base_arretee(c, db, PQgetvalue(r, 0, mh_upd_col(r, "mountpoint")))) {
		PQclear(r);
		goto out;
	}
	mh_buf base;
	mh_buf_init(&base, 0);
	mh_buf_puts(&base, "/api/v1/rover/rinex/");
	mh_buf_put(&base, id, idl);
	mh_buf_puts(&base, "/files");
	json_t *exp = json_null();
	int kf = mh_upd_col(r, "finished_at");
	int64_t us;
	if (kf >= 0 && !PQgetisnull(r, 0, kf) && mh_pg_ts_epoch_us(PQgetvalue(r, 0, kf), &us)) {
		/* utc(t + 24 h) : millisecondes tronquées */
		int64_t s0 = us >= 0 ? us / 1000000 : -((-us + 999999) / 1000000);
		int32_t ns = (int32_t)((us - s0 * 1000000) * 1000);
		int64_t s = s0 + 24 * 3600;
		char t[48];
		if (mh_utc_fmt(s, ns, t)) {
			json_decref(exp);
			exp = json_string(t);
		}
	}
	char u1[600], u2[600];
	snprintf(u1, sizeof u1, "%s/obs.rnx", base.data ? base.data : "");
	snprintf(u2, sizeof u2, "%s/nav.rnx", base.data ? base.data : "");
	json_t *o = json_pack("{s:s%, s:s, s:[{s:s, s:s}, {s:s, s:s}], s:o, s:o}", "job_id", id, idl, "state", state, "files",
			      "name", "obs.rnx", "url", u1, "name", "nav.rnx", "url", u2, "receipt",
			      mh_upd_val(r, 0, mh_upd_col(r, "receipt")), "expires_at_utc", exp);
	PQclear(r);
	mh_buf_free(&base);
	if (o)
		mh_station_reply(c, 200, o);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/rover/rinex/{job}/files/{name} */
void mh_h_rover_rinex_download(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	const char *id, *name;
	size_t idl, nl;
	PGresult *r = own_job(c, db, &d, &id, &idl, &name, &nl);
	if (!r)
		goto out;
	bool arretee = mh_rinex_base_arretee(c, db, PQgetvalue(r, 0, mh_upd_col(r, "mountpoint")));
	PQclear(r);
	if (arretee)
		goto out;
	bool ok = (nl == 7 && (!memcmp(name, "obs.rnx", 7) || !memcmp(name, "nav.rnx", 7)));
	for (size_t i = 0; ok && i < idl; i++) {
		unsigned char ch = (unsigned char)id[i];
		ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
	}
	if (!ok) {
		mh_station_error(c, 404, "file_unknown", "fichier inconnu", -1);
		goto out;
	}
	char path[1200];
	snprintf(path, sizeof path, "%s/_jobs/%.*s/%.*s", c->app->cfg.archive_dir, (int)idl, id, (int)nl, name);
	/* Envoyé par tranches : le fichier n'est jamais gardé entier en mémoire. */
	FILE *fichier = fopen(path, "rbe");
	struct stat st;
	if (!fichier || fstat(fileno(fichier), &st) != 0 || !S_ISREG(st.st_mode)) {
		if (fichier)
			fclose(fichier);
		mh_station_error(c, 410, "file_expired", "fichier expiré ou absent", -1);
		goto out;
	}
	mh_resp_text(c, 200, "text/plain; charset=us-ascii", "", 0);
	if (st.st_size > 0) {
		c->resp.piece = fichier;
		c->resp.taille_piece = (size_t)st.st_size;
	} else {
		fclose(fichier);
	}
	mh_resp_header(&c->resp, "cache-control", "no-store");
	char cd[200];
	snprintf(cd, sizeof cd, "attachment; filename=\"%.*s-%.*s\"", (int)idl, id, (int)nl, name);
	mh_resp_header(&c->resp, "content-disposition", cd);
out:
	mh_db_release(c->app->db, db);
}
