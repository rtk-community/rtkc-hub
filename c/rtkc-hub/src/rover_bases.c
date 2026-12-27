/*
 * rover::public_bases (crates/hub/src/api/rover.rs) sans requête HTTP : sert aux routes publiques
 * des rovers (routes_rover_public.c) et à la surveillance des appareils dans mh-poller
 * (rover_events::watch_once).
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gnss_codec/gc_classify.h"

#include "engine.h"
#include "json.h"
#include "outils_routes.h"
#include "rover.h"
#include "rovers_comptes_db.h"
#include "sql_rust.h"
#include "text.h"

#include "near.h"
#include "mh_common.h"

#define FRESH_S 30.0

static const char *system_name(const char *k)
{
	static const char *const m[][2] = {{"G", "GPS"}, {"R", "GLO"}, {"E", "GAL"}, {"C", "BDS"},
					   {"J", "QZS"}, {"S", "SBAS"}, {"I", "IRN"}};
	for (size_t i = 0; i < sizeof m / sizeof m[0]; i++)
		if (!strcmp(k, m[i][0]))
			return m[i][1];
	return k;
}

/* rover::health_class */
static const char *health_class(bool has, int64_t s)
{
	return !has ? "unknown" : s >= 80 ? "good" : s >= 50 ? "fair" : "poor";
}

/* ppp::ref_point_of */
static const char *ref_point_of(const char *stored, const char *antenna)
{
	if (stored) {
		size_t a, n;
		mh_trim_unicode(stored, strlen(stored), &a, &n);
		char l[16];
		if (n < sizeof l) {
			for (size_t i = 0; i < n; i++)
				l[i] = (stored[a + i] >= 'A' && stored[a + i] <= 'Z') ? (char)(stored[a + i] + 32) : stored[a + i];
			l[n] = '\0';
			if (!strcmp(l, "arp"))
				return "arp";
			if (!strcmp(l, "apc_l1") || !strcmp(l, "l1_pc"))
				return "apc_l1";
			if (!strcmp(l, "marker"))
				return "marker";
		}
	}
	if (antenna) {
		size_t a, n;
		mh_trim_unicode(antenna, strlen(antenna), &a, &n);
		if (n) {
			/* survey::is_null_antenna : premier mot (blancs Unicode), en majuscules ASCII */
			size_t w = 0;
			const unsigned char *s = (const unsigned char *)antenna + a;
			while (w < n) {
				size_t k;
				uint32_t cp;
				unsigned char b = s[w];
				k = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
				cp = b < 0x80 ? b
				     : k == 2 ? ((b & 0x1Fu) << 6) | (s[w + 1] & 0x3Fu)
				     : k == 3 ? ((b & 0x0Fu) << 12) | ((s[w + 1] & 0x3Fu) << 6) | (s[w + 2] & 0x3Fu)
					      : ((b & 0x07u) << 18) | ((s[w + 1] & 0x3Fu) << 12) | ((s[w + 2] & 0x3Fu) << 6) |
							(s[w + 3] & 0x3Fu);
				if (mh_uni_space(cp))
					break;
				w += k;
			}
			char word[32];
			bool fits = w < sizeof word;
			for (size_t i = 0; fits && i < w; i++)
				word[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : (char)s[i];
			if (fits) {
				word[w] = '\0';
				if (!strcmp(word, "ADVNULLANTENNA") || !strcmp(word, "NONE") || !strcmp(word, "UNKNOWN"))
					return "apc_l1";
			}
		}
	}
	return "arp";
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int cmp_u16(const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;
	return (x > y) - (x < y);
}

/* u16::from_str */
static bool parse_u16(const char *s, int *out)
{
	if (*s == '+')
		s++;
	if (!*s)
		return false;
	long v = 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9')
			return false;
		v = v * 10 + (*s - '0');
		if (v > 65535)
			return false;
	}
	*out = (int)v;
	return true;
}

void mh_pub_free(pub_base *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		free(b[i].mp);
		free(b[i].state);
		free(b[i].verdict);
		json_decref(b[i].json);
	}
	free(b);
}

static double r2(double v)
{
	return round(v * 100.0) / 100.0;
}

/* Bases que NEAR ne choisit pas (propre au hub C, near.h) : retirées par un opérateur, antenne
 * déplacée, ou réservées aux comptes. Tout le réseau réservé : le caster ne reçoit pas de marque pour
 * les bases réservées une à une, NEAR les sert donc encore. Triées octet par octet. */
#define SQL_HORS_NEAR                                                                              \
	"SELECT mountpoint FROM (SELECT mountpoint FROM base_near WHERE excluded OR moved_at IS NOT NULL\n" \
	" UNION SELECT mountpoint FROM rover_reserved_mounts WHERE NOT EXISTS (SELECT 1 FROM settings\n" \
	"   WHERE key = '" MH_RC_REGLAGE "' AND jsonb_typeof(value) = 'object' AND value->'reserve_all' = 'true'::jsonb)) x\n" \
	" ORDER BY mountpoint COLLATE \"C\""

static bool hors_near(const PGresult *hn, const char *mp)
{
	int lo = 0, hi = PQntuples(hn);
	while (lo < hi) {
		int m = lo + (hi - lo) / 2, c = strcmp(PQgetvalue(hn, m, 0), mp);
		if (c == 0)
			return true;
		if (c < 0)
			lo = m + 1;
		else
			hi = m;
	}
	return false;
}

/* rover::public_bases sans requête : 0 et les bases, ou -1 et `*err` (résultat en erreur, à
 * prendre ; nullptr : mémoire). */
int mh_public_bases_db(mh_db *db, pub_base **out, size_t *nout, PGresult **err)
{
	*out = nullptr;
	*nout = 0;
	*err = nullptr;
	const char *v[1] = {"120"};
	static const unsigned t[1] = {MH_OID_FLOAT8};
	PGresult *r = mh_qt(db, "SELECT * FROM (" SQL_RV_PUBLIC_BASES ") b WHERE NOT EXISTS "
				"(SELECT 1 FROM bases_en_attente a WHERE a.mountpoint=b.mountpoint) ORDER BY b.mountpoint", 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		*err = r;
		return -1;
	}
	PGresult *hn = mh_q(db, SQL_HORS_NEAR, 0, nullptr, nullptr);
	if (!mh_db_ok(hn)) {
		PQclear(r);
		*err = hn;
		return -1;
	}
	int n = PQntuples(r);
	bool actif = mh_near_actif(db);
	pub_base *b = n ? calloc((size_t)n, sizeof *b) : nullptr;
	if (n && !b) {
		PQclear(r);
		PQclear(hn);
		return -1;
	}
	for (int i = 0; i < n; i++) {
		const char *origin = PQgetvalue(r, i, 1), *state = PQgetvalue(r, i, 2);
		json_t *sats = PQgetisnull(r, i, 8) ? nullptr : mh_json_parse_serde(PQgetvalue(r, i, 8), (size_t)PQgetlength(r, i, 8));
		json_t *bands = PQgetisnull(r, i, 9) ? nullptr : mh_json_parse_serde(PQgetvalue(r, i, 9), (size_t)PQgetlength(r, i, 9));
		json_t *msgs = PQgetisnull(r, i, 10) ? nullptr : mh_json_parse_serde(PQgetvalue(r, i, 10), (size_t)PQgetlength(r, i, 10));
		/* systèmes : constellations avec au moins un satellite */
		json_t *systems = json_array(), *signals = json_array(), *messages = json_array();
		const char *k;
		json_t *x;
		size_t ns = 0, nsig = 0, nm = 0, cap_sig = 0;
		size_t cap_s = json_is_object(sats) ? json_object_size(sats) : 0;
		size_t cap_m = json_is_object(msgs) ? json_object_size(msgs) : 0;
		if (json_is_object(bands))
			json_object_foreach(bands, k, x) if (json_is_array(x)) cap_sig += json_array_size(x);
		const char **sv = calloc(cap_s + 1, sizeof *sv), **sg = calloc(cap_sig + 1, sizeof *sg);
		int *mv = calloc(cap_m + 1, sizeof *mv);
		bool mem = !sv || !sg || !mv || !systems || !signals || !messages;
		if (!mem && json_is_object(sats))
			json_object_foreach(sats, k, x) if (json_is_integer(x) && json_integer_value(x) > 0)
				sv[ns++] = system_name(k);
		if (!mem) {
			qsort(sv, ns, sizeof *sv, cmp_str);
			for (size_t j = 0; j < ns; j++)
				mem = mem || json_array_append_new(systems, json_string(sv[j])) != 0;
		}
		if (!mem && json_is_object(bands))
			json_object_foreach(bands, k, x) if (json_is_array(x))
			{
				size_t ai;
				json_t *y;
				json_array_foreach(x, ai, y) if (json_is_string(y)) sg[nsig++] = json_string_value(y);
			}
		if (!mem) {
			qsort(sg, nsig, sizeof *sg, cmp_str);
			for (size_t j = 0; j < nsig; j++)
				if (!j || strcmp(sg[j], sg[j - 1]))
					mem = mem || json_array_append_new(signals, json_string(sg[j])) != 0;
		}
		if (!mem && json_is_object(msgs))
			json_object_foreach(msgs, k, x)
			{
				int m;
				if (parse_u16(k, &m))
					mv[nm++] = m;
			}
		qsort(mv, nm, sizeof *mv, cmp_u16);
		bool any_obs = false, any_ssr = false;
		for (size_t j = 0; !mem && j < nm; j++) {
			mem = json_array_append_new(messages, json_integer(mv[j])) != 0;
			any_obs = any_obs || gc_type_observation((unsigned)mv[j]);
			any_ssr = any_ssr || gc_type_ssr_ou_igs((unsigned)mv[j]);
		}
		free(sv);
		free(sg);
		free(mv);
		if (mem) {
			json_decref(systems);
			json_decref(signals);
			json_decref(messages);
			json_decref(sats);
			json_decref(bands);
			json_decref(msgs);
			PQclear(r);
			PQclear(hn);
			mh_pub_free(b, (size_t)n);
				return -1;
		}
		bool ssr_only = any_ssr && !any_obs, proxy = !strcmp(origin, "proxy");
		bool near = !ssr_only && (proxy || !strcmp(state, "validation") || !strcmp(state, "active") ||
					  !strcmp(state, "degraded")) &&
			    !hors_near(hn, PQgetvalue(r, i, 0));
		double lat = strtod(PQgetvalue(r, i, 4), nullptr), lon = strtod(PQgetvalue(r, i, 5), nullptr);
		bool has_age = !PQgetisnull(r, i, 6);
		double age = has_age ? strtod(PQgetvalue(r, i, 6), nullptr) : 0.0;
		bool fresh = has_age && age < FRESH_S;
		json_t *igs = PQgetisnull(r, i, 13) ? nullptr : json_true();
		const char *sq = !igs ? "unknown" : mh_db_bool(r, i, 13) ? "good" : "degraded";
		json_decref(igs);
		const char *rf = mh_ppp_frame_of(PQgetisnull(r, i, 14) ? nullptr : PQgetvalue(r, i, 14));
		const char *rp = ref_point_of(PQgetisnull(r, i, 15) ? nullptr : PQgetvalue(r, i, 15),
					      PQgetisnull(r, i, 16) ? nullptr : PQgetvalue(r, i, 16));
		b[i].mp = strdup(PQgetvalue(r, i, 0));
		b[i].lat = lat;
		b[i].lon = lon;
		b[i].kind = ssr_only ? "corrections" : proxy ? "relay" : "real";
		b[i].health = health_class(!PQgetisnull(r, i, 7), PQgetisnull(r, i, 7) ? 0 : mh_db_i64(r, i, 7));
		b[i].signal_quality = sq;
		b[i].reference_frame = rf;
		b[i].reference_point = rp;
		b[i].state = strdup(state);
		b[i].verdict = strdup(PQgetvalue(r, i, 12));
		b[i].fresh = fresh;
		b[i].has_age = has_age;
		b[i].age_s = age;
		b[i].reference_generation = mh_db_i64(r, i, 11);
		b[i].near_eligible = near;
		b[i].json = json_pack(
			"{s:s, s:s, s:s, s:{s:f, s:f, s:f}, s:s, s:s, s:b, s:o, s:o, s:o, s:o, s:I, s:s, s:b, s:s, s:s, s:s}",
			"mountpoint", PQgetvalue(r, i, 0), "network", proxy ? PQgetvalue(r, i, 3) : "local", "kind",
			ssr_only ? "corrections" : proxy ? "relay" : "real", "approx", "lat", r2(lat), "lon", r2(lon),
			"precision_deg", 0.01, "state", state, "health",
			health_class(!PQgetisnull(r, i, 7), PQgetisnull(r, i, 7) ? 0 : mh_db_i64(r, i, 7)), "fresh", fresh,
			"age_s", has_age ? json_real(round(age * 10.0) / 10.0) : json_null(), "systems", systems, "signals",
			signals, "messages", messages, "reference_generation", (json_int_t)mh_db_i64(r, i, 11),
			"position_verdict", PQgetvalue(r, i, 12), "served_by_near", actif && near, "signal_quality", sq,
			"reference_frame", rf, "reference_point", rp);
		json_decref(sats);
		json_decref(bands);
		json_decref(msgs);
		if (!b[i].mp || !b[i].json || !b[i].state || !b[i].verdict) {
			PQclear(r);
			PQclear(hn);
			mh_pub_free(b, (size_t)n);
				return -1;
		}
	}
	PQclear(r);
	PQclear(hn);
	*out = b;
	*nout = (size_t)n;
	return 0;
}


/* rover_events::emit : séquence contiguë par appareil, dans une transaction. 0, ou -1. */
int mh_rover_emit(mh_db *db, const char *device, const char *kind, const char *sev, const int64_t *session,
		  const char *mp, const char *data, const char *message)
{
	if (mh_db_begin(db) != 0)
		return -1;
	const char *v[1] = {device};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RE_EMIT_SEQ, 1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		mh_db_rollback(db);
		return -1;
	}
	char seq[32], sid[32];
	snprintf(seq, sizeof seq, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	if (session)
		snprintf(sid, sizeof sid, "%" PRId64, *session);
	const char *v2[8] = {device, seq, kind, sev, session ? sid : nullptr, mp, data, message};
	static const unsigned t2[8] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT,  MH_OID_TEXT,
				       MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB, MH_OID_TEXT};
	r = mh_qt(db, SQL_RE_EMIT_INSERT, 8, v2, nullptr, t2);
	if (!mh_db_ok(r)) {
		PQclear(r);
		mh_db_rollback(db);
		return -1;
	}
	PQclear(r);
	return mh_db_commit(db);
}

