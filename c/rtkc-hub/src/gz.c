/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GzEncoder de flate2 1.1 au niveau par défaut (6), avec le moteur miniz_oxide 0.9 (celui du hub
 * Rust : la sortie compressée doit être la même octet pour octet, ce que zlib ne donne pas) :
 * port C de miniz_oxide/src/deflate/core.rs (compress_normal, find_match, flush_block, tables de
 * Huffman dynamiques et statiques), en un seul appel (entrée entière, Finish) : le flux produit ne
 * dépend pas du découpage des appels (voir docs/hub-c/suivi.md), puis l'en-tête et la fin gzip de
 * flate2 (mtime 0, xfl 0, système 255, CRC-32, taille). Comparé à l'oracle Rust (compare_gnss.py).
 *
 * miniz_oxide : Copyright 2013-2014 RAD Game Tools and Valve Software, Copyright 2010-2014 Rich
 * Geldreich and Tenacious Software LLC, Copyright (c) 2017 Frommi, Copyright (c) 2017-2024 oyvindln.
 * flate2 : Copyright (c) 2014-2026 Alex Crichton. Pris sous licence MIT : texte complet dans
 * THIRD_PARTY.md.
 */
#include "gz.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "mh_common.h"

#define LZ_DICT_SIZE 32768u
#define LZ_DICT_SIZE_MASK (LZ_DICT_SIZE - 1)
#define MIN_MATCH_LEN 3u
#define MAX_MATCH_LEN 258u
#define LZ_CODE_BUF_SIZE (64u * 1024u)
#define LZ_CODE_BUF_MASK (LZ_CODE_BUF_SIZE - 1)
#define OUT_BUF_SIZE ((LZ_CODE_BUF_SIZE * 13u) / 10u)
#define LZ_DICT_FULL_SIZE (LZ_DICT_SIZE + MAX_MATCH_LEN - 1 + 1)
#define LZ_HASH_BITS 15
#define LZ_HASH_SHIFT ((LZ_HASH_BITS + 2) / 3)
#define LZ_HASH_SIZE (1u << LZ_HASH_BITS)
#define MAX_HUFF_SYMBOLS 288
#define MAX_HUFF_SYMBOLS_0 288
#define MAX_HUFF_SYMBOLS_1 32
#define MAX_HUFF_SYMBOLS_2 19
#define MAX_SUPPORTED_HUFF_CODESIZE 15
#define LEN_SYM_OFFSET 256

static const uint8_t LEN_SYM[256] = {
    1,  2,  3,  4,  5,  6,  7,  8,  9,  9,  10, 10, 11, 11, 12, 12, 13, 13, 13, 13, 14, 14, 14, 14, 15, 15, 15, 15,
    16, 16, 16, 16, 17, 17, 17, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 18, 18, 19, 19, 19, 19, 19, 19, 19, 19,
    20, 20, 20, 20, 20, 20, 20, 20, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 22, 22, 22, 22,
    22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
    24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25,
    25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 26, 26, 26, 26, 26, 26, 26, 26,
    26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 27, 27, 27, 27,
    27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27,
    28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
    28, 28, 28, 29};

static uint8_t len_extra(unsigned i)
{
	return i < 8 ? 0 : i < 16 ? 1 : i < 32 ? 2 : i < 64 ? 3 : i < 128 ? 4 : i < 255 ? 5 : 0;
}

/* SMALL_DIST_SYM (512) : symbole de distance des distances < 512. */
static uint8_t small_dist_sym(unsigned d)
{
	if (d < 4)
		return (uint8_t)d;
	/* 2·⌊log2 d⌋ + bit sous le bit de tête (table SMALL_DIST_SYM de miniz) */
	unsigned l = 0;
	while ((d >> (l + 1)) != 0)
		l++;
	return (uint8_t)(2 * l + ((d >> (l - 1)) & 1));
}

static const uint8_t SMALL_DIST_EXTRA[128] = {
    0, 1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
    6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};

static const uint8_t LARGE_DIST_SYM[128] = {
    0,  0,  18, 19, 20, 20, 21, 21, 22, 22, 22, 22, 23, 23, 23, 23, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25,
    25, 25, 25, 25, 25, 25, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 26, 27, 27, 27, 27,
    27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
    28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 29, 29, 29, 29, 29, 29, 29, 29,
    29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29};

static const uint8_t LARGE_DIST_EXTRA[128] = {
    0,  0,  8,  8,  9,  9,  9,  9,  10, 10, 10, 10, 10, 10, 10, 10, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11,
    11, 11, 11, 11, 11, 11, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12,
    12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13};

static const uint32_t BITMASKS[17] = {0x0000, 0x0001, 0x0003, 0x0007, 0x000F, 0x001F, 0x003F, 0x007F, 0x00FF,
				      0x01FF, 0x03FF, 0x07FF, 0x0FFF, 0x1FFF, 0x3FFF, 0x7FFF, 0xFFFF};

static const uint8_t HUFFMAN_LENGTH_ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

typedef struct {
	uint16_t key, sym_index;
} symfreq;

typedef struct {
	/* dictionnaire */
	uint8_t dict[LZ_DICT_FULL_SIZE];
	uint16_t next[LZ_DICT_SIZE], hash[LZ_DICT_SIZE];
	uint32_t max_probes[2];
	size_t code_buf_dict_pos, lookahead_size, lookahead_pos, size;
	unsigned loop_len;
	/* codes LZ */
	uint8_t codes[LZ_CODE_BUF_SIZE];
	size_t code_position, flag_position;
	uint32_t total_bytes, num_flags_left;
	/* Huffman */
	uint16_t count[3][MAX_HUFF_SYMBOLS], hcodes[3][MAX_HUFF_SYMBOLS];
	uint8_t code_sizes[3][MAX_HUFF_SYMBOLS];
	/* paramètres */
	bool greedy;
	uint32_t block_index, saved_match_dist, saved_match_len;
	uint8_t saved_lit;
	uint32_t saved_bit_buffer, saved_bits_in;
	/* sortie */
	uint8_t local[OUT_BUF_SIZE + 16];
	mh_buf *out;
	bool failed;
} comp;

typedef struct {
	uint8_t *inner;
	size_t pos;
	uint32_t bit_buffer, bits_in;
} outbuf;

static void put_bits(outbuf *o, uint32_t bits, uint32_t len)
{
	o->bit_buffer |= bits << o->bits_in;
	o->bits_in += len;
	while (o->bits_in >= 8) {
		o->inner[o->pos++] = (uint8_t)o->bit_buffer;
		o->bit_buffer >>= 8;
		o->bits_in -= 8;
	}
}

static void put_bits_no_flush(outbuf *o, uint32_t bits, uint32_t len)
{
	o->bit_buffer |= bits << o->bits_in;
	o->bits_in += len;
}

static void pad_to_bytes(outbuf *o)
{
	if (o->bits_in != 0)
		put_bits(o, 0, 8 - o->bits_in);
}

/* ------------------------------------------------------------------ Huffman */

static symfreq *radix_sort(symfreq *s0, symfreq *s1, size_t n)
{
	size_t hist[2][256];
	memset(hist, 0, sizeof hist);
	for (size_t i = 0; i < n; i++) {
		hist[0][s0[i].key & 0xFF]++;
		hist[1][(s0[i].key >> 8) & 0xFF]++;
	}
	int passes = 2;
	if (n == hist[1][0])
		passes--;
	symfreq *cur = s0, *nw = s1;
	for (int pass = 0; pass < passes; pass++) {
		size_t off[256], o = 0;
		for (int i = 0; i < 256; i++) {
			off[i] = o;
			o += hist[pass][i];
		}
		for (size_t i = 0; i < n; i++) {
			size_t j = (size_t)((cur[i].key >> (pass * 8)) & 0xFF);
			nw[off[j]++] = cur[i];
		}
		symfreq *t = cur;
		cur = nw;
		nw = t;
	}
	return cur;
}

static void min_redundancy(symfreq *s, size_t n)
{
	if (n == 0)
		return;
	if (n == 1) {
		s[0].key = 1;
		return;
	}
	s[0].key = (uint16_t)(s[0].key + s[1].key);
	size_t root = 0, leaf = 2;
	for (size_t next = 1; next < n - 1; next++) {
		if (leaf >= n || s[root].key < s[leaf].key) {
			s[next].key = s[root].key;
			s[root].key = (uint16_t)next;
			root++;
		} else {
			s[next].key = s[leaf].key;
			leaf++;
		}
		if (leaf >= n || (root < next && s[root].key < s[leaf].key)) {
			s[next].key = (uint16_t)(s[next].key + s[root].key);
			s[root].key = (uint16_t)next;
			root++;
		} else {
			s[next].key = (uint16_t)(s[next].key + s[leaf].key);
			leaf++;
		}
	}
	s[n - 2].key = 0;
	for (size_t next = n - 2; next-- > 0;)
		s[next].key = (uint16_t)(s[s[next].key].key + 1);
	int avbl = 1, used = 0;
	uint16_t dpth = 0;
	long rt = (long)n - 2, nx = (long)n - 1;
	while (avbl > 0) {
		while (rt >= 0 && s[rt].key == dpth) {
			used++;
			rt--;
		}
		while (avbl > used) {
			s[nx].key = dpth;
			nx--;
			avbl--;
		}
		avbl = 2 * used;
		dpth++;
		used = 0;
	}
}

static void enforce_max(int *num_codes, size_t list_len, size_t max)
{
	if (list_len <= 1)
		return;
	for (size_t i = max + 1; i <= 32; i++)
		num_codes[max] += num_codes[i];
	uint32_t total = 0;
	for (size_t i = max, k = 0; i >= 1; i--, k++)
		total += (uint32_t)num_codes[i] << k;
	for (uint32_t t = 1u << max; t < total; t++) {
		num_codes[max]--;
		for (size_t i = max - 1; i >= 1; i--)
			if (num_codes[i] != 0) {
				num_codes[i]--;
				num_codes[i + 1] += 2;
				break;
			}
	}
}

static uint16_t rev16(uint16_t v)
{
	uint16_t r = 0;
	for (int i = 0; i < 16; i++)
		r = (uint16_t)(r | (((unsigned)(v >> i) & 1u) << (15u - (unsigned)i)));
	return r;
}

static void optimize_table(comp *d, int t, size_t len, size_t limit, bool stat)
{
	int num_codes[33];
	uint32_t next_code[MAX_SUPPORTED_HUFF_CODESIZE + 1];
	memset(num_codes, 0, sizeof num_codes);
	memset(next_code, 0, sizeof next_code);
	if (stat) {
		for (size_t i = 0; i < len; i++)
			num_codes[d->code_sizes[t][i]]++;
	} else {
		symfreq s0[MAX_HUFF_SYMBOLS], s1[MAX_HUFF_SYMBOLS];
		size_t used = 0;
		for (size_t i = 0; i < len; i++)
			if (d->count[t][i] != 0)
				s0[used++] = (symfreq){d->count[t][i], (uint16_t)i};
		symfreq *s = radix_sort(s0, s1, used);
		min_redundancy(s, used);
		for (size_t i = 0; i < used; i++)
			num_codes[s[i].key]++;
		enforce_max(num_codes, used, limit);
		memset(d->code_sizes[t], 0, sizeof d->code_sizes[t]);
		memset(d->hcodes[t], 0, sizeof d->hcodes[t]);
		size_t last = used;
		for (size_t i = 1; i <= limit; i++) {
			size_t first = last - (size_t)num_codes[i];
			for (size_t k = first; k < last; k++)
				d->code_sizes[t][s[k].sym_index] = (uint8_t)i;
			last = first;
		}
	}
	int j = 0;
	next_code[1] = 0;
	for (size_t i = 2; i <= limit; i++) {
		j = (j + num_codes[i - 1]) << 1;
		next_code[i] = (uint32_t)j;
	}
	for (size_t i = 0; i < len; i++) {
		uint8_t cs = d->code_sizes[t][i];
		if (cs == 0)
			continue;
		uint32_t code = next_code[cs]++;
		d->hcodes[t][i] = (uint16_t)(rev16((uint16_t)code) >> (16 - cs));
	}
}

static void start_static_block(comp *d, outbuf *o)
{
	memset(d->code_sizes[0], 8, 144);
	memset(d->code_sizes[0] + 144, 9, 112);
	memset(d->code_sizes[0] + 256, 7, 24);
	memset(d->code_sizes[0] + 280, 8, 8);
	memset(d->code_sizes[1], 5, 32);
	optimize_table(d, 0, 288, 15, true);
	optimize_table(d, 1, 32, 15, true);
	put_bits(o, 1, 2);
}

typedef struct {
	uint32_t z_count;
	uint16_t repeat_count;
	uint8_t prev_code_size;
} rle_t;

static void rle_prev(rle_t *r, uint8_t *packed, size_t *pos, comp *d)
{
	if (r->repeat_count != 0) {
		if (r->repeat_count < 3) {
			d->count[2][r->prev_code_size] = (uint16_t)(d->count[2][r->prev_code_size] + r->repeat_count);
			for (unsigned i = 0; i < r->repeat_count; i++)
				packed[(*pos)++] = r->prev_code_size;
		} else {
			d->count[2][16]++;
			packed[(*pos)++] = 16;
			packed[(*pos)++] = (uint8_t)(r->repeat_count - 3);
		}
		r->repeat_count = 0;
	}
}

static void rle_zero(rle_t *r, uint8_t *packed, size_t *pos, comp *d)
{
	if (r->z_count != 0) {
		if (r->z_count < 3) {
			d->count[2][0] = (uint16_t)(d->count[2][0] + r->z_count);
			for (unsigned i = 0; i < r->z_count; i++)
				packed[(*pos)++] = 0;
		} else if (r->z_count <= 10) {
			d->count[2][17]++;
			packed[(*pos)++] = 17;
			packed[(*pos)++] = (uint8_t)(r->z_count - 3);
		} else {
			d->count[2][18]++;
			packed[(*pos)++] = 18;
			packed[(*pos)++] = (uint8_t)(r->z_count - 11);
		}
		r->z_count = 0;
	}
}

static void start_dynamic_block(comp *d, outbuf *o)
{
	d->count[0][256] = 1;
	optimize_table(d, 0, MAX_HUFF_SYMBOLS_0, 15, false);
	optimize_table(d, 1, MAX_HUFF_SYMBOLS_1, 15, false);
	size_t num_lit = 286;
	while (num_lit > 257 && d->code_sizes[0][num_lit - 1] == 0)
		num_lit--;
	size_t num_dist = 30;
	while (num_dist > 1 && d->code_sizes[1][num_dist - 1] == 0)
		num_dist--;
	uint8_t to_pack[MAX_HUFF_SYMBOLS_0 + MAX_HUFF_SYMBOLS_1], packed[MAX_HUFF_SYMBOLS_0 + MAX_HUFF_SYMBOLS_1];
	size_t total = num_lit + num_dist;
	memcpy(to_pack, d->code_sizes[0], num_lit);
	memcpy(to_pack + num_lit, d->code_sizes[1], num_dist);
	rle_t r = {0, 0, 0xFF};
	memset(d->count[2], 0, MAX_HUFF_SYMBOLS_2 * sizeof d->count[2][0]);
	size_t pos = 0;
	for (size_t i = 0; i < total; i++) {
		uint8_t cs = to_pack[i];
		if (cs == 0) {
			rle_prev(&r, packed, &pos, d);
			r.z_count++;
			if (r.z_count == 138)
				rle_zero(&r, packed, &pos, d);
		} else {
			rle_zero(&r, packed, &pos, d);
			if (cs != r.prev_code_size) {
				rle_prev(&r, packed, &pos, d);
				d->count[2][cs]++;
				packed[pos++] = cs;
			} else {
				r.repeat_count++;
				if (r.repeat_count == 6)
					rle_prev(&r, packed, &pos, d);
			}
		}
		r.prev_code_size = cs;
	}
	if (r.repeat_count != 0)
		rle_prev(&r, packed, &pos, d);
	else
		rle_zero(&r, packed, &pos, d);
	optimize_table(d, 2, MAX_HUFF_SYMBOLS_2, 7, false);
	put_bits_no_flush(o, 2, 2);
	put_bits_no_flush(o, (uint32_t)(num_lit - 257), 5);
	put_bits_no_flush(o, (uint32_t)(num_dist - 1), 5);
	size_t nbl = 18;
	for (size_t i = 19; i-- > 0;) {
		if (d->code_sizes[2][HUFFMAN_LENGTH_ORDER[i]] != 0)
			break;
		nbl--;
	}
	/* 18 − (zéros en fin de l'ordre), puis max(4, … + 1) */
	nbl = nbl + 1 < 4 ? 4 : nbl + 1;
	put_bits(o, (uint32_t)nbl - 4, 4);
	for (size_t i = 0; i < nbl; i++)
		put_bits(o, d->code_sizes[2][HUFFMAN_LENGTH_ORDER[i]], 3);
	size_t k = 0;
	while (k < pos) {
		unsigned code = packed[k++];
		put_bits(o, d->hcodes[2][code], d->code_sizes[2][code]);
		if (code >= 16) {
			static const uint32_t EXTRA[3] = {2, 3, 7};
			put_bits(o, packed[k], EXTRA[code - 16]);
			k++;
		}
	}
}

static void compress_lz_codes(comp *d, outbuf *o)
{
	uint32_t flags = 1;
	uint64_t bb = o->bit_buffer;
	uint32_t bin = o->bits_in;
	size_t used = d->code_position < LZ_CODE_BUF_SIZE ? d->code_position : LZ_CODE_BUF_SIZE;
	size_t i = 0;
#define PUT_FAST(b, l)                                                                                             \
	do {                                                                                                       \
		bb |= (uint64_t)(b) << bin;                                                                        \
		bin += (l);                                                                                        \
	} while (0)
	while (i < used) {
		if (flags == 1) {
			flags = (uint32_t)d->codes[i] | 0x100;
			i++;
		}
		if (flags & 1) {
			flags >>= 1;
			unsigned match_len = d->codes[i & LZ_CODE_BUF_MASK];
			unsigned match_dist = (unsigned)d->codes[(i + 1) & LZ_CODE_BUF_MASK] |
					      ((unsigned)d->codes[(i + 2) & LZ_CODE_BUF_MASK] << 8);
			i += 3;
			size_t len_sym = (size_t)(LEN_SYM[match_len] & 31) + LEN_SYM_OFFSET;
			PUT_FAST(d->hcodes[0][len_sym], d->code_sizes[0][len_sym]);
			PUT_FAST((uint64_t)match_len & BITMASKS[len_extra(match_len) & 7], len_extra(match_len));
			size_t sym, extra;
			if (match_dist < 512) {
				sym = small_dist_sym(match_dist);
				extra = SMALL_DIST_EXTRA[match_dist >> 2];
			} else {
				sym = LARGE_DIST_SYM[match_dist >> 8];
				extra = LARGE_DIST_EXTRA[match_dist >> 8];
			}
			PUT_FAST(d->hcodes[1][sym], d->code_sizes[1][sym]);
			PUT_FAST((uint64_t)match_dist & BITMASKS[extra & 15], (uint32_t)extra);
		} else {
			for (int k = 0; k < 3; k++) {
				flags >>= 1;
				uint8_t lit = d->codes[i & LZ_CODE_BUF_MASK];
				i++;
				PUT_FAST(d->hcodes[0][lit], d->code_sizes[0][lit]);
				if ((flags & 1) || i >= used)
					break;
			}
		}
		/* BitBuffer::flush */
		for (int k = 0; k < 8; k++)
			o->inner[o->pos + (size_t)k] = (uint8_t)(bb >> (8 * k));
		o->pos += bin >> 3;
		bb >>= bin & ~7u;
		bin &= 7;
	}
#undef PUT_FAST
	o->bits_in = 0;
	o->bit_buffer = 0;
	while (bin != 0) {
		uint32_t n = bin < 16 ? bin : 16;
		put_bits(o, (uint32_t)bb & BITMASKS[n], n);
		bb >>= n;
		bin -= n;
	}
	put_bits(o, d->hcodes[0][256], d->code_sizes[0][256]);
}

static void compress_block(comp *d, outbuf *o, bool stat)
{
	if (stat)
		start_static_block(d, o);
	else
		start_dynamic_block(d, o);
	compress_lz_codes(d, o);
}

static void init_flag(comp *d)
{
	if (d->num_flags_left == 8) {
		d->codes[(uint16_t)d->flag_position] = 0;
		d->code_position--;
	} else {
		d->codes[(uint16_t)d->flag_position] = (uint8_t)(d->codes[(uint16_t)d->flag_position] >> d->num_flags_left);
	}
}

/* flush_block (Finish ou None), sortie ajoutée à d->out. */
static void flush_block(comp *d, bool finish)
{
	outbuf o = {d->local, 0, d->saved_bit_buffer, d->saved_bits_in};
	if (d->total_bytes > 0 || finish) {
		init_flag(d);
		put_bits(&o, finish ? 1 : 0, 1);
		outbuf saved = o;
		bool use_static = d->total_bytes < 48;
		compress_block(d, &o, use_static);
		bool expanded = d->total_bytes > 32 && o.pos - saved.pos + 1 >= d->total_bytes &&
				d->lookahead_pos - d->code_buf_dict_pos <= d->size;
		if (expanded) {
			o = saved;
			put_bits(&o, 0, 2);
			pad_to_bytes(&o);
			put_bits(&o, d->total_bytes & 0xFFFF, 16);
			put_bits(&o, ~d->total_bytes & 0xFFFF, 16);
			size_t start = d->code_buf_dict_pos & LZ_DICT_SIZE_MASK;
			size_t end = (d->code_buf_dict_pos + d->total_bytes) & LZ_DICT_SIZE_MASK;
			if (start < end) {
				memcpy(o.inner + o.pos, d->dict + start, end - start);
				o.pos += end - start;
			} else if (d->total_bytes > 0) {
				memcpy(o.inner + o.pos, d->dict + start, LZ_DICT_SIZE - start);
				o.pos += LZ_DICT_SIZE - start;
				memcpy(o.inner + o.pos, d->dict, end);
				o.pos += end;
			}
		}
	}
	if (finish)
		pad_to_bytes(&o);
	memset(d->count[0], 0, MAX_HUFF_SYMBOLS_0 * sizeof d->count[0][0]);
	memset(d->count[1], 0, MAX_HUFF_SYMBOLS_1 * sizeof d->count[1][0]);
	d->code_position = 1;
	d->flag_position = 0;
	d->num_flags_left = 8;
	d->code_buf_dict_pos += d->total_bytes;
	d->total_bytes = 0;
	d->block_index++;
	d->saved_bit_buffer = o.bit_buffer;
	d->saved_bits_in = o.bits_in;
	mh_buf_put(d->out, d->local, o.pos);
}

static void consume_flag(comp *d)
{
	if (--d->num_flags_left == 0) {
		d->num_flags_left = 8;
		d->flag_position = d->code_position;
		d->code_position++;
	}
}

static void record_literal(comp *d, uint8_t lit)
{
	d->total_bytes++;
	d->codes[(uint16_t)d->code_position++] = lit;
	d->codes[(uint16_t)d->flag_position] = (uint8_t)(d->codes[(uint16_t)d->flag_position] >> 1);
	consume_flag(d);
	d->count[0][lit]++;
}

static void record_match(comp *d, uint32_t match_len, uint32_t match_dist)
{
	d->total_bytes += match_len;
	match_dist -= 1;
	uint8_t ml = (uint8_t)(match_len - MIN_MATCH_LEN);
	d->codes[(uint16_t)d->code_position++] = ml;
	d->codes[(uint16_t)d->code_position++] = (uint8_t)match_dist;
	d->codes[(uint16_t)d->code_position++] = (uint8_t)(match_dist >> 8);
	uint8_t *f = &d->codes[(uint16_t)d->flag_position];
	*f = (uint8_t)((*f >> 1) | 0x80);
	consume_flag(d);
	unsigned symbol = match_dist < 512 ? small_dist_sym(match_dist) : LARGE_DIST_SYM[(match_dist >> 8) & 127];
	d->count[1][symbol]++;
	d->count[0][(LEN_SYM[ml] & 31) + LEN_SYM_OFFSET]++;
}

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint64_t rd64(const comp *d, size_t pos)
{
	pos &= LZ_DICT_SIZE_MASK;
	uint64_t v = 0;
	for (int k = 7; k >= 0; k--)
		v = (v << 8) | d->dict[pos + (size_t)k];
	return v;
}

static void find_match(const comp *d, size_t lookahead_pos, size_t max_dist, uint32_t max_match_len, uint32_t *mdist,
		       uint32_t *mlen)
{
	uint32_t match_dist = *mdist, match_len = *mlen;
	if (max_match_len > MAX_MATCH_LEN)
		max_match_len = MAX_MATCH_LEN;
	if (match_len < 1)
		match_len = 1;
	if (max_match_len <= match_len)
		goto done;
	size_t pos = lookahead_pos & LZ_DICT_SIZE_MASK, probe_pos = pos;
	uint32_t left = match_len < 32 ? d->max_probes[0] : d->max_probes[1];
	uint16_t c01 = rd16(d->dict + pos + match_len - 1), s01 = rd16(d->dict + pos);
	for (;;) {
		size_t dist = 0;
		bool found = false;
		while (!found) {
			if (--left == 0)
				goto done;
			for (int k = 0; k < 3; k++) {
				size_t npp = d->next[probe_pos];
				dist = (lookahead_pos - npp) & 0xFFFF;
				if (npp == 0 || dist > max_dist || (size_t)match_len - 1 >= MAX_MATCH_LEN)
					goto done;
				probe_pos = npp & LZ_DICT_SIZE_MASK;
				if (rd16(d->dict + probe_pos + match_len - 1) == c01) {
					found = true;
					break;
				}
			}
		}
		if (dist == 0)
			goto done;
		if (rd16(d->dict + probe_pos) != s01)
			continue;
		size_t p = pos + 2, q = probe_pos + 2;
		bool cont = false;
		for (unsigned k = 0; k < d->loop_len; k++) {
			uint64_t x = rd64(d, p) ^ rd64(d, q);
			if (x == 0) {
				p += 8;
				q += 8;
			} else {
				unsigned tz = (unsigned)__builtin_ctzll(x);
				size_t probe_len = p - pos + (tz >> 3);
				if (probe_len > match_len) {
					match_dist = (uint32_t)dist;
					match_len = (uint32_t)(probe_len < max_match_len ? probe_len : max_match_len);
					if (match_len >= max_match_len)
						goto done;
					size_t at = pos + match_len;
					c01 = rd16(d->dict + (at > 0 ? at - 1 : 0));
				}
				cont = true;
				break;
			}
		}
		if (cont)
			continue;
		match_dist = (uint32_t)dist;
		match_len = max_match_len < MAX_MATCH_LEN ? max_match_len : MAX_MATCH_LEN;
		goto done;
	}
done:
	*mdist = match_dist;
	*mlen = match_len;
}

static void compress_normal(comp *d, const uint8_t *in, size_t n)
{
	size_t src_pos = 0, lookahead_size = d->lookahead_size, lookahead_pos = d->lookahead_pos;
	uint8_t saved_lit = d->saved_lit;
	uint32_t saved_match_dist = d->saved_match_dist, saved_match_len = d->saved_match_len;
	while (src_pos < n || lookahead_size != 0) { /* flush = Finish */
		size_t left = n - src_pos;
		size_t num = left < MAX_MATCH_LEN - lookahead_size ? left : MAX_MATCH_LEN - lookahead_size;
		const uint8_t *bytes = in + src_pos;
		if (lookahead_size + d->size >= MIN_MATCH_LEN - 1 && num > 0) {
			size_t dst_pos = (lookahead_pos + lookahead_size) & LZ_DICT_SIZE_MASK;
			size_t ins_pos = lookahead_pos + lookahead_size - 2;
			uint16_t hash = (uint16_t)((((unsigned)d->dict[ins_pos & LZ_DICT_SIZE_MASK] << LZ_HASH_SHIFT) ^
						    (unsigned)d->dict[(ins_pos + 1) & LZ_DICT_SIZE_MASK]) &
						   (LZ_HASH_SIZE - 1));
			lookahead_size += num;
			for (size_t k = 0; k < num; k++) {
				uint8_t c = bytes[k];
				d->dict[dst_pos] = c;
				if (dst_pos < MAX_MATCH_LEN - 1)
					d->dict[LZ_DICT_SIZE + dst_pos] = c;
				hash = (uint16_t)(((unsigned)(uint16_t)((unsigned)hash << LZ_HASH_SHIFT) ^ (unsigned)c) & (LZ_HASH_SIZE - 1));
				d->next[ins_pos & LZ_DICT_SIZE_MASK] = d->hash[hash];
				d->hash[hash] = (uint16_t)ins_pos;
				dst_pos = (dst_pos + 1) & LZ_DICT_SIZE_MASK;
				ins_pos++;
			}
			src_pos += num;
		} else {
			for (size_t k = 0; k < num; k++) {
				uint8_t c = bytes[k];
				size_t dst_pos = (lookahead_pos + lookahead_size) & LZ_DICT_SIZE_MASK;
				d->dict[dst_pos] = c;
				if (dst_pos < MAX_MATCH_LEN - 1)
					d->dict[LZ_DICT_SIZE + dst_pos] = c;
				lookahead_size++;
				if (lookahead_size + d->size >= MIN_MATCH_LEN) {
					size_t ins_pos = lookahead_pos + lookahead_size - 3;
					uint32_t hash = (((uint32_t)d->dict[ins_pos & LZ_DICT_SIZE_MASK] << (LZ_HASH_SHIFT * 2)) ^
							 (((uint32_t)d->dict[(ins_pos + 1) & LZ_DICT_SIZE_MASK] << LZ_HASH_SHIFT) ^ c)) &
							(LZ_HASH_SIZE - 1);
					d->next[ins_pos & LZ_DICT_SIZE_MASK] = d->hash[hash];
					d->hash[hash] = (uint16_t)ins_pos;
				}
			}
			src_pos += num;
		}
		if (LZ_DICT_SIZE - lookahead_size < d->size)
			d->size = LZ_DICT_SIZE - lookahead_size;
		size_t len_to_move = 1;
		uint32_t cur_dist = 0, cur_len = saved_match_len != 0 ? saved_match_len : MIN_MATCH_LEN - 1;
		size_t cur_pos = lookahead_pos & LZ_DICT_SIZE_MASK;
		find_match(d, lookahead_pos, d->size, (uint32_t)lookahead_size, &cur_dist, &cur_len);
		bool far_and_small = cur_len == MIN_MATCH_LEN && cur_dist >= 8 * 1024;
		if (far_and_small || cur_pos == cur_dist) {
			cur_dist = 0;
			cur_len = 0;
		}
		size_t lit_at = cur_pos < LZ_DICT_FULL_SIZE - 1 ? cur_pos : LZ_DICT_FULL_SIZE - 1;
		if (saved_match_len != 0) {
			if (cur_len > saved_match_len) {
				record_literal(d, saved_lit);
				if (cur_len >= 128) {
					record_match(d, cur_len, cur_dist);
					saved_match_len = 0;
					len_to_move = cur_len;
				} else {
					saved_lit = d->dict[cur_pos];
					saved_match_dist = cur_dist;
					saved_match_len = cur_len;
				}
			} else {
				record_match(d, saved_match_len, saved_match_dist);
				len_to_move = saved_match_len - 1;
				saved_match_len = 0;
			}
		} else if (cur_dist == 0) {
			record_literal(d, d->dict[lit_at]);
		} else if (d->greedy || cur_len >= 128) {
			record_match(d, cur_len, cur_dist);
			len_to_move = cur_len;
		} else {
			saved_lit = d->dict[lit_at];
			saved_match_dist = cur_dist;
			saved_match_len = cur_len;
		}
		lookahead_pos += len_to_move;
		lookahead_size -= len_to_move;
		d->size = d->size + len_to_move < LZ_DICT_SIZE ? d->size + len_to_move : LZ_DICT_SIZE;
		bool tight = d->code_position > LZ_CODE_BUF_SIZE - 8;
		bool fat = ((d->code_position * 115) >> 7) >= d->total_bytes;
		bool buf_fat = d->total_bytes > 31 * 1024 && fat;
		if (tight || buf_fat) {
			d->lookahead_size = lookahead_size;
			d->lookahead_pos = lookahead_pos;
			flush_block(d, false);
		}
	}
	d->lookahead_size = lookahead_size;
	d->lookahead_pos = lookahead_pos;
	d->saved_lit = saved_lit;
	d->saved_match_dist = saved_match_dist;
	d->saved_match_len = saved_match_len;
}

int mh_gzip_flate2(const void *data, size_t n, mh_buf *out)
{
	comp *d = calloc(1, sizeof *d);
	if (!d)
		return -1;
	/* create_comp_flags_from_zip_params(6, -15, 0) : 128 sondes, analyse paresseuse, brut */
	uint32_t flags = 128;
	d->max_probes[0] = 1 + ((flags & 0xFFF) + 2) / 3;
	d->max_probes[1] = 1 + (((flags & 0xFFF) >> 2) + 2) / 3;
	d->loop_len = 32;
	d->greedy = false;
	d->code_position = 1;
	d->num_flags_left = 8;
	d->out = out;
	static const unsigned char head[10] = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 255};
	mh_buf_put(out, head, sizeof head);
	const uint8_t *in = data ? data : (const uint8_t *)"";
	compress_normal(d, in, n);
	/* compress_inner : lookahead vide, entrée consommée, Finish : dernier bloc */
	flush_block(d, true);
	uLong crc = crc32(0L, Z_NULL, 0);
	for (size_t off = 0; off < n;) {
		uInt k = n - off > 0x40000000u ? 0x40000000u : (uInt)(n - off);
		crc = crc32(crc, in + off, k);
		off += k;
	}
	unsigned char tail[8];
	for (int k = 0; k < 4; k++) {
		tail[k] = (unsigned char)(crc >> (8 * k));
		tail[4 + k] = (unsigned char)((uint32_t)n >> (8 * k));
	}
	mh_buf_put(out, tail, 8);
	free(d);
	return mh_buf_failed(out) ? -1 : 0;
}
