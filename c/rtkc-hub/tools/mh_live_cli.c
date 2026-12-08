/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Commandes live_* de mh-service-cli (banc tools/compare_gnss_ppp_live.py) : le service
 * `gnss-ppp live` (src/ppp_live.c) tour par tour, face aux mêmes commandes de l'oracle Rust.
 *   live_debut {"env":{…},"exe":…}   variables, configuration, réserve de 5 connexions, service neuf
 *   live_phase {"ops":[…]}           heure (heure figée), ppp, rtk, leve (un tour de chaque boucle),
 *                                    etat (lecteur SSR, bases suivies, liaisons, flux, levés)
 *   live_fin                         tâches arrêtées et attendues, réserve fermée
 */
#include "mh_live_cli.h"

#include <inttypes.h>
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "config.h"
#include "db.h"
#include "ppp_live.h"
#include "text.h"

#include "mh_common.h"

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

static void w_hz(mh_buf *o, const char *s, size_t n)
{
	if (!n)
		mh_buf_putc(o, '-');
	for (size_t i = 0; i < n; i++)
		mh_buf_putf(o, "%02x", (unsigned char)s[i]);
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

static struct {
	bool on;
	mh_config cfg;
	mh_db_pool *pool;
	char *exe;
	mh_live *l;
} svc;

static const char AGENT[] = "NTRIP RtkcHub-internal/" MH_VERSION;

static void svc_end(void)
{
	if (!svc.on)
		return;
	mh_live_free(svc.l);
	mh_db_pool_close(svc.pool);
	mh_config_free(&svc.cfg);
	free(svc.exe);
	svc.on = false;
	mh_live_clock_fix(0);
}

static void cmd_debut(const char *arg)
{
	json_t *j = arg_json(arg);
	svc_end();
	char err[512];
	json_t *exe = j ? json_object_get(j, "exe") : nullptr;
	if (!j || !json_is_string(exe) || !set_envs(j) || mh_config_from_env(&svc.cfg, err, sizeof err) != 0) {
		printf("skip");
		json_decref(j);
		return;
	}
	svc.pool = mh_db_pool_open(svc.cfg.database_url, 5);
	svc.exe = strdup(json_string_value(exe));
	if (!svc.pool || !svc.exe) {
		if (svc.pool)
			mh_db_pool_close(svc.pool);
		free(svc.exe);
		mh_config_free(&svc.cfg);
		printf("skip");
		json_decref(j);
		return;
	}
	mh_live_ctx x = {.pool = svc.pool, .cfg = &svc.cfg, .agent = AGENT, .stop = nullptr, .exe = svc.exe};
	svc.l = mh_live_new(&x);
	if (!svc.l) {
		mh_db_pool_close(svc.pool);
		free(svc.exe);
		mh_config_free(&svc.cfg);
		printf("skip");
		json_decref(j);
		return;
	}
	svc.on = true;
	printf("ok");
	json_decref(j);
}

static void liste(mh_buf *o, char **v, size_t n)
{
	if (!n)
		mh_buf_putc(o, '-');
	for (size_t i = 0; i < n; i++) {
		if (i)
			mh_buf_putc(o, ',');
		w_hz(o, v[i], strlen(v[i]));
	}
}

/* Même texte que boucle::vue et survey::vue de l'oracle. */
static void etat_line(mh_buf *o)
{
	mh_live_view v;
	if (mh_live_view_get(svc.l, &v) != 0) {
		mh_buf_puts(o, "\x01");
		return;
	}
	mh_buf_puts(o, "ssr ");
	if (v.ssr) {
		w_hz(o, v.ssr_mountpoint, strlen(v.ssr_mountpoint));
		mh_buf_putf(o, " %" PRIu64 " %zu", v.ssr_messages, v.ssr_sats);
	} else {
		mh_buf_putc(o, '~');
	}
	mh_buf_puts(o, " # ppp ");
	liste(o, v.ppp, v.n_ppp);
	mh_buf_puts(o, " # rtk ");
	liste(o, v.rtk, v.n_rtk);
	mh_buf_puts(o, " # flux ");
	liste(o, v.streams, v.n_streams);
	mh_buf_puts(o, " # leves ");
	if (!v.n_recorders)
		mh_buf_putc(o, '-');
	for (size_t i = 0; i < v.n_recorders; i++)
		mh_buf_putf(o, "%s%" PRId64, i ? "," : "", v.recorders[i]);
	mh_live_view_free(&v);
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
		json_t *k = json_object_get(op, "op");
		mh_buf o, h;
		mh_buf_init(&o, 0);
		mh_buf_init(&h, 0);
		const char *ks = json_is_string(k) ? json_string_value(k) : "";
		json_t *ms = json_object_get(op, "ms");
		if (!strcmp(ks, "heure") && json_is_integer(ms)) {
			mh_live_clock_fix((int64_t)json_integer_value(ms));
			mh_buf_puts(&o, "ok");
		} else if (!strcmp(ks, "ppp")) {
			mh_live_ppp_step(svc.l);
			mh_buf_puts(&o, "ok");
		} else if (!strcmp(ks, "rtk")) {
			mh_live_rtk_step(svc.l);
			mh_buf_puts(&o, "ok");
		} else if (!strcmp(ks, "leve")) {
			mh_live_survey_step(svc.l);
			mh_buf_puts(&o, "ok");
		} else if (!strcmp(ks, "etat")) {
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
		if (mh_buf_failed(&h))
			printf("skip");
		else
			fwrite(h.data ? h.data : "", 1, h.len, stdout);
		mh_buf_free(&o);
		mh_buf_free(&h);
	}
	json_decref(j);
}

bool mh_live_cli(const char *cmd, size_t len, const char *arg)
{
#define IS(n) (len == strlen(n) && !strncmp(cmd, n, len))
	if (IS("live_debut"))
		cmd_debut(arg);
	else if (IS("live_phase"))
		cmd_phase(arg);
	else if (IS("live_fin")) {
		svc_end();
		printf("ok");
	} else
		return false;
#undef IS
	return true;
}

void mh_live_cli_end(void)
{
	svc_end();
}
