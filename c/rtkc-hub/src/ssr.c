/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Combinaison de flux SSR : configuration et sources (port de crates/hub/src/ssr.rs, partie sans
 * base de données). Voir ssr.h.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "ginan.h"
#include "http.h"
#include "log.h"
#include "ssr.h"
#include "text.h"

const double MH_SSR_COMPARE_LIMITS_M[4] = {0.05, 0.10, 0.10, 0.10};

void mh_ssr_config_free(mh_ssr_config *c)
{
	free(c->output_mountpoint);
	if (c->output_password)
		mh_wipe(c->output_password, strlen(c->output_password));
	free(c->output_password);
	free(c->phase_bias_from);
	free(c->ppp_mountpoint);
	free(c->eph_mountpoint);
	free(c->ginan_mountpoint);
	free(c->ginan_orbit_mountpoint);
	*c = (mh_ssr_config){0};
}

void mh_ssr_source_free(mh_ssr_source *s)
{
	free(s->name);
	free(s->kind);
	free(s->host);
	free(s->mountpoint);
	free(s->auth_env);
	free(s->username);
	if (s->password)
		mh_wipe(s->password, strlen(s->password));
	free(s->password);
	free(s->failover_group);
	*s = (mh_ssr_source){0};
}

static bool dup_opt(const char *s, char **out)
{
	*out = nullptr;
	if (!s)
		return true;
	*out = strdup(s);
	return *out != nullptr;
}

int mh_ssr_source_copy(const mh_ssr_source *s, mh_ssr_source *out)
{
	*out = *s;
	out->name = out->kind = out->host = out->mountpoint = out->auth_env = out->username = out->password =
		out->failover_group = nullptr;
	if (!dup_opt(s->name, &out->name) || !dup_opt(s->kind, &out->kind) || !dup_opt(s->host, &out->host) ||
	    !dup_opt(s->mountpoint, &out->mountpoint) || !dup_opt(s->auth_env, &out->auth_env) ||
	    !dup_opt(s->username, &out->username) || !dup_opt(s->password, &out->password) ||
	    !dup_opt(s->failover_group, &out->failover_group)) {
		mh_ssr_source_free(out);
		return -1;
	}
	return 0;
}

static bool opt_eq(const char *a, const char *b)
{
	return (!a && !b) || (a && b && !strcmp(a, b));
}

bool mh_ssr_source_eq(const mh_ssr_source *a, const mh_ssr_source *b)
{
	return a->id == b->id && opt_eq(a->name, b->name) && opt_eq(a->kind, b->kind) && opt_eq(a->host, b->host) &&
	       a->has_port == b->has_port && (!a->has_port || a->port == b->port) &&
	       opt_eq(a->mountpoint, b->mountpoint) && opt_eq(a->auth_env, b->auth_env) &&
	       opt_eq(a->username, b->username) && opt_eq(a->password, b->password) && a->weight == b->weight &&
	       a->enabled == b->enabled && opt_eq(a->failover_group, b->failover_group) &&
	       a->priority == b->priority && a->tls == b->tls;
}

/* str::trim : début et longueur de la partie gardée. */
static const char *trim(const char *s, size_t *len)
{
	size_t a = 0, l = 0;
	mh_trim_unicode(s, strlen(s), &a, &l);
	*len = l;
	return s + a;
}

static bool blank(const char *s)
{
	size_t l;
	(void)trim(s, &l);
	return l == 0;
}

const char *mh_ssr_env(const char *name)
{
	const char *v = getenv(name);
	return v && mh_utf8_valid(v, strlen(v)) ? v : nullptr;
}

const char *mh_ssr_ginan_orbit_mountpoint(const mh_ssr_config *c, size_t *len)
{
	if (c->ginan_orbit_mountpoint) {
		const char *m = trim(c->ginan_orbit_mountpoint, len);
		return *len ? m : nullptr;
	}
	if (!c->enabled)
		return nullptr;
	*len = strlen(c->output_mountpoint);
	return c->output_mountpoint;
}

bool mh_ssr_ginan_echo(const mh_ssr_config *c, const mh_ssr_source *s)
{
	bool local = !s->host || blank(s->host);
	size_t ml, gl;
	const char *m = trim(s->mountpoint, &ml), *g = trim(c->ginan_mountpoint, &gl);
	bool is_ginan = !strcmp(s->name, MH_GINAN_SOURCE_NAME) || (local && ml == gl && !memcmp(m, g, ml));
	size_t ol;
	const char *o = mh_ssr_ginan_orbit_mountpoint(c, &ol);
	return is_ginan && o && ol == strlen(c->output_mountpoint) && !memcmp(o, c->output_mountpoint, ol);
}

void mh_ssr_combine_config(const mh_ssr_config *c, const mh_ssr_source *const *sources, size_t n,
			   ge_combine_config *out)
{
	*out = (ge_combine_config){0};
	out->max_clock_dev_m = c->max_clock_dev_m;
	out->max_orbit_dev_m = c->max_orbit_dev_m;
	out->min_providers = (size_t)(c->min_providers > 1 ? c->min_providers : 1);
	if (c->phase_bias_from) {
		size_t k = 0;
		for (size_t i = 0; i < n; i++) {
			if (strcmp(sources[i]->kind, "ssr") != 0)
				continue;
			if (!strcmp(sources[i]->name, c->phase_bias_from)) {
				out->has_phase_bias_from = true;
				out->phase_bias_from = k;
				break;
			}
			k++;
		}
	}
	/* f64::max : un NaN cède à l'autre valeur */
	out->update_interval_s = fmax(c->update_interval_s, 1.0);
	out->provider_id = (uint16_t)c->provider_id;
	out->solution_id = (uint8_t)c->solution_id;
}

char *mh_ssr_effective_username(const mh_ssr_source *s)
{
	if (s->password && *s->password) {
		if (!s->username || blank(s->username))
			return nullptr;
		return strdup(s->username);
	}
	if (!s->auth_env)
		return nullptr;
	size_t l;
	const char *v = trim(s->auth_env, &l);
	if (!mh_ssr_auth_env_name_ok(v, l))
		return nullptr;
	char *name = strndup(v, l);
	if (!name)
		return nullptr;
	const char *val = mh_ssr_env(name);
	free(name);
	const char *col = val ? strchr(val, ':') : nullptr;
	return col ? strndup(val, (size_t)(col - val)) : nullptr;
}

bool mh_ssr_uses_reserved_account(const mh_ssr_source *s)
{
	char *u = mh_ssr_effective_username(s);
	if (!u)
		return false;
	const char *res = mh_ssr_env("SSR_RESERVED_ACCOUNTS");
	if (!res)
		res = "";
	const char *h = s->host ? s->host : "";
	bool r = mh_ssr_is_reserved(u, strlen(u), h, strlen(h), res, strlen(res));
	free(u);
	return r;
}

char *mh_ssr_group(const mh_ssr_source *s)
{
	if (s->failover_group) {
		size_t l;
		const char *g = trim(s->failover_group, &l);
		if (l)
			return strndup(g, l);
	}
	char b[32];
	snprintf(b, sizeof b, "#%lld", (long long)s->id);
	return strdup(b);
}

int mh_ssr_auth_present(const mh_ssr_source *s)
{
	if (s->password && *s->password)
		return 1;
	if (!s->auth_env)
		return -1;
	size_t l;
	const char *v = trim(s->auth_env, &l);
	if (!l)
		return -1;
	if (!mh_ssr_auth_env_name_ok(v, l))
		return 0;
	char *name = strndup(v, l);
	if (!name)
		return 0;
	bool present = mh_ssr_env(name) != nullptr;
	free(name);
	return present;
}

void mh_ssr_ep_free(mh_ssr_ep *e)
{
	free(e->host);
	free(e->user);
	if (e->password)
		mh_wipe(e->password, strlen(e->password));
	free(e->password);
	free(e->ca_file);
	free(e->ca);
	*e = (mh_ssr_ep){0};
}

/* extra_ca : contenu de SSR_TLS_CA_FILE, ou rien (variable absente ou vide, fichier illisible). */
static void extra_ca(mh_ssr_ep *e)
{
	const char *p = mh_ssr_env("SSR_TLS_CA_FILE");
	if (!p || !*p)
		return;
	FILE *f = fopen(p, "rb");
	if (!f) {
		mh_warn("SSR_TLS_CA_FILE : lecture impossible");
		return;
	}
	size_t cap = 4096, n = 0;
	uint8_t *b = malloc(cap);
	bool ok = b != nullptr;
	while (ok) {
		if (n == cap) {
			uint8_t *nb = cap > SIZE_MAX / 2 ? nullptr : realloc(b, cap * 2);
			if (!nb) {
				ok = false;
				break;
			}
			b = nb;
			cap *= 2;
		}
		size_t r = fread(b + n, 1, cap - n, f);
		n += r;
		if (r == 0)
			break;
	}
	ok = ok && !ferror(f);
	fclose(f);
	if (!ok || !(e->ca_file = strdup(p))) {
		mh_warn("SSR_TLS_CA_FILE : lecture impossible");
		free(b);
		return;
	}
	e->has_ca = true;
	e->ca = b;
	e->ca_len = n;
}

int mh_ssr_endpoint(const mh_ssr_source *s, const char *caster_host, uint16_t caster_port, mh_ssr_ep *out)
{
	*out = (mh_ssr_ep){0};
	size_t hl = 0;
	const char *h = s->host ? trim(s->host, &hl) : nullptr;
	if (h && hl) {
		int32_t p = s->has_port ? s->port : (s->tls ? 443 : 2101);
		out->host = strndup(h, hl);
		out->port = (uint16_t)p;
		if (s->tls) {
			out->tls = true;
			extra_ca(out);
		}
	} else {
		out->host = strdup(caster_host);
		out->port = caster_port;
	}
	if (!out->host)
		goto nomem;
	size_t al = 0;
	const char *ae = s->auth_env ? trim(s->auth_env, &al) : nullptr;
	bool ae_ok = ae && al && mh_ssr_auth_env_name_ok(ae, al);
	if (ae && al && !ae_ok)
		mh_warn("source SSR %s : variable %.*s ignorée (seules les variables SSR_AUTH_… sont lues)", s->name,
			(int)al, ae);
	if (s->password && *s->password) {
		out->user = strdup(s->username ? s->username : "");
		out->password = strdup(s->password);
		if (!out->user || !out->password)
			goto nomem;
	} else if (ae_ok) {
		char *name = strndup(ae, al);
		if (!name)
			goto nomem;
		const char *v = mh_ssr_env(name);
		if (v) {
			const char *col = strchr(v, ':');
			if (col) {
				out->user = strndup(v, (size_t)(col - v));
				out->password = strdup(col + 1);
				if (!out->user || !out->password) {
					free(name);
					goto nomem;
				}
			}
		} else {
			mh_warn("source SSR %s : variable %s absente de l'environnement", s->name, name);
		}
		free(name);
	}
	return 0;
nomem:
	mh_ssr_ep_free(out);
	return -1;
}

bool mh_ssr_compare_ok(const double rms[4])
{
	for (int i = 0; i < 4; i++)
		if (!isfinite(rms[i]) || fabs(rms[i]) > MH_SSR_COMPARE_LIMITS_M[i])
			return false;
	return true;
}
