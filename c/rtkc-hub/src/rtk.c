/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lignes de base RTK des bases, calculs : port de crates/hub/src/rtk.rs (voir rtk.h).
 */
#include "rtk.h"

#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

void mh_rtk_targets_free(mh_rtk_target *t, size_t n)
{
	for (size_t i = 0; t && i < n; i++) {
		char *s[] = {t[i].mountpoint,
			     t[i].origin,
			     t[i].reference,
			     t[i].antenna,
			     t[i].antenna_serial,
			     t[i].reference_antenna,
			     t[i].reference_antenna_serial,
			     t[i].receiver_model,
			     t[i].reference_receiver_model,
			     t[i].ref_frame,
			     t[i].reference_ref_frame,
			     t[i].announced_antenna,
			     t[i].reference_announced_antenna,
			     t[i].ref_point,
			     t[i].reference_ref_point};
		for (size_t k = 0; k < sizeof s / sizeof s[0]; k++)
			free(s[k]);
	}
	free(t);
}

ge_ref_frame mh_rtk_target_frame(const mh_rtk_target *t)
{
	return mh_ppp_frame(t->ref_frame);
}

ge_ref_frame mh_rtk_target_reference_frame(const mh_rtk_target *t)
{
	return mh_ppp_frame(t->reference_ref_frame);
}

mh_ref_point mh_rtk_target_point(const mh_rtk_target *t)
{
	return mh_ppp_ref_point_of(t->ref_point, t->announced_antenna);
}

mh_ref_point mh_rtk_target_reference_point(const mh_rtk_target *t)
{
	return mh_ppp_ref_point_of(t->reference_ref_point, t->reference_announced_antenna);
}

bool mh_rtk_target_declared(const mh_rtk_target *t, double out[3])
{
	if (!t->has_ref[0] || !t->has_ref[1] || !t->has_ref[2])
		return false;
	memcpy(out, t->ref, 3 * sizeof *out);
	return true;
}

bool mh_rtk_target_reference_pos(const mh_rtk_target *t, double out[3])
{
	if (!t->has_reference_xyz[0] || !t->has_reference_xyz[1] || !t->has_reference_xyz[2])
		return false;
	memcpy(out, t->reference_xyz, 3 * sizeof *out);
	return true;
}

bool mh_rtk_target_is_primary(const mh_rtk_target *t)
{
	return t->has_rank && t->rank == 0;
}

/* format!("{:+.1}", v * 100.0).replace('.', ",") */
static void fmt_cm(mh_buf *o, double v)
{
	size_t n0 = o->len;
	mh_fmt_fixed(o, v * 100.0, 1, true);
	if (mh_buf_failed(o))
		return;
	for (size_t i = n0; i < o->len; i++)
		if (o->data[i] == '.')
			o->data[i] = ',';
}

void mh_rtk_motion_message(ge_culprit_kind c, const char *base, const char *reference, const double jump[3],
			   mh_buf *who, mh_buf *msg)
{
	mh_buf d;
	mh_buf_init(&d, 0);
	mh_buf_puts(&d, "est ");
	fmt_cm(&d, jump[0]);
	mh_buf_puts(&d, " cm, nord ");
	fmt_cm(&d, jump[1]);
	mh_buf_puts(&d, " cm, haut ");
	fmt_cm(&d, jump[2]);
	mh_buf_puts(&d, " cm");
	const char *ds = mh_buf_failed(&d) || !d.data ? "" : d.data;
	switch (c) {
	case GE_CULPRIT_BASE:
		mh_buf_puts(who, base);
		mh_buf_putf(msg,
			    "mouvement brusque de l'antenne de %s, vu depuis deux voisines (%s depuis %s) : vérifier "
			    "son support",
			    base, ds, reference);
		break;
	case GE_CULPRIT_REFERENCE:
		mh_buf_puts(who, reference);
		mh_buf_putf(msg,
			    "mouvement brusque de l'antenne de %s, vu depuis deux bases qui la prennent pour référence "
			    "(%s vu par %s) : vérifier son support",
			    reference, ds, base);
		break;
	default:
		mh_buf_puts(who, base);
		mh_buf_putf(msg,
			    "saut sur la ligne de base %s ← %s (%s), vu par cette seule liaison : antenne de l'une des "
			    "deux stations déplacée, ou mauvaise fixation ; à confirmer par une autre liaison ou "
			    "l'ajustement réseau",
			    base, reference, ds);
		break;
	}
	mh_buf_free(&d);
}

bool mh_rtk_pair_key(ge_epoch t, int64_t *out)
{
	if (t.frac <= MH_RTK_PAIR_TOLERANCE_S) {
		*out = t.sec;
		return true;
	}
	if (t.frac >= 1.0 - MH_RTK_PAIR_TOLERANCE_S) {
		*out = (int64_t)((uint64_t)t.sec + 1u);
		return true;
	}
	return false;
}

void mh_rtk_jumps_free(mh_rtk_jumps *j)
{
	for (size_t i = 0; i < j->n; i++) {
		free((char *)j->v[i].base);
		free((char *)j->v[i].reference);
	}
	free(j->v);
	*j = (mh_rtk_jumps){0};
}

/* Soustraction i64 de Rust en mode release (enroulée). */
static int64_t wsub(int64_t a, int64_t b)
{
	return (int64_t)((uint64_t)a - (uint64_t)b);
}

int mh_rtk_jumps_record(mh_rtk_jumps *j, const char *base, const char *reference, const double jump[3],
			int64_t now_ms, ge_culprit_kind *c, const char ***others, size_t *n_others)
{
	*others = nullptr;
	*n_others = 0;
	size_t w = 0;
	for (size_t i = 0; i < j->n; i++) {
		if (wsub(now_ms, j->v[i].t) < 15 * 60000) {
			j->v[w++] = j->v[i];
		} else {
			free((char *)j->v[i].base);
			free((char *)j->v[i].reference);
		}
	}
	j->n = w;
	if (j->n == j->cap) {
		size_t cap = j->cap ? 2 * j->cap : 8;
		ge_jump *v = realloc(j->v, cap * sizeof *v);
		if (!v)
			return -1;
		j->v = v;
		j->cap = cap;
	}
	char *b = strdup(base), *r = strdup(reference);
	if (!b || !r) {
		free(b);
		free(r);
		return -1;
	}
	j->v[j->n++] = (ge_jump){.base = b,
				 .base_len = strlen(b),
				 .reference = r,
				 .reference_len = strlen(r),
				 .t = now_ms,
				 .v = {jump[0], jump[1], jump[2]}};
	if (ge_culprit(j->v, j->n, base, strlen(base), reference, strlen(reference), now_ms, jump, MH_RTK_MOTION_TOL_MS,
		       c) != 0)
		return -1;
	if (*c != GE_CULPRIT_REFERENCE)
		return 0;
	const char **o = calloc(j->n, sizeof *o);
	if (!o)
		return -1;
	size_t n = 0;
	for (size_t i = 0; i < j->n; i++) {
		int64_t dt = wsub(j->v[i].t, now_ms);
		/* i64::abs enroulé : i64::MIN reste négatif */
		int64_t adt = dt == INT64_MIN ? INT64_MIN : (dt < 0 ? -dt : dt);
		if (!strcmp(j->v[i].reference, reference) && adt <= MH_RTK_MOTION_TOL_MS &&
		    ge_same_jump(j->v[i].v, jump))
			o[n++] = j->v[i].base;
	}
	*others = o;
	*n_others = n;
	return 0;
}
