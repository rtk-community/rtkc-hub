/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Calculs GNSS fictifs du mode démonstration (demo_calculs.h) : SSR et Ginan inventés. Partie pure :
 * ni base de données, ni réseau, ni horloge (l'heure est donnée par l'appelant), ni fichier. Tout est
 * inventé à partir des bases fictives de demo.c ; noms d'hôtes sous « .example » (RFC 2606),
 * identifiants de fournisseur hors de ceux des vrais services.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "demo.h"
#include "demo_calculs.h"

#define PI 3.14159265358979323846
#define M_PAR_DEG 111320.0

/* clang-format off */
/* Sources SSR fictives, dans l'ordre de GET /api/v1/ssr (par numéro). Constellations : G, E, R, C. */
typedef struct {
	const char *nom, *kind, *host;
	int port;                 /* 0 : null (caster local) */
	const char *mp, *user, *env, *groupe;
	double poids;
	int prio;
	bool tls, actif;          /* actif : mêlée en premier dans son groupe */
	const char *format, *notes;
	int sys[4];
	double debit_bps, ecart;  /* débit moyen ; écart tangentiel moyen au combiné (m) */
	int fournisseur, solution;
	const char *const *messages;
} src_demo;

static const char *const MSG_A[] = {"IGS SSR 4076_023 (orbite + horloge GPS)", "IGS SSR 4076_025 (biais de code GPS)",
				    "IGS SSR 4076_063 (orbite + horloge Galileo)", "IGS SSR 4076_065 (biais de code Galileo)", nullptr};
static const char *const MSG_B[] = {"RTCM 1060 (orbite + horloge GPS)", "RTCM 1059 (biais de code GPS)", "RTCM 1265 (biais de phase GPS)",
				    "RTCM 1066 (orbite + horloge GLONASS)", "RTCM 1243 (orbite + horloge Galileo)", "RTCM 1242 (biais de code Galileo)",
				    "RTCM 1267 (biais de phase Galileo)", "RTCM 1261 (orbite + horloge BeiDou)", nullptr};
static const char *const MSG_C[] = {"IGS SSR 4076_021 (orbites GPS)", "IGS SSR 4076_022 (horloges GPS)", "IGS SSR 4076_061 (orbites Galileo)",
				    "IGS SSR 4076_062 (horloges Galileo)", "IGS SSR 4076_101 (orbites BeiDou)", "IGS SSR 4076_102 (horloges BeiDou)", nullptr};
static const char *const MSG_G[] = {"RTCM 1060 (orbite + horloge GPS)", "RTCM 1059 (biais de code GPS)", "RTCM 1265 (biais de phase GPS)",
				    "RTCM 1243 (orbite + horloge Galileo)", "RTCM 1242 (biais de code Galileo)", "RTCM 1267 (biais de phase Galileo)", nullptr};
static const char *const MSG_EPH[] = {"RTCM 1019 (éphémérides GPS)", "RTCM 1045 (éphémérides Galileo)", "RTCM 1020 (éphémérides GLONASS)", nullptr};

static const src_demo SOURCES[MH_DEMO_SSR_NB_SOURCES] = {
	{"Démo SSR A (fictif)", "ssr", "ssr-a.demo.example", 2101, "DEMO_SSRA", "hub-demo", nullptr, "demo-orb", 1.0, 1, false, true,
	 "IGS SSR", "Fournisseur fictif du mode démonstration", {31, 24, 0, 0}, 2400.0, 0.016, 9101, 1, MSG_A},
	{"Démo SSR B (fictif)", "ssr", "ssr-b.demo.example", 443, "DEMO_SSRB", nullptr, "SSR_AUTH_DEMO_B", "demo-b", 1.0, 1, true, true,
	 "RTCM SSR", "Fournisseur fictif, biais de phase", {31, 24, 22, 30}, 5600.0, 0.021, 9102, 3, MSG_B},
	{"Démo SSR C (fictif)", "ssr", "ssr-c.demo.example", 2101, "DEMO_SSRC", "hub-demo", nullptr, "demo-c", 0.0, 1, false, false,
	 "IGS SSR", "Observateur fictif : comparé, jamais mêlé", {31, 24, 0, 28}, 3100.0, 0.029, 9103, 0, MSG_C},
	{"Démo SSR D (fictif, secours)", "ssr", "ssr-a2.demo.example", 2101, "DEMO_SSRA2", "hub-demo", nullptr, "demo-orb", 1.0, 2, false, false,
	 "IGS SSR", "Secours fictif de A (même groupe, priorité 2)", {31, 24, 0, 0}, 2300.0, 0.034, 9101, 2, MSG_A},
	{"ginan", "ssr", nullptr, 0, "DEMO_GINAN", nullptr, nullptr, "ginan", 0.0, 1, false, false,
	 "RTCM SSR", "Ginan fictif du mode démonstration", {31, 24, 0, 0}, 2900.0, 0.043, 9199, 0, MSG_G},
	{"Démo éphémérides (fictif)", "eph", nullptr, 0, "DEMO05", nullptr, nullptr, nullptr, 1.0, 1, false, false,
	 "RTCM 3", "Flux d'une base fictive", {31, 24, 22, 30}, 900.0, 0.0, 0, 0, MSG_EPH},
};
enum { S_A, S_B, S_C, S_D, S_GINAN, S_EPH };

/* Bases fictives suivies en PPP (indices dans mh_demo_bases) : Reims (muette) a son flux absent,
 * Toulouse (dégradée) n'a pas de position de référence, Lyon a une hauteur déclarée fausse de 7 cm. */
static const int PPP_BASES[MH_DEMO_PPP_NB] = {0, 1, 2, 3, 4, 5, 7, 10};
/* Bases écartées de Ginan (raisons au texte que la page reconnaît), et base à l'interrupteur coupé. */
static const struct { int base; const char *raison; } ECARTEES[2] = {
	{3, "position de référence inconnue (base fictive)"},
	{7, "antenne réelle inconnue (base fictive)"},
};
#define GINAN_COUPEE 11
/* clang-format on */

static double rad(double d)
{
	return d * PI / 180.0;
}

static double arrondi(double v, double k)
{
	return round(v * k) / k;
}

static int64_t posmod(int64_t a, int64_t m)
{
	int64_t r = a % m;
	return r < 0 ? r + m : r;
}

/* Bruit déterministe dans [0, 1) pour (i, k), de la graine fixe. */
static double bruit(uint64_t i, uint64_t k)
{
	uint64_t z = MH_DEMO_CALC_GRAINE ^ (i * 0x9E3779B97F4A7C15ULL) ^ (k * 0xBF58476D1CE4E5B9ULL);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	z ^= z >> 31;
	return (double)(z >> 11) / 9007199254740992.0;
}

static int64_t id_source(int k)
{
	return MH_DEMO_ID0 + 101 + k;
}

static int nb_sats(int k)
{
	return SOURCES[k].sys[0] + SOURCES[k].sys[1] + SOURCES[k].sys[2] + SOURCES[k].sys[3];
}

bool mh_demo_ssr_trou(int64_t t, int64_t *debut)
{
	int64_t ph = posmod(t, MH_DEMO_TROU_PERIODE_S);
	if (debut)
		*debut = t - ph + MH_DEMO_TROU_DEBUT_S;
	return ph >= MH_DEMO_TROU_DEBUT_S && ph < MH_DEMO_TROU_DEBUT_S + MH_DEMO_TROU_DUREE_S;
}

bool mh_demo_ssr_retard(int64_t t, int64_t *debut)
{
	int64_t ph = posmod(t, MH_DEMO_RETARD_PERIODE_S);
	if (debut)
		*debut = t - ph + MH_DEMO_RETARD_DEBUT_S;
	return ph >= MH_DEMO_RETARD_DEBUT_S && ph < MH_DEMO_RETARD_DEBUT_S + MH_DEMO_RETARD_DUREE_S;
}

void mh_demo_ssr_ecarts(int k, int64_t tau, double out[4])
{
	double e = SOURCES[k].ecart, jour = 2.0 * PI * (double)posmod(tau, 86400) / 86400.0;
	uint64_t pas = (uint64_t)(tau / MH_DEMO_SSR_PAS_S);
	/* Variation lente sur la journée, et petit bruit d'un pas à l'autre. */
	double a = e * (0.85 + 0.3 * sin(jour + 1.3 * k)) * (0.9 + 0.2 * bruit((uint64_t)k, pas));
	out[0] = arrondi(0.42 * a * (0.9 + 0.2 * bruit((uint64_t)k + 10, pas)), 1e4);
	out[1] = arrondi(a, 1e4);
	out[2] = arrondi(0.63 * a * (0.9 + 0.2 * bruit((uint64_t)k + 20, pas)), 1e4);
	out[3] = arrondi(0.81 * a * (0.9 + 0.2 * bruit((uint64_t)k + 30, pas)), 1e4);
}

void mh_demo_ppp_a(int k, int64_t t, mh_demo_ppp *p)
{
	*p = (mh_demo_ppp){.base = PPP_BASES[k]};
	int i = p->base;
	p->flux = mh_demo_diffuse(i);
	p->reference = i != 3;
	/* Le calcul reprend de zéro toutes les 2 h à 5 h 30 (selon la base) : la page montre des bases en
	 * convergence, flottantes et fixées, et la convergence qui se refait. */
	int64_t periode = 7200 + 1800 * k, ph = posmod(t + 977 * (int64_t)k, periode);
	p->debut = t - ph;
	p->ecoule = (double)ph;
	if (!p->flux) {
		p->status = "down";
		return;
	}
	double e = p->ecoule, t_fix = 900.0 + 150.0 * k;
	double sh = 0.008 + 0.9 * exp(-e / 480.0);
	p->fixe = e >= t_fix;
	if (p->fixe)
		sh = fmin(sh, 0.006 + 0.012 * exp(-(e - t_fix) / 900.0));
	double su = 1.8 * sh;
	p->status = p->fixe ? "fixed" : e < 300.0 ? "converging" : "float";
	p->sig_e = arrondi(sh * 0.95, 1e4);
	p->sig_n = arrondi(sh * 1.05, 1e4);
	p->sig_u = arrondi(su, 1e4);
	/* Écart horizontal jamais nul (au moins 0,4 σ) : il suit la précision sans creux artificiels. */
	p->de = arrondi(sh * (0.45 + 0.3 * sin(e / 310.0 + k)), 1e4);
	p->dn = arrondi(sh * 0.5 * cos(e / 270.0 + 2.0 * k), 1e4);
	/* Lyon : hauteur déclarée fausse de 7,2 cm (l'écart se voit une fois la position convergée). */
	p->du = arrondi(su * 0.7 * sin(e / 400.0 + 3.0 * k) + (i == 4 ? 0.072 : 0.0), 1e4);
	uint64_t minute = (uint64_t)(t / 60);
	p->n_sat = 16 + (int)(8.0 * bruit((uint64_t)k + 100, minute / 10));
	p->amb_total = 2 * p->n_sat - 4;
	p->amb_fixees = p->fixe ? p->amb_total - 1 - (int)(3.0 * bruit((uint64_t)k + 110, minute)) : 0;
	p->ratio = arrondi(p->fixe ? 2.6 + 4.0 * (1.0 - exp(-(e - t_fix) / 600.0)) : 1.1 + 0.9 * e / t_fix, 10.0);
	p->rms_code = arrondi(0.35 + 0.3 * bruit((uint64_t)k + 120, minute), 1e3);
	p->rms_phase = arrondi((p->fixe ? 0.004 : 0.011) + 0.004 * bruit((uint64_t)k + 130, minute), 1e4);
	p->ssr_age_s = (double)(2 + (int)(5.0 * bruit((uint64_t)k + 140, (uint64_t)t / 5)));
}

/* ------------------------------------------------------------------ JSON */

/* jansson : json_object_set_new et json_array_append_new libèrent la valeur en cas d'échec. */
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

static json_t *jour_utc(int64_t t)
{
	time_t s = (time_t)t;
	struct tm tm;
	if (!gmtime_r(&s, &tm))
		return json_null();
	char b[64];
	snprintf(b, sizeof b, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
	return json_string(b);
}

static json_t *chaine_ou_null(const char *s)
{
	return s ? json_string(s) : json_null();
}

static json_t *quatre(const double v[4])
{
	return json_pack("[f, f, f, f]", v[0], v[1], v[2], v[3]);
}

/* Configuration (forme de ssr_config, sans mot de passe). */
static json_t *config_json(void)
{
	return json_pack("{s:b, s:s, s:f, s:f, s:f, s:i, s:s, s:i, s:i, s:n, s:f, s:f, s:f, s:b, s:b, s:b, s:b, s:s, s:b, s:s, "
			 "s:s, s:b}",
			 "enabled", 1, "output_mountpoint", MH_DEMO_SSR_POINT, "update_interval_s", 5.0, "max_clock_dev_m", 0.3,
			 "max_orbit_dev_m", 0.5, "min_providers", 2, "phase_bias_from", SOURCES[S_B].nom, "provider_id", 9100,
			 "solution_id", 1, "ppp_mountpoint", "ppp_interval_s", 1.0, "ppp_log_interval_s", 30.0, "ppp_offset_warn_m",
			 0.05, "ppp_ar", 1, "atmo_enabled", 1, "ppp_iono_constraint", 0, "eph_enabled", 1, "eph_mountpoint",
			 "DEMO_EPH", "ginan_enabled", 1, "ginan_mountpoint", "DEMO_GINAN", "ginan_orbit_mountpoint", "", "demo", 1);
}

/* Jours relevés de la source k (du plus récent au plus ancien, 6 jours UTC). */
static json_t *jours_json(int k, int64_t t)
{
	json_t *a = json_array();
	int64_t minuit = t - posmod(t, 86400);
	for (int d = 0; a && d < 6; d++) {
		int64_t debut = minuit - (int64_t)d * 86400;
		int samples = d == 0 ? (int)((t - minuit) / 60) : 1440 - (int)(40.0 * bruit((uint64_t)k + 200, (uint64_t)d));
		/* Part des minutes sous les seuils : C et les fournisseurs mêlés, bonne ; Ginan, bonne depuis
		 * deux jours (« prêt à mêler » demain) ; le secours D, trouée par ses coupures. */
		double ok = k == S_GINAN ? (d <= 1 ? 0.94 : 0.58 + 0.05 * d) : k == S_D ? 0.71 : 0.97;
		ok -= 0.02 * bruit((uint64_t)k + 210, (uint64_t)d);
		double m[4], mx[4];
		mh_demo_ssr_ecarts(k, debut + 43200, m);
		double f = k == S_GINAN && d > 1 ? 2.6 : 1.0;
		for (int c = 0; c < 4; c++) {
			m[c] = arrondi(m[c] * f, 1e4);
			mx[c] = arrondi(m[c] * 3.2, 1e4);
		}
		if (ajouter(a, json_pack("{s:o, s:i, s:i, s:o, s:o}", "day", jour_utc(debut), "samples", samples, "ok_samples",
					 (int)round(samples * ok), "rms_mean", quatre(m), "rms_max", quatre(mx))) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

/* État de la source k écrit (dans la vraie vie) par gnss-ssr. */
static json_t *etat_source_json(int k, int64_t t)
{
	const src_demo *s = &SOURCES[k];
	int64_t trou_debut = 0, retard_debut = 0;
	bool trou = k == S_D && mh_demo_ssr_trou(t, &trou_debut);
	bool retard = k == S_C && mh_demo_ssr_retard(t, &retard_debut);
	/* En service depuis 5 jours (pile à minuit) ; le secours D, depuis la fin de son dernier trou. */
	int64_t since = t - posmod(t, 86400) - 5 * 86400;
	if (k == S_D) {
		int64_t ph = posmod(t, MH_DEMO_TROU_PERIODE_S), fin = MH_DEMO_TROU_DEBUT_S + MH_DEMO_TROU_DUREE_S;
		since = trou ? trou_debut : ph >= fin ? t - ph + fin : t - ph - MH_DEMO_TROU_PERIODE_S + fin;
	}
	int64_t rx = trou ? trou_debut : t - 1;
	double duree = (double)(rx - since);
	int n = nb_sats(k);
	uint64_t pas5 = (uint64_t)(t / 5);
	double age_o = 2.0 + floor(4.0 * bruit((uint64_t)k + 300, pas5)), age_h = 1.0 + floor(3.0 * bruit((uint64_t)k + 310, pas5));
	if (retard)
		age_h = (double)(MH_DEMO_RETARD_SEUIL_S + 18 + (int)(10.0 * bruit(311, pas5)));
	if (trou) {
		age_o += (double)(t - trou_debut);
		age_h += (double)(t - trou_debut);
	}
	int64_t retards = (t - (t - posmod(t, 86400) - 5 * 86400)) / MH_DEMO_RETARD_PERIODE_S;
	double ec[4];
	mh_demo_ssr_ecarts(k, t - posmod(t, MH_DEMO_SSR_PAS_S), ec);
	double rms[4] = {ec[0] * 1.1, ec[1] * 1.1, ec[2] * 1.1, ec[3] * 1.1};
	int rejetes = bruit((uint64_t)k + 320, (uint64_t)(t / 60)) < 0.3 ? 1 : 0;
	char detail[128] = "";
	if (trou)
		snprintf(detail, sizeof detail, "aucune donnée depuis %d min : trou du flux (fictif)", (int)((t - trou_debut) / 60));
	else if (retard)
		snprintf(detail, sizeof detail, "horloges en retard de %.0f s (seuil %d s, fictif)", age_h, MH_DEMO_RETARD_SEUIL_S);
	if (k == S_EPH)
		return json_pack("{s:s, s:o, s:o, s:o, s:I, s:I, s:i, s:i, s:i, s:i, s:i, s:i, s:n, s:b, s:b}", "status", "up", "since",
				 quand(since), "updated_at", quand(t - 2), "last_rx_at", quand(rx), "messages", (json_int_t)(duree * 0.35),
				 "bytes", (json_int_t)(duree * s->debit_bps / 8.0), "n_eph", 87, "n_sats", 0, "n_orbit", 0, "n_clock",
				 0, "n_code_bias", 0, "n_phase_bias", 0, "detail", "active", 1, "demo", 1);
	json_t *off = json_pack("[{s:s, s:f}, {s:s, s:f}]", "sys", "G", "m", arrondi(0.004 + 0.01 * ec[3], 1e3), "sys", "E", "m",
				arrondi(-0.003 - 0.008 * ec[3], 1e3));
	return json_pack("{s:s, s:o, s:o, s:o, s:I, s:I, s:i, s:i, s:i, s:i, s:i, s:i, s:f, s:f, s:o, s:o, s:o, s:s, s:I, s:I, "
			 "s:o, s:i, s:i, s:o, s:b, s:o, s:b}",
			 "status", trou ? "silent" : "up", "since", quand(since), "updated_at", quand(t - 2), "last_rx_at", quand(rx),
			 "messages", (json_int_t)(duree * 3.2), "bytes", (json_int_t)(duree * s->debit_bps / 8.0), "n_sats", n,
			 "n_orbit", n, "n_clock", n, "n_code_bias", k == S_C ? 0 : n, "n_phase_bias",
			 k == S_B || k == S_GINAN ? n - s->sys[2] : 0, "n_eph", 0, "age_orbit_s", age_o, "age_clock_s", age_h,
			 "provider_id", json_integer(s->fournisseur), "solution_id", json_integer(s->solution), "crs_announced",
			 k == S_GINAN ? json_null() : json_string("IGS20"), "crs_check", k == S_GINAN ? "unknown" : "ok",
			 "stale_rejected", (json_int_t)(k == S_C ? 7 * retards + (retard ? (t - retard_debut) / 30 : 0) : 0),
			 "older_ignored", (json_int_t)(k == S_D ? 3 : 0), "rms", quatre(rms), "n_used", n - rejetes, "n_rejected",
			 rejetes, "clock_offset", off, "active", s->actif, "detail", detail[0] ? json_string(detail) : json_null(),
			 "demo", 1);
}

static json_t *source_json(int k, int64_t t)
{
	const src_demo *s = &SOURCES[k];
	bool mdp = s->user != nullptr;
	return json_pack("{s:I, s:s, s:s, s:o, s:o, s:s, s:o, s:o, s:f, s:b, s:o, s:i, s:b, s:o, s:b, s:o, s:o, s:s, s:b}", "id",
			 (json_int_t)id_source(k), "name", s->nom, "kind", s->kind, "host", chaine_ou_null(s->host), "port",
			 s->port ? json_integer(s->port) : json_null(), "mountpoint", s->mp, "auth_env", chaine_ou_null(s->env),
			 "username", chaine_ou_null(s->user), "weight", s->poids, "enabled", 1, "failover_group",
			 chaine_ou_null(s->groupe), "priority", s->prio, "tls", s->tls, "auth_present",
			 mdp || s->env ? json_true() : json_null(), "has_password", mdp, "state", etat_source_json(k, t), "daily",
			 k == S_EPH ? json_array() : jours_json(k, t), "notes", s->notes, "demo", 1);
}

/* Satellites combinés : numéros fixes par constellation (GPS sans G13 ni G28, Galileo sur 24 slots). */
static json_t *sats_json(int64_t t, int *nb)
{
	json_t *a = json_array();
	*nb = 0;
	uint64_t iod = (uint64_t)(t / 600);
	for (int c = 0; a && c < 2; c++)
		for (int s = 1; s <= (c == 0 ? 32 : 36); s++) {
			if ((c == 0 && (s == 13 || s == 28)) || (c == 1 && (s == 6 || s == 16 || s == 17 || s == 20 || s == 22 || s == 23 ||
									     s == 28 || s == 29 || s == 32 || s == 35 || s == 36 || s == 14)))
				continue;
			char nom[16];
			snprintf(nom, sizeof nom, "%c%02d", c == 0 ? 'G' : 'E', s);
			uint64_t cle = (uint64_t)(c * 64 + s);
			if (ajouter(a, json_pack("{s:s, s:i, s:f, s:f, s:i}", "sat", nom, "n", 2, "spread_orbit",
						 arrondi(0.008 + 0.03 * bruit(cle + 400, iod), 1e4), "spread_clock",
						 arrondi(0.01 + 0.04 * bruit(cle + 500, iod), 1e4), "iode",
						 (int)((iod + cle * 7) % 256))) != 0) {
				json_decref(a);
				return nullptr;
			}
			(*nb)++;
		}
	return a;
}

/* État du combiné (forme de ssr_state). */
static json_t *combine_json(int64_t t)
{
	int nb = 0;
	json_t *sats = sats_json(t, &nb);
	if (!sats)
		return nullptr;
	int64_t since = t - posmod(t, 86400) - 6 * 86400;
	double h = 2.0 * PI * (double)posmod(t, 86400) / 86400.0;
	double vtec = arrondi(14.0 + 9.0 * sin(h - 2.1), 10.0);
	json_t *stations = json_array();
	for (int k = 0; stations && k < MH_DEMO_PPP_NB; k++)
		if (mh_demo_diffuse(PPP_BASES[k]) && json_array_append_new(stations, json_string(mh_demo_bases[PPP_BASES[k]].mp)) != 0) {
			json_decref(stations);
			stations = nullptr;
		}
	json_t *atmo = stations ? json_pack("{s:i, s:f, s:f, s:f, s:f, s:f, s:f, s:f, s:o, s:[], s:b}", "n_stations",
					    (int)json_array_size(stations), "vtec_tecu", vtec, "sigma_tecu", 0.8, "grad_lat_tecu_deg",
					    arrondi(-0.42 + 0.1 * sin(h), 100.0), "grad_lon_tecu_deg", arrondi(0.18 + 0.05 * cos(h), 100.0),
					    "zwd_m", arrondi(0.11 + 0.03 * sin(h + 1.0), 1e3), "lat0", 46.6, "lon0", 2.9, "stations",
					    stations, "station_bias", "demo", 1)
				: nullptr;
	if (!atmo) {
		json_decref(sats);
		return nullptr;
	}
	double dt = (double)(t - since);
	return json_pack("{s:s, s:n, s:o, s:o, s:o, s:i, s:i, s:i, s:f, s:f, s:I, s:I, s:i, s:o, s:o, s:b}", "status", "publishing",
			 "detail", "since", quand(since), "updated_at", quand(t - 2), "last_combined_at", quand(t - posmod(t, 5)),
			 "n_sats", nb, "n_providers", 2, "n_eph", 87, "spread_orbit_m",
			 arrondi(0.018 + 0.006 * bruit(600, (uint64_t)(t / 60)), 1e4), "spread_clock_m",
			 arrondi(0.024 + 0.008 * bruit(601, (uint64_t)(t / 60)), 1e4), "messages_sent", (json_int_t)(dt / 5.0 * 4.0),
			 "bytes_sent", (json_int_t)(dt * 2900.0 / 8.0), "iod_ssr", (int)((t / 600) % 16), "sats", sats, "atmo", atmo,
			 "demo", 1);
}

/* État de Ginan (forme de ginan_state). */
static json_t *ginan_json(int64_t t)
{
	json_t *st = json_array(), *sk = json_array();
	if (!st || !sk)
		goto echec;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		bool ecartee = i == ECARTEES[0].base || i == ECARTEES[1].base;
		if (ecartee || i == GINAN_COUPEE)
			continue;
		char id[16], ant[40];
		snprintf(id, sizeof id, "DM%02d", i + 1);
		snprintf(ant, sizeof ant, "ANT-DEMO-%d      NONE", 1 + i % 3);
		if (ajouter(st, json_pack("{s:s, s:s, s:s, s:b}", "id", id, "mountpoint", mh_demo_bases[i].mp, "antenna_type", ant,
					  "demo", 1)) != 0)
			goto echec;
	}
	for (int k = 0; k < 2; k++)
		if (ajouter(sk, json_pack("{s:s, s:s, s:b}", "mountpoint", mh_demo_bases[ECARTEES[k].base].mp, "reason",
					  ECARTEES[k].raison, "demo", 1)) != 0)
			goto echec;
	int64_t ecrit = t - posmod(t, 86400) - 2 * 86400 + 4 * 3600;
	return json_pack("{s:s, s:n, s:o, s:o, s:o, s:o, s:{s:b, s:o, s:o}, s:b}", "status", "unchanged", "detail", "written_at",
			 quand(ecrit), "updated_at", quand(t - posmod(t, 60) - 20), "stations", st, "skipped", sk, "stream", "live",
			 1, "since", quand(ecrit + 240), "last_seen", quand(t - 1), "demo", 1);
echec:
	json_decref(st);
	json_decref(sk);
	return nullptr;
}

/* Document de GET /api/v1/ssr inventé. */
static json_t *ssr_json(int64_t t)
{
	json_t *sources = json_array();
	for (int k = 0; sources && k < MH_DEMO_SSR_NB_SOURCES; k++)
		if (ajouter(sources, source_json(k, t)) != 0) {
			json_decref(sources);
			sources = nullptr;
		}
	if (!sources)
		return nullptr;
	return json_pack("{s:o, s:o, s:o, s:{s:i, s:i}, s:o, s:b}", "config", config_json(), "sources", sources, "state",
			 combine_json(t), "consumers", "sessions", 5, "ppp_bases", MH_DEMO_PPP_NB, "ginan", ginan_json(t), "demo", 1);
}

/* Document de GET /api/v1/ssr/history?hours=24 inventé : un point par pas de 10 min ; aucun pendant les
 * trous de la source D. */
static json_t *historique_json(int64_t t)
{
	int64_t from = t - posmod(t, 60) - 86400;
	json_t *sources = json_array();
	if (!sources)
		return nullptr;
	static const int COMPAREES[] = {S_A, S_B, S_C, S_D, S_GINAN};
	for (size_t j = 0; j < sizeof COMPAREES / sizeof COMPAREES[0]; j++) {
		int k = COMPAREES[j];
		json_t *pts = json_array();
		if (!pts || ajouter(sources, json_pack("{s:I, s:s, s:o, s:b}", "source_id", (json_int_t)id_source(k), "name",
						      SOURCES[k].nom, "points", pts, "demo", 1)) != 0) {
			json_decref(sources);
			return nullptr;
		}
		for (int64_t tau = from - posmod(from, MH_DEMO_SSR_PAS_S); tau <= t; tau += MH_DEMO_SSR_PAS_S) {
			/* Minutes relevées dans le pas : celles hors trou, dans la fenêtre, et passées. */
			int n = 0;
			for (int64_t m = tau; m < tau + MH_DEMO_SSR_PAS_S; m += 60)
				n += m >= from && m <= t - 60 && !(k == S_D && mh_demo_ssr_trou(m, nullptr));
			if (!n)
				continue;
			double e[4];
			mh_demo_ssr_ecarts(k, tau, e);
			if (ajouter(pts, json_pack("{s:o, s:i, s:f, s:f, s:f, s:f}", "at", quand(tau < from ? from : tau), "n", n,
						   "radial", e[0], "along", e[1], "cross", e[2], "clock", e[3])) != 0) {
				json_decref(sources);
				return nullptr;
			}
		}
	}
	return json_pack("{s:b, s:o, s:i, s:n, s:i, s:o, s:o, s:b}", "enabled", 1, "since", quand(t - posmod(t, 86400) - 30 * 86400),
			 "hours", 24, "source_id", "step_s", MH_DEMO_SSR_PAS_S, "from", quand(from), "sources", sources, "demo", 1);
}

/* Flux SSR fictifs : format, messages, débit, âge, satellites par constellation. */
static json_t *flux_json(int64_t t)
{
	json_t *a = json_array();
	for (int k = 0; a && k < MH_DEMO_SSR_NB_SOURCES; k++) {
		const src_demo *s = &SOURCES[k];
		json_t *msgs = json_array();
		for (int m = 0; msgs && s->messages[m]; m++)
			if (json_array_append_new(msgs, json_string(s->messages[m])) != 0) {
				json_decref(msgs);
				msgs = nullptr;
			}
		json_t *etat = etat_source_json(k, t);
		bool muet = k == S_D && mh_demo_ssr_trou(t, nullptr);
		double debit = muet ? 0.0 : round(s->debit_bps * (0.92 + 0.16 * bruit((uint64_t)k + 700, (uint64_t)(t / 10))));
		json_t *o = msgs && etat ? json_pack("{s:I, s:s, s:s, s:s, s:s, s:o, s:f, s:{s:i, s:i, s:i, s:i}, s:O, s:O, s:O, s:b}",
						     "source_id", (json_int_t)id_source(k), "name", s->nom, "kind", s->kind,
						     "mountpoint", s->mp, "format", s->format, "messages", msgs, "bitrate_bps", debit,
						     "sats_by_system", "G", s->sys[0], "E", s->sys[1], "R", s->sys[2], "C", s->sys[3],
						     "status", json_object_get(etat, "status"), "age_orbit_s",
						     k == S_EPH ? json_null() : json_object_get(etat, "age_orbit_s"), "age_clock_s",
						     k == S_EPH ? json_null() : json_object_get(etat, "age_clock_s"), "demo", 1)
					 : nullptr;
		if (!msgs || !etat)
			json_decref(msgs); /* sinon pris par json_pack, même en cas d'échec */
		json_decref(etat);
		if (ajouter(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

/* Alertes des dernières 24 h : trous de la source D, retards de la source C ; la plus récente d'abord. */
static json_t *alertes_json(int64_t t)
{
	json_t *a = json_array();
	if (!a)
		return nullptr;
	/* Fusion des deux suites d'événements, de la plus récente à la plus ancienne. */
	int64_t d0 = t - posmod(t, MH_DEMO_TROU_PERIODE_S) + MH_DEMO_TROU_DEBUT_S;
	int64_t r0 = t - posmod(t, MH_DEMO_RETARD_PERIODE_S) + MH_DEMO_RETARD_DEBUT_S;
	while (d0 > t)
		d0 -= MH_DEMO_TROU_PERIODE_S;
	while (r0 > t)
		r0 -= MH_DEMO_RETARD_PERIODE_S;
	while (d0 > t - 86400 || r0 > t - 86400) {
		bool trou = d0 >= r0;
		int k = trou ? S_D : S_C;
		int64_t debut = trou ? d0 : r0, duree = trou ? MH_DEMO_TROU_DUREE_S : MH_DEMO_RETARD_DUREE_S;
		bool en_cours = t < debut + duree;
		char txt[160];
		if (trou)
			snprintf(txt, sizeof txt, "Trou du flux %s : aucune donnée pendant %d min ; le combiné garde A (fictif)", SOURCES[k].mp,
				 (int)((en_cours ? t - debut : duree) / 60));
		else
			snprintf(txt, sizeof txt, "Corrections en retard sur %s : horloges de plus de %d s, rejetées (fictif)", SOURCES[k].mp,
				 MH_DEMO_RETARD_SEUIL_S);
		if (ajouter(a, json_pack("{s:s, s:s, s:I, s:s, s:s, s:o, s:o, s:b, s:s, s:b}", "kind", trou ? "gap" : "late", "severity",
					 trou ? "warning" : "info", "source_id", (json_int_t)id_source(k), "name", SOURCES[k].nom,
					 "mountpoint", SOURCES[k].mp, "from", quand(debut), "to",
					 en_cours ? json_null() : quand(debut + duree), "ongoing", en_cours, "text", txt, "demo", 1)) != 0) {
			json_decref(a);
			return nullptr;
		}
		if (trou)
			d0 -= MH_DEMO_TROU_PERIODE_S;
		else
			r0 -= MH_DEMO_RETARD_PERIODE_S;
	}
	return a;
}

int mh_demo_ssr_vue(json_t **out, int64_t t)
{
	*out = json_pack("{s:b, s:b, s:o, s:o, s:o, s:o}", "active", 1, "demo", 1, "ssr", ssr_json(t), "history", historique_json(t),
			 "streams", flux_json(t), "alerts", alertes_json(t));
	return *out ? 0 : -1;
}

/* ------------------------------------------------------------------ Ginan et PPP */

/* Position déclarée (lat, lon, h) de la base i décalée de (de, dn, du) mètres. */
static void decaler(int i, double de, double dn, double du, double *lat, double *lon, double *h)
{
	const mh_demo_base *b = &mh_demo_bases[i];
	*lat = b->lat + dn / M_PAR_DEG;
	*lon = b->lon + de / (M_PAR_DEG * cos(rad(b->lat)));
	*h = b->h + du;
}

/* Base suivie en PPP (forme d'une ligne de GET /api/v1/ppp). */
static json_t *ppp_base_json(int k, int64_t t)
{
	mh_demo_ppp p;
	mh_demo_ppp_a(k, t, &p);
	const mh_demo_base *b = &mh_demo_bases[p.base];
	json_t *o = json_pack("{s:s, s:s, s:s, s:s, s:o, s:b, s:s, s:o, s:o, s:b}", "mountpoint", b->mp, "identifier", b->lieu,
			      "origin", "local", "state", b->etat, "ref_source", p.reference ? json_string("déclarée") : json_null(),
			      "has_reference", p.reference, "status", p.status, "since", quand(p.debut), "updated_at", quand(t - 1),
			      "demo", 1);
	if (!o)
		return nullptr;
	if (!p.flux) {
		int r = poser(o, "detail", json_string("flux de la base absent depuis 3 h (base fictive muette)"));
		if (r != 0) {
			json_decref(o);
			return nullptr;
		}
		return o;
	}
	double lat, lon, h;
	decaler(p.base, p.de, p.dn, p.du, &lat, &lon, &h);
	/* Sans position de référence, pas d'écart à la référence (comme le vrai PPP). */
	bool ref = p.reference;
	int r = poser(o, "at", quand(t - 1)) | poser(o, "lat", json_real(arrondi(lat, 1e8))) | poser(o, "lon", json_real(arrondi(lon, 1e8))) |
		poser(o, "h", json_real(arrondi(h, 1e4))) | poser(o, "sigma_e", json_real(p.sig_e)) |
		poser(o, "sigma_n", json_real(p.sig_n)) | poser(o, "sigma_u", json_real(p.sig_u)) |
		poser(o, "de", ref ? json_real(p.de) : json_null()) | poser(o, "dn", ref ? json_real(p.dn) : json_null()) |
		poser(o, "du", ref ? json_real(p.du) : json_null()) | poser(o, "n_sat", json_integer(p.n_sat)) |
		poser(o, "n_obs", json_integer(2 * p.n_sat)) | poser(o, "n_rejected", json_integer(p.n_sat > 21 ? 1 : 0)) |
		poser(o, "fixed", json_boolean(p.fixe)) | poser(o, "ratio", json_real(p.ratio)) |
		poser(o, "rms_code", json_real(p.rms_code)) | poser(o, "rms_phase", json_real(p.rms_phase)) |
		poser(o, "epochs", json_integer((json_int_t)p.ecoule)) | poser(o, "ssr_mountpoint", json_string("DEMO_SSR0")) |
		poser(o, "ssr_age_s", json_real(p.ssr_age_s)) | poser(o, "feed", json_string(b->mp)) | poser(o, "ar", json_true()) |
		poser(o, "amb_fixed", json_integer(p.amb_fixees)) | poser(o, "amb_total", json_integer(p.amb_total));
	if (r != 0) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

/* Convergence de la base suivie k sur les 2 dernières heures, et comparaison à sa position déclarée. */
static json_t *convergence_json(int k, int64_t t)
{
	mh_demo_ppp p;
	mh_demo_ppp_a(k, t, &p);
	const mh_demo_base *b = &mh_demo_bases[p.base];
	json_t *pts = json_array();
	if (!pts)
		return nullptr;
	int64_t fin = t - posmod(t, MH_DEMO_CONV_PAS_S);
	for (int64_t tau = fin - MH_DEMO_CONV_DUREE_S; p.flux && tau <= fin; tau += MH_DEMO_CONV_PAS_S) {
		mh_demo_ppp q;
		mh_demo_ppp_a(k, tau, &q);
		if (ajouter(pts, json_pack("{s:o, s:f, s:f, s:f, s:f, s:b}", "at", quand(tau), "dh", arrondi(hypot(q.de, q.dn), 1e4), "du",
					   arrondi(fabs(q.du), 1e4), "sigma_h", arrondi(hypot(q.sig_e, q.sig_n), 1e4), "sigma_u", q.sig_u,
					   "fixed", q.fixe)) != 0) {
			json_decref(pts);
			return nullptr;
		}
	}
	double lat = 0, lon = 0, h = 0;
	decaler(p.base, p.de, p.dn, p.du, &lat, &lon, &h);
	json_t *ppp = p.flux ? json_pack("{s:f, s:f, s:f}", "lat", arrondi(lat, 1e8), "lon", arrondi(lon, 1e8), "h", arrondi(h, 1e4))
			     : json_null();
	return json_pack("{s:s, s:s, s:s, s:o, s:f, s:{s:f, s:f, s:f}, s:b, s:o, s:o, s:o, s:b, s:f, s:i, s:i, s:o, s:o, s:o, s:b}",
			 "mountpoint", b->mp, "lieu", b->lieu, "status", p.status, "started_at", quand(p.debut), "elapsed_s",
			 p.ecoule, "declared", "lat", b->lat, "lon", b->lon, "h", b->h, "has_reference", p.reference, "ppp", ppp,
			 "dh", p.flux && p.reference ? json_real(arrondi(hypot(p.de, p.dn), 1e4)) : json_null(), "du",
			 p.flux && p.reference ? json_real(p.du) : json_null(), "fixed", p.fixe, "ratio", p.ratio, "amb_fixed",
			 p.amb_fixees, "amb_total", p.amb_total, "rms_code", p.flux ? json_real(p.rms_code) : json_null(),
			 "rms_phase", p.flux ? json_real(p.rms_phase) : json_null(), "points", pts, "demo", 1);
}

int mh_demo_ginan_vue(json_t **out, int64_t t)
{
	*out = nullptr;
	json_t *doc = json_pack("{s:b, s:b, s:o}", "active", 1, "demo", 1, "ssr", ssr_json(t));
	json_t *bases = json_array(), *ppp_bases = json_array(), *conv = json_array();
	if (!doc || !bases || !ppp_bases || !conv)
		goto echec;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++)
		if (ajouter(bases, json_pack("{s:s, s:s, s:s, s:b, s:b, s:b}", "mountpoint", mh_demo_bases[i].mp, "identifier",
					     mh_demo_bases[i].lieu, "state", mh_demo_bases[i].etat, "ginan_enabled", i != GINAN_COUPEE,
					     "ppp_enabled", 0, "demo", 1)) != 0)
			goto echec;
	for (int k = 0; k < MH_DEMO_PPP_NB; k++) {
		if (poser(json_array_get(bases, (size_t)PPP_BASES[k]), "ppp_enabled", json_true()) != 0 || ajouter(ppp_bases, ppp_base_json(k, t)) != 0 || ajouter(conv, convergence_json(k, t)) != 0)
			goto echec;
	}
	json_t *ppp = json_pack("{s:{s:s, s:f, s:f, s:f, s:b, s:b, s:b, s:b, s:f, s:i}, s:O, s:o, s:b}", "settings", "ssr_mountpoint",
				"DEMO_SSR0", "interval_s", 1.0, "log_interval_s", 30.0, "offset_warn_m", 0.05, "ar", 1, "atmo", 1,
				"iono_constraint", 0, "combined_enabled", 1, "rtk_max_km", 80.0, "rtk_neighbours", 2, "bases", ppp_bases,
				"combined", combine_json(t), "demo", 1);
	if (poser(doc, "ppp", ppp) != 0)
		goto echec;
	/* Mémoire du service Ginan (forme de GET /api/v1/host/resources). */
	double mem = 1.32e9 + 0.12e9 * bruit(800, (uint64_t)(t / 60));
	if (poser(doc, "resources",
		  json_pack("{s:{s:b, s:{s:I}, s:[{s:s, s:I}]}, s:b}", "observation", "fresh", 1, "capacity", "memory_bytes",
			    (json_int_t)8000000000, "services", "service", "ginan", "mem_bytes", (json_int_t)mem, "demo", 1)) != 0)
		goto echec;
	if (poser(doc, "bases", bases) != 0) {
		bases = nullptr;
		goto echec;
	}
	bases = nullptr;
	if (poser(doc, "convergence", conv) != 0) {
		conv = nullptr;
		goto echec;
	}
	json_decref(ppp_bases);
	*out = doc;
	return 0;
echec:
	json_decref(doc);
	json_decref(bases);
	json_decref(ppp_bases);
	json_decref(conv);
	return -1;
}
