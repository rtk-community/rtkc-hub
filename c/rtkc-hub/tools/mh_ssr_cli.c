/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Commandes ssr_* de mh-service-cli (comparaison avec l'oracle Rust, tools/compare_ssr.py) :
 * ssr.c, ssr_db.c et ssr_service.c, mêmes paramètres et mêmes réponses que l'oracle
 * (oracle-gnss/src/ssr.rs).
 *   ssr_calc JSON    parties sans base de ssr.rs
 *   ssr_db JSON      accès à la base de ssr.rs
 *   ssr_debut JSON   début d'un scénario du service (Config, réserve de 5 connexions, boucle neuve)
 *   ssr_phase JSON   heure (fixe l'heure du service), pas (un tour de la boucle de main),
 *                    attendre (lecteurs), etat (état en mémoire)
 *   ssr_fin          fin du scénario (lecteurs arrêtés, réserve fermée)
 */
#include "mh_ssr_cli.h"

#include <errno.h>
#include <inttypes.h>
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "json.h"
#include "engine.h"
#include "ssr.h"
#include "ssr_db.h"
#include "ssr_service.h"
#include "text.h"
#include "gnss_codec/gc_sat.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ lecture */

static int hexv(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static json_t *arg_json(const char *h)
{
	size_t n = strlen(h);
	if (!strcmp(h, "-") || n % 2)
		return nullptr;
	char *t = malloc(n / 2 + 1);
	if (!t)
		return nullptr;
	for (size_t i = 0; i < n / 2; i++) {
		int a = hexv(h[2 * i]), b = hexv(h[2 * i + 1]);
		if (a < 0 || b < 0) {
			free(t);
			return nullptr;
		}
		t[i] = (char)(a * 16 + b);
	}
	json_t *j = mh_utf8_valid(t, n / 2) ? json_loadb(t, n / 2, JSON_DECODE_ANY, nullptr) : nullptr;
	free(t);
	return j;
}

/* Chaîne JSON sans NUL ; `nullable` : null ou absente → *out = nullptr. */
static bool js(const json_t *o, const char *k, bool nullable, const char **out)
{
	json_t *v = json_object_get(o, k);
	*out = nullptr;
	if (nullable && (!v || json_is_null(v)))
		return true;
	if (!json_is_string(v) || strlen(json_string_value(v)) != json_string_length(v))
		return false;
	*out = json_string_value(v);
	return true;
}

static bool jdup(const json_t *o, const char *k, bool nullable, char **out)
{
	const char *s;
	*out = nullptr;
	if (!js(o, k, nullable, &s))
		return false;
	if (!s)
		return true;
	return (*out = strdup(s)) != nullptr;
}

static bool jbits(const json_t *v, double *x)
{
	if (!json_is_string(v))
		return false;
	char *end;
	errno = 0;
	unsigned long long b = strtoull(json_string_value(v), &end, 16);
	if (errno || *end || end == json_string_value(v))
		return false;
	uint64_t u = b;
	memcpy(x, &u, sizeof *x);
	return true;
}

static bool jbool(const json_t *o, const char *k, bool *out)
{
	json_t *v = json_object_get(o, k);
	if (!json_is_boolean(v))
		return false;
	*out = json_is_true(v);
	return true;
}

static bool ji64(const json_t *o, const char *k, int64_t *out)
{
	json_t *v = json_object_get(o, k);
	if (!json_is_integer(v))
		return false;
	*out = (int64_t)json_integer_value(v);
	return true;
}

static bool ji32(const json_t *o, const char *k, int32_t *out)
{
	int64_t x;
	if (!ji64(o, k, &x) || x < INT32_MIN || x > INT32_MAX)
		return false;
	*out = (int32_t)x;
	return true;
}

/* u64 écrit en décimal dans une chaîne (str::parse::<u64> du Rust : chiffres, « + » admis). */
static bool ju64v(const json_t *v, uint64_t *out)
{
	if (!json_is_string(v))
		return false;
	const char *s = json_string_value(v);
	if (*s == '+')
		s++;
	if (*s < '0' || *s > '9')
		return false;
	char *end;
	errno = 0;
	unsigned long long x = strtoull(s, &end, 10);
	if (errno || *end || (size_t)(end - json_string_value(v)) != json_string_length(v))
		return false;
	*out = x;
	return true;
}

/* Entier JSON positif (nombre). */
static bool jnat(const json_t *v, uint64_t *out)
{
	if (json_is_integer(v) && json_integer_value(v) >= 0) {
		*out = (uint64_t)json_integer_value(v);
		return true;
	}
	return false;
}

static bool ju64(const json_t *o, const char *k, uint64_t *out)
{
	return ju64v(json_object_get(o, k), out);
}

static bool config_of(const json_t *v, mh_ssr_config *c)
{
	*c = (mh_ssr_config){0};
	bool ok = jbool(v, "enabled", &c->enabled) && jdup(v, "output_mountpoint", false, &c->output_mountpoint) &&
		  jdup(v, "output_password", false, &c->output_password) &&
		  jbits(json_object_get(v, "update_interval_s"), &c->update_interval_s) &&
		  jbits(json_object_get(v, "max_clock_dev_m"), &c->max_clock_dev_m) &&
		  jbits(json_object_get(v, "max_orbit_dev_m"), &c->max_orbit_dev_m) &&
		  ji32(v, "min_providers", &c->min_providers) && jdup(v, "phase_bias_from", true, &c->phase_bias_from) &&
		  ji32(v, "provider_id", &c->provider_id) && ji32(v, "solution_id", &c->solution_id) &&
		  jdup(v, "ppp_mountpoint", true, &c->ppp_mountpoint) &&
		  jbits(json_object_get(v, "ppp_interval_s"), &c->ppp_interval_s) &&
		  jbits(json_object_get(v, "ppp_log_interval_s"), &c->ppp_log_interval_s) &&
		  jbits(json_object_get(v, "ppp_offset_warn_m"), &c->ppp_offset_warn_m) && jbool(v, "ppp_ar", &c->ppp_ar) &&
		  jbool(v, "atmo_enabled", &c->atmo_enabled) && jbool(v, "ppp_iono_constraint", &c->ppp_iono_constraint) &&
		  jbool(v, "eph_enabled", &c->eph_enabled) && jdup(v, "eph_mountpoint", false, &c->eph_mountpoint) &&
		  jbool(v, "ginan_enabled", &c->ginan_enabled) && jdup(v, "ginan_mountpoint", false, &c->ginan_mountpoint) &&
		  jdup(v, "ginan_orbit_mountpoint", true, &c->ginan_orbit_mountpoint);
	if (!ok)
		mh_ssr_config_free(c);
	return ok;
}

static bool source_of(const json_t *v, mh_ssr_source *s)
{
	*s = (mh_ssr_source){0};
	json_t *port = json_object_get(v, "port");
	bool ok = ji64(v, "id", &s->id) && jdup(v, "name", false, &s->name) && jdup(v, "kind", false, &s->kind) &&
		  jdup(v, "host", true, &s->host) && jdup(v, "mountpoint", false, &s->mountpoint) &&
		  jdup(v, "auth_env", true, &s->auth_env) && jdup(v, "username", true, &s->username) &&
		  jdup(v, "password", true, &s->password) && jbits(json_object_get(v, "weight"), &s->weight) &&
		  jbool(v, "enabled", &s->enabled) && jdup(v, "failover_group", true, &s->failover_group) &&
		  ji32(v, "priority", &s->priority) && jbool(v, "tls", &s->tls);
	if (ok && port && !json_is_null(port)) {
		s->has_port = true;
		ok = ji32(v, "port", &s->port);
	}
	if (!ok)
		mh_ssr_source_free(s);
	return ok;
}

static bool opt_bits(const json_t *v, bool *has, double *x)
{
	*has = false;
	if (!v || json_is_null(v))
		return true;
	*has = true;
	return jbits(v, x);
}

static bool stats_of(const json_t *v, mh_ssr_stats *s)
{
	*s = (mh_ssr_stats){0};
	uint64_t n_sats, n_orbit, n_clock, n_code, n_phase, n_eph;
	bool ok = ju64(v, "bytes", &s->bytes) && ju64(v, "frames", &s->frames) && ju64(v, "messages", &s->messages) &&
		  ju64(v, "n_sats", &n_sats) && ju64(v, "n_orbit", &n_orbit) && ju64(v, "n_clock", &n_clock) &&
		  ju64(v, "n_code_bias", &n_code) && ju64(v, "n_phase_bias", &n_phase) && ju64(v, "n_eph", &n_eph) &&
		  opt_bits(json_object_get(v, "age_orbit_s"), &s->has_age_orbit, &s->age_orbit_s) &&
		  opt_bits(json_object_get(v, "age_clock_s"), &s->has_age_clock, &s->age_clock_s) &&
		  ji64(v, "last_rx_ms", &s->last_rx_ms) && ju64(v, "stale_rejected", &s->stale_rejected) &&
		  ju64(v, "older_ignored", &s->older_ignored);
	if (!ok)
		return false;
	s->n_sats = (size_t)n_sats;
	s->n_orbit = (size_t)n_orbit;
	s->n_clock = (size_t)n_clock;
	s->n_code_bias = (size_t)n_code;
	s->n_phase_bias = (size_t)n_phase;
	s->n_eph = (size_t)n_eph;
	json_t *p = json_object_get(v, "provider_id"), *so = json_object_get(v, "solution_id");
	uint64_t x;
	if (p && !json_is_null(p)) {
		if (!jnat(p, &x) || x > UINT16_MAX)
			return false;
		s->has_provider_id = true;
		s->provider_id = (uint16_t)x;
	}
	if (so && !json_is_null(so)) {
		if (!jnat(so, &x) || x > UINT8_MAX)
			return false;
		s->has_solution_id = true;
		s->solution_id = (uint8_t)x;
	}
	const char *crs, *chk;
	if (!js(v, "crs_announced", true, &crs) || !js(v, "crs_check", true, &chk))
		return false;
	if (crs && !(s->crs_announced = strdup(crs)))
		return false;
	if (chk) {
		static const char *const k[] = {"ok", "different", "inconnu"};
		for (size_t i = 0; i < 3 && !s->crs_check; i++)
			if (!strcmp(chk, k[i]))
				s->crs_check = k[i];
		if (!s->crs_check)
			return false;
	}
	json_t *mc = json_object_get(v, "msg_counts");
	if (!json_is_array(mc))
		return false;
	for (size_t i = 0; i < json_array_size(mc); i++) {
		json_t *e = json_array_get(mc, i);
		uint64_t t, n;
		if (!jnat(json_array_get(e, 0), &t) || t > UINT16_MAX || !ju64v(json_array_get(e, 1), &n))
			return false;
		/* BTreeMap::insert : la dernière valeur d'un type l'emporte */
		bool found = false;
		for (size_t k = 0; k < s->n_msg_counts; k++)
			if (s->msg_counts[k].type == t) {
				s->msg_counts[k].n = n;
				found = true;
			}
		if (found)
			continue;
		if (mh_ssr_stats_count(s, (uint16_t)t) != 0)
			return false;
		for (size_t k = 0; k < s->n_msg_counts; k++)
			if (s->msg_counts[k].type == t)
				s->msg_counts[k].n = n;
	}
	return true;
}

/* ------------------------------------------------------------------ écriture */

static void w_hz(mh_buf *o, const char *s, size_t n)
{
	if (!n)
		mh_buf_putc(o, '-');
	for (size_t i = 0; i < n; i++)
		mh_buf_putf(o, "%02x", (unsigned char)s[i]);
}

static void w_s(mh_buf *o, const char *s)
{
	w_hz(o, s, strlen(s));
}

static void w_os(mh_buf *o, const char *s)
{
	if (s)
		w_s(o, s);
	else
		mh_buf_putc(o, '~');
}

static void w_bits(mh_buf *o, double x)
{
	if (isnan(x)) {
		mh_buf_puts(o, "nan");
		return;
	}
	uint64_t u;
	memcpy(&u, &x, sizeof u);
	mh_buf_putf(o, "%016" PRIx64, u);
}

static void w_obits(mh_buf *o, bool has, double x)
{
	if (has)
		w_bits(o, x);
	else
		mh_buf_putc(o, '~');
}

static void w_b(mh_buf *o, bool b)
{
	mh_buf_putc(o, b ? '1' : '0');
}

static void sp(mh_buf *o)
{
	mh_buf_putc(o, ' ');
}

static void config_line(mh_buf *o, const mh_ssr_config *c)
{
	w_b(o, c->enabled);
	sp(o);
	w_s(o, c->output_mountpoint);
	sp(o);
	w_s(o, c->output_password);
	sp(o);
	w_bits(o, c->update_interval_s);
	sp(o);
	w_bits(o, c->max_clock_dev_m);
	sp(o);
	w_bits(o, c->max_orbit_dev_m);
	mh_buf_putf(o, " %" PRId32 " ", c->min_providers);
	w_os(o, c->phase_bias_from);
	mh_buf_putf(o, " %" PRId32 " %" PRId32 " ", c->provider_id, c->solution_id);
	w_os(o, c->ppp_mountpoint);
	sp(o);
	w_bits(o, c->ppp_interval_s);
	sp(o);
	w_bits(o, c->ppp_log_interval_s);
	sp(o);
	w_bits(o, c->ppp_offset_warn_m);
	sp(o);
	w_b(o, c->ppp_ar);
	sp(o);
	w_b(o, c->atmo_enabled);
	sp(o);
	w_b(o, c->ppp_iono_constraint);
	sp(o);
	w_b(o, c->eph_enabled);
	sp(o);
	w_s(o, c->eph_mountpoint);
	sp(o);
	w_b(o, c->ginan_enabled);
	sp(o);
	w_s(o, c->ginan_mountpoint);
	sp(o);
	w_os(o, c->ginan_orbit_mountpoint);
}

static void source_line(mh_buf *o, const mh_ssr_source *s)
{
	mh_buf_putf(o, "%" PRId64 " ", s->id);
	w_s(o, s->name);
	sp(o);
	w_s(o, s->kind);
	sp(o);
	w_os(o, s->host);
	if (s->has_port)
		mh_buf_putf(o, " %" PRId32 " ", s->port);
	else
		mh_buf_puts(o, " ~ ");
	w_s(o, s->mountpoint);
	sp(o);
	w_os(o, s->auth_env);
	sp(o);
	w_os(o, s->username);
	sp(o);
	w_os(o, s->password);
	sp(o);
	w_bits(o, s->weight);
	sp(o);
	w_b(o, s->enabled);
	sp(o);
	w_os(o, s->failover_group);
	mh_buf_putf(o, " %" PRId32 " ", s->priority);
	w_b(o, s->tls);
}

static void stats_line(mh_buf *o, const mh_ssr_stats *s)
{
	mh_buf_putf(o, "%" PRIu64 " %" PRIu64 " %" PRIu64 " ", s->bytes, s->frames, s->messages);
	if (!s->n_msg_counts)
		mh_buf_putc(o, '-');
	for (size_t i = 0; i < s->n_msg_counts; i++)
		mh_buf_putf(o, "%s%u:%" PRIu64, i ? "," : "", (unsigned)s->msg_counts[i].type, s->msg_counts[i].n);
	mh_buf_putf(o, " %zu %zu %zu %zu %zu %zu ", s->n_sats, s->n_orbit, s->n_clock, s->n_code_bias, s->n_phase_bias,
		    s->n_eph);
	w_obits(o, s->has_age_orbit, s->age_orbit_s);
	sp(o);
	w_obits(o, s->has_age_clock, s->age_clock_s);
	if (s->has_provider_id)
		mh_buf_putf(o, " %u", (unsigned)s->provider_id);
	else
		mh_buf_puts(o, " ~");
	if (s->has_solution_id)
		mh_buf_putf(o, " %u", (unsigned)s->solution_id);
	else
		mh_buf_puts(o, " ~");
	mh_buf_putf(o, " %" PRId64 " ", s->last_rx_ms);
	w_os(o, s->crs_announced);
	sp(o);
	w_os(o, s->crs_check);
	mh_buf_putf(o, " %" PRIu64 " %" PRIu64, s->stale_rejected, s->older_ignored);
}

static void sat_text(mh_buf *o, gc_sat s)
{
	mh_buf_putf(o, "%c%02u", gc_sys_letter(s.sys), (unsigned)s.prn);
}

/* Réponse : « ok » puis chaque champ en hexadécimal, comme l'oracle. */
static void answer(const mh_buf *o)
{
	if (mh_buf_failed(o)) {
		printf("skip");
		return;
	}
	fwrite(o->data ? o->data : "", 1, o->len, stdout);
}

static bool set_envs(const json_t *j)
{
	json_t *env = json_object_get(j, "env");
	if (!env)
		return true;
	if (!json_is_object(env))
		return false;
	const char *k;
	json_t *v;
	json_object_foreach (env, k, v) {
		if (json_is_null(v))
			unsetenv(k);
		else if (json_is_string(v) && strlen(json_string_value(v)) == json_string_length(v))
			setenv(k, json_string_value(v), 1);
		else
			return false;
	}
	return true;
}

/* ------------------------------------------------------------------ ssr_calc */

static void cmd_calc(const char *arg)
{
	json_t *j = arg_json(arg);
	mh_ssr_config c = {0};
	mh_ssr_source src = {0}, *list = nullptr;
	const mh_ssr_source **ptrs = nullptr;
	size_t nl = 0;
	bool has_c = false, has_src = false;
	const char *chost, *user, *host;
	int64_t cport;
	double rms[4];
	json_t *srcs = j ? json_object_get(j, "sources") : nullptr, *r = j ? json_object_get(j, "rms") : nullptr;
	bool ok = j && set_envs(j) && js(j, "caster_host", false, &chost) && ji64(j, "caster_port", &cport) &&
		  cport >= 0 && cport <= UINT16_MAX && js(j, "user", false, &user) && js(j, "host", false, &host) &&
		  json_is_array(srcs) && json_is_array(r) && json_array_size(r) >= 4;
	if (ok)
		ok = (has_c = config_of(json_object_get(j, "cfg"), &c)) && (has_src = source_of(json_object_get(j, "src"), &src));
	for (size_t k = 0; ok && k < 4; k++)
		ok = jbits(json_array_get(r, k), &rms[k]);
	if (ok && json_array_size(srcs)) {
		list = calloc(json_array_size(srcs), sizeof *list);
		ptrs = calloc(json_array_size(srcs), sizeof *ptrs);
		ok = list && ptrs;
		for (size_t k = 0; ok && k < json_array_size(srcs); k++) {
			ok = source_of(json_array_get(srcs, k), &list[k]);
			if (ok) {
				ptrs[k] = &list[k];
				nl++;
			}
		}
	}
	if (!ok) {
		printf("skip");
		goto out;
	}
	mh_buf o;
	mh_buf_init(&o, 0);
	mh_buf_puts(&o, "ok ");
	char *eu = mh_ssr_effective_username(&src);
	w_os(&o, eu);
	free(eu);
	sp(&o);
	w_b(&o, mh_ssr_uses_reserved_account(&src));
	sp(&o);
	char *g = mh_ssr_group(&src);
	w_os(&o, g);
	free(g);
	int ap = mh_ssr_auth_present(&src);
	mh_buf_puts(&o, ap < 0 ? " ~ " : ap ? " 1 " : " 0 ");
	mh_ssr_ep ep;
	if (mh_ssr_endpoint(&src, chost, (uint16_t)cport, &ep) != 0) {
		mh_buf_free(&o);
		printf("skip");
		goto out;
	}
	w_s(&o, ep.host);
	mh_buf_putf(&o, " %u ", (unsigned)ep.port);
	w_os(&o, ep.user);
	sp(&o);
	w_os(&o, ep.password);
	sp(&o);
	w_s(&o, "NTRIP RtkcHub-internal/" MH_VERSION);
	sp(&o);
	w_b(&o, ep.tls);
	sp(&o);
	if (ep.has_ca)
		w_hz(&o, (const char *)ep.ca, ep.ca_len);
	else
		mh_buf_putc(&o, '~');
	mh_ssr_ep_free(&ep);
	sp(&o);
	w_b(&o, mh_ssr_ginan_echo(&c, &src));
	sp(&o);
	size_t gl;
	const char *gom = mh_ssr_ginan_orbit_mountpoint(&c, &gl);
	if (gom)
		w_hz(&o, gom, gl);
	else
		mh_buf_putc(&o, '~');
	ge_combine_config cc;
	mh_ssr_combine_config(&c, ptrs, nl, &cc);
	sp(&o);
	w_bits(&o, cc.max_clock_dev_m);
	sp(&o);
	w_bits(&o, cc.max_orbit_dev_m);
	mh_buf_putf(&o, " %zu ", cc.min_providers);
	if (cc.has_phase_bias_from)
		mh_buf_putf(&o, "%zu ", cc.phase_bias_from);
	else
		mh_buf_puts(&o, "~ ");
	w_bits(&o, cc.update_interval_s);
	mh_buf_putf(&o, " %u %u ", (unsigned)cc.provider_id, (unsigned)cc.solution_id);
	w_b(&o, mh_ssr_compare_ok(rms));
	sp(&o);
	const char *res = mh_ssr_env("SSR_RESERVED_ACCOUNTS");
	if (!res)
		res = "";
	w_b(&o, mh_ssr_is_reserved(user, strlen(user), host, strlen(host), res, strlen(res)));
	answer(&o);
	mh_buf_free(&o);
out:
	if (has_c)
		mh_ssr_config_free(&c);
	if (has_src)
		mh_ssr_source_free(&src);
	if (list)
		mh_ssr_sources_free(list, nl);
	free(ptrs);
	json_decref(j);
}

/* ------------------------------------------------------------------ ssr_db */

static bool sys_name(const char *s, gc_constellation *out)
{
	static const char *const n[] = {"GPS", "GLO", "GAL", nullptr, "QZS", "BDS"};
	for (int i = 0; i < 6; i++)
		if (n[i] && !strcmp(s, n[i])) {
			*out = (gc_constellation)i;
			return true;
		}
	return false;
}

/* Texte JSON relu comme serde_json puis réécrit comme lui (jsonb à l'arrivée). */
static char *serde_text(const char *s)
{
	json_t *v = mh_json_parse_serde(s, strlen(s));
	if (!v)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, 0);
	char *r = nullptr;
	if (mh_json_dump(v, &b) == 0 && !mh_buf_failed(&b))
		r = strndup(b.data ? b.data : "", b.len);
	mh_buf_free(&b);
	json_decref(v);
	return r;
}

static void db_op(mh_db *db, const json_t *op, mh_buf *o)
{
	const char *k;
	if (!js(op, "op", false, &k)) {
		mh_buf_puts(o, "skip");
		return;
	}
	mh_buf err;
	mh_buf_init(&err, 0);
	if (!strcmp(k, "config")) {
		mh_ssr_config c;
		if (mh_ssr_config_load(db, &c, &err) != 0) {
			mh_buf_puts(o, "err");
		} else {
			mh_buf_puts(o, "ok ");
			config_line(o, &c);
			mh_ssr_config_free(&c);
		}
	} else if (!strcmp(k, "sources")) {
		bool en;
		mh_ssr_source *v;
		size_t n;
		if (!jbool(op, "enabled_only", &en))
			mh_buf_puts(o, "skip");
		else if (mh_ssr_sources_load(db, en, &v, &n, &err) != 0)
			mh_buf_puts(o, "err");
		else {
			mh_buf_putf(o, "ok %zu ", n);
			for (size_t i = 0; i < n; i++) {
				if (i)
					mh_buf_puts(o, " | ");
				source_line(o, &v[i]);
			}
			mh_ssr_sources_free(v, n);
		}
	} else if (!strcmp(k, "status")) {
		int64_t id;
		const char *st, *d;
		if (!ji64(op, "id", &id) || !js(op, "status", false, &st) || !js(op, "detail", true, &d)) {
			mh_buf_puts(o, "skip");
		} else {
			mh_ssr_set_source_status(db, id, st, d);
			mh_buf_puts(o, "ok");
		}
	} else if (!strcmp(k, "stats")) {
		mh_ssr_source src;
		mh_ssr_stats st;
		const char *status;
		if (!js(op, "status", false, &status) || !source_of(json_object_get(op, "src"), &src)) {
			mh_buf_puts(o, "skip");
		} else {
			if (!stats_of(json_object_get(op, "stats"), &st))
				mh_buf_puts(o, "skip");
			else if (mh_ssr_store_source_stats(db, &src, status, &st, &err) != 0)
				mh_buf_puts(o, "err");
			else
				mh_buf_puts(o, "ok");
			mh_ssr_stats_free(&st);
			mh_ssr_source_free(&src);
		}
	} else if (!strcmp(k, "comparaison")) {
		json_t *offs = json_object_get(op, "offsets"), *r = json_object_get(op, "rms");
		int64_t id, now;
		uint64_t nu, nr, nc;
		double rms[4];
		bool ok = json_is_array(offs) && json_is_array(r) && json_array_size(r) >= 4 && ji64(op, "id", &id) &&
			  ji64(op, "now_ms", &now) && jnat(json_object_get(op, "n_used"), &nu) &&
			  jnat(json_object_get(op, "n_rejected"), &nr) && jnat(json_object_get(op, "n_compared"), &nc);
		for (size_t i = 0; ok && i < 4; i++)
			ok = jbits(json_array_get(r, i), &rms[i]);
		size_t no = ok ? json_array_size(offs) : 0;
		ge_sys_value *off = no ? calloc(no, sizeof *off) : nullptr;
		if (no && !off)
			ok = false;
		for (size_t i = 0; ok && i < no; i++) {
			json_t *e = json_array_get(offs, i);
			ok = json_is_string(json_array_get(e, 0)) &&
			     sys_name(json_string_value(json_array_get(e, 0)), &off[i].sys) &&
			     jbits(json_array_get(e, 1), &off[i].value);
		}
		if (!ok) {
			mh_buf_puts(o, "skip");
		} else {
			mh_ssr_store_source_comparison(db, id, off, no, rms, (size_t)nu, (size_t)nr, (size_t)nc, now);
			mh_buf_puts(o, "ok");
		}
		free(off);
	} else if (!strcmp(k, "state")) {
		const char *st, *d;
		json_t *s = json_object_get(op, "st");
		if (!js(op, "status", false, &st) || !js(op, "detail", true, &d)) {
			mh_buf_puts(o, "skip");
		} else if (!s || json_is_null(s)) {
			mh_ssr_set_state(db, st, d, nullptr);
			mh_buf_puts(o, "ok");
		} else {
			mh_ssr_combined_state cs = {0};
			uint64_t ns, np, ne, iod;
			const char *sats, *atmo;
			bool ok = ju64(s, "n_sats", &ns) && ju64(s, "n_providers", &np) && ju64(s, "n_eph", &ne) &&
				  jbits(json_object_get(s, "spread_orbit_m"), &cs.spread_orbit_m) &&
				  jbits(json_object_get(s, "spread_clock_m"), &cs.spread_clock_m) &&
				  ju64(s, "messages_sent", &cs.messages_sent) && ju64(s, "bytes_sent", &cs.bytes_sent) &&
				  jnat(json_object_get(s, "iod_ssr"), &iod) && iod <= UINT8_MAX && js(s, "sats", false, &sats) &&
				  js(s, "atmo", true, &atmo);
			char *ts = ok ? serde_text(sats) : nullptr, *ta = ok && atmo ? serde_text(atmo) : nullptr;
			/* serde_json::from_value : `sats` doit être un tableau */
			if (!ok || !ts || ts[0] != '[' || (atmo && !ta)) {
				mh_buf_puts(o, "skip");
			} else {
				cs.n_sats = (size_t)ns;
				cs.n_providers = (size_t)np;
				cs.n_eph = (size_t)ne;
				cs.iod_ssr = (uint8_t)iod;
				cs.sats = ts;
				cs.atmo = ta;
				mh_ssr_set_state(db, st, d, &cs);
				mh_buf_puts(o, "ok");
			}
			free(ts);
			free(ta);
		}
	} else if (!strcmp(k, "atmo")) {
		double age;
		ge_station_atmo *v;
		size_t n;
		if (!jbits(json_object_get(op, "max_age"), &age)) {
			mh_buf_puts(o, "skip");
		} else if (mh_ssr_fresh_station_atmo(db, age, &v, &n, &err) != 0) {
			mh_buf_puts(o, "err");
		} else {
			mh_buf_putf(o, "ok %zu ", n);
			for (size_t i = 0; i < n; i++) {
				const ge_station_atmo *a = &v[i];
				if (i)
					mh_buf_puts(o, " | ");
				w_hz(o, a->station.s ? a->station.s : "", a->station.len);
				sp(o);
				w_bits(o, a->pos.lat);
				sp(o);
				w_bits(o, a->pos.lon);
				sp(o);
				w_bits(o, a->pos.h);
				mh_buf_putf(o, " %" PRId64 " ", (int64_t)a->t.sec);
				w_bits(o, a->t.frac);
				sp(o);
				w_bits(o, a->zhd);
				sp(o);
				w_bits(o, a->zwd);
				sp(o);
				w_bits(o, a->zwd_sigma);
				mh_buf_putf(o, " %zu", a->n_slants);
				for (size_t q = 0; q < a->n_slants; q++) {
					const ge_slant_iono *sl = &a->slants[q];
					sp(o);
					sat_text(o, sl->sat);
					const double x[7] = {sl->az, sl->el, sl->lat_pp, sl->lon_pp, sl->mf, sl->stec_tecu,
							     sl->sigma_tecu};
					for (int z = 0; z < 7; z++) {
						mh_buf_putc(o, ':');
						w_bits(o, x[z]);
					}
				}
			}
			for (size_t i = 0; i < n; i++)
				ge_station_atmo_free(&v[i]);
			free(v);
		}
	} else if (!strcmp(k, "active")) {
		json_t *ids = json_object_get(op, "ids");
		size_t n = json_is_array(ids) ? json_array_size(ids) : 0;
		int64_t *v = n ? calloc(n, sizeof *v) : nullptr;
		bool ok = json_is_array(ids) && (!n || v);
		for (size_t i = 0; ok && i < n; i++) {
			json_t *x = json_array_get(ids, i);
			ok = json_is_integer(x);
			if (ok)
				v[i] = (int64_t)json_integer_value(x);
		}
		if (ok) {
			mh_ssr_set_active(db, v, n);
			mh_buf_puts(o, "ok");
		} else {
			mh_buf_puts(o, "skip");
		}
		free(v);
	} else {
		mh_buf_puts(o, "skip");
	}
	mh_buf_free(&err);
}

static void cmd_db(const char *arg)
{
	json_t *j = arg_json(arg);
	const char *url;
	json_t *ops = j ? json_object_get(j, "ops") : nullptr;
	if (!j || !set_envs(j) || !js(j, "url", false, &url) || !json_is_array(ops)) {
		printf("skip");
		json_decref(j);
		return;
	}
	mh_db *db = mh_db_connect_single(url);
	if (!db) {
		printf("skip");
		json_decref(j);
		return;
	}
	printf("ok");
	for (size_t i = 0; i < json_array_size(ops); i++) {
		mh_buf o, h;
		mh_buf_init(&o, 0);
		mh_buf_init(&h, 0);
		db_op(db, json_array_get(ops, i), &o);
		if (mh_buf_failed(&o)) {
			mh_buf_free(&o);
			mh_buf_init(&o, 0);
			mh_buf_puts(&o, "skip");
		}
		w_hz(&h, o.data ? o.data : "", o.len);
		putchar(' ');
		answer(&h);
		mh_buf_free(&o);
		mh_buf_free(&h);
	}
	mh_db_close_single(db);
	json_decref(j);
}

/* ------------------------------------------------------------------ service */

static struct {
	bool on;
	mh_config cfg;
	mh_db_pool *pool;
	mh_ssr_ctx ctx;
	mh_ssr_loop lp;
} svc;

static const char AGENT[] = "NTRIP RtkcHub-internal/" MH_VERSION;

static void svc_end(void)
{
	if (!svc.on)
		return;
	mh_ssr_loop_free(&svc.lp);
	mh_db_pool_close(svc.pool);
	mh_config_free(&svc.cfg);
	svc.on = false;
	mh_ssr_clock_fix(0);
}

static void cmd_debut(const char *arg)
{
	json_t *j = arg_json(arg);
	svc_end();
	char err[512];
	if (!j || !set_envs(j) || mh_config_from_env(&svc.cfg, err, sizeof err) != 0) {
		printf("skip");
		json_decref(j);
		return;
	}
	svc.pool = mh_db_pool_open(svc.cfg.database_url, 5);
	if (!svc.pool) {
		mh_config_free(&svc.cfg);
		printf("skip");
		json_decref(j);
		return;
	}
	svc.ctx = (mh_ssr_ctx){.pool = svc.pool, .cfg = &svc.cfg, .agent = AGENT, .stop = nullptr};
	mh_ssr_loop_init(&svc.lp);
	svc.on = true;
	printf("ok");
	json_decref(j);
}

static int sat_order(const void *a, const void *b)
{
	const gc_sat *x = a, *y = b;
	if (x->sys != y->sys)
		return x->sys < y->sys ? -1 : 1;
	return (x->prn > y->prn) - (x->prn < y->prn);
}

static void etat_line(mh_buf *o)
{
	bool first = true;
	for (mh_ssr_task *t = svc.lp.tasks; t; t = t->next) {
		char st[16];
		mh_ssr_stats s;
		mh_ssr_task_status(t, st);
		if (mh_ssr_task_stats(t, &s) != 0) {
			mh_buf_puts(o, "\x01"); /* mémoire : la réponse diffère */
			continue;
		}
		if (!first)
			mh_buf_puts(o, " | ");
		first = false;
		mh_buf_putf(o, "%" PRId64 " ", t->src.id);
		w_s(o, st);
		sp(o);
		stats_line(o, &s);
		mh_ssr_stats_free(&s);
	}
	mh_buf_puts(o, " # pub ");
	if (svc.lp.has_pub)
		mh_buf_putf(o, "%" PRIu64 " %" PRIu64, svc.lp.pub.sent_msgs, svc.lp.pub.sent_bytes);
	else
		mh_buf_putc(o, '~');
	mh_buf_putf(o, " # iod %u ", (unsigned)svc.lp.iod.iod);
	gc_sat *set = svc.lp.iod.n_set ? malloc(svc.lp.iod.n_set * sizeof *set) : nullptr;
	if (set) {
		memcpy(set, svc.lp.iod.set, svc.lp.iod.n_set * sizeof *set);
		qsort(set, svc.lp.iod.n_set, sizeof *set, sat_order);
	}
	if (!svc.lp.iod.n_set)
		mh_buf_putc(o, '-');
	for (size_t i = 0; set && i < svc.lp.iod.n_set; i++) {
		if (i)
			mh_buf_putc(o, ',');
		sat_text(o, set[i]);
	}
	free(set);
	mh_buf_puts(o, " # actives ");
	if (!svc.lp.last_active.n)
		mh_buf_putc(o, '-');
	for (size_t i = 0; i < svc.lp.last_active.n; i++)
		mh_buf_putf(o, "%s%" PRId64, i ? "," : "", svc.lp.last_active.ids[i]);
}

static void sleep_ms(long ms)
{
	struct timespec ts = {ms / 1000, (ms % 1000) * 1000000};
	nanosleep(&ts, nullptr);
}

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool wait_ok(const json_t *wb, const json_t *ws)
{
	const char *k;
	json_t *v;
	json_object_foreach ((json_t *)wb, k, v) {
		bool ok = false;
		for (mh_ssr_task *t = svc.lp.tasks; t && !ok; t = t->next) {
			char id[32];
			snprintf(id, sizeof id, "%" PRId64, t->src.id);
			if (strcmp(id, k) != 0)
				continue;
			mh_ssr_stats s;
			if (mh_ssr_task_stats(t, &s) != 0)
				return false;
			ok = json_is_integer(v) && (json_int_t)s.bytes >= json_integer_value(v);
			mh_ssr_stats_free(&s);
		}
		if (!ok)
			return false;
	}
	json_object_foreach ((json_t *)ws, k, v) {
		bool ok = false;
		for (mh_ssr_task *t = svc.lp.tasks; t && !ok; t = t->next) {
			char id[32], st[16];
			snprintf(id, sizeof id, "%" PRId64, t->src.id);
			if (strcmp(id, k) != 0)
				continue;
			mh_ssr_task_status(t, st);
			ok = json_is_string(v) && !strcmp(st, json_string_value(v));
		}
		if (!ok)
			return false;
	}
	return true;
}

static void cmd_phase(const char *arg)
{
	json_t *j = arg_json(arg);
	json_t *ops = j ? json_object_get(j, "ops") : nullptr;
	if (!j || !svc.on || !json_is_array(ops)) {
		printf("skip");
		json_decref(j);
		return;
	}
	printf("ok");
	for (size_t i = 0; i < json_array_size(ops); i++) {
		json_t *op = json_array_get(ops, i);
		const char *k;
		mh_buf o, h;
		mh_buf_init(&o, 0);
		mh_buf_init(&h, 0);
		if (!js(op, "op", false, &k)) {
			mh_buf_puts(&o, "skip");
		} else if (!strcmp(k, "heure")) {
			int64_t ms;
			if (ji64(op, "ms", &ms)) {
				mh_ssr_clock_fix(ms);
				mh_buf_puts(&o, "ok");
			} else {
				mh_buf_puts(&o, "skip");
			}
		} else if (!strcmp(k, "pas")) {
			mh_ssr_loop_step(&svc.ctx, &svc.lp, mh_ssr_now_ms());
			mh_buf_puts(&o, "ok");
		} else if (!strcmp(k, "attendre")) {
			json_t *wb = json_object_get(op, "bytes"), *ws = json_object_get(op, "status");
			json_t *eb = json_object(), *es = json_object();
			if (!json_is_object(wb))
				wb = eb;
			if (!json_is_object(ws))
				ws = es;
			int64_t end = mono_ms() + 10000;
			for (;;) {
				if (wait_ok(wb, ws)) {
					sleep_ms(200);
					mh_buf_puts(&o, "ok");
					break;
				}
				if (mono_ms() > end) {
					mh_buf_puts(&o, "timeout ");
					etat_line(&o);
					break;
				}
				sleep_ms(10);
			}
			json_decref(eb);
			json_decref(es);
		} else if (!strcmp(k, "etat")) {
			mh_buf_puts(&o, "ok ");
			etat_line(&o);
		} else {
			mh_buf_puts(&o, "skip");
		}
		if (mh_buf_failed(&o)) {
			mh_buf_free(&o);
			mh_buf_init(&o, 0);
			mh_buf_puts(&o, "skip");
		}
		w_hz(&h, o.data ? o.data : "", o.len);
		putchar(' ');
		answer(&h);
		mh_buf_free(&o);
		mh_buf_free(&h);
	}
	json_decref(j);
}

bool mh_ssr_cli(const char *cmd, size_t len, const char *arg)
{
#define IS(n) (len == strlen(n) && !strncmp(cmd, n, len))
	if (IS("ssr_calc"))
		cmd_calc(arg);
	else if (IS("ssr_db"))
		cmd_db(arg);
	else if (IS("ssr_debut"))
		cmd_debut(arg);
	else if (IS("ssr_phase"))
		cmd_phase(arg);
	else if (IS("ssr_fin")) {
		svc_end();
		printf("ok");
	} else
		return false;
#undef IS
	return true;
}

void mh_ssr_cli_end(void)
{
	svc_end();
	mh_ssr_daily_reset(); /* relevé des minutes (static du Rust), libéré à la sortie */
}
