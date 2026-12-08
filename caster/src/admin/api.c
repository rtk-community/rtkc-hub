// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// API d'administration JSON du caster actuel : fonctions pures (docs/contrats/admin-api.md § 1
// à § 3). Voir src/admin/api.h.

#define _POSIX_C_SOURCE 200809L

#include "admin/api.h"

#include <errno.h>
#include <math.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

[[nodiscard]] bool api_parametre(const char *texte, size_t n, const char *nom, const char **valeur, size_t *lv)
{
	size_t ln = strlen(nom);
	size_t k = 0;
	while (k < n) {
		const char *debut = texte + k;
		const char *et = memchr(debut, '&', n - k);
		size_t l = et != nullptr ? (size_t)(et - debut) : n - k;
		if (l > ln && memcmp(debut, nom, ln) == 0 && debut[ln] == '=') {
			*valeur = debut + ln + 1;
			*lv = l - ln - 1;
			return true;
		}
		k += l + 1;
	}
	return false;
}

[[nodiscard]] bool api_identifiant(const char *v, size_t n, uint64_t *id)
{
	if (n == 0 || n > 20) {
		return false;
	}
	uint64_t r = 0;
	for (size_t k = 0; k < n; k++) {
		if (v[k] < '0' || v[k] > '9') {
			return false;
		}
		if (ckd_mul(&r, r, (uint64_t)10) || ckd_add(&r, r, (uint64_t)(v[k] - '0'))) {
			return false;
		}
	}
	*id = r;
	return true;
}

// Entier décimal (signe permis) ou 0.
[[nodiscard]] static int64_t champ_entier(const char *t, size_t n)
{
	char b[24];
	if (n == 0 || n >= sizeof b) {
		return 0;
	}
	memcpy(b, t, n);
	b[n] = '\0';
	char *fin;
	long long v = strtoll(b, &fin, 10);
	return *fin == '\0' ? (int64_t)v : 0;
}

[[nodiscard]] static float champ_reel(const char *t, size_t n, bool *lu)
{
	char b[32];
	*lu = false;
	if (n == 0 || n >= sizeof b) {
		return 0.0f;
	}
	memcpy(b, t, n);
	b[n] = '\0';
	char *fin;
	float v = strtof(b, &fin);
	if (*fin != '\0' || !isfinite(v)) {
		return 0.0f;
	}
	*lu = true;
	return v;
}

void api_gga_champs(const char *ligne, size_t n, struct api_gga *g)
{
	*g = (struct api_gga){0};
	// Corps : après « $ », jusqu'à « * » (somme de contrôle) ou la fin.
	size_t debut = n > 0 && ligne[0] == '$' ? 1 : 0;
	const char *etoile = memchr(ligne, '*', n);
	size_t fin = etoile != nullptr ? (size_t)(etoile - ligne) : n;
	size_t champ = 0;
	size_t k = debut;
	while (k <= fin) {
		const char *v = memchr(ligne + k, ',', fin - k);
		size_t l = v != nullptr ? (size_t)(v - (ligne + k)) : fin - k;
		const char *t = ligne + k;
		bool lu;
		switch (champ) {
		case 1: {
			size_t c = l < API_UTC_MAX - 1 ? l : API_UTC_MAX - 1;
			memcpy(g->utc, t, c);
			g->utc[c] = '\0';
			break;
		}
		case 6:
			g->qualite = champ_entier(t, l);
			break;
		case 7:
			g->satellites = champ_entier(t, l);
			break;
		case 8:
			g->hdop = champ_reel(t, l, &lu);
			break;
		case 9:
			g->altitude = champ_reel(t, l, &lu);
			break;
		case 13:
			g->age = champ_reel(t, l, &g->age_lu);
			break;
		default:
			break;
		}
		champ++;
		if (v == nullptr) {
			break;
		}
		k += l + 1;
	}
}

// `nb` bits (≤ 38) à partir du bit `debut` (0 : bit de poids fort du premier octet), signés.
[[nodiscard]] static int64_t bits_signes(const unsigned char *o, size_t debut, unsigned int nb)
{
	uint64_t v = 0;
	for (unsigned int k = 0; k < nb; k++) {
		size_t b = debut + k;
		v = (v << 1) | (uint64_t)((o[b / 8] >> (7 - b % 8)) & 1);
	}
	if (v & ((uint64_t)1 << (nb - 1))) {
		v |= ~(((uint64_t)1 << nb) - 1);
	}
	return (int64_t)v;
}

#define PI 3.14159265358979323846

void api_ecef_geo(double x, double y, double z, double *lat, double *lon, double *alt)
{
	const double a = 6378137.0;
	const double f = 1.0 / 298.257223563;
	const double e2 = f * (2.0 - f);
	double p = hypot(x, y);
	if (p < 1e-6) {
		// Sur l'axe des pôles (ou à l'origine) : l'itération diviserait par zéro.
		*lat = z > 0.0 ? 90.0 : z < 0.0 ? -90.0 : 0.0;
		*lon = atan2(y, x) * (180.0 / PI);
		*alt = fabs(z) - a * (1.0 - f);
		return;
	}
	double phi = atan2(z, p * (1.0 - e2));
	double h = 0.0;
	for (int k = 0; k < 10; k++) {
		double s = sin(phi);
		double nn = a / sqrt(1.0 - e2 * s * s);
		h = p / cos(phi) - nn;
		phi = atan2(z, p * (1.0 - e2 * nn / (nn + h)));
	}
	double s = sin(phi);
	double nn = a / sqrt(1.0 - e2 * s * s);
	double c = cos(phi);
	// Près des pôles, p / cos(φ) perd sa précision : la hauteur se tire alors de z.
	h = fabs(c) > 1e-9 ? p / c - nn : fabs(z) - nn * (1.0 - e2);
	*lat = phi * (180.0 / PI);
	*lon = atan2(y, x) * (180.0 / PI);
	*alt = h;
}

[[nodiscard]] bool api_position_trame(const unsigned char *trame, size_t n, struct api_position *p)
{
	// En-tête de 3 octets, puis le message : type (12 bits), station (12), ITRF (6), 4 bits,
	// X (38), 2 bits, Y (38), 2 bits, Z (38) : 152 bits, soit 19 octets ; CRC de 3 octets.
	if (n < 3 + 19 + 3) {
		return false;
	}
	const unsigned char *m = trame + 3;
	unsigned int type = ((unsigned int)m[0] << 4) | (m[1] >> 4);
	if (type != 1005 && type != 1006) {
		return false;
	}
	p->x = bits_signes(m, 34, 38);
	p->y = bits_signes(m, 74, 38);
	p->z = bits_signes(m, 114, 38);
	api_ecef_geo((double)p->x / 10000.0, (double)p->y / 10000.0, (double)p->z / 10000.0, &p->lat, &p->lon, &p->alt);
	return true;
}

// ---- Écriture

struct tampon {
	char *p;
	size_t n;
	size_t cap;
	bool erreur;
	bool trop_grand; // au-delà de API_CORPS_MAX (sinon : mémoire)
};

static void ajouter(struct tampon *t, const char *o, size_t n)
{
	if (t->erreur) {
		return;
	}
	size_t besoin;
	if (ckd_add(&besoin, t->n, n) || ckd_add(&besoin, besoin, (size_t)1) || besoin > API_CORPS_MAX) {
		t->erreur = true;
		t->trop_grand = true;
		return;
	}
	if (t->p == nullptr || besoin > t->cap) {
		size_t cap = t->cap > 0 ? t->cap : 1024;
		while (cap < besoin) {
			if (ckd_mul(&cap, cap, (size_t)2)) {
				t->erreur = true;
				return;
			}
		}
		char *p = realloc(t->p, cap);
		if (p == nullptr) {
			t->erreur = true;
			return;
		}
		t->p = p;
		t->cap = cap;
	}
	memcpy(t->p + t->n, o, n);
	t->n += n;
	t->p[t->n] = '\0';
}

static void texte(struct tampon *t, const char *s)
{
	ajouter(t, s, strlen(s));
}

// Longueur d'une suite UTF-8 valide qui commence en `o` (au plus `reste` octets), 0 sinon.
[[nodiscard]] static size_t utf8(const unsigned char *o, size_t reste)
{
	size_t l;
	unsigned int min;
	unsigned int v;
	if (o[0] >= 0xc2 && o[0] <= 0xdf) {
		l = 2;
		min = 0x80;
		v = o[0] & 0x1fu;
	} else if (o[0] >= 0xe0 && o[0] <= 0xef) {
		l = 3;
		min = 0x800;
		v = o[0] & 0x0fu;
	} else if (o[0] >= 0xf0 && o[0] <= 0xf4) {
		l = 4;
		min = 0x10000;
		v = o[0] & 0x07u;
	} else {
		return 0;
	}
	if (reste < l) {
		return 0;
	}
	for (size_t k = 1; k < l; k++) {
		if ((o[k] & 0xc0) != 0x80) {
			return 0;
		}
		v = (v << 6) | (o[k] & 0x3fu);
	}
	if (v < min || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) {
		return 0;
	}
	return l;
}

// Chaîne JSON : « " », « \ » et les octets de contrôle échappés (\n, \r, \t, \b, \f, sinon
// \u00XX), un octet qui ne commence pas une suite UTF-8 valide écrit \u00XX : la sortie est
// toujours un JSON valide en UTF-8. nullptr : null.
static void chaine(struct tampon *t, const char *s)
{
	static const char HEX[] = "0123456789abcdef";
	if (s == nullptr) {
		texte(t, "null");
		return;
	}
	ajouter(t, "\"", 1);
	size_t n = strlen(s);
	size_t debut = 0;
	size_t k = 0;
	while (k < n) {
		unsigned char c = (unsigned char)s[k];
		if (c >= 0x20 && c < 0x7f && c != '"' && c != '\\') {
			k++;
			continue;
		}
		if (c >= 0x80) {
			size_t l = utf8((const unsigned char *)s + k, n - k);
			if (l > 0) {
				k += l;
				continue;
			}
		}
		ajouter(t, s + debut, k - debut);
		char e[6] = {'\\', 0, 0, 0, 0, 0};
		size_t le = 2;
		switch (c) {
		case '"':
			e[1] = '"';
			break;
		case '\\':
			e[1] = '\\';
			break;
		case '\n':
			e[1] = 'n';
			break;
		case '\r':
			e[1] = 'r';
			break;
		case '\t':
			e[1] = 't';
			break;
		case '\b':
			e[1] = 'b';
			break;
		case '\f':
			e[1] = 'f';
			break;
		default:
			e[1] = 'u';
			e[2] = '0';
			e[3] = '0';
			e[4] = HEX[c >> 4];
			e[5] = HEX[c & 15];
			le = 6;
			break;
		}
		ajouter(t, e, le);
		k++;
		debut = k;
	}
	ajouter(t, s + debut, n - debut);
	ajouter(t, "\"", 1);
}

static void entier(struct tampon *t, int64_t v)
{
	char b[24];
	int r = snprintf(b, sizeof b, "%lld", (long long)v);
	if (r > 0 && (size_t)r < sizeof b) {
		ajouter(t, b, (size_t)r);
	}
}

static void naturel(struct tampon *t, uint64_t v)
{
	char b[24];
	int r = snprintf(b, sizeof b, "%llu", (unsigned long long)v);
	if (r > 0 && (size_t)r < sizeof b) {
		ajouter(t, b, (size_t)r);
	}
}

void api_reel(double v, char *sortie, size_t n)
{
	if (!isfinite(v)) {
		(void)snprintf(sortie, n, "null");
		return;
	}
	int r = snprintf(sortie, n, "%.17g", v);
	if (r > 0 && (size_t)r + 2 < n && strpbrk(sortie, ".e") == nullptr) {
		memcpy(sortie + r, ".0", 3);
	}
}

static void reel(struct tampon *t, double v)
{
	char b[40];
	api_reel(v, b, sizeof b);
	texte(t, b);
}

static void booleen(struct tampon *t, bool v)
{
	texte(t, v ? "true" : "false");
}

// Forme de l'actuel : « { "a": 1, "b": 2 } », « { } » vide ; tableaux de même (« [ ] »).
static void ouvrir(struct tampon *t, char c)
{
	ajouter(t, &c, 1);
}

static void fermer(struct tampon *t, char c)
{
	const char o[2] = {' ', c};
	ajouter(t, o, 2);
}

// Séparateur avant un élément : « , » sauf pour le premier (`*premier`, remis à faux).
static void element(struct tampon *t, bool *premier)
{
	if (*premier) {
		ajouter(t, " ", 1);
	} else {
		ajouter(t, ", ", 2);
	}
	*premier = false;
}

// « "nom": » (avec son séparateur).
static void cle(struct tampon *t, const char *nom, bool *premier)
{
	element(t, premier);
	chaine(t, nom);
	ajouter(t, ": ", 2);
}

// Le corps est rendu à l'appelant, ou tout est libéré.
[[nodiscard]] static bool rendre(struct tampon *t, char **corps, size_t *n)
{
	if (t->erreur || t->p == nullptr) {
		errno = t->trop_grand ? EFBIG : ENOMEM;
		free(t->p);
		*corps = nullptr;
		*n = 0;
		return false;
	}
	*corps = t->p;
	*n = t->n;
	return true;
}

[[nodiscard]] static bool heure(int64_t ms, char sortie[32])
{
	if (ms < 0) {
		return false;
	}
	time_t s = (time_t)(ms / 1000);
	struct tm tm;
	if (gmtime_r(&s, &tm) == nullptr || tm.tm_year + 1900 > 9999 || tm.tm_year + 1900 < 0) {
		return false;
	}
	int r = snprintf(sortie, 32, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			 tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(ms % 1000));
	return r == 24;
}

static void champ_heure(struct tampon *t, const char *nom, int64_t ms, bool *premier)
{
	char h[32];
	cle(t, nom, premier);
	chaine(t, heure(ms, h) ? h : nullptr);
}

static void ecrire_connexion(struct tampon *t, const struct api_connexion *c)
{
	bool p = true;
	ouvrir(t, '{');
	cle(t, "local", &p);
	bool q = true;
	ouvrir(t, '{');
	cle(t, "ip", &q);
	chaine(t, c->local_ip);
	cle(t, "port", &q);
	naturel(t, c->local_port);
	fermer(t, '}');
	cle(t, "ip", &p);
	chaine(t, c->ip);
	cle(t, "port", &p);
	naturel(t, c->port);
	cle(t, "id", &p);
	naturel(t, c->id);
	cle(t, "received_bytes", &p);
	naturel(t, c->recus);
	cle(t, "sent_bytes", &p);
	naturel(t, c->envoyes);
	cle(t, "type", &p);
	chaine(t, c->type);
	cle(t, "wildcard", &p);
	booleen(t, c->joker);
	if (c->montage != nullptr) {
		cle(t, "mountpoint", &p);
		chaine(t, c->montage);
	}
	if (c->user_agent != nullptr) {
		cle(t, "user_agent", &p);
		chaine(t, c->user_agent);
	}
	if (c->compte != nullptr) {
		cle(t, "user", &p);
		chaine(t, c->compte);
	}
	if (c->client) {
		cle(t, "source_virtual", &p);
		booleen(t, c->virtuel);
	}
	if (c->montage_servi != nullptr) {
		cle(t, "virtual_mountpoint", &p);
		chaine(t, c->montage_servi);
	}
	if (c->distance_lue) {
		cle(t, "distance_km", &p);
		reel(t, (double)c->distance_km);
	}
	if (c->position) {
		cle(t, "position", &p);
		q = true;
		ouvrir(t, '{');
		cle(t, "lat", &q);
		reel(t, (double)c->lat);
		cle(t, "lon", &q);
		reel(t, (double)c->lon);
		fermer(t, '}');
	}
	if (c->gga != nullptr) {
		struct api_gga g;
		api_gga_champs(c->gga, strlen(c->gga), &g);
		cle(t, "gga", &p);
		q = true;
		ouvrir(t, '{');
		cle(t, "count", &q);
		naturel(t, c->gga_nb);
		cle(t, "bad_count", &q);
		naturel(t, c->gga_faux);
		champ_heure(t, "date", c->gga_ms, &q);
		cle(t, "utc", &q);
		chaine(t, g.utc);
		cle(t, "quality", &q);
		entier(t, g.qualite);
		cle(t, "nsats", &q);
		entier(t, g.satellites);
		cle(t, "hdop", &q);
		reel(t, (double)g.hdop);
		cle(t, "alt", &q);
		reel(t, (double)g.altitude);
		if (g.age_lu) {
			cle(t, "diff_age", &q);
			reel(t, (double)g.age);
		}
		fermer(t, '}');
	}
	if (c->vbs) {
		cle(t, "vbs", &p);
		q = true;
		ouvrir(t, '{');
		cle(t, "active", &q);
		booleen(t, c->vbs_actif);
		cle(t, "attached_s", &q);
		entier(t, c->vbs_attache_s);
		cle(t, "retry_after_s", &q);
		entier(t, c->vbs_reessai_s);
		fermer(t, '}');
	}
	cle(t, "tcp_info", &p);
	q = true;
	ouvrir(t, '{');
	if (c->tcp_lu) {
		const char *noms[] = {"rtt", "rttvar", "snd_mss", "rcv_mss", "last_data_recv", "rcv_wnd"};
		uint32_t v[] = {c->tcp.rtt, c->tcp.rttvar, c->tcp.snd_mss, c->tcp.rcv_mss, c->tcp.last_data_recv,
				c->tcp.rcv_wnd};
		for (size_t k = 0; k < sizeof v / sizeof v[0]; k++) {
			cle(t, noms[k], &q);
			naturel(t, v[k]);
		}
	}
	fermer(t, '}');
	champ_heure(t, "start", c->debut_ms, &p);
	fermer(t, '}');
}

[[nodiscard]] bool api_ecrire_net(const struct api_connexion *c, size_t nb, char **corps, size_t *n)
{
	struct tampon t = {0};
	bool p = true;
	ouvrir(&t, '{');
	for (size_t k = 0; k < nb; k++) {
		char id[24];
		(void)snprintf(id, sizeof id, "%llu", (unsigned long long)c[k].id);
		cle(&t, id, &p);
		ecrire_connexion(&t, &c[k]);
	}
	fermer(&t, '}');
	return rendre(&t, corps, n);
}

[[nodiscard]] bool api_ecrire_rtcm(const struct api_base *b, size_t nb, char **corps, size_t *n)
{
	struct tampon t = {0};
	bool p = true;
	ouvrir(&t, '{');
	for (size_t k = 0; k < nb; k++) {
		const struct api_base *x = &b[k];
		cle(&t, x->nom, &p);
		bool q = true;
		ouvrir(&t, '{');
		// « types » : types vus, croissants, séparés par des virgules.
		uint16_t tries[API_TYPES_MAX];
		size_t nt = x->nb_types < API_TYPES_MAX ? x->nb_types : API_TYPES_MAX;
		for (size_t i = 0; i < nt; i++) {
			uint16_t v = x->types[i].type;
			size_t j = i;
			for (; j > 0 && tries[j - 1] > v; j--) {
				tries[j] = tries[j - 1];
			}
			tries[j] = v;
		}
		char liste[API_TYPES_MAX * 6 + 1];
		size_t l = 0;
		liste[0] = '\0';
		for (size_t i = 0; i < nt; i++) {
			int r = snprintf(liste + l, sizeof liste - l, "%s%u", i > 0 ? "," : "", (unsigned int)tries[i]);
			if (r > 0 && (size_t)r < sizeof liste - l) {
				l += (size_t)r;
			}
		}
		cle(&t, "types", &q);
		chaine(&t, liste);
		cle(&t, "packets", &q);
		naturel(&t, x->paquets);
		cle(&t, "bytes", &q);
		naturel(&t, x->octets);
		if (x->dernier_paquet_s >= 0) {
			cle(&t, "last_packet", &q);
			entier(&t, x->dernier_paquet_s);
		}
		cle(&t, "counts", &q);
		bool r = true;
		ouvrir(&t, '{');
		for (size_t i = 0; i < nt; i++) {
			char ty[8];
			(void)snprintf(ty, sizeof ty, "%u", (unsigned int)x->types[i].type);
			cle(&t, ty, &r);
			naturel(&t, x->types[i].nb);
		}
		fermer(&t, '}');
		if (x->position) {
			cle(&t, "pos", &q);
			r = true;
			ouvrir(&t, '{');
			cle(&t, "x", &r);
			entier(&t, x->pos.x);
			cle(&t, "y", &r);
			entier(&t, x->pos.y);
			cle(&t, "z", &r);
			entier(&t, x->pos.z);
			cle(&t, "lat", &r);
			reel(&t, (double)(float)x->pos.lat);
			cle(&t, "lon", &r);
			reel(&t, (double)(float)x->pos.lon);
			cle(&t, "alt", &r);
			reel(&t, x->pos.alt);
			champ_heure(&t, "date", x->position_ms, &r);
			fermer(&t, '}');
		}
		fermer(&t, '}');
	}
	fermer(&t, '}');
	return rendre(&t, corps, n);
}

[[nodiscard]] bool api_ecrire_tables(const struct api_str *s, size_t nb, char **corps, size_t *n)
{
	struct tampon t = {0};
	ouvrir(&t, '[');
	bool a = true;
	element(&t, &a);
	bool p = true;
	ouvrir(&t, '{');
	cle(&t, "host", &p);
	chaine(&t, "LOCAL");
	cle(&t, "port", &p);
	texte(&t, "0");
	cle(&t, "tls", &p);
	booleen(&t, false);
	cle(&t, "pullable", &p);
	booleen(&t, false);
	cle(&t, "priority", &p);
	texte(&t, "90");
	cle(&t, "mountpoints", &p);
	bool q = true;
	ouvrir(&t, '{');
	for (size_t k = 0; k < nb; k++) {
		cle(&t, s[k].nom, &q);
		bool r = true;
		ouvrir(&t, '{');
		cle(&t, "str", &r);
		chaine(&t, s[k].ligne);
		cle(&t, "lat", &r);
		reel(&t, (double)(float)s[k].lat);
		cle(&t, "lon", &r);
		reel(&t, (double)(float)s[k].lon);
		cle(&t, "virtual", &r);
		booleen(&t, s[k].virtuel);
		fermer(&t, '}');
	}
	fermer(&t, '}');
	fermer(&t, '}');
	fermer(&t, ']');
	return rendre(&t, corps, n);
}

[[nodiscard]] bool api_ecrire_sources(const char *machine, uint64_t serie, int64_t debut_ms, const struct api_base *b,
				      size_t nb, char **corps, size_t *n)
{
	struct tampon t = {0};
	bool p = true;
	ouvrir(&t, '{');
	cle(&t, "LOCAL", &p);
	bool q = true;
	ouvrir(&t, '{');
	cle(&t, "hostname", &q);
	chaine(&t, machine);
	cle(&t, "serial", &q);
	naturel(&t, serie);
	champ_heure(&t, "start_date", debut_ms, &q);
	cle(&t, "endpoints", &q);
	ouvrir(&t, '[');
	fermer(&t, ']');
	cle(&t, "livesources", &q);
	bool r = true;
	ouvrir(&t, '{');
	for (size_t k = 0; k < nb; k++) {
		cle(&t, b[k].nom, &r);
		bool s = true;
		ouvrir(&t, '{');
		cle(&t, "mountpoint", &s);
		chaine(&t, b[k].nom);
		cle(&t, "state", &s);
		chaine(&t, "RUNNING");
		cle(&t, "type", &s);
		chaine(&t, "DIRECT");
		cle(&t, "nsubscribers", &s);
		naturel(&t, b[k].abonnes);
		cle(&t, "npackets", &s);
		naturel(&t, b[k].paquets);
		fermer(&t, '}');
	}
	fermer(&t, '}');
	fermer(&t, '}');
	fermer(&t, '}');
	return rendre(&t, corps, n);
}
