/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-sim-cli : commandes sim_* de l'oracle Rust (oracle-gnss/src/scenarios.rs), mêmes paramètres
 * et mêmes réponses, pour tools/compare_sim_scenarios.py. Une commande par ligne :
 *   sim_traj JSON    trajectoire pas à pas ({scenario, graine, sol, params?, gga_hz?, lat0, lon0, pas})
 *   sim_alea JSON    dérivée et tirages ({graine, i, n, par_h, dt, a, b})
 *   sim_parse TEXTE  Scenario::parse
 * JSON et TEXTE en hexadécimal ; un réel s'écrit par ses 64 bits en hexadécimal (« nan » pour un
 * NaN), comme l'oracle.
 */
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "buf.h"
#include "json.h"
#include "log.h"
#include "sim_scenarios.h"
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

/* UTF-8 valide : la lecture « lossy » ne change rien. */
static bool utf8_valid(const char *t, size_t n)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_utf8_lossy(t, n, &b);
	bool ok = !mh_buf_failed(&b) && b.len == n && (n == 0 || !memcmp(b.data, t, n));
	mh_buf_free(&b);
	return ok;
}

/* Texte UTF-8 (alloué) ou nullptr. */
static char *unhex_text(const char *h, size_t *len)
{
	size_t n = strlen(h);
	if (n % 2)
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
	t[n / 2] = '\0';
	if (!utf8_valid(t, n / 2)) {
		free(t);
		return nullptr;
	}
	*len = n / 2;
	return t;
}

static json_t *arg_json(const char *h)
{
	size_t n;
	char *t = unhex_text(h, &n);
	if (!t)
		return nullptr;
	json_t *j = mh_json_parse_serde(t, n);
	free(t);
	return j;
}

static void bits(mh_buf *b, double x)
{
	if (isnan(x)) {
		mh_buf_puts(b, "nan");
		return;
	}
	uint64_t u;
	memcpy(&u, &x, sizeof u);
	mh_buf_putf(b, "%016" PRIx64, u);
}

/* Réel par ses bits (chaîne hexadécimale) ; faux si absent, null ou mal écrit. */
static bool f64_of(const json_t *v, double *out)
{
	if (!json_is_string(v))
		return false;
	const char *s = json_string_value(v);
	size_t n = strlen(s);
	if (n == 0 || n > 16)
		return false;
	uint64_t u = 0;
	for (size_t i = 0; i < n; i++) {
		int d = hexv(s[i]);
		if (d < 0)
			return false;
		u = u * 16 + (uint64_t)d;
	}
	memcpy(out, &u, sizeof u);
	return true;
}

static bool f(const json_t *o, const char *k, double *out)
{
	return f64_of(json_object_get(o, k), out);
}

static bool iv(const json_t *o, const char *k, mh_iv *out)
{
	const json_t *a = json_object_get(o, k);
	return json_is_array(a) && f64_of(json_array_get(a, 0), &out->a) && f64_of(json_array_get(a, 1), &out->b);
}

/* `str::parse::<u64>` sur les chiffres décimaux (un « + » en tête admis). */
static bool u64_of(const json_t *v, uint64_t *out)
{
	if (!json_is_string(v))
		return false;
	const char *s = json_string_value(v);
	if (*s == '+')
		s++;
	if (!*s)
		return false;
	uint64_t x = 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9')
			return false;
		uint64_t d = (uint64_t)(*s - '0');
		if (x > (UINT64_MAX - d) / 10)
			return false;
		x = x * 10 + d;
	}
	*out = x;
	return true;
}

static bool parametres(const json_t *p, mh_sc_parametres *o)
{
	const json_t *mav = json_object_get(p, "mavlink");
	if (!json_is_boolean(mav))
		return false;
	o->mavlink = json_is_true(mav);
	return iv(p, "vitesse", &o->vitesse_m_s) && iv(p, "vitesse_verticale", &o->vitesse_verticale_m_s) &&
	       iv(p, "espacement", &o->espacement_m) && iv(p, "longueur", &o->longueur_m) && iv(p, "arret", &o->arret_s) &&
	       iv(p, "arret_intervalle", &o->arret_intervalle_s) && iv(p, "hauteur", &o->hauteur_m) &&
	       iv(p, "session", &o->session_s) && iv(p, "gga", &o->gga_periode_s) &&
	       f(p, "masque_par_h", &o->masque_par_h) && iv(p, "masque", &o->masque_s) &&
	       f(p, "coupure_par_h", &o->coupure_par_h) && iv(p, "coupure", &o->coupure_s) &&
	       f(p, "coupure_reseau_proba", &o->coupure_reseau_proba) && f(p, "reconnexion_par_h", &o->reconnexion_par_h);
}

static void etat(mh_buf *b, const mh_trajectoire *t, double lat0, double lon0)
{
	mh_sc_echantillon e = mh_trajectoire_echantillon(t);
	const mh_sc_compteurs *c = &t->compteurs;
	double lat, lon;
	mh_trajectoire_position(t, lat0, lon0, &lat, &lon);
	mh_buf_puts(b, mh_sc_phase_nom(t->phase));
	double v1[] = {e.t_s, e.est_m, e.nord_m, e.alt_m, e.vitesse_m_s};
	for (size_t i = 0; i < 5; i++) {
		mh_buf_putc(b, ' ');
		bits(b, v1[i]);
	}
	mh_buf_putf(b, " %u %u ", (unsigned)e.qualite, (unsigned)e.nsats);
	bits(b, e.hdop);
	double v2[] = {lat, lon, mh_trajectoire_ecart_ab_m(t), mh_trajectoire_hauteur_sol_m(t)};
	for (size_t i = 0; i < 4; i++) {
		mh_buf_putc(b, ' ');
		bits(b, v2[i]);
	}
	mh_buf_putf(b, " %" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/", c->masques,
		    c->coupures, c->coupures_reseau, c->reconnexions, c->arrets, c->demi_tours, c->changements_canne);
	bits(b, c->distance_m);
}

static bool cmd_traj(const json_t *j, mh_buf *b)
{
	const json_t *sc = json_object_get(j, "scenario");
	if (!json_is_integer(sc) || json_integer_value(sc) < 0 || json_integer_value(sc) >= MH_SC_NB)
		return false;
	uint64_t graine;
	double sol, lat0, lon0;
	if (!u64_of(json_object_get(j, "graine"), &graine) || !f(j, "sol", &sol))
		return false;
	mh_trajectoire t;
	const json_t *p = json_object_get(j, "params");
	if (p && !json_is_null(p)) {
		mh_sc_parametres pp;
		memset(&pp, 0, sizeof pp);
		if (!parametres(p, &pp))
			return false;
		mh_trajectoire_avec_parametres(&t, (mh_scenario)json_integer_value(sc), &pp, graine, sol);
	} else {
		mh_trajectoire_new(&t, (mh_scenario)json_integer_value(sc), graine, sol);
	}
	const json_t *h = json_object_get(j, "gga_hz");
	if (h && !json_is_null(h)) {
		double hz;
		if (!f64_of(h, &hz))
			return false;
		mh_trajectoire_imposer_gga_hz(&t, hz);
	}
	if (!f(j, "lat0", &lat0) || !f(j, "lon0", &lon0))
		return false;
	bits(b, t.session);
	mh_buf_putc(b, ' ');
	bits(b, t.gga_periode);
	mh_buf_putc(b, ' ');
	bits(b, t.largeur);
	mh_buf_puts(b, t.p.mavlink ? " true " : " false ");
	etat(b, &t, lat0, lon0);
	const json_t *pas = json_object_get(j, "pas");
	if (!json_is_array(pas))
		return false;
	size_t i;
	const json_t *st;
	json_array_foreach(pas, i, st)
	{
		const json_t *k = json_array_get(st, 0);
		double x;
		if (!json_is_string(k) || !f64_of(json_array_get(st, 1), &x))
			return false;
		mh_sc_evenements ev = {0};
		if (!strcmp(json_string_value(k), "a"))
			mh_trajectoire_avancer(&t, x, &ev);
		else
			mh_trajectoire_avancer_jusqu_a(&t, x, &ev);
		mh_buf_putc(b, ';');
		for (size_t e = 0; e < ev.n; e++) {
			if (e)
				mh_buf_putc(b, ',');
			if (ev.v[e].kind == MH_EV_COUPURE_RESEAU) {
				mh_buf_putc(b, 'C');
				bits(b, ev.v[e].duree_s);
			} else {
				mh_buf_putc(b, ev.v[e].kind == MH_EV_RECONNEXION ? 'R' : 'F');
			}
		}
		bool oom = ev.oom;
		mh_sc_evenements_free(&ev);
		if (oom)
			return false;
		mh_buf_puts(b, t.fini ? " true " : " false ");
		bits(b, t.t);
		mh_buf_putc(b, ' ');
		etat(b, &t, lat0, lon0);
	}
	return true;
}

static bool cmd_alea(const json_t *j, mh_buf *b)
{
	uint64_t graine, i;
	double par_h, dt, a, bb;
	const json_t *n = json_object_get(j, "n");
	if (!u64_of(json_object_get(j, "graine"), &graine) || !u64_of(json_object_get(j, "i"), &i) ||
	    !json_is_integer(n) || json_integer_value(n) < 0 || !f(j, "par_h", &par_h) || !f(j, "dt", &dt) ||
	    !f(j, "a", &a) || !f(j, "b", &bb))
		return false;
	mh_alea r = mh_alea_new(graine);
	mh_buf_putf(b, "%" PRIu64, mh_alea_derivee(graine, i));
	for (json_int_t k = 0; k < json_integer_value(n); k++) {
		mh_buf_putf(b, ";%" PRIu64 " ", mh_alea_suivant(&r));
		bits(b, mh_alea_f64(&r));
		mh_buf_putc(b, ' ');
		bits(b, mh_alea_entre(&r, a, bb));
		mh_buf_puts(b, mh_alea_chance(&r, a) ? " true " : " false ");
		mh_buf_puts(b, mh_alea_evenement(&r, par_h, dt) ? "true" : "false");
	}
	return true;
}

static bool is_cmd(const char *line, const char *sp, const char *c)
{
	return (size_t)(sp - line) == strlen(c) && !strncmp(line, c, strlen(c));
}

int main(void)
{
	mh_log_off();
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = '\0';
		char *sp = strchr(line, ' ');
		mh_buf b;
		mh_buf_init(&b, 0);
		bool ok = false;
		if (sp && is_cmd(line, sp, "sim_parse")) {
			size_t tl;
			char *t = unhex_text(sp + 1, &tl);
			if (t) {
				int s = mh_scenario_parse(t, tl);
				if (s < 0)
					mh_buf_puts(&b, "none");
				else
					mh_buf_putf(&b, "%d %s", s, mh_scenario_nom((mh_scenario)s));
				ok = true;
				free(t);
			}
		} else if (sp) {
			json_t *j = arg_json(sp + 1);
			if (j && is_cmd(line, sp, "sim_traj"))
				ok = cmd_traj(j, &b);
			else if (j && is_cmd(line, sp, "sim_alea"))
				ok = cmd_alea(j, &b);
			json_decref(j);
		}
		if (ok && !mh_buf_failed(&b))
			printf("%.*s\n", (int)b.len, b.data ? b.data : "");
		else
			printf("skip\n");
		mh_buf_free(&b);
		fflush(stdout);
	}
	free(line);
	return 0;
}
