/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Client NTRIP allégé de la flotte (port de crates/hub/src/sim_flotte/client.rs) : requête,
 * lecture de l'en-tête de réponse, corps « chunked » et décodage des seuls en-têtes RTCM 3 (type,
 * station, époque MSM, ARP 1005/1006) avec contrôle du CRC-24Q. Les entrées-sorties sont dans
 * sim_flotte.c (boucle d'événements).
 */
#include <stdlib.h>
#include <string.h>

#include "b64.h"
#include "sim_flotte_int.h"
#include "text.h"

bool fl_sain(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f)
			return false;
	return true;
}

void fl_requete(const char *hote, size_t hn, const char *montage, size_t mn, const char *util, size_t un,
		const char *mdp, size_t pn, const char *agent, size_t an, const char *gga, size_t gn, bool ntrip1,
		mh_buf *out)
{
	/* gga.trim_end() (blancs Unicode) */
	size_t ts, tl;
	mh_trim_unicode(gga, gn, &ts, &tl);
	gn = ts + tl;
	mh_buf cred;
	mh_buf_init(&cred, 0);
	mh_buf_put(&cred, util, un);
	mh_buf_putc(&cred, ':');
	mh_buf_put(&cred, mdp, pn);
	size_t el = mh_b64_encoded_len(cred.len);
	char *b = mh_buf_failed(&cred) ? nullptr : malloc(el + 4);
	size_t bl = 0;
	if (b) {
		bl = mh_b64_encode(MH_B64_STD, (const unsigned char *)(cred.data ? cred.data : ""), cred.len, b);
		while (bl % 4)
			b[bl++] = '=';
	} else {
		out->failed = true;
	}
	if (cred.data)
		memset(cred.data, 0, cred.len);
	mh_buf_free(&cred);
	mh_buf_puts(out, "GET /");
	mh_buf_put(out, montage, mn);
	mh_buf_puts(out, " HTTP/1.1\r\nHost: ");
	mh_buf_put(out, hote, hn);
	mh_buf_puts(out, "\r\nUser-Agent: ");
	mh_buf_put(out, agent, an);
	mh_buf_puts(out, "\r\nAuthorization: Basic ");
	mh_buf_put(out, b ? b : "", bl);
	mh_buf_puts(out, "\r\n");
	free(b);
	bool g = fl_sain(gga, gn) && gn > 0;
	if (!ntrip1) {
		mh_buf_puts(out, "Ntrip-Version: Ntrip/2.0\r\nConnection: close\r\n");
		if (g) {
			mh_buf_puts(out, "Ntrip-GGA: ");
			mh_buf_put(out, gga, gn);
			mh_buf_puts(out, "\r\n");
		}
	}
	mh_buf_puts(out, "\r\n");
	if (g) {
		mh_buf_put(out, gga, gn);
		mh_buf_puts(out, "\r\n");
	}
}

/* Ligne suivante de str::lines() : [*s, *e) ; faux à la fin. */
static bool ligne(const char *t, size_t n, size_t *pos, size_t *s, size_t *e)
{
	if (*pos >= n)
		return false;
	size_t i = *pos;
	const char *nl = memchr(t + i, '\n', n - i);
	size_t j = nl ? (size_t)(nl - t) : n;
	*s = i;
	*e = j;
	if (nl && *e > *s && t[*e - 1] == '\r')
		(*e)--;
	*pos = nl ? j + 1 : n;
	return true;
}

static bool ieq(const char *a, size_t n, const char *b)
{
	if (strlen(b) != n)
		return false;
	for (size_t i = 0; i < n; i++) {
		char x = a[i] >= 'A' && a[i] <= 'Z' ? (char)(a[i] - 'A' + 'a') : a[i];
		char y = b[i] >= 'A' && b[i] <= 'Z' ? (char)(b[i] - 'A' + 'a') : b[i];
		if (x != y)
			return false;
	}
	return true;
}

static bool commence(const char *t, size_t n, const char *p)
{
	size_t l = strlen(p);
	return n >= l && !memcmp(t, p, l);
}

const char *fl_analyser_entete(const char *brut, size_t bn, bool *chunked)
{
	mh_buf lo;
	mh_buf_init(&lo, 0);
	mh_utf8_lossy(brut, bn, &lo);
	const char *t = lo.data ? lo.data : "";
	size_t n = lo.len;
	const char *res = nullptr;
	size_t pos = 0, s = 0, e = 0;
	if (!ligne(t, n, &pos, &s, &e)) {
		s = e = 0;
	}
	const char *p = t + s;
	size_t pl = e - s;
	*chunked = false;
	if (commence(p, pl, "ICY 200")) {
		res = nullptr;
		goto fin;
	}
	if (commence(p, pl, "SOURCETABLE")) {
		res = "montage_404";
		goto fin;
	}
	if (commence(p, pl, "ERROR - Bad Password")) {
		res = "auth_401";
		goto fin;
	}
	if (!commence(p, pl, "HTTP/1.")) {
		res = "entete_invalide";
		goto fin;
	}
	{
		const char *r = p + 7;
		size_t rl = pl - 7;
		unsigned statut = 0;
		/* reste.get(2..5) : limites de caractère, puis u16::from_str */
		bool limite = rl >= 5 && ((unsigned char)r[2] & 0xC0) != 0x80 &&
			      (rl == 5 || ((unsigned char)r[5] & 0xC0) != 0x80);
		if (limite) {
			const char *d = r + 2;
			size_t i = 0, dn = 3;
			if (d[0] == '+')
				i = 1;
			bool ok = i < dn;
			unsigned v = 0;
			for (; ok && i < dn; i++) {
				if (d[i] < '0' || d[i] > '9')
					ok = false;
				else
					v = v * 10 + (unsigned)(d[i] - '0');
			}
			statut = ok ? v : 0;
		}
		while (ligne(t, n, &pos, &s, &e)) {
			const char *l = t + s;
			size_t ll = e - s;
			const char *c = memchr(l, ':', ll);
			if (!c)
				continue;
			size_t kl0 = (size_t)(c - l), ks, kl, vs, vl;
			mh_trim_unicode(l, kl0, &ks, &kl);
			const char *v = c + 1;
			size_t vn = ll - kl0 - 1;
			mh_trim_unicode(v, vn, &vs, &vl);
			bool te = ieq(l + ks, kl, "transfer-encoding");
			bool ct = ieq(l + ks, kl, "content-type");
			if (te && ieq(v + vs, vl, "chunked"))
				*chunked = true;
			if (ct && vn >= 11) {
				for (size_t i = 0; i + 11 <= vn; i++)
					if (!memcmp(v + i, "sourcetable", 11)) {
						res = "montage_404";
						goto fin;
					}
			}
		}
		switch (statut) {
		case 200:
			res = nullptr;
			break;
		case 401:
		case 403:
			res = "auth_401";
			break;
		case 404:
			res = "montage_404";
			break;
		case 409:
			res = "conflit_409";
			break;
		case 503:
			res = "indisponible_503";
			break;
		default:
			res = "statut_http_autre";
			break;
		}
	}
fin:
	if (res)
		*chunked = false;
	mh_buf_free(&lo);
	return res;
}

void fl_decodeur_init(fl_decodeur *d, bool chunked)
{
	memset(d, 0, sizeof *d);
	d->etat = chunked ? CH_TAILLE : CH_AUCUN;
}

bool fl_decodeur_termine(const fl_decodeur *d)
{
	return d->etat == CH_FINI;
}

static uint32_t crc24q_octet(uint32_t crc, uint8_t b)
{
	crc ^= (uint32_t)b << 16;
	for (int i = 0; i < 8; i++) {
		crc <<= 1;
		if (crc & 0x1000000u)
			crc ^= 0x1864CFBu;
	}
	return crc & 0xFFFFFFu;
}

typedef struct {
	const uint8_t *d;
	size_t nbits, pos;
} bits;

static bool bu(bits *r, unsigned n, uint64_t *v)
{
	if (n > 64 || r->nbits - r->pos < n)
		return false;
	uint64_t x = 0;
	for (unsigned k = 0; k < n; k++) {
		uint8_t byte = r->d[r->pos / 8];
		x = x << 1 | (uint64_t)((byte >> (7 - r->pos % 8)) & 1);
		r->pos++;
	}
	*v = x;
	return true;
}

static bool bi(bits *r, unsigned n, int64_t *v)
{
	uint64_t u;
	if (!bu(r, n, &u))
		return false;
	uint64_t sign = 1ull << (n - 1);
	*v = (u & sign) ? (int64_t)u - (int64_t)(1ull << n) : (int64_t)u;
	return true;
}

static bool bskip(bits *r, unsigned n)
{
	if (r->nbits - r->pos < n)
		return false;
	r->pos += n;
	return true;
}

static bool decalage_msm(uint16_t t, int64_t *dec)
{
	if ((t >= 1071 && t <= 1077) || (t >= 1091 && t <= 1097) || (t >= 1101 && t <= 1107) ||
	    (t >= 1111 && t <= 1117)) {
		*dec = 0;
		return true;
	}
	if (t >= 1121 && t <= 1127) {
		*dec = 14000;
		return true;
	}
	return false;
}

#define SEMAINE_MS (7LL * 86400000LL)

static int64_t rem_euclid(int64_t a, int64_t b)
{
	int64_t r = a % b;
	return r < 0 ? r + b : r;
}

static bool lire_tete(const uint8_t *tete, size_t longueur, fl_trame *v)
{
	size_t utile = longueur < 24 ? longueur : 24;
	bits r = {tete, utile * 8, 0};
	uint64_t x;
	if (!bu(&r, 12, &x))
		return false;
	memset(v, 0, sizeof *v);
	v->type_msg = (uint16_t)x;
	v->station = bu(&r, 12, &x) ? (uint16_t)x : 0;
	int64_t dec;
	if (decalage_msm(v->type_msg, &dec)) {
		if (bu(&r, 30, &x)) {
			v->has_epoque = true;
			v->epoque_gps_ms = (uint32_t)rem_euclid((int64_t)x + dec, SEMAINE_MS);
		}
	} else if (v->type_msg == 1005 || v->type_msg == 1006) {
		bits q = {tete, utile * 8, 0};
		int64_t a, b, c;
		if (!bskip(&q, 34) || !bi(&q, 38, &a) || !bskip(&q, 2) || !bi(&q, 38, &b) || !bskip(&q, 2) ||
		    !bi(&q, 38, &c))
			return false;
		v->has_arp = true;
		v->arp[0] = (double)a * 1e-4;
		v->arp[1] = (double)b * 1e-4;
		v->arp[2] = (double)c * 1e-4;
	}
	return true;
}

static void rtcm_pousser(fl_decodeur *d, const uint8_t *data, size_t n, fl_vu_cb cb, void *arg)
{
	for (size_t i = 0; i < n; i++) {
		uint8_t b = data[i];
		switch (d->retat) {
		case 0:
			if (b == 0xD3) {
				d->crc = crc24q_octet(0, b);
				d->retat = 1;
			}
			break;
		case 1:
			if (b & 0xFC) {
				if (b == 0xD3)
					d->crc = crc24q_octet(0, b);
				else
					d->retat = 0;
			} else {
				d->longueur = (size_t)(b & 3) << 8;
				d->crc = crc24q_octet(d->crc, b);
				d->retat = 2;
			}
			break;
		case 2:
			d->longueur |= b;
			d->crc = crc24q_octet(d->crc, b);
			d->recu = 0;
			memset(d->tete, 0, sizeof d->tete);
			d->retat = d->longueur == 0 ? 4 : 3;
			d->n_crc = 0;
			d->crc_recu = 0;
			break;
		case 3:
			if (d->recu < sizeof d->tete)
				d->tete[d->recu] = b;
			d->recu++;
			d->crc = crc24q_octet(d->crc, b);
			if (d->recu >= d->longueur)
				d->retat = 4;
			break;
		default:
			d->crc_recu = d->crc_recu << 8 | b;
			d->n_crc++;
			if (d->n_crc == 3) {
				d->retat = 0;
				if (d->crc_recu == d->crc) {
					fl_trame t;
					if (lire_tete(d->tete, d->longueur, &t))
						cb(arg, &t);
				} else {
					cb(arg, nullptr);
				}
			}
			break;
		}
	}
}

static int hexval(uint8_t b)
{
	if (b >= '0' && b <= '9')
		return b - '0';
	if (b >= 'a' && b <= 'f')
		return b - 'a' + 10;
	if (b >= 'A' && b <= 'F')
		return b - 'A' + 10;
	return -1;
}

static uint64_t sat_add(uint64_t a, uint64_t b)
{
	return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static uint64_t sat_mul16(uint64_t a)
{
	return a > UINT64_MAX / 16 ? UINT64_MAX : a * 16;
}

void fl_decodeur_pousser(fl_decodeur *d, const uint8_t *data, size_t n, fl_vu_cb cb, void *arg)
{
	if (d->etat == CH_AUCUN) {
		rtcm_pousser(d, data, n, cb, arg);
		return;
	}
	size_t i = 0;
	while (i < n) {
		if (d->etat == CH_FINI)
			break;
		if (d->etat == CH_DONNEES) {
			if (d->val > 0) {
				size_t m = d->val < n - i ? (size_t)d->val : n - i;
				rtcm_pousser(d, data + i, m, cb, arg);
				i += m;
				d->val -= m;
			} else {
				d->etat = CH_TAILLE;
				d->val = 0;
				d->chiffres = 0;
			}
			continue;
		}
		uint8_t b = data[i++];
		if (d->etat == CH_TAILLE) {
			int h = hexval(b);
			if (h >= 0) {
				d->val = sat_add(sat_mul16(d->val), (uint64_t)h);
				if (d->chiffres < 255)
					d->chiffres++;
			} else if (b == ';') {
				d->etat = CH_EXTENSION;
			} else if (b == '\n' && d->chiffres > 0) {
				d->etat = d->val == 0 ? CH_FINI : CH_DONNEES;
			}
		} else if (d->etat == CH_EXTENSION) {
			if (b == '\n')
				d->etat = d->val == 0 ? CH_FINI : CH_DONNEES;
		}
	}
}

int64_t fl_age_ms(uint32_t epoque_gps_ms, int64_t maintenant_gps_ms)
{
	int64_t d = rem_euclid(maintenant_gps_ms - (int64_t)epoque_gps_ms, SEMAINE_MS);
	if (d > SEMAINE_MS / 2)
		d -= SEMAINE_MS;
	return d;
}
