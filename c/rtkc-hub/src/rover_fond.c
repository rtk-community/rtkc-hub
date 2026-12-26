/*
 * Boucle de 10 s du back-office Rust (api/rover_events.rs : spawn), dans mh-poller :
 *   - au démarrage : travaux RINEX interrompus marqués en échec ;
 *   - toutes les 10 s : surveillance des bases servies aux appareils de rover (watch_once :
 *     événements base_degraded, base_quarantined, base_restored, base_switched,
 *     reference_changed, out_of_coverage) ;
 *   - toutes les minutes (4e tour, puis tous les 6) : constats du flux des stations
 *     (station::advice_watch : événements advice_changed, station_advice_state) ;
 *   - toutes les heures (1er tour, puis tous les 360) : calculs PPK ouverts depuis plus de 24 h
 *     clos et leurs fichiers effacés (propre au hub C), fichiers des travaux RINEX et PPK finis
 *     depuis plus de 24 h, dossiers de travaux sans travail en base et vieux de plus d'une heure
 *     (propre au hub C), avis d'échéance des jetons de station (notify_expiring_tokens),
 *     événements des rovers de plus de 7 jours.
 * Les appareils reliés par la passerelle WebSocket (rover_devices::gateway_device_of) sont
 * reconnus par l'empreinte de leur nom NTRIP à usage unique, d'après la table que le back-office
 * recopie pour le poller (rover_gw.h).
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "advice.h"
#include "chrono.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "rover.h"
#include "rover_fond.h"
#include "rover_gw.h"
#include "sql_rust.h"
#include "travaux_fichiers.h"

#include "near.h"
#include "mh_common.h"

#define SILENT_DEGRADED_S 10.0

static int dberr(PGresult *r, char *err, size_t el)
{
	snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

/* rover_events::Seen */
typedef struct {
	const char *served; /* nullptr : None */
	bool degraded, quarantined, has_rg, out_of_coverage;
	int64_t rg;
} seen_t;

static bool opt_eq(const char *a, const char *b)
{
	return (!a && !b) || (a && b && !strcmp(a, b));
}

static bool seen_eq(const seen_t *a, const seen_t *b)
{
	return opt_eq(a->served, b->served) && a->degraded == b->degraded && a->quarantined == b->quarantined &&
	       a->has_rg == b->has_rg && (!a->has_rg || a->rg == b->rg) && a->out_of_coverage == b->out_of_coverage;
}

typedef struct {
	const char *kind, *sev;
	char *msg;  /* alloué */
	char *data; /* texte JSON alloué */
} trans_t;

static char *dupf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char *dupf(const char *fmt, ...)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	va_list ap;
	va_start(ap, fmt);
	mh_buf_vputf(&b, fmt, ap);
	va_end(ap);
	mh_buf_putc(&b, 0);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	return mh_buf_steal(&b, nullptr);
}

static void push(trans_t *v, size_t *n, const char *kind, const char *sev, char *msg, char *data)
{
	v[(*n)++] = (trans_t){kind, sev, msg, data};
}

static char *json_text(json_t *v)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	char *out = nullptr;
	if (v && mh_json_dump(v, &b) == 0) {
		mh_buf_putc(&b, 0);
		if (!mh_buf_failed(&b))
			out = mh_buf_steal(&b, nullptr);
	}
	mh_buf_free(&b);
	json_decref(v);
	return out;
}

static json_t *opt_js(const char *s)
{
	return s ? json_string(s) : json_null();
}

/* rover_events::transitions (au plus 5 événements) */
static size_t transitions(const seen_t *old, const seen_t *nw, trans_t *v)
{
	size_t n = 0;
	const char *mp = nw->served ? nw->served : "";
	if (!old) {
		if (nw->quarantined)
			push(v, &n, "base_quarantined", "warning", dupf("la base %s est en quarantaine", mp), dupf("{}"));
		else if (nw->degraded)
			push(v, &n, "base_degraded", "warning", dupf("la base %s est dégradée ou muette", mp), dupf("{}"));
		if (nw->out_of_coverage)
			push(v, &n, "out_of_coverage", "warning", dupf("ligne de base au-delà de la couverture"), dupf("{}"));
		return n;
	}
	if (old->served && nw->served && strcmp(old->served, nw->served) != 0)
		push(v, &n, "base_switched", "info", dupf("NEAR sert désormais %s", mp),
		     json_text(json_pack("{s:o, s:o}", "from", opt_js(old->served), "to", opt_js(nw->served))));
	bool same = opt_eq(old->served, nw->served);
	if (!old->quarantined && nw->quarantined)
		push(v, &n, "base_quarantined", "warning", dupf("la base %s est en quarantaine", mp), dupf("{}"));
	else if (!old->degraded && nw->degraded && !nw->quarantined)
		push(v, &n, "base_degraded", "warning", dupf("la base %s est dégradée ou muette", mp), dupf("{}"));
	else if ((old->degraded || old->quarantined) && !nw->degraded && !nw->quarantined && same)
		push(v, &n, "base_restored", "info", dupf("la base %s est revenue à la normale", mp), dupf("{}"));
	if (same && old->has_rg && nw->has_rg && nw->rg > old->rg)
		push(v, &n, "reference_changed", "warning",
		     dupf("coordonnée de référence de %s mise à jour : les points relevés avant et après ne sont plus dans la même référence",
			  mp),
		     json_text(json_pack("{s:{s:I, s:I}}", "reference_generation", "from", (json_int_t)old->rg, "to",
					 (json_int_t)nw->rg)));
	if (!old->out_of_coverage && nw->out_of_coverage)
		push(v, &n, "out_of_coverage", "warning", dupf("ligne de base au-delà de la couverture"), dupf("{}"));
	return n;
}

int mh_rover_watch_once(mh_db *db, const mh_config *cfg, size_t *emitted, char *err, size_t el)
{
	*emitted = 0;
	PGresult *rs = mh_q(db, SQL_RW_SESSIONS, 0, nullptr, nullptr);
	if (!mh_db_ok(rs))
		return dberr(rs, err, el);
	PGresult *r = mh_q(db, SQL_RW_FORGET, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(rs);
		return dberr(r, err, el);
	}
	PQclear(r);
	/* colonnes : id, user_hash, mountpoint, virtual_mountpoint, distance_km, vbs_active, device_id ;
	 * appareil : device_id, sinon gateway_device_of(user_hash). */
	mh_gw_table gw;
	if (mh_gw_table_load(cfg, &gw) != 0) {
		PQclear(rs);
		snprintf(err, el, "table de la passerelle WebSocket illisible");
		return -1;
	}
	bool any = false;
	for (int i = 0; i < PQntuples(rs) && !any; i++)
		any = !PQgetisnull(rs, i, 6) || mh_gw_table_device_of(&gw, PQgetvalue(rs, i, 1));
	if (!any) {
		mh_gw_table_free(&gw);
		PQclear(rs);
		return 0;
	}
	pub_base *b = nullptr;
	size_t nb = 0;
	PGresult *be = nullptr;
	if (mh_public_bases_db(db, &b, &nb, &be) != 0) {
		mh_gw_table_free(&gw);
		PQclear(be);
		PQclear(rs);
		snprintf(err, el, "bases");
		return -1;
	}
	int rc = 0;
	double alerte_km = mh_near_alerte_km(db, cfg);
	for (int i = 0; i < PQntuples(rs) && rc == 0; i++) {
		const char *device = PQgetisnull(rs, i, 6) ? mh_gw_table_device_of(&gw, PQgetvalue(rs, i, 1))
							  : PQgetvalue(rs, i, 6);
		if (!device)
			continue;
		const char *sid = PQgetvalue(rs, i, 0);
		const char *req = PQgetisnull(rs, i, 2) ? nullptr : PQgetvalue(rs, i, 2);
		const char *virt = PQgetisnull(rs, i, 3) ? nullptr : PQgetvalue(rs, i, 3);
		const char *served = mh_db_bool(rs, i, 5) ? req : virt ? virt : req;
		bool has_dist = !PQgetisnull(rs, i, 4);
		double dist = has_dist ? strtod(PQgetvalue(rs, i, 4), nullptr) : 0.0;
		const pub_base *base = nullptr;
		for (size_t k = 0; served && k < nb && !base; k++)
			if (!strcmp(b[k].mp, served))
				base = &b[k];
		/* rover_events::seen_of */
		seen_t nw = {
			.served = served,
			.degraded = base && (!strcmp(base->state, "degraded") || !strcmp(base->health, "poor") ||
					     !base->has_age || base->age_s > SILENT_DEGRADED_S),
			.quarantined = base && !strcmp(base->state, "quarantine"),
			.has_rg = base != nullptr,
			.rg = base ? base->reference_generation : 0,
			.out_of_coverage = has_dist && dist > alerte_km,
		};
		const char *v2[2] = {device, sid};
		static const unsigned t2[2] = {MH_OID_TEXT, MH_OID_INT8};
		PGresult *ro = mh_qt(db, SQL_RW_OLD, 2, v2, nullptr, t2);
		if (!mh_db_ok(ro)) {
			rc = dberr(ro, err, el);
			break;
		}
		seen_t old = {0};
		bool has_old = PQntuples(ro) >= 1;
		if (has_old)
			old = (seen_t){
				.served = PQgetisnull(ro, 0, 0) ? nullptr : PQgetvalue(ro, 0, 0),
				.degraded = mh_db_bool(ro, 0, 1),
				.quarantined = mh_db_bool(ro, 0, 2),
				.has_rg = !PQgetisnull(ro, 0, 3),
				.rg = mh_db_i64(ro, 0, 3),
				.out_of_coverage = mh_db_bool(ro, 0, 4),
			};
		if (has_old && seen_eq(&old, &nw)) {
			PQclear(ro);
			continue;
		}
		trans_t tv[6];
		size_t nt = transitions(has_old ? &old : nullptr, &nw, tv);
		PQclear(ro);
		int64_t sidv = mh_db_i64(rs, i, 0);
		for (size_t k = 0; k < nt; k++) {
			if (rc == 0 && (!tv[k].msg || !tv[k].data ||
					mh_rover_emit(db, device, tv[k].kind, tv[k].sev, &sidv, nw.served, tv[k].data,
						      tv[k].msg) != 0)) {
				snprintf(err, el, "émission d'un événement de rover");
				rc = -1;
			}
			if (rc == 0)
				(*emitted)++;
			free(tv[k].msg);
			free(tv[k].data);
		}
		if (rc != 0)
			break;
		char rg[32];
		snprintf(rg, sizeof rg, "%" PRId64, nw.rg);
		const char *v7[7] = {device, sid, nw.served, nw.degraded ? "t" : "f", nw.quarantined ? "t" : "f",
				     nw.has_rg ? rg : nullptr, nw.out_of_coverage ? "t" : "f"};
		static const unsigned t7[7] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_BOOL,
					       MH_OID_BOOL, MH_OID_INT8, MH_OID_BOOL};
		r = mh_qt(db, SQL_RW_UPSERT, 7, v7, nullptr, t7);
		if (!mh_db_ok(r)) {
			rc = dberr(r, err, el);
			break;
		}
		PQclear(r);
	}
	mh_pub_free(b, nb);
	mh_gw_table_free(&gw);
	PQclear(rs);
	return rc;
}

/* ------------------------------------------------------------------ advice_watch */

/* u16::from_str */
static bool parse_u16(const char *s, unsigned *out)
{
	if (*s == '+')
		s++;
	if (!*s)
		return false;
	unsigned long v = 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9')
			return false;
		v = v * 10 + (unsigned long)(*s - '0');
		if (v > 65535)
			return false;
	}
	*out = (unsigned)v;
	return true;
}

static bool has_obs(const json_t *suite)
{
	const json_t *t = json_is_object(suite) ? json_object_get(suite, "types") : nullptr;
	if (!json_is_object(t))
		return false;
	const char *k;
	const json_t *x;
	json_object_foreach((json_t *)t, k, x)
	{
		unsigned v;
		if (parse_u16(k, &v) && ((v >= 1001 && v <= 1012) || (v >= 1071 && v <= 1137)))
			return true;
	}
	return false;
}

static json_t *cell(const PGresult *r, int i, int k)
{
	if (PQgetisnull(r, i, k))
		return nullptr;
	return mh_json_parse_serde(PQgetvalue(r, i, k), (size_t)PQgetlength(r, i, k));
}

/* station::advice_codes : objet code → gravité (BTreeMap). */
static json_t *advice_codes(json_t *findings)
{
	json_t *m = json_object();
	size_t i;
	json_t *f;
	json_array_foreach(findings, i, f)
	{
		json_t *c = json_object_get(f, "code"), *s = json_object_get(f, "severity");
		if (!json_is_string(c) || !json_is_string(s))
			continue;
		const char *code = json_string_value(c), *sev = json_string_value(s);
		json_t *e = json_object_get(m, code);
		if (!e || !strcmp(sev, "warning"))
			json_object_set_new(m, code, json_string(sev));
	}
	return m;
}

static int cmp_key(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Clés triées (ordre du BTreeMap) : tableau alloué de pointeurs dans `o`. */
static const char **sorted_keys(json_t *o, size_t *n)
{
	*n = json_object_size(o);
	const char **k = calloc(*n + 1, sizeof *k);
	if (!k)
		return nullptr;
	size_t i = 0;
	const char *key;
	json_t *v;
	json_object_foreach(o, key, v) k[i++] = key;
	qsort(k, *n, sizeof *k, cmp_key);
	return k;
}

static bool exec_ok(PGresult *r)
{
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

int mh_advice_watch(mh_db *db, char *err, size_t el)
{
	PGresult *r = mh_q(db, SQL_ADVICE_WATCH, 0, nullptr, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	int n = PQntuples(r);
	/* colonnes : mountpoint, sats, suite, receiver, codes, declared, telemetry */
	json_t **suites = calloc((size_t)n + 1, sizeof *suites);
	if (!suites) {
		PQclear(r);
		snprintf(err, el, "mémoire");
		return -1;
	}
	for (int i = 0; i < n; i++)
		suites[i] = cell(r, i, 2);
	int rc = 0;
	for (int i = 0; i < n && rc == 0; i++) {
		const char *mp = PQgetvalue(r, i, 0);
		if (!has_obs(suites[i]))
			continue;
		json_t **others = calloc((size_t)n + 1, sizeof *others);
		size_t no = 0;
		for (int j = 0; others && j < n; j++)
			if (strcmp(PQgetvalue(r, j, 0), mp) != 0 && has_obs(suites[j]))
				others[no++] = suites[j];
		json_t *receiver = cell(r, i, 3), *declared = cell(r, i, 5), *sats = cell(r, i, 1), *tel = cell(r, i, 6);
		json_t *findings = json_array();
		json_t *nul = json_null();
		if (others && findings) {
			mh_advice_findings(receiver ? receiver : nul, declared, suites[i] ? suites[i] : nul,
					   sats ? sats : nul, others, no, findings);
			mh_telemetry_findings(tel, findings);
		}
		json_t *now = findings ? advice_codes(findings) : nullptr;
		json_t *before = cell(r, i, 4);
		/* from_value::<BTreeMap<String, String>> ou vide */
		bool ok_before = json_is_object(before);
		const char *bk;
		json_t *bv;
		if (ok_before)
			json_object_foreach(before, bk, bv) if (!json_is_string(bv)) ok_before = false;
		if (!ok_before) {
			json_decref(before);
			before = json_object();
		}
		if (!now || !before) {
			snprintf(err, el, "mémoire");
			rc = -1;
		} else if (!json_equal(before, now)) {
			if (mh_db_begin(db) != 0) {
				snprintf(err, el, "BEGIN");
				rc = -1;
			} else {
				bool ok = true;
				size_t nk;
				const char **keys = sorted_keys(now, &nk);
				ok = keys != nullptr;
				for (size_t k = 0; ok && k < nk; k++) {
					const char *sev = json_string_value(json_object_get(now, keys[k]));
					json_t *bsev = json_object_get(before, keys[k]);
					if (bsev && !strcmp(json_string_value(bsev), sev))
						continue;
					char *msg = dupf("constat du flux : %s (%s)", keys[k], sev);
					char *data = json_text(json_pack("{s:s, s:b, s:s}", "code", keys[k], "present", true,
									 "severity", sev));
					const char *v[4] = {mp, !strcmp(sev, "warning") ? "warning" : "info", msg, data};
					static const unsigned t[4] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
					ok = msg && data && exec_ok(mh_qt(db, SQL_ADVICE_EVENT, 4, v, nullptr, t));
					free(msg);
					free(data);
				}
				free(keys);
				keys = ok ? sorted_keys(before, &nk) : nullptr;
				ok = ok && keys;
				for (size_t k = 0; ok && k < nk; k++) {
					if (json_object_get(now, keys[k]))
						continue;
					char *msg = dupf("constat du flux levé : %s", keys[k]);
					char *data = json_text(json_pack("{s:s, s:b}", "code", keys[k], "present", false));
					const char *v[3] = {mp, msg, data};
					static const unsigned t[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
					ok = msg && data && exec_ok(mh_qt(db, SQL_ADVICE_EVENT_GONE, 3, v, nullptr, t));
					free(msg);
					free(data);
				}
				free(keys);
				char *codes = ok ? json_text(json_incref(now)) : nullptr;
				const char *v[2] = {mp, codes};
				static const unsigned t[2] = {MH_OID_TEXT, MH_OID_JSONB};
				ok = ok && codes && exec_ok(mh_qt(db, SQL_ADVICE_STATE, 2, v, nullptr, t));
				free(codes);
				if (ok && mh_db_commit(db) == 0) {
					;
				} else {
					if (!ok)
						mh_db_rollback(db);
					snprintf(err, el, "constats du flux de %s", mp);
					rc = -1;
				}
			}
		}
		json_decref(now);
		json_decref(before);
		json_decref(findings);
		json_decref(receiver);
		json_decref(declared);
		json_decref(sats);
		json_decref(tel);
		json_decref(nul);
		free(others);
	}
	for (int i = 0; i < n; i++)
		json_decref(suites[i]);
	free(suites);
	PQclear(r);
	return rc;
}

/* ------------------------------------------------------------------ tâches de l'heure */

/* station::utc : « AAAA-MM-JJTHH:MM:SS.mmmZ » */
static bool utc3(const char *pg, char out[48])
{
	int64_t s;
	int32_t ns;
	if (!mh_chrono_from_pg(pg, &s, &ns))
		return false;
	int64_t d = s >= 0 ? s / 86400 : -((-s + 86399) / 86400), sod = s - d * 86400, y, m, dd;
	mh_civil_from_days(d, &y, &m, &dd);
	snprintf(out, 48, "%04" PRId64 "-%02" PRId64 "-%02" PRId64 "T%02" PRId64 ":%02" PRId64 ":%02" PRId64 ".%03dZ",
		 y, m, dd, sod / 3600, sod / 60 % 60, sod % 60, (int)(ns / 1000000 % 1000));
	return true;
}

int mh_notify_expiring_tokens(mh_db *db, uint64_t *n, char *err, size_t el)
{
	*n = 0;
	PGresult *r = mh_q(db, SQL_TOKENS_EXPIRING, 0, nullptr, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int i = 0; i < PQntuples(r); i++) {
		const char *id = PQgetvalue(r, i, 0);
		char exp[48];
		if (!utc3(PQgetvalue(r, i, 2), exp))
			continue;
		char *msg = dupf("jeton %s expire le %s : en demander un nouveau à l'opérateur", id, exp);
		char *data = json_text(
			json_pack("{s:s, s:s, s:s}", "token_id", id, "valid_until_utc", exp, "reason", "expiry"));
		const char *v[3] = {PQgetvalue(r, i, 1), msg, data};
		static const unsigned t[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		if (msg && data)
			PQclear(mh_qt(db, SQL_TOKENS_EVENT, 3, v, nullptr, t)); /* erreur ignorée, comme le Rust */
		free(msg);
		free(data);
	}
	*n = (uint64_t)PQntuples(r);
	PQclear(r);
	return 0;
}

/* rover_rinex::purge_jobs, rover_ppk::purge_jobs : dossiers <archive>/_jobs/<id> retirés. */
static void purge_jobs(mh_db *db, const mh_config *cfg, bool ppk)
{
	const char *v[1] = {"24"};
	static const unsigned t[1] = {MH_OID_INT4};
	PGresult *r = ppk ? mh_qt(db, SQL_PPK_OLD_JOBS, 1, v, nullptr, t) : mh_qt(db, SQL_RINEX_OLD_JOBS, 1, v, nullptr, t);
	for (int i = 0; mh_db_ok(r) && i < PQntuples(r); i++)
		mh_travail_effacer(cfg, PQgetvalue(r, i, 0));
	PQclear(r);
}

void mh_rover_hourly(mh_db *db, const mh_config *cfg)
{
	/* Propre au hub C : calcul PPK resté ouvert plus de 24 h (base injoignable au mauvais moment)
	 * clos ici, sinon la purge, qui part de la fin du travail, ne l'atteindrait jamais. Ses fichiers
	 * partent aussitôt : le journal du rover a déjà ses 24 h (contrat R9). */
	PGresult *r = mh_q(db,
			   "UPDATE ppk_jobs SET state = 'failed', error = 'calcul non terminé en 24 h', finished_at = now()"
			   " WHERE finished_at IS NULL AND created_at < now() - interval '24 hours' RETURNING id",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r))
		mh_warn("PPK : calculs oubliés non clos : %s", r ? PQresultErrorMessage(r) : "base injoignable");
	for (int i = 0; mh_db_ok(r) && i < PQntuples(r); i++)
		mh_travail_effacer(cfg, PQgetvalue(r, i, 0));
	PQclear(r);
	purge_jobs(db, cfg, false);
	purge_jobs(db, cfg, true);
	/* Propre au hub C : dossiers dont le travail n'est plus en base. */
	size_t orphelins = mh_travaux_ramasser(db, cfg);
	if (orphelins)
		mh_info("travaux des rovers : %zu dossier(s) sans travail en base effacé(s)", orphelins);
	char err[512];
	uint64_t n;
	if (mh_notify_expiring_tokens(db, &n, err, sizeof err) != 0)
		mh_warn("avis d'échéance des jetons : %s", err);
	const char *v[1] = {"7"};
	static const unsigned t[1] = {MH_OID_INT4};
	PQclear(mh_qt(db, SQL_RW_EVENTS_PURGE, 1, v, nullptr, t));
}

void mh_rover_start(mh_db *db)
{
	PQclear(mh_q(db, SQL_RW_RINEX_INTERRUPTED, 0, nullptr, nullptr));
}
