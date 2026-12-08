/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Coupure automatique des sources muettes, partie sans base ni réseau : voir castreg_muette.h.
 */
#include <stdlib.h>
#include <string.h>

#include "castreg_muette.h"

bool mh_castreg_coupure_permise(const char *valeur)
{
	return valeur && !strcmp(valeur, "1");
}

void mh_muette_free(mh_muette *m)
{
	free(m->s);
	free(m->c);
	*m = (mh_muette){0};
}

static void vider(mh_muette *m)
{
	mh_muette_free(m);
}

static mh_muette_suivi *suivi_de(mh_muette *m, int64_t id)
{
	for (size_t i = 0; i < m->ns; i++)
		if (m->s[i].id == id)
			return &m->s[i];
	return nullptr;
}

static mh_muette_coupure *coupure_de(mh_muette *m, const char *mp, size_t n)
{
	for (size_t i = 0; i < m->nc; i++)
		if (strlen(m->c[i].mp) == n && !memcmp(m->c[i].mp, mp, n))
			return &m->c[i];
	return nullptr;
}

static bool session_vue(const mh_muette_session *v, size_t n, int64_t id)
{
	for (size_t i = 0; i < n; i++)
		if (v[i].id == id)
			return true;
	return false;
}

int mh_muette_tour(mh_muette *m, const mh_muette_session *v, size_t n, int64_t now_ms, int64_t seuil_ms,
		   bool couper, mh_muette_coupe *out, size_t max, size_t *nout)
{
	*nout = 0;
	/* Oubli des sessions disparues et des coupures de plus d'une minute. */
	size_t k = 0;
	for (size_t i = 0; i < m->ns; i++)
		if (session_vue(v, n, m->s[i].id))
			m->s[k++] = m->s[i];
	m->ns = k;
	k = 0;
	for (size_t i = 0; i < m->nc; i++)
		if (now_ms - m->c[i].coupe_ms < MH_MUETTE_ECART_MS)
			m->c[k++] = m->c[i];
	m->nc = k;
	for (size_t i = 0; i < n; i++) {
		const mh_muette_session *x = &v[i];
		mh_muette_suivi *s = suivi_de(m, x->id);
		if (!s) {
			if (m->ns == m->caps) {
				size_t cap = m->caps ? m->caps * 2 : 16;
				mh_muette_suivi *t = realloc(m->s, cap * sizeof *t);
				if (!t)
					goto memoire;
				m->s = t;
				m->caps = cap;
			}
			m->s[m->ns++] = (mh_muette_suivi){.id = x->id, .rx = x->rx, .depuis_ms = now_ms};
			continue;
		}
		if (s->rx != x->rx) {
			s->rx = x->rx;
			s->depuis_ms = now_ms;
			continue;
		}
		/* Coupure arrêtée (fenêtre de maintenance en cours) : le délai repart de zéro, pour qu'une
		 * source restée muette pendant la fenêtre ait encore tout son délai après la fin. */
		if (!couper) {
			s->depuis_ms = now_ms;
			continue;
		}
		if (!x->eligible || !x->mp || x->mpn == 0 || x->mpn > MH_MUETTE_MP_MAX ||
		    memchr(x->mp, 0, x->mpn) || now_ms - s->depuis_ms < seuil_ms || *nout >= max ||
		    coupure_de(m, x->mp, x->mpn))
			continue;
		if (m->nc == m->capc) {
			size_t cap = m->capc ? m->capc * 2 : 8;
			mh_muette_coupure *t = realloc(m->c, cap * sizeof *t);
			if (!t)
				goto memoire;
			m->c = t;
			m->capc = cap;
		}
		mh_muette_coupure *c = &m->c[m->nc++];
		memcpy(c->mp, x->mp, x->mpn);
		c->mp[x->mpn] = 0;
		c->coupe_ms = now_ms;
		mh_muette_coupe *o = &out[(*nout)++];
		o->id = x->id;
		memcpy(o->mp, c->mp, x->mpn + 1);
		o->muette_ms = now_ms - s->depuis_ms;
		o->rx = x->rx;
		s->depuis_ms = now_ms;
	}
	return 0;
memoire:
	vider(m);
	*nout = 0;
	return -1;
}
