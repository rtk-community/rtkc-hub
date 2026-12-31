/*
 * API des stations v1, écritures (crates/hub/src/api/station.rs : write_headers, write_body,
 * refuse_private, parse_utc, check_agents, replay_known, idempotent, telemetry, reference_change,
 * metadata_put). Déduplication durable : (station, Idempotency-Key) → type, empreinte du corps,
 * réponse ; la clé et l'effet sont enregistrés dans la même transaction.
 */
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine.h"
#include "json.h"
#include "log.h"
#include "osnma_hub.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"
#include "station.h"
#include "age_telemetrie.h"
#include "text.h"

#include "mh_common.h"

#define MAX_WRITE_BODY ((size_t)16 * 1024)
#define OID_UUID 2950u
#define OID_BYTEA 17u
#define OID_TSTZ 1184u

/* ------------------------------------------------------------------ outils */

/* Point d'arrêt injectable pour la qualification des reprises après crash
 * (scripts/station-crash-qualif.sh), comme fault_point de api/station.rs : avec
 * HUB_STATION_FAULT=<étape>, l'écriture attend 60 s à cette étape (fil de travail seulement), le
 * temps d'un kill -9. Sans cette variable (production), sans effet. */
static void fault_point(const char *stage)
{
	const char *v = getenv("HUB_STATION_FAULT");
	if (!v || strcmp(v, stage) != 0)
		return;
	mh_warn("HUB_STATION_FAULT : arrêt simulé à l'étape %s", stage);
	struct timespec d = {.tv_sec = 60, .tv_nsec = 0};
	while (nanosleep(&d, &d) != 0)
		;
}

static int cmpkey(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Clés d'un objet dans l'ordre d'un BTreeMap (serde_json::Map) ; tableau alloué (free), ou
 * nullptr si vide ou mémoire. */
static const char **sorted_keys(json_t *o, size_t *n)
{
	*n = json_object_size(o);
	if (!*n)
		return nullptr;
	const char **k = malloc(*n * sizeof *k);
	if (!k) {
		*n = 0;
		return nullptr;
	}
	size_t i = 0;
	const char *key;
	json_t *v;
	json_object_foreach(o, key, v)
	{
		(void)v;
		k[i++] = key;
	}
	qsort(k, *n, sizeof *k, cmpkey);
	return k;
}

static bool str_is(json_t *v, const char *s)
{
	return json_is_string(v) && json_string_length(v) == strlen(s) && !strcmp(json_string_value(v), s);
}

/* Nombre de caractères d'un texte UTF-8 valide. */
static size_t chars(const char *s, size_t n)
{
	size_t k = 0;
	for (size_t i = 0; i < n; i++)
		if (((unsigned char)s[i] & 0xC0) != 0x80)
			k++;
	return k;
}

/* antex_names (OnceLock) : HUB_ANTEX, sinon PPP_ANTEX, lu une fois pour la vie du processus. */
static pthread_once_t antex_once = PTHREAD_ONCE_INIT;
static char **antex_noms;
static size_t antex_n;
static bool antex_ok;

static void antex_charger(void)
{
	const char *p = getenv("HUB_ANTEX");
	if (!p)
		p = getenv("PPP_ANTEX");
	int rc = mh_antex_station_load(p, &antex_noms, &antex_n);
	antex_ok = rc == 1;
	if (antex_ok)
		mh_info("ANTEX : %zu types d'antennes récepteur (%s)", antex_n, p);
	else if (rc < 0)
		mh_log(MH_LOG_WARN, "ANTEX : mémoire insuffisante, type d'antenne non vérifié");
}

/* Vrai et la liste si un ANTEX est déposé. */
static bool station_antex(char ***noms, size_t *n)
{
	pthread_once(&antex_once, antex_charger);
	*noms = antex_noms;
	*n = antex_n;
	return antex_ok;
}

/* write_err (StationError::new) avec un message formaté. */
static void werr(mh_ctx *c, int status, const char *code, const char *msg)
{
	mh_station_error(c, status, code, msg, -1);
}

/* Corps en texte d'entrée de bytea (« \x… ») ; alloué. */
static char *bytea_hex(const char *b, size_t n)
{
	size_t len;
	if (ckd_mul(&len, n, (size_t)2) || ckd_add(&len, len, (size_t)3))
		return nullptr;
	char *o = malloc(len);
	if (!o)
		return nullptr;
	static const char hx[] = "0123456789abcdef";
	o[0] = '\\';
	o[1] = 'x';
	for (size_t i = 0; i < n; i++) {
		o[2 + 2 * i] = hx[(unsigned char)b[i] >> 4];
		o[3 + 2 * i] = hx[(unsigned char)b[i] & 15];
	}
	o[2 + 2 * n] = '\0';
	return o;
}

/* Instant en texte d'entrée de timestamptz (exact à la microseconde). */
static void ts_text(int64_t s, int32_t ns, char out[64])
{
	char t[48];
	if (!mh_utc_fmt(s, 0, t)) {
		snprintf(out, 64, "infinity");
		return;
	}
	/* « AAAA-MM-JJTHH:MM:SS.000Z » → microsecondes explicites */
	t[19] = '\0';
	int64_t us = (int64_t)(ns % 1000000000) / 1000;
	snprintf(out, 64, "%s.%06" PRId64 "+00", t, us);
}

/* ------------------------------------------------------------------ en-têtes et corps */

/* write_headers : 0, la clé (UUID) et la génération attendue, ou -1 et l'erreur écrite. */
static int write_headers(mh_ctx *c, char key[37], int64_t *gen)
{
	const mh_slice *k = mh_header_str(c, "idempotency-key");
	bool ok = false;
	if (k) {
		const char *p = k->p;
		size_t n = k->n;
		while (n && (*p == ' ' || *p == '\t')) {
			p++;
			n--;
		}
		while (n && (p[n - 1] == ' ' || p[n - 1] == '\t'))
			n--;
		ok = mh_uuid_parse(p, n, key);
	}
	if (!ok) {
		werr(c, 400, "idempotency_key_invalid", "en-tête Idempotency-Key (UUID) obligatoire");
		return -1;
	}
	const mh_slice *m = mh_header_str(c, "if-match");
	ok = false;
	if (m) {
		const char *p = m->p;
		size_t n = m->n;
		while (n && (*p == ' ' || *p == '\t')) {
			p++;
			n--;
		}
		while (n && (p[n - 1] == ' ' || p[n - 1] == '\t'))
			n--;
		while (n >= 2 && p[0] == 'W' && p[1] == '/') {
			p += 2;
			n -= 2;
		}
		while (n && *p == '"') {
			p++;
			n--;
		}
		while (n && p[n - 1] == '"')
			n--;
		/* i64::from_str : signe facultatif, chiffres, sans débordement */
		size_t i = 0;
		bool neg = false;
		if (n && (p[0] == '+' || p[0] == '-')) {
			neg = p[0] == '-';
			i = 1;
		}
		if (i < n) {
			int64_t v = 0;
			ok = true;
			for (; ok && i < n; i++) {
				if (p[i] < '0' || p[i] > '9' || ckd_mul(&v, v, (int64_t)10) ||
				    (neg ? ckd_sub(&v, v, (int64_t)(p[i] - '0')) : ckd_add(&v, v, (int64_t)(p[i] - '0'))))
					ok = false;
			}
			*gen = v;
		}
	}
	if (!ok) {
		werr(c, 428, "if_match_required", "en-tête If-Match avec la génération de source obligatoire");
		return -1;
	}
	return 0;
}

static const char *const PRIVATE_KEYS[13] = {"x",	      "y",	  "z",	      "lat",	      "lon",
					     "latitude",       "longitude", "ip_public_seen", "password", "secret",
					     "token",	      "authorization", "coordinates"};

/* refuse_private : 0, ou -1 et 422 écrit. */
static int refuse_private(mh_ctx *c, json_t *v, mh_buf *path)
{
	if (json_is_array(v)) {
		size_t i;
		json_t *x;
		json_array_foreach(v, i, x)
		{
			if (refuse_private(c, x, path) != 0)
				return -1;
		}
		return 0;
	}
	if (!json_is_object(v))
		return 0;
	size_t n;
	const char **keys = sorted_keys(v, &n);
	int rc = 0;
	for (size_t i = 0; rc == 0 && i < n; i++) {
		const char *k = keys[i];
		size_t kl = strlen(k);
		char *low = strdup(k);
		if (!low) {
			rc = -1;
			mh_station_error(c, 500, "internal", "mémoire", -1);
			break;
		}
		for (size_t j = 0; j < kl; j++)
			if (low[j] >= 'A' && low[j] <= 'Z')
				low[j] = (char)(low[j] - 'A' + 'a');
		bool bad = strstr(low, "password") || strstr(low, "secret");
		for (size_t j = 0; !bad && j < 13; j++)
			bad = !strcmp(low, PRIVATE_KEYS[j]);
		free(low);
		size_t plen = path->len;
		mh_buf_putc(path, '.');
		mh_buf_put(path, k, kl);
		if (bad) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "champ refusé : ");
			mh_buf_put(&m, path->data, path->len);
			mh_buf_puts(&m, " (aucune coordonnée, adresse ni secret)");
			werr(c, 422, "private_field_refused", mh_buf_failed(&m) ? "champ refusé" : m.data);
			mh_buf_free(&m);
			rc = -1;
			break;
		}
		rc = refuse_private(c, json_object_get(v, k), path);
		path->len = plen;
		if (path->data)
			path->data[plen] = '\0';
	}
	free(keys);
	return rc;
}

/* write_body : objet du corps (à libérer), ou nullptr et l'erreur écrite. */
static json_t *write_body(mh_ctx *c, const mh_station *s, const char *const *allowed, size_t na)
{
	if (c->body_len > MAX_WRITE_BODY) {
		werr(c, 413, "payload_too_large", "corps de 16 Kio au plus");
		return nullptr;
	}
	json_t *v = nullptr;
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_serde_value(c->body ? c->body : "", c->body_len, &v, &err);
	mh_buf_free(&err);
	if (rc != 0) {
		werr(c, 400, "invalid_json", "corps JSON invalide");
		return nullptr;
	}
	if (!json_is_object(v)) {
		json_decref(v);
		werr(c, 400, "invalid_json", "objet JSON attendu");
		return nullptr;
	}
	size_t n;
	const char **keys = sorted_keys(v, &n);
	for (size_t i = 0; i < n; i++) {
		bool ok = false;
		for (size_t j = 0; !ok && j < na; j++)
			ok = !strcmp(keys[i], allowed[j]);
		if (!ok) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "champ inconnu : ");
			mh_buf_puts(&m, keys[i]);
			werr(c, 422, "payload_fields", mh_buf_failed(&m) ? "champ inconnu" : m.data);
			mh_buf_free(&m);
			free(keys);
			json_decref(v);
			return nullptr;
		}
	}
	free(keys);
	json_t *mp = json_object_get(v, "mountpoint");
	if (!json_is_string(mp) || json_string_length(mp) != strlen(s->mountpoint) ||
	    strcmp(json_string_value(mp), s->mountpoint) != 0) {
		json_decref(v);
		werr(c, 403, "payload_identity", "le point de montage du corps n'est pas celui du jeton");
		return nullptr;
	}
	mh_buf path;
	mh_buf_init(&path, 0);
	mh_buf_putc(&path, '$');
	rc = refuse_private(c, v, &path);
	mh_buf_free(&path);
	if (rc != 0) {
		json_decref(v);
		return nullptr;
	}
	return v;
}

/* parse_utc : vrai et l'instant, ou faux et 422 écrit. */
static bool parse_utc(mh_ctx *c, json_t *v, const char *what, int64_t *s, int32_t *ns)
{
	const char *t = json_is_string(v) ? json_string_value(v) : "";
	size_t n = json_is_string(v) ? json_string_length(v) : 0;
	if (n == 24 && t[23] == 'Z' && t[19] == '.' && mh_rfc3339(t, n, s, ns))
		return true;
	char m[160];
	snprintf(m, sizeof m, "%s : UTC à la milliseconde attendu (AAAA-MM-JJTHH:MM:SS.mmmZ)", what);
	werr(c, 422, "invalid_utc", m);
	return false;
}

/* check_agents : 0, ou -1 et 422 écrit. */
static int check_agents(mh_ctx *c, json_t *v)
{
	char m[400];
	const char *bad = nullptr;
	if (!json_is_object(v)) {
		bad = "objet attendu";
		goto fail;
	}
	size_t n;
	const char **keys = sorted_keys(v, &n);
	for (size_t i = 0; i < n; i++)
		if (strcmp(keys[i], "v") && strcmp(keys[i], "steps") && strcmp(keys[i], "diagnoses") &&
		    strcmp(keys[i], "learning_ratio")) {
			snprintf(m, sizeof m, "agents : champ inconnu %s", keys[i]);
			free(keys);
			werr(c, 422, "agents_shape", m);
			return -1;
		}
	free(keys);
	json_t *d = json_object_get(v, "diagnoses");
	if (!json_is_array(d)) {
		bad = "diagnoses (liste) attendu";
		goto fail;
	}
	if (json_array_size(d) > 20) {
		bad = "20 diagnostics au plus";
		goto fail;
	}
	size_t i;
	json_t *x;
	json_array_foreach(d, i, x)
	{
		if (!json_is_object(x)) {
			bad = "diagnostic : objet attendu";
			goto fail;
		}
		size_t nk;
		const char **ks = sorted_keys(x, &nk);
		for (size_t j = 0; j < nk; j++) {
			const char *k = ks[j];
			json_t *val = json_object_get(x, k);
			bool ok;
			if (!strcmp(k, "class") || !strcmp(k, "family"))
				ok = json_is_string(val) && json_string_length(val) > 0 && json_string_length(val) <= 64;
			else if (!strcmp(k, "level"))
				ok = str_is(val, "info") || str_is(val, "warning") || str_is(val, "critical");
			else if (!strcmp(k, "confidence"))
				ok = json_is_number(val) && json_number_value(val) >= 0.0 && json_number_value(val) <= 1.0;
			else if (!strcmp(k, "agents")) {
				ok = json_is_array(val) && json_array_size(val) <= 8;
				size_t a;
				json_t *y;
				if (ok)
					json_array_foreach(val, a, y)
					{
						if (!json_is_string(y) || json_string_length(y) > 16)
							ok = false;
					}
			} else if (!strcmp(k, "since_utc"))
				ok = json_is_null(val) || (json_is_string(val) && json_string_length(val) <= 32);
			else
				ok = false;
			if (!ok) {
				snprintf(m, sizeof m, "agents : diagnostic : champ %s invalide", k);
				free(ks);
				werr(c, 422, "agents_shape", m);
				return -1;
			}
		}
		free(ks);
	}
	return 0;
fail:
	snprintf(m, sizeof m, "agents : %s", bad);
	werr(c, 422, "agents_shape", m);
	return -1;
}

/* reply_status : réponse JSON des stations, « idempotent-replayed: true » si rejouée ; prend `v`. */
static void reply_status(mh_ctx *c, int status, json_t *v, bool replayed)
{
	if (!v) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return;
	}
	mh_station_reply(c, status, v);
	if (replayed && c->resp.status == status)
		mh_resp_header(&c->resp, "idempotent-replayed", "true");
}

/* StatusCode::from_u16(c as u16) sinon 202. */
static int stored_status(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return 202;
	int64_t v = mh_db_i64(r, row, col);
	uint16_t u = (uint16_t)(uint64_t)v;
	return u >= 100 && u <= 999 ? (int)u : 202;
}

/* replay_known : 1 si la réponse rejouée est écrite, 0 si la clé est nouvelle, -1 et l'erreur. */
static int replay_known(mh_ctx *c, mh_db *db, const mh_station *s, const char *kind, const char *key,
			const char *body_hex)
{
	const char *v[3] = {s->mountpoint, key, body_hex};
	static const unsigned t[3] = {MH_OID_TEXT, OID_UUID, OID_BYTEA};
	PGresult *r = mh_qt(db, SQL_ST_REPLAY, 3, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return -1;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		return 0;
	}
	if (strcmp(PQgetvalue(r, 0, 0), kind) != 0 || !mh_db_bool(r, 0, 1)) {
		PQclear(r);
		werr(c, 422, "idempotency_key_reused", "clé déjà utilisée pour une autre écriture");
		return -1;
	}
	int st = stored_status(r, 0, 2);
	json_t *resp = mh_json_parse_serde(PQgetvalue(r, 0, 3), (size_t)PQgetlength(r, 0, 3));
	PQclear(r);
	reply_status(c, st, resp, true);
	return 1;
}

typedef struct {
	int64_t source_generation, reference_generation;
} gens;

/* Effet d'une écriture : 0, le statut et la réponse (prise), ou -1 et l'erreur écrite. */
typedef int (*effect_fn)(mh_ctx *c, mh_db *db, gens g, void *arg, int *status, json_t **resp);

static int tx_fail(mh_ctx *c, mh_db *db, PGresult *r)
{
	mh_db_rollback(db);
	mh_station_unavailable(c, r);
	return -1;
}

/* idempotent : la réponse (ou l'erreur) est écrite dans tous les cas. */
static void idempotent(mh_ctx *c, mh_db *db, const mh_station *s, const char *kind, const char *key,
		       const char *body_hex, int64_t pre_source, bool has_pre_ref, int64_t pre_ref, effect_fn effect,
		       void *arg)
{
	if (mh_db_begin(db) != 0) {
		mh_station_unavailable(c, nullptr);
		return;
	}
	PGresult *r;
	if (strcmp(kind, "telemetry") == 0) {
		/* Télémétrie : validée sans attendre le disque (un échantillon perdu lors d'une panne
		 * est sans conséquence ; attendre le disque pendant la sauvegarde fait dépasser son
		 * délai à la Station). Les déclarations gardent la validation complète. */
		r = mh_qt(db, SQL_ST_IDEM_SANS_ATTENTE, 0, nullptr, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			tx_fail(c, db, r);
			return;
		}
		PQclear(r);
	}
	const char *v0[1] = {body_hex};
	static const unsigned t0[1] = {OID_BYTEA};
	r = mh_qt(db, SQL_ST_IDEM_HASH, 1, v0, nullptr, t0);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		tx_fail(c, db, r);
		return;
	}
	char hash[72];
	snprintf(hash, sizeof hash, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	const char *v1[4] = {s->mountpoint, key, kind, hash};
	static const unsigned t1[4] = {MH_OID_TEXT, OID_UUID, MH_OID_TEXT, MH_OID_TEXT};
	r = mh_qt(db, SQL_ST_IDEM_INSERT, 4, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		tx_fail(c, db, r);
		return;
	}
	bool mine = !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	const char *vk[2] = {s->mountpoint, key};
	static const unsigned tk[2] = {MH_OID_TEXT, OID_UUID};
	if (!mine) {
		r = mh_qt(db, SQL_ST_IDEM_SEEN, 2, vk, nullptr, tk);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			tx_fail(c, db, r);
			return;
		}
		mh_db_rollback(db);
		if (strcmp(PQgetvalue(r, 0, 0), kind) != 0 || strcmp(PQgetvalue(r, 0, 1), hash) != 0) {
			PQclear(r);
			werr(c, 422, "idempotency_key_reused", "clé déjà utilisée pour une autre écriture");
			return;
		}
		int st = stored_status(r, 0, 2);
		json_t *resp = PQgetisnull(r, 0, 3) ? json_null()
						     : mh_json_parse_serde(PQgetvalue(r, 0, 3), (size_t)PQgetlength(r, 0, 3));
		PQclear(r);
		reply_status(c, st, resp, true);
		return;
	}
	const char *v2[1] = {s->mountpoint};
	static const unsigned t2[1] = {MH_OID_TEXT};
	r = mh_qt(db, SQL_ST_IDEM_STATE, 1, v2, nullptr, t2);
	if (!mh_db_ok(r)) {
		tx_fail(c, db, r);
		return;
	}
	PQclear(r);
	r = mh_qt(db, SQL_ST_IDEM_LOCK, 1, v2, nullptr, t2);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		tx_fail(c, db, r);
		return;
	}
	gens g = {mh_db_i64(r, 0, 0), mh_db_i64(r, 0, 1)};
	PQclear(r);
	char m[200];
	if (g.source_generation != pre_source) {
		mh_db_rollback(db);
		snprintf(m, sizeof m, "génération de source courante : %" PRId64 " (If-Match : %" PRId64 ")",
			 g.source_generation, pre_source);
		werr(c, 412, "generation_mismatch", m);
		return;
	}
	if (has_pre_ref && pre_ref != g.reference_generation) {
		mh_db_rollback(db);
		snprintf(m, sizeof m, "génération de référence courante : %" PRId64, g.reference_generation);
		werr(c, 412, "reference_generation_mismatch", m);
		return;
	}
	int status = 0;
	json_t *resp = nullptr;
	if (effect(c, db, g, arg, &status, &resp) != 0) {
		mh_db_rollback(db);
		return;
	}
	mh_buf rb;
	mh_buf_init(&rb, 0);
	if (mh_json_dump(resp, &rb) != 0) {
		mh_buf_free(&rb);
		json_decref(resp);
		mh_db_rollback(db);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return;
	}
	char sts[16], sg[32], rg[32];
	snprintf(sts, sizeof sts, "%d", status);
	mh_i64s(g.source_generation, sg);
	mh_i64s(g.reference_generation, rg);
	const char *v3[6] = {s->mountpoint, key, sts, rb.data, sg, rg};
	static const unsigned t3[6] = {MH_OID_TEXT, OID_UUID, MH_OID_INT4, MH_OID_JSONB, MH_OID_INT8, MH_OID_INT8};
	r = mh_qt(db, SQL_ST_IDEM_UPDATE, 6, v3, nullptr, t3);
	mh_buf_free(&rb);
	if (!mh_db_ok(r)) {
		json_decref(resp);
		tx_fail(c, db, r);
		return;
	}
	PQclear(r);
	fault_point("before_commit");
	if (mh_db_commit(db) != 0) {
		json_decref(resp);
		mh_station_unavailable(c, nullptr);
		return;
	}
	fault_point("after_commit");
	reply_status(c, status, resp, false);
}

/* Début commun d'une écriture : station, portée, en-têtes, rejeu. 1 : continuer ; 0 : réponse
 * écrite (rejeu ou erreur). `db` et `s` sont alors à rendre par l'appelant. */
static int write_begin(mh_ctx *c, mh_db **db, mh_station *s, const char *scope, const char *kind, char key[37],
		       int64_t *gen, char **body_hex)
{
	memset(s, 0, sizeof *s);
	*body_hex = nullptr;
	*db = mh_db_or_500(c);
	if (!*db)
		return 0;
	if (mh_station_auth(c, *db, s) != 0 || !mh_station_require(c, s, scope) || write_headers(c, key, gen) != 0)
		return 0;
	if (!(*body_hex = bytea_hex(c->body ? c->body : "", c->body_len))) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return 0;
	}
	int rr = replay_known(c, *db, s, kind, key, *body_hex);
	return rr == 0 ? 1 : 0;
}

static void write_end(mh_ctx *c, mh_db *db, mh_station *s, char *body_hex, json_t *m)
{
	free(body_hex);
	json_decref(m);
	mh_station_free(s);
	if (db)
		mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ document 8 */

typedef struct {
	const char *mp;
	const char *key;
	char at[64];
	json_t *doc;
} tel_arg;

/* Contrat 08. Aucun texte de journal ou chemin de disque dans l'alerte. */
bool mh_station_recording_ok(json_t *v)
{
	json_t *state = json_object_get(v, "state");
	json_t *reason = json_object_get(v, "reason");
	json_t *space = json_object_get(v, "free_bytes");
	if (json_object_size(v) != 1u + (reason != nullptr) + (space != nullptr))
		return false;
	if (space && (!json_is_integer(space) || json_integer_value(space) < 0))
		return false;
	if (str_is(state, "paused"))
		return str_is(reason, "space") || str_is(reason, "missing") ||
		       str_is(reason, "unresponsive") || str_is(reason, "io");
	return !reason && (str_is(state, "writing") || str_is(state, "off") || str_is(state, "waiting"));
}

static void enregistrement(mh_db *db, const char *mp, json_t *recording)
{
	char key[200];
	snprintf(key, sizeof key, "station:recording:%s", mp);
	json_t *state = json_object_get(recording, "state");
	if (str_is(state, "writing") || str_is(state, "off")) {
		(void)mh_alert_resolve(db, key);
	} else if (str_is(state, "paused")) {
		char message[320];
		snprintf(message, sizeof message, "%s — enregistrement en pause. Vérifiez le disque et la cause sur la fiche de la base.", mp);
		(void)mh_alert_raise_mp(db, key, "warning", "station", mp, message);
	}
}

static int tel_effect(mh_ctx *c, mh_db *db, gens g, void *arg, int *status, json_t **resp)
{
	(void)g;
	tel_arg *a = arg;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_json_dump(a->doc, &d) != 0) {
		mh_buf_free(&d);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return -1;
	}
	const char *v[3] = {a->mp, a->at, d.data};
	static const unsigned t[3] = {MH_OID_TEXT, OID_TSTZ, MH_OID_JSONB};
	/* La transaction possède le verrou de la base. Ignorer pour l’alerte les relevés
	 * relayés en retard, sans les retirer de l’historique. */
	json_t *rec = json_object_get(a->doc, "recording");
	PGresult *r = rec ? mh_qt(db, SQL_ST_TELEMETRY_INSERT
				     " RETURNING NOT EXISTS (SELECT 1 FROM telemetry WHERE mountpoint=$1 AND at >= $2)",
				     3, v, nullptr, t) :
			    mh_qt(db, SQL_ST_TELEMETRY_INSERT, 3, v, nullptr, t);
	mh_buf_free(&d);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return -1;
	}
	if (rec && PQntuples(r) == 1 && mh_db_bool(r, 0, 0))
		enregistrement(db, a->mp, rec);
	PQclear(r);
	/* OSNMA (propre au hub C) : alerte levée ou résolue avec l'échantillon ; sans la clé (Station qui a
	 * coupé la fonction), l'alerte ouverte est résolue. */
	mh_osnma_telemetrie(db, a->mp, json_object_get(a->doc, "osnma"));
	*status = 202;
	*resp = json_pack("{s:b, s:s, s:s, s:s, s:i, s:s, s:o}", "accepted", true, "kind", "telemetry", "mountpoint", a->mp,
			  "sample_id", a->key, "next_after_s", 60, "time_scale", "UTC", "accepted_at_utc", mh_utc_now_json());
	if (!*resp) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return -1;
	}
	return 0;
}

/* POST /api/v1/station/telemetry */
void mh_h_station_telemetry(mh_ctx *c)
{
	mh_db *db;
	mh_station s;
	char key[37], *hex;
	int64_t gen = 0;
	json_t *m = nullptr;
	if (write_begin(c, &db, &s, "telemetry:write", "telemetry", key, &gen, &hex) != 1)
		goto out;
	/* « osnma » : propre au hub C (osnma_hub.h), annoncé dans `features` de GET /station/status. */
	static const char *const allowed[13] = {"api_version", "mountpoint", "sample_id", "observed_at_utc",
						"time_scale",  "host",	     "network",	  "receiver",
						"services",    "antenna",    "agents",	  "osnma", "recording"};
	if (!(m = write_body(c, &s, allowed, 13)))
		goto out;
	json_t *ag = json_object_get(m, "agents");
	if (ag && check_agents(c, ag) != 0)
		goto out;
	json_t *rec = json_object_get(m, "recording");
	if (rec && !mh_station_recording_ok(rec)) {
		werr(c, 422, "recording_shape", "état de l’enregistrement invalide");
		goto out;
	}
	json_t *osn = json_object_get(m, "osnma");
	const char *os_why = nullptr;
	if (osn && mh_osnma_check(osn, &os_why) != 0) {
		werr(c, 422, "osnma_shape", os_why ? os_why : "osnma : forme invalide");
		goto out;
	}
	if (!str_is(json_object_get(m, "time_scale"), "UTC")) {
		werr(c, 422, "time_scale", "time_scale « UTC » attendu");
		goto out;
	}
	json_t *sid = json_object_get(m, "sample_id");
	char sk[37];
	if (!json_is_string(sid) || !mh_uuid_parse(json_string_value(sid), json_string_length(sid), sk) || strcmp(sk, key)) {
		werr(c, 422, "sample_identity", "sample_id doit être l'UUID de l'en-tête Idempotency-Key");
		goto out;
	}
	int64_t os;
	int32_t ons;
	json_t *ov = json_object_get(m, "observed_at_utc");
	if (!parse_utc(c, ov ? ov : json_null(), "observed_at_utc", &os, &ons))
		goto out;
	int64_t ns;
	int32_t nns;
	mh_now_utc(&ns, &nns);
	double age;
	if (!mh_age_telemetrie(ns, nns, os, ons, &age)) {
		char msg[160];
		snprintf(msg, sizeof msg, "échantillon daté de %.0f s (accepté de −2 s à 1 h)", age);
		werr(c, 422, "telemetry_age", msg);
		goto out;
	}
	tel_arg a = {.mp = s.mountpoint, .key = key, .doc = m};
	ts_text(os, ons, a.at);
	idempotent(c, db, &s, "telemetry", key, hex, gen, false, 0, tel_effect, &a);
out:
	write_end(c, db, &s, hex, m);
}

/* ------------------------------------------------------------------ document 9 */

typedef struct {
	const char *mp, *key, *reason;
	char at[64];
	char eff_utc[48];
	json_t *comment; /* chaîne ou nullptr */
} ref_arg;

static int ref_effect(mh_ctx *c, mh_db *db, gens g, void *arg, int *status, json_t **resp)
{
	ref_arg *a = arg;
	if (a->comment && memchr(json_string_value(a->comment), 0, json_string_length(a->comment))) {
		mh_station_unavailable(c, nullptr); /* texte avec un octet nul : refusé par PostgreSQL */
		return -1;
	}
	char sg[32], rg[32];
	mh_i64s(g.source_generation, sg);
	mh_i64s(g.reference_generation, rg);
	const char *v[7] = {a->mp, a->at, a->reason, a->comment ? json_string_value(a->comment) : nullptr, sg, rg, a->key};
	static const unsigned t[7] = {MH_OID_TEXT, OID_TSTZ, MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8, MH_OID_INT8, OID_UUID};
	PGresult *r = mh_qt(db, SQL_ST_REFCHG_INSERT, 7, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		return -1;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	char msg[256];
	snprintf(msg, sizeof msg, "changement de référence déclaré par la station (%s)", a->reason);
	json_t *data = json_pack("{s:I, s:s, s:s}", "declaration_id", (json_int_t)id, "reason", a->reason,
				 "effective_at_utc", a->eff_utc);
	mh_buf d;
	mh_buf_init(&d, 0);
	if (!data || mh_json_dump(data, &d) != 0) {
		json_decref(data);
		mh_buf_free(&d);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return -1;
	}
	json_decref(data);
	const char *v2[3] = {a->mp, msg, d.data};
	static const unsigned t2[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_ST_REFCHG_EVENT, 3, v2, nullptr, t2);
	mh_buf_free(&d);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return -1;
	}
	PQclear(r);
	*status = 202;
	*resp = json_pack("{s:b, s:s, s:s, s:I, s:I, s:b, s:s, s:s, s:o}", "accepted", true, "kind", "reference_change",
			  "mountpoint", a->mp, "declaration_id", (json_int_t)id, "reference_generation",
			  (json_int_t)g.reference_generation, "applied", false, "note",
			  "déclaration enregistrée ; la nouvelle coordonnée sera lue dans la prochaine 1005", "time_scale",
			  "UTC", "accepted_at_utc", mh_utc_now_json());
	if (!*resp) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return -1;
	}
	return 0;
}

/* POST /api/v1/station/reference-change */
void mh_h_station_reference_change(mh_ctx *c)
{
	mh_db *db;
	mh_station s;
	char key[37], *hex;
	int64_t gen = 0;
	json_t *m = nullptr;
	if (write_begin(c, &db, &s, "reference:declare", "reference_change", key, &gen, &hex) != 1)
		goto out;
	static const char *const allowed[5] = {"mountpoint", "effective_at_utc", "reason", "comment",
					       "expected_reference_generation"};
	if (!(m = write_body(c, &s, allowed, 5)))
		goto out;
	int64_t es;
	int32_t ens;
	json_t *ev = json_object_get(m, "effective_at_utc");
	if (!parse_utc(c, ev ? ev : json_null(), "effective_at_utc", &es, &ens))
		goto out;
	json_t *rv = json_object_get(m, "reason");
	const char *reason = json_is_string(rv) ? json_string_value(rv) : "";
	if (!(str_is(rv, "new_survey") || str_is(rv, "antenna_moved") || str_is(rv, "network_suggestion") ||
	      str_is(rv, "correction"))) {
		werr(c, 422, "reference_reason", "reason : new_survey, antenna_moved, network_suggestion ou correction");
		goto out;
	}
	json_t *cm = json_object_get(m, "comment");
	if (cm && !json_is_null(cm) &&
	    !(json_is_string(cm) && chars(json_string_value(cm), json_string_length(cm)) <= 512)) {
		werr(c, 422, "reference_comment", "commentaire de 512 caractères au plus");
		goto out;
	}
	json_t *er = json_object_get(m, "expected_reference_generation");
	bool has_ref = er && !json_is_null(er);
	if (has_ref && !json_is_integer(er)) {
		werr(c, 422, "reference_generation_format", "expected_reference_generation : entier attendu");
		goto out;
	}
	ref_arg a = {.mp = s.mountpoint, .key = key, .reason = reason, .comment = json_is_string(cm) ? cm : nullptr};
	ts_text(es, ens, a.at);
	if (!mh_utc_fmt(es, ens, a.eff_utc))
		a.eff_utc[0] = '\0';
	idempotent(c, db, &s, "reference_change", key, hex, gen, has_ref, has_ref ? (int64_t)json_integer_value(er) : 0,
		   ref_effect, &a);
out:
	write_end(c, db, &s, hex, m);
}

/* ------------------------------------------------------------------ document 12 */

typedef struct {
	const char *mp;
	int64_t gen;
	bool ssr_mode;
	json_t *doc;
} meta_arg;

static int meta_effect(mh_ctx *c, mh_db *db, gens g, void *arg, int *status, json_t **resp)
{
	(void)g;
	meta_arg *a = arg;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_json_dump(a->doc, &d) != 0) {
		mh_buf_free(&d);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return -1;
	}
	const char *v[2] = {a->mp, d.data};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_ST_META_UPSERT, 2, v, nullptr, t);
	mh_buf_free(&d);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_station_unavailable(c, r);
		return -1;
	}
	int64_t rev = mh_db_i64(r, 0, 0);
	PQclear(r);
	char msg[160], ev[64];
	snprintf(msg, sizeof msg, "métadonnées déclarées par la station (révision %" PRId64 ")", rev);
	snprintf(ev, sizeof ev, "{\"revision\":%" PRId64 "}", rev);
	const char *v2[3] = {a->mp, msg, ev};
	static const unsigned t2[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db, SQL_ST_META_EVENT, 3, v2, nullptr, t2);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		return -1;
	}
	PQclear(r);
	if (a->ssr_mode) {
		const char *v3[1] = {a->mp};
		static const unsigned t3[1] = {MH_OID_TEXT};
		r = mh_qt(db, SQL_ST_META_GINAN, 1, v3, nullptr, t3);
		if (!mh_db_ok(r)) {
			mh_station_unavailable(c, r);
			return -1;
		}
		bool one = !strcmp(PQcmdTuples(r), "1");
		PQclear(r);
		if (one) {
			char det[160];
			snprintf(det, sizeof det, "{\"reason\":\"mode base SSR activé par la Station\",\"revision\":%" PRId64 "}",
				 rev);
			const char *v4[2] = {a->mp, det};
			static const unsigned t4[2] = {MH_OID_TEXT, MH_OID_JSONB};
			r = mh_qt(db, SQL_ST_META_GINAN_LOG, 2, v4, nullptr, t4);
			if (!mh_db_ok(r)) {
				mh_station_unavailable(c, r);
				return -1;
			}
			PQclear(r);
		}
	}
	*status = 200;
	*resp = json_pack("{s:b, s:s, s:s, s:I, s:I, s:s, s:o}", "accepted", true, "kind", "metadata", "mountpoint", a->mp,
			  "revision", (json_int_t)rev, "generation", (json_int_t)a->gen, "time_scale", "UTC",
			  "accepted_at_utc", mh_utc_now_json());
	if (!*resp) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return -1;
	}
	return 0;
}

/* char::is_ascii_graphic ou espace pour chaque caractère */
static bool ascii_graphic_or_space(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (!((s[i] > 0x20 && s[i] < 0x7f) || s[i] == ' '))
			return false;
	return true;
}

/* PUT /api/v1/station/metadata */
void mh_h_station_metadata_put(mh_ctx *c)
{
	mh_db *db;
	mh_station s;
	char key[37], *hex;
	int64_t gen = 0;
	json_t *m = nullptr;
	if (write_begin(c, &db, &s, "metadata:write", "metadata", key, &gen, &hex) != 1)
		goto out;
	static const char *const allowed[8] = {"api_version", "mountpoint",	  "generation", "antenna",
					       "receiver",    "signals_declared", "time_scale", "ssr_mode"};
	if (!(m = write_body(c, &s, allowed, 8)))
		goto out;
	json_t *sm = json_object_get(m, "ssr_mode");
	if (sm && !json_is_boolean(sm)) {
		werr(c, 422, "ssr_mode", "ssr_mode : vrai ou faux");
		goto out;
	}
	json_t *g = json_object_get(m, "generation");
	if (!json_is_integer(g) || (int64_t)json_integer_value(g) != gen) {
		werr(c, 422, "metadata_generation", "generation du corps différente de If-Match");
		goto out;
	}
	json_t *an = json_object_get(m, "antenna");
	if (an) {
		json_t *it = json_is_object(an) ? json_object_get(an, "igs_type") : nullptr;
		json_t *ir = json_is_object(an) ? json_object_get(an, "radome") : nullptr;
		const char *t = json_is_string(it) ? json_string_value(it) : "";
		size_t tl = json_is_string(it) ? json_string_length(it) : 0;
		size_t rl = json_is_string(ir) ? chars(json_string_value(ir), json_string_length(ir)) : 4;
		if (chars(t, tl) > 20 || rl > 4 || !ascii_graphic_or_space(t, tl)) {
			werr(c, 422, "antenna_format", "igs_type : 20 caractères ASCII au plus ; radome : 4 au plus");
			goto out;
		}
		/* Type connu de l'ANTEX IGS (document 12), si le fichier est déposé (HUB_ANTEX, sinon PPP_ANTEX). */
		size_t ta, tn;
		mh_trim_unicode(t, tl, &ta, &tn);
		char **noms;
		size_t nn;
		if (tn && station_antex(&noms, &nn)) {
			const char *r = json_is_string(ir) ? json_string_value(ir) : "NONE";
			size_t rlen = json_is_string(ir) ? json_string_length(ir) : 4;
			mh_buf msg;
			mh_buf_init(&msg, 4096);
			bool connu = mh_antex_station_connu(noms, nn, t, tl, r, rlen, &msg);
			if (!connu || mh_buf_failed(&msg)) {
				if (mh_buf_failed(&msg))
					werr(c, 500, "internal", "mémoire");
				else
					werr(c, 422, "antenna_unknown", msg.data);
				mh_buf_free(&msg);
				goto out;
			}
			mh_buf_free(&msg);
		}
		json_t *h = json_is_object(an) ? json_object_get(an, "arp_height_m") : nullptr;
		if (h && !json_is_null(h) &&
		    !(json_is_number(h) && isfinite(json_number_value(h)) && fabs(json_number_value(h)) < 100.0)) {
			werr(c, 422, "antenna_height", "arp_height_m hors de ±100 m");
			goto out;
		}
	}
	meta_arg a = {.mp = s.mountpoint, .gen = gen, .ssr_mode = json_is_true(sm), .doc = m};
	idempotent(c, db, &s, "metadata", key, hex, gen, false, 0, meta_effect, &a);
out:
	write_end(c, db, &s, hex, m);
}
