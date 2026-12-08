/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Délais troposphériques au format SINEX-TRO 2.00 (voir tro.h), propre au hub C.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tro.h"

#include "gnss_engine/ge_models.h"

/* Secondes intercalaires GPS - UTC depuis le 1er janvier 2017 (aucune annoncée depuis). */
#define TRO_GPS_UTC_S 18
#define TRO_PI 3.14159265358979323846

/* ------------------------------------------------------------------ temps */

/* Jours depuis le 1970-01-01 du calendrier grégorien proleptique (algorithme de H. Hinnant). */
static int64_t jours_civils(int64_t a, int64_t m, int64_t j)
{
	a -= m <= 2;
	int64_t ere = (a >= 0 ? a : a - 399) / 400;
	int64_t ae = a - ere * 400;
	int64_t ja = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + j - 1;
	int64_t je = ae * 365 + ae / 4 - ae / 100 + ja;
	return ere * 146097 + je - 719468;
}

static bool bissextile(int64_t a)
{
	return (a % 4 == 0 && a % 100 != 0) || a % 400 == 0;
}

void mh_tro_jour(int64_t t, int32_t *annee, int32_t *jour, int32_t *seconde)
{
	int64_t d = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
	int64_t s = t - d * 86400;
	/* année : on part d'une estimation puis on corrige */
	int64_t a = 1970 + d / 365;
	while (jours_civils(a, 1, 1) > d)
		a--;
	while (jours_civils(a + 1, 1, 1) <= d)
		a++;
	*annee = (int32_t)a;
	*jour = (int32_t)(d - jours_civils(a, 1, 1) + 1);
	*seconde = (int32_t)s;
}

bool mh_tro_unix(int32_t annee, int32_t jour, int32_t seconde, int64_t *t)
{
	if (annee < 1900 || annee > 2999 || jour < 1 || jour > (bissextile(annee) ? 366 : 365) || seconde < 0 ||
	    seconde > 86400)
		return false;
	*t = (jours_civils(annee, 1, 1) + jour - 1) * 86400 + seconde;
	return true;
}

static bool chiffres(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (s[i] < '0' || s[i] > '9')
			return false;
	return true;
}

static int32_t nombre(const char *s, size_t n)
{
	int32_t v = 0;
	for (size_t i = 0; i < n; i++)
		v = v * 10 + (s[i] - '0');
	return v;
}

bool mh_tro_date(const char *s, size_t n, int64_t *t)
{
	if (n != 10 || s[4] != '-' || s[7] != '-' || !chiffres(s, 4) || !chiffres(s + 5, 2) || !chiffres(s + 8, 2))
		return false;
	int32_t a = nombre(s, 4), m = nombre(s + 5, 2), j = nombre(s + 8, 2);
	static const int32_t jm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (a < 1980 || a > 2099 || m < 1 || m > 12 || j < 1 || j > jm[m - 1] + (m == 2 && bissextile(a)))
		return false;
	*t = jours_civils(a, m, j) * 86400;
	return true;
}

/* ------------------------------------------------------------------ calcul */

bool mh_tro_zhd(const double xyz[3], double *zhd)
{
	if (!isfinite(xyz[0]) || !isfinite(xyz[1]) || !isfinite(xyz[2]))
		return false;
	ge_geodetic g = ge_geodetic_from_ecef(xyz);
	double h, w;
	/* humidité sans effet sur la part hydrostatique (0,5 comme le PPP par défaut) */
	ge_saastamoinen_zenith(&g, 0.5, &h, &w);
	if (!isfinite(h))
		return false;
	*zhd = h;
	return true;
}

/* ------------------------------------------------------------------ écriture */

static bool alnum(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

static char maj(char c)
{
	return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

void mh_tro_code_site(const char *mp, const char *pays, char out[10])
{
	size_t n = strlen(mp), k = 0;
	bool long9 = n == 9;
	for (size_t i = 0; long9 && i < 9; i++)
		long9 = alnum(mp[i]);
	if (long9) {
		for (size_t i = 0; i < 9; i++)
			out[i] = maj(mp[i]);
		out[9] = 0;
		return;
	}
	for (size_t i = 0; i < n && k < 4; i++)
		if (alnum(mp[i]))
			out[k++] = maj(mp[i]);
	while (k < 4)
		out[k++] = '0';
	out[k++] = '0';
	out[k++] = '0';
	bool p = pays && strlen(pays) == 3;
	for (size_t i = 0; p && i < 3; i++)
		p = (pays[i] >= 'A' && pays[i] <= 'Z') || (pays[i] >= 'a' && pays[i] <= 'z');
	for (size_t i = 0; i < 3; i++)
		out[k++] = p ? maj(pays[i]) : 'X';
	out[k] = 0;
}

/* Intervalle d'échantillonnage au format du nom de fichier (3 caractères). */
static void echantillon(int32_t s, char out[4])
{
	if (s > 0 && s % 3600 == 0 && s / 3600 < 100)
		snprintf(out, 4, "%02dH", (int)(s / 3600));
	else if (s > 0 && s % 60 == 0 && s / 60 < 100)
		snprintf(out, 4, "%02dM", (int)(s / 60));
	else if (s > 0 && s < 100)
		snprintf(out, 4, "%02dS", (int)s);
	else
		snprintf(out, 4, "00U");
}

void mh_tro_nom_fichier(const mh_tro_meta *m, char out[80])
{
	int32_t a, j, s;
	mh_tro_jour(m->jour, &a, &j, &s);
	char e[4];
	echantillon(m->echantillon_s, e);
	snprintf(out, 80, "%.3s1DEMRTS_%04d%03d0000_01D_%s_%.9s_TRO.TRO", m->agence, (int)a, (int)j, e, m->site);
}

static void temps(mh_buf *b, int64_t t)
{
	int32_t a, j, s;
	mh_tro_jour(t, &a, &j, &s);
	mh_buf_putf(b, "%04d:%03d:%05d", (int)a, (int)j, (int)s);
}

/* Champ texte du format : ASCII imprimable (espaces seulement si `espaces`), « - » si vide, tronqué
 * à `w` et complété par des espaces jusqu'à `w`. */
static void champ_(mh_buf *b, const char *s, int w, bool espaces, bool remplir)
{
	char t[64];
	size_t k = 0;
	for (size_t i = 0; s && s[i] && k < (size_t)w && k < sizeof t - 1; i++) {
		unsigned char c = (unsigned char)s[i];
		t[k++] = (c > 0x20 && c < 0x7f) || (espaces && c == ' ') ? (char)c : '_';
	}
	while (k > 0 && t[k - 1] == ' ')
		k--;
	if (k == 0)
		t[k++] = '-';
	t[k] = 0;
	mh_buf_putf(b, "%-*s", remplir ? w : 0, t);
}

static void champ(mh_buf *b, const char *s, int w, bool espaces)
{
	champ_(b, s, w, espaces, true);
}

static bool meta_ok(const mh_tro_meta *m)
{
	if (strlen(m->agence) != 3 || strlen(m->site) < 4 || m->echantillon_s <= 0)
		return false;
	for (size_t i = 0; i < 3; i++)
		if (!alnum(m->agence[i]) || maj(m->agence[i]) != m->agence[i])
			return false;
	for (size_t i = 0; m->site[i]; i++)
		if (!alnum(m->site[i]) && m->site[i] != '_')
			return false;
	return m->jour % 86400 == 0;
}

/* Point écrit : dans le jour (fin comprise), ZTD fini et positif (un retard total l'est toujours ;
 * -999 est la valeur indéfinie du format). */
static bool garde(const mh_tro_meta *m, const mh_tro_point *p)
{
	return isfinite(p->ztd) && p->ztd > 0 && p->t >= m->jour && p->t <= m->jour + 86400;
}

int mh_tro_ecrire(const mh_tro_meta *m, const mh_tro_point *p, size_t n, mh_buf *out)
{
	if (!meta_ok(m))
		return -1;
	int64_t fin = m->jour + 86400;
	char court[5];
	snprintf(court, sizeof court, "%.4s", m->site);
	mh_buf_putf(out, "%%=TRO 2.00 %s ", m->agence);
	temps(out, m->cree);
	mh_buf_putf(out, " %s ", m->agence);
	temps(out, m->jour);
	mh_buf_putc(out, ' ');
	temps(out, fin);
	mh_buf_putf(out, " P %s\n", court);
	static const char trait[] =
	    "*-------------------------------------------------------------------------------\n";
	mh_buf_puts(out, trait);
	mh_buf_puts(out, "* ZTD = Saastamoinen ZHD (standard atmosphere, PPP position) + ZWD estimated\n"
			 "* by the real-time PPP filter of the base. No gradient, no standard deviation.\n");
	size_t attendu = (size_t)(86400 / m->echantillon_s), gardes = 0;
	for (size_t i = 0; i < n; i++)
		gardes += garde(m, &p[i]);
	mh_buf_putf(out, "* %zu epoch(s) of %zu expected at %d s%s\n", gardes, attendu, (int)m->echantillon_s,
		    gardes < attendu ? " (incomplete day)" : "");
	mh_buf_puts(out, trait);
	mh_buf_puts(out, "+FILE/REFERENCE\n"
			 "*INFO_TYPE_________ INFO________________________________________________________\n"
			 " DESCRIPTION        RTK Community hub\n"
			 " OUTPUT             Real-time PPP zenith total delay of one base station\n");
	mh_buf_puts(out, " SOFTWARE           ");
	champ_(out, m->logiciel, 60, true, false);
	mh_buf_puts(out, "\n INPUT              Base GNSS stream and real-time SSR corrections\n"
			 " VERSION NUMBER     001\n"
			 "-FILE/REFERENCE\n");
	mh_buf_puts(out, trait);
	mh_buf_puts(out, "+TROP/DESCRIPTION\n"
			 "*_________KEYWORD_____________ __VALUE(S)_______________________________________\n");
	mh_buf_putf(out, " TROPO SAMPLING INTERVAL       %d\n", (int)m->echantillon_s);
	mh_buf_puts(out, " TIME SYSTEM                   UTC\n"
			 " TROPO MODELING METHOD         KALMAN FILTER\n"
			 " A PRIORI TROPOSPHERE          SAASTAMOINEN\n"
			 " TROPO MAPPING FUNCTION        NIELL\n"
			 " SOURCE OF MET/DATA            NONE\n"
			 " TROPO PARAMETER NAMES         TROTOT   NSAT\n"
			 " TROPO PARAMETER UNITS          1e+03      1\n"
			 " TROPO PARAMETER WIDTH              6      4\n"
			 "-TROP/DESCRIPTION\n");
	mh_buf_puts(out, trait);
	double lon = MH_TRO_INDEFINI, lat = MH_TRO_INDEFINI, h = MH_TRO_INDEFINI;
	if (m->a_position) {
		ge_geodetic g = ge_geodetic_from_ecef(m->xyz);
		lat = g.lat * 180.0 / TRO_PI;
		lon = g.lon * 180.0 / TRO_PI;
		if (lon < 0)
			lon += 360.0;
		h = g.h;
	}
	mh_buf_puts(out, "+SITE/ID\n"
			 "*STATION__ PT __DOMES__ T _STATION_DESCRIPTION__ _LONGITUDE _LATITUDE_ _HGT_ELI_\n ");
	champ(out, m->site, 9, false);
	mh_buf_puts(out, " A -         P ");
	champ(out, m->description, 22, true);
	mh_buf_putf(out, " %10.6f %10.6f %9.3f %9.3f\n", lon, lat, h, MH_TRO_INDEFINI);
	mh_buf_puts(out, "-SITE/ID\n");
	mh_buf_puts(out, trait);
	/* préfixe commun des lignes de site : site, point, solution, technique, début, fin */
	mh_buf pre;
	mh_buf_init(&pre, 256);
	mh_buf_putc(&pre, ' ');
	champ(&pre, m->site, 9, false);
	mh_buf_puts(&pre, " A    1 P ");
	temps(&pre, m->jour);
	mh_buf_putc(&pre, ' ');
	temps(&pre, fin);
	mh_buf_putc(&pre, 0);
	if (mh_buf_failed(&pre)) {
		mh_buf_free(&pre);
		return -1;
	}
	if (m->a_position) {
		mh_buf_puts(out, "+SITE/COORDINATES\n"
				 "*STATION__ PT SOLN T __DATA_START__ __DATA_END____ __STA_X_____ __STA_Y_____\n");
		mh_buf_puts(out, pre.data);
		mh_buf_putf(out, " %12.3f %12.3f %12.3f ", m->xyz[0], m->xyz[1], m->xyz[2]);
		champ(out, m->repere, 6, false);
		mh_buf_putf(out, " %s\n-SITE/COORDINATES\n", m->agence);
		mh_buf_puts(out, trait);
	}
	mh_buf_puts(out, "+SITE/RECEIVER\n"
			 "*STATION__ PT SOLN T __DATA_START__ __DATA_END____ DESCRIPTION_________\n");
	mh_buf_puts(out, pre.data);
	mh_buf_putc(out, ' ');
	champ(out, m->recepteur, 20, true);
	mh_buf_puts(out, " -----                -----------\n-SITE/RECEIVER\n");
	mh_buf_puts(out, trait);
	mh_buf_puts(out, "+SITE/ANTENNA\n"
			 "*STATION__ PT SOLN T __DATA_START__ __DATA_END____ DESCRIPTION_________\n");
	mh_buf_puts(out, pre.data);
	mh_buf_putc(out, ' ');
	champ(out, m->antenne, 20, true);
	mh_buf_puts(out, " -----                -\n-SITE/ANTENNA\n");
	mh_buf_puts(out, trait);
	mh_buf_puts(out, "+SITE/ECCENTRICITY\n"
			 "*                                                     UP______ NORTH___ EAST____\n"
			 "*STATION__ PT SOLN T __DATA_START__ __DATA_END____ AXE MARKER->ARP(m)__________\n");
	mh_buf_puts(out, pre.data);
	mh_buf_puts(out, " UNE   0.0000   0.0000   0.0000\n-SITE/ECCENTRICITY\n");
	mh_buf_free(&pre);
	mh_buf_puts(out, trait);
	mh_buf_puts(out, "+TROP/SOLUTION\n*STATION__ ____EPOCH_____ TROTOT NSAT\n");
	for (size_t i = 0; i < n; i++) {
		if (!garde(m, &p[i]))
			continue;
		mh_buf_putc(out, ' ');
		champ(out, m->site, 9, false);
		mh_buf_putc(out, ' ');
		temps(out, p[i].t);
		mh_buf_putf(out, " %6.1f %4d\n", p[i].ztd * 1000.0, p[i].nsat >= 0 ? (int)p[i].nsat : -999);
	}
	mh_buf_puts(out, "-TROP/SOLUTION\n%=ENDTRO\n");
	return mh_buf_failed(out) ? -1 : 0;
}

/* ------------------------------------------------------------------ lecture */

typedef struct {
	const char *p;
	size_t n;
} jeton;

/* Découpe une ligne en jetons séparés par des espaces ou des tabulations (au plus `max`). */
static size_t decouper(const char *s, size_t n, jeton *t, size_t max)
{
	size_t k = 0, i = 0;
	while (i < n) {
		while (i < n && (s[i] == ' ' || s[i] == '\t'))
			i++;
		if (i >= n)
			break;
		size_t d = i;
		while (i < n && s[i] != ' ' && s[i] != '\t')
			i++;
		if (k == max)
			return max + 1; /* trop de jetons */
		t[k++] = (jeton){s + d, i - d};
	}
	return k;
}

static bool egal(jeton t, const char *s)
{
	return t.n == strlen(s) && !memcmp(t.p, s, t.n);
}

/* Réel fini d'un jeton (forme décimale ou exposant), sans rien d'autre. */
static bool reel(jeton t, double *v)
{
	char b[64];
	if (t.n == 0 || t.n >= sizeof b)
		return false;
	for (size_t i = 0; i < t.n; i++) {
		char c = t.p[i];
		if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E'))
			return false;
	}
	memcpy(b, t.p, t.n);
	b[t.n] = 0;
	char *fin;
	double x = strtod(b, &fin);
	if (fin != b + t.n || !isfinite(x))
		return false;
	*v = x;
	return true;
}

/* Instant « AAAA:JJJ:SSSSS » (ou « AA:JJJ:SSSSS », 1950 à 2049). */
static bool epoque(jeton t, int64_t *u)
{
	size_t ya;
	if (t.n == 14)
		ya = 4;
	else if (t.n == 12)
		ya = 2;
	else
		return false;
	const char *s = t.p;
	if (s[ya] != ':' || s[ya + 4] != ':' || !chiffres(s, ya) || !chiffres(s + ya + 1, 3) ||
	    !chiffres(s + ya + 5, 5))
		return false;
	int32_t a = nombre(s, ya);
	if (ya == 2)
		a += a < 50 ? 2000 : 1900;
	return mh_tro_unix(a, nombre(s + ya + 1, 3), nombre(s + ya + 5, 5), u);
}

static bool site_garde(jeton t, const char *site)
{
	if (!site)
		return true;
	size_t n = strlen(site);
	if (t.n == n && !memcmp(t.p, site, n))
		return true;
	return n >= 4 && t.n >= 4 && (n == 4 || t.n == 4) && !memcmp(t.p, site, 4);
}

typedef struct {
	mh_tro_fichier *f;
	size_t cap_sites, cap_lignes;
	uint32_t dernier;
	bool a_dernier;
} lecteur;

/* Rang du site (ajouté s'il manque) ; -1 si mémoire ou trop de sites. */
static int64_t site_rang(lecteur *L, jeton t)
{
	mh_tro_fichier *f = L->f;
	if (L->a_dernier && egal(t, f->sites[L->dernier].code))
		return L->dernier;
	if (t.n > 9)
		return -1;
	for (size_t i = 0; i < f->nsites; i++)
		if (egal(t, f->sites[i].code)) {
			L->dernier = (uint32_t)i;
			L->a_dernier = true;
			return (int64_t)i;
		}
	if (f->nsites >= MH_TRO_SITES_MAX)
		return -1;
	if (f->nsites == L->cap_sites) {
		size_t cap = L->cap_sites ? L->cap_sites * 2 : 16;
		mh_tro_site *s = realloc(f->sites, cap * sizeof *s);
		if (!s)
			return -1;
		f->sites = s;
		L->cap_sites = cap;
	}
	mh_tro_site *s = &f->sites[f->nsites];
	memset(s, 0, sizeof *s);
	memcpy(s->code, t.p, t.n);
	L->dernier = (uint32_t)f->nsites;
	L->a_dernier = true;
	return (int64_t)f->nsites++;
}

static bool ligne_ajout(lecteur *L, const mh_tro_ligne *l)
{
	mh_tro_fichier *f = L->f;
	if (f->nlignes >= MH_TRO_LIGNES_SOL_MAX)
		return false;
	if (f->nlignes == L->cap_lignes) {
		size_t cap = L->cap_lignes ? L->cap_lignes * 2 : 256, octets;
		if (ckd_mul(&octets, cap, sizeof *l))
			return false;
		mh_tro_ligne *n = realloc(f->lignes, octets);
		if (!n)
			return false;
		f->lignes = n;
		L->cap_lignes = cap;
	}
	f->lignes[f->nlignes++] = *l;
	return true;
}

void mh_tro_liberer(mh_tro_fichier *f)
{
	free(f->sites);
	free(f->lignes);
	memset(f, 0, sizeof *f);
}

#define ERR(...)                                                                                   \
	do {                                                                                       \
		snprintf(err, el, __VA_ARGS__);                                                    \
		goto echec;                                                                        \
	} while (0)

int mh_tro_lire(const char *s, size_t n, const char *site, mh_tro_fichier *f, char *err, size_t el)
{
	memset(f, 0, sizeof *f);
	lecteur L = {.f = f};
	enum { HORS, REF, DESCR, SID, SCOORD, SOL, AUTRE } bloc = HORS;
	char nom_bloc[40] = "";
	bool entete = false, pied = false, a_noms = false, a_unites = false;
	size_t ncol = 0, nunites = 0;
	int c_ztd = -1, c_sig = -1, c_gn = -1, c_ge = -1;
	double unite[MH_TRO_COLONNES_MAX];
	jeton t[MH_TRO_COLONNES_MAX + 8];
	size_t no = 0, i = 0;
	while (i < n) {
		size_t d = i;
		while (i < n && s[i] != '\n')
			i++;
		size_t len = i - d;
		if (i < n)
			i++;
		no++;
		if (len > 0 && s[d + len - 1] == '\r')
			len--;
		const char *ln = s + d;
		if (len > MH_TRO_LIGNE_MAX)
			ERR("ligne %zu trop longue", no);
		for (size_t k = 0; k < len; k++)
			if ((unsigned char)ln[k] < 0x20 && ln[k] != '\t')
				ERR("ligne %zu : caractère de contrôle", no);
		if (pied) {
			if (len == 0)
				continue;
			ERR("ligne %zu : texte après %%=ENDTRO", no);
		}
		if (!entete) {
			if (len == 0)
				continue;
			size_t k = decouper(ln, len, t, 12);
			if (k < 3 || k > 12 || !egal(t[0], "%=TRO"))
				ERR("ce n'est pas un fichier SINEX-TRO (en-tête %%=TRO absent)");
			if (t[1].n >= sizeof f->version || t[1].n == 0)
				ERR("version illisible");
			memcpy(f->version, t[1].p, t[1].n);
			if (t[1].p[0] != '2')
				ERR("SINEX-TRO version %s non pris en charge (2.00 seulement)", f->version);
			if (t[2].n == 3)
				memcpy(f->agence, t[2].p, 3);
			entete = true;
			continue;
		}
		if (len == 0 || ln[0] == '*')
			continue;
		if (ln[0] == '%') {
			if (len >= 8 && !memcmp(ln, "%=ENDTRO", 8)) {
				if (bloc != HORS)
					ERR("ligne %zu : bloc %s non fermé", no, nom_bloc);
				pied = true;
				continue;
			}
			ERR("ligne %zu : ligne %% inattendue", no);
		}
		if (ln[0] == '+') {
			if (bloc != HORS)
				ERR("ligne %zu : bloc ouvert dans le bloc %s", no, nom_bloc);
			size_t k = decouper(ln + 1, len - 1, t, 2);
			if (k != 1 || t[0].n >= sizeof nom_bloc)
				ERR("ligne %zu : titre de bloc illisible", no);
			memcpy(nom_bloc, t[0].p, t[0].n);
			nom_bloc[t[0].n] = 0;
			bloc = !strcmp(nom_bloc, "FILE/REFERENCE")     ? REF
			       : !strcmp(nom_bloc, "TROP/DESCRIPTION") ? DESCR
			       : !strcmp(nom_bloc, "SITE/ID")          ? SID
			       : !strcmp(nom_bloc, "SITE/COORDINATES") ? SCOORD
			       : !strcmp(nom_bloc, "TROP/SOLUTION")    ? SOL
								       : AUTRE;
			if (bloc == SOL && !a_noms)
				ERR("ligne %zu : TROP/SOLUTION avant TROPO PARAMETER NAMES", no);
			if (bloc == SOL && (!a_unites || nunites != ncol))
				ERR("ligne %zu : TROPO PARAMETER UNITS absent ou incomplet", no);
			continue;
		}
		if (ln[0] == '-') {
			size_t k = decouper(ln + 1, len - 1, t, 2);
			if (bloc == HORS || k != 1 || !egal(t[0], nom_bloc))
				ERR("ligne %zu : fin de bloc sans son début", no);
			bloc = HORS;
			continue;
		}
		if (bloc == HORS)
			ERR("ligne %zu : donnée hors d'un bloc", no);
		size_t k = decouper(ln, len, t, MH_TRO_COLONNES_MAX + 4);
		if (bloc == DESCR) {
			if (k >= 4 && egal(t[0], "TROPO") && egal(t[1], "PARAMETER") && egal(t[2], "NAMES")) {
				if (k > MH_TRO_COLONNES_MAX + 3)
					ERR("ligne %zu : trop de paramètres", no);
				ncol = k - 3;
				a_noms = true;
				for (size_t c = 0; c < ncol; c++) {
					jeton x = t[3 + c];
					if (egal(x, "TROTOT") && c_ztd < 0)
						c_ztd = (int)c;
					else if (egal(x, "STDDEV") && c_ztd >= 0 && (int)c == c_ztd + 1)
						c_sig = (int)c;
					else if (egal(x, "TGNTOT") && c_gn < 0)
						c_gn = (int)c;
					else if (egal(x, "TGETOT") && c_ge < 0)
						c_ge = (int)c;
				}
			} else if (k >= 4 && egal(t[0], "TROPO") && egal(t[1], "PARAMETER") && egal(t[2], "UNITS")) {
				if (k > MH_TRO_COLONNES_MAX + 3)
					ERR("ligne %zu : trop d'unités", no);
				nunites = k - 3;
				for (size_t c = 0; c < nunites; c++)
					if (!reel(t[3 + c], &unite[c]) || !(unite[c] > 0))
						ERR("ligne %zu : unité %zu illisible", no, c + 1);
				a_unites = true;
			} else if (k == 4 && egal(t[0], "TROPO") && egal(t[1], "SAMPLING") && egal(t[2], "INTERVAL")) {
				double v;
				if (reel(t[3], &v) && v >= 0 && v <= 86400 * 31)
					f->echantillon_s = (int32_t)v;
			} else if (k == 3 && egal(t[0], "TIME") && egal(t[1], "SYSTEM")) {
				f->temps_gnss = egal(t[2], "G");
			}
		} else if (bloc == SCOORD) {
			if (k >= 9 && site_garde(t[0], site)) {
				double x, y, z;
				if (reel(t[6], &x) && reel(t[7], &y) && reel(t[8], &z) && x != MH_TRO_INDEFINI) {
					int64_t r = site_rang(&L, t[0]);
					if (r < 0)
						ERR("ligne %zu : trop de sites (ou mémoire)", no);
					f->sites[r].a_xyz = true;
					f->sites[r].xyz[0] = x;
					f->sites[r].xyz[1] = y;
					f->sites[r].xyz[2] = z;
				}
			}
		} else if (bloc == SID) {
			if (k >= 1 && t[0].n <= 9 && site_garde(t[0], site) && site_rang(&L, t[0]) < 0)
				ERR("ligne %zu : trop de sites (ou mémoire)", no);
		} else if (bloc == SOL) {
			if (k < 2 || !site_garde(t[0], site))
				continue;
			mh_tro_ligne l = {0};
			bool ok = k == 2 + ncol && t[0].n <= 9 && epoque(t[1], &l.t);
			double v[MH_TRO_COLONNES_MAX];
			for (size_t c = 0; ok && c < ncol; c++)
				ok = reel(t[2 + c], &v[c]);
			if (!ok) {
				f->rejetees++;
				continue;
			}
			if (f->temps_gnss)
				l.t -= TRO_GPS_UTC_S;
#define PRENDRE(col, a, x)                                                                         \
	if ((col) >= 0 && v[(col)] != MH_TRO_INDEFINI) {                                           \
		l.a = true;                                                                        \
		l.x = v[(col)] / unite[(col)];                                                     \
	}
			PRENDRE(c_ztd, a_ztd, ztd)
			PRENDRE(c_sig, a_sigma, sigma)
			PRENDRE(c_gn, a_gn, gn)
			PRENDRE(c_ge, a_ge, ge)
#undef PRENDRE
			int64_t r = site_rang(&L, t[0]);
			if (r < 0)
				ERR("ligne %zu : trop de sites (ou mémoire)", no);
			l.site = (uint32_t)r;
			if (!ligne_ajout(&L, &l))
				ERR("ligne %zu : trop de lignes (ou mémoire)", no);
		}
	}
	if (!entete)
		ERR("fichier vide");
	if (!pied)
		ERR("fichier tronqué (%%=ENDTRO absent)");
	if (!a_noms)
		ERR("TROPO PARAMETER NAMES absent");
	return 0;
echec:
	mh_tro_liberer(f);
	return -1;
}
