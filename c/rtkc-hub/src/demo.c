/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mode démonstration (demo.h) : bases et rovers fictifs, et leur ajout aux réponses lues par Vigie.
 * Partie pure : ni base de données, ni réseau, ni horloge (l'heure est donnée par l'appelant).
 * Tout est inventé ; les lieux sont des villes connues, sans aucune donnée d'un vrai réseau.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "demo.h"
#include "demo_calculs.h"
#include "score_base.h"
#include "gnss_codec/gc_geo.h"

/* clang-format off */
const mh_demo_base mh_demo_bases[MH_DEMO_NB_BASES] = {
	{"DEMO01", "Démo Rennes (fictive)",    "FRA", 48.117, -1.678,  85.0, "active",   0,     94, "roof"},
	{"DEMO02", "Démo Nantes (fictive)",    "FRA", 47.218, -1.554,  60.0, "active",   0,     91, "roof"},
	{"DEMO03", "Démo Bordeaux (fictive)",  "FRA", 44.838, -0.579,  65.0, "active",   0,     89, "ground_mast"},
	{"DEMO04", "Démo Toulouse (fictive)",  "FRA", 43.605,  1.444, 195.0, "degraded", 0,     58, "roof"},
	{"DEMO05", "Démo Lyon (fictive)",      "FRA", 45.764,  4.836, 225.0, "active",   0,     93, "roof"},
	{"DEMO06", "Démo Dijon (fictive)",     "FRA", 47.322,  5.041, 295.0, "active",   0,     90, "pylon"},
	{"DEMO07", "Démo Lille (fictive)",     "FRA", 50.629,  3.057,  75.0, "active",   0,     92, "roof"},
	{"DEMO08", "Démo Reims (fictive)",     "FRA", 49.258,  4.032, 135.0, "active",   10800, 41, "ground_mast"},
	{"DEMO09", "Démo Marseille (fictive)", "FRA", 43.296,  5.370,  95.0, "active",   0,     88, "coast"},
	{"DEMO10", "Démo Namur (fictive)",     "BEL", 50.467,  4.867, 135.0, "active",   0,     90, "roof"},
	{"DEMO11", "Démo Lausanne (fictive)",  "CHE", 46.519,  6.632, 545.0, "active",   0,     91, "roof"},
	{"DEMO12", "Démo Gérone (fictive)",    "ESP", 41.979,  2.821, 125.0, "active",   0,     87, "ground_mast"},
};

const mh_demo_rover mh_demo_rovers[MH_DEMO_NB_ROVERS] = {
	{"Démo tracteur 1",    "DémoAgri 3.2",   "agricole", "Engin agricole", "agricole", "terre", 5, 47.250,  5.120,  20.0,   8.0,  215.0,    3.0,    600.0, 4, nullptr, nullptr},
	{"Démo tracteur 2",    "DémoAgri 3.2",   "agricole", "Engin agricole", "agricole", "terre", 3, 43.700,  1.300,  75.0,  12.0,  170.0,    3.0,    800.0, 5, nullptr, nullptr},
	{"Démo tracteur 3",    "DémoAgri 3.2",   "agricole", "Engin agricole", "agricole", "terre", 0, 48.050, -1.550, 130.0,   6.0,  105.0,    3.0,    400.0, 4, nullptr, nullptr},
	{"Démo tracteur 4",    "DémoAgri 3.2",   "agricole", "Engin agricole", "agricole", "terre", 4, 45.900,  4.970, 160.0,  10.0,  265.0,    3.0,    700.0, 4, nullptr, nullptr},
	{"Démo moissonneuse",  "DémoAgri 3.2",   "agricole", "Engin agricole", "agricole", "terre", 2, 44.720, -0.380,  45.0,  14.0,  110.0,    4.0,    900.0, 2, nullptr, nullptr},
	{"Démo géomètre 1",    "DémoSurvey 1.8", "geometre", "Géomètre", "statique", "terre", 4, 45.758,  4.851,   0.0,   1.5,  172.0,    1.8,     60.0, 4, nullptr, nullptr},
	{"Démo géomètre 2",    "DémoSurvey 1.8", "geometre", "Géomètre", "statique", "terre", 1, 47.205, -1.520,  90.0,   1.0,   28.0,    1.8,     40.0, 5, nullptr, nullptr},
	{"Démo randonneur",    "DémoTrek 2.0",   "a_pied", "À pied", "pieton", "terre", 10, 46.560,  6.700,  60.0,   4.0,  720.0,    1.2,   1500.0, 4, nullptr, nullptr},
	{"Démo drone 1",       "DémoDrone 5.0",  "drone", "Drone", "drone", "air",  2, 44.900, -0.320,   0.0,  40.0,  140.0,   90.0,   -350.0, 4, nullptr, nullptr},
	{"Démo drone 2",       "DémoDrone 5.0",  "drone", "Drone", "drone", "air",  8, 43.360,  5.450,   0.0,  55.0,  260.0,  120.0,   -500.0, 5, nullptr, nullptr},
	{"Démo drone 3",       "DémoDrone 5.0",  "drone", "Drone", "drone", "air",  9, 50.430,  4.820,   0.0,  32.0,  230.0,   60.0,   -250.0, 4, nullptr, nullptr},
	{"Démo bateau 1",      "DémoMarine 2.4", "bateau", "Bateau", "vehicule", "mer", 0, 48.750, -2.150,  80.0,  20.0,    0.0,    0.0,   8000.0, 5, "Manche", "English Channel"},
	{"Démo bateau 2",      "DémoMarine 2.4", "bateau", "Bateau", "vehicule", "mer", 8, 43.180,  5.250, 100.0,  25.0,    0.0,    0.0,  10000.0, 4, "mer Méditerranée", "Mediterranean Sea"},
	{"Démo bateau 3",      "DémoMarine 2.4", "bateau", "Bateau", "vehicule", "mer", 2, 44.600, -1.450,   0.0,  12.0,    0.0,    0.0,   6000.0, 2, "golfe de Gascogne", "Bay of Biscay"},
	{"Démo avion 1",       "DémoAéro 1.1",   "aviation", "Aviation", "mobile", "air", 3, 43.550,  1.800, 110.0, 190.0, 1500.0, 1300.0,  60000.0, 5, nullptr, nullptr},
	{"Démo avion 2",       "DémoAéro 1.1",   "aviation", "Aviation", "mobile", "air", 5, 46.600,  4.950,  10.0, 230.0, 2600.0, 2350.0,  90000.0, 2, nullptr, nullptr},
	{"Démo voiture 1",     "DémoAuto 4.0",   "voiture", "Voiture", "vehicule", "terre", 6, 50.580,  3.100,  30.0,  70.0,   35.0,    1.5,  15000.0, 4, nullptr, nullptr},
	{"Démo voiture 2",     "DémoAuto 4.0",   "voiture", "Voiture", "vehicule", "terre", 11, 41.930,  2.850, 200.0,  90.0,   95.0,    1.5,  20000.0, 5, nullptr, nullptr},
	{"Démo chantier",      "DémoTP 1.3",     "travaux_publics", "Travaux publics", "mobile", "terre", 1, 47.260, -1.620,  90.0,   6.0,   25.0,    2.5,    300.0, 4, nullptr, nullptr},
	{"Démo balise",        "DémoFixe 1.0",   "position_fixe", "Position fixe", "position_fixe", "terre", 5, 47.330,  5.060,   0.0,   0.0,  250.0,    2.0,      0.0, 4, nullptr, nullptr},
};
/* clang-format on */

#define PI 3.14159265358979323846
#define M_PAR_DEG 111320.0

/* Graine fixe : bruit déterministe dans [0, 1) pour (i, k). */
static double bruit(uint64_t i, uint64_t k)
{
	uint64_t z = 0x5EEDDE30ULL ^ (i * 0x9E3779B97F4A7C15ULL) ^ (k * 0xBF58476D1CE4E5B9ULL);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	z ^= z >> 31;
	return (double)(z >> 11) / 9007199254740992.0;
}

static double arrondi(double v, int n)
{
	double k = n == 0 ? 1.0 : n == 1 ? 10.0 : n == 2 ? 100.0 : n == 3 ? 1000.0 : 10000.0;
	return round(v * k) / k;
}

static int64_t posmod(int64_t a, int64_t m)
{
	int64_t r = a % m;
	return r < 0 ? r + m : r;
}

static double distance_km(double la1, double lo1, double la2, double lo2)
{
	double p1 = la1 * PI / 180.0, p2 = la2 * PI / 180.0, dp = p2 - p1, dl = (lo2 - lo1) * PI / 180.0;
	double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
	return 6371.0 * 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
}

/* ------------------------------------------------------------------ taille du jeu (banc de charge)
 *
 * Par défaut : les 12 bases et 20 rovers ci-dessus. Pour un banc de charge (MH_MODE_DEMO_TAILLE,
 * routes_demo.c), le jeu est agrandi au démarrage : les 12 et 20 d'abord, puis des bases et des rovers
 * inventés, tous tirés de leur seul numéro (même numéro, même objet, quelle que soit la taille). Les
 * bases se groupent autour de villes connues (la moitié en France, un quart en Europe de l'Ouest, le
 * reste ailleurs dans le monde) ; chaque rover travaille près d'une base, les bateaux au large d'un
 * port, les avions et les drones dans les airs. */

typedef struct {
	const char *nom, *pays;
	double lat, lon, h, poids, rayon_km;
} mh_demo_ville;

/* clang-format off */
static const mh_demo_ville VILLES[] = {
	/* France */
	{"Paris", "FRA", 48.857, 2.352, 60, 9, 35},          {"Lyon", "FRA", 45.764, 4.836, 220, 4, 25},
	{"Marseille", "FRA", 43.296, 5.370, 80, 3, 15},      {"Toulouse", "FRA", 43.605, 1.444, 190, 4, 30},
	{"Bordeaux", "FRA", 44.838, -0.579, 60, 4, 30},      {"Nantes", "FRA", 47.218, -1.554, 50, 3, 30},
	{"Rennes", "FRA", 48.117, -1.678, 80, 3, 30},        {"Lille", "FRA", 50.629, 3.057, 70, 3, 20},
	{"Strasbourg", "FRA", 48.573, 7.752, 190, 3, 20},    {"Montpellier", "FRA", 43.611, 3.877, 80, 2, 15},
	{"Nice", "FRA", 43.710, 7.262, 100, 1.5, 10},        {"Grenoble", "FRA", 45.188, 5.724, 260, 2, 15},
	{"Dijon", "FRA", 47.322, 5.041, 290, 2, 30},         {"Reims", "FRA", 49.258, 4.032, 130, 2, 35},
	{"Rouen", "FRA", 49.443, 1.099, 90, 2, 30},          {"Caen", "FRA", 49.182, -0.371, 70, 2, 25},
	{"Brest", "FRA", 48.390, -4.486, 90, 1.2, 12},       {"Clermont-Ferrand", "FRA", 45.778, 3.087, 450, 2, 30},
	{"Limoges", "FRA", 45.833, 1.262, 330, 1.5, 35},     {"Tours", "FRA", 47.394, 0.685, 100, 2, 35},
	{"Orléans", "FRA", 47.903, 1.909, 150, 2, 35},       {"Chartres", "FRA", 48.446, 1.489, 190, 2, 30},
	{"Amiens", "FRA", 49.894, 2.296, 110, 1.5, 35},      {"Metz", "FRA", 49.119, 6.176, 230, 1.5, 25},
	{"Nancy", "FRA", 48.692, 6.184, 250, 1.5, 25},       {"Besançon", "FRA", 47.238, 6.024, 300, 1.5, 25},
	{"Poitiers", "FRA", 46.580, 0.340, 160, 1.5, 35},    {"La Rochelle", "FRA", 46.160, -1.151, 50, 1, 12},
	{"Pau", "FRA", 43.295, -0.370, 250, 1, 25},          {"Perpignan", "FRA", 42.699, 2.895, 80, 1, 15},
	{"Ajaccio", "FRA", 41.920, 8.738, 90, 0.6, 12},      {"Le Mans", "FRA", 48.006, 0.199, 120, 1.5, 30},
	{"Angers", "FRA", 47.473, -0.551, 90, 1.5, 30},      {"Avignon", "FRA", 43.949, 4.806, 100, 1.5, 25},
	{"Troyes", "FRA", 48.297, 4.074, 160, 1, 35},        {"Bourges", "FRA", 47.081, 2.399, 200, 1, 35},
	{"Agen", "FRA", 44.203, 0.616, 100, 1, 30},          {"Valence", "FRA", 44.933, 4.892, 180, 1, 20},
	{"Annecy", "FRA", 45.899, 6.129, 500, 1, 12},        {"Saint-Denis (La Réunion)", "FRA", -20.940, 55.480, 150, 0.4, 10},
	/* Europe de l'Ouest */
	{"Bruxelles", "BEL", 50.850, 4.352, 110, 2, 25},     {"Anvers", "BEL", 51.219, 4.402, 60, 1, 20},
	{"Genève", "CHE", 46.204, 6.143, 420, 1, 10},        {"Zurich", "CHE", 47.377, 8.541, 460, 1.5, 20},
	{"Barcelone", "ESP", 41.420, 2.120, 100, 2, 15},     {"Madrid", "ESP", 40.417, -3.704, 700, 2, 35},
	{"Valence (Espagne)", "ESP", 39.470, -0.420, 60, 1, 15}, {"Séville", "ESP", 37.389, -5.984, 60, 1, 30},
	{"Lisbonne", "PRT", 38.760, -9.140, 100, 1, 12},     {"Porto", "PRT", 41.158, -8.580, 140, 1, 15},
	{"Berlin", "DEU", 52.520, 13.405, 90, 1.5, 30},      {"Munich", "DEU", 48.137, 11.576, 560, 1.5, 30},
	{"Francfort", "DEU", 50.110, 8.682, 150, 1.5, 30},   {"Hambourg", "DEU", 53.551, 9.994, 60, 1, 25},
	{"Cologne", "DEU", 50.938, 6.960, 100, 1.5, 25},     {"Amsterdam", "NLD", 52.370, 4.950, 40, 1.5, 15},
	{"Rotterdam", "NLD", 51.924, 4.520, 40, 1, 15},      {"Londres", "GBR", 51.507, -0.128, 70, 2, 30},
	{"Manchester", "GBR", 53.481, -2.243, 90, 1, 25},    {"Dublin", "IRL", 53.350, -6.330, 70, 1, 15},
	{"Milan", "ITA", 45.464, 9.190, 170, 1.5, 30},       {"Turin", "ITA", 45.070, 7.687, 290, 1, 25},
	{"Rome", "ITA", 41.903, 12.520, 80, 1, 25},          {"Vienne", "AUT", 48.208, 16.373, 220, 1, 25},
	{"Luxembourg", "LUX", 49.611, 6.130, 340, 0.5, 15},  {"Copenhague", "DNK", 55.676, 12.500, 50, 0.6, 15},
	/* Reste du monde */
	{"New York", "USA", 40.780, -73.900, 60, 1, 25},     {"Chicago", "USA", 41.878, -87.700, 230, 1, 30},
	{"Des Moines", "USA", 41.587, -93.625, 300, 1.5, 80}, {"Los Angeles", "USA", 34.052, -118.244, 120, 1, 30},
	{"Montréal", "CAN", 45.502, -73.600, 70, 1, 25},     {"Québec", "CAN", 46.813, -71.250, 90, 0.5, 20},
	{"São Paulo", "BRA", -23.551, -46.633, 790, 1, 35},  {"Buenos Aires", "ARG", -34.604, -58.450, 50, 0.8, 30},
	{"Mexico", "MEX", 19.433, -99.133, 2250, 0.7, 30},   {"Sydney", "AUS", -33.869, 151.150, 60, 1, 25},
	{"Melbourne", "AUS", -37.814, 144.963, 60, 0.8, 30}, {"Auckland", "NZL", -36.848, 174.763, 70, 0.4, 15},
	{"Tokyo", "JPN", 35.690, 139.692, 80, 1, 25},        {"Séoul", "KOR", 37.567, 126.978, 70, 0.6, 20},
	{"Pékin", "CHN", 39.904, 116.407, 90, 0.6, 35},      {"Bombay", "IND", 19.076, 72.878, 50, 0.6, 15},
	{"Le Cap", "ZAF", -33.925, 18.480, 80, 0.5, 15},     {"Nairobi", "KEN", -1.292, 36.822, 1800, 0.4, 25},
	{"Casablanca", "MAR", 33.573, -7.590, 90, 0.6, 20},  {"Dakar", "SEN", 14.716, -17.450, 50, 0.4, 10},
	{"Oslo", "NOR", 59.914, 10.752, 80, 0.4, 20},        {"Stockholm", "SWE", 59.329, 18.069, 60, 0.4, 20},
	{"Varsovie", "POL", 52.230, 21.012, 140, 0.6, 30},   {"Istanbul", "TUR", 41.008, 28.978, 120, 0.5, 20},
	{"Santiago", "CHL", -33.449, -70.669, 600, 0.4, 25}, {"Reykjavik", "ISL", 64.147, -21.942, 60, 0.2, 10},
};
#define NB_VILLES ((int)(sizeof VILLES / sizeof VILLES[0]))

/* Zones de mer des bateaux, avec le port dont une base les sert (rang dans VILLES). */
typedef struct {
	const char *nom, *nom_en;
	double lat, lon, etendue;
	const char *port; /* ville (VILLES) dont une base sert la zone */
} mh_demo_mer;

static const mh_demo_mer MERS[] = {
	{"Manche", "English Channel", 49.650, -0.800, 0.20, "Caen"},
	{"golfe de Gascogne", "Bay of Biscay", 44.900, -1.700, 0.25, "Bordeaux"},
	{"mer d'Iroise", "Iroise Sea", 48.250, -5.050, 0.12, "Brest"},
	{"mer Méditerranée", "Mediterranean Sea", 42.950, 5.400, 0.20, "Marseille"},
	{"mer Ligure", "Ligurian Sea", 43.450, 7.800, 0.15, "Nice"},
	{"mer du Nord", "North Sea", 52.300, 3.900, 0.20, "Rotterdam"},
	{"mer d'Irlande", "Irish Sea", 53.400, -5.700, 0.20, "Dublin"},
	{"mer des Baléares", "Balearic Sea", 41.100, 2.600, 0.20, "Barcelone"},
	{"océan Atlantique", "Atlantic Ocean", 38.600, -9.600, 0.15, "Lisbonne"},
	{"mer Tyrrhénienne", "Tyrrhenian Sea", 41.600, 12.000, 0.15, "Rome"},
	{"océan Atlantique", "Atlantic Ocean", 40.300, -73.500, 0.20, "New York"},
	{"océan Pacifique", "Pacific Ocean", 33.600, -118.700, 0.20, "Los Angeles"},
	{"mer de Tasman", "Tasman Sea", -34.000, 151.600, 0.20, "Sydney"},
	{"océan Indien", "Indian Ocean", -20.700, 55.100, 0.10, "Saint-Denis (La Réunion)"},
};
/* clang-format on */
#define NB_MERS ((int)(sizeof MERS / sizeof MERS[0]))

/* Types de rovers inventés : part, vitesse nominale (km/h), longueur du trajet (m, < 0 : cercle),
 * hauteur au-dessus du sol (m). */
typedef struct {
	const char *mot, *famille, *kind, *label, *classe, *milieu;
	double part, vmin, vmax, lmin, lmax, hmin, hmax;
} mh_demo_type;

static const mh_demo_type TYPES[] = {
	{"tracteur", "DémoAgri 3.2", "agricole", "Engin agricole", "agricole", "terre", 0.26, 5.5, 13.5, 300, 1000, 3, 3},
	{"géomètre", "DémoSurvey 1.8", "geometre", "Géomètre", "statique", "terre", 0.12, 1.0, 2.0, 40, 80, 1.8, 1.8},
	{"randonneur", "DémoTrek 2.0", "a_pied", "À pied", "pieton", "terre", 0.05, 3.0, 5.0, 500, 1500, 1.2, 1.2},
	{"drone", "DémoDrone 5.0", "drone", "Drone", "drone", "air", 0.08, 32.0, 55.0, -500, -200, 40, 120},
	{"bateau", "DémoMarine 2.4", "bateau", "Bateau", "vehicule", "mer", 0.08, 11.0, 27.0, 4000, 10000, 0, 0},
	{"avion", "DémoAéro 1.1", "aviation", "Aviation", "mobile", "air", 0.03, 160.0, 235.0, 50000, 90000, 1100, 2900},
	{"voiture", "DémoAuto 4.0", "voiture", "Voiture", "vehicule", "terre", 0.22, 25.0, 115.0, 8000, 20000, 1.5, 1.5},
	{"chantier", "DémoTP 1.3", "travaux_publics", "Travaux publics", "mobile", "terre", 0.08, 3.0, 8.0, 200, 400, 2.5, 2.5},
	{"balise", "DémoFixe 1.0", "position_fixe", "Position fixe", "position_fixe", "terre", 0.08, 0.0, 0.0, 0, 0, 2.0, 2.0},
};
#define NB_TYPES ((int)(sizeof TYPES / sizeof TYPES[0]))

static int nb_b = MH_DEMO_NB_BASES, nb_r = MH_DEMO_NB_ROVERS;
static mh_demo_base *gen_b;   /* nullptr : jeu par défaut */
static mh_demo_rover *gen_r;
static int *clients_b;        /* rovers servis par chaque base (jeu agrandi) */
static char *pool;            /* textes inventés (points de montage, noms) */

int mh_demo_nb_bases(void)
{
	return nb_b;
}

int mh_demo_nb_rovers(void)
{
	return nb_r;
}

const mh_demo_base *mh_demo_base_n(int i)
{
	return gen_b ? &gen_b[i] : &mh_demo_bases[i];
}

const mh_demo_rover *mh_demo_rover_n(int i)
{
	return gen_r ? &gen_r[i] : &mh_demo_rovers[i];
}

#define BASE(i) mh_demo_base_n(i)
#define ROVER(i) mh_demo_rover_n(i)

void mh_demo_liberer(void)
{
	free(gen_b);
	free(gen_r);
	free(clients_b);
	free(pool);
	gen_b = nullptr;
	gen_r = nullptr;
	clients_b = nullptr;
	pool = nullptr;
	nb_b = MH_DEMO_NB_BASES;
	nb_r = MH_DEMO_NB_ROVERS;
}


/* Rang tiré selon les poids (somme `total`), pour u dans [0, 1). */
static int tirer_ville(double u)
{
	static double total;
	if (total == 0.0)
		for (int k = 0; k < NB_VILLES; k++)
			total += VILLES[k].poids;
	double s = u * total;
	for (int k = 0; k < NB_VILLES; k++) {
		s -= VILLES[k].poids;
		if (s < 0.0)
			return k;
	}
	return NB_VILLES - 1;
}

static int tirer_type(double u)
{
	for (int k = 0; k < NB_TYPES; k++) {
		u -= TYPES[k].part;
		if (u < 0.0)
			return k;
	}
	return NB_TYPES - 1;
}

/* Décalage de (lat, lon) de dn, de mètres vers le nord et l'est. */
static void decaler(double *lat, double *lon, double dn, double de)
{
	double c = cos(*lat * 3.14159265358979323846 / 180.0);
	*lat += dn / 111320.0;
	*lon += de / (111320.0 * (c < 0.05 ? 0.05 : c));
}

/* Écart gaussien de deux dimensions (écart type s, borné à 3 s) : (dn, de). */
static void gauss(uint64_t i, uint64_t k, double s, double *dn, double *de)
{
	double u = 1.0 - bruit(i, k), a = 2.0 * 3.14159265358979323846 * bruit(i, k + 1);
	double r = s * sqrt(-2.0 * log(u));
	if (r > 3.0 * s)
		r = 3.0 * s;
	*dn = r * cos(a);
	*de = r * sin(a);
}

static const char *const SITUATIONS[] = {"roof", "roof", "roof", "ground_mast", "ground_mast", "pylon", "coast", "roof"};

int mh_demo_taille(int64_t bases, int64_t rovers)
{
	if (bases < MH_DEMO_NB_BASES)
		bases = MH_DEMO_NB_BASES;
	if (bases > MH_DEMO_MAX_BASES)
		bases = MH_DEMO_MAX_BASES;
	if (rovers < MH_DEMO_NB_ROVERS)
		rovers = MH_DEMO_NB_ROVERS;
	if (rovers > MH_DEMO_MAX_ROVERS)
		rovers = MH_DEMO_MAX_ROVERS;
	mh_demo_liberer();
	if (bases == MH_DEMO_NB_BASES && rovers == MH_DEMO_NB_ROVERS)
		return 0;
	size_t nb = (size_t)bases, nr = (size_t)rovers;
	/* Textes : point de montage (10 octets) et nom de lieu (80 au plus) ; nom de rover (40 au plus). */
	size_t taille = nb * 96 + nr * 48, pris = 0;
	mh_demo_base *b = calloc(nb, sizeof *b);
	mh_demo_rover *r = calloc(nr, sizeof *r);
	int *cl = calloc(nb, sizeof *cl), *par_ville = calloc((size_t)NB_VILLES + 1, sizeof *par_ville);
	int *ville_de = calloc(nb, sizeof *ville_de), *rang = calloc(nb, sizeof *rang);
	char *p = malloc(taille);
	if (!b || !r || !cl || !par_ville || !ville_de || !rang || !p) {
		free(b);
		free(r);
		free(cl);
		free(par_ville);
		free(ville_de);
		free(rang);
		free(p);
		return -1;
	}
	memcpy(b, mh_demo_bases, sizeof mh_demo_bases);
	memcpy(r, mh_demo_rovers, sizeof mh_demo_rovers);
	int compte[NB_VILLES] = {0}, port[NB_MERS];
	for (int m = 0; m < NB_MERS; m++) {
		port[m] = -1;
		for (int v = 0; v < NB_VILLES; v++)
			if (!strcmp(VILLES[v].nom, MERS[m].port))
				port[m] = v;
	}
	for (size_t i = 0; i < MH_DEMO_NB_BASES; i++)
		ville_de[i] = -1;
	for (size_t i = MH_DEMO_NB_BASES; i < nb; i++) {
		uint64_t u = (uint64_t)i;
		int v = tirer_ville(bruit(u, 1));
		const mh_demo_ville *V = &VILLES[v];
		mh_demo_base *x = &b[i];
		double dn, de;
		gauss(u, 2, V->rayon_km * 1000.0 * 0.6, &dn, &de);
		x->lat = V->lat;
		x->lon = V->lon;
		decaler(&x->lat, &x->lon, dn, de);
		x->lat = arrondi(x->lat, 3);
		x->lon = arrondi(x->lon, 3);
		x->h = arrondi(V->h + 40.0 + bruit(u, 4) * 120.0, 1);
		x->pays = V->pays;
		double e = bruit(u, 5);
		x->etat = e < 0.05 ? "degraded" : "active";
		x->silence_s = bruit(u, 6) < 0.03 ? 600 + (int)(bruit(u, 7) * 86000.0) : 0;
		x->score = x->silence_s ? 30 + (int)(bruit(u, 8) * 20.0) : e < 0.05 ? 45 + (int)(bruit(u, 8) * 20.0) : 80 + (int)(bruit(u, 8) * 20.0);
		x->situation = V->h > 400.0 && bruit(u, 9) < 0.3 ? "mountain" : SITUATIONS[(int)(bruit(u, 9) * 8.0) & 7];
		char *mp = p + pris;
		int n = snprintf(mp, taille - pris, "DEMO%05zu", i + 1);
		pris += (size_t)n + 1;
		char *lieu = p + pris;
		n = snprintf(lieu, taille - pris, "Démo %s %d (fictive)", V->nom, ++compte[v]);
		pris += (size_t)n + 1;
		x->mp = mp;
		x->lieu = lieu;
		ville_de[i] = v;
		par_ville[v + 1]++;
	}
	/* Bases de chaque ville (tri par dénombrement) : un bateau est servi par une base de son port. */
	for (int v = 0; v < NB_VILLES; v++)
		par_ville[v + 1] += par_ville[v];
	{
		int pos[NB_VILLES];
		for (int v = 0; v < NB_VILLES; v++)
			pos[v] = par_ville[v];
		for (size_t i = MH_DEMO_NB_BASES; i < nb; i++)
			rang[pos[ville_de[i]]++] = (int)i;
	}
	for (size_t i = MH_DEMO_NB_ROVERS; i < nr; i++) {
		uint64_t u = (uint64_t)i + 1000000;
		const mh_demo_type *T = &TYPES[tirer_type(bruit(u, 1))];
		mh_demo_rover *x = &r[i];
		int base = (int)(bruit(u, 2) * (double)nb);
		if (base >= (int)nb)
			base = (int)nb - 1;
		double lat, lon, dn, de;
		const mh_demo_mer *M = nullptr;
		if (!strcmp(T->kind, "bateau")) {
			int m = (int)(bruit(u, 3) * NB_MERS) % NB_MERS, pv = port[m];
			M = &MERS[m];
			int a = pv >= 0 ? par_ville[pv] : 0, z = pv >= 0 ? par_ville[pv + 1] : 0;
			if (z > a)
				base = rang[a + (int)(bruit(u, 4) * (double)(z - a)) % (z - a)];
			gauss(u, 5, M->etendue * 111320.0 * 0.5, &dn, &de);
			lat = M->lat;
			lon = M->lon;
		} else {
			/* Près de sa base : 6 km en moyenne, 30 km au plus (avions : 40 km). */
			double d = -6000.0 * log(1.0 - bruit(u, 5) * 0.99), a = 2.0 * PI * bruit(u, 6);
			double max = !strcmp(T->kind, "aviation") ? 40000.0 : 30000.0;
			if (d > max)
				d = max;
			dn = d * cos(a);
			de = d * sin(a);
			lat = b[base].lat;
			lon = b[base].lon;
		}
		decaler(&lat, &lon, dn, de);
		double sol = M ? 0.0 : b[base].h - 45.0 - bruit(u, 7) * 30.0;
		if (sol < 0.0)
			sol = 0.0;
		double agl = T->hmin + (T->hmax - T->hmin) * bruit(u, 8);
		x->famille = T->famille;
		x->kind = T->kind;
		x->label = T->label;
		x->classe = T->classe;
		x->milieu = T->milieu;
		x->base = base;
		x->lat = lat;
		x->lon = lon;
		x->cap = arrondi(bruit(u, 9) * 360.0, 0);
		x->v_kmh = arrondi(T->vmin + (T->vmax - T->vmin) * bruit(u, 10), 1);
		x->longueur = arrondi(T->lmin + (T->lmax - T->lmin) * bruit(u, 11), 0);
		if (!strcmp(T->kind, "aviation")) {
			x->alt = arrondi(agl, 0);
			x->agl = arrondi(agl - sol, 0);
		} else if (M) {
			x->alt = 0.0;
			x->agl = 0.0;
		} else {
			x->alt = arrondi(sol + (!strcmp(T->kind, "drone") ? agl : 0.0), 1);
			x->agl = arrondi(agl, 1);
		}
		double q = bruit(u, 12);
		x->qualite = q < 0.7 ? 4 : q < 0.9 ? 5 : 2;
		x->mer = M ? M->nom : nullptr;
		x->mer_en = M ? M->nom_en : nullptr;
		char *nom = p + pris;
		int n = snprintf(nom, taille - pris, "Démo %s %zu", T->mot, i + 1);
		pris += (size_t)n + 1;
		x->nom = nom;
	}
	for (size_t i = 0; i < nr; i++)
		cl[r[i].base]++;
	free(par_ville);
	free(ville_de);
	free(rang);
	gen_b = b;
	gen_r = r;
	clients_b = cl;
	pool = p;
	nb_b = (int)nb;
	nb_r = (int)nr;
	return 0;
}

int mh_demo_taille_texte(const char *s)
{
	if (!s || !*s)
		return -1;
	char *fin = nullptr;
	long long b = strtoll(s, &fin, 10);
	if (!fin || *fin != ',' || fin == s)
		return -1;
	const char *s2 = fin + 1;
	long long r = strtoll(s2, &fin, 10);
	if (!fin || *fin || fin == s2 || b < 0 || r < 0)
		return -1;
	return mh_demo_taille(b, r);
}

void mh_demo_rover_a(int i, int64_t t, mh_demo_etat *e)
{
	const mh_demo_rover *r = ROVER(i);
	const mh_demo_base *b = BASE(r->base);
	uint64_t ui = (uint64_t)i, minute = (uint64_t)(t / 60);
	double v = r->v_kmh * (0.95 + 0.1 * bruit(ui, minute)); /* ±5 % d'une minute à l'autre */
	double dn = 0.0, de = 0.0, cap = r->cap;
	bool a_cap = r->longueur != 0.0;
	double phase = (double)posmod(t + (int64_t)i * 7919, 1000000);
	if (r->longueur > 0.0) {
		/* Aller-retour : rangs d'un champ, route, couloir de vol. */
		double periode = 2.0 * r->longueur / (r->v_kmh / 3.6), s = fmod(phase, periode);
		double d = s < periode / 2 ? s * r->v_kmh / 3.6 : (periode - s) * r->v_kmh / 3.6;
		double u = d - r->longueur / 2;
		dn = u * cos(r->cap * PI / 180.0);
		de = u * sin(r->cap * PI / 180.0);
		if (s >= periode / 2)
			cap = fmod(r->cap + 180.0, 360.0);
	} else if (r->longueur < 0.0) {
		/* Cercle (drone) : cap tangent. */
		double rayon = -r->longueur, a = phase * (r->v_kmh / 3.6) / rayon;
		dn = rayon * cos(a);
		de = rayon * sin(a);
		cap = fmod(a * 180.0 / PI + 90.0, 360.0);
	} else {
		v = 0.0;
	}
	e->lat = r->lat + dn / M_PAR_DEG;
	e->lon = r->lon + de / (M_PAR_DEG * cos(r->lat * PI / 180.0));
	/* L'avion monte et descend un peu (jeu par défaut : tout rover au-dessus de 500 m). */
	double haut = r->alt > 500.0 && (i < MH_DEMO_NB_ROVERS || !strcmp(r->kind, "aviation")) ? 40.0 : 1.0;
	double dz = (bruit(ui + 100, minute) - 0.5) * 2.0 * haut;
	/* Bateau : 0 m au-dessus de la mer, sans bruit (altitude nulle de la demande). */
	e->alt = r->alt + (r->longueur == 0.0 || r->alt < 5.0 ? 0.0 : dz);
	e->agl = r->agl + (r->longueur == 0.0 || r->agl < 5.0 ? 0.0 : dz);
	e->v_kmh = v;
	e->cap = cap < 0.0 ? cap + 360.0 : cap;
	e->a_cap = a_cap && v > 0.5;
	e->dist_km = distance_km(b->lat, b->lon, e->lat, e->lon);
	e->qualite = r->qualite;
	e->nsats = 14 + i % 9;
	e->hdop = 0.6 + (double)(i % 5) * 0.1;
	e->age = r->qualite == 2 ? 4.0 + (double)(i % 3) : 1.0 + (double)(i % 2);
	e->debut = t - (900 + posmod(t + (int64_t)i * 55433, 18000));
}

int mh_demo_rover_id(int64_t id)
{
	int64_t k = id - MH_DEMO_ID0 - 1;
	return k >= 0 && k < nb_r ? (int)k : -1;
}

int mh_demo_base_mp(const char *mp, size_t n)
{
	/* Bases inventées : « DEMO » et cinq chiffres, leur rang plus un. */
	if (gen_b && n == 9 && !memcmp(mp, "DEMO", 4)) {
		int k = 0;
		for (size_t j = 4; j < 9; j++) {
			if (mp[j] < '0' || mp[j] > '9')
				return -1;
			k = k * 10 + (mp[j] - '0');
		}
		return k > MH_DEMO_NB_BASES && k <= nb_b ? k - 1 : -1;
	}
	for (int i = 0; i < MH_DEMO_NB_BASES; i++)
		if (strlen(BASE(i)->mp) == n && !memcmp(BASE(i)->mp, mp, n))
			return i;
	return -1;
}

int mh_demo_clients(int i)
{
	if (clients_b)
		return clients_b[i];
	int n = 0;
	for (int k = 0; k < nb_r; k++)
		n += ROVER(k)->base == i;
	return n;
}

bool mh_demo_diffuse(int i)
{
	return BASE(i)->silence_s == 0;
}

/* ------------------------------------------------------------------ outils JSON */

/* Heure en texte ISO 8601 (UTC), comme PostgreSQL la donne. */
static json_t *quand(int64_t t)
{
	time_t s = (time_t)t;
	struct tm tm;
	if (!gmtime_r(&s, &tm))
		return json_null();
	/* Taille large : gcc compte le pire cas de chaque champ int (11 caractères). */
	char b[96];
	snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d+00:00", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		 tm.tm_hour, tm.tm_min, tm.tm_sec);
	return json_string(b);
}

static json_int_t rover_id(int i)
{
	return (json_int_t)(MH_DEMO_ID0 + 1 + i);
}

static json_t *ip(int i)
{
	char b[24];
	snprintf(b, sizeof b, "192.0.2.%d", 10 + i);
	return json_string(b);
}

static json_t *agent(int i)
{
	char b[80];
	snprintf(b, sizeof b, "NTRIP %s", ROVER(i)->famille);
	return json_string(b);
}

/* Ajoute v (pris) au tableau ; -1 si v est nul ou l'ajout échoue. */
static int ajouter(json_t *arr, json_t *v)
{
	if (!v)
		return -1;
	return json_array_append_new(arr, v) == 0 ? 0 : -1;
}

static int poser(json_t *o, const char *k, json_t *v)
{
	if (!v)
		return -1;
	return json_object_set_new(o, k, v) == 0 ? 0 : -1;
}

/* Pourcentage de temps fixé selon la solution donnée. */
static double fixe_pct(int q, int i)
{
	return q == 4 ? 92.0 + (double)(i % 7) : q == 5 ? 61.0 + (double)(i % 9) : 12.0 + (double)(i % 5);
}

/* ------------------------------------------------------------------ bases */

static json_t *base_objet(int i, int64_t t)
{
	const mh_demo_base *b = BASE(i);
	gc_ecef x = gc_llh_to_ecef((gc_llh){b->lat, b->lon, b->h});
	int64_t jour = t - posmod(t, 86400);
	json_t *o = json_pack("{s:s, s:s, s:s, s:n, s:s, s:s, s:s, s:f, s:f, s:f, s:f, s:f, s:s, s:n, s:n, s:n, s:f}",
			      "mountpoint", b->mp, "origin", "local", "state", b->etat, "owner_id", "identifier",
			      b->lieu, "country", b->pays, "network", "Démonstration", "lat", b->lat, "lon", b->lon,
			      "ref_x", arrondi(x.x, 3), "ref_y", arrondi(x.y, 3), "ref_z", arrondi(x.z, 3), "ref_source",
			      "declared", "ref_frame", "ref_point", "antenna_real", "arp_height_m", 0.0);
	if (!o)
		return nullptr;
	int rc = poser(o, "remote_host", json_null()) | poser(o, "remote_port", json_null()) |
		 poser(o, "bench", json_null()) | poser(o, "qc_enabled", json_true()) |
		 poser(o, "health_score", json_integer(b->score)) | poser(o, "health_detail", json_null()) |
		 poser(o, "last_qc_at", quand(t - posmod(t, 60) - 60)) | poser(o, "receiver", json_null()) |
		 poser(o, "last_seen_at", quand(b->silence_s ? t - b->silence_s : t)) |
		 poser(o, "created_at", quand(jour - (int64_t)(120 + i * 17) * 86400)) |
		 poser(o, "updated_at", quand(jour - (int64_t)(3 + i) * 86400)) | poser(o, "str_line", json_null()) |
		 poser(o, "vpn_required", json_false()) | poser(o, "vbs_excluded", json_false()) |
		 poser(o, "ppp_enabled", json_false()) | poser(o, "rtk_enabled", json_false()) |
		 poser(o, "rtk_reference", json_null()) | poser(o, "ginan_enabled", json_false()) |
		 poser(o, "ginan_id", json_null()) | poser(o, "decipede_id", json_null()) |
		 poser(o, "decipede", json_null()) | poser(o, "decipede_served", json_null()) |
		 poser(o, "vpn_address", json_null()) | poser(o, "clients_now", json_integer(mh_demo_clients(i))) |
		 poser(o, "demo", json_true());
	/* Score d'une base muette : même règle que pour les vraies bases (score_base.h). */
	mh_score_entree e = {.vu = true, .silence_s = b->silence_s, .qc = true, .qc_age_s = posmod(t, 60) + 60};
	if (rc != 0 ||
	    mh_score_annoter_ages(o, "health_score", e, json_object_get(o, "last_seen_at"), json_object_get(o, "last_qc_at")) != 0) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

static bool contient(const char *s, const char *q, size_t n)
{
	/* ILIKE '%q%' : sans tenir compte de la casse ASCII. */
	size_t l = strlen(s);
	if (n == 0)
		return true;
	for (size_t i = 0; i + n <= l; i++) {
		size_t k = 0;
		while (k < n) {
			unsigned char a = (unsigned char)s[i + k], c = (unsigned char)q[k];
			if (a >= 'A' && a <= 'Z')
				a = (unsigned char)(a + 32);
			if (c >= 'A' && c <= 'Z')
				c = (unsigned char)(c + 32);
			if (a != c)
				break;
			k++;
		}
		if (k == n)
			return true;
	}
	return false;
}

static bool garde_base(int i, const mh_demo_filtre *f)
{
	const mh_demo_base *b = BASE(i);
	if (f->bench || f->qc == 0)
		return false;
	if (f->origin && strcmp(f->origin, "local"))
		return false;
	if (f->state && strcmp(f->state, b->etat))
		return false;
	if (f->q && !contient(b->mp, f->q, f->q_len) && !contient(b->lieu, f->q, f->q_len))
		return false;
	return true;
}

int mh_demo_bases_liste(json_t *doc, int64_t t, const mh_demo_filtre *f)
{
	json_t *items = json_object_get(doc, "items");
	json_t *total = json_object_get(doc, "total");
	if (!json_is_array(items) || !json_is_integer(total))
		return -1;
	int64_t n = 0, pris = (int64_t)json_array_size(items);
	for (int i = 0; i < nb_b; i++) {
		if (!garde_base(i, f))
			continue;
		int64_t rang = n++;
		if (rang < f->offset || pris >= f->limit)
			continue;
		if (ajouter(items, base_objet(i, t)) != 0)
			return -1;
		pris++;
	}
	return json_integer_set(total, json_integer_value(total) + n) == 0 ? 0 : -1;
}

int mh_demo_base_une(json_t **out, int i, int64_t t)
{
	json_t *o = base_objet(i, t);
	if (!o)
		return -1;
	if (poser(o, "network_name", json_string("Démonstration")) || poser(o, "last_qc", json_null())) {
		json_decref(o);
		return -1;
	}
	*out = o;
	return 0;
}

int mh_demo_bases_live(json_t *doc, int64_t t, int live, const char *origin)
{
	json_t *items = json_object_get(doc, "items");
	if (!json_is_array(items))
		return -1;
	if (origin && strcmp(origin, "local"))
		return 0;
	int64_t n = 0, nl = 0;
	for (int i = 0; i < nb_b; i++) {
		const mh_demo_base *b = BASE(i);
		bool d = mh_demo_diffuse(i);
		n++;
		nl += d;
		if (live >= 0 && (live == 1) != d)
			continue;
		json_t *o = json_pack("{s:s, s:s, s:s, s:b, s:o, s:o, s:b}", "mountpoint", b->mp, "origin", "local", "state",
				      b->etat, "live", d, "last_seen_at", quand(d ? t : t - b->silence_s), "silent_s",
				      d ? json_null() : json_integer(b->silence_s), "demo", true);
		if (ajouter(items, o) != 0)
			return -1;
	}
	/* Comptes : les bases fictives seulement (le mode ne montre rien dès qu'une vraie base existe). */
	json_t *tot = json_object_get(doc, "bases_total");
	int64_t avant = json_is_integer(tot) ? (int64_t)json_integer_value(tot) : 0;
	json_t *bl = json_object_get(doc, "bases_live"), *bs = json_object_get(doc, "bases_silent");
	int64_t l0 = json_is_integer(bl) ? (int64_t)json_integer_value(bl) : 0;
	int64_t s0 = json_is_integer(bs) ? (int64_t)json_integer_value(bs) : 0;
	if (poser(doc, "bases_total", json_integer(avant + n)) || poser(doc, "bases_live", json_integer(l0 + nl)) ||
	    poser(doc, "bases_silent", json_integer(s0 + n - nl)) || poser(doc, "demo", json_true()))
		return -1;
	return 0;
}

int mh_demo_bases_extras(json_t *doc, const char *origin, mh_demo_lieu_fn lieu)
{
	json_t *items = json_object_get(doc, "items"), *par = json_object_get(doc, "by_situation");
	if (!json_is_array(items) || !json_is_object(par))
		return -1;
	if (origin && strcmp(origin, "local"))
		return 0;
	for (int i = 0; i < nb_b; i++) {
		const mh_demo_base *b = BASE(i);
		json_t *pays = nullptr, *reg = nullptr, *dep = nullptr;
		char rid[16] = "";
		if (lieu)
			lieu(b->lat, b->lon, &pays, &reg, &dep, rid);
		json_t *o = json_pack("{s:s, s:s, s:n, s:f, s:n, s:n, s:s, s:o, s:o, s:o, s:b}", "mountpoint", b->mp,
				      "situation", b->situation, "situation_at", "ellipsoidal_height_m", b->h,
				      "orthometric_height_m", "geoid_model", "orthometric_reason", "eteint", "country",
				      pays ? pays : json_null(), "region", reg ? reg : json_null(), "department",
				      dep ? dep : json_null(), "demo", true);
		if (ajouter(items, o) != 0)
			return -1;
		json_t *n = json_object_get(par, b->situation);
		if (json_is_integer(n) && json_integer_set(n, json_integer_value(n) + 1) != 0)
			return -1;
	}
	return 0;
}

/* Ajoute k à la clé `cle` de l'objet `champ` de doc (créé s'il est null). */
static int compter(json_t *doc, const char *champ, const char *cle, json_int_t k)
{
	json_t *o = json_object_get(doc, champ);
	if (!json_is_object(o)) {
		o = json_object();
		if (poser(doc, champ, o) != 0)
			return -1;
	}
	json_t *v = json_object_get(o, cle);
	json_int_t avant = json_is_integer(v) ? json_integer_value(v) : 0;
	return poser(o, cle, json_integer(avant + k));
}

int mh_demo_overview(json_t *doc, int64_t t)
{
	if (!json_is_object(doc))
		return -1;
	json_int_t actives = 0, degradees = 0, score = 0, notees = 0;
	for (int i = 0; i < nb_b; i++) {
		if (!strcmp(BASE(i)->etat, "degraded"))
			degradees++;
		else
			actives++;
		/* Moyenne du réseau : sans les bases muettes, comme pour les vraies (score_base.h). */
		if (BASE(i)->silence_s < MH_SCORE_MUETTE_S) {
			score += BASE(i)->score;
			notees++;
		}
	}
	if (compter(doc, "bases", "local", nb_b) || compter(doc, "bases_by_state", "active", actives) ||
	    compter(doc, "bases_by_state", "degraded", degradees) ||
	    compter(doc, "sessions_open", "client", nb_r))
		return -1;
	json_t *bc = json_object_get(doc, "bases_comptees");
	if (json_is_integer(bc) && poser(doc, "bases_comptees", json_integer(json_integer_value(bc) + nb_b)))
		return -1;
	json_t *qm = json_object_get(doc, "qc_monitored");
	json_int_t q0 = json_is_integer(qm) ? json_integer_value(qm) : 0;
	if (poser(doc, "qc_monitored", json_integer(q0 + nb_b)))
		return -1;
	if (notees > 0 && json_is_null(json_object_get(doc, "qc_score_avg")) &&
	    poser(doc, "qc_score_avg", json_integer((score + notees / 2) / notees)))
		return -1;
	/* Trafic des 24 dernières heures : celui des statistiques fictives (mh_demo_reseau). */
	json_t *tr = json_object_get(doc, "traffic_24h");
	if (json_is_object(tr)) {
		json_t *r = json_pack("{s:i, s:[], s:[], s:[]}", "hours", 24, "traffic", "sessions", "top_mountpoints");
		if (!r || mh_demo_reseau(r, t, 24) != 0) {
			json_decref(r);
			return -1;
		}
		json_int_t rx = 0, tx = 0;
		size_t k;
		json_t *x;
		json_array_foreach(json_object_get(r, "traffic"), k, x)
		{
			rx += json_integer_value(json_object_get(x, "rx_bytes"));
			tx += json_integer_value(json_object_get(x, "tx_bytes"));
		}
		json_decref(r);
		json_t *a = json_object_get(tr, "rx_bytes"), *b = json_object_get(tr, "tx_bytes");
		if (poser(tr, "rx_bytes", json_integer((json_is_integer(a) ? json_integer_value(a) : 0) + rx)) ||
		    poser(tr, "tx_bytes", json_integer((json_is_integer(b) ? json_integer_value(b) : 0) + tx)))
			return -1;
	}
	return poser(doc, "demo", json_true());
}

/* ------------------------------------------------------------------ rovers */

json_t *mh_demo_session_objet(int i, int64_t t)
{
	const mh_demo_rover *r = ROVER(i);
	mh_demo_etat e;
	mh_demo_rover_a(i, t, &e);
	int64_t duree = t - e.debut;
	double fp = fixe_pct(e.qualite, i);
	json_t *o = json_pack("{s:I, s:I, s:s, s:s, s:o, s:o, s:o, s:I, s:I, s:f, s:f, s:f, s:s, s:f, s:s, s:s}",
			      "session_id", rover_id(i), "caster_id", rover_id(i), "requested",
			      BASE(r->base)->mp, "served", BASE(r->base)->mp, "ip", ip(i), "user_agent",
			      agent(i), "started_at", quand(e.debut), "duration_s", (json_int_t)duree, "sent_bytes",
			      (json_int_t)(duree * 450), "distance_km", arrondi(e.dist_km, 1), "lat", arrondi(e.lat, 3),
			      "lon", arrondi(e.lon, 3), "class", r->classe, "confidence", 0.9, "dominant_class",
			      r->classe, "software", r->nom);
	if (!o)
		return nullptr;
	int rc = poser(o, "quality", json_integer(e.qualite)) | poser(o, "nsats", json_integer(e.nsats)) |
		 poser(o, "hdop", json_real(arrondi(e.hdop, 1))) | poser(o, "diff_age", json_real(e.age)) |
		 poser(o, "speed_ms", json_real(arrondi(e.v_kmh / 3.6, 2))) |
		 poser(o, "ttff_s", json_integer(18 + (i * 13) % 50)) |
		 poser(o, "gga_count", json_integer((json_int_t)(duree / 60 + 1))) |
		 poser(o, "gga_bad_count", json_integer(0)) | poser(o, "fix_losses", json_integer(i % 3)) |
		 poser(o, "fix_pct", json_real(fp)) | poser(o, "flags", json_array()) | poser(o, "demo", json_true());
	if (rc != 0) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

void mh_demo_rover_vue(int i, int64_t t, mh_demo_vue *v)
{
	const mh_demo_rover *r = ROVER(i);
	mh_demo_etat e;
	mh_demo_rover_a(i, t, &e);
	*v = (mh_demo_vue){.lat = arrondi(e.lat, 3),
			   .lon = arrondi(e.lon, 3),
			   .vit = arrondi(e.v_kmh, 1),
			   .alt = arrondi(e.alt, 1),
			   .agl = arrondi(e.agl, 1),
			   .cap = e.a_cap ? arrondi(e.cap, 0) : NAN,
			   .q = e.qualite,
			   .ttff = (double)(18 + (i * 13) % 50),
			   .dist = arrondi(e.dist_km, 1),
			   .duree = t - e.debut,
			   .kind = r->kind,
			   .label = r->label,
			   .milieu = r->milieu,
			   .nom = r->nom,
			   .served = BASE(r->base)->mp};
}

int mh_demo_rovers_liste(json_t *arr, int64_t t)
{
	if (!json_is_array(arr))
		return -1;
	for (int i = 0; i < nb_r; i++)
		if (ajouter(arr, mh_demo_session_objet(i, t)) != 0)
			return -1;
	return 0;
}

json_t *mh_demo_mouv_objet(int i, int64_t t)
{
	const mh_demo_rover *r = ROVER(i);
	mh_demo_etat e;
	mh_demo_rover_a(i, t, &e);
	json_t *mer = r->mer ? json_pack("{s:s, s:s}", "name", r->mer, "name_en", r->mer_en) : json_null();
	json_t *o = json_pack("{s:I, s:s, s:f, s:o, s:f, s:f, s:f, s:n, s:s, s:s, s:n, s:s, s:s, s:n, s:o, s:b}",
			      "session_id", rover_id(i), "served", BASE(r->base)->mp, "speed_kmh",
			      arrondi(e.v_kmh, 1), "heading_deg", e.a_cap ? json_real(arrondi(e.cap, 0)) : json_null(),
			      "alt_m", arrondi(e.alt, 1), "agl_m", arrondi(e.agl, 1), "agl_ground_m",
			      arrondi(e.alt - e.agl, 1), "agl_reason", "medium", r->milieu, "medium_source", "demo",
			      "medium_margin_km", "kind", r->kind, "kind_label", r->label, "kind_rule", "sea",
			      mer ? mer : json_null(), "demo", true);
	if (o && (poser(o, "agl_source", json_null()) || poser(o, "agl_ground_datum", json_null()) ||
		  poser(o, "agl_ground_geoid_m", json_null()) || poser(o, "agl_basis", json_null()) ||
		  poser(o, "agl_note", json_null()) || poser(o, "agl_missing_grid", json_null()))) {
		json_decref(o);
		o = nullptr;
	}
	return o;
}

int mh_demo_rovers_mouvement(json_t *doc, int64_t t)
{
	json_t *arr = json_object_get(doc, "rovers");
	if (!json_is_array(arr))
		return -1;
	for (int i = 0; i < nb_r; i++)
		if (ajouter(arr, mh_demo_mouv_objet(i, t)) != 0)
			return -1;
	return poser(doc, "demo", json_true());
}

int mh_demo_rover_fiche(json_t **out, int i, int64_t t)
{
	json_t *s = mh_demo_session_objet(i, t);
	if (!s)
		return -1;
	mh_demo_etat e;
	mh_demo_rover_a(i, t, &e);
	const mh_demo_rover *r = ROVER(i);
	int64_t duree = t - e.debut;
	double h = (double)duree;
	int rc = poser(s, "kind", json_string("client")) | poser(s, "ended_at", json_null()) |
		 poser(s, "alt", json_real(arrondi(e.alt, 1))) | poser(s, "first_gga_at", quand(e.debut + 5)) |
		 poser(s, "first_fix_at", quand(e.debut + 30)) | poser(s, "time_fix_s", json_real(arrondi(h * fixe_pct(e.qualite, i) / 100, 0))) |
		 poser(s, "time_float_s", json_real(arrondi(h * (100 - fixe_pct(e.qualite, i)) / 100, 0))) |
		 poser(s, "time_dgnss_s", json_real(0.0)) | poser(s, "time_single_s", json_real(0.0)) |
		 poser(s, "travelled_m", json_real(arrondi(e.v_kmh / 3.6 * h, 0))) |
		 poser(s, "max_speed_ms", json_real(arrondi(r->v_kmh * 1.05 / 3.6, 2))) |
		 poser(s, "alt_min", json_real(arrondi(r->alt - 2, 1))) | poser(s, "alt_max", json_real(arrondi(r->alt + 2, 1))) |
		 poser(s, "distance_max_km", json_real(arrondi(e.dist_km + 0.5, 1))) | poser(s, "jumps", json_integer(0)) |
		 poser(s, "class_seconds", json_null());
	json_t *trace = json_array();
	int64_t fin = t - posmod(t, 60), deb = e.debut > fin - 3600 ? e.debut : fin - 3600;
	for (int64_t a = deb - posmod(deb, 60) + 60; trace && rc == 0 && a <= fin; a += 60) {
		mh_demo_etat p;
		mh_demo_rover_a(i, a, &p);
		rc |= ajouter(trace, json_pack("{s:o, s:f, s:f, s:f, s:i, s:i, s:f, s:s}", "at", quand(a), "lat",
					       arrondi(p.lat, 4), "lon", arrondi(p.lon, 4), "alt", arrondi(p.alt, 1),
					       "quality", p.qualite, "nsats", p.nsats, "speed_ms",
					       arrondi(p.v_kmh / 3.6, 2), "mountpoint", BASE(r->base)->mp));
	}
	json_t *o = trace && rc == 0 ? json_pack("{s:o, s:o, s:[], s:b}", "session", s, "track", trace, "flags", "demo", true)
				     : nullptr;
	if (!o) {
		if (rc != 0 || !trace) {
			json_decref(s);
			json_decref(trace);
		}
		return -1;
	}
	*out = o;
	return 0;
}

int mh_demo_carte(json_t *doc, int64_t t, bool rovers)
{
	json_t *f = json_object_get(doc, "features");
	if (!json_is_array(f))
		return -1;
	for (int i = 0; rovers && i < nb_r; i++) {
		mh_demo_etat e;
		mh_demo_rover_a(i, t, &e);
		json_t *o = json_pack("{s:s, s:{s:s, s:[f, f]}, s:{s:s, s:s, s:f, s:o, s:b}}", "type", "Feature", "geometry",
				      "type", "Point", "coordinates", arrondi(e.lon, 3), arrondi(e.lat, 3), "properties", "kind",
				      "rover", "mountpoint", BASE(ROVER(i)->base)->mp, "distance_km",
				      arrondi(e.dist_km, 1), "since", quand(e.debut), "demo", true);
		if (ajouter(f, o) != 0)
			return -1;
	}
	for (int i = 0; i < nb_b; i++) {
		const mh_demo_base *b = BASE(i);
		json_t *o = json_pack("{s:s, s:{s:s, s:[f, f]}, s:{s:s, s:s, s:s, s:s, s:i, s:n, s:b}}", "type", "Feature",
				      "geometry", "type", "Point", "coordinates", b->lon, b->lat, "properties", "kind", "base",
				      "mountpoint", b->mp, "origin", "local", "state", b->etat, "score", b->score, "bench",
				      "demo", true);
		/* Score d'une base muette : même règle que pour les vraies bases (score_base.h). */
		mh_score_entree e = {.vu = true, .silence_s = b->silence_s, .qc = true, .qc_age_s = posmod(t, 60) + 60};
		json_t *vu = quand(b->silence_s ? t - b->silence_s : t), *qc = quand(t - posmod(t, 60) - 60);
		int rs = o ? mh_score_annoter_ages(json_object_get(o, "properties"), "score", e, vu, qc) : 0;
		json_decref(vu);
		json_decref(qc);
		if (rs != 0) {
			json_decref(o);
			return -1;
		}
		if (ajouter(f, o) != 0)
			return -1;
	}
	return 0;
}

int mh_demo_sessions(json_t *arr, int64_t t, const char *mp, size_t mp_len, int64_t limit)
{
	if (!json_is_array(arr))
		return -1;
	for (int i = 0; i < nb_r && (int64_t)json_array_size(arr) < limit; i++) {
		const mh_demo_rover *r = ROVER(i);
		const char *b = BASE(r->base)->mp;
		if (mp && (strlen(b) != mp_len || memcmp(b, mp, mp_len)))
			continue;
		mh_demo_etat e;
		mh_demo_rover_a(i, t, &e);
		int64_t duree = t - e.debut;
		json_t *o = json_pack("{s:I, s:I, s:s, s:s, s:n, s:o, s:i, s:o, s:o, s:o, s:n, s:I, s:I, s:f, s:f, s:f, s:i, s:I, s:b}",
				      "id", rover_id(i), "caster_id", rover_id(i), "kind", "client", "mountpoint", b,
				      "virtual_mountpoint", "ip", ip(i), "port", 40000 + i, "user_agent", agent(i), "started_at",
				      quand(e.debut), "last_seen_at", quand(t - posmod(t, 10)), "ended_at", "received_bytes",
				      (json_int_t)(duree * 2), "sent_bytes", (json_int_t)(duree * 450), "lat",
				      arrondi(e.lat, 3), "lon", arrondi(e.lon, 3), "distance_km", arrondi(e.dist_km, 1),
				      "rtt_us", 18000 + i * 700, "duration_s", (json_int_t)duree, "demo", true);
		if (ajouter(arr, o) != 0)
			return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ statistiques */

/* Part de l'activité selon l'heure UTC (nuit 0,25, plein jour 1). */
static double profil(int64_t t)
{
	double h = (double)posmod(t, 86400) / 3600.0;
	if (h < 5.0 || h > 20.0)
		return 0.25;
	double s = sin(PI * (h - 5.0) / 15.0);
	return 0.25 + 0.75 * (s > 0 ? s : 0);
}

/* Sessions du rover i sur la fenêtre (au moins une : la session en cours). */
static int64_t sessions_de(int i, double heures)
{
	int64_t n = (int64_t)(heures * (double)(1 + i % 3) / 12.0);
	return n < 1 ? 1 : n;
}

/* Base et son compte, triées par compte décroissant puis par rang (qsort n'est pas stable). */
typedef struct {
	int64_t v;
	int i;
} mh_demo_rang;

static int par_compte(const void *a, const void *b)
{
	const mh_demo_rang *x = a, *y = b;
	if (x->v != y->v)
		return x->v < y->v ? 1 : -1;
	return x->i < y->i ? -1 : x->i > y->i;
}

/* Mailles de 0,1° des rovers vus par 3 sessions au moins : une ligne par maille, sessions cumulées,
 * dans l'ordre du premier rover de la maille (table de hachage ouverte). */
static int densite(json_t *hm, double heures)
{
	size_t cap = 64;
	while (cap < (size_t)nb_r * 2)
		cap *= 2;
	int64_t *cle = malloc(cap * sizeof *cle);
	json_t **ligne = calloc(cap, sizeof *ligne);
	if (!cle || !ligne) {
		free(cle);
		free(ligne);
		return -1;
	}
	int rc = 0;
	for (int i = 0; rc == 0 && i < nb_r; i++) {
		int64_t n = sessions_de(i, heures);
		if (n < 3)
			continue;
		double la = arrondi(floor(ROVER(i)->lat * 10) / 10, 1), lo = arrondi(floor(ROVER(i)->lon * 10) / 10, 1);
		int64_t k = (int64_t)lround(la * 10.0 + 900.0) * 4000 + (int64_t)lround(lo * 10.0 + 1800.0);
		size_t h = (size_t)((uint64_t)k * 0x9E3779B97F4A7C15ULL >> 20) & (cap - 1);
		while (ligne[h] && cle[h] != k)
			h = (h + 1) & (cap - 1);
		if (ligne[h]) {
			json_t *s = json_object_get(ligne[h], "sessions");
			rc = json_integer_set(s, json_integer_value(s) + (json_int_t)n) == 0 ? 0 : -1;
			continue;
		}
		json_t *o = json_pack("{s:f, s:f, s:I}", "lat", la, "lon", lo, "sessions", (json_int_t)n);
		cle[h] = k;
		ligne[h] = o;
		rc = ajouter(hm, o ? json_incref(o) : nullptr);
		json_decref(o);
	}
	free(cle);
	free(ligne);
	return rc;
}

int mh_demo_rovers_stats(json_t *doc, int64_t t, double heures)
{
	if (!json_is_object(doc))
		return -1;
	int64_t ses = 0, cl_n[8] = {0}, so_n[32] = {0}, hist[6] = {0}, hh[24] = {0};
	const char *so_nom[32];
	int nso = 0;
	double h_tot = 0, fix_h = 0, flo_h = 0, dg_h = 0;
	static const char *const CLASSES[8] = {"agricole", "statique", "pieton", "drone", "vehicule", "mobile", "position_fixe", "inconnu"};
	static const double BORNES[6] = {0, 5, 10, 20, 35, 50};
	/* Par base : sessions, pertes du fixé, heures, heures fixées, distance (tableaux sur le tas : jusqu'à
	 * MH_DEMO_MAX_BASES bases). */
	size_t nbz = (size_t)nb_b;
	int64_t *b_ses = calloc(nbz, sizeof *b_ses), *b_pertes = calloc(nbz, sizeof *b_pertes);
	double *b_h = calloc(nbz, sizeof *b_h), *b_fix = calloc(nbz, sizeof *b_fix), *b_dist = calloc(nbz, sizeof *b_dist);
	mh_demo_rang *ordre = calloc(nbz, sizeof *ordre);
	if (!b_ses || !b_pertes || !b_h || !b_fix || !b_dist || !ordre) {
		free(b_ses);
		free(b_pertes);
		free(b_h);
		free(b_fix);
		free(b_dist);
		free(ordre);
		return -1;
	}
	for (int i = 0; i < nb_r; i++) {
		const mh_demo_rover *r = ROVER(i);
		mh_demo_etat e;
		mh_demo_rover_a(i, t, &e);
		int64_t n = sessions_de(i, heures);
		double hs = (double)n * (1.0 + (double)(i % 4) * 0.5);
		if (heures < 24.0 && hs > heures * (double)n)
			hs = heures * (double)n;
		double fp = fixe_pct(r->qualite, i) / 100.0;
		ses += n;
		h_tot += hs;
		if (r->qualite == 2) {
			dg_h += hs * 0.85;
			fix_h += hs * 0.15;
		} else {
			fix_h += hs * fp;
			flo_h += hs * (1 - fp);
		}
		for (int k = 0; k < 8; k++)
			if (!strcmp(CLASSES[k], r->classe))
				cl_n[k] += n;
		/* Logiciels, dans l'ordre de leur premier rover (quelques familles seulement). */
		int f = 0;
		while (f < nso && strcmp(so_nom[f], r->famille))
			f++;
		if (f == nso && nso < 32)
			so_nom[nso++] = r->famille;
		if (f < nso)
			so_n[f] += n;
		for (int k = 5; k >= 0; k--)
			if (e.dist_km >= BORNES[k]) {
				hist[k] += n;
				break;
			}
		for (int64_t k = 0; k < n; k++)
			hh[(6 + (i * 5 + k * 7) % 14) % 24]++; /* départs de 6 h à 19 h UTC */
		b_ses[r->base] += n;
		b_h[r->base] += hs;
		b_fix[r->base] += hs * (r->qualite == 2 ? 0.15 : fp);
		b_pertes[r->base] += (i % 3) * n;
		b_dist[r->base] = e.dist_km; /* une valeur par base suffit pour la médiane affichée */
	}
	json_t *byc = json_array(), *bys = json_array(), *byb = json_array(), *dh = json_array(), *bh = json_array(),
	       *hm = json_array();
	int rc = byc && bys && byb && dh && bh && hm ? 0 : -1;
	for (int k = 0; rc == 0 && k < 8; k++)
		if (cl_n[k])
			rc = ajouter(byc, json_pack("{s:s, s:I}", "class", CLASSES[k], "sessions", (json_int_t)cl_n[k]));
	for (int k = 0; rc == 0 && k < nso; k++)
		if (so_n[k])
			rc = ajouter(bys, json_pack("{s:s, s:I}", "software", so_nom[k], "sessions", (json_int_t)so_n[k]));
	/* Par base : comme la vraie requête, les 50 bases les plus servies au plus (dans l'ordre des bases
	 * quand il y en a 50 ou moins, comme avant). */
	int nob = 0;
	for (int k = 0; k < nb_b; k++)
		if (b_ses[k])
			ordre[nob++] = (mh_demo_rang){b_ses[k], k};
	if (nob > 50) {
		qsort(ordre, (size_t)nob, sizeof *ordre, par_compte);
		nob = 50;
	}
	for (int j = 0; rc == 0 && j < nob; j++) {
		int k = ordre[j].i;
		rc = ajouter(byb, json_pack("{s:s, s:I, s:f, s:f, s:i, s:f, s:I}", "mountpoint", BASE(k)->mp,
						    "sessions", (json_int_t)b_ses[k], "hours", arrondi(b_h[k], 1), "fix_pct",
						    arrondi(100.0 * b_fix[k] / b_h[k], 1), "ttff_median_s", 25 + k * 3,
						    "distance_median_km", arrondi(b_dist[k], 1), "fix_losses",
						    (json_int_t)b_pertes[k]));
	}
	free(b_ses);
	free(b_pertes);
	free(b_h);
	free(b_fix);
	free(b_dist);
	free(ordre);
	for (int k = 0; rc == 0 && k < 6; k++)
		if (hist[k])
			rc = ajouter(dh, json_pack("{s:f, s:I}", "lo", BORNES[k], "sessions", (json_int_t)hist[k]));
	for (int k = 0; rc == 0 && k < 24; k++)
		if (hh[k])
			rc = ajouter(bh, json_pack("{s:i, s:I}", "hour", k, "sessions", (json_int_t)hh[k]));
	/* Densité : mailles de 0,1° vues par 3 sessions au moins, comme les vraies (une ligne par maille). */
	if (rc == 0)
		rc = densite(hm, heures);
	if (rc != 0) {
		json_decref(byc);
		json_decref(bys);
		json_decref(byb);
		json_decref(dh);
		json_decref(bh);
		json_decref(hm);
		return -1;
	}
	json_t *qh = json_pack("{s:f, s:f, s:f, s:f}", "fix", arrondi(fix_h, 1), "float", arrondi(flo_h, 1), "dgnss",
			       arrondi(dg_h, 1), "single", 0.0);
	rc = poser(doc, "by_class", byc) | poser(doc, "by_software", bys) | poser(doc, "by_base", byb) |
	     poser(doc, "distance_histogram", dh) | poser(doc, "by_hour_utc", bh) | poser(doc, "heatmap", hm) |
	     poser(doc, "sessions", json_integer((json_int_t)ses)) |
	     poser(doc, "distinct_ips", json_integer(nb_r)) | poser(doc, "hours", json_real(arrondi(h_tot, 1))) |
	     poser(doc, "fix_pct", json_real(arrondi(100.0 * fix_h / h_tot, 1))) |
	     poser(doc, "ttff_median_s", json_integer(32)) | poser(doc, "quality_hours", qh) |
	     poser(doc, "demo", json_true());
	return rc != 0 ? -1 : 0;
}

/* Rovers connectés à l'instant t (selon l'heure du jour, tous au plus). */
static int64_t clients_a(int64_t t)
{
	int64_t n = (int64_t)lround((double)nb_r * profil(t)) + (int64_t)(bruit(7, (uint64_t)(t / 600)) * 3.0) - 1;
	return n < 1 ? 1 : n > nb_r ? nb_r : n;
}

int mh_demo_reseau(json_t *doc, int64_t t, int64_t heures)
{
	json_t *tr = json_object_get(doc, "traffic"), *se = json_object_get(doc, "sessions"),
	       *top = json_object_get(doc, "top_mountpoints");
	if (!json_is_array(tr) || !json_is_array(se) || !json_is_array(top))
		return -1;
	if (heures < 1)
		heures = 1;
	if (heures > 24 * 366)
		heures = 24 * 366;
	int64_t h0 = t - posmod(t, 3600) - (heures - 1) * 3600;
	json_int_t tx_tot = 0, live = 0;
	for (int i = 0; i < nb_b; i++)
		live += mh_demo_diffuse(i);
	for (int64_t h = h0; h <= t; h += 3600) {
		double c = (double)nb_r * profil(h + 1800);
		json_int_t tx = (json_int_t)(c * 3600.0 * 450.0), rx = (json_int_t)(live * 3600 * 900);
		json_int_t ns = (json_int_t)lround(c / 2.0) + 1;
		tx_tot += tx;
		if (ajouter(tr, json_pack("{s:o, s:I, s:I, s:b}", "hour", quand(h), "rx_bytes", rx, "tx_bytes", tx, "demo", true)) ||
		    ajouter(se, json_pack("{s:o, s:I, s:I, s:b}", "hour", quand(h), "clients", ns, "distinct_ips",
					  ns > 1 ? ns - 1 : ns, "demo", true)))
			return -1;
	}
	/* Points de montage les plus servis : part de chaque base selon ses rovers, du plus au moins (ex
	 * aequo dans l'ordre des bases), les 20 premiers comme la vraie requête. */
	mh_demo_rang *ordre = malloc((size_t)nb_b * sizeof *ordre);
	if (!ordre)
		return -1;
	int n = 0;
	for (int i = 0; i < nb_b; i++)
		if (mh_demo_clients(i))
			ordre[n++] = (mh_demo_rang){mh_demo_clients(i), i};
	qsort(ordre, (size_t)n, sizeof *ordre, par_compte);
	int rc = 0;
	for (int k = 0; rc == 0 && k < n && k < 20; k++) {
		int i = ordre[k].i, c = (int)ordre[k].v;
		json_int_t tx = tx_tot * c / nb_r - k; /* ex aequo départagés */
		rc = ajouter(top, json_pack("{s:s, s:I, s:i, s:b}", "mountpoint", BASE(i)->mp, "tx_bytes", tx, "clients_max",
					    c, "demo", true));
	}
	free(ordre);
	return rc != 0 ? -1 : poser(doc, "demo", json_true());
}

int mh_demo_simultanes(json_t *doc, int64_t t, int64_t heures, int64_t pas_min)
{
	json_t *arr = json_object_get(doc, "clients_by_minute");
	if (!json_is_array(arr))
		return -1;
	if (heures < 1)
		heures = 1;
	if (heures > 24 * 31)
		heures = 24 * 31;
	int64_t pas = (pas_min < 1 ? 1 : pas_min) * 60, fin = t - posmod(t, pas), deb = fin - heures * 3600 + pas;
	int64_t jour = t - posmod(t, 86400), pic = -1, pic_at = 0, pj = -1, pj_at = 0;
	for (int64_t a = deb; a <= fin; a += pas) {
		int64_t c = clients_a(a);
		if (c > pic) {
			pic = c;
			pic_at = a;
		}
		if (a >= jour && c > pj) {
			pj = c;
			pj_at = a;
		}
		if (ajouter(arr, json_pack("{s:o, s:I}", "at", quand(a), "clients", (json_int_t)c)))
			return -1;
	}
	if (pic >= 0 && poser(doc, "peak", json_pack("{s:o, s:I}", "at", quand(pic_at), "clients", (json_int_t)pic)))
		return -1;
	if (pj >= 0 && poser(doc, "peak_today", json_pack("{s:o, s:I}", "at", quand(pj_at), "clients", (json_int_t)pj)))
		return -1;
	return poser(doc, "demo", json_true());
}

int mh_demo_pics(json_t *doc, int64_t t, int64_t jours)
{
	json_t *arr = json_object_get(doc, "peaks");
	if (!json_is_array(arr) || jours < 1 || jours > 366 || json_array_clear(arr))
		return -1;
	for (int64_t j = t - posmod(t, 86400) - (jours - 1) * 86400; j <= t; j += 86400) {
		int64_t pic = -1, pic_at = 0;
		for (int64_t a = j; a <= t && a < j + 86400; a += 60) {
			int64_t c = clients_a(a);
			if (c > pic) {
				pic = c;
				pic_at = a;
			}
		}
		json_t *at = quand(pic_at);
		const char *s = json_string_value(at);
		if (!s) {
			json_decref(at);
			return -1;
		}
		if (ajouter(arr, json_pack("{s:s%, s:I, s:o}", "day", s, (size_t)10, "rovers_max", (json_int_t)pic, "at", at)))
			return -1;
	}
	return poser(doc, "demo", json_true());
}

int mh_demo_distincts(json_t *doc, int64_t t, int64_t jours)
{
	json_t *s = json_object();
	int rc = s && jours >= 1 ? mh_demo_rovers_stats(s, t, (double)jours * 24.0) : -1;
	if (rc == 0)
		rc = json_object_set(doc, "distinct_rovers", json_object_get(s, "distinct_ips")) |
		     json_object_set(doc, "served_hours", json_object_get(s, "hours")) |
		     json_object_set(doc, "sessions", json_object_get(s, "sessions")) | poser(doc, "demo", json_true());
	json_decref(s);
	return rc != 0 ? -1 : 0;
}

/* Même origine et même point de sortie que sur les pages de démonstration. */
static int trajet_demo(json_t *doc, const char *kind, const char *mp, int n, bool dernier)
{
	json_t *lines = json_object_get(doc,"lines"), *off = json_object_get(doc,"off");
	for (size_t i = 0; i < json_array_size(lines); ++i) {
		const char *nom = json_string_value(json_object_get(json_array_get(lines,i),"kind"));
		if (nom && !strcmp(nom,kind))
			return 0;
	}
	for (size_t i = 0; i < json_array_size(off); ++i) {
		const char *nom = json_string_value(json_array_get(off,i));
		if (nom && !strcmp(nom,kind)) {
			if (json_array_remove(off,i))
				return -1;
			break;
		}
	}
	json_t *ligne = json_pack("{s:s,s:s,s:n,s:n,s:n,s:{s:i,s:i,s:n},s:{s:[s],s:i,s:n},s:{}}",
		"kind",kind,"state","ok","cause","step","since_s","from","count",n,"ok",n,"names",
		"out","mountpoints",mp,"count",1,"ok","detail");
	return json_array_insert_new(lines,dernier ? json_array_size(lines) : 2,ligne);
}

/* Les rovers du jeu fictif demandent une base par son nom. */
int mh_demo_corrections(json_t *doc)
{
	int n = mh_demo_nb_bases(), nr = mh_demo_nb_rovers(), fixed = 0, fl = 0, silent = 0, requested = 0;
	bool *seen = calloc((size_t)n, sizeof *seen);
	if (!seen)
		return -1;
	for (int i = 0; i < n; ++i)
		silent += mh_demo_base_n(i)->silence_s > 0;
	for (int i = 0; i < nr; ++i) {
		const mh_demo_rover *r = mh_demo_rover_n(i);
		fixed += r->qualite == 4;
		fl += r->qualite == 5;
		if (r->base >= 0 && r->base < n && !seen[r->base]) {
			seen[r->base] = true;
			++requested;
		}
	}
	free(seen);
	json_t *lines = json_object_get(doc,"lines");
	if (json_array_size(lines) < 2 ||
	    trajet_demo(doc,"vbs",MH_DEMO_VBS_POINT,MH_DEMO_NB_BASES,false) ||
	    trajet_demo(doc,"ssr",MH_DEMO_SSR_POINT,MH_DEMO_SSR_NB_SOURCES,true))
		return -1;
	json_t *near = json_array_get(lines,0), *direct = json_array_get(lines,1);
	if (json_object_set_new(doc,"demo",json_true()) ||
	    json_object_set_new(doc,"observed",json_pack("{s:s,s:O,s:i}","state","ok","at",json_object_get(doc,"at"),"age_s",0)) ||
	    json_object_set_new(doc,"bases",json_pack("{s:i,s:i,s:i,s:n}","total",n,"received",n-silent,"silent",silent,"names")) ||
	    json_object_set_new(doc,"rovers",json_pack("{s:i,s:i,s:i}","total",nr,"fixed",fixed,"other",0)))
		return -1;
	for (size_t i = 0; i < json_array_size(lines); ++i) {
		json_t *line = json_array_get(lines,i);
		if (json_object_set_new(line,"rovers",json_pack("{s:i,s:i,s:i,s:i,s:i,s:n,s:n}","total",i == 1 ? nr : 0,
			"fixed",i == 1 ? fixed : 0,"float",i == 1 ? fl : 0,"other",i == 1 ? nr-fixed-fl : 0,
			"unknown",0,"fallback","age_median_s")))
			return -1;
		if (line != near && line != direct)
			continue;
		bool warn = line == direct && silent > 0;
		if (json_object_set_new(line,"state",json_string(warn ? "warn" : "ok")) ||
		    json_object_set_new(line,"cause",warn ? json_string("bases_some_silent") : json_null()) ||
		    json_object_set_new(line,"step",warn ? json_string("from") : json_null()) ||
		    json_object_set_new(line,"from",json_pack("{s:i,s:i,s:n}","count",i ? n : n-silent,"ok",n-silent,"names")))
			return -1;
	}
	return json_object_set_new(json_object_get(direct,"out"),"count",json_integer(requested));
}
