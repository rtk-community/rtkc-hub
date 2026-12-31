/*
 * QR code en SVG, identique octet pour octet à mfa::qr_svg du hub Rust, c'est-à-dire à la crate
 * `qrcode` 0.14.1 (Cargo.lock) : QrCode::with_error_correction_level(données, M), puis
 * render::<svg::Color>().min_dimensions(200, 200).quiet_zone(true), couleurs #000000/#ffffff.
 *
 * Porté de cette crate. Copyright (c) 2016 kennytm. Licence MIT (au choix avec Apache-2.0) : texte
 * complet dans THIRD_PARTY.md.
 *
 * Ce n'est pas « un » encodeur QR : la norme laisse des choix (découpage en segments, masque),
 * et la crate fait les siens. Ils sont repris un à un :
 *   - découpage : automate de la crate (optimize.rs : Parser, avec la détection des paires
 *     Shift-JIS en mode kanji), puis fusion des segments voisins quand elle ne coûte pas plus
 *     (Optimizer), calculée pour la version 9, puis 26, puis 40 (bits.rs : encode_auto) ;
 *   - plus petite version qui contient les bits (find_min_version, recherche dichotomique) ;
 *   - remplissage (terminateur, octets 0xEC 0x11), Reed-Solomon par blocs, entrelacement ;
 *   - dessin des motifs fixes dans l'ordre de la crate, placement des données ;
 *   - masque : les 8 essayés, score de pénalité DE LA CRATE (canvas.rs : sa règle d'équilibre
 *     et sa règle des motifs de repère diffèrent de la norme), premier minimum retenu ;
 *   - rendu SVG au caractère près (render/svg.rs).
 * Tables de la norme : src/qr_tables.h (relevées dans la crate par tools/qr_tables.py).
 * Seules les versions normales servent (encode_auto n'emploie jamais les micro QR codes).
 *
 * Les calculs de pénalité sont faits en entiers 16 bits non signés, comme la crate (u16).
 */
#include <stdlib.h>
#include <string.h>

#include "qr.h"
#include "qr_tables.h"

#include "mh_common.h"

enum { M_NUM = 0, M_ALNUM = 1, M_BYTE = 2, M_KANJI = 3 };

/* ------------------------------------------------------------------ types.rs */

static unsigned length_bits(int mode, int version)
{
	if (version <= 9)
		return mode == M_NUM ? 10 : mode == M_ALNUM ? 9 : 8;
	if (version <= 26)
		return mode == M_NUM ? 12 : mode == M_ALNUM ? 11 : mode == M_BYTE ? 16 : 10;
	return mode == M_NUM ? 14 : mode == M_ALNUM ? 13 : mode == M_BYTE ? 16 : 12;
}

static size_t data_bits(int mode, size_t n)
{
	switch (mode) {
	case M_NUM:
		return (n * 10 + 2) / 3;
	case M_ALNUM:
		return (n * 11 + 1) / 2;
	case M_BYTE:
		return n * 8;
	default:
		return n * 13;
	}
}

/* Mode::max : ordre partiel Numeric < Alphanumeric < Byte, Kanji < Byte ; incomparables → Byte. */
static int mode_max(int a, int b)
{
	if (a == b)
		return b;
	if ((a == M_NUM && b == M_ALNUM) || b == M_BYTE)
		return b; /* Less */
	if ((a == M_ALNUM && b == M_NUM) || a == M_BYTE)
		return a; /* Greater */
	return M_BYTE;
}

/* ------------------------------------------------------------------ optimize.rs */

typedef struct {
	int mode;
	size_t begin, end;
} seg;

static size_t seg_len(const seg *s, int version)
{
	size_t bytes = s->end - s->begin;
	size_t chars = s->mode == M_KANJI ? bytes / 2 : bytes;
	return 4 + length_bits(s->mode, version) + data_bits(s->mode, chars);
}

enum { C_END, C_SYMBOL, C_NUMERIC, C_ALPHA, C_HI1, C_HI2, C_HI3, C_LO1, C_LO2, C_BYTE };
enum { S_INIT = 0, S_NUM = 10, S_ALPHA = 20, S_BYTE = 30, S_HI12 = 40, S_HI3 = 50, S_KANJI = 60 };
enum { A_IDLE, A_NUM, A_ALPHA, A_BYTE, A_KANJI, A_KANJI_SINGLE };

static int char_class(unsigned char c)
{
	if (c == 0x20 || c == 0x24 || c == 0x25 || c == 0x2a || c == 0x2b || (c >= 0x2d && c <= 0x2f) ||
	    c == 0x3a)
		return C_SYMBOL;
	if (c >= 0x30 && c <= 0x39)
		return C_NUMERIC;
	if (c >= 0x41 && c <= 0x5a)
		return C_ALPHA;
	if (c >= 0x81 && c <= 0x9f)
		return C_HI1;
	if (c >= 0xe0 && c <= 0xea)
		return C_HI2;
	if (c == 0xeb)
		return C_HI3;
	if (c == 0x40 || (c >= 0x5b && c <= 0x7e) || c == 0x80 || (c >= 0xa0 && c <= 0xbf))
		return C_LO1;
	if ((c >= 0xc0 && c <= 0xdf) || (c >= 0xec && c <= 0xfc))
		return C_LO2;
	return C_BYTE;
}

/* STATE_TRANSITION[état + classe] = (état suivant, action) */
static const unsigned char TRANSITION[70][2] = {
	/* Init */
	{S_INIT, A_IDLE}, {S_ALPHA, A_IDLE}, {S_NUM, A_IDLE}, {S_ALPHA, A_IDLE}, {S_HI12, A_IDLE},
	{S_HI12, A_IDLE}, {S_HI3, A_IDLE}, {S_BYTE, A_IDLE}, {S_BYTE, A_IDLE}, {S_BYTE, A_IDLE},
	/* Numeric */
	{S_INIT, A_NUM}, {S_ALPHA, A_NUM}, {S_NUM, A_IDLE}, {S_ALPHA, A_NUM}, {S_HI12, A_NUM},
	{S_HI12, A_NUM}, {S_HI3, A_NUM}, {S_BYTE, A_NUM}, {S_BYTE, A_NUM}, {S_BYTE, A_NUM},
	/* Alpha */
	{S_INIT, A_ALPHA}, {S_ALPHA, A_IDLE}, {S_NUM, A_ALPHA}, {S_ALPHA, A_IDLE}, {S_HI12, A_ALPHA},
	{S_HI12, A_ALPHA}, {S_HI3, A_ALPHA}, {S_BYTE, A_ALPHA}, {S_BYTE, A_ALPHA}, {S_BYTE, A_ALPHA},
	/* Byte */
	{S_INIT, A_BYTE}, {S_ALPHA, A_BYTE}, {S_NUM, A_BYTE}, {S_ALPHA, A_BYTE}, {S_HI12, A_BYTE},
	{S_HI12, A_BYTE}, {S_HI3, A_BYTE}, {S_BYTE, A_IDLE}, {S_BYTE, A_IDLE}, {S_BYTE, A_IDLE},
	/* KanjiHi12 */
	{S_INIT, A_KANJI_SINGLE}, {S_ALPHA, A_KANJI_SINGLE}, {S_NUM, A_KANJI_SINGLE}, {S_KANJI, A_IDLE},
	{S_KANJI, A_IDLE}, {S_KANJI, A_IDLE}, {S_KANJI, A_IDLE}, {S_KANJI, A_IDLE}, {S_KANJI, A_IDLE},
	{S_BYTE, A_KANJI_SINGLE},
	/* KanjiHi3 */
	{S_INIT, A_KANJI_SINGLE}, {S_ALPHA, A_KANJI_SINGLE}, {S_NUM, A_KANJI_SINGLE}, {S_KANJI, A_IDLE},
	{S_KANJI, A_IDLE}, {S_HI12, A_KANJI_SINGLE}, {S_HI3, A_KANJI_SINGLE}, {S_KANJI, A_IDLE},
	{S_BYTE, A_KANJI_SINGLE}, {S_BYTE, A_KANJI_SINGLE},
	/* Kanji */
	{S_INIT, A_KANJI}, {S_ALPHA, A_KANJI}, {S_NUM, A_KANJI}, {S_ALPHA, A_KANJI}, {S_HI12, A_IDLE},
	{S_HI12, A_IDLE}, {S_HI3, A_IDLE}, {S_BYTE, A_KANJI}, {S_BYTE, A_KANJI}, {S_BYTE, A_KANJI},
};

/* Parser : segments bruts dans `out` (au plus n + 1). Rend leur nombre. */
static size_t parse(const unsigned char *d, size_t n, seg *out)
{
	size_t count = 0, begin = 0;
	int state = S_INIT;
	for (size_t i = 0; i <= n; i++) {
		int cls = i == n ? C_END : char_class(d[i]);
		int next = TRANSITION[state + cls][0], action = TRANSITION[state + cls][1];
		state = next;
		int mode;
		switch (action) {
		case A_IDLE:
			continue;
		case A_NUM:
			mode = M_NUM;
			break;
		case A_ALPHA:
			mode = M_ALNUM;
			break;
		case A_BYTE:
			mode = M_BYTE;
			break;
		case A_KANJI:
			mode = M_KANJI;
			break;
		default: { /* KanjiAndSingleByte */
			size_t next_begin = i - 1;
			if (begin == next_begin) {
				mode = M_BYTE;
			} else {
				out[count++] = (seg){M_KANJI, begin, next_begin};
				out[count++] = (seg){M_BYTE, next_begin, next_begin + 1};
				begin = next_begin + 1;
				/* La crate rend le segment d'un octet, puis reprend AU caractère suivant :
				 * le caractère i est déjà lu (état mis à jour), son segment commence à
				 * begin ; rien d'autre à émettre pour lui. */
				continue;
			}
		}
		}
		out[count++] = (seg){mode, begin, i};
		begin = i;
	}
	return count;
}

/* Optimizer : fusion des segments voisins (en place dans `out`), pour `version`. */
static size_t optimize(const seg *in, size_t n, int version, seg *out)
{
	if (n == 0)
		return 0;
	size_t count = 0;
	seg last = in[0];
	size_t last_size = seg_len(&last, version);
	for (size_t k = 1; k < n; k++) {
		size_t sz = seg_len(&in[k], version);
		seg merged = {mode_max(last.mode, in[k].mode), last.begin, in[k].end};
		size_t msz = seg_len(&merged, version);
		if (last_size + sz >= msz) {
			last = merged;
			last_size = msz;
		} else {
			out[count++] = last;
			last = in[k];
			last_size = sz;
		}
	}
	out[count++] = last;
	return count;
}

/* ------------------------------------------------------------------ bits.rs */

typedef struct {
	unsigned char *data;
	size_t len, cap;
	unsigned bit_offset;
	int version;
} bits;

static int bits_push_byte(bits *b, unsigned v)
{
	if (b->len == b->cap)
		return -1;
	b->data[b->len++] = (unsigned char)(v & 0xff);
	return 0;
}

static int push_number(bits *b, unsigned n, unsigned number)
{
	unsigned o = b->bit_offset, e = o + n;
	size_t last = b->len - 1;
	int rc = 0;
	if (o == 0 && e <= 8) {
		rc = bits_push_byte(b, number << (8 - e));
	} else if (o == 0) {
		rc = bits_push_byte(b, number >> (e - 8));
		rc = rc ? rc : bits_push_byte(b, number << (16 - e));
	} else if (e <= 8) {
		b->data[last] |= (unsigned char)((number << (8 - e)) & 0xff);
	} else if (e <= 16) {
		b->data[last] |= (unsigned char)((number >> (e - 8)) & 0xff);
		rc = bits_push_byte(b, number << (16 - e));
	} else {
		b->data[last] |= (unsigned char)((number >> (e - 8)) & 0xff);
		rc = bits_push_byte(b, number >> (e - 16));
		rc = rc ? rc : bits_push_byte(b, number << (24 - e));
	}
	b->bit_offset = e & 7;
	return rc;
}

static size_t bits_len(const bits *b)
{
	return b->bit_offset == 0 ? b->len * 8 : (b->len - 1) * 8 + b->bit_offset;
}

static unsigned alnum_digit(unsigned char c)
{
	if (c >= '0' && c <= '9')
		return (unsigned)(c - '0');
	if (c >= 'A' && c <= 'Z')
		return (unsigned)(c - 'A') + 10;
	switch (c) {
	case ' ':
		return 36;
	case '$':
		return 37;
	case '%':
		return 38;
	case '*':
		return 39;
	case '+':
		return 40;
	case '-':
		return 41;
	case '.':
		return 42;
	case '/':
		return 43;
	case ':':
		return 44;
	default:
		return 0;
	}
}

/* push_segments : -1 si trop long (DataTooLong), -2 si kanji impair (InvalidCharacter). */
static int push_segment(bits *b, const unsigned char *d, const seg *s)
{
	const unsigned char *p = d + s->begin;
	size_t n = s->end - s->begin;
	size_t raw = s->mode == M_KANJI ? n / 2 : n;
	unsigned lb = length_bits(s->mode, b->version);
	static const unsigned indicator[4] = {1, 2, 4, 8};
	if (push_number(b, 4, indicator[s->mode]) || lb > 16 || raw >= ((size_t)1 << lb) ||
	    push_number(b, lb, (unsigned)raw))
		return -1;
	switch (s->mode) {
	case M_NUM:
		for (size_t i = 0; i < n; i += 3) {
			size_t k = n - i < 3 ? n - i : 3;
			unsigned v = 0;
			for (size_t j = 0; j < k; j++)
				v = v * 10 + (unsigned)(p[i + j] - '0');
			if (push_number(b, (unsigned)(k * 3 + 1), v))
				return -1;
		}
		break;
	case M_ALNUM:
		for (size_t i = 0; i < n; i += 2) {
			size_t k = n - i < 2 ? n - i : 2;
			unsigned v = 0;
			for (size_t j = 0; j < k; j++)
				v = v * 45 + alnum_digit(p[i + j]);
			if (push_number(b, (unsigned)(k * 5 + 1), v))
				return -1;
		}
		break;
	case M_BYTE:
		for (size_t i = 0; i < n; i++)
			if (push_number(b, 8, p[i]))
				return -1;
		break;
	default:
		for (size_t i = 0; i < n; i += 2) {
			if (n - i < 2)
				return -2;
			unsigned cp = (unsigned)p[i] * 256 + p[i + 1];
			unsigned by = cp < 0xe040 ? cp - 0x8140 : cp - 0xc140;
			if (push_number(b, 13, (by >> 8) * 0xc0 + (by & 0xff)))
				return -1;
		}
	}
	return 0;
}

static int push_terminator(bits *b, int ec)
{
	size_t cur = bits_len(b), cap = QR_DATA_LENGTHS[b->version - 1][ec];
	if (cur > cap)
		return -1;
	size_t term = cap - cur < 4 ? cap - cur : 4;
	if (term > 0 && push_number(b, (unsigned)term, 0))
		return -1;
	if (bits_len(b) < cap) {
		b->bit_offset = 0;
		size_t want = cap / 8;
		for (size_t i = 0; b->len < want; i++)
			if (bits_push_byte(b, i % 2 == 0 ? 0xec : 0x11))
				return -1;
	}
	if (bits_len(b) < cap && bits_push_byte(b, 0))
		return -1;
	return 0;
}

static int find_min_version(size_t length, int ec)
{
	size_t base = 0, size = 39;
	while (size > 1) {
		size_t half = size / 2, mid = base + half;
		base = QR_DATA_LENGTHS[mid][ec] > length ? base : mid;
		size -= half;
	}
	base = QR_DATA_LENGTHS[base][ec] >= length ? base : base + 1;
	return (int)base + 1;
}

/* ------------------------------------------------------------------ ec.rs */

static unsigned char gf_mul(unsigned char x, unsigned char y)
{
	unsigned z = 0;
	for (int i = 7; i >= 0; i--) {
		z = (z << 1) ^ ((z >> 7) * 0x11d);
		z ^= ((unsigned)(y >> i) & 1) * x;
	}
	return (unsigned char)z;
}

/* Reste de données·x^n divisé par le polynôme générateur de degré n (norme). */
static void reed_solomon(const unsigned char *d, size_t len, unsigned n, unsigned char *ecc)
{
	unsigned char gen[70] = {0};
	gen[n - 1] = 1;
	unsigned char root = 1;
	for (unsigned i = 0; i < n; i++) {
		for (unsigned j = 0; j < n; j++) {
			gen[j] = gf_mul(gen[j], root);
			if (j + 1 < n)
				gen[j] ^= gen[j + 1];
		}
		root = gf_mul(root, 0x02);
	}
	memset(ecc, 0, n);
	for (size_t i = 0; i < len; i++) {
		unsigned char f = d[i] ^ ecc[0];
		memmove(ecc, ecc + 1, n - 1);
		ecc[n - 1] = 0;
		for (unsigned j = 0; j < n; j++)
			ecc[j] ^= gf_mul(gen[j], f);
	}
}

/* ------------------------------------------------------------------ canvas.rs */

enum { EMPTY = 0, MASKED_LIGHT = 1, MASKED_DARK = 2, UNMASKED_LIGHT = 3, UNMASKED_DARK = 4 };

typedef struct {
	int width, version, ec;
	unsigned char *m;
} canvas;

static size_t idx(const canvas *c, int x, int y)
{
	if (x < 0)
		x += c->width;
	if (y < 0)
		y += c->width;
	return (size_t)y * (size_t)c->width + (size_t)x;
}

static void put(canvas *c, int x, int y, bool dark)
{
	c->m[idx(c, x, y)] = dark ? MASKED_DARK : MASKED_LIGHT;
}

static bool is_dark(unsigned char m)
{
	return m == MASKED_DARK || m == UNMASKED_DARK;
}

static int iabs(int v)
{
	return v < 0 ? -v : v;
}

static void draw_finder_at(canvas *c, int x, int y)
{
	int l = x >= 0 ? -3 : -4, r = x >= 0 ? 4 : 3, t = y >= 0 ? -3 : -4, b = y >= 0 ? 4 : 3;
	for (int j = t; j <= b; j++)
		for (int i = l; i <= r; i++) {
			int a = iabs(i) > iabs(j) ? iabs(i) : iabs(j);
			put(c, x + i, y + j, a == 4 ? false : a == 3 ? true : a == 2 ? false : true);
		}
}

static void draw_alignment_at(canvas *c, int x, int y)
{
	if (c->m[idx(c, x, y)] != EMPTY)
		return;
	for (int j = -2; j <= 2; j++)
		for (int i = -2; i <= 2; i++)
			put(c, x + i, y + j, iabs(i) == 2 || iabs(j) == 2 || (i == 0 && j == 0));
}

static void draw_number(canvas *c, uint32_t number, unsigned nbits, const int8_t (*coords)[2], size_t n)
{
	uint32_t mask = (uint32_t)1 << (nbits - 1);
	for (size_t k = 0; k < n; k++) {
		put(c, coords[k][0], coords[k][1], (mask & number) != 0);
		mask >>= 1;
	}
}

static void draw_format(canvas *c, uint16_t info)
{
	draw_number(c, info, 15, QR_FORMAT_INFO_COORDS_QR_MAIN, 15);
	draw_number(c, info, 15, QR_FORMAT_INFO_COORDS_QR_SIDE, 15);
	put(c, 8, -8, true);
}

static void draw_functional(canvas *c)
{
	draw_finder_at(c, 3, 3);
	draw_finder_at(c, -4, 3);
	draw_finder_at(c, 3, -4);
	if (c->version >= 2 && c->version <= 6) {
		draw_alignment_at(c, -7, -7);
	} else if (c->version >= 7) {
		const uint8_t *p = QR_ALIGNMENT[c->version - 7];
		for (size_t i = 0; i < 8 && p[i]; i++)
			for (size_t j = 0; j < 8 && p[j]; j++)
				draw_alignment_at(c, p[i], p[j]);
	}
	draw_format(c, 0);
	for (int x = 8; x <= c->width - 9; x++)
		put(c, x, 6, x % 2 == 0);
	for (int y = 8; y <= c->width - 9; y++)
		put(c, 6, y, y % 2 == 0);
	if (c->version >= 7) {
		uint32_t vi = QR_VERSION_INFOS[c->version - 7];
		draw_number(c, vi, 18, QR_VERSION_INFO_COORDS_BL, 18);
		draw_number(c, vi, 18, QR_VERSION_INFO_COORDS_TR, 18);
	}
}

/* DataModuleIter + draw_codewords */
typedef struct {
	int x, y, width;
} data_iter;

static bool iter_next(data_iter *it, int *ox, int *oy)
{
	int adj = it->x <= 6 ? it->x + 1 : it->x;
	if (adj <= 0)
		return false;
	*ox = it->x;
	*oy = it->y;
	int type = (it->width - adj) % 4;
	if (type == 2 && it->y > 0) {
		it->y--;
		it->x++;
	} else if (type == 0 && it->y < it->width - 1) {
		it->y++;
		it->x++;
	} else if ((type == 0 || type == 2) && it->x == 7) {
		it->x -= 2;
	} else {
		it->x--;
	}
	return true;
}

static bool draw_codewords(canvas *c, const unsigned char *w, size_t n, data_iter *it)
{
	for (size_t i = 0; i < n; i++)
		for (int j = 7; j >= 0; j--) {
			unsigned char color = (w[i] >> j) & 1 ? UNMASKED_DARK : UNMASKED_LIGHT;
			int x, y;
			for (;;) {
				if (!iter_next(it, &x, &y))
					return false;
				unsigned char *r = &c->m[idx(c, x, y)];
				if (*r == EMPTY) {
					*r = color;
					break;
				}
			}
		}
	return true;
}

static bool mask_fn(int p, int x, int y)
{
	switch (p) {
	case 0:
		return (x + y) % 2 == 0;
	case 1:
		return y % 2 == 0;
	case 2:
		return x % 3 == 0;
	case 3:
		return (x + y) % 3 == 0;
	case 4:
		return ((y / 2) + (x / 3)) % 2 == 0;
	case 5:
		return (x * y) % 2 + (x * y) % 3 == 0;
	case 6:
		return ((x * y) % 2 + (x * y) % 3) % 2 == 0;
	default:
		return ((x + y) % 2 + (x * y) % 3) % 2 == 0;
	}
}

static void apply_mask(canvas *c, int p)
{
	for (int x = 0; x < c->width; x++)
		for (int y = 0; y < c->width; y++) {
			unsigned char *m = &c->m[idx(c, x, y)];
			bool inv = mask_fn(p, x, y);
			if (*m == EMPTY)
				*m = inv ? MASKED_DARK : MASKED_LIGHT;
			else if (*m == UNMASKED_LIGHT)
				*m = inv ? MASKED_DARK : MASKED_LIGHT;
			else if (*m == UNMASKED_DARK)
				*m = inv ? MASKED_LIGHT : MASKED_DARK;
		}
	draw_format(c, QR_FORMAT_INFOS_QR[(((unsigned)c->ec ^ 1u) << 3) | (unsigned)p]);
}

static unsigned char at(const canvas *c, int x, int y)
{
	return c->m[idx(c, x, y)];
}

static uint16_t penalty_adjacent(const canvas *c, bool horizontal)
{
	uint16_t total = 0;
	for (int i = 0; i < c->width; i++) {
		int last = -1; /* Module::Empty en sentinelle */
		uint16_t run = 1;
		for (int j = 0; j <= c->width; j++) {
			int col = j == c->width ? -1 : horizontal ? at(c, j, i) : at(c, i, j);
			if (col == last) {
				run++;
			} else {
				last = col;
				if (run >= 5)
					total = (uint16_t)(total + (uint16_t)(run - 2));
				run = 1;
			}
		}
	}
	return total;
}

static uint16_t penalty_block(const canvas *c)
{
	uint16_t total = 0;
	for (int i = 0; i < c->width - 1; i++)
		for (int j = 0; j < c->width - 1; j++) {
			unsigned char t = at(c, i, j);
			if (t == at(c, i + 1, j) && t == at(c, i, j + 1) && t == at(c, i + 1, j + 1))
				total = (uint16_t)(total + 3);
		}
	return total;
}

static bool dark_at(const canvas *c, bool horizontal, int i, int k)
{
	return is_dark(horizontal ? at(c, k, i) : at(c, i, k));
}

static uint16_t penalty_finder(const canvas *c, bool horizontal)
{
	static const bool PAT[7] = {true, false, true, true, true, false, true};
	uint16_t total = 0;
	for (int i = 0; i < c->width; i++)
		for (int j = 0; j < c->width - 6; j++) {
			bool match = true;
			for (int k = 0; k < 7 && match; k++)
				match = dark_at(c, horizontal, i, j + k) == PAT[k];
			if (!match)
				continue;
			bool left = false, right = false;
			for (int k = j - 4; k < j; k++)
				left = left || (k >= 0 && k < c->width && dark_at(c, horizontal, i, k));
			for (int k = j + 7; k < j + 11; k++)
				right = right || (k >= 0 && k < c->width && dark_at(c, horizontal, i, k));
			if (!left || !right)
				total = (uint16_t)(total + 40);
		}
	return (uint16_t)(total - 360);
}

static uint16_t penalty_balance(const canvas *c)
{
	size_t n = (size_t)c->width * (size_t)c->width, dark = 0;
	for (size_t i = 0; i < n; i++)
		dark += is_dark(c->m[i]);
	size_t ratio = dark * 200 / n;
	return (uint16_t)(ratio >= 100 ? ratio - 100 : 100 - ratio);
}

static uint16_t penalty(const canvas *c)
{
	uint16_t s = penalty_adjacent(c, true);
	s = (uint16_t)(s + penalty_adjacent(c, false));
	s = (uint16_t)(s + penalty_block(c));
	s = (uint16_t)(s + penalty_finder(c, true));
	s = (uint16_t)(s + penalty_finder(c, false));
	return (uint16_t)(s + penalty_balance(c));
}

/* ------------------------------------------------------------------ assemblage */

int mh_qr_modules(const unsigned char *d, size_t n, int ec, unsigned char **out, int *width)
{
	*out = nullptr;
	*width = 0;
	if (ec < 0 || ec > 3 || n > 8000)
		return -1;
	int rc = -1;
	seg *raw = calloc(n + 2, sizeof *raw), *opt = calloc(n + 2, sizeof *opt);
	unsigned char *data = nullptr, *ecc = nullptr, *inter = nullptr, *best = nullptr;
	canvas base = {0}, trial = {0};
	if (!raw || !opt)
		goto out;
	size_t nraw = parse(d, n, raw), nopt = 0;
	int version = 0;
	static const int TRY[3] = {9, 26, 40};
	size_t total = 0;
	for (int t = 0; t < 3 && !version; t++) {
		nopt = optimize(raw, nraw, TRY[t], opt);
		total = 0;
		for (size_t k = 0; k < nopt; k++)
			total += seg_len(&opt[k], TRY[t]);
		if (total <= QR_DATA_LENGTHS[TRY[t] - 1][ec])
			version = find_min_version(total, ec);
	}
	if (!version)
		goto out; /* DataTooLong */
	size_t cap_bytes = QR_DATA_LENGTHS[version - 1][ec] / 8 + 4;
	data = calloc(cap_bytes, 1);
	if (!data)
		goto out;
	bits b = {data, 0, cap_bytes, 0, version};
	for (size_t k = 0; k < nopt; k++)
		if (push_segment(&b, d, &opt[k]) != 0)
			goto out;
	if (push_terminator(&b, ec) != 0)
		goto out;
	/* construct_codewords */
	const uint8_t *blk = QR_DATA_BYTES_PER_BLOCK[version - 1][ec];
	size_t s1 = blk[0], c1 = blk[1], s2 = blk[2], c2 = blk[3], eb = QR_EC_BYTES_PER_BLOCK[version - 1][ec];
	size_t nblocks = c1 + c2, data_total = s1 * c1 + s2 * c2;
	if (b.len != data_total)
		goto out;
	ecc = calloc(nblocks * eb + 1, 1);
	inter = calloc(data_total + nblocks * eb + 1, 1);
	if (!ecc || !inter)
		goto out;
	for (size_t k = 0; k < nblocks; k++) {
		size_t off = k < c1 ? k * s1 : c1 * s1 + (k - c1) * s2, len = k < c1 ? s1 : s2;
		reed_solomon(data + off, len, (unsigned)eb, ecc + k * eb);
	}
	size_t pos = 0, longest = c2 ? s2 : s1;
	for (size_t i = 0; i < longest; i++)
		for (size_t k = 0; k < nblocks; k++) {
			size_t len = k < c1 ? s1 : s2;
			if (i < len)
				inter[pos++] = data[(k < c1 ? k * s1 : c1 * s1 + (k - c1) * s2) + i];
		}
	size_t ndata = pos;
	for (size_t i = 0; i < eb; i++)
		for (size_t k = 0; k < nblocks; k++)
			inter[pos++] = ecc[k * eb + i];
	int w = version * 4 + 17;
	size_t cells = (size_t)w * (size_t)w;
	base = (canvas){w, version, ec, calloc(cells, 1)};
	trial = (canvas){w, version, ec, calloc(cells, 1)};
	best = calloc(cells, 1);
	if (!base.m || !trial.m || !best)
		goto out;
	draw_functional(&base);
	data_iter it = {w - 1, w - 1, w};
	if (draw_codewords(&base, inter, ndata, &it))
		(void)draw_codewords(&base, inter + ndata, pos - ndata, &it);
	uint16_t best_score = 0;
	for (int p = 0; p < 8; p++) {
		memcpy(trial.m, base.m, cells);
		apply_mask(&trial, p);
		uint16_t s = penalty(&trial);
		if (p == 0 || s < best_score) {
			best_score = s;
			memcpy(best, trial.m, cells);
		}
	}
	for (size_t i = 0; i < cells; i++)
		best[i] = is_dark(best[i]);
	*out = best;
	best = nullptr;
	*width = w;
	rc = 0;
out:
	free(raw);
	free(opt);
	free(data);
	free(ecc);
	free(inter);
	free(base.m);
	free(trial.m);
	free(best);
	return rc;
}

int mh_qr_svg(const char *text, size_t n, mh_buf *out)
{
	unsigned char *mod;
	int w;
	if (mh_qr_modules((const unsigned char *)text, n, 1 /* M */, &mod, &w) != 0)
		return -1;
	unsigned qz = 4, width = (unsigned)w + 2 * qz;
	unsigned unit = (200 + width - 1) / width;
	if (unit < 1)
		unit = 1;
	unsigned real = width * unit;
	mh_buf_putf(out,
		    "<?xml version=\"1.0\" standalone=\"yes\"?><svg xmlns=\"http://www.w3.org/2000/svg\""
		    " version=\"1.1\" width=\"%u\" height=\"%u\" viewBox=\"0 0 %u %u\" shape-rendering=\"crispEdges\">"
		    "<rect x=\"0\" y=\"0\" width=\"%u\" height=\"%u\" fill=\"#ffffff\"/><path fill=\"#000000\" d=\"",
		    real, real, real, real, real, real);
	size_t i = 0;
	for (unsigned y = 0; y < width; y++)
		for (unsigned x = 0; x < width; x++)
			if (qz <= x && x < (unsigned)w + qz && qz <= y && y < (unsigned)w + qz) {
				if (mod[i])
					mh_buf_putf(out, "M%u %uh%uv%uH%uV%u", x * unit, y * unit, unit, unit,
						    x * unit, y * unit);
				i++;
			}
	mh_buf_puts(out, "\"/></svg>");
	free(mod);
	return mh_buf_failed(out) ? -1 : 0;
}
