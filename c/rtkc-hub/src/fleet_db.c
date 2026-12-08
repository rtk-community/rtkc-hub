/*
 * Agent réseau du hub : parties qui lisent la base (fleet::compute, compute_fresh, tick) et
 * cache partagé de 30 s. Fonctions pures : fleet.c.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "chrono.h"
#include "comptes.h"
#include "fleet.h"
#include "json.h"
#include "log.h"
#include "prive.h"

#include "mh_common.h"

static const char *const VERDICTS[4] = {"moved", "network", "equipment", "silent"};

static bool eq(const char *s, size_t n, const char *lit)
{
	return n == strlen(lit) && !memcmp(s, lit, n);
}

static void now_secs_text(char out[64])
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	if (!mh_chrono_secs((int64_t)t.tv_sec, (int32_t)t.tv_nsec, out))
		snprintf(out, 64, "1970-01-01T00:00:00Z");
}

json_t *mh_fleet_compute_fresh(mh_db *db, char *err, size_t el)
{
	json_t *fleet = nullptr, *events = nullptr, *stations = nullptr;
	mh_fleet_watch *w = nullptr;
	mh_fleet_station *s = nullptr;
	json_t **parsed = nullptr;
	char (*ats)[64] = nullptr;
	int nw = 0, ns = 0;
	PGresult *rs = nullptr;
	PGresult *rw = mh_q(db,
			    "SELECT w.mountpoint, w.verdict, w.evidence FROM base_watch w JOIN bases b USING (mountpoint)\n"
			    "          WHERE w.updated_at > now() - interval '5 minutes'\n"
			    "            AND b.state IN ('active', 'degraded', 'quarantine')",
			    0, nullptr, nullptr);
	if (!mh_db_ok(rw)) {
		snprintf(err, el, "%s", PQresultErrorMessage(rw));
		goto out;
	}
	rs = mh_q(db,
		  /* Par base, la dernière télémétrie du quart d'heure, lue par l'index (base, date) :
		   * l'ancien DISTINCT ON parcourait tout l'historique de la télémétrie. */
		  "SELECT b.mountpoint, t.at, t.agents FROM bases b\n"
		  "          CROSS JOIN LATERAL (\n"
		  "            SELECT at, data->'agents' AS agents FROM telemetry\n"
		  "             WHERE mountpoint = b.mountpoint AND at > now() - interval '15 minutes' AND data ? 'agents'\n"
		  "             ORDER BY at DESC LIMIT 1) t\n"
		  "          ORDER BY b.mountpoint",
		  0, nullptr, nullptr);
	if (!mh_db_ok(rs)) {
		snprintf(err, el, "%s", PQresultErrorMessage(rs));
		goto out;
	}
	nw = PQntuples(rw);
	ns = PQntuples(rs);
	w = calloc((size_t)nw + 1, sizeof *w);
	s = calloc((size_t)ns + 1, sizeof *s);
	parsed = calloc((size_t)nw + (size_t)ns + 1, sizeof *parsed);
	ats = calloc((size_t)ns + 1, sizeof *ats);
	if (!w || !s || !parsed || !ats) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	for (int i = 0; i < nw; i++) {
		if (!PQgetisnull(rw, i, 2))
			parsed[i] = mh_json_parse_serde(PQgetvalue(rw, i, 2), (size_t)PQgetlength(rw, i, 2));
		w[i] = (mh_fleet_watch){PQgetvalue(rw, i, 0), PQgetvalue(rw, i, 1), parsed[i]};
	}
	for (int i = 0; i < ns; i++) {
		if (!PQgetisnull(rs, i, 2))
			parsed[nw + i] = mh_json_parse_serde(PQgetvalue(rs, i, 2), (size_t)PQgetlength(rs, i, 2));
		int64_t sec;
		int32_t ns_;
		bool has_at = mh_chrono_from_pg(PQgetvalue(rs, i, 1), &sec, &ns_) && mh_chrono_secs(sec, ns_, ats[i]);
		s[i] = (mh_fleet_station){PQgetvalue(rs, i, 0), parsed[nw + i], has_at ? ats[i] : nullptr};
	}
	if (mh_fleet_correlate(w, (size_t)nw, s, (size_t)ns, &events, &stations) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	char at[64];
	now_secs_text(at);
	fleet = json_pack("{s:s, s:I, s:I, s:o, s:o}", "at_utc", at, "watched", (json_int_t)nw, "reporting",
			  (json_int_t)ns, "events", events, "stations", stations);
	events = stations = nullptr;
	if (!fleet)
		snprintf(err, el, "mémoire");
out:
	if (parsed)
		for (int i = 0; i < nw + ns; i++)
			json_decref(parsed[i]);
	free(parsed);
	free(ats);
	free(w);
	free(s);
	json_decref(events);
	json_decref(stations);
	PQclear(rw);
	PQclear(rs);
	return fleet;
}

/* ---- cache de 30 s partagé (voir fleet.h) ---- */

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Fichier du cache dans le dossier privé du hub (prive.h ; audit de décembre 2026, P-08) : il
 * était dans le dossier du caster, qu'un autre conteneur écrit, et relu sans contrôle (contenu
 * forgé servi à l'équipe et à l'agent IA). Taille bornée à la lecture. */
#define CACHE_MAX ((size_t)16 * 1024 * 1024)

static bool cache_path(const mh_config *cfg, char *p, size_t n)
{
	return cfg && mh_prive_chemin(cfg, "fleet-cache.json", p, n) == 0;
}

static json_t *cache_read(const mh_config *cfg)
{
	char p[4200];
	if (!cache_path(cfg, p, sizeof p))
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, 0);
	json_t *root = mh_prive_lire(p, CACHE_MAX, &b) == 0 ? json_loadb(b.data ? b.data : "", b.len, JSON_DECODE_ANY, nullptr)
							      : nullptr;
	mh_buf_free(&b);
	if (!root)
		return nullptr;
	json_t *t = json_object_get(root, "mono_ms"), *f = json_object_get(root, "fleet");
	json_t *out = nullptr;
	if (t && json_is_integer(t) && f && json_is_object(f)) {
		int64_t age = mono_ms() - (int64_t)json_integer_value(t);
		if (age >= 0 && age < 30000)
			out = json_incref(f);
	}
	json_decref(root);
	return out;
}

static void cache_write(const mh_config *cfg, json_t *fleet)
{
	char p[4200];
	if (!cache_path(cfg, p, sizeof p))
		return;
	json_t *root = json_pack("{s:I, s:O}", "mono_ms", (json_int_t)mono_ms(), "fleet", fleet);
	if (!root)
		return;
	char *t = json_dumps(root, JSON_COMPACT | JSON_REAL_PRECISION(17));
	if (!t || mh_prive_ecrire(p, t, strlen(t)) != 0)
		mh_warn("cache de l'agent réseau : %s", t ? strerror(errno) : "mémoire");
	free(t);
	json_decref(root);
}

json_t *mh_fleet_compute(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	json_t *f = cache_read(cfg);
	if (f)
		return f;
	f = mh_fleet_compute_fresh(db, err, el);
	if (f)
		cache_write(cfg, f);
	return f;
}

int mh_fleet_tick(mh_db *db, const mh_config *cfg, mh_common_mode *out, char *err, size_t el)
{
	*out = (mh_common_mode){0};
	json_t *f = mh_fleet_compute_fresh(db, err, el);
	if (!f)
		return -1;
	cache_write(cfg, f);
	PGresult *r = mh_q(db, "SELECT key FROM alerts WHERE key LIKE 'fleet:%' AND resolved_at IS NULL", 0, nullptr,
			   nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", PQresultErrorMessage(r));
		PQclear(r);
		json_decref(f);
		return -1;
	}
	const json_t *events = json_object_get(f, "events");
	size_t nk = json_array_size(events), kk = 0;
	char **now_keys = calloc(nk + 1, sizeof *now_keys);
	size_t i;
	const json_t *e;
	json_array_foreach(events, i, e)
	{
		const json_t *fam = json_object_get(e, "family");
		mh_buf key, msg, data;
		mh_buf_init(&key, 0);
		mh_buf_init(&msg, 0);
		mh_buf_init(&data, 0);
		mh_buf_puts(&key, "fleet:");
		mh_buf_put(&key, json_string_value(fam), json_string_length(fam));
		mh_buf_putc(&key, 0);
		if (now_keys && !mh_buf_failed(&key))
			now_keys[kk++] = strdup(key.data);
		mh_buf_putf(&msg, "mode commun sur le réseau : %s sur %" JSON_INTEGER_FORMAT " bases sur %" JSON_INTEGER_FORMAT
				  " ; cause probable : %s",
			    json_string_value(json_object_get(e, "label")),
			    json_integer_value(json_object_get(e, "count")),
			    json_integer_value(json_object_get(e, "total")),
			    json_string_value(json_object_get(e, "cause")));
		mh_buf_putc(&msg, 0);
		json_t *d = json_pack("{s:O, s:O, s:O, s:O, s:O}", "family", fam, "count", json_object_get(e, "count"),
				      "total", json_object_get(e, "total"), "mountpoints",
				      json_object_get(e, "mountpoints"), "sources", json_object_get(e, "sources"));
		bool ok = d && mh_json_dump(d, &data) == 0;
		json_decref(d);
		mh_buf_putc(&data, 0);
		if (ok && !mh_buf_failed(&key) && !mh_buf_failed(&msg) && !mh_buf_failed(&data)) {
			if (mh_alert_raise_data(db, key.data, json_string_value(json_object_get(e, "level")), "agents",
						nullptr, msg.data, data.data))
				mh_warn("agent réseau : mode commun (%s)", json_string_value(json_object_get(e, "label")));
		}
		mh_buf_free(&key);
		mh_buf_free(&msg);
		mh_buf_free(&data);
	}
	for (int k = 0; k < PQntuples(r); k++) {
		const char *key = PQgetvalue(r, k, 0);
		bool keep = !now_keys; /* mémoire : rien n'est résolu */
		for (size_t j = 0; j < kk && !keep; j++)
			keep = now_keys[j] && !strcmp(now_keys[j], key);
		if (keep)
			continue;
		(void)mh_alert_resolve(db, key);
		mh_info("agent réseau : mode commun résolu (%s)", key);
	}
	PQclear(r);
	for (size_t j = 0; j < kk; j++)
		free(now_keys[j]);
	free(now_keys);
	/* fleet::common_mode */
	for (int v = 0; v < 4; v++) {
		const char *fam = mh_fleet_verdict_family(VERDICTS[v]);
		json_array_foreach(events, i, e)
		{
			const json_t *ef = json_object_get(e, "family");
			if (!eq(json_string_value(ef), json_string_length(ef), fam))
				continue;
			mh_buf n;
			mh_buf_init(&n, 0);
			mh_buf_putf(&n,
				    "mode commun : %" JSON_INTEGER_FORMAT " bases sur %" JSON_INTEGER_FORMAT
				    " au même moment (%s) ; cause probable : %s",
				    json_integer_value(json_object_get(e, "count")),
				    json_integer_value(json_object_get(e, "total")),
				    json_string_value(json_object_get(e, "label")),
				    json_string_value(json_object_get(e, "cause")));
			mh_buf_putc(&n, 0);
			if (!mh_buf_failed(&n))
				out->note[v] = mh_buf_steal(&n, nullptr);
			mh_buf_free(&n);
			break;
		}
	}
	json_decref(f);
	return 0;
}

