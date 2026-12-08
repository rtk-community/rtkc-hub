// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Fonctions pures du générateur de charge NTRIP : voir tests/charge_outils.h.

#define _POSIX_C_SOURCE 200809L

#include "charge_outils.h"

#include <arpa/inet.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

[[nodiscard]] uint32_t charge_crc24q(const uint8_t *p, size_t n)
{
	uint32_t crc = 0;
	for (size_t i = 0; i < n; i++) {
		crc ^= (uint32_t)p[i] << 16;
		for (int b = 0; b < 8; b++) {
			crc <<= 1;
			if ((crc & 0x1000000U) != 0) {
				crc ^= 0x1864CFBU;
			}
		}
	}
	return crc & 0xFFFFFFU;
}

static void ecrire32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

[[nodiscard]] static uint32_t lire32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

[[nodiscard]] size_t charge_trame(uint8_t *t, uint16_t type, size_t charge, const struct charge_marque *m)
{
	if (charge < CHARGE_MARQUE_OCTETS || charge > 1023 || type > 4095) {
		return 0;
	}
	t[0] = 0xD3;
	t[1] = (uint8_t)(charge >> 8);
	t[2] = (uint8_t)charge;
	uint8_t *c = t + 3;
	c[0] = (uint8_t)(type >> 4);
	c[1] = (uint8_t)((type & 0xF) << 4);
	c[2] = 'C';
	c[3] = 'H';
	ecrire32(c + 4, m->source);
	ecrire32(c + 8, m->numero);
	ecrire32(c + 12, (uint32_t)(m->heure_ns >> 32));
	ecrire32(c + 16, (uint32_t)m->heure_ns);
	for (size_t i = CHARGE_MARQUE_OCTETS; i < charge; i++) {
		c[i] = (uint8_t)(m->numero * 31U + (uint32_t)i * 7U + m->source);
	}
	uint32_t crc = charge_crc24q(t, 3 + charge);
	t[3 + charge] = (uint8_t)(crc >> 16);
	t[4 + charge] = (uint8_t)(crc >> 8);
	t[5 + charge] = (uint8_t)crc;
	return charge + 6;
}

[[nodiscard]] enum charge_decoupe charge_decouper(const uint8_t *p, size_t n, size_t *lu, bool *crc_juste)
{
	*lu = 0;
	*crc_juste = false;
	if (n == 0) {
		return CHARGE_BESOIN;
	}
	if (p[0] != 0xD3) {
		const uint8_t *d = memchr(p, 0xD3, n);
		*lu = d == nullptr ? n : (size_t)(d - p);
		return CHARGE_HORS;
	}
	if (n < 3) {
		return CHARGE_BESOIN;
	}
	size_t longueur = (size_t)(p[1] & 3) << 8 | p[2];
	if (n < longueur + 6) {
		return CHARGE_BESOIN;
	}
	uint32_t crc = (uint32_t)p[3 + longueur] << 16 | (uint32_t)p[4 + longueur] << 8 | p[5 + longueur];
	*crc_juste = charge_crc24q(p, 3 + longueur) == crc;
	*lu = longueur + 6;
	if (!*crc_juste) {
		const uint8_t *d = memchr(p + 1, 0xD3, longueur + 5);
		if (d != nullptr) {
			*lu = (size_t)(d - p);
		}
	}
	return CHARGE_TRAME;
}

[[nodiscard]] bool charge_lire_marque(const uint8_t *t, size_t n, uint16_t *type, struct charge_marque *m)
{
	if (n < 6 + CHARGE_MARQUE_OCTETS || t[0] != 0xD3) {
		return false;
	}
	const uint8_t *c = t + 3;
	*type = (uint16_t)((unsigned)c[0] << 4 | (unsigned)c[1] >> 4);
	if (c[2] != 'C' || c[3] != 'H') {
		return false;
	}
	m->source = lire32(c + 4);
	m->numero = lire32(c + 8);
	m->heure_ns = (uint64_t)lire32(c + 12) << 32 | lire32(c + 16);
	return true;
}

void charge_suivre(struct charge_suivi *s, const struct charge_marque *m, bool attendue, struct charge_bilan *b)
{
	if (!s->a_source || m->source != s->source) {
		if (s->a_source) {
			b->bascules++;
		}
		if (!attendue) {
			b->autre_base++;
		}
		s->a_source = true;
		s->source = m->source;
		s->dernier = m->numero;
		s->vus = 1;
		return;
	}
	if (m->numero > s->dernier) {
		uint32_t saut = m->numero - s->dernier;
		b->trous += saut - 1;
		s->vus = saut >= 64 ? 1 : s->vus << saut | 1;
		s->dernier = m->numero;
		return;
	}
	uint32_t retard = s->dernier - m->numero;
	if (retard >= 64) {
		b->retards++;
		return;
	}
	uint64_t bit = (uint64_t)1 << retard;
	if ((s->vus & bit) != 0) {
		b->doubles++;
		return;
	}
	s->vus |= bit;
	b->retards++;
	if (b->trous > 0) {
		b->trous--;
	}
}

// Comparaison sans casse d'ASCII, sur l octets.
[[nodiscard]] static bool egal_sans_casse(const uint8_t *p, const char *t, size_t l)
{
	for (size_t i = 0; i < l; i++) {
		unsigned a = p[i];
		unsigned c = (unsigned char)t[i];
		if (a >= 'A' && a <= 'Z') {
			a += 'a' - 'A';
		}
		if (c >= 'A' && c <= 'Z') {
			c += 'a' - 'A';
		}
		if (a != c) {
			return false;
		}
	}
	return true;
}

// Position de « motif » dans p[0..n) ou n.
[[nodiscard]] static size_t position(const uint8_t *p, size_t n, const char *motif)
{
	size_t l = strlen(motif);
	for (size_t i = 0; i + l <= n; i++) {
		if (memcmp(p + i, motif, l) == 0) {
			return i;
		}
	}
	return n;
}

[[nodiscard]] enum charge_reponse charge_fin_entete(const uint8_t *p, size_t n, size_t *fin, bool *chunked,
						     bool *ligne_vide_possible)
{
	*fin = 0;
	*chunked = false;
	*ligne_vide_possible = false;
	size_t ligne = position(p, n, "\r\n");
	if (ligne == n) {
		return CHARGE_REPONSE_BESOIN;
	}
	static const char icy[] = "ICY 200 OK";
	if (ligne == sizeof icy - 1 && memcmp(p, icy, ligne) == 0) {
		size_t apres = ligne + 2;
		if (n == apres) {
			*fin = apres;
			*ligne_vide_possible = true;
			return CHARGE_REPONSE_OK;
		}
		if (p[apres] != '\r') {
			*fin = apres;
			return CHARGE_REPONSE_OK;
		}
		if (n == apres + 1) {
			return CHARGE_REPONSE_BESOIN;
		}
		*fin = p[apres + 1] == '\n' ? apres + 2 : apres;
		return CHARGE_REPONSE_OK;
	}
	if (ligne < 12 || (memcmp(p, "HTTP/1.1 200", 12) != 0 && memcmp(p, "HTTP/1.0 200", 12) != 0)) {
		return CHARGE_REPONSE_REFUS;
	}
	size_t f = position(p, n, "\r\n\r\n");
	if (f == n) {
		return CHARGE_REPONSE_BESOIN;
	}
	static const char te[] = "transfer-encoding:";
	for (size_t i = ligne + 2; i < f + 2;) {
		size_t l = position(p + i, f + 2 - i, "\r\n");
		if (l >= sizeof te - 1 && egal_sans_casse(p + i, te, sizeof te - 1)) {
			size_t v = i + sizeof te - 1;
			while (v < i + l && (p[v] == ' ' || p[v] == '\t')) {
				v++;
			}
			if (i + l - v >= 7 && egal_sans_casse(p + v, "chunked", 7)) {
				*chunked = true;
			}
		}
		i += l + 2;
	}
	*fin = f + 4;
	return CHARGE_REPONSE_OK;
}

enum { CH_TAILLE, CH_EXTENSION, CH_TAILLE_LF, CH_DONNEES, CH_DONNEES_CR, CH_DONNEES_LF, CH_FIN };

[[nodiscard]] int charge_dechunk(struct charge_chunk *c, const uint8_t *in, size_t n, uint8_t *out, size_t *nout)
{
	*nout = 0;
	size_t i = 0;
	while (i < n) {
		uint8_t o = in[i];
		switch (c->etat) {
		case CH_TAILLE: {
			unsigned v;
			if (o >= '0' && o <= '9') {
				v = o - '0';
			} else if (o >= 'a' && o <= 'f') {
				v = o - 'a' + 10U;
			} else if (o >= 'A' && o <= 'F') {
				v = o - 'A' + 10U;
			} else if (o == '\r' && c->chiffre) {
				c->etat = CH_TAILLE_LF;
				i++;
				continue;
			} else if (o == ';' && c->chiffre) {
				c->etat = CH_EXTENSION;
				i++;
				continue;
			} else {
				return -1;
			}
			uint64_t taille = (uint64_t)c->reste << 4 | v;
			if (taille > CHARGE_CHUNK_MAX) {
				return -1;
			}
			c->reste = (uint32_t)taille;
			c->chiffre = true;
			i++;
			continue;
		}
		case CH_EXTENSION:
			if (o == '\r') {
				c->etat = CH_TAILLE_LF;
			}
			i++;
			continue;
		case CH_TAILLE_LF:
			if (o != '\n') {
				return -1;
			}
			i++;
			c->chiffre = false;
			if (c->reste == 0) {
				c->etat = CH_FIN;
				return 1;
			}
			c->etat = CH_DONNEES;
			continue;
		case CH_DONNEES: {
			size_t k = n - i < c->reste ? n - i : c->reste;
			memcpy(out + *nout, in + i, k);
			*nout += k;
			i += k;
			c->reste -= (uint32_t)k;
			if (c->reste == 0) {
				c->etat = CH_DONNEES_CR;
			}
			continue;
		}
		case CH_DONNEES_CR:
			if (o != '\r') {
				return -1;
			}
			c->etat = CH_DONNEES_LF;
			i++;
			continue;
		case CH_DONNEES_LF:
			if (o != '\n') {
				return -1;
			}
			c->etat = CH_TAILLE;
			i++;
			continue;
		default:
			return 1;
		}
	}
	return c->etat == CH_FIN ? 1 : 0;
}

[[nodiscard]] bool charge_chemin_vbs(const uint8_t *p, size_t n, double *lat, double *lon)
{
	char t[128];
	if (n < 6 || memcmp(p, "GET /", 5) != 0) {
		return false;
	}
	size_t l = n - 5 < sizeof t - 1 ? n - 5 : sizeof t - 1;
	memcpy(t, p + 5, l);
	t[l] = '\0';
	char *fin = nullptr;
	*lat = strtod(t, &fin);
	if (fin == t || *fin != '/') {
		return false;
	}
	char *debut = fin + 1;
	*lon = strtod(debut, &fin);
	return fin != debut && *fin == '/' && fabs(*lat) <= 90 && fabs(*lon) <= 180;
}

[[nodiscard]] uint64_t charge_pertes_fin(const struct charge_suivi *s, uint32_t dernier_envoye)
{
	return s->a_source && dernier_envoye > s->dernier ? dernier_envoye - s->dernier : 0;
}

[[nodiscard]] size_t charge_histo_case(uint64_t us)
{
	if (us < 128) {
		return (size_t)us;
	}
	unsigned e = 0;   // us >> e dans [64, 128)
	while ((us >> e) >= 128) {
		e++;
	}
	size_t k = (size_t)64 * e + (size_t)(us >> e);
	return k < CHARGE_HISTO_CASES ? k : CHARGE_HISTO_CASES - 1;
}

// Plus grande valeur rangée dans la case k.
[[nodiscard]] static uint64_t borne_haute(size_t k)
{
	if (k < 128) {
		return k;
	}
	size_t e = k / 64 - 1;
	uint64_t m = k - 64 * e;
	return ((m + 1) << e) - 1;
}

void charge_histo_ajouter(struct charge_histo *h, uint64_t us)
{
	h->cases[charge_histo_case(us)]++;
	h->n++;
	h->somme += us;
	if (us > h->max) {
		h->max = us;
	}
}

void charge_histo_fusionner(struct charge_histo *dest, const struct charge_histo *h)
{
	for (size_t k = 0; k < CHARGE_HISTO_CASES; k++) {
		dest->cases[k] += h->cases[k];
	}
	dest->n += h->n;
	dest->somme += h->somme;
	if (h->max > dest->max) {
		dest->max = h->max;
	}
}

[[nodiscard]] uint64_t charge_histo_quantile(const struct charge_histo *h, double q)
{
	if (h->n == 0) {
		return 0;
	}
	if (!(q > 0)) {
		q = 0;
	}
	if (q > 1) {
		q = 1;
	}
	uint64_t rang = (uint64_t)ceil(q * (double)h->n);
	if (rang == 0) {
		rang = 1;
	}
	uint64_t cumul = 0;
	for (size_t k = 0; k < CHARGE_HISTO_CASES; k++) {
		cumul += h->cases[k];
		if (cumul >= rang) {
			uint64_t v = borne_haute(k);
			return v < h->max ? v : h->max;
		}
	}
	return h->max;
}

void charge_position_base(uint32_t i, uint32_t n, double *lat, double *lon)
{
	if (n == 0) {
		n = 1;
	}
	uint32_t colonnes = (uint32_t)ceil(sqrt((double)n));
	uint32_t lignes = (n + colonnes - 1) / colonnes;
	uint32_t ligne = i / colonnes;
	uint32_t colonne = i % colonnes;
	*lat = 36.0 + ((double)ligne + 0.5) * 24.0 / (double)lignes;
	*lon = -10.0 + ((double)colonne + 0.5) * 40.0 / (double)colonnes;
}

// Angle en « dd(d)mm.mmmmmmm » (7 décimales de minute, arrondi exact sans minute 60).
[[nodiscard]] static int angle_nmea(char *t, size_t cap, double a, int chiffres)
{
	long long u = llround(fabs(a) * 60.0 * 1e7);
	long long degres = u / 600000000LL;
	long long reste = u % 600000000LL;
	return snprintf(t, cap, "%0*lld%02lld.%07lld", chiffres, degres, reste / 10000000LL, reste % 10000000LL);
}

[[nodiscard]] size_t charge_gga(char *t, size_t cap, double lat, double lon, double alt)
{
	char la[24];
	char lo[24];
	char corps[128];
	if (!(fabs(lat) <= 90) || !(fabs(lon) <= 180) || !(fabs(alt) < 100000)) {
		return 0;
	}
	int a = angle_nmea(la, sizeof la, lat, 2);
	int b = angle_nmea(lo, sizeof lo, lon, 3);
	if (a < 0 || (size_t)a >= sizeof la || b < 0 || (size_t)b >= sizeof lo) {
		return 0;
	}
	int c = snprintf(corps, sizeof corps, "GPGGA,120000.00,%s,%c,%s,%c,4,12,0.9,%.1f,M,47.0,M,,", la,
			 lat >= 0 ? 'N' : 'S', lo, lon >= 0 ? 'E' : 'W', alt);
	if (c < 0 || (size_t)c >= sizeof corps) {
		return 0;
	}
	unsigned s = 0;
	for (const char *p = corps; *p != '\0'; p++) {
		s ^= (unsigned char)*p;
	}
	int d = snprintf(t, cap, "$%s*%02X", corps, s);
	if (d < 0 || (size_t)d >= cap) {
		return 0;
	}
	return (size_t)d;
}

[[nodiscard]] bool charge_adresse_boucle(const char *ip)
{
	unsigned char a[16];
	if (inet_pton(AF_INET, ip, a) == 1) {
		return a[0] == 127;
	}
	if (inet_pton(AF_INET6, ip, a) != 1) {
		return false;
	}
	static const unsigned char un[16] = {[15] = 1};
	static const unsigned char v4[12] = {[10] = 0xFF, [11] = 0xFF};
	return memcmp(a, un, 16) == 0 || (memcmp(a, v4, 12) == 0 && a[12] == 127);
}

[[nodiscard]] bool charge_stat_cpu(const char *stat, uint64_t *tops)
{
	const char *p = strrchr(stat, ')');
	if (p == nullptr) {
		return false;
	}
	p++;
	uint64_t valeurs[2] = {0, 0};
	// Après « ) » : état (3), puis les champs 4 à 13 ; utime et stime sont les champs 14 et 15.
	for (int champ = 3; champ <= 15; champ++) {
		while (*p == ' ') {
			p++;
		}
		if (*p == '\0' || *p == '\n') {
			return false;
		}
		if (champ >= 14) {
			char *fin = nullptr;
			unsigned long long v = strtoull(p, &fin, 10);
			if (fin == p) {
				return false;
			}
			valeurs[champ - 14] = (uint64_t)v;
			p = fin;
		} else {
			while (*p != ' ' && *p != '\0') {
				p++;
			}
		}
	}
	*tops = valeurs[0] + valeurs[1];
	return true;
}

[[nodiscard]] bool charge_status_kio(const char *status, const char *champ, uint64_t *kio)
{
	size_t l = strlen(champ);
	for (const char *p = status; p != nullptr && *p != '\0';) {
		if (strncmp(p, champ, l) == 0 && p[l] == ':') {
			char *fin = nullptr;
			unsigned long long v = strtoull(p + l + 1, &fin, 10);
			if (fin == p + l + 1) {
				return false;
			}
			*kio = (uint64_t)v;
			return true;
		}
		p = strchr(p, '\n');
		if (p != nullptr) {
			p++;
		}
	}
	return false;
}
