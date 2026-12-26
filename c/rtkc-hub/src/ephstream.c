/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Flux d'éphémérides du réseau : voir ephstream.h (crates/hub/src/ephstream.rs). */
#include "ephstream.h"

#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_frame.h"

/* Soustraction enveloppante (i64 en release). */
static int64_t wsub(int64_t a, int64_t b)
{
	return (int64_t)((uint64_t)a - (uint64_t)b);
}

void mh_eph_init(mh_eph_store *s)
{
	memset(s, 0, sizeof *s);
}

void mh_eph_free(mh_eph_store *s)
{
	for (size_t i = 0; i < s->n; i++)
		free(s->e[i].raw);
	free(s->e);
	memset(s, 0, sizeof *s);
}

/* Frame::payload() : la charge entre l'en-tête de 3 octets et le CRC. */
static int id_of(const uint8_t *raw, size_t len, gc_eph_id *id)
{
	if (len < 6)
		return gc_ephemeris_id(raw, 0, id);
	return gc_ephemeris_id(raw + 3, len - 6, id);
}

int mh_eph_push(mh_eph_store *s, const uint8_t *raw, size_t len, int64_t now_ms, gc_eph_id *id)
{
	if (!gc_is_ephemeris(gc_frame_msg_type(raw, len)))
		return 0;
	gc_eph_id k;
	if (id_of(raw, len, &k) != GC_OK)
		return 0;
	s->received++;
	mh_eph_entry *e = nullptr;
	for (size_t i = 0; i < s->n && !e; i++)
		if (s->e[i].id.msg_type == k.msg_type && s->e[i].id.sys == k.sys && s->e[i].id.prn == k.prn)
			e = &s->e[i];
	/* Deux périodes de rediffusion pour absorber les décalages entre bases. */
	bool retour = e && e->a_precedente && e->precedente == k.issue &&
		      wsub(now_ms, e->first_ms) < 2 * MH_EPH_REBROADCAST_S * 1000;
	if (e && (e->id.issue == k.issue || retour)) {
		s->duplicates++;
		return 0;
	}
	uint8_t *copy = malloc(len ? len : 1);
	if (!copy)
		return -1;
	memcpy(copy, raw, len);
	bool remplace = e != nullptr;
	uint32_t precedente = e ? e->id.issue : 0;
	if (!e) {
		if (s->n == s->cap) {
			size_t nc = s->cap ? s->cap * 2 : 64;
			mh_eph_entry *q = realloc(s->e, nc * sizeof *q);
			if (!q) {
				free(copy);
				return -1;
			}
			s->e = q;
			s->cap = nc;
		}
		e = &s->e[s->n++];
	} else {
		free(e->raw);
	}
	*e = (mh_eph_entry){.id = k, .raw = copy, .len = len, .first_ms = now_ms,
			    .precedente = precedente, .a_precedente = remplace};
	if (id)
		*id = k;
	return 1;
}

static int key_cmp(const gc_eph_id *a, const gc_eph_id *b)
{
	if (a->msg_type != b->msg_type)
		return a->msg_type < b->msg_type ? -1 : 1;
	if (a->sys != b->sys)
		return (unsigned char)a->sys < (unsigned char)b->sys ? -1 : 1;
	if (a->prn != b->prn)
		return a->prn < b->prn ? -1 : 1;
	return 0;
}

static int idx_cmp(const void *x, const void *y)
{
	const mh_eph_entry *a = *(const mh_eph_entry *const *)x, *b = *(const mh_eph_entry *const *)y;
	return key_cmp(&a->id, &b->id);
}

int mh_eph_due(mh_eph_store *s, int64_t now_ms, mh_eph_frames *out)
{
	memset(out, 0, sizeof *out);
	/* retain : âge <= validity_s(type) × 1000 */
	size_t w = 0;
	for (size_t i = 0; i < s->n; i++) {
		int64_t lim = (int64_t)((uint64_t)gc_validity_s(s->e[i].id.msg_type) * 1000u);
		if (wsub(now_ms, s->e[i].first_ms) <= lim)
			s->e[w++] = s->e[i];
		else
			free(s->e[i].raw);
	}
	s->n = w;
	mh_eph_entry **sel = calloc(s->n ? s->n : 1, sizeof *sel);
	if (!sel)
		return -1;
	size_t k = 0;
	for (size_t i = 0; i < s->n; i++) {
		mh_eph_entry *e = &s->e[i];
		bool fresh = e->last_sent_ms == 0;
		bool rebroadcast = wsub(now_ms, e->last_sent_ms) >= (int64_t)MH_EPH_REBROADCAST_S * 1000;
		if (fresh || rebroadcast) {
			e->last_sent_ms = now_ms;
			sel[k++] = e;
		}
	}
	/* clés distinctes : l'ordre est total */
	qsort(sel, k, sizeof *sel, idx_cmp);
	out->raw = calloc(k ? k : 1, sizeof *out->raw);
	out->len = calloc(k ? k : 1, sizeof *out->len);
	if (!out->raw || !out->len) {
		free(sel);
		mh_eph_frames_free(out);
		return -1;
	}
	for (size_t i = 0; i < k; i++) {
		out->raw[i] = malloc(sel[i]->len ? sel[i]->len : 1);
		if (!out->raw[i]) {
			free(sel);
			mh_eph_frames_free(out);
			return -1;
		}
		memcpy(out->raw[i], sel[i]->raw, sel[i]->len);
		out->len[i] = sel[i]->len;
		out->n++;
	}
	free(sel);
	s->published += k;
	return 0;
}

void mh_eph_frames_free(mh_eph_frames *f)
{
	for (size_t i = 0; f->raw && i < f->n; i++)
		free(f->raw[i]);
	free(f->raw);
	free(f->len);
	memset(f, 0, sizeof *f);
}

size_t mh_eph_summary(const mh_eph_store *s, char *sys, size_t *count, size_t cap)
{
	size_t m = 0;
	for (int c = 0; c < 256; c++) {
		size_t n = 0;
		for (size_t i = 0; i < s->n; i++)
			n += (unsigned char)s->e[i].id.sys == c;
		if (n && m < cap) {
			sys[m] = (char)c;
			count[m++] = n;
		}
	}
	return m;
}
