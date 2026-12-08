/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Module Météo-France du socle des sources météo (meteo_sources.h). Voir meteo_france.h.
 *
 * FORMAT NON VÉRIFIÉ À LA SOURCE, À CONFIRMER AU PREMIER APPEL RÉEL : aucun appel n'a jamais été
 * fait. Ce qui suit est le format tel que le rapport de recherche du 16/12/2026 le décrit (catalogue
 * public du portail Météo-France, API « paquet d'observations » v2, exemples de tiers) :
 *
 *   GET {base}/paquet/stations/infrahoraire-6m?date=2026-12-16T10:06:00Z&format=json
 *   en-tête  apikey: <clé>      (clé strictement personnelle, fichier de secrets hors dépôt)
 *   [ {"lat": 48.77, "lon": 2.01, "geo_id_insee": "78621001", "validity_time": "2026-12-16T10:06:00.000Z",
 *      "reference_time": "...", "insert_time": "...", "t": 281.35, "td": 279.1, "u": 87,
 *      "pres": 100950, "pmer": 101700, ...}, ... ]
 *
 * La température « t » est en kelvins, les pressions en pascals, l'humidité « u » en %, beaucoup de
 * valeurs sont « null ». Les champs d'altitude (« altitude » ou « alt ») sont une SUPPOSITION : s'ils
 * manquent, l'altitude de la station est simplement inconnue (jamais inventée). Les mêmes colonnes
 * en CSV (en-tête, séparateur « ; » ou « , ») sont acceptées.
 *
 * Règles (licence Etalab 2.0, rapport du 16/12/2026) : on ne change jamais une valeur (conversion
 * d'unités seulement : Pa en hPa, K en °C), une valeur nulle ou absente reste absente, une valeur
 * hors des bornes plausibles écarte la station (pression) ou la grandeur (température, humidité) ;
 * la mention « Météo-France » et la date de mise à jour (t_valid) accompagnent chaque valeur.
 */
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "meteo_france.h"

#include "mh_common.h"

#define MF_MAX_REPONSE ((size_t)24 * 1024 * 1024)
#define MF_PA_MIN (MH_METEO_P_MIN * 100.0)
#define MF_PA_MAX (MH_METEO_P_MAX * 100.0)
#define MF_K_MIN (MH_METEO_T_MIN + 273.15)
#define MF_K_MAX (MH_METEO_T_MAX + 273.15)
#define MF_TERRE_KM 6371.0088

/* ---- Réglages -------------------------------------------------------------------------------- */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static mh_mf_params g_params = {MH_MF_DIST_DEFAUT_KM, MH_MF_ALT_DEFAUT_M, MH_MF_AGE_DEFAUT_S};

void mh_mf_params_defaut(mh_mf_params *p)
{
	*p = (mh_mf_params){MH_MF_DIST_DEFAUT_KM, MH_MF_ALT_DEFAUT_M, MH_MF_AGE_DEFAUT_S};
}

bool mh_mf_params_ok(const mh_mf_params *p)
{
	return p && isfinite(p->dist_max_km) && p->dist_max_km >= MH_MF_DIST_MIN_KM && p->dist_max_km <= MH_MF_DIST_MAX_KM &&
	       isfinite(p->ecart_alt_max_m) && p->ecart_alt_max_m >= MH_MF_ALT_MIN_M && p->ecart_alt_max_m <= MH_MF_ALT_MAX_M &&
	       p->age_max_s >= MH_MF_AGE_MIN_S && p->age_max_s <= MH_MF_AGE_MAX_S;
}

bool mh_mf_params_poser(const mh_mf_params *p)
{
	if (!mh_mf_params_ok(p))
		return false;
	pthread_mutex_lock(&g_mu);
	g_params = *p;
	pthread_mutex_unlock(&g_mu);
	return true;
}

void mh_mf_params_lire(mh_mf_params *p)
{
	pthread_mutex_lock(&g_mu);
	*p = g_params;
	pthread_mutex_unlock(&g_mu);
}

/* ---- Un enregistrement (une station) ---------------------------------------------------------- */

/* État d'une grandeur : 0 absente ou nulle, 1 lue, -1 illisible (mauvais type, non finie). */
typedef struct {
	int lat, lon, pres, t, u, alt, tm;
	double v_lat, v_lon, v_pres, v_t, v_u, v_alt;
	int64_t tv;
	char id[16];
} mf_rec;

typedef struct {
	int64_t now;
	const mh_mf_params *p;
	double h_base, lat0, lon0;
	/* meilleure station jusqu'ici */
	bool a_best;
	double best_d;
	mf_rec best;
	mh_mf_choix *ch;
} mf_ctx;

/* « 2026-12-16T10:06:00.000Z », « …:00Z », « …:00+00:00 », « 2026-12-16T10:06 » : UTC seulement. */
static bool mf_temps(const char *s, size_t n, int64_t *t)
{
	if (n < 16 || n > 40)
		return false;
	size_t k = 16;
	if (n > 16 && s[16] == ':')
		k = 19;
	if (k > n)
		return false;
	char b[24];
	memcpy(b, s, k);
	b[k] = 0;
	const char *r = s + k;
	size_t rn = n - k;
	if (rn && *r == '.') {
		r++;
		rn--;
		size_t d = 0;
		while (d < rn && isdigit((unsigned char)r[d]))
			d++;
		if (d == 0 || d > 9)
			return false;
		r += d;
		rn -= d;
	}
	if (rn == 1 && *r == 'Z')
		rn = 0;
	else if (rn == 6 && !memcmp(r, "+00:00", 6))
		rn = 0;
	if (rn != 0)
		return false;
	return mh_meteo_temps_iso(b, k, t);
}

static void mf_id(mf_rec *r, const char *s, size_t n)
{
	size_t k = 0;
	for (size_t i = 0; i < n && k + 1 < sizeof r->id; i++)
		if (isalnum((unsigned char)s[i]))
			r->id[k++] = s[i];
	r->id[k] = 0;
}

static double distance_km(double la1, double lo1, double la2, double lo2)
{
	const double rad = 3.14159265358979323846 / 180.0;
	double dla = (la2 - la1) * rad, dlo = (lo2 - lo1) * rad;
	double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * rad) * cos(la2 * rad) * sin(dlo / 2) * sin(dlo / 2);
	if (a > 1.0)
		a = 1.0;
	return 2.0 * MF_TERRE_KM * asin(sqrt(a));
}

/* Examine un enregistrement : le garde s'il est utilisable et plus proche que le meilleur. */
static void mf_examiner(mf_ctx *x, const mf_rec *r)
{
	mh_mf_choix *ch = x->ch;
	ch->n_enreg++;
	if (r->lat != 1 || r->lon != 1 || fabs(r->v_lat) > 90.0 || fabs(r->v_lon) > 360.0) {
		ch->n_invalides++;
		return;
	}
	double lon = r->v_lon > 180.0 ? r->v_lon - 360.0 : r->v_lon;
	double d = distance_km(x->lat0, x->lon0, r->v_lat, lon);
	if (d > x->p->dist_max_km) {
		ch->n_loin++;
		return;
	}
	if (r->pres == 0) { /* pas de pression : on passe à la station suivante */
		ch->n_sans_pression++;
		return;
	}
	if (r->pres < 0 || r->v_pres < MF_PA_MIN || r->v_pres > MF_PA_MAX) {
		ch->n_invalides++;
		return;
	}
	if (r->tm != 1 || r->tv > x->now + 600) {
		ch->n_invalides++;
		return;
	}
	if (x->now - r->tv > x->p->age_max_s) {
		ch->n_vieilles++;
		return;
	}
	if (r->alt == 1 && isfinite(x->h_base) && fabs(r->v_alt - x->h_base) > x->p->ecart_alt_max_m) {
		ch->n_alt++;
		return;
	}
	if (!x->a_best || d < x->best_d) {
		x->a_best = true;
		x->best_d = d;
		x->best = *r;
	}
}

/* ---- JSON ------------------------------------------------------------------------------------ */

static int j_nombre(const json_t *o, const char *k, double *v)
{
	const json_t *x = json_object_get(o, k);
	if (!x || json_is_null(x))
		return 0;
	if (!json_is_number(x))
		return -1;
	*v = json_number_value(x);
	return isfinite(*v) ? 1 : -1;
}

static void j_enreg(const json_t *o, mf_rec *r)
{
	*r = (mf_rec){0};
	r->lat = j_nombre(o, "lat", &r->v_lat);
	r->lon = j_nombre(o, "lon", &r->v_lon);
	r->pres = j_nombre(o, "pres", &r->v_pres);
	r->t = j_nombre(o, "t", &r->v_t);
	r->u = j_nombre(o, "u", &r->v_u);
	r->alt = j_nombre(o, "altitude", &r->v_alt);
	if (r->alt == 0)
		r->alt = j_nombre(o, "alt", &r->v_alt);
	const json_t *tm = json_object_get(o, "validity_time");
	if (json_is_string(tm))
		r->tm = mf_temps(json_string_value(tm), json_string_length(tm), &r->tv) ? 1 : -1;
	else
		r->tm = tm && !json_is_null(tm) ? -1 : 0;
	const json_t *id = json_object_get(o, "geo_id_insee");
	if (json_is_string(id))
		mf_id(r, json_string_value(id), json_string_length(id));
	else if (json_is_integer(id))
		snprintf(r->id, sizeof r->id, "%lld", (long long)json_integer_value(id));
}

/* ---- CSV ------------------------------------------------------------------------------------- */

#define CSV_CHAMPS 96

typedef struct {
	const char *s;
	size_t n;
} mf_champ;

/* Découpe une ligne en champs (sans guillemets : une ligne qui en a un champ est lue telle quelle et
 * échouera à la lecture des nombres) ; rend le nombre de champs, ou -1 s'il y en a trop. */
static int csv_decouper(const char *l, size_t n, char sep, mf_champ *f)
{
	while (n && (l[n - 1] == '\r' || l[n - 1] == ' '))
		n--;
	int k = 0;
	size_t deb = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i == n || l[i] == sep) {
			if (k >= CSV_CHAMPS)
				return -1;
			size_t a = deb, b = i;
			while (a < b && (l[a] == ' ' || l[a] == '\t'))
				a++;
			while (b > a && (l[b - 1] == ' ' || l[b - 1] == '\t'))
				b--;
			f[k++] = (mf_champ){l + a, b - a};
			deb = i + 1;
		}
	}
	return k;
}

static int csv_nombre(const mf_champ *c, double *v)
{
	if (c->n == 0 || (c->n == 4 && !memcmp(c->s, "null", 4)))
		return 0;
	char b[40];
	if (c->n >= sizeof b)
		return -1;
	for (size_t i = 0; i < c->n; i++) {
		char ch = c->s[i];
		if (!(isdigit((unsigned char)ch) || ch == '-' || ch == '+' || ch == '.' || ch == 'e' || ch == 'E'))
			return -1;
		b[i] = ch;
	}
	b[c->n] = 0;
	char *fin = nullptr;
	*v = strtod(b, &fin);
	return fin && *fin == 0 && fin != b && isfinite(*v) ? 1 : -1;
}

static bool nom_egal(const mf_champ *c, const char *nom)
{
	return c->n == strlen(nom) && !memcmp(c->s, nom, c->n);
}

/* ---- Analyse ---------------------------------------------------------------------------------- */

static mh_meteo_an conclure(mf_ctx *x, mh_meteo_obs *obs, char *err, size_t el)
{
	mh_mf_choix *ch = x->ch;
	if (!x->a_best) {
		if (ch->n_enreg == 0) {
			snprintf(err, el, "réponse sans aucune station");
			return MH_METEO_AN_SANS_DONNEE;
		}
		if (ch->n_invalides == ch->n_enreg) {
			snprintf(err, el, "aucune station lisible");
			return MH_METEO_AN_REJETEE;
		}
		snprintf(err, el, "aucune station voisine avec une pression utilisable");
		return MH_METEO_AN_SANS_DONNEE;
	}
	const mf_rec *r = &x->best;
	*obs = (mh_meteo_obs){.t_valid = r->tv, .a_p = true, .p_hpa = r->v_pres / 100.0};
	if (r->t == 1 && r->v_t >= MF_K_MIN && r->v_t <= MF_K_MAX) {
		obs->a_t = true;
		obs->t_c = nearbyint((r->v_t - 273.15) * 1e6) / 1e6;
	}
	if (r->u == 1 && r->v_u >= MH_METEO_H_MIN && r->v_u <= MH_METEO_H_MAX) {
		obs->a_rh = true;
		obs->rh_pct = r->v_u;
	}
	if (r->alt == 1 && r->v_alt >= -500.0 && r->v_alt <= 9000.0) {
		obs->a_h = true;
		obs->h_ref_m = r->v_alt;
	}
	if (!mh_meteo_bornes_ok(obs, err, el)) {
		*obs = (mh_meteo_obs){0};
		return MH_METEO_AN_REJETEE;
	}
	snprintf(ch->station, sizeof ch->station, "%s", r->id);
	ch->dist_km = x->best_d;
	ch->a_alt = obs->a_h;
	ch->alt_m = obs->a_h ? obs->h_ref_m : 0.0;
	ch->ecart_alt_m = obs->a_h && isfinite(x->h_base) ? obs->h_ref_m - x->h_base : NAN;
	ch->t_valid = r->tv;
	ch->age_s = x->now - r->tv;
	return MH_METEO_AN_OK;
}

mh_meteo_an mh_mf_analyser(const char *corps, size_t n, int64_t maintenant, const mh_meteo_cellule *c,
			   const mh_mf_params *p, double h_base_m, mh_meteo_obs *obs, mh_mf_choix *ch, char *err,
			   size_t el)
{
	*obs = (mh_meteo_obs){0};
	mh_mf_choix vide = {0};
	vide.ecart_alt_m = NAN;
	if (!ch)
		ch = &vide;
	*ch = (mh_mf_choix){0};
	ch->ecart_alt_m = NAN;
	if (el)
		err[0] = 0;
	if (!corps || n == 0 || n > MF_MAX_REPONSE) {
		snprintf(err, el, "réponse vide ou trop grosse");
		return MH_METEO_AN_REJETEE;
	}
	if (!c || c->pas_cd < MH_METEO_GRILLE_CD_MIN || !mh_mf_params_ok(p)) {
		snprintf(err, el, "cellule ou réglages invalides");
		return MH_METEO_AN_REJETEE;
	}
	mf_ctx x = {.now = maintenant, .p = p, .h_base = h_base_m, .lat0 = c->lat_cd / 100.0,
		    .lon0 = c->lon_cd / 100.0, .ch = ch};
	size_t i = 0;
	while (i < n && (corps[i] == ' ' || corps[i] == '\n' || corps[i] == '\r' || corps[i] == '\t'))
		i++;
	if (i < n && corps[i] == '[') {
		json_t *j = json_loadb(corps, n, JSON_REJECT_DUPLICATES, nullptr);
		if (!json_is_array(j)) {
			json_decref(j);
			snprintf(err, el, "réponse illisible : tableau JSON attendu");
			return MH_METEO_AN_REJETEE;
		}
		size_t k = json_array_size(j);
		if (k > MH_MF_ENREG_MAX) {
			json_decref(j);
			snprintf(err, el, "trop d'enregistrements");
			return MH_METEO_AN_REJETEE;
		}
		for (size_t q = 0; q < k; q++) {
			const json_t *o = json_array_get(j, q);
			mf_rec r;
			if (!json_is_object(o)) {
				ch->n_enreg++;
				ch->n_invalides++;
				continue;
			}
			j_enreg(o, &r);
			mf_examiner(&x, &r);
		}
		json_decref(j);
	} else {
		/* CSV : en-tête obligatoire (lat, lon, validity_time, pres) */
		const char *fin = corps + n;
		const char *l = corps + i;
		const char *nl = memchr(l, '\n', (size_t)(fin - l));
		size_t hl = (size_t)((nl ? nl : fin) - l);
		if (hl >= 3 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) {
			l += 3;
			hl -= 3;
		}
		char sep = memchr(l, ';', hl) ? ';' : ',';
		mf_champ f[CSV_CHAMPS];
		int nf = csv_decouper(l, hl, sep, f);
		int c_lat = -1, c_lon = -1, c_pres = -1, c_t = -1, c_u = -1, c_alt = -1, c_tm = -1, c_id = -1;
		for (int q = 0; q < nf; q++) {
			if (nom_egal(&f[q], "lat"))
				c_lat = q;
			else if (nom_egal(&f[q], "lon"))
				c_lon = q;
			else if (nom_egal(&f[q], "pres"))
				c_pres = q;
			else if (nom_egal(&f[q], "t"))
				c_t = q;
			else if (nom_egal(&f[q], "u"))
				c_u = q;
			else if (nom_egal(&f[q], "altitude") || (c_alt < 0 && nom_egal(&f[q], "alt")))
				c_alt = q;
			else if (nom_egal(&f[q], "validity_time"))
				c_tm = q;
			else if (nom_egal(&f[q], "geo_id_insee"))
				c_id = q;
		}
		if (nf < 4 || c_lat < 0 || c_lon < 0 || c_pres < 0 || c_tm < 0) {
			snprintf(err, el, "réponse illisible : colonnes lat, lon, pres et validity_time attendues");
			return MH_METEO_AN_REJETEE;
		}
		l = nl ? nl + 1 : fin;
		while (l < fin) {
			nl = memchr(l, '\n', (size_t)(fin - l));
			size_t ln = (size_t)((nl ? nl : fin) - l);
			const char *cur = l;
			l = nl ? nl + 1 : fin;
			size_t m = ln;
			while (m && (cur[m - 1] == '\r' || cur[m - 1] == ' '))
				m--;
			if (m == 0)
				continue;
			if (ch->n_enreg >= MH_MF_ENREG_MAX) {
				snprintf(err, el, "trop d'enregistrements");
				*ch = (mh_mf_choix){0};
				ch->ecart_alt_m = NAN;
				return MH_METEO_AN_REJETEE;
			}
			mf_champ g[CSV_CHAMPS];
			int ng = csv_decouper(cur, ln, sep, g);
			if (ng != nf) {
				ch->n_enreg++;
				ch->n_invalides++;
				continue;
			}
			mf_rec r = {0};
			r.lat = csv_nombre(&g[c_lat], &r.v_lat);
			r.lon = csv_nombre(&g[c_lon], &r.v_lon);
			r.pres = csv_nombre(&g[c_pres], &r.v_pres);
			r.t = c_t >= 0 ? csv_nombre(&g[c_t], &r.v_t) : 0;
			r.u = c_u >= 0 ? csv_nombre(&g[c_u], &r.v_u) : 0;
			r.alt = c_alt >= 0 ? csv_nombre(&g[c_alt], &r.v_alt) : 0;
			if (g[c_tm].n == 0 || (g[c_tm].n == 4 && !memcmp(g[c_tm].s, "null", 4)))
				r.tm = 0;
			else
				r.tm = mf_temps(g[c_tm].s, g[c_tm].n, &r.tv) ? 1 : -1;
			if (c_id >= 0)
				mf_id(&r, g[c_id].s, g[c_id].n);
			mf_examiner(&x, &r);
		}
	}
	return conclure(&x, obs, err, el);
}

mh_meteo_an mh_meteo_france_analyser_cellule(const char *corps, size_t n, int64_t maintenant,
					     const mh_meteo_cellule *c, mh_meteo_obs *obs, char *err, size_t el)
{
	mh_mf_params p;
	mh_mf_params_lire(&p);
	mh_mf_choix ch;
	mh_meteo_an r = mh_mf_analyser(corps, n, maintenant, c, &p, NAN, obs, &ch, err, el);
	if (r == MH_METEO_AN_OK) {
		/* qualité du choix rangée avec la valeur (socle : meteo_obs.choix_*) */
		obs->choix = (mh_meteo_choix){.present = true, .dist_km = ch.dist_km, .age_s = ch.age_s,
					      .a_ecart_alt = isfinite(ch.ecart_alt_m), .ecart_alt_m = isfinite(ch.ecart_alt_m) ? ch.ecart_alt_m : 0};
		snprintf(obs->choix.station, sizeof obs->choix.station, "%s", ch.station);
		if (ch.a_alt)
			snprintf(obs->choix.origine, sizeof obs->choix.origine, "source");
	}
	return r;
}

/* Garde-fou : le socle appelle `analyser_cellule` ; ce champ n'existe que parce que `analyser` est
 * obligatoire. Appelé sans cellule, le module refuse plutôt que de choisir une station au hasard. */
static mh_meteo_an analyser_sans_cellule(const char *corps, size_t n, int64_t maintenant, mh_meteo_obs *obs, char *err,
					 size_t el)
{
	(void)corps;
	(void)n;
	(void)maintenant;
	*obs = (mh_meteo_obs){0};
	snprintf(err, el, "le socle ne transmet pas encore la cellule à ce module");
	return MH_METEO_AN_REJETEE;
}

const mh_meteo_module mh_meteo_mod_meteofrance = {
	.id = "meteo-france",
	.nom = "Météo-France",
	.licence = "Source : Météo-France, Licence Ouverte Etalab 2.0 (données non altérées ; date de la dernière "
		   "mise à jour affichée avec la valeur)",
	.kind = "obs",
	.aide_adresse = "https://public-api.meteofrance.fr/public/DPPaquetObs/v2/paquet/stations/infrahoraire-6m"
			"?date={date6}&format=json (adresse d'après la documentation du portail, NON VÉRIFIÉE à l'usage "
			"réel ; clé d'API personnelle en en-tête « apikey » : mode en-tête, champ apikey, fichier de "
			"secrets hors dépôt ; aucune adresse n'est donnée par défaut)",
	.max_reponse = MF_MAX_REPONSE,
	.analyser = analyser_sans_cellule,
	.analyser_cellule = mh_meteo_france_analyser_cellule,
};
