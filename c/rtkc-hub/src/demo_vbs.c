/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * VBS fictif du mode démonstration (demo_vbs.h). Partie pure : ni base de données, ni réseau, ni
 * horloge (l'heure est donnée par l'appelant), ni fichier ; vbsd n'est jamais appelé. Tout est inventé
 * à partir des bases fictives de demo.c.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "demo.h"
#include "demo_vbs.h"

#define PI 3.14159265358979323846
#define KM_PAR_DEG 111.32
/* Grille hexagonale (sommet en haut, rangs impairs décalés d'une demi-tuile), dans une projection
 * plate fixe : origine (41° N, 3° O), échelle des longitudes prise à 46° N (milieu des bases). */
#define LAT0 41.0
#define LON0 (-3.0)
#define COS_REF 0.69465837045899725 /* cos 46° */
#define SQRT3 1.7320508075688772
/* Bases voisines examinées pour les triangles (au plus 56 triangles pour 8 bases). */
#define TRI_MAX 8

/* clang-format off */
static const struct { const char *rec, *fam; } RECEPTEURS[3] = {
	{"SEPT MOSAIC-X5", "mosaic"},
	{"UBLOX ZED-F9P",  "f9p"},
	{"UNICORE UM980",  "um980"},
};
/* Récepteur de chaque base fictive (indice dans RECEPTEURS), dans l'ordre de mh_demo_bases. */
static const int REC_BASE[12] = {0, 1, 2, 0, 0, 0, 1, 1, 2, 1, 0, 2};

/* Rovers servis par le VBS fictif : centre du trajet, rayon du cercle (m), vitesse (km/h). */
static const struct { const char *nom, *label; double lat, lon, rayon, v_kmh; int qualite; } ROVERS_VBS[MH_DEMO_VBS_NB_ROVERS] = {
	{"Démo VBS tracteur",      "Engin agricole", 43.500, 2.200, 400.0, 9.0, 4},
	{"Démo VBS pulvérisateur", "Engin agricole", 44.950, 5.100, 600.0, 14.0, 4},
	{"Démo VBS géomètre",      "Géomètre",       46.560, 5.480,   0.0, 0.0, 4},
	{"Démo VBS voiture",       "Voiture",        46.300, 5.900, 3000.0, 60.0, 5},
	{"Démo VBS drone",         "Drone",          43.300, 2.600, 250.0, 35.0, 4},
};

/* Sondes fictives (points de contrôle du VBS). */
static const struct { const char *nom; double lat, lon, alt; } SONDES[MH_DEMO_VBS_NB_SONDES] = {
	{"sonde-demo-nord",  50.050,  3.800, 110.0},
	{"sonde-demo-est",   46.700,  5.400, 380.0},
	{"sonde-demo-ouest", 47.750, -1.620,  70.0},
	{"sonde-demo-sud",   43.420,  1.700, 210.0},
};
/* clang-format on */

static double rad(double d)
{
	return d * PI / 180.0;
}

static double distance_km(double la1, double lo1, double la2, double lo2)
{
	double p1 = rad(la1), p2 = rad(la2), dp = p2 - p1, dl = rad(lo2 - lo1);
	double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
	return 6371.0 * 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
}

static double arrondi(double v, double k)
{
	return round(v * k) / k;
}

const char *mh_demo_vbs_recepteur(int i)
{
	return RECEPTEURS[REC_BASE[i % 12]].rec;
}

const char *mh_demo_vbs_famille(int i)
{
	return RECEPTEURS[REC_BASE[i % 12]].fam;
}

bool mh_demo_vbs_utilisable(int i)
{
	return mh_demo_diffuse(i);
}

/* ------------------------------------------------------------------ grille hexagonale */

void mh_demo_vbs_centre(int row, int col, double *lat, double *lon)
{
	double y = (double)row * 1.5 * MH_DEMO_VBS_R_KM;
	double x = SQRT3 * MH_DEMO_VBS_R_KM * ((double)col + ((row & 1) ? 0.5 : 0.0));
	*lat = LAT0 + y / KM_PAR_DEG;
	*lon = LON0 + x / (KM_PAR_DEG * COS_REF);
}

void mh_demo_vbs_tuile(double lat, double lon, int *row, int *col)
{
	double x = (lon - LON0) * KM_PAR_DEG * COS_REF, y = (lat - LAT0) * KM_PAR_DEG;
	/* Coordonnées axiales fractionnaires, puis arrondi en coordonnées cubiques. */
	double q = (SQRT3 / 3.0 * x - y / 3.0) / MH_DEMO_VBS_R_KM, r = (2.0 / 3.0 * y) / MH_DEMO_VBS_R_KM, s = -q - r;
	double rq = round(q), rr = round(r), rs = round(s);
	double dq = fabs(rq - q), dr = fabs(rr - r), ds = fabs(rs - s);
	if (dq > dr && dq > ds)
		rq = -rr - rs;
	else if (dr > ds)
		rr = -rq - rs;
	int ir = (int)rr, iq = (int)rq;
	*row = ir;
	/* Axial → décalé (rangs impairs décalés) : colonne = q + (r - (r & 1)) / 2. */
	*col = iq + (ir - (ir & 1)) / 2;
}

/* ------------------------------------------------------------------ décision */

/* Vrai si p est dans le triangle abc (plan local, km). */
static bool dans_triangle(const double p[2], const double a[2], const double b[2], const double c[2])
{
	double d1 = (p[0] - b[0]) * (a[1] - b[1]) - (a[0] - b[0]) * (p[1] - b[1]);
	double d2 = (p[0] - c[0]) * (b[1] - c[1]) - (b[0] - c[0]) * (p[1] - c[1]);
	double d3 = (p[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (p[1] - a[1]);
	bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
	return !(neg && pos);
}

/* Hauteur du centre : moyenne des hauteurs des bases, pondérée par l'inverse du carré de la distance. */
static double hauteur(double lat, double lon)
{
	double s = 0.0, w = 0.0;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		double d = distance_km(lat, lon, mh_demo_bases[i].lat, mh_demo_bases[i].lon);
		if (d < 0.5)
			return mh_demo_bases[i].h;
		s += mh_demo_bases[i].h / (d * d);
		w += 1.0 / (d * d);
	}
	return w > 0.0 ? s / w : 0.0;
}

static double ecart(int i, int j)
{
	return distance_km(mh_demo_bases[i].lat, mh_demo_bases[i].lon, mh_demo_bases[j].lat, mh_demo_bases[j].lon);
}

/* Triangle de bases qui contient (lat, lon) : parmi les bases b[0..n-1] (les plus proches), trois
 * bases distantes deux à deux d'au plus MH_DEMO_VBS_GRAPPE_KM ; le plus petit périmètre l'emporte.
 * Vrai si un tel triangle existe (t[0..2]). */
static bool triangle(double lat, double lon, const int *b, int n, int t[3])
{
	double xy[TRI_MAX][2], p[2] = {0.0, 0.0}, k = KM_PAR_DEG * cos(rad(lat)), meilleur = 1e18;
	for (int i = 0; i < n; i++) {
		xy[i][0] = (mh_demo_bases[b[i]].lon - lon) * k;
		xy[i][1] = (mh_demo_bases[b[i]].lat - lat) * KM_PAR_DEG;
	}
	for (int i = 0; i < n; i++)
		for (int j = i + 1; j < n; j++) {
			double ij = ecart(b[i], b[j]);
			if (ij > MH_DEMO_VBS_GRAPPE_KM)
				continue;
			for (int m = j + 1; m < n; m++) {
				double im = ecart(b[i], b[m]), jm = ecart(b[j], b[m]);
				if (im > MH_DEMO_VBS_GRAPPE_KM || jm > MH_DEMO_VBS_GRAPPE_KM || ij + im + jm >= meilleur ||
				    !dans_triangle(p, xy[i], xy[j], xy[m]))
					continue;
				meilleur = ij + im + jm;
				t[0] = b[i];
				t[1] = b[j];
				t[2] = b[m];
			}
		}
	return meilleur < 1e18;
}

void mh_demo_vbs_decider(double lat, double lon, mh_demo_vbs_dec *d)
{
	*d = (mh_demo_vbs_dec){.hull = -1};
	mh_demo_vbs_tuile(lat, lon, &d->row, &d->col);
	mh_demo_vbs_centre(d->row, d->col, &d->clat, &d->clon);
	snprintf(d->tile, sizeof d->tile, "H%+05d%+05d", d->row, d->col);
	d->staid = 1 + ((d->row * 64 + d->col) % 4095 + 4095) % 4095;
	d->h = arrondi(hauteur(d->clat, d->clon), 10.0);
	/* Bases qui diffusent, de la plus proche à la plus lointaine (tri par insertion). */
	int ordre[MH_DEMO_NB_BASES], n = 0;
	double dist[MH_DEMO_NB_BASES];
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		if (!mh_demo_vbs_utilisable(i))
			continue;
		double di = distance_km(d->clat, d->clon, mh_demo_bases[i].lat, mh_demo_bases[i].lon);
		int k = n++;
		while (k > 0 && dist[k - 1] > di) {
			dist[k] = dist[k - 1];
			ordre[k] = ordre[k - 1];
			k--;
		}
		dist[k] = di;
		ordre[k] = i;
	}
	if (n == 0 || dist[0] > MH_DEMO_VBS_HORS_KM) {
		d->rule = "R0";
		snprintf(d->reason, sizeof d->reason, "no bases within %.0f km", MH_DEMO_VBS_HORS_KM);
		return;
	}
	d->nearest_km = arrondi(dist[0], 10.0);
	d->nb = 1;
	d->bases[0] = ordre[0];
	if (dist[0] < MH_DEMO_VBS_DIRECT_KM) {
		d->rule = "R1";
		snprintf(d->reason, sizeof d->reason, "nearest base %.1f km: direct RTK", dist[0]);
		return;
	}
	int voisines = 0;
	while (voisines < n && voisines < TRI_MAX && dist[voisines] <= MH_DEMO_VBS_GRAPPE_KM)
		voisines++;
	if (voisines < 3) {
		d->rule = "R0";
		snprintf(d->reason, sizeof d->reason, "density too low: %d bases within %.0f km", voisines, MH_DEMO_VBS_GRAPPE_KM);
		return;
	}
	int t[3] = {-1, -1, -1};
	if (!triangle(d->clat, d->clon, ordre, voisines, t)) {
		d->rule = "R5";
		d->hull = 0;
		snprintf(d->reason, sizeof d->reason, "outside the hull of %d bases", voisines);
		return;
	}
	/* Grappe, de la plus proche à la plus lointaine (maître : la plus proche) : le triangle, et au
	 * plus deux autres voisines, à moins de MH_DEMO_VBS_GRAPPE_KM de chaque base du triangle. */
	d->hull = 1;
	d->served = true;
	d->nb = 0;
	int autres = 0;
	for (int k = 0; k < voisines; k++) {
		bool dans = ordre[k] == t[0] || ordre[k] == t[1] || ordre[k] == t[2];
		bool proche = ecart(ordre[k], t[0]) <= MH_DEMO_VBS_GRAPPE_KM && ecart(ordre[k], t[1]) <= MH_DEMO_VBS_GRAPPE_KM &&
			      ecart(ordre[k], t[2]) <= MH_DEMO_VBS_GRAPPE_KM;
		if (dans || (proche && autres < MH_DEMO_VBS_GRAPPE_MAX - 3)) {
			d->bases[d->nb++] = ordre[k];
			autres += !dans;
		}
	}
	bool meme = true, f9p = true;
	for (int k = 0; k < d->nb; k++) {
		meme = meme && REC_BASE[d->bases[k] % 12] == REC_BASE[d->bases[0] % 12];
		f9p = f9p && !strcmp(mh_demo_vbs_famille(d->bases[k]), "f9p");
		for (int m = k + 1; m < d->nb; m++)
			d->longest_km = fmax(d->longest_km, ecart(d->bases[k], d->bases[m]));
	}
	d->longest_km = arrondi(d->longest_km, 10.0);
	d->rule = f9p ? "R3" : meme ? "R2" : "R4";
	snprintf(d->reason, sizeof d->reason, "%s", f9p ? "all-F9P cluster" : meme ? "homogeneous cluster" : "mixed cluster");
	d->family = mh_demo_vbs_famille(d->bases[0]);
}

void mh_demo_vbs_rover_a(int k, int64_t t, double *lat, double *lon)
{
	double r = ROVERS_VBS[k].rayon, a = 0.0;
	if (r > 0.0) {
		double periode = 2.0 * PI * r / (ROVERS_VBS[k].v_kmh / 3.6);
		int64_t p = (int64_t)periode;
		int64_t ph = p > 0 ? ((t + (int64_t)k * 613) % p + p) % p : 0;
		a = 2.0 * PI * (double)ph / periode;
	}
	*lat = ROVERS_VBS[k].lat + r * cos(a) / 1000.0 / KM_PAR_DEG;
	*lon = ROVERS_VBS[k].lon + r * sin(a) / 1000.0 / (KM_PAR_DEG * cos(rad(ROVERS_VBS[k].lat)));
}

/* ------------------------------------------------------------------ JSON */

/* jansson : json_object_set_new libère la valeur en cas d'échec. */
static int poser(json_t *o, const char *k, json_t *v)
{
	return v && json_object_set_new(o, k, v) == 0 ? 0 : -1;
}

static int ajouter(json_t *a, json_t *v)
{
	return v && json_array_append_new(a, v) == 0 ? 0 : -1;
}

static json_t *quand(int64_t t)
{
	time_t s = (time_t)t;
	struct tm tm;
	if (!gmtime_r(&s, &tm))
		return json_null();
	char b[96];
	snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d+00:00", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
		 tm.tm_min, tm.tm_sec);
	return json_string(b);
}

static json_t *ou_null_reel(bool a, double v)
{
	return a ? json_real(v) : json_null();
}

/* Tuile de la couverture (forme de GET /api/v1/vbs/coverage). */
static json_t *tuile_json(const mh_demo_vbs_dec *d)
{
	return json_pack("{s:s, s:f, s:f, s:f, s:i, s:b, s:s, s:s, s:f, s:o, s:o, s:o, s:o, s:o, s:b}", "tile", d->tile, "clat",
			 arrondi(d->clat, 1e5), "clon", arrondi(d->clon, 1e5), "h", d->h, "staid", d->staid, "served", d->served,
			 "rule", d->rule, "reason", d->reason, "nearest_km", d->nearest_km, "family",
			 d->family ? json_string(d->family) : json_null(), "master",
			 d->served ? json_string(mh_demo_bases[d->bases[0]].mp) : json_null(), "naux",
			 d->served ? json_integer(d->nb - 1) : json_null(), "longest_km", ou_null_reel(d->served, d->longest_km),
			 "inside_hull", d->hull < 0 ? json_null() : json_boolean(d->hull == 1), "demo", 1);
}

int mh_demo_vbs_decision(json_t **out, double lat, double lon)
{
	*out = nullptr;
	mh_demo_vbs_dec d;
	mh_demo_vbs_decider(lat, lon, &d);
	json_t *bases = json_array();
	if (!bases)
		return -1;
	for (int k = 0; k < d.nb; k++) {
		int i = d.bases[k];
		const char *role = d.served ? (k == 0 ? "MASTER" : "AUX") : "NEAR";
		if (ajouter(bases, json_pack("{s:s, s:s, s:s, s:s, s:b}", "mp", mh_demo_bases[i].mp, "frame", "ETRF2000", "rec",
					     mh_demo_vbs_recepteur(i), "role", role, "demo", 1)) != 0) {
			json_decref(bases);
			return -1;
		}
	}
	double master_km = d.nb > 0 ? arrondi(distance_km(d.clat, d.clon, mh_demo_bases[d.bases[0]].lat,
							  mh_demo_bases[d.bases[0]].lon),
					      10.0)
				    : 0.0;
	char raw[256];
	snprintf(raw, sizeof raw, "FICTIF (mode démonstration, vbsd n'est pas appelé) : tile %s %s %s : %s", d.tile, d.rule,
		 d.served ? "served" : "refused", d.reason);
	*out = json_pack("{s:s, s:i, s:f, s:f, s:f, s:s, s:b, s:s, s:o, s:o, s:o, s:o, s:o, s:o, s:n, s:n, s:n, s:o, s:n, s:n, "
			 "s:s, s:b}",
			 "tile", d.tile, "staid", d.staid, "centre_lat", arrondi(d.clat, 1e5), "centre_lon", arrondi(d.clon, 1e5),
			 "h", d.h, "rule", d.rule, "served", d.served, "reason", d.reason, "nearest_km",
			 ou_null_reel(d.nb > 0, d.nearest_km), "bases", bases, "master",
			 d.served ? json_string(mh_demo_bases[d.bases[0]].mp) : json_null(), "naux",
			 d.served ? json_integer(d.nb - 1) : json_null(), "longest_km", ou_null_reel(d.served, d.longest_km),
			 "inside_hull", d.hull < 0 ? json_null() : json_boolean(d.hull == 1), "recipe", "extrapolation_km",
			 "leverage", "master_km", ou_null_reel(d.nb > 0, master_km), "backup", "test", "raw", raw, "demo", 1);
	return *out ? 0 : -1;
}

/* Couverture : toutes les tuiles à moins de MH_DEMO_VBS_BORD_KM d'une base qui diffuse. */
static int couverture(json_t *tiles, int *nb_servies)
{
	double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		la0 = fmin(la0, mh_demo_bases[i].lat);
		la1 = fmax(la1, mh_demo_bases[i].lat);
		lo0 = fmin(lo0, mh_demo_bases[i].lon);
		lo1 = fmax(lo1, mh_demo_bases[i].lon);
	}
	double m_lat = MH_DEMO_VBS_BORD_KM / KM_PAR_DEG + 0.2, m_lon = MH_DEMO_VBS_BORD_KM / (KM_PAR_DEG * 0.6) + 0.2;
	int r0, r1, c0, c1, inutile;
	mh_demo_vbs_tuile(la0 - m_lat, lo0 - m_lon, &r0, &inutile);
	mh_demo_vbs_tuile(la1 + m_lat, lo0 - m_lon, &r1, &inutile);
	mh_demo_vbs_tuile(la0 - m_lat, lo0 - m_lon, &inutile, &c0);
	mh_demo_vbs_tuile(la0 - m_lat, lo1 + m_lon, &inutile, &c1);
	int n = 0;
	*nb_servies = 0;
	for (int r = r0; r <= r1; r++)
		for (int c = c0 - 1; c <= c1 + 1; c++) {
			double lat, lon, proche = 1e9;
			mh_demo_vbs_centre(r, c, &lat, &lon);
			for (int i = 0; i < MH_DEMO_NB_BASES; i++)
				if (mh_demo_diffuse(i))
					proche = fmin(proche, distance_km(lat, lon, mh_demo_bases[i].lat, mh_demo_bases[i].lon));
			if (proche > MH_DEMO_VBS_BORD_KM)
				continue;
			if (n >= MH_DEMO_VBS_TUILES_MAX)
				return 0;
			mh_demo_vbs_dec d;
			mh_demo_vbs_decider(lat, lon, &d);
			if (ajouter(tiles, tuile_json(&d)) != 0)
				return -1;
			n++;
			*nb_servies += d.served;
		}
	return 0;
}

static json_t *etat_json(int nb_rovers)
{
	int incl = 0, conf = 0, direct = 0;
	json_t *fam = json_object();
	if (!fam)
		return nullptr;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		incl++;
		direct += mh_demo_diffuse(i);
		conf++;
		{
			json_t *e = json_object_get(fam, mh_demo_vbs_famille(i));
			if (poser(fam, mh_demo_vbs_famille(i), json_integer(e ? json_integer_value(e) + 1 : 1)) != 0) {
				json_decref(fam);
				return nullptr;
			}
		}
	}
	return json_pack("{s:b, s:b, s:s, s:s, s:s, s:i, s:b, s:{s:n, s:{s:b}, s:{s:b}}, s:{s:i, s:i, s:i, s:i, s:o}, "
			 "s:{s:i, s:i, s:i}}",
			 "enabled", 1, "demo", 1, "mountpoint", MH_DEMO_VBS_POINT, "tiles", "hex", "frame", "ETRF2000", "live_after_s", 30,
			 "decide_available", 1, "files", "dir", "base_cache", "present", 0, "coordinates", "present", 0, "bases",
			 "total", MH_DEMO_NB_BASES, "included", incl, "trusted", conf, "live", direct, "families", fam, "sessions",
			 "rovers_vbs", nb_rovers, "rovers_on_mountpoint", nb_rovers, "vbsd_feeds", direct);
}

int mh_demo_vbs_vue(json_t **out, int64_t t, bool tuiles)
{
	*out = nullptr;
	json_t *doc = json_object(), *tiles = tuiles ? json_array() : json_null(), *cov = nullptr;
	int servies = 0;
	if (!doc || !tiles || (tuiles && couverture(tiles, &servies) != 0))
		goto echec;
	/* Calcul « refait » toutes les dix minutes : l'heure affichée avance comme celle d'un vrai VBS. */
	cov = json_pack("{s:o, s:b, s:o}", "computed_at", quand(t - (t % 600 + 600) % 600 - 120), "demo", 1, "tiles", tiles);
	tiles = nullptr;
	if (!cov)
		goto echec;
	if (poser(doc, "active", json_true()) != 0 || poser(doc, "demo", json_true()) != 0 ||
	    poser(doc, "status", etat_json(MH_DEMO_VBS_NB_ROVERS)) != 0 || poser(doc, "coverage", cov) != 0)
		goto echec;
	json_t *sondes = json_array(), *bases = json_array(), *rovers = json_array();
	if (poser(doc, "probes", sondes) != 0 || poser(doc, "bases", bases) != 0 || poser(doc, "rovers", rovers) != 0)
		goto echec;
	for (int k = 0; k < MH_DEMO_VBS_NB_SONDES; k++) {
		mh_demo_vbs_dec d;
		mh_demo_vbs_decider(SONDES[k].lat, SONDES[k].lon, &d);
		if (ajouter(sondes, json_pack("{s:i, s:s, s:f, s:f, s:f, s:b, s:s, s:s, s:s, s:b}", "id", k + 1, "name",
					      SONDES[k].nom, "lat", SONDES[k].lat, "lon", SONDES[k].lon, "alt", SONDES[k].alt,
					      "enabled", 1, "state", d.served ? "synthesised" : "nearest", "tile", d.tile, "rule",
					      d.rule, "demo", 1)) != 0)
			goto echec;
	}
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		const mh_demo_base *b = &mh_demo_bases[i];
		if (ajouter(bases, json_pack("{s:s, s:s, s:f, s:f, s:f, s:s, s:s, s:s, s:b, s:b, s:b, s:b}", "mp", b->mp, "lieu",
					     b->lieu, "lat", b->lat, "lon", b->lon, "h", b->h, "receiver", mh_demo_vbs_recepteur(i),
					     "family", mh_demo_vbs_famille(i), "frame", "ETRF2000", "included", 1, "trusted",
					     1, "live", mh_demo_diffuse(i), "demo", 1)) != 0)
			goto echec;
	}
	for (int k = 0; k < MH_DEMO_VBS_NB_ROVERS; k++) {
		double lat, lon;
		mh_demo_vbs_rover_a(k, t, &lat, &lon);
		mh_demo_vbs_dec d;
		mh_demo_vbs_decider(lat, lon, &d);
		const mh_demo_base *m = &mh_demo_bases[d.bases[0]];
		/* Positions arrondies comme les vraies (0,001°). */
		if (ajouter(rovers, json_pack("{s:s, s:s, s:f, s:f, s:s, s:s, s:b, s:s, s:i, s:f, s:i, s:i, s:b}", "name",
					      ROVERS_VBS[k].nom, "label", ROVERS_VBS[k].label, "lat", arrondi(lat, 1e3), "lon",
					      arrondi(lon, 1e3), "tile", d.tile, "rule", d.rule, "served", d.served, "master",
					      m->mp, "naux", d.served ? d.nb - 1 : 0, "master_km",
					      arrondi(distance_km(lat, lon, m->lat, m->lon), 10.0), "quality", ROVERS_VBS[k].qualite,
					      "session_s", 1200 + 977 * k, "demo", 1)) != 0)
			goto echec;
	}
	*out = doc;
	return 0;
echec:
	json_decref(tiles);
	json_decref(doc);
	return -1;
}
