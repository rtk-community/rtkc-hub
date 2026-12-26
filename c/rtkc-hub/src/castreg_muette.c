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

static mh_muette_coupure *coupure_de(mh_muette *m, const char *mp, size_t n)
{
	for (size_t i = 0; i < m->nc; i++)
		if (strlen(m->c[i].mp) == n && !memcmp(m->c[i].mp, mp, n))
			return &m->c[i];
	return nullptr;
}

typedef struct {
	int64_t id;
	size_t rang; /* indice + 1, encore valable après realloc */
} entree;

static int comparer_id(const void *a, const void *b)
{
	int64_t x = ((const entree *)a)->id, y = ((const entree *)b)->id;
	return (x > y) - (x < y);
}

static entree *chercher(entree *index, size_t n, int64_t id)
{
	entree cle = {.id = id};
	return n ? bsearch(&cle, index, n, sizeof *index, comparer_id) : nullptr;
}

int mh_muette_tour(mh_muette *m, const mh_muette_session *v, size_t n, int64_t now_ms, int64_t seuil_ms,
		   bool couper, mh_muette_coupe *out, size_t max, size_t *nout)
{
	*nout = 0;
	entree *index = n ? calloc(n, sizeof *index) : nullptr;
	if (n && !index)
		goto memoire;
	for (size_t i = 0; i < n; i++)
		index[i].id = v[i].id;
	if (n > 1)
		qsort(index, n, sizeof *index, comparer_id);
	size_t distincts = 0;
	for (size_t i = 0; i < n; i++)
		if (!i || index[i].id != index[i - 1].id)
			index[distincts++] = index[i];
	/* Oubli des sessions disparues et des coupures de plus d'une minute. */
	size_t k = 0;
	for (size_t i = 0; i < m->ns; i++) {
		entree *e = chercher(index, distincts, m->s[i].id);
		if (e) {
			m->s[k++] = m->s[i];
			e->rang = k;
		}
	}
	m->ns = k;
	k = 0;
	for (size_t i = 0; i < m->nc; i++)
		if (now_ms - m->c[i].coupe_ms < MH_MUETTE_ECART_MS)
			m->c[k++] = m->c[i];
	m->nc = k;
	for (size_t i = 0; i < n; i++) {
		const mh_muette_session *x = &v[i];
		entree *e = chercher(index, distincts, x->id);
		mh_muette_suivi *s = e->rang ? &m->s[e->rang - 1] : nullptr;
		if (!s) {
			if (m->ns == m->caps) {
				size_t cap = m->caps ? m->caps * 2 : 16;
				mh_muette_suivi *t = realloc(m->s, cap * sizeof *t);
				if (!t)
					goto memoire;
				m->s = t;
				m->caps = cap;
			}
			e->rang = m->ns + 1;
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
	free(index);
	return 0;
memoire:
	free(index);
	vider(m);
	*nout = 0;
	return -1;
}
