/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_ROVER_TRANSITIONS_H
#define MH_ROVER_TRANSITIONS_H
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "json.h"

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

static inline bool seen_eq(const seen_t *a, const seen_t *b)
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
	if ((!same || !old->quarantined) && nw->quarantined)
		push(v, &n, "base_quarantined", "warning", dupf("la base %s est en quarantaine", mp), dupf("{}"));
	else if ((!same || !old->degraded) && nw->degraded && !nw->quarantined)
		push(v, &n, "base_degraded", "warning", dupf("la base %s est dégradée ou muette", mp), dupf("{}"));
	else if ((old->degraded || old->quarantined) && !nw->degraded && !nw->quarantined && same)
		push(v, &n, "base_restored", "info", dupf("la base %s est revenue à la normale", mp), dupf("{}"));
	if (same && old->has_rg && nw->has_rg && nw->rg > old->rg)
		push(v, &n, "reference_changed", "warning",
		     dupf("coordonnée de référence de %s mise à jour : les points relevés avant et après ne sont plus dans la même référence",
			  mp),
		     json_text(json_pack("{s:{s:I, s:I}}", "reference_generation", "from", (json_int_t)old->rg, "to",
					 (json_int_t)nw->rg)));
	if ((!same || !old->out_of_coverage) && nw->out_of_coverage)
		push(v, &n, "out_of_coverage", "warning", dupf("ligne de base au-delà de la couverture"), dupf("{}"));
	return n;
}

#endif
