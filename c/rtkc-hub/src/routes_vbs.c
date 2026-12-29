/*
 * VBS, côté hub (crates/hub/src/api/vbs.rs) : routes de lecture (coordonnées importées,
 * couverture, sondes, rovers servis, statistiques), demande de recalcul de la couverture et
 * gestion des sondes. Le hub ne décide rien : il montre ce que vbsd a écrit en base.
 * Suppression de coordonnées (fichiers du caster réécrits). Lot C : vue d'ensemble (status),
 * bases vues par vbsd, import du document de coordonnées, régénération des fichiers de vbsd
 * (reload) et décision de vbsd pour une position (decide) : vbs.c.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "age_corrections.h"
#include "castercfg.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes_bases.h"
#include "routes_bases_regles.h"
#include "query.h"
#include "routes.h"
#include "sondes_etat.h"
#include "sql_rust.h"
#include "text.h"
#include "vbs.h"
#include "vbs_couverture.h"
#include "vbs_runtime.h"
#include "chrono.h"
#include <time.h>

#include "mh_common.h"

/* Le lecteur voit les indicateurs de Vigie. Aucune adresse, position ou
 * identification du logiciel du rover ne quitte la base pour ce rôle. */
#define SQL_VBS_ROVERS_LECTEUR \
	"SELECT COALESCE(json_agg(json_build_object(" \
	" 'session_id', s.id, 'vbs_active', s.vbs_active, 'virtual_mountpoint', s.virtual_mountpoint," \
	" 'duration_s', extract(epoch FROM now() - s.started_at)::bigint," \
	" 'ttff_s', r.ttff_s, 'fix_losses', r.fix_losses," \
	" 'fix_pct', round((100 * r.time_fix_s / NULLIF(r.time_fix_s + r.time_float_s +" \
	" r.time_dgnss_s + r.time_single_s, 0))::numeric, 1)) ORDER BY s.started_at DESC), '[]'::json)" \
	" FROM sessions s LEFT JOIN rover_sessions r ON r.session_id = s.id" \
	" WHERE s.ended_at IS NULL AND s.kind = 'client' AND s.mountpoint = $1"

/* Lecture réservée à l'équipe : une requête scalaire JSON rendue telle quelle. */
static void staff_json(mh_ctx *c, const char *sql_id, int n, const char *const *v, const unsigned *t)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_staff(c, &u)) {
		if (!strcmp(sql_id, "coords"))
			mh_json_reply(c, mh_q(db, SQL_VBS_COORDS, 0, nullptr, nullptr));
		else if (!strcmp(sql_id, "coverage"))
			mh_json_reply(c, mh_q(db, SQL_VBS_COVERAGE, 0, nullptr, nullptr));
		else if (!strcmp(sql_id, "probes"))
			mh_json_reply(c, mh_q(db, SQL_VBS_PROBES_LIST, 0, nullptr, nullptr));
		else if (u.role == MH_ROLE_VIEWER)
			mh_json_reply(c, mh_qt(db, SQL_VBS_ROVERS_LECTEUR, n, v, nullptr, t));
		else
			mh_json_reply(c, mh_qt(db, SQL_VBS_ROVERS, n, v, nullptr, t));
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* VBS_ADMIN est indépendant de l’interrupteur du moteur. Une installation
 * peut préparer les références à froid. Chaque route conserve ses droits.
 * Ouvert d’origine ; VBS_ADMIN=0 ferme les neuf opérations (404). */
NODISCARD static bool administration(mh_ctx *c)
{
	if (c->app->cfg.vbs_admin)
		return true;
	mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	return false;
}

/* GET /api/v1/vbs/coordinates : jamais les valeurs, seulement la description */
void mh_h_vbs_list_coordinates(mh_ctx *c)
{
	if (!administration(c))
		return;
	staff_json(c, "coords", 0, nullptr, nullptr);
}

/* GET /api/v1/vbs/coverage */
void mh_h_vbs_coverage(mh_ctx *c)
{
	staff_json(c, "coverage", 0, nullptr, nullptr);
}

/* GET /api/v1/vbs/probes */
void mh_h_vbs_probes(mh_ctx *c)
{
	staff_json(c, "probes", 0, nullptr, nullptr);
}

/* GET /api/v1/vbs/rovers : sessions en cours sur le mountpoint VBS */
void mh_h_vbs_rovers(mh_ctx *c)
{
	if (!administration(c))
		return;
	const char *v[1] = {c->app->cfg.vbs_mountpoint ? c->app->cfg.vbs_mountpoint : "VBS"};
	static const unsigned t[1] = {MH_OID_TEXT};
	staff_json(c, "rovers", 1, v, t);
}

/* GET /api/v1/vbs/stats?days= */
void mh_h_vbs_stats(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "days", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 1) == 0 && mh_staff(c, &u)) {
		int64_t d = q[0].present ? q[0].i : 7;
		d = d < 1 ? 1 : d > 365 ? 365 : d;
		char ds[32];
		mh_i64s(d, ds);
		const char *v[2] = {ds, c->app->cfg.vbs_mountpoint ? c->app->cfg.vbs_mountpoint : "VBS"};
		static const unsigned t[2] = {MH_OID_INT4, MH_OID_TEXT};
		json_t *doc = mh_json_cell(c, mh_qt(db, SQL_VBS_STATS, 2, v, nullptr, t));
		/* Hub C seul : âge des corrections vu par les rovers du VBS, réglage allumé. */
		if (doc && mh_agec_completer_vbs(db, v[1], doc) != 0) {
			json_decref(doc);
			doc = nullptr;
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		}
		if (doc)
			mh_resp_json(c, 200, doc);
	}
	mh_user_free(&u);
out:
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/vbs/coverage/refresh : demande au poller de recalculer la couverture */
void mh_h_vbs_coverage_refresh(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_require(c, &u, MH_ROLE_OPERATOR) && mh_vbs_exploitation(c, db, &u)) {
		struct stat sb;
		const char *bin = c->app->cfg.vbsd_bin;
		if (!bin || stat(bin, &sb) != 0) {
			mh_api_error(c, MH_E_CASTER, nullptr,
				     "vbsd n'est pas disponible dans ce conteneur : couverture impossible", 0);
		} else {
			/* drapeau vbs_refresh : relevé par la boucle de couverture de mh-poller */
			mh_vbs_refresh_set(&c->app->cfg);
			mh_resp_json(c, 200, json_pack("{s:b}", "scheduled", 1));
		}
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Création (id nul) et reprise partagent le même verrou jusqu'à l'écriture.
 * Le décompte suit l'acquisition du verrou dans une requête distincte. Une
 * sonde déjà active ne consomme pas de nouvelle place, un id absent reste 404. */
NODISCARD static bool reserver_sonde(mh_ctx *c, mh_db *db, const char *id)
{
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return false;
	}
	PGresult *r = mh_q(db, "LOCK TABLE vbs_probes IN SHARE ROW EXCLUSIVE MODE", 0, nullptr, nullptr);
	if (mh_db_ok(r)) {
		PQclear(r);
		const char *v[1] = {id};
		r = mh_q(db, "SELECT ($1::bigint IS NULL OR EXISTS "
			     "(SELECT 1 FROM vbs_probes WHERE id = $1 AND NOT enabled))"
			     " AND (" SQL_VBS_PROBES_ACTIVE ") >= 8", 1, v, nullptr);
	}
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		mh_db_rollback(db);
		return false;
	}
	bool plein = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (plein) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "8 sondes actives au plus : chaque sonde occupe une tuile de vbsd en permanence", 0);
		return false;
	}
	return true;
}

NODISCARD static bool valider_sonde(mh_ctx *c, mh_db *db, int64_t uid, const char *action, int64_t id)
{
	if (mh_journal_sonde(db, uid, action, id) && mh_db_commit(db) == 0)
		return true;
	mh_db_rollback(db);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	return false;
}

/* POST /api/v1/vbs/probes */
void mh_h_vbs_create_probe(mh_ctx *c)
{
	if (!administration(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[4] = {{.name = "name", .type = MH_T_STR},
			 {.name = "lat", .type = MH_T_F64},
			 {.name = "lon", .type = MH_T_F64},
			 {.name = "alt", .type = MH_T_OPT_F64}};
	char *name = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewProbe", f, 4) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR) ||
	    !mh_vbs_exploitation(c, db, &u))
		goto done;
	size_t a, n;
	mh_trim_unicode(f[0].s, f[0].len, &a, &n);
	bool ok = n > 0 && n <= 40;
	for (size_t i = 0; ok && i < n; i++) {
		char ch = f[0].s[a + i];
		ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' ||
		     ch == '-';
	}
	if (!ok) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "nom : lettres, chiffres, « _ » et « - », 40 caractères au plus", 0);
		goto done;
	}
	if (!(f[1].d >= -90.0 && f[1].d <= 90.0) || !(f[2].d >= -180.0 && f[2].d <= 180.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "position invalide", 0);
		goto done;
	}
	if (f[3].present && !mh_altitude_sonde(f[3].d)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "altitude de la sonde entre -500 et 9000 m", 0);
		goto done;
	}
	if (!(name = strndup(f[0].s + a, n))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	char la[40], lo[40], al[40];
	mh_f64s(f[1].d, la);
	mh_f64s(f[2].d, lo);
	mh_f64s(f[3].present ? f[3].d : 100.0, al);
	const char *v[4] = {name, la, lo, al};
	static const unsigned t[4] = {MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8};
	if (!reserver_sonde(c, db, nullptr))
		goto done;
	PGresult *r = mh_qt(db, SQL_VBS_PROBE_INSERT, 4, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		const char *st = r ? PQresultErrorField(r, PG_DIAG_SQLSTATE) : nullptr;
		if (st && !strcmp(st, "23505"))
			mh_api_error(c, MH_E_CONFLICT, nullptr, "une sonde porte déjà ce nom", 0);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, r ? PQresultErrorMessage(r) : "base injoignable", 0);
		PQclear(r);
		mh_db_rollback(db);
		goto done;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (!valider_sonde(c, db, u.id, "vbs_probe_create", id))
		goto done;
	mh_resp_json(c, 200, json_pack("{s:I, s:s}", "id", (json_int_t)id, "name", name));
done:
	mh_user_free(&u);
out:
	free(name);
	mh_fields_free(f, 4);
	mh_db_release(c->app->db, db);
}

/* PATCH /api/v1/vbs/probes/{id} */
void mh_h_vbs_update_probe(mh_ctx *c)
{
	if (!administration(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "enabled", .type = MH_T_OPT_BOOL}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body(c, "ProbePatch", f, 1) != 0 ||
	    !mh_require(c, &u, MH_ROLE_OPERATOR) ||
	    !mh_vbs_exploitation(c, db, &u))
		goto done;
	if (f[0].present) {
		char ids[32];
		mh_i64s(id, ids);
		const char *v[2] = {ids, f[0].b ? "true" : "false"};
		static const unsigned t[2] = {MH_OID_INT8, MH_OID_BOOL};
		if (!f[0].b && mh_db_begin(db) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto done;
		}
		if (f[0].b && !reserver_sonde(c, db, ids))
			goto done;
		PGresult *r = mh_qt(db, SQL_VBS_PROBE_ENABLE, 2, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			mh_db_rollback(db);
			goto done;
		}
		bool none = !strcmp(PQcmdTuples(r), "0");
		PQclear(r);
		if (none) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto done;
		}
		if (!valider_sonde(c, db, u.id, f[0].b ? "vbs_probe_enable" : "vbs_probe_disable", id))
			goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:I}", "id", (json_int_t)id));
done:
	mh_user_free(&u);
out:
	mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/vbs/probes/{id} */
void mh_h_vbs_delete_probe(mh_ctx *c)
{
	if (!administration(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR) ||
	    !mh_vbs_exploitation(c, db, &u))
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	static const unsigned t[1] = {MH_OID_INT8};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	PGresult *r = mh_qt(db, SQL_VBS_PROBE_DELETE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		mh_db_rollback(db);
		PQclear(r);
		goto done;
	}
	bool none = !strcmp(PQcmdTuples(r), "0");
	PQclear(r);
	if (none) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else if (valider_sonde(c, db, u.id, "vbs_probe_delete", id))
		mh_resp_json(c, 200, json_pack("{s:I, s:b}", "id", (json_int_t)id, "deleted", 1));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/vbs/coordinates/{mp} (opérateur) : puis fichiers du caster (erreur ignorée). */
void mh_h_vbs_delete_coordinates(mh_ctx *c)
{
	if (!administration(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	if (u.role < MH_ROLE_OPERATOR) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (!mh_vbs_exploitation(c, db, &u) || mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, "DELETE FROM vbs_coordinates WHERE mountpoint = $1", 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool none = !strcmp(PQcmdTuples(r), "0");
	PQclear(r);
	if (none) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	char err[512];
	if (mh_caster_sync(db, &c->app->cfg, err, sizeof err) < 0)
		mh_warn("configuration du caster : %s", err);
	mh_resp_json(c, 200, json_pack("{s:s, s:b}", "mountpoint", mp, "deleted", true));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ lot C */

/* tokio::fs::metadata : {"present": true, "bytes": n, "modified": to_rfc3339()} ou
 * {"present": false}. */
static json_t *file_meta(const char *dir, const char *name)
{
	char p[4200];
	snprintf(p, sizeof p, "%s/%s", dir, name);
	struct stat st;
	if (stat(p, &st) != 0)
		return json_pack("{s:b}", "present", 0);
	char m[64];
	json_t *mod = json_null();
	if (mh_chrono_ser((int64_t)st.st_mtim.tv_sec, (int32_t)st.st_mtim.tv_nsec, m)) {
		size_t l = strlen(m);
		if (l && m[l - 1] == 'Z' && l + 6 < sizeof m)
			memcpy(m + l - 1, "+00:00", 7);
		json_decref(mod);
		mod = json_string(m);
	}
	return json_pack("{s:b, s:I, s:o}", "present", 1, "bytes", (json_int_t)st.st_size, "modified", mod);
}

/* GET /api/v1/vbs : vue d'ensemble */
void mh_h_vbs_status(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_vbs_views views = {0};
	json_t *sessions = nullptr, *coverage = nullptr, *probes = nullptr, *fam = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	const mh_config *cfg = &c->app->cfg;
	char err[512];
	if (mh_vbs_bases(db, cfg, &views, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, err, 0);
		goto done;
	}
	size_t included = 0, trusted = 0, live = 0;
	fam = json_object();
	if (!fam)
		goto mem;
	for (size_t i = 0; i < views.n; i++) {
		const mh_vbs_view *v = &views.v[i];
		included += v->included;
		trusted += v->included && v->trusted;
		live += v->included && v->live;
		if (v->included && v->trusted) {
			json_t *e = json_object_get(fam, v->family);
			json_int_t k = e ? json_integer_value(e) : 0;
			if (json_object_set_new(fam, v->family, json_integer(k + 1)) != 0)
				goto mem;
		}
	}
	const char *mp = cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS";
	const char *v1[1] = {mp};
	static const unsigned t1[1] = {MH_OID_TEXT};
	if (!(sessions = mh_json_cell(c, mh_qt(db, SQL_VBS_STATUS_SESSIONS, 1, v1, nullptr, t1))) ||
	    !(coverage = mh_json_cell(c, mh_q(db, SQL_VBS_STATUS_COVERAGE, 0, nullptr, nullptr))) ||
	    !(probes = mh_json_cell(c, mh_q(db, SQL_VBS_STATUS_PROBES, 0, nullptr, nullptr))))
		goto done;
	const char *dir = cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
	json_t *files = json_pack("{s:s, s:o, s:o}", "dir", dir, "base_cache", file_meta(dir, "base_cache.json"),
				  "coordinates", file_meta(dir, "coordinates.json"));
	json_t *b = json_pack("{s:I, s:I, s:I, s:I, s:O}", "total", (json_int_t)views.n, "included",
			      (json_int_t)included, "trusted", (json_int_t)trusted, "live", (json_int_t)live, "families",
			      fam);
	/* Interrupteur de Vigie (ou VBS_ENABLE comme valeur de départ) : le même pour « enabled » et
	 * pour l'état observé du moteur. */
	bool actif = mh_vbs_actif(db, cfg), bin_ok = mh_vbs_bin_ok(cfg);
	json_t *r = json_pack("{s:b, s:s, s:s, s:s, s:I, s:b, s:o, s:o, s:O, s:O, s:O}", "enabled", actif,
			      "mountpoint", mp, "tiles", cfg->vbs_tiles ? cfg->vbs_tiles : "hex", "frame",
			      cfg->vbs_frame ? cfg->vbs_frame : "ETRF2000", "live_after_s", (json_int_t)cfg->vbs_live_after_s,
			      "decide_available", bin_ok, "files", files, "bases", b, "sessions", sessions,
			      "coverage", coverage, "probes", probes);
	/* État observé du moteur (vbs_runtime.c) : rapport facultatif de vbsd, jamais supposé. */
	if (!r || json_object_set_new(r, "runtime", mh_vbs_runtime(actif, bin_ok, cfg->vbsd_etat, dir,
								  (double)time(nullptr))) != 0 ||
	    json_object_set_new(r, "engine", mh_vbs_engine(bin_ok, cfg->vbsd_etat, (double)time(nullptr))) != 0) {
		json_decref(r);
		goto mem;
	}
	if (u.role >= MH_ROLE_OPERATOR) {
		PGresult *etat = mh_q(db, "SELECT value->>'reason',to_char(updated_at AT TIME ZONE 'UTC',"
					  "'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"') FROM settings WHERE key='vbs:coverage_error'",
				      0, nullptr, nullptr);
		if (!mh_db_ok(etat)) {
			mh_db_error(c, etat);
			PQclear(etat);
			json_decref(r);
			goto done;
		}
		if (PQntuples(etat) && json_object_set_new(r, "coverage_error",
			json_pack("{s:s,s:s}", "reason", PQgetvalue(etat, 0, 0), "at", PQgetvalue(etat, 0, 1))) != 0) {
			PQclear(etat);
			json_decref(r);
			goto mem;
		}
		PQclear(etat);
	}
	mh_resp_json(c, 200, r);
	goto done;
mem:
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	json_decref(sessions);
	json_decref(coverage);
	json_decref(probes);
	json_decref(fam);
	mh_vbs_views_free(&views);
	mh_db_release(c->app->db, db);
}

/* Propre au hub C (vbs_couverture.h) : ce que lit la lecture honnête de la carte. Requête fixe ;
 * aucune position de rover. */
#define SQL_VBSC_LECTURE \
	"SELECT json_build_object(\n" \
	"  'computed_at', (SELECT max(computed_at) FROM vbs_coverage),\n" \
	"  'age_s', (SELECT extract(epoch FROM now() - max(computed_at))::float8 FROM vbs_coverage),\n" \
	"  'vbsd_feeds', (SELECT count(*) FROM sessions WHERE ended_at IS NULL AND kind = 'vbsd'),\n" \
	"  'tiles', COALESCE((SELECT json_agg(t ORDER BY t.tile) FROM (\n" \
	"      SELECT tile, clat, clon, served, reason, nearest_km, master, cluster FROM vbs_coverage) t), '[]'::json),\n" \
	"  'bases', COALESCE((SELECT json_agg(b ORDER BY b.mountpoint) FROM (\n" \
	"      SELECT b.mountpoint, b.state, b.lat, b.lon, c.x_m, c.y_m, c.z_m,\n" \
	"             extract(epoch FROM now() - b.last_seen_at)::float8 AS silent_s\n" \
	"        FROM bases b LEFT JOIN vbs_coordinates c ON c.mountpoint = b.mountpoint) b), '[]'::json))"

/* GET /api/v1/vbs/coverage/assessment : âge du calcul, état de vbsd et statut de chaque tuile. */
void mh_h_c_seul_vbs_couverture_lecture(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_staff(c, &u)) {
		json_t *doc = mh_json_cell(c, mh_q(db, SQL_VBSC_LECTURE, 0, nullptr, nullptr));
		if (doc) {
			const mh_config *cfg = &c->app->cfg;
			const char *dir = cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
			bool actif = mh_vbs_actif(db, cfg), bin_ok = mh_vbs_bin_ok(cfg);
			json_t *rt = mh_vbs_runtime(actif, bin_ok, cfg->vbsd_etat, dir, (double)time(nullptr));
			/* Sans rapport de vbsd, son lanceur dit s'il répond : aucun flux tiré n'est pas une panne,
			 * vbsd n'en tire que pour un rover connecté. */
			json_t *en = mh_vbs_engine(bin_ok, cfg->vbsd_etat, (double)time(nullptr));
			const char *marche = json_string_value(json_object_get(en, "state"));
			bool repond = marche && !strcmp(marche, "running");
			json_decref(en);
			mh_vbsc_ctx x = {.enabled = actif,
					 .bin_ok = bin_ok,
					 .runtime_state = repond ? "ready" : json_string_value(json_object_get(rt, "state")),
					 .stale_after_s = cfg->vbs_coverage_stale_h * 3600.0,
					 .live_after_s = (double)cfg->vbs_live_after_s,
					 .max_km = cfg->vbs_coverage_max_km,
					 .mer = mh_point_mer_ou_sans_fond};
			json_t *r = mh_vbsc_evaluer(doc, &x);
			json_decref(rt);
			json_decref(doc);
			if (r)
				mh_resp_json(c, 200, r);
			else
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		}
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/vbs/bases */
void mh_h_vbs_bases(mh_ctx *c)
{
	if (!administration(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_staff(c, &u)) {
		mh_vbs_views views;
		char err[512];
		if (mh_vbs_bases(db, &c->app->cfg, &views, err, sizeof err) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, err, 0);
		} else {
			json_t *a = mh_vbs_views_json(&views);
			if (a)
				mh_resp_json(c, 200, a);
			else
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			mh_vbs_views_free(&views);
		}
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/vbs/coordinates?name= : document de coordonnées (format vbsd) en corps. */
void mh_h_vbs_import_coordinates(mh_ctx *c)
{
	if (!administration(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "name", .type = MH_Q_STR}};
	json_t *doc = nullptr, *unknown = nullptr, *refused = nullptr;
	char *name = nullptr;
	size_t nl = 0;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 1) != 0 || mh_body_value(c, &doc) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR) ||
	    !mh_vbs_exploitation(c, db, &u))
		goto done;
	if (q[0].present) {
		name = malloc(q[0].len + 1);
		if (name) {
			if (q[0].len)
				memcpy(name, q[0].s, q[0].len);
			name[q[0].len] = 0;
			nl = q[0].len;
		}
	} else {
		char d[64];
		time_t t = time(nullptr);
		struct tm tm;
		gmtime_r(&t, &tm);
		strftime(d, sizeof d, "import %Y-%m-%d %H:%M", &tm);
		name = strdup(d);
		nl = name ? strlen(name) : 0;
	}
	unknown = json_array();
	refused = json_array();
	if (!name || !unknown || !refused) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	int64_t applied = 0;
	char err[1024];
	if (mh_vbs_import(db, doc, name, nl, u.id, &applied, unknown, refused, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err, 0);
		goto done;
	}
	char cerr[512];
	if (mh_caster_sync(db, &c->app->cfg, cerr, sizeof cerr) < 0)
		mh_warn("configuration du caster : %s", cerr);
	mh_vbs_refresh_set(&c->app->cfg);
	if (mh_nul_500(c, name, nl))
		goto done;
	{
		json_t *det = json_pack("{s:I, s:I, s:I}", "applied", (json_int_t)applied, "unknown",
					(json_int_t)json_array_size(unknown), "refused", (json_int_t)json_array_size(refused));
		mh_buf dj;
		mh_buf_init(&dj, 0);
		char ids[32];
		mh_i64s(u.id, ids);
		if (!det || mh_json_dump(det, &dj) != 0 || mh_buf_failed(&dj)) {
			json_decref(det);
			mh_buf_free(&dj);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		json_decref(det);
		const char *v[3] = {ids, name, dj.data};
		static const unsigned t[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
		PGresult *r = mh_qt(db, SQL_VBS_IMPORT_LOG, 3, v, nullptr, t);
		mh_buf_free(&dj);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto done;
		}
		PQclear(r);
	}
	mh_resp_json(c, 200,
		     json_pack("{s:s%, s:I, s:O, s:O}", "document", name, nl, "applied", (json_int_t)applied,
			       "unknown_mountpoints", unknown, "refused", refused));
done:
	mh_user_free(&u);
out:
	free(name);
	json_decref(doc);
	json_decref(unknown);
	json_decref(refused);
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/vbs/reload : fichiers de vbsd régénérés, puis ceux du caster. */
void mh_h_vbs_reload(mh_ctx *c)
{
	if (!administration(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_require(c, &u, MH_ROLE_OPERATOR) && mh_vbs_exploitation(c, db, &u)) {
		char err[512];
		int ch = mh_vbs_sync(db, &c->app->cfg, err, sizeof err);
		if (ch < 0) {
			mh_api_error(c, MH_E_CASTER, nullptr, err, 0);
		} else {
			char cerr[512];
			if (mh_caster_sync(db, &c->app->cfg, cerr, sizeof cerr) < 0)
				mh_warn("configuration du caster : %s", cerr);
			mh_vbs_refresh_set(&c->app->cfg);
			mh_resp_json(c, 200, json_pack("{s:b}", "regenerated", ch > 0));
		}
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/vbs/decide?lat=&lon= : décision de vbsd pour une position. */
void mh_h_vbs_decide(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2] = {{.name = "lat", .type = MH_Q_F64}, {.name = "lon", .type = MH_Q_F64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 2) != 0)
		goto done;
	for (size_t i = 0; i < 2; i++)
		if (!q[i].present) {
			/* DecideQuery { lat: f64, lon: f64 } : champ manquant (serde, chemin racine) */
			char m[128];
			snprintf(m, sizeof m, "Failed to deserialize query string: missing field `%s`", q[i].name);
			mh_resp_text(c, 400, "text/plain; charset=utf-8", m, strlen(m));
			goto done;
		}
	if (!mh_staff(c, &u))
		goto done;
	double lat = q[0].f, lon = q[1].f;
	if (!(lat >= -90.0 && lat <= 90.0) || !(lon >= -180.0 && lon <= 180.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "position invalide", 0);
		goto done;
	}
	mh_vbs_decision d;
	char err[1024];
	if (mh_vbs_decide(&c->app->cfg, lat, lon, &d, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_CASTER, nullptr, err, 0);
		goto done;
	}
	json_t *j = mh_vbs_decision_json(&d);
	mh_vbs_decision_free(&d);
	if (j)
		mh_resp_json(c, 200, j);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_qfields_free(q, 2);
	mh_db_release(c->app->db, db);
}
