/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Position calculée par la Station (position_calculee.h). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "position_calculee.h"

static void nommer(char champ[65], const char *k)
{
	snprintf(champ, 65, "%.64s", k);
}

/* Texte de 1 à `max` lettres, chiffres, « . », « _ », « - ». */
static bool identifiant(const json_t *x, size_t max)
{
	const char *s = json_string_value(x);
	size_t n = json_string_length(x);
	if (!s || n == 0 || n > max || strlen(s) != n)
		return false;
	return strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == n;
}

static bool parmi(const json_t *x, const char *const *valeurs)
{
	const char *s = json_string_value(x);
	for (size_t i = 0; s && valeurs[i]; i++)
		if (json_string_length(x) == strlen(valeurs[i]) && !strcmp(s, valeurs[i]))
			return true;
	return false;
}

static bool nombre(const json_t *x, double min, double max)
{
	double v = json_number_value(x);
	return json_is_number(x) && isfinite(v) && v >= min && v <= max;
}

static bool vecteur(const json_t *x, double min, double max)
{
	if (!json_is_array(x) || json_array_size(x) != 3)
		return false;
	for (size_t i = 0; i < 3; i++)
		if (!nombre(json_array_get(x, i), min, max))
			return false;
	return true;
}

/* « AAAA-MM-JJ » ou « AAAA-MM-JJThh:mm:ssZ » (fraction de seconde admise). */
static bool date(const json_t *x, bool heure)
{
	const char *s = json_string_value(x);
	size_t n = json_string_length(x);
	const char *forme = heure ? "dddd-dd-ddTdd:dd:dd" : "dddd-dd-dd";
	size_t l = strlen(forme);
	if (!s || n < l || n > 32 || strlen(s) != n)
		return false;
	for (size_t i = 0; i < l; i++)
		if (forme[i] == 'd' ? s[i] < '0' || s[i] > '9' : s[i] != forme[i])
			return false;
	int mois = (s[5] - '0') * 10 + (s[6] - '0'), jour = (s[8] - '0') * 10 + (s[9] - '0');
	int an = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
	static const int jours[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (an < 2000 || mois < 1 || mois > 12 || jour < 1 || jour > jours[mois - 1] ||
	    (mois == 2 && jour == 29 && (an % 4 != 0 || (an % 100 == 0 && an % 400 != 0))))
		return false;
	if (!heure)
		return n == l;
	if ((s[11] - '0') * 10 + (s[12] - '0') > 23 || s[14] > '5' || s[17] > '5')
		return false;
	size_t i = l;
	if (s[i] == '.') {
		size_t c = strspn(s + i + 1, "0123456789");
		if (c == 0)
			return false;
		i += 1 + c;
	}
	return !strcmp(s + i, "Z");
}

/* Objet dont les clés sont exactement `cles` : MH_PC_OK, sinon MH_PC_E_CHAMPS ou _VALEUR. */
static mh_pc_err exactement(const json_t *v, const char *const *cles, char champ[65])
{
	if (!json_is_object(v))
		return MH_PC_E_VALEUR;
	for (size_t i = 0; cles[i]; i++)
		if (!json_object_get(v, cles[i])) {
			nommer(champ, cles[i]);
			return MH_PC_E_CHAMPS;
		}
	const char *k;
	json_t *x;
	json_object_foreach((json_t *)v, k, x)
	{
		size_t i = 0;
		while (cles[i] && strcmp(cles[i], k) != 0)
			i++;
		if (!cles[i]) {
			nommer(champ, k);
			return MH_PC_E_CHAMPS;
		}
	}
	return MH_PC_OK;
}

#define EXIGER(cond, nom)                  \
	do {                               \
		if (!(cond)) {             \
			nommer(champ, nom); \
			return MH_PC_E_VALEUR; \
		}                          \
	} while (0)

static mh_pc_err champs(const json_t *v, const char *mp, char champ[65])
{
	static const char *const CLES[] = {"mountpoint",     "kind",          "computation_id", "applied_at_utc",
					   "retained",       "point",         "ref_frame",      "ecef_m",
					   "epoch_year",     "observed_day",  "duration_h",     "sigma_enu_m",
					   "products",       "verdict",       "reasons",        "pride",
					   "antenna",        "from_broadcast", "series",        "software_version",
					   nullptr};
	static const char *const KINDS[] = {"applied", "monitoring", nullptr};
	static const char *const POINTS[] = {"arp", nullptr};
	static const char *const REPERES[] = {"ETRF2000", "ITRF2020", nullptr};
	static const char *const PRODUITS[] = {"rapid", "final", nullptr};
	static const char *const VERDICTS[] = {"ok", "confirm", "refuse", nullptr};
	static const char *const PRIDE[] = {"agreed", "not_checked", "disagreed", nullptr};
	static const char *const SERIES[] = {"not_enough", "stable", "moved_suspected", nullptr};
	static const char *const K_PRIDE[] = {"status", "reason", "horizontal_m", "up_m", nullptr};
	static const char *const K_ANT[] = {"igs_type", "radome", "arp_height_m", nullptr};
	static const char *const K_DIFF[] = {"horizontal_m", "up_m", nullptr};
	static const char *const K_SERIE[] = {"days", "state", nullptr};
	mh_pc_err e = exactement(v, CLES, champ);
	if (e != MH_PC_OK)
		return e;
	const json_t *m = json_object_get(v, "mountpoint");
	if (!mp || !json_is_string(m) || json_string_length(m) != strlen(mp) || strcmp(json_string_value(m), mp) != 0)
		return MH_PC_E_IDENTITE;
#define C(k) json_object_get(v, k)
	EXIGER(parmi(C("kind"), KINDS), "kind");
	bool applique = !strcmp(json_string_value(C("kind")), "applied");
	EXIGER(identifiant(C("computation_id"), 64), "computation_id");
	EXIGER(applique ? date(C("applied_at_utc"), true) : json_is_null(C("applied_at_utc")), "applied_at_utc");
	EXIGER(json_is_boolean(C("retained")), "retained");
	bool retenu = json_is_true(C("retained"));
	EXIGER(retenu || !applique, "retained");
	EXIGER(parmi(C("point"), POINTS), "point");
	EXIGER(parmi(C("ref_frame"), REPERES), "ref_frame");
	/* Résultat non retenu : aucune coordonnée acceptée. */
	EXIGER(retenu ? vecteur(C("ecef_m"), -6.5e6, 6.5e6) : json_is_null(C("ecef_m")), "ecef_m");
	if (retenu) {
		double r = 0;
		for (size_t i = 0; i < 3; i++) {
			double c = json_number_value(json_array_get(C("ecef_m"), i));
			r += c * c;
		}
		EXIGER(r >= 6.3e6 * 6.3e6 && r <= 6.4e6 * 6.4e6, "ecef_m");
	}
	EXIGER(retenu ? vecteur(C("sigma_enu_m"), 0, 1000) : json_is_null(C("sigma_enu_m")), "sigma_enu_m");
	EXIGER(nombre(C("epoch_year"), 2000, 2200), "epoch_year");
	EXIGER(date(C("observed_day"), false), "observed_day");
	EXIGER(nombre(C("duration_h"), 12, 24), "duration_h");
	EXIGER(parmi(C("products"), PRODUITS), "products");
	EXIGER(parmi(C("verdict"), VERDICTS), "verdict");
	EXIGER(!retenu || strcmp(json_string_value(C("verdict")), "refuse") != 0, "verdict");
	const json_t *raisons = C("reasons");
	EXIGER(json_is_array(raisons) && json_array_size(raisons) <= 32, "reasons");
	for (size_t i = 0; i < json_array_size(raisons); i++)
		EXIGER(identifiant(json_array_get(raisons, i), 64), "reasons");
	const json_t *p = C("pride");
	e = exactement(p, K_PRIDE, champ);
	if (e != MH_PC_OK)
		return e;
	const json_t *st = json_object_get(p, "status"), *pr = json_object_get(p, "reason");
	EXIGER(parmi(st, PRIDE), "pride");
	EXIGER(json_is_null(pr) || identifiant(pr, 64), "pride");
	/* PRIDE en désaccord : jamais appliqué. */
	EXIGER(strcmp(json_string_value(st), "disagreed") != 0 || (!applique && !retenu), "pride");
	const json_t *ph = json_object_get(p, "horizontal_m"), *pu = json_object_get(p, "up_m");
	EXIGER(json_is_null(ph) || nombre(ph, 0, 1e7), "pride");
	EXIGER(json_is_null(pu) || nombre(pu, -1e7, 1e7), "pride");
	const json_t *a = C("antenna");
	e = exactement(a, K_ANT, champ);
	if (e != MH_PC_OK)
		return e;
	const json_t *type = json_object_get(a, "igs_type"), *dome = json_object_get(a, "radome");
	EXIGER(json_is_string(type) && json_string_length(type) >= 1 && json_string_length(type) <= 20, "antenna");
	EXIGER(identifiant(dome, 4), "antenna");
	EXIGER(nombre(json_object_get(a, "arp_height_m"), -100, 100), "antenna");
	const json_t *d = C("from_broadcast");
	if (!json_is_null(d)) {
		EXIGER(!applique, "from_broadcast");
		e = exactement(d, K_DIFF, champ);
		if (e != MH_PC_OK)
			return e;
		EXIGER(nombre(json_object_get(d, "horizontal_m"), 0, 1e7) && nombre(json_object_get(d, "up_m"), -1e7, 1e7),
		       "from_broadcast");
	}
	const json_t *s = C("series");
	if (!json_is_null(s)) {
		EXIGER(!applique, "series");
		e = exactement(s, K_SERIE, champ);
		if (e != MH_PC_OK)
			return e;
		const json_t *j = json_object_get(s, "days");
		EXIGER(json_is_integer(j) && json_integer_value(j) >= 0 && json_integer_value(j) <= 10000, "series");
		EXIGER(parmi(json_object_get(s, "state"), SERIES), "series");
	}
	const json_t *ver = C("software_version");
	EXIGER(identifiant(ver, 32), "software_version");
#undef C
	return MH_PC_OK;
}

mh_pc_err mh_pc_lire(const char *corps, size_t n, const char *mp, json_t **v, char champ[65])
{
	*v = nullptr;
	champ[0] = 0;
	if (n > MH_PC_CORPS_MAX)
		return MH_PC_E_TROP_GROS;
	json_error_t je;
	json_t *o = json_loadb(corps ? corps : "", n, JSON_REJECT_DUPLICATES, &je);
	if (!o || !json_is_object(o)) {
		json_decref(o);
		return MH_PC_E_JSON;
	}
	mh_pc_err e = champs(o, mp, champ);
	if (e != MH_PC_OK) {
		json_decref(o);
		return e;
	}
	*v = o;
	return MH_PC_OK;
}

const char *mh_pc_code(mh_pc_err e)
{
	static const char *const c[] = {"", "payload_too_large", "invalid_json", "payload_fields", "invalid_value",
					"payload_identity"};
	return c[e];
}

int mh_pc_statut(mh_pc_err e)
{
	static const int s[] = {201, 413, 400, 422, 422, 403};
	return s[e];
}

mh_pc_seuils mh_pc_seuils_lire(const json_t *v)
{
	mh_pc_seuils s = {.jusqu_a_km = 30.0, .plan_m = 0.010, .haut_m = 0.020, .voisines_min = 2};
	const json_t *n = json_object_get(v, "voisines"), *mm = json_object_get(n, "mm");
	const json_t *km = json_object_get(n, "jusqu_a_km"), *min = json_object_get(n, "voisines_min");
	bool complet = json_integer_value(json_object_get(v, "version")) == 1 && json_is_array(mm) &&
		       json_array_size(mm) == 2 && nombre(json_array_get(mm, 0), 1, 1000) &&
		       nombre(json_array_get(mm, 1), 1, 1000) && nombre(km, 0.1, 100) && json_is_integer(min) &&
		       json_integer_value(min) >= 2 && json_integer_value(min) <= MH_PC_VOISINES_MAX;
	if (!complet)
		return s;
	s.jusqu_a_km = json_number_value(km);
	s.plan_m = json_number_value(json_array_get(mm, 0)) / 1000.0;
	s.haut_m = json_number_value(json_array_get(mm, 1)) / 1000.0;
	s.voisines_min = (int)json_integer_value(min);
	s.eprouve = json_is_true(json_object_get(v, "eprouve"));
	s.mouvement_eprouve = json_is_true(json_object_get(v, "mouvement_eprouve"));
	return s;
}

static int par_valeur(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

static double mediane(const double v[], size_t n)
{
	double t[MH_PC_VOISINES_MAX];
	memcpy(t, v, n * sizeof *t);
	qsort(t, n, sizeof *t, par_valeur);
	return n % 2 ? t[n / 2] : (t[n / 2 - 1] + t[n / 2]) / 2.0;
}

mh_pc_verdict mh_pc_juger(const mh_pc_seuils *s, const double ecart_plan[], const double ecart_haut[], size_t n,
			  double *plan, double *haut)
{
	if (n > MH_PC_VOISINES_MAX)
		n = MH_PC_VOISINES_MAX;
	*plan = n ? mediane(ecart_plan, n) : 0.0;
	*haut = n ? mediane(ecart_haut, n) : 0.0;
	int dedans = 0, dehors = 0;
	for (size_t i = 0; i < n; i++)
		if (ecart_plan[i] <= s->plan_m && fabs(ecart_haut[i]) <= s->haut_m)
			dedans++;
		else
			dehors++;
	if (!s->eprouve)
		return MH_PC_MESURE;
	if (dehors >= s->voisines_min && dehors > dedans)
		return MH_PC_DESACCORD;
	if (dedans >= s->voisines_min && dedans > dehors)
		return MH_PC_ACCORD;
	return MH_PC_MESURE;
}
