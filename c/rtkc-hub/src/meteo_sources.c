/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Socle des sources météo (partie pure). Voir meteo_sources.h.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "meteo_http.h"
#include "meteo_sources.h"

#include "mh_common.h"

/* ---- Registre ---------------------------------------------------------------------------------
 * UNE ligne par module. Un symbole faible : le module dont le fichier n'est pas lié n'apparaît pas. */
#define MH_METEO_MODULES(X) X(openmeteo) X(meteofrance) X(essai)
#define DECL(n) extern const mh_meteo_module mh_meteo_mod_##n __attribute__((weak));
MH_METEO_MODULES(DECL)
#undef DECL

static const mh_meteo_module *g_registre[MH_METEO_MODULES_MAX];
static size_t g_nregistre;
static pthread_once_t g_une_fois = PTHREAD_ONCE_INIT;

static void registre_construire(void)
{
#define AJOUTER(n)                                                                                                     \
	if (&mh_meteo_mod_##n != nullptr && g_nregistre < MH_METEO_MODULES_MAX)                                        \
		g_registre[g_nregistre++] = &mh_meteo_mod_##n;
	MH_METEO_MODULES(AJOUTER)
#undef AJOUTER
}

const mh_meteo_module *const *mh_meteo_registre(size_t *n)
{
	(void)pthread_once(&g_une_fois, registre_construire);
	*n = g_nregistre;
	return g_registre;
}

int mh_meteo_module_rang(const char *id)
{
	size_t n;
	const mh_meteo_module *const *r = mh_meteo_registre(&n);
	for (size_t i = 0; id && i < n; i++)
		if (!strcmp(r[i]->id, id))
			return (int)i;
	return -1;
}

const mh_meteo_module *mh_meteo_module_trouver(const char *id)
{
	int k = mh_meteo_module_rang(id);
	size_t n;
	return k < 0 ? nullptr : mh_meteo_registre(&n)[k];
}

/* ---- Grille ------------------------------------------------------------------------------------ */

bool mh_meteo_cellule_de(double lat, double lon, int pas_cd, mh_meteo_cellule *c)
{
	if (pas_cd < MH_METEO_GRILLE_CD_MIN || pas_cd > MH_METEO_GRILLE_CD_MAX || !isfinite(lat) || !isfinite(lon) ||
	    fabs(lat) > 90.0 || fabs(lon) > 360.0)
		return false;
	if (lon > 180.0)
		lon -= 360.0;
	if (lon < -180.0)
		lon += 360.0;
	int64_t p = pas_cd;
	int64_t il = llround(lat * 100.0 / (double)p), io = llround(lon * 100.0 / (double)p);
	while (il * p > 9000)
		il--;
	while (il * p < -9000)
		il++;
	while (io * p > 18000)
		io--;
	while (io * p < -18000)
		io++;
	*c = (mh_meteo_cellule){.lat_cd = (int32_t)(il * p), .lon_cd = (int32_t)(io * p), .pas_cd = pas_cd};
	return true;
}

void mh_meteo_cd_texte(int32_t cd, char out[16])
{
	int64_t a = cd < 0 ? -(int64_t)cd : cd;
	snprintf(out, 16, "%s%lld.%02lld", cd < 0 ? "-" : "", (long long)(a / 100), (long long)(a % 100));
}

bool mh_meteo_cellule_egale(const mh_meteo_cellule *a, const mh_meteo_cellule *b)
{
	return a->lat_cd == b->lat_cd && a->lon_cd == b->lon_cd && a->pas_cd == b->pas_cd;
}

/* ---- Gabarit d'adresse -------------------------------------------------------------------------- */

static bool nom_secret(const char *nom, size_t n)
{
	static const char *const mots[] = {"key", "token", "secret", "pass", "auth", "sig", "cred", "bearer"};
	char b[64];
	size_t k = n < sizeof b - 1 ? n : sizeof b - 1;
	for (size_t i = 0; i < k; i++)
		b[i] = (char)tolower((unsigned char)nom[i]);
	b[k] = 0;
	for (size_t i = 0; i < sizeof mots / sizeof *mots; i++)
		if (strstr(b, mots[i]))
			return true;
	return false;
}

bool mh_meteo_gabarit_ok(const char *g, char *err, size_t el)
{
#define REFUS(m)                                                                                                       \
	do {                                                                                                           \
		if (err && el)                                                                                         \
			snprintf(err, el, "%s", m);                                                                    \
		return false;                                                                                          \
	} while (0)
	size_t n = g ? strlen(g) : 0;
	if (n == 0 || n > 1024)
		REFUS("adresse : de 1 à 1 024 caractères");
	int nlat = 0, nlon = 0, nd6 = 0;
	for (size_t i = 0; i < n; i++) {
		if (g[i] == '{') {
			if (!strncmp(g + i, "{lat}", 5)) {
				nlat++;
				i += 4;
			} else if (!strncmp(g + i, "{lon}", 5)) {
				nlon++;
				i += 4;
			} else if (!strncmp(g + i, "{date6}", 7)) {
				nd6++;
				i += 6;
			} else {
				REFUS("adresse : seules les accolades {lat}, {lon} et {date6} sont permises");
			}
		} else if (g[i] == '}') {
			REFUS("adresse : seules les accolades {lat}, {lon} et {date6} sont permises");
		}
	}
	if (nd6 > 1)
		REFUS("adresse : {date6} une seule fois");
	/* {lat} et {lon} vont ensemble ; un gabarit sans position est permis seulement s'il a {date6} (une
	 * requête partagée par toutes les cellules : rien de la position ne part) */
	if ((nlat == 0) != (nlon == 0))
		REFUS("adresse : {lat} et {lon} vont ensemble (la position envoyée est celle de la cellule)");
	if (nlat == 0 && nd6 == 0)
		REFUS("adresse : {lat} et {lon} sont tous deux nécessaires (la position envoyée est celle de la cellule)");
	char test[1100];
	mh_meteo_cellule z = {-9000, -18000, MH_METEO_GRILLE_CD_DEFAUT}; /* les valeurs les plus longues : l'adresse remplie reste acceptable */
	if (mh_meteo_gabarit_remplir_t(g, &z, 1797206400, test, sizeof test) != 0 || !mh_meteo_url_ok(test))
		REFUS("adresse : http:// ou https:// complète, sans identifiants ni fragment, 1 024 caractères au plus");
	const char *q = strchr(test, '?');
	while (q) {
		const char *nom = q + 1, *fin = nom;
		while (*fin && *fin != '=' && *fin != '&')
			fin++;
		if (nom_secret(nom, (size_t)(fin - nom)))
			REFUS("adresse : un paramètre ressemble à une clé ou un jeton ; la clé se donne par un fichier de "
			      "secrets, jamais dans l'adresse");
		q = strchr(fin, '&');
	}
	return true;
#undef REFUS
}

/* « AAAA-MM-JJTHH:MM:00Z » de « maintenant moins 720 s » arrondi à un multiple de 6 minutes (retard de
 * publication SUPPOSÉ, non vérifié : voir docs/guides/meteo-france.md). */
static void date6_texte(int64_t maintenant, char out[24])
{
	int64_t t = maintenant - MH_METEO_DATE6_RETARD_S;
	t -= t % 360 + (t % 360 < 0 ? 360 : 0);
	time_t tt = (time_t)t;
	struct tm tm;
	if (!gmtime_r(&tt, &tm)) {
		out[0] = 0;
		return;
	}
	char tmp[64];
	int k = snprintf(tmp, sizeof tmp, "%04d-%02d-%02dT%02d:%02d:00Z", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			 tm.tm_hour, tm.tm_min);
	if (k != 20) { /* « AAAA-MM-JJTHH:MM:00Z » : toute autre longueur (année hors 0000-9999) est refusée */
		out[0] = 0;
		return;
	}
	memcpy(out, tmp, 21);
}

bool mh_meteo_gabarit_partage(const char *g)
{
	return g && strstr(g, "{date6}") && !strstr(g, "{lat}") && !strstr(g, "{lon}");
}

int mh_meteo_gabarit_remplir_t(const char *g, const mh_meteo_cellule *c, int64_t maintenant, char *out, size_t n)
{
	char la[16], lo[16], d6[24];
	mh_meteo_cd_texte(c->lat_cd, la);
	mh_meteo_cd_texte(c->lon_cd, lo);
	date6_texte(maintenant, d6);
	size_t k = 0;
	for (size_t i = 0; g[i]; i++) {
		const char *ins = nullptr;
		size_t sauter = 0;
		if (!strncmp(g + i, "{lat}", 5)) {
			ins = la;
			sauter = 4;
		} else if (!strncmp(g + i, "{lon}", 5)) {
			ins = lo;
			sauter = 4;
		} else if (!strncmp(g + i, "{date6}", 7)) {
			if (maintenant < 0 || !d6[0])
				return -1; /* sans instant : pas d'adresse */
			ins = d6;
			sauter = 6;
		}
		if (ins) {
			size_t l = strlen(ins);
			if (k + l + 1 > n)
				return -1;
			memcpy(out + k, ins, l);
			k += l;
			i += sauter;
		} else {
			if (k + 2 > n)
				return -1;
			out[k++] = g[i];
		}
	}
	out[k] = 0;
	return 0;
}

int mh_meteo_gabarit_remplir(const char *g, const mh_meteo_cellule *c, char *out, size_t n)
{
	return mh_meteo_gabarit_remplir_t(g, c, -1, out, n);
}

/* ---- Clé d'API ------------------------------------------------------------------------------------ */

bool mh_meteo_chemin_ok(const char *p)
{
	size_t n = p ? strlen(p) : 0;
	if (n == 0 || n > 512 || p[0] != '/')
		return false;
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)p[i] <= ' ' || (unsigned char)p[i] >= 0x7f)
			return false;
	for (const char *d = p; (d = strstr(d, "..")) != nullptr; d += 2)
		if ((d == p || d[-1] == '/') && (d[2] == '/' || d[2] == 0))
			return false;
	return true;
}

static bool cle_valeur_ok(const char *v, size_t n)
{
	if (n < MH_CLE_LONG_MIN || n > MH_CLE_LONG_MAX)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = v[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
		      c == '~' || c == '+' || c == '/' || c == '=' || c == '-'))
			return false;
	}
	return true;
}

int mh_meteo_cle_lire(const char *fichier, const char *nom, char *out, size_t n)
{
	if (n)
		out[0] = 0;
	if (!mh_meteo_chemin_ok(fichier) || n < MH_CLE_LONG_MAX + 1)
		return -1;
	int fd = open(fichier, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	struct stat st;
	char buf[4097];
	ssize_t r = -1;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= 4096) {
		size_t k = 0;
		for (;;) {
			r = read(fd, buf + k, 4096 - k + 1);
			if (r <= 0)
				break;
			k += (size_t)r;
			if (k > 4096) {
				r = -1;
				break;
			}
		}
		if (r == 0)
			r = (ssize_t)k;
		buf[r > 0 ? r : 0] = 0;
	}
	close(fd);
	if (r <= 0 || memchr(buf, 0, (size_t)r))
		return -1;
	size_t nn = nom ? strlen(nom) : 0;
	char *sv = nullptr;
	for (char *l = strtok_r(buf, "\n", &sv); l; l = strtok_r(nullptr, "\n", &sv)) {
		size_t len = strlen(l);
		while (len && (l[len - 1] == '\r' || l[len - 1] == ' ' || l[len - 1] == '\t'))
			l[--len] = 0;
		if (!len || l[0] == '#')
			continue;
		const char *v = l;
		if (nn) {
			if (strncmp(l, nom, nn) || l[nn] != '=')
				continue;
			v = l + nn + 1;
			len -= nn + 1;
			if (len >= 2 && (v[0] == '"' || v[0] == '\'') && v[len - 1] == v[0]) {
				v++;
				len -= 2;
			}
		}
		if (!cle_valeur_ok(v, len))
			return -1;
		memcpy(out, v, len);
		out[len] = 0;
		return 0;
	}
	return -1;
}

int mh_meteo_url_avec_cle(const char *url, const char *param, const char *cle, char *out, size_t n)
{
	size_t pl = param ? strlen(param) : 0;
	if (!url || !cle || pl == 0 || pl > 64)
		return -1;
	for (size_t i = 0; i < pl; i++)
		if (!isalnum((unsigned char)param[i]) && param[i] != '_' && param[i] != '-')
			return -1;
	int w = snprintf(out, n, "%s%c%s=", url, strchr(url, '?') ? '&' : '?', param);
	if (w < 0 || (size_t)w >= n)
		return -1;
	size_t k = (size_t)w;
	for (const char *c = cle; *c; c++) {
		unsigned char u = (unsigned char)*c;
		bool sur = isalnum(u) || u == '.' || u == '_' || u == '~' || u == '-';
		if (k + (sur ? 1 : 3) + 1 > n)
			return -1;
		if (sur)
			out[k++] = (char)u;
		else
			k += (size_t)snprintf(out + k, 4, "%%%02X", u);
	}
	out[k] = 0;
	return 0;
}

/* ---- Contrôles communs --------------------------------------------------------------------------- */

bool mh_meteo_bornes_ok(const mh_meteo_obs *o, char *err, size_t el)
{
	const char *m = nullptr;
	if (o->a_p && !(o->p_hpa >= MH_METEO_P_MIN && o->p_hpa <= MH_METEO_P_MAX))
		m = "pression hors bornes (300 à 1 100 hPa)";
	else if (o->a_t && !(o->t_c >= MH_METEO_T_MIN && o->t_c <= MH_METEO_T_MAX))
		m = "température hors bornes (-90 à 60 °C)";
	else if (o->a_rh && !(o->rh_pct >= MH_METEO_H_MIN && o->rh_pct <= MH_METEO_H_MAX))
		m = "humidité hors bornes (0 à 100 %)";
	if (m && err && el)
		snprintf(err, el, "%s", m);
	return m == nullptr;
}

static int64_t jours_depuis_1970(int y, int m, int d)
{
	/* calendrier grégorien proleptique (algorithme des jours civils) */
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	int64_t yoe = y - era * 400;
	int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static bool deux(const char *s, int *v)
{
	if (!isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1]))
		return false;
	*v = (s[0] - '0') * 10 + (s[1] - '0');
	return true;
}

bool mh_meteo_temps_iso(const char *s, size_t n, int64_t *t)
{
	if (!s || n < 16 || n > 20)
		return false;
	int y = 0, mo, d, h, mi, se = 0, a, b;
	for (int i = 0; i < 4; i++) {
		if (!isdigit((unsigned char)s[i]))
			return false;
		y = y * 10 + (s[i] - '0');
	}
	if (s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || !deux(s + 5, &mo) || !deux(s + 8, &d) ||
	    !deux(s + 11, &h) || !deux(s + 14, &mi))
		return false;
	size_t k = 16;
	if (k < n && s[k] == ':') {
		if (k + 3 > n || !deux(s + k + 1, &se))
			return false;
		k += 3;
	}
	if (k < n && s[k] == 'Z')
		k++;
	if (k != n)
		return false;
	static const int jm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	a = (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 1 : 0;
	b = mo >= 1 && mo <= 12 ? jm[mo - 1] + (mo == 2 ? a : 0) : 0;
	if (y < 2000 || y > 2100 || mo < 1 || mo > 12 || d < 1 || d > b || h > 23 || mi > 59 || se > 59)
		return false;
	*t = jours_depuis_1970(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
	return true;
}

bool mh_meteo_saut(double p_avant, int64_t t_avant, double p, int64_t t)
{
	if (t <= t_avant)
		return false;
	double h = (double)(t - t_avant) / 3600.0;
	if (h > 3.0)
		return false; /* trop loin dans le temps pour juger : pas de verdict */
	if (h < 1.0)
		h = 1.0;
	return fabs(p - p_avant) > MH_METEO_SAUT_HPA_H * h;
}

/* ---- Réglages ------------------------------------------------------------------------------------- */

void mh_meteo_reglage_module_defaut(mh_meteo_reglage_module *m)
{
	*m = (mh_meteo_reglage_module){.cle_mode = MH_CLE_AUCUNE,
				       .par_min = MH_METEO_DEBIT_DEFAUT,
				       .quota_jour = MH_METEO_QUOTA_DEFAUT};
}

static bool hote_local(const char *hote)
{
	return hote && !strcmp(hote, MH_METEO_LOCAL_HOTE);
}

/* Adresse du serveur inclus : celle d'origine, à l'identique. Un autre paramètre peut lui faire lire d'autres
 * fichiers chez son hébergeur (sans « elevation=nan », un fichier de relief par degré de latitude). */
static bool url_locale(const char *url)
{
	return !strcmp(url, MH_METEO_LOCAL_URL);
}

bool mh_meteo_module_local(const mh_meteo_reglage *g, int rang)
{
	return rang >= 0 && rang == mh_meteo_module_rang(MH_METEO_LOCAL_MODULE) && url_locale(g->m[rang].url);
}

bool mh_meteo_source_locale(const mh_meteo_reglage *g)
{
	return g->module[0] && mh_meteo_module_local(g, mh_meteo_module_rang(g->module));
}

uint32_t mh_meteo_delai(const mh_meteo_reglage *g, int rang)
{
	return mh_meteo_module_local(g, rang) ? MH_METEO_LOCAL_DELAI_S : g->delai_s;
}

uint32_t mh_meteo_par_min(const mh_meteo_reglage *g, int rang)
{
	return mh_meteo_module_local(g, rang) ? MH_METEO_LOCAL_PAR_MIN : g->m[rang].par_min;
}

uint32_t mh_meteo_quota_jour(const mh_meteo_reglage *g, int rang)
{
	return mh_meteo_module_local(g, rang) ? MH_METEO_LOCAL_QUOTA : g->m[rang].quota_jour;
}

void mh_meteo_reglage_completer(mh_meteo_reglage *g)
{
	int rang = mh_meteo_module_rang(MH_METEO_LOCAL_MODULE);
	if (rang < 0)
		return;
	char *url = g->m[rang].url;
	if (!url[0] || !strcmp(url, MH_METEO_LOCAL_URL_AVANT))
		snprintf(url, sizeof g->m[rang].url, "%s", MH_METEO_LOCAL_URL);
}

void mh_meteo_reglage_defaut(mh_meteo_reglage *g)
{
	*g = (mh_meteo_reglage){.actif = false,
				.grille_cd = MH_METEO_GRILLE_CD_DEFAUT,
				.refresh_s = 3600,
				.age_max_s = 10800,
				.conservation_j = 31,
				.delai_s = 20,
				.alerte_pct = 80};
	for (size_t i = 0; i < MH_METEO_MODULES_MAX; i++)
		mh_meteo_reglage_module_defaut(&g->m[i]);
	mh_meteo_reglage_completer(g);
}

static bool jeton_ok(const char *s, size_t max, bool tiret)
{
	size_t n = strlen(s);
	if (n == 0 || n > max)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!isalnum((unsigned char)s[i]) && s[i] != '_' && !(tiret && s[i] == '-'))
			return false;
	return true;
}

bool mh_meteo_reglage_module_ok(const mh_meteo_reglage_module *m, char *err, size_t el)
{
#define REFUS(t)                                                                                                       \
	do {                                                                                                           \
		if (err && el)                                                                                         \
			snprintf(err, el, "%s", t);                                                                    \
		return false;                                                                                          \
	} while (0)
	if (m->url[0] && !mh_meteo_gabarit_ok(m->url, err, el))
		return false;
	if (m->cle_fichier[0] && !mh_meteo_chemin_ok(m->cle_fichier))
		REFUS("fichier de clé : chemin absolu, sans espace ni « .. », 512 caractères au plus");
	if (m->cle_nom[0] && !jeton_ok(m->cle_nom, 64, false))
		REFUS("nom de la variable du fichier de clé : lettres, chiffres et _ , 64 au plus");
	if (m->cle_mode != MH_CLE_AUCUNE && m->cle_mode != MH_CLE_ENTETE && m->cle_mode != MH_CLE_PARAMETRE)
		REFUS("mode d'envoi de la clé : none, header ou param");
	if (m->cle_mode != MH_CLE_AUCUNE) {
		if (!m->cle_fichier[0])
			REFUS("mode d'envoi de la clé réglé sans fichier de clé");
		if (!jeton_ok(m->cle_champ, 64, true))
			REFUS("nom de l'en-tête ou du paramètre de la clé : lettres, chiffres, - et _ , 64 au plus");
	}
	if (m->cle_mode != MH_CLE_ENTETE && m->cle_prefixe[0])
		REFUS("préfixe de la clé : seulement pour l'envoi par en-tête");
	for (const char *p = m->cle_prefixe; *p; p++)
		if ((unsigned char)*p < ' ' || (unsigned char)*p >= 0x7f)
			REFUS("préfixe de la clé : ASCII imprimable");
	if (m->par_min < 1 || m->par_min > MH_METEO_PAR_MIN_MAX)
		REFUS("débit : de 1 à 600 requêtes par minute");
	if (m->quota_jour < 1 || m->quota_jour > MH_METEO_QUOTA_MAX)
		REFUS("quota : de 1 à 1 000 000 requêtes par jour");
	if (m->exec_age_max_s != 0 && (m->exec_age_max_s < MH_METEO_EXEC_AGE_MIN || m->exec_age_max_s > MH_METEO_EXEC_AGE_MAX))
		REFUS("âge maximal de l'exécution du modèle : 0 (automatique) ou de 30 minutes à 14 jours");
	return true;
#undef REFUS
}

bool mh_meteo_reglage_ok(const mh_meteo_reglage *g, char *err, size_t el)
{
#define REFUS(t)                                                                                                       \
	do {                                                                                                           \
		if (err && el)                                                                                         \
			snprintf(err, el, "%s", t);                                                                    \
		return false;                                                                                          \
	} while (0)
	if (g->grille_cd < MH_METEO_GRILLE_CD_MIN || g->grille_cd > MH_METEO_GRILLE_CD_MAX)
		REFUS("grille : de 0,01° à 1°");
	if (g->refresh_s < 900 || g->refresh_s > 86400)
		REFUS("rafraîchissement : de 15 minutes à 24 heures");
	if (g->age_max_s < 1800 || g->age_max_s > 86400)
		REFUS("âge maximal : de 30 minutes à 24 heures");
	if (g->age_max_s < g->refresh_s)
		REFUS("l’âge maximal doit couvrir au moins un intervalle de rafraîchissement");
	if (g->conservation_j < 1 || g->conservation_j > 365)
		REFUS("conservation : de 1 à 365 jours");
	if (g->delai_s < 5 || g->delai_s > 60)
		REFUS("délai : de 5 à 60 secondes");
	if (g->alerte_pct < 1 || g->alerte_pct > 100)
		REFUS("alerte de quota : de 1 à 100 %");
	if (g->module[0] && mh_meteo_module_rang(g->module) < 0)
		REFUS("module inconnu de ce hub");
	for (size_t i = 0; i < MH_METEO_MODULES_MAX; i++)
		if (!mh_meteo_reglage_module_ok(&g->m[i], err, el))
			return false;
	size_t nreg;
	const mh_meteo_module *const *reg = mh_meteo_registre(&nreg);
	for (size_t i = 0; i < nreg && i < MH_METEO_MODULES_MAX; i++) {
		if (!g->m[i].exec_lire)
			continue;
		if (!reg[i]->exec_adresse || !reg[i]->exec_analyser)
			REFUS("lecture de l'exécution du modèle : ce module ne la propose pas");
		char u[1200], mo[80];
		if (g->m[i].url[0] && !reg[i]->exec_adresse(g->m[i].url, u, sizeof u, mo, sizeof mo, err, el))
			return false;
	}
	if (g->actif && g->module[0] && !g->m[mh_meteo_module_rang(g->module)].url[0])
		REFUS("adresse : à donner avant d'allumer ce module");
	return true;
#undef REFUS
}

static const char *const NOMS_MODE[] = {"none", "header", "param"};

/* Lecture d'un entier JSON dans [lo, hi] ; faux si absent ou hors bornes. */
static bool lire_u32(const json_t *o, const char *k, uint32_t lo, uint32_t hi, uint32_t *out)
{
	const json_t *v = json_object_get(o, k);
	if (!json_is_integer(v))
		return false;
	json_int_t x = json_integer_value(v);
	if (x < (json_int_t)lo || x > (json_int_t)hi)
		return false;
	*out = (uint32_t)x;
	return true;
}

static bool lire_chaine(const json_t *o, const char *k, char *out, size_t n)
{
	const json_t *v = json_object_get(o, k);
	if (!json_is_string(v) || json_string_length(v) >= n || strlen(json_string_value(v)) != json_string_length(v))
		return false;
	snprintf(out, n, "%s", json_string_value(v));
	return true;
}

static bool cles_connues(const json_t *o, const char *const *noms, size_t n)
{
	const char *k;
	json_t *v;
	json_object_foreach((json_t *)o, k, v)
	{
		bool ok = false;
		for (size_t i = 0; i < n && !ok; i++)
			ok = !strcmp(k, noms[i]);
		if (!ok)
			return false;
	}
	return true;
}

static bool module_de_json(const json_t *o, mh_meteo_reglage_module *m)
{
	static const char *const noms[] = {"url", "key_file", "key_name", "key_mode", "key_field", "key_prefix",
					   "rate_per_min", "daily_quota", "local_run_check", "max_run_age_s"};
	if (!json_is_object(o) || !cles_connues(o, noms, sizeof noms / sizeof *noms))
		return false;
	mh_meteo_reglage_module_defaut(m);
	char mode[16];
	if (!lire_chaine(o, "url", m->url, sizeof m->url) || !lire_chaine(o, "key_file", m->cle_fichier, sizeof m->cle_fichier) ||
	    !lire_chaine(o, "key_name", m->cle_nom, sizeof m->cle_nom) || !lire_chaine(o, "key_mode", mode, sizeof mode) ||
	    !lire_chaine(o, "key_field", m->cle_champ, sizeof m->cle_champ) ||
	    !lire_chaine(o, "key_prefix", m->cle_prefixe, sizeof m->cle_prefixe) ||
	    !lire_u32(o, "rate_per_min", 1, MH_METEO_PAR_MIN_MAX, &m->par_min) ||
	    !lire_u32(o, "daily_quota", 1, MH_METEO_QUOTA_MAX, &m->quota_jour))
		return false;
	/* lecture de l'exécution (18/12/2026) : facultatif dans un réglage d'avant (éteint), sinon strict */
	const json_t *ex = json_object_get(o, "local_run_check");
	if (ex || json_object_get(o, "max_run_age_s")) {
		if (!json_is_boolean(ex) || !lire_u32(o, "max_run_age_s", 0, MH_METEO_EXEC_AGE_MAX, &m->exec_age_max_s))
			return false;
		m->exec_lire = json_is_true(ex);
	}
	bool trouve = false;
	for (int i = 0; i < 3; i++)
		if (!strcmp(mode, NOMS_MODE[i])) {
			m->cle_mode = (mh_cle_mode)i;
			trouve = true;
		}
	return trouve && mh_meteo_reglage_module_ok(m, nullptr, 0);
}

bool mh_meteo_reglage_de_json(const json_t *j, mh_meteo_reglage *g)
{
	mh_meteo_reglage_defaut(g);
	if (!j)
		return true;
	static const char *const noms[] = {"enabled",        "active_modules", "grid_deg",       "refresh_s",
					   "max_age_s",      "retention_days", "timeout_s",      "quota_alert_pct",
					   "modules"};
	if (!json_is_object(j) || !cles_connues(j, noms, sizeof noms / sizeof *noms))
		goto mauvais;
	const json_t *e = json_object_get(j, "enabled"), *a = json_object_get(j, "active_modules"),
		     *gd = json_object_get(j, "grid_deg"), *mo = json_object_get(j, "modules");
	if (!json_is_boolean(e) || !json_is_array(a) || json_array_size(a) > MH_METEO_ACTIFS_MAX || !json_is_real(gd) ||
	    !json_is_object(mo))
		goto mauvais;
	g->actif = json_is_true(e);
	if (json_array_size(a) == 1) {
		const json_t *s = json_array_get(a, 0);
		if (!json_is_string(s) || json_string_length(s) > MH_METEO_ID_MAX)
			goto mauvais;
		snprintf(g->module, sizeof g->module, "%s", json_string_value(s));
	}
	double cd = json_real_value(gd) * 100.0;
	if (!isfinite(cd) || fabs(cd - round(cd)) > 1e-6 || llround(cd) < MH_METEO_GRILLE_CD_MIN ||
	    llround(cd) > MH_METEO_GRILLE_CD_MAX)
		goto mauvais;
	g->grille_cd = (int32_t)llround(cd);
	if (!lire_u32(j, "refresh_s", 900, 86400, &g->refresh_s) || !lire_u32(j, "max_age_s", 1800, 86400, &g->age_max_s) ||
	    !lire_u32(j, "retention_days", 1, 365, &g->conservation_j) || !lire_u32(j, "timeout_s", 5, 60, &g->delai_s) ||
	    !lire_u32(j, "quota_alert_pct", 1, 100, &g->alerte_pct))
		goto mauvais;
	size_t n;
	int inclus = mh_meteo_module_rang(MH_METEO_LOCAL_MODULE);
	if (inclus >= 0)
		g->m[inclus].url[0] = 0; /* l'adresse gardée, ou aucune ; complétée après les contrôles */
	const mh_meteo_module *const *reg = mh_meteo_registre(&n);
	for (size_t i = 0; i < n; i++) {
		const json_t *m = json_object_get(mo, reg[i]->id);
		if (m && !module_de_json(m, &g->m[i]))
			goto mauvais;
	}
	if (g->module[0] && mh_meteo_module_rang(g->module) < 0)
		goto mauvais;
	/* Compatibilité des anciens enregistrements. Les nouvelles écritures
	 * passent directement par mh_meteo_reglage_ok. */
	if (g->age_max_s < g->refresh_s)
		g->age_max_s = g->refresh_s;
	if (mh_meteo_reglage_ok(g, nullptr, 0)) {
		mh_meteo_reglage_completer(g); /* l'adresse seulement, jamais l'interrupteur */
		return true;
	}
mauvais:
	mh_meteo_reglage_defaut(g);
	return false;
}

json_t *mh_meteo_reglage_vers_json(const mh_meteo_reglage *g, const json_t *ancien)
{
	json_t *mods = json_object();
	const json_t *am = ancien ? json_object_get(ancien, "modules") : nullptr;
	if (mods && json_is_object(am)) {
		/* modules d'un autre binaire : repris tels quels */
		const char *k;
		json_t *v;
		json_object_foreach((json_t *)am, k, v) if (mh_meteo_module_rang(k) < 0) (void)json_object_set(mods, k, v);
	}
	size_t n;
	const mh_meteo_module *const *reg = mh_meteo_registre(&n);
	for (size_t i = 0; mods && i < n; i++) {
		const mh_meteo_reglage_module *m = &g->m[i];
		json_t *o = json_pack("{s:s, s:s, s:s, s:s, s:s, s:s, s:I, s:I, s:b, s:I}", "url", m->url, "key_file",
				      m->cle_fichier, "key_name", m->cle_nom, "key_mode", NOMS_MODE[m->cle_mode], "key_field",
				      m->cle_champ, "key_prefix", m->cle_prefixe, "rate_per_min", (json_int_t)m->par_min,
				      "daily_quota", (json_int_t)m->quota_jour, "local_run_check", m->exec_lire, "max_run_age_s",
				      (json_int_t)m->exec_age_max_s);
		if (!o || json_object_set_new(mods, reg[i]->id, o) != 0) {
			json_decref(mods);
			return nullptr;
		}
	}
	json_t *act = json_array();
	if (act && g->module[0])
		(void)json_array_append_new(act, json_string(g->module));
	json_t *doc = mods && act ? json_pack("{s:b, s:o, s:f, s:I, s:I, s:I, s:I, s:I, s:o}", "enabled", g->actif,
					      "active_modules", act, "grid_deg", (double)g->grille_cd / 100.0, "refresh_s",
					      (json_int_t)g->refresh_s, "max_age_s", (json_int_t)g->age_max_s,
					      "retention_days", (json_int_t)g->conservation_j, "timeout_s", (json_int_t)g->delai_s,
					      "quota_alert_pct", (json_int_t)g->alerte_pct, "modules", mods)
				  : nullptr;
	if (!doc) {
		json_decref(mods);
		json_decref(act);
	}
	return doc;
}

/* ---- Limites et compteur ----------------------------------------------------------------------- */

static void roule_jour(mh_meteo_etat *e, int64_t now)
{
	int64_t j = now / 86400;
	if (j != e->jour) {
		e->jour = j;
		e->appels_jour = 0;
		e->refus_jour = 0;
	}
}

int64_t mh_meteo_remise_a_zero_s(int64_t now)
{
	return 86400 - ((now % 86400) + 86400) % 86400;
}

mh_meteo_decision mh_meteo_peut_appeler(mh_meteo_etat *e, const mh_meteo_limites *l, int64_t now, int64_t *dans_s)
{
	int64_t d = 0;
	mh_meteo_decision r = MH_METEO_PEUT;
	roule_jour(e, now);
	(void)mh_meteo_limite_borner(e, now); /* une pause ne dépasse jamais 24 h à partir de maintenant */
	int64_t pas = (60 + (int64_t)l->par_min - 1) / (int64_t)l->par_min;
	if (e->suspendue) {
		r = MH_METEO_SUSPENDUE;
	} else if (e->appels_jour >= l->quota_jour) {
		r = MH_METEO_QUOTA;
		d = mh_meteo_remise_a_zero_s(now);
	} else if (mh_meteo_limite_active(e, l->hote, now)) {
		r = MH_METEO_LIMITE;
		d = e->limite_jusqu - now; /* 86 400 au plus : bornée juste au-dessus */
	} else if (now < e->attente_jusqu) {
		r = MH_METEO_ATTENTE_ECHEC;
		d = e->attente_jusqu - now; /* 86 400 au plus : bornée juste au-dessus */
	} else if (e->dernier_appel && (now < e->dernier_appel || now - e->dernier_appel < pas)) {
		r = MH_METEO_ATTENTE_DEBIT;
		d = now < e->dernier_appel ? pas : pas - (now - e->dernier_appel);
	}
	if (dans_s)
		*dans_s = d;
	return r;
}

void mh_meteo_note_appel(mh_meteo_etat *e, int64_t now)
{
	roule_jour(e, now);
	if (e->appels_jour < UINT32_MAX)
		e->appels_jour++;
	e->dernier_appel = now;
}

static void motif(mh_meteo_etat *e, const char *m)
{
	snprintf(e->motif, sizeof e->motif, "%s", m);
}

static int64_t echec(mh_meteo_etat *e, int64_t now, int retry_after, bool local)
{
	if (e->echecs < UINT32_MAX)
		e->echecs++;
	e->attente_s = e->attente_s <= 0 ? 60 : (e->attente_s >= 1800 ? 3600 : e->attente_s * 2);
	if (local && e->attente_s > MH_METEO_LOCAL_ATTENTE_MAX_S)
		e->attente_s = MH_METEO_LOCAL_ATTENTE_MAX_S;
	int64_t a = retry_after > 86400 ? 86400 : retry_after > 0 ? retry_after : e->attente_s;
	e->attente_jusqu = now + a;
	return a;
}

static bool meme_hote(const char *a, const char *b)
{
	return !a || !b || !*a || !*b || !strcmp(a, b); /* hôte inconnu d'un côté : on ne distingue pas */
}

bool mh_meteo_limite_active(const mh_meteo_etat *e, const char *hote, int64_t now)
{
	return e->limite_jusqu > 0 && now < e->limite_jusqu && meme_hote(hote, e->limite_hote);
}

bool mh_meteo_limite_borner(mh_meteo_etat *e, int64_t now)
{
	bool change = false;
	/* aucune attente légitime ne dépasse 24 h : une échéance plus lointaine est fausse (horloge en avance au
	 * moment de l'échec, état abîmé) et ne doit pas durer */
	if (e->attente_jusqu > now && e->attente_jusqu - now > 86400) {
		e->attente_jusqu = now + 86400;
		change = true;
	}
	if (e->limite_jusqu <= 0)
		return change;
	if (now >= e->limite_jusqu) {
		/* pause finie : retirée, l'état reprend la forme d'un état sans pause */
		e->limite_jusqu = 0;
		e->limite_hote[0] = 0;
		return true;
	}
	if (e->limite_jusqu - now > 86400) {
		e->limite_jusqu = now + 86400;
		return true;
	}
	return change;
}

void mh_meteo_etat_garder_compteurs(mh_meteo_etat *e)
{
	mh_meteo_etat g = {.jour = e->jour, .appels_jour = e->appels_jour, .refus_jour = e->refus_jour,
			   .limite_jusqu = e->limite_jusqu, .suspendue = e->suspendue, .rl_restant = -1};
	memcpy(g.limite_hote, e->limite_hote, sizeof g.limite_hote);
	*e = g;
}

void mh_meteo_etat_reprendre(mh_meteo_etat *e)
{
	e->suspendue = false;
	e->echecs = 0;
	e->attente_s = 0;
	e->attente_jusqu = 0;
}

bool mh_meteo_url_hote(const char *url, char *out, size_t n)
{
	if (n)
		out[0] = 0;
	const char *p = url ? strstr(url, "://") : nullptr;
	if (!p || n == 0)
		return false;
	/* port d'origine du schéma : « https://h/ » et « https://h:443/ » sont le même serveur */
	size_t ls = (size_t)(p - url);
	unsigned port;
	char sch[6] = "";
	for (size_t i = 0; i < ls && ls < sizeof sch; i++)
		sch[i] = url[i] >= 'A' && url[i] <= 'Z' ? (char)(url[i] - 'A' + 'a') : url[i];
	if (!strcmp(sch, "https"))
		port = 443;
	else if (!strcmp(sch, "http"))
		port = 80;
	else
		return false;
	p += 3;
	size_t k = 0;
	while (p[k] && p[k] != '/' && p[k] != '?' && p[k] != '#')
		k++;
	for (size_t i = 0; i < k; i++) {
		char c = p[i];
		if (c <= ' ' || c >= 0x7f || c == '@' || c == '{' || c == '}')
			return false; /* identifiants ou accolade dans l'hôte : refusés ailleurs, jamais gardés ici */
	}
	/* nom et port : « nom », « nom:port », « [adresse IPv6] », « [adresse IPv6]:port » */
	size_t h = k; /* longueur du nom */
	if (k > 0 && p[0] == '[') {
		const char *f = memchr(p, ']', k);
		if (!f)
			return false;
		h = (size_t)(f - p) + 1;
		if (h < k && p[h] != ':')
			return false;
	} else {
		const char *dp = memchr(p, ':', k);
		if (dp)
			h = (size_t)(dp - p);
	}
	if (h < k) {
		/* « :port » en chiffres seulement (« : » seul : port d'origine), sans zéros de tête gardés */
		size_t nc = k - h - 1;
		if (nc > 0) {
			port = 0;
			for (size_t i = h + 1; i < k; i++) {
				if (p[i] < '0' || p[i] > '9')
					return false;
				port = port * 10 + (unsigned)(p[i] - '0');
				if (port > 65535)
					return false;
			}
			if (port == 0)
				return false;
		}
	}
	if (h > 0 && p[h - 1] == '.')
		h--; /* point final du nom complet : même serveur */
	char fin[16];
	int lf = snprintf(fin, sizeof fin, ":%u", port);
	if (h == 0 || lf < 0 || (size_t)lf >= sizeof fin || h + (size_t)lf >= n || h + (size_t)lf > MH_METEO_HOTE_MAX)
		return false;
	for (size_t i = 0; i < h; i++)
		out[i] = p[i] >= 'A' && p[i] <= 'Z' ? (char)(p[i] - 'A' + 'a') : p[i];
	memcpy(out + h, fin, (size_t)lf + 1);
	return true;
}

void mh_meteo_note_issue(mh_meteo_etat *e, int64_t now, mh_meteo_issue i, int statut, int retry_after)
{
	mh_meteo_note_issue_h(e, now, i, statut, retry_after, nullptr);
}

void mh_meteo_note_issue_h(mh_meteo_etat *e, int64_t now, mh_meteo_issue i, int statut, int retry_after,
			   const char *hote)
{
	roule_jour(e, now);
	e->derniere_reponse = now;
	e->dernier_statut = i == MH_METEO_ISSUE_RESEAU ? 0 : (int32_t)statut;
	char m[96];
	bool local = hote_local(hote);
	switch (i) {
	case MH_METEO_ISSUE_OK:
		e->echecs = 0;
		e->attente_s = 0;
		e->attente_jusqu = 0;
		e->derniere_ok = now;
		e->dernier_statut = 200;
		motif(e, "");
		if (meme_hote(hote, e->limite_hote)) {
			/* l'hôte qui avait demandé la pause répond de nouveau : elle est finie */
			e->limite_jusqu = 0;
			e->limite_hote[0] = 0;
		}
		break;
	case MH_METEO_ISSUE_SANS_DONNEE:
		e->sans_donnee++;
		motif(e, "réponse sans aucune des grandeurs attendues");
		if (local) {
			(void)echec(e, now, -1, local);
			break;
		}
		e->echecs = 0;
		e->attente_s = 0;
		e->attente_jusqu = 0;
		break;
	case MH_METEO_ISSUE_REJETEE:
		e->rejets++;
		motif(e, "réponse illisible ou hors bornes, rejetée");
		(void)echec(e, now, -1, local);
		break;
	case MH_METEO_ISSUE_RESEAU:
		motif(e, "source injoignable, délai dépassé ou réponse trop grosse");
		(void)echec(e, now, -1, local);
		break;
	case MH_METEO_ISSUE_HTTP:
		snprintf(m, sizeof m, "la source a répondu %d", statut);
		motif(e, m);
		if (statut == 401 || statut == 403) {
			/* arrêt au premier refus : jusqu'à une action de l'administrateur */
			e->suspendue = true;
			if (e->refus_jour < UINT32_MAX)
				e->refus_jour++;
			snprintf(m, sizeof m, "refus de la source (%d) : source suspendue", statut);
			motif(e, m);
		} else if (statut == 400 && !local) {
			/* la source REFUSE la demande (modèle ou variable inconnus, position hors grille) : ce
			 * n'est pas une panne. Elle répond : l'attente de panne est levée, et rien ne double ; la
			 * nouvelle tentative vient au débit normal (une cellule refusée ne bloque pas les autres,
			 * et le refus cesse seul quand le serveur local a fini sa synchronisation). Le texte de
			 * la source n'est jamais recopié. */
			if (e->rejets_source < UINT32_MAX)
				e->rejets_source++;
			e->echecs = 0;
			e->attente_s = 0;
			e->attente_jusqu = 0;
			motif(e, "réponse rejetée par la source (400) : modèle, variable ou position refusés");
		} else if (statut == 429) {
			if (e->refus_jour < UINT32_MAX)
				e->refus_jour++;
			motif(e, "limite de la source atteinte (429)");
			/* pause demandée par la source : gardée à part, avec l'hôte qui l'a demandée */
			int64_t jusqu = now + echec(e, now, retry_after, local);
			const char *hn = hote && strlen(hote) <= MH_METEO_HOTE_MAX ? hote : "";
			if (e->limite_jusqu > now && strcmp(e->limite_hote, hn) != 0) {
				/* une seule place : la pause encore en cours d'un AUTRE hôte n'est pas oubliée. On garde
				 * la plus longue des deux, pour tout hôte (trop prudent plutôt que pas assez). */
				if (e->limite_jusqu > jusqu)
					jusqu = e->limite_jusqu;
				hn = "";
			}
			e->limite_jusqu = jusqu;
			snprintf(e->limite_hote, sizeof e->limite_hote, "%s", hn);
		} else {
			(void)echec(e, now, -1, local);
		}
		break;
	}
}

void mh_meteo_note_quota(mh_meteo_etat *e, int64_t now, const mh_meteo_quota *q)
{
	if (!q || !(q->a_cout || q->a_limite || q->a_restant || q->a_reset))
		return; /* la source ne dit rien : rien n'est changé */
	roule_jour(e, now);
	if (q->a_cout && q->cout > 1.0 && q->cout <= 1.0e6) {
		uint64_t plus = (uint64_t)ceil(q->cout) - 1u;
		uint64_t n = (uint64_t)e->appels_jour + plus;
		e->appels_jour = n > UINT32_MAX ? UINT32_MAX : (uint32_t)n;
	}
	e->rl_vu = now;
	e->rl_limite = q->a_limite ? (int64_t)q->limite : 0;
	e->rl_restant = q->a_restant ? (int64_t)floor(q->restant) : -1;
	e->rl_reset = q->a_reset ? q->reset : 0;
	if (q->a_restant && q->restant < 1.0 && q->a_reset && q->reset > now) {
		int64_t jusqu = q->reset < now + 3600 ? q->reset : now + 3600;
		if (e->attente_jusqu < jusqu)
			e->attente_jusqu = jusqu;
	}
}

bool mh_meteo_exec_due(const mh_meteo_etat *e, int64_t now, uint32_t relire_s)
{
	return e->exec_lu == 0 || now < e->exec_lu || now - e->exec_lu >= (int64_t)relire_s;
}

void mh_meteo_note_exec(mh_meteo_etat *e, int64_t now, int statut, const mh_meteo_execution *x)
{
	e->exec_lu = now;
	e->exec_statut = statut == 200 && !x ? -1 : (int32_t)statut;
	if (statut == 200 && x) {
		e->exec_vu = now;
		e->exec = *x;
	}
}

int64_t mh_meteo_exec_seuil(const mh_meteo_reglage_module *m, const mh_meteo_etat *e)
{
	if (m->exec_age_max_s)
		return (int64_t)m->exec_age_max_s;
	return e->exec_vu && e->exec.intervalle > 0 ? 2 * e->exec.intervalle : 0;
}

bool mh_meteo_exec_alerte(const mh_meteo_reglage_module *m, const mh_meteo_etat *e, int64_t now)
{
	if (!m->exec_lire || e->exec_lu == 0)
		return false; /* éteint, ou pas encore tenté */
	if (e->exec_statut != 200 || e->exec_vu == 0)
		return true; /* l'exécution n'a pas pu être lue : rien ne dit que la synchronisation tourne */
	int64_t seuil = mh_meteo_exec_seuil(m, e);
	return seuil > 0 && now - e->exec.dispo > seuil;
}

bool mh_meteo_alerte_quota(const mh_meteo_etat *e, const mh_meteo_limites *l)
{
	return l->quota_jour > 0 && (uint64_t)e->appels_jour * 100u >= (uint64_t)l->alerte_pct * l->quota_jour;
}

json_t *mh_meteo_etat_vers_json(const mh_meteo_etat *e)
{
	json_t *j = json_pack("{s:I, s:I, s:I, s:I, s:I, s:I, s:I, s:b, s:I, s:I, s:I, s:I, s:I, s:s, s:I, s:I, s:I, s:I, s:I}", "jour",
			 (json_int_t)e->jour, "appels_jour", (json_int_t)e->appels_jour, "refus_jour",
			 (json_int_t)e->refus_jour, "dernier_appel", (json_int_t)e->dernier_appel, "attente_jusqu",
			 (json_int_t)e->attente_jusqu, "attente_s", (json_int_t)e->attente_s, "echecs", (json_int_t)e->echecs,
			 "suspendue", e->suspendue, "derniere_ok", (json_int_t)e->derniere_ok, "derniere_reponse",
			 (json_int_t)e->derniere_reponse, "dernier_statut", (json_int_t)e->dernier_statut, "rejets",
			 (json_int_t)e->rejets, "sans_donnee", (json_int_t)e->sans_donnee, "motif", e->motif, "rl_vu",
			 (json_int_t)e->rl_vu, "rl_limite", (json_int_t)e->rl_limite, "rl_restant", (json_int_t)e->rl_restant,
			 "rl_reset", (json_int_t)e->rl_reset, "rejets_source", (json_int_t)e->rejets_source);
	if (j && e->exec_lu) {
		/* lecture de l'exécution : gardée seulement une fois tentée (état d'avant inchangé sinon) */
		json_t *x = json_pack("{s:I, s:I, s:i, s:I, s:I, s:I}", "lu", (json_int_t)e->exec_lu, "vu", (json_int_t)e->exec_vu,
				      "statut", (int)e->exec_statut, "init", (json_int_t)e->exec.init, "dispo",
				      (json_int_t)e->exec.dispo, "intervalle", (json_int_t)e->exec.intervalle);
		if (!x || json_object_set_new(j, "execution", x) != 0) {
			json_decref(j);
			return nullptr;
		}
	}
	if (j && e->limite_jusqu > 0) {
		/* pause demandée par la source : gardée seulement quand il y en a une (état d'avant inchangé sinon) */
		if (json_object_set_new(j, "limite_jusqu", json_integer((json_int_t)e->limite_jusqu)) != 0 ||
		    json_object_set_new(j, "limite_hote", json_string(e->limite_hote)) != 0) {
			json_decref(j);
			return nullptr;
		}
	}
	return j;
}

static bool lire_i64(const json_t *o, const char *k, int64_t lo, int64_t hi, int64_t *out)
{
	const json_t *v = json_object_get(o, k);
	if (!json_is_integer(v) || json_integer_value(v) < lo || json_integer_value(v) > hi)
		return false;
	*out = json_integer_value(v);
	return true;
}

bool mh_meteo_etat_de_json(const json_t *j, mh_meteo_etat *e)
{
	*e = (mh_meteo_etat){0};
	if (!j)
		return true; /* aucun état gardé : tout à zéro */
	static const char *const noms[] = {"jour",       "appels_jour",    "refus_jour",    "dernier_appel",
					   "attente_jusqu", "attente_s",   "echecs",        "suspendue",
					   "derniere_ok", "derniere_reponse", "dernier_statut", "rejets",
					   "sans_donnee", "motif", "rl_vu", "rl_limite", "rl_restant", "rl_reset",
					   "rejets_source", "execution", "limite_jusqu", "limite_hote"};
	int64_t v[13];
	const json_t *s = json_object_get(j, "suspendue"), *mt = json_object_get(j, "motif");
	if (!json_is_object(j) || !cles_connues(j, noms, sizeof noms / sizeof *noms) || !json_is_boolean(s) ||
	    !json_is_string(mt) || json_string_length(mt) >= sizeof e->motif ||
	    !lire_i64(j, "jour", 0, INT32_MAX, &v[0]) || !lire_i64(j, "appels_jour", 0, UINT32_MAX, &v[1]) ||
	    !lire_i64(j, "refus_jour", 0, UINT32_MAX, &v[2]) || !lire_i64(j, "dernier_appel", 0, INT64_MAX / 2, &v[3]) ||
	    !lire_i64(j, "attente_jusqu", 0, INT64_MAX / 2, &v[4]) || !lire_i64(j, "attente_s", 0, 86400, &v[5]) ||
	    !lire_i64(j, "echecs", 0, UINT32_MAX, &v[6]) || !lire_i64(j, "derniere_ok", 0, INT64_MAX / 2, &v[7]) ||
	    !lire_i64(j, "derniere_reponse", 0, INT64_MAX / 2, &v[8]) || !lire_i64(j, "dernier_statut", 0, 999, &v[9]) ||
	    !lire_i64(j, "rejets", 0, UINT32_MAX, &v[10]) || !lire_i64(j, "sans_donnee", 0, UINT32_MAX, &v[11]))
		return false;
	e->jour = v[0];
	e->appels_jour = (uint32_t)v[1];
	e->refus_jour = (uint32_t)v[2];
	e->dernier_appel = v[3];
	e->attente_jusqu = v[4];
	e->attente_s = v[5];
	e->echecs = (uint32_t)v[6];
	e->suspendue = json_is_true(s);
	e->derniere_ok = v[7];
	e->derniere_reponse = v[8];
	e->dernier_statut = (int32_t)v[9];
	e->rejets = (uint32_t)v[10];
	e->sans_donnee = (uint32_t)v[11];
	snprintf(e->motif, sizeof e->motif, "%s", json_string_value(mt));
	/* réponses 400 : facultatif (états d'avant le 18/12/2026), sinon lu strictement */
	if (json_object_get(j, "rejets_source")) {
		int64_t rs;
		if (!lire_i64(j, "rejets_source", 0, UINT32_MAX, &rs)) {
			*e = (mh_meteo_etat){0};
			return false;
		}
		e->rejets_source = (uint32_t)rs;
	}
	/* pause demandée par la source : facultative (états d'avant, ou aucune pause), sinon lue strictement */
	if (json_object_get(j, "limite_jusqu") || json_object_get(j, "limite_hote")) {
		int64_t lj;
		const json_t *lh = json_object_get(j, "limite_hote");
		if (!lire_i64(j, "limite_jusqu", 1, INT64_MAX / 2, &lj) || !json_is_string(lh) ||
		    json_string_length(lh) > MH_METEO_HOTE_MAX || strlen(json_string_value(lh)) != json_string_length(lh)) {
			*e = (mh_meteo_etat){0};
			return false;
		}
		e->limite_jusqu = lj;
		snprintf(e->limite_hote, sizeof e->limite_hote, "%s", json_string_value(lh));
	}
	/* dernière exécution du modèle : facultatif (états d'avant, lecture jamais tentée), sinon strict */
	const json_t *x = json_object_get(j, "execution");
	if (x) {
		static const char *const nx[] = {"lu", "vu", "statut", "init", "dispo", "intervalle"};
		int64_t a[6];
		if (!json_is_object(x) || !cles_connues(x, nx, 6) || !lire_i64(x, "lu", 1, INT64_MAX / 2, &a[0]) ||
		    !lire_i64(x, "vu", 0, INT64_MAX / 2, &a[1]) || !lire_i64(x, "statut", -1, 999, &a[2]) ||
		    !lire_i64(x, "init", 0, INT64_MAX / 2, &a[3]) || !lire_i64(x, "dispo", 0, INT64_MAX / 2, &a[4]) ||
		    !lire_i64(x, "intervalle", 0, 86400 * 31, &a[5])) {
			*e = (mh_meteo_etat){0};
			return false;
		}
		e->exec_lu = a[0];
		e->exec_vu = a[1];
		e->exec_statut = (int32_t)a[2];
		e->exec = (mh_meteo_execution){.init = a[3], .dispo = a[4], .intervalle = a[5]};
	}
	/* indication de quota de la source : facultative (états d'avant), sinon lue strictement */
	e->rl_restant = -1;
	if (json_object_get(j, "rl_vu") || json_object_get(j, "rl_limite") || json_object_get(j, "rl_restant") ||
	    json_object_get(j, "rl_reset")) {
		int64_t a, b, c2, d;
		if (!lire_i64(j, "rl_vu", 0, INT64_MAX / 2, &a) || !lire_i64(j, "rl_limite", 0, INT64_MAX / 2, &b) ||
		    !lire_i64(j, "rl_restant", -1, INT64_MAX / 2, &c2) || !lire_i64(j, "rl_reset", 0, INT64_MAX / 2, &d)) {
			*e = (mh_meteo_etat){0};
			return false;
		}
		e->rl_vu = a;
		e->rl_limite = b;
		e->rl_restant = c2;
		e->rl_reset = d;
	}
	return true;
}

bool mh_meteo_etat_sauver_compteurs(const json_t *j, mh_meteo_etat *e)
{
	*e = (mh_meteo_etat){.rl_restant = -1};
	int64_t jour, appels, refus, lj;
	if (!json_is_object(j) || !lire_i64(j, "jour", 0, INT32_MAX, &jour) ||
	    !lire_i64(j, "appels_jour", 0, UINT32_MAX, &appels))
		return false;
	e->jour = jour;
	e->appels_jour = (uint32_t)appels;
	if (lire_i64(j, "refus_jour", 0, UINT32_MAX, &refus))
		e->refus_jour = (uint32_t)refus;
	const json_t *lh = json_object_get(j, "limite_hote");
	if (lire_i64(j, "limite_jusqu", 1, INT64_MAX / 2, &lj)) {
		/* hôte illisible : la pause vaut pour tout hôte (trop prudent plutôt que pas assez) */
		bool hok = json_is_string(lh) && json_string_length(lh) <= MH_METEO_HOTE_MAX &&
			   strlen(json_string_value(lh)) == json_string_length(lh);
		e->limite_jusqu = lj;
		snprintf(e->limite_hote, sizeof e->limite_hote, "%s", hok ? json_string_value(lh) : "");
	}
	return true;
}
