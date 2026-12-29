/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Positions qui ne doivent pas partir vers une IA (voir ai_positions.h). */
#include <math.h>
#include <string.h>
#include <strings.h>

#include "ai_positions.h"

/* Entre deux nombres d'une même position : au plus tant d'octets (« degrees north, longitude = »). */
enum { ECART_MAX = 32, CHIFFRES_MAX = 7, LISTE_MAX = 8 };

/* Ce qui est écrit entre deux nombres : « N » ou « S », latitude ou longitude nommée, « ° », « m », « et »,
 * hauteur nommée, « km », autre mot permis. */
enum { NORD = 1, NOMME = 2, DEGRES = 4, METRES = 8, ET = 16, PERMIS = 32, HAUTEUR = 64, KILOMETRES = 128 };

typedef struct {
	double v;
	size_t debut, fin;
	unsigned entiers, decimales;
	bool minutes; /* angle en degrés et minutes */
} nombre;

/* Signes et leurs variantes ; les espaces sont aussi l'insécable et les deux fines. */
static const char *const DEGRE[] = {"°", nullptr};
static const char *const MINUTE[] = {"'", "′", "’", nullptr};
static const char *const SECONDE[] = {"\"", "″", "”", "''", nullptr};
static const char *const ESPACE[] = {" ", "\t", "\xc2\xa0", "\xe2\x80\xaf", "\xe2\x80\x89", nullptr};
static const char *const SEPARATEUR[] = {"·", "−", "′", "″", "’", "”", nullptr};

static bool chiffre(char c)
{
	return c >= '0' && c <= '9';
}

static bool lettre(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* Longueur du signe de `liste` écrit en s[i], ou 0. */
static size_t signe(const char *s, size_t n, size_t i, const char *const *liste)
{
	for (; *liste; liste++) {
		size_t l = strlen(*liste);
		if (l <= n - i && !memcmp(s + i, *liste, l))
			return l;
	}
	return 0;
}

static size_t apres_espace(const char *s, size_t n, size_t i)
{
	return i + signe(s, n, i, ESPACE);
}

/* « ° », ou « degré(s) », « degree(s) », « deg » en toutes lettres, quelle que soit la casse : longueur, ou 0. */
static size_t degre(const char *s, size_t n, size_t i)
{
	static const char *const MOTS[] = {"degrés", "degré", "degrÉs", "degrÉ", "degres", "degre", "degrees", "degree", "deg"};
	size_t l = signe(s, n, i, DEGRE);
	for (size_t k = 0; !l && k < sizeof MOTS / sizeof MOTS[0]; k++) {
		size_t m = strlen(MOTS[k]);
		/* le mot entier, et non le début de « degrade » */
		if (m <= n - i && !strncasecmp(s + i, MOTS[k], m) &&
		    (m == n - i || (!lettre(s[i + m]) && s[i + m] != '_' && s[i + m] != '\xc3')))
			l = m;
	}
	return l;
}

/* Trois chiffres, pas un de plus. */
static bool millier(const char *s, size_t n, size_t i)
{
	return n - i >= 3 && chiffre(s[i]) && chiffre(s[i + 1]) && chiffre(s[i + 2]) && (n - i == 3 || !chiffre(s[i + 3]));
}

/* Nombre sans signe commençant en s[i], 7 chiffres entiers au plus, avec ou sans espace des milliers ;
 * `v` : point ou virgule décimale. */
static bool lire(const char *s, size_t n, size_t i, char v, nombre *o)
{
	*o = (nombre){.debut = i};
	size_t j = i, k;
	for (size_t groupe = i;;) {
		if (j < n && chiffre(s[j])) {
			if (++o->entiers > CHIFFRES_MAX)
				return false;
			o->v = o->v * 10.0 + (s[j++] - '0');
		} else if (j > i && j - groupe <= 3 && o->entiers <= CHIFFRES_MAX - 3 && (k = apres_espace(s, n, j)) > j &&
			   millier(s, n, k)) {
			j = groupe = k;
		} else {
			break;
		}
	}
	if (j + 1 < n && s[j] == v && chiffre(s[j + 1])) {
		double p = 0.1;
		for (j++; j < n && chiffre(s[j]); j++, p /= 10.0) {
			o->v += (s[j] - '0') * p;
			o->decimales++;
		}
	}
	o->fin = j;
	/* « 1.2.3 » : une version, une adresse */
	return o->entiers && !(j + 1 < n && s[j] == '.' && chiffre(s[j + 1]));
}

/* Point cardinal en toutes lettres, en français ou en anglais : NORD (ou sud), PERMIS (est, ouest), ou 0. */
static unsigned cardinal(const char *m, size_t l)
{
	static const char *const NOMS[] = {"nord", "sud", "north", "south", "est", "ouest", "east", "west"};
	for (size_t i = 0; i < sizeof NOMS / sizeof NOMS[0]; i++)
		if (l == strlen(NOMS[i]) && !strncasecmp(m, NOMS[i], l))
			return i < 4 ? NORD : PERMIS;
	return 0;
}

/* Point cardinal, une lettre ou le mot entier, en s[i] ou juste après une espace. */
static bool cardinal_apres(const char *s, size_t n, size_t i)
{
	size_t d = apres_espace(s, n, i), f = d;
	while (f < n && lettre(s[f]))
		f++;
	return f > d && (f - d == 1 ? strchr("NSEWO", s[d]) != nullptr : cardinal(s + d, f - d) != 0);
}

/* Point cardinal, une lettre ou le mot entier, juste avant s[i] (« N 48 », « N48 »). */
static bool cardinal_avant(const char *s, size_t i)
{
	size_t f = i;
	while (f > 0 && i - f < 2 && s[f - 1] == ' ')
		f--;
	size_t d = f;
	while (d > 0 && f - d < 6 && lettre(s[d - 1]))
		d--;
	return f > d && (f - d == 1 ? strchr("NSEWO", s[d]) != nullptr : cardinal(s + d, f - d) != 0);
}

/* Signe des minutes (`mots` : « min ») ou des secondes (« sec », « s »), espace d'avant comprise : sa fin, ou i. */
static size_t marque(const char *s, size_t n, size_t i, const char *const *signes, const char *const *mots)
{
	size_t j = apres_espace(s, n, i), l = signe(s, n, j, signes);
	if (l)
		return j + l;
	for (; *mots; mots++) {
		l = strlen(*mots);
		if (l <= n - j && !strncasecmp(s + j, *mots, l) && (l == n - j || !lettre(s[j + l])))
			return j + l + (j + l < n && s[j + l] == '.');
	}
	return i;
}

/* Nombre, ou angle en degrés et minutes, avec ou sans secondes, ramené en degrés. Reconnu à « ° » et au signe des
 * minutes (« 48° 51,28′ », « 48°51′17″ »), ou à un point cardinal devant ou derrière si l'un des deux manque
 * (« 48 deg 51.28 N », « 48 51 17.1 N », « N 48 51.28 »). */
static bool coordonnee(const char *s, size_t n, size_t i, char v, nombre *o)
{
	static const char *const MIN[] = {"minutes", "minute", "min", "mn", nullptr}, *const SEC[] = {"secondes", "seconds", "sec", "s", nullptr};
	nombre m, x;
	if (!lire(s, n, i, v, o))
		return false;
	size_t j = apres_espace(s, n, o->fin), l = degre(s, n, j);
	if (o->decimales || o->v > 180.0 || (!l && j == o->fin))
		return true;
	size_t d = j + l;
	d += l && d < n && s[d] == '.'; /* « deg. » */
	if (!lire(s, n, apres_espace(s, n, d), v, &m) || m.v >= 60.0)
		return true;
	size_t fin = marque(s, n, m.fin, MINUTE, MIN);
	bool signee = l && fin > m.fin;
	double a = m.v / 60.0;
	if (!m.decimales && (signee || apres_espace(s, n, fin) > fin) && lire(s, n, apres_espace(s, n, fin), v, &x) && x.v < 60.0) {
		size_t f = marque(s, n, x.fin, SECONDE, SEC);
		if (f > x.fin || cardinal_apres(s, n, f) || cardinal_avant(s, i)) {
			a += x.v / 3600.0;
			fin = f;
		}
	}
	/* sans aucun signe, un compte (« 12 14 N ») n'est pas un angle : il faut des décimales ou des secondes */
	if (!signee && (!(cardinal_apres(s, n, fin) || cardinal_avant(s, i)) || (!l && !m.decimales && fin == m.fin)))
		return true;
	o->v += a;
	o->fin = fin;
	o->decimales = 3;
	o->minutes = true;
	return true;
}

/* Nom d'une latitude ou d'une longitude (« latence » n'en est pas un). */
static bool nom_degres(const char *m, size_t l)
{
	static const char *const NOMS[] = {"lat", "lon", "lng", "long", "latitude", "longitude", "mlat", "mlon"};
	for (size_t i = 0; i < sizeof NOMS / sizeof NOMS[0]; i++)
		if (l == strlen(NOMS[i]) && !strncasecmp(m, NOMS[i], l))
			return true;
	return false;
}

/* Nom d'une hauteur, qui peut se glisser entre la latitude et la longitude. */
static bool nom_hauteur(const char *m, size_t l)
{
	static const char *const NOMS[] = {"alt", "altitude", "elevation", "hauteur", "height"};
	for (size_t i = 0; i < sizeof NOMS / sizeof NOMS[0]; i++)
		if (l == strlen(NOMS[i]) && !strncasecmp(m, NOMS[i], l))
			return true;
	return false;
}

/* Nom d'un axe (« X », « ecef_x »), quelle que soit la casse. */
static bool nom_axe(const char *m, size_t l)
{
	return l && strchr("xyzXYZ", m[l - 1]) && (l == 1 || m[l - 2] == '_');
}

static bool rayon_terrestre(double a, double b, double c)
{
	double r = sqrt(a * a + b * b + c * c);
	return r > 6.33e6 && r < 6.40e6;
}

/* Mot permis entre deux coordonnées, un nom pouvant suivre un « _ » (« ref_y ») : ce qu'il dit, ou 0. */
static unsigned mot(const char *m, size_t l)
{
	size_t d = l;
	while (d > 0 && m[d - 1] != '_')
		d--;
	if (nom_degres(m + d, l - d))
		return NOMME;
	if (nom_axe(m, l))
		return PERMIS;
	if (nom_hauteur(m, l))
		return HAUTEUR;
	if (l == 2 && !memcmp(m, "km", 2))
		return METRES | KILOMETRES;
	if ((l == 2 && !memcmp(m, "et", 2)) || (l == 3 && !memcmp(m, "and", 3)))
		return ET;
	return l != 1 ? cardinal(m, l) : m[0] == 'N' || m[0] == 'S' ? NORD : m[0] == 'm' ? METRES : strchr("EWO", m[0]) ? PERMIS : 0;
}

/* Nombre suivant de la même position : séparateurs, signe et mots permis seulement (notés dans *vu). */
static bool suivant(const char *s, size_t n, size_t i, char v, nombre *o, unsigned *vu)
{
	size_t j = i, l;
	while (j < n && j - i <= ECART_MAX && !chiffre(s[j])) {
		if ((l = degre(s, n, j)) > 0) {
			*vu |= DEGRES;
			j += l;
			j += j < n && s[j] == '.'; /* « deg. » */
		} else if (lettre(s[j])) {
			size_t d = j;
			while (j < n && (lettre(s[j]) || s[j] == '_'))
				j++;
			unsigned m = mot(s + d, j - d);
			if (!m)
				return false;
			*vu |= m;
			j += j < n && s[j] == '.'; /* « lat. » */
		} else if ((l = signe(s, n, j, ESPACE)) > 0 || (l = signe(s, n, j, SEPARATEUR)) > 0) {
			j += l;
		} else if (s[j] && strchr(",;/()[]{}=:'\"+-|\\&\r\n", s[j])) {
			j++;
		} else {
			return false;
		}
	}
	return j > i && j < n && j - i <= ECART_MAX && coordonnee(s, n, j, v, o);
}

/* Écarts et durées à trois décimales, et non une position : « E +1.234 N -0.020 U », ou une liste suivie de son
 * unité (« 12.345/15.678 ms » ; en mètres, moins de 10 : une hauteur peut suivre une latitude). */
static bool mesures(const char *s, size_t n, const nombre *a, nombre b, char v, unsigned vu)
{
	if (a->decimales != 3 || b.decimales != 3)
		return false;
	double max = fmax(a->v, b.v);
	nombre c;
	for (unsigned k = 0, x = 0; k < LISTE_MAX && suivant(s, n, b.fin, v, &c, &x) && !x && c.decimales == 3; k++)
		b = c;
	size_t j = apres_espace(s, n, b.fin), l = 0;
	while (j + l < n && lettre(s[j + l]))
		l++;
	if (vu)
		return vu == NORD && l == 1 && s[j] == 'U';
	return (l == 2 && (!memcmp(s + j, "mm", 2) || !memcmp(s + j, "ms", 2))) ||
	       (l == 1 && (s[j] == 's' || (s[j] == 'm' && max < 10.0)));
}

static size_t position(const char *s, size_t n, size_t i, char v)
{
	nombre a, b, c;
	unsigned vu = 0, x = 0;
	if (!coordonnee(s, n, i, v, &a) || !suivant(s, n, a.fin, v, &b, &vu))
		return 0;
	if (suivant(s, n, b.fin, v, &c, &x)) {
		if (rayon_terrestre(a.v, b.v, c.v) ||
		    ((vu & x & KILOMETRES) && rayon_terrestre(a.v * 1000.0, b.v * 1000.0, c.v * 1000.0)))
			return c.fin - i;
		/* « latitude 48.85 / altitude 35.2 m / longitude 2.35 » : la hauteur est passée */
		if ((vu & HAUTEUR) && (x & NOMME)) {
			b = c;
			vu = (vu & ~(unsigned)HAUTEUR) | (x & ~(unsigned)METRES);
		}
	}
	/* « lat 45.12 » : le nom peut être devant le premier nombre */
	size_t f = i;
	while (f > 0 && i - f < 4 && !lettre(s[f - 1]) && !chiffre(s[f - 1]))
		f--;
	size_t g = f;
	while (g > 0 && f - g < 10 && lettre(s[g - 1]))
		g--;
	vu |= (nom_degres(s + g, f - g) ? NOMME : 0u) | (a.minutes || b.minutes ? DEGRES : 0u);
	/* NMEA : ddmm.mm,N,dddmm.mm */
	if ((vu & NORD) && a.entiers == 4 && b.entiers == 5 && a.decimales && b.decimales)
		return b.fin - i;
	if ((vu & (METRES | HAUTEUR)) || mesures(s, n, &a, b, v, vu))
		return 0;
	/* « 10,200,30,400 » : quatre entiers plutôt que deux nombres à virgule */
	bool entiers = v == ',' && s[a.fin] == ',' && b.debut == a.fin + 1;
	unsigned d = vu & (NOMME | DEGRES) ? 2 : entiers ? 5 : vu == ET ? 4 : 3;
	/* deux valeurs sous l'unité sont des écarts en mètres, pas une latitude et une longitude */
	if (a.decimales >= d && b.decimales >= d && fmin(a.v, b.v) <= 90.0 && fmax(a.v, b.v) <= 180.0 &&
	    (a.v >= 1.0 || b.v >= 1.0))
		return b.fin - i;
	return 0;
}

size_t mh_ai_position(const char *s, size_t n, size_t i, bool libre)
{
	if (!chiffre(s[i]) || (!libre && i > 0 && (chiffre(s[i - 1]) || s[i - 1] == '.')))
		return 0;
	size_t l = position(s, n, i, '.');
	return l ? l : position(s, n, i, ',');
}

int mh_ai_position_liste(json_t *a, bool *change)
{
	*change = false;
	for (size_t i = 0; i + 2 < json_array_size(a); i++) {
		const json_t *x = json_array_get(a, i), *y = json_array_get(a, i + 1), *z = json_array_get(a, i + 2);
		if (!json_is_number(x) || !json_is_number(y) || !json_is_number(z) ||
		    !rayon_terrestre(json_number_value(x), json_number_value(y), json_number_value(z)))
			continue;
		*change = true;
		for (size_t k = i; k < i + 3; k++)
			if (json_array_set_new(a, k, json_null()) != 0)
				return -1;
	}
	return 0;
}

/* Distance entre deux bases, ou d'un rover à une base. Un réglage (« alert_km », « rtk_max_km ») n'en est pas une. */
static bool nom_distance(const char *cle)
{
	static const char *const NOMS[] = {"baseline_km", "distance_km", "distance_median_km", "dist_km",
					   "nearest_km", "longest_km", "master_km"};
	for (size_t i = 0; i < sizeof NOMS / sizeof NOMS[0]; i++)
		if (!strcmp(cle, NOMS[i]))
			return true;
	return false;
}

int mh_ai_position_champ(json_t *o, const char *cle, json_t *x, bool *change)
{
	/* centre et hauteur moyenne des bases ; noms entiers écrits par une Station ou un opérateur */
	bool degres = !strcmp(cle, "lat0") || !strcmp(cle, "lon0") || !strcasecmp(cle, "latitude") || !strcasecmp(cle, "longitude") ||
		      !strcasecmp(cle, "lng"),
	     ciel = !strcmp(cle, "az") || !strcmp(cle, "el"),
	     hauteur = !strcmp(cle, "h") || !strcmp(cle, "h0"), distance = nom_distance(cle);
	*change = false;
	if (!json_is_number(x))
		return 0;
	/* coordonnée d'un axe, en mètres depuis le centre de la Terre : jamais un petit écart */
	if (nom_axe(cle, strlen(cle)) && fabs(json_number_value(x)) >= 1000.0)
		hauteur = true;
	if (!degres && !ciel && !hauteur && !distance)
		return 0;
	double v = json_number_value(x), pas = ciel ? MH_AI_PAS_CIEL : MH_AI_PAS_DISTANCE,
	       a = ciel || distance ? round(v / pas) * pas + 0.0 : round(v * 10.0) / 10.0; /* + 0.0 : jamais « -0 » */
	if (distance && v > 0.0 && v <= MH_AI_DISTANCE_MIN)
		a = MH_AI_DISTANCE_MIN;
	if (!hauteur && a == v)
		return 1;
	*change = true;
	return json_object_set_new(o, cle, hauteur ? json_null() : json_real(a)) == 0 ? 1 : -1;
}
