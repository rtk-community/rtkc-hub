/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Post-traitement cinématique : voir ppk.h (crates/hub/src/ppk.rs). */
#include "ppk.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "archive.h"
#include "chrono.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_stream.h"

#include "mh_common.h"

/* Bornes d'un journal déposé par un rover (ppk::bornes). */
#define MAX_RATE_HZ 20.0
#define MAX_SPAN_H 6.0
#define MAX_EPOCHS ((size_t)(MAX_SPAN_H * 3600.0 * MAX_RATE_HZ))
#define MAX_FAST_INTERVALS 50
#define PAIR_TOL_S 0.05
#define MIN_ARC_S 10.0
#define MIN_ARC_EPOCHS 2u
#define MAX_VAR_CYCLES2 1.0
#define SATS_MAX 64
/* Dispersion admise entre satellites d'accord : codes à quelques mètres, trajets multiples, atmosphère d'une
 * longue ligne de base. */
#define ACCORD_CODE_M 50.0
/* Au-delà, un petit écart de distance devient un grand écart de position : 20 garde l'erreur
 * sous le kilomètre environ quand un seul satellite est en panne. */
#define DILUTION_MAX 20.0
/* « fixed » : la même vérification, plus serrée. Sans n'importe quel satellite, les codes des autres
 * redonnent la position à 10 m près, avec une dilution de 10 au plus. Un code ne vérifie pas le centimètre :
 * une erreur d'une dizaine de mètres peut encore passer. */
#define FIXE_ACCORD_M 10.0
#define FIXE_DILUTION 10.0
#define FIXE_ECART_M 10.0
/* Bruit supposé d'un code (différence rover moins base), pour la précision annoncée sans cette vérification. */
#define SIGMA_CODE_M 1.0

double mh_ppk_mono_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void mh_ppk_decoded_free(mh_ppk_decoded *d)
{
	for (size_t i = 0; i < d->n; i++)
		ge_epoch_obs_free(&d->epochs[i]);
	free(d->epochs);
	ge_nav_store_free(&d->nav);
	memset(d, 0, sizeof *d);
}

/* Prend `e`. */
static int push(mh_ppk_decoded *d, ge_epoch_obs *e)
{
	if (d->n == d->cap) {
		size_t nc = d->cap ? d->cap * 2 : 1024;
		ge_epoch_obs *v = realloc(d->epochs, nc * sizeof *v);
		if (!v) {
			ge_epoch_obs_free(e);
			return -1;
		}
		d->epochs = v;
		d->cap = nc;
	}
	d->epochs[d->n++] = *e;
	return 0;
}

/* accept de decode_bounded : 0 (gardée ou ignorée), -1 (mémoire), -2 (refus, texte écrit). */
static int accept(mh_ppk_decoded *d, ge_epoch_obs *e, size_t *fast, char *err, size_t el)
{
	if (d->n == 0)
		return push(d, e);
	double dt = ge_epoch_diff(e->t, d->epochs[d->n - 1].t);
	double min_dt = 1.0 / MAX_RATE_HZ - 1e-3;
	if (dt <= 1e-3) {
		ge_epoch_obs_free(e);
		return 0;
	}
	int rc = 0;
	if (dt < min_dt && ++*fast > MAX_FAST_INTERVALS) {
		snprintf(err, el, "cadence au-delà de 20 Hz : journal refusé");
		rc = -2;
	} else if (ge_epoch_diff(e->t, d->epochs[0].t) > MAX_SPAN_H * 3600.0) {
		snprintf(err, el, "journal de plus de 6 h");
		rc = -2;
	} else if (d->n >= MAX_EPOCHS) {
		snprintf(err, el, "plus de %zu époques : journal refusé", MAX_EPOCHS);
		rc = -2;
	}
	if (rc) {
		ge_epoch_obs_free(e);
		return rc;
	}
	return push(d, e);
}

int mh_ppk_decode_bounded(const uint8_t *bytes, size_t n, double near_unix_s, mh_ppk_decoded *out, char *err, size_t el)
{
	memset(out, 0, sizeof *out);
	ge_feeder f;
	ge_feeder_replay(&f);
	ge_epoch now = ge_epoch_from_unix_utc(near_unix_s, nullptr);
	size_t fast = 0;
	int rc = 0;
	for (size_t off = 0; off < n && rc == 0; off += 4096) {
		size_t k = n - off < 4096 ? n - off : 4096;
		ge_epoch_obs *got = nullptr;
		size_t ng = 0;
		if (ge_feeder_push(&f, bytes + off, k, now, &got, &ng) != GC_OK) {
			rc = -1;
			break;
		}
		for (size_t i = 0; i < ng; i++) {
			if (rc != 0) {
				ge_epoch_obs_free(&got[i]);
				continue;
			}
			now = got[i].t;
			rc = accept(out, &got[i], &fast, err, el);
		}
		free(got);
	}
	ge_epoch_obs e;
	while (rc == 0 && ge_feeder_flush(&f, &e))
		rc = accept(out, &e, &fast, err, el);
	if (rc == 0) {
		out->nav = f.nav;
		memset(&f.nav, 0, sizeof f.nav);
		ge_nav_store_default(&f.nav);
	} else if (rc == -1) {
		snprintf(err, el, "mémoire");
	}
	ge_feeder_free(&f);
	if (rc != 0) {
		for (size_t i = 0; i < out->n; i++)
			ge_epoch_obs_free(&out->epochs[i]);
		free(out->epochs);
		memset(out, 0, sizeof *out);
		ge_nav_store_default(&out->nav);
		return -1;
	}
	return 0;
}

int mh_ppk_decode(const uint8_t *bytes, size_t n, double near_unix_s, mh_ppk_decoded *out)
{
	memset(out, 0, sizeof *out);
	ge_feeder f;
	ge_feeder_replay(&f);
	ge_epoch now = ge_epoch_from_unix_utc(near_unix_s, nullptr);
	int rc = 0;
	for (size_t off = 0; off < n && rc == 0; off += 4096) {
		size_t k = n - off < 4096 ? n - off : 4096;
		ge_epoch_obs *got = nullptr;
		size_t ng = 0;
		if (ge_feeder_push(&f, bytes + off, k, now, &got, &ng) != GC_OK) {
			rc = -1;
			break;
		}
		for (size_t i = 0; i < ng; i++) {
			now = got[i].t;
			if (rc == 0 && (out->n == 0 || ge_epoch_diff(got[i].t, out->epochs[out->n - 1].t) > 1e-3))
				rc = push(out, &got[i]);
			else
				ge_epoch_obs_free(&got[i]);
		}
		free(got);
	}
	ge_epoch_obs e;
	while (rc == 0 && ge_feeder_flush(&f, &e)) {
		if (out->n == 0 || ge_epoch_diff(e.t, out->epochs[out->n - 1].t) > 1e-3)
			rc = push(out, &e);
		else
			ge_epoch_obs_free(&e);
	}
	out->nav = f.nav;
	memset(&f.nav, 0, sizeof f.nav);
	ge_nav_store_default(&f.nav);
	ge_feeder_free(&f);
	if (rc != 0) {
		mh_ppk_decoded_free(out);
		return -1;
	}
	return 0;
}

static int cmp_f64(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	/* total_cmp (pas de NaN ici : écarts > 1e-3) */
	return x < y ? -1 : x > y ? 1 : 0;
}

/* sampling_interval : médiane des écarts au millième ; faux s'il y a moins de deux époques. */
static int sampling_interval(const mh_ppk_decoded *r, bool *has, double *out)
{
	*has = false;
	if (r->n < 2)
		return 0;
	double *dt = malloc((r->n - 1) * sizeof *dt);
	if (!dt)
		return -1;
	size_t k = 0;
	for (size_t i = 1; i < r->n; i++) {
		double d = ge_epoch_diff(r->epochs[i].t, r->epochs[i - 1].t);
		if (d > 1e-3)
			dt[k++] = d;
	}
	if (k) {
		qsort(dt, k, sizeof *dt, cmp_f64);
		*out = round(dt[k / 2] * 1e3) / 1e3;
		*has = true;
	}
	free(dt);
	return 0;
}

static uint32_t min_arc_epochs(bool has, double dt)
{
	if (!has || !(dt > 0.0))
		return 10;
	double v = fmin(ceil((MIN_ARC_S / dt) - 1e-6), 1e6);
	/* `as u32` : saturation (NaN → 0) */
	uint32_t u = isnan(v) || v <= 0 ? 0 : v >= 4294967295.0 ? UINT32_MAX : (uint32_t)v;
	return u > MIN_ARC_EPOCHS ? u : MIN_ARC_EPOCHS;
}

void mh_ppk_summary_free(mh_ppk_summary *s)
{
	free(s->last_error);
	s->last_error = nullptr;
}

static void set_error(mh_ppk_summary *s, const char *m)
{
	free(s->last_error);
	s->last_error = strdup(m);
}

typedef enum { CONFIRMEE, INVERIFIABLE, DEMENTIE } avis_position;

/* Même bande chez les deux récepteurs ; faux si aucun code commun. */
static bool codes_communs(const ge_sat_obs *a, const ge_sat_obs *b, double *ca, double *cb)
{
	for (size_t i = 0; i < a->n_signals; i++)
		for (size_t k = 0; k < b->n_signals; k++)
			if (a->signals[i].sig.band == b->signals[k].sig.band && a->signals[i].has_code && b->signals[k].has_code) {
				*ca = a->signals[i].code;
				*cb = b->signals[k].code;
				return true;
			}
	return false;
}

typedef struct {
	double ecart;  /* distance mesurée moins distance géométrique (base retranchée) */
	double dir[3]; /* direction du satellite : est, nord, haut */
	bool accord;
} code_sat;

typedef struct {
	code_sat v[GC_N_CONSTELLATIONS][SATS_MAX];
	size_t n[GC_N_CONSTELLATIONS];
} codes;

static int cmp_code(const void *a, const void *b)
{
	return cmp_f64(&((const code_sat *)a)->ecart, &((const code_sat *)b)->ecart);
}

/* Écart entre la distance mesurée par le code et celle du point p ; faux sans éphéméride. */
static bool ecart_code(const ge_nav_store *nav, gc_sat sat, ge_epoch t, double code, const double p[3], code_sat *o)
{
	ge_epoch tx = ge_epoch_add_secs(t, -(code / GC_C));
	const ge_ephemeris *e = ge_nav_store_select(nav, sat, tx);
	if (!e)
		return false;
	ge_sat_state st = ge_eph_state(e, tx);
	o->ecart = code - ge_geometric_range(p, st.pos, o->dir, nullptr);
	return isfinite(o->ecart);
}

/* Point donné par les seuls satellites d'accord, `sans` laissé de côté : écart à la position jugée et dilution,
 * est, nord, haut. Faux si ces satellites ne fixent pas un point. */
static bool point_des_codes(const codes *k, const code_sat *sans, double ecart[3], double dil[3])
{
	double m[3][3] = {0}, d[3] = {0}, q[3][3];
	for (size_t s = 0; s < GC_N_CONSTELLATIONS; s++) {
		double moy[3] = {0}, moy_e = 0.0, n = 0.0; /* l'horloge de la constellation est inconnue : écarts à la moyenne */
		for (size_t i = 0; i < k->n[s]; i++) {
			const code_sat *x = &k->v[s][i];
			if (!x->accord || x == sans)
				continue;
			n += 1.0;
			moy_e += (x->ecart - moy_e) / n;
			for (int c = 0; c < 3; c++)
				moy[c] += (x->dir[c] - moy[c]) / n;
		}
		for (size_t i = 0; i < k->n[s]; i++) {
			const code_sat *x = &k->v[s][i];
			if (!x->accord || x == sans)
				continue;
			for (int l = 0; l < 3; l++) {
				d[l] += (x->dir[l] - moy[l]) * (x->ecart - moy_e);
				for (int c = 0; c < 3; c++)
					m[l][c] += (x->dir[l] - moy[l]) * (x->dir[c] - moy[c]);
			}
		}
	}
	/* Inverse d'une matrice symétrique, par les cofacteurs. */
	for (int l = 0; l < 3; l++)
		for (int c = 0; c < 3; c++) {
			int l1 = (l + 1) % 3, l2 = (l + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
			q[l][c] = m[l1][c1] * m[l2][c2] - m[l1][c2] * m[l2][c1];
		}
	double det = m[0][0] * q[0][0] + m[0][1] * q[0][1] + m[0][2] * q[0][2];
	if (!(det > 1e-12))
		return false;
	for (int l = 0; l < 3; l++) {
		ecart[l] = (q[l][0] * d[0] + q[l][1] * d[1] + q[l][2] * d[2]) / det;
		dil[l] = sqrt(fmax(q[l][l], 0.0) / det);
	}
	return true;
}

/* Marque, dans chaque constellation, le plus grand groupe de satellites aux écarts voisins. */
static void grouper(codes *k, double tolerance, size_t *accord, size_t *desaccord)
{
	*accord = *desaccord = 0;
	for (size_t s = 0; s < GC_N_CONSTELLATIONS; s++) {
		code_sat *v = k->v[s];
		size_t n = k->n[s], debut = 0, groupe = 0;
		for (size_t i = 0; i < n; i++)
			v[i].accord = false;
		if (n < 2)
			continue; /* seul, il ne donne que son horloge */
		qsort(v, n, sizeof *v, cmp_code);
		for (size_t de = 0, a = 0; a < n; a++) {
			while (v[a].ecart - v[de].ecart > tolerance)
				de++;
			if (a - de + 1 > groupe)
				groupe = a - de + 1, debut = de;
		}
		for (size_t i = 0; i < groupe; i++)
			v[debut + i].accord = true;
		*accord += groupe;
		*desaccord += n - groupe;
	}
}

/* Quel que soit le satellite d'accord laissé de côté, les autres suffisent-ils à fixer un point, à moins
 * d'`ecart_max` de la position jugée ? `sigma` : précision que ces codes permettent d'annoncer. */
static bool redondance(const codes *k, double dilution_max, double ecart_max, double sigma[3])
{
	bool un = false;
	sigma[0] = sigma[1] = sigma[2] = 0.0;
	for (size_t s = 0; s < GC_N_CONSTELLATIONS; s++)
		for (size_t i = 0; i < k->n[s]; i++) {
			double e[3], d[3];
			if (!k->v[s][i].accord)
				continue;
			un = true;
			if (!point_des_codes(k, &k->v[s][i], e, d) || ge_norm(d) > dilution_max || !(ge_norm(e) <= ecart_max))
				return false;
			for (int c = 0; c < 3; c++)
				sigma[c] = fmax(sigma[c], hypot(e[c], SIGMA_CODE_M * d[c]));
		}
	return un;
}

/* Les codes confirment-ils la position du rover ? Différences avec la base, dont la position est connue : les
 * erreurs d'orbite, d'horloge et d'atmosphère s'annulent presque. Quel que soit le satellite laissé de côté, les
 * autres satellites d'accord avec cette position doivent suffire à fixer un point : un satellite en panne ne peut
 * donc pas l'emporter loin. Toutes les constellations comptent, même celles que le calcul n'emploie pas.
 * Position confirmée : *precise dit si elle peut être annoncée « fixed » ; sinon `sigma` (est, nord, haut) est la
 * meilleure précision à annoncer. */
static avis_position juger_position(const ge_epoch_obs *base, const ge_epoch_obs *rover, const ge_nav_store *nav,
				    const double base_pos[3], const double p[3], bool *precise, double sigma[3])
{
	codes k;
	size_t accord, desaccord;
	double ignore[3];
	memset(k.n, 0, sizeof k.n);
	*precise = false;
	if (!isfinite(ge_norm(p)))
		return DEMENTIE;
	const ge_geodetic ici = ge_geodetic_from_ecef(p);
	for (size_t i = 0; i < rover->n_sats; i++) {
		const ge_sat_obs *r = &rover->sats[i], *b = nullptr;
		for (size_t j = 0; j < base->n_sats && !b; j++)
			if (base->sats[j].sat.sys == r->sat.sys && base->sats[j].sat.prn == r->sat.prn)
				b = &base->sats[j];
		size_t s = (size_t)r->sat.sys;
		double cr, cb;
		code_sat x = {0}, y;
		if (b && s < GC_N_CONSTELLATIONS && k.n[s] < SATS_MAX && codes_communs(r, b, &cr, &cb) &&
		    ecart_code(nav, r->sat, base->t, cb, base_pos, &y) && ecart_code(nav, r->sat, rover->t, cr, p, &x)) {
			double d[3];
			ge_geodetic_to_enu(&ici, x.dir, d);
			memcpy(x.dir, d, sizeof d);
			x.ecart -= y.ecart;
			k.v[s][k.n[s]++] = x;
		}
	}
	grouper(&k, ACCORD_CODE_M, &accord, &desaccord);
	if (accord <= 2 * desaccord || !redondance(&k, DILUTION_MAX, INFINITY, sigma))
		return desaccord ? DEMENTIE : INVERIFIABLE;
	grouper(&k, FIXE_ACCORD_M, &accord, &desaccord);
	*precise = accord > 2 * desaccord && redondance(&k, FIXE_DILUTION, FIXE_ECART_M, ignore);
	return CONFIRMEE;
}

int mh_ppk_run(const mh_ppk_decoded *base, const mh_ppk_decoded *rover, const ge_nav_store *nav, const double base_pos[3],
	       const mh_ppk_options *o, mh_ppk_epoch **out, size_t *nout, mh_ppk_summary *s, char **signals)
{
	if (signals)
		*signals = nullptr;
	*out = nullptr;
	*nout = 0;
	memset(s, 0, sizeof *s);
	ge_baseline_config bc;
	ge_baseline_config_default(&bc);
	if (o->q > 0.0) {
		bc.ppp.mode.kind = GE_POS_KINEMATIC;
		bc.ppp.mode.q = o->q;
	} else {
		bc.ppp.mode.kind = GE_POS_STATIC;
	}
	bc.ppp.rcv_antenna = o->rover_antenna;
	bc.ref_antenna = o->base_antenna;
	bc.avoid_gps_l2w_a = o->avoid_gps_l2w_base;
	bc.avoid_gps_l2w_b = o->avoid_gps_l2w_rover;
	if (o->systems) {
		size_t n = o->n_systems < GE_PPP_MAX_SYS ? o->n_systems : GE_PPP_MAX_SYS;
		memcpy(bc.ppp.systems, o->systems, n * sizeof *o->systems);
		bc.ppp.n_systems = n;
	}
	if (o->has_elevation_mask)
		bc.ppp.elevation_mask_deg = o->elevation_mask_deg;
	memcpy(bc.ppp.arp_offset_enu, o->rover_arp_offset_enu, sizeof bc.ppp.arp_offset_enu);
	bool has_dt;
	double dt = 0;
	if (sampling_interval(rover, &has_dt, &dt) != 0)
		return -1;
	uint32_t min_arc = min_arc_epochs(has_dt, dt);
	if (bc.ppp.has_ar) {
		bc.ppp.ar.min_arc_epochs = min_arc;
		bc.ppp.ar.max_var_cycles2 = MAX_VAR_CYCLES2;
	}
	ge_baseline bl;
	if (ge_baseline_new(&bl, &bc, base_pos) != GC_OK)
		return -1;
	s->rover_epochs = rover->n;
	s->base_epochs = base->n;
	s->has_interval = has_dt;
	s->interval_s = dt;
	s->min_arc_epochs = min_arc;
	mh_ppk_epoch *v = rover->n ? malloc(rover->n * sizeof *v) : nullptr;
	if (rover->n && !v) {
		ge_baseline_free(&bl);
		return -1;
	}
	bool repartir = false;
	double sh = 0.0, su = 0.0;
	size_t ns = 0, i = 0;
	int rc = 0;
	for (size_t k = 0; k < rover->n; k++) {
		const ge_epoch_obs *r = &rover->epochs[k];
		if (o->deadline_mono_s > 0 && mh_ppk_mono_s() > o->deadline_mono_s) {
			set_error(s, "durée maximale du calcul atteinte");
			break;
		}
		while (i < base->n && ge_epoch_diff(r->t, base->epochs[i].t) > PAIR_TOL_S)
			i++;
		if (i >= base->n)
			break;
		const ge_epoch_obs *b = &base->epochs[i];
		if (fabs(ge_epoch_diff(b->t, r->t)) > PAIR_TOL_S)
			continue;
		s->paired++;
		if (repartir && ge_baseline_reset(&bl) != GC_OK) {
			rc = -1;
			break;
		}
		repartir = false;
		ge_ppp_solution sol;
		ge_ppp_error err;
		memset(&sol, 0, sizeof sol);
		int pr = ge_baseline_process_pair(&bl, b, r, nav, &sol, &err);
		bool precise = true;
		double sigma[3];
		avis_position avis = pr == GC_OK ? juger_position(b, r, nav, base_pos, sol.pos, &precise, sigma) : CONFIRMEE;
		if (avis != CONFIRMEE) {
			/* Position fausse, ou que rien ne vérifie : retirée. Démentie, elle a faussé le filtre : il repart. */
			s->withdrawn++;
			repartir = avis == DEMENTIE;
			set_error(s, repartir ? "position démentie par les mesures : satellite défaillant, ou coordonnée de la base fausse"
					      : "trop peu de satellites pour vérifier la position");
			ge_ppp_solution_free(&sol);
		} else if (pr == GC_OK) {
			s->solved++;
			ge_geodetic g = ge_geodetic_from_ecef(sol.pos);
			/* Précision que les codes ne confirment pas : jamais « fixed », et sigma élargis. */
			bool fixed = sol.fixed && precise;
			s->downgraded += !precise;
			for (int c = 0; !precise && c < 3; c++)
				sol.sigma_enu[c] = fmax(sol.sigma_enu[c], sigma[c]);
			if (fixed) {
				s->fixed++;
				sh += sqrt(sol.sigma_enu[0] * sol.sigma_enu[0] + sol.sigma_enu[1] * sol.sigma_enu[1]);
				su += sol.sigma_enu[2];
			}
			ns += sol.n_sat;
			double t = ge_epoch_to_unix_utc(sol.t, nullptr);
			if (!s->has_first) {
				s->has_first = true;
				s->first_unix = t;
			}
			s->has_last = true;
			s->last_unix = t;
			v[(*nout)++] = (mh_ppk_epoch){
			    .t_unix = t,
			    .lat = gc_to_degrees(g.lat),
			    .lon = gc_to_degrees(g.lon),
			    .h = g.h,
			    .x = sol.pos[0],
			    .y = sol.pos[1],
			    .z = sol.pos[2],
			    .fixed = fixed,
			    .sigma_e = sol.sigma_enu[0],
			    .sigma_n = sol.sigma_enu[1],
			    .sigma_u = sol.sigma_enu[2],
			    .n_sat = sol.n_sat,
			    .ratio = sol.ratio,
			};
			ge_ppp_solution_free(&sol);
		} else if (pr == GC_ERR_DOMAIN) {
			s->errors++;
			set_error(s, err.msg);
		} else {
			rc = -1;
			break;
		}
	}
	if (rc == 0 && signals) {
		/* signal_codes, réduits aux constellations traitées */
		ge_string sc = {0};
		mh_buf b;
		mh_buf_init(&b, 0);
		if (ge_baseline_signal_codes(&bl, &sc) != GC_OK) {
			rc = -1;
		} else {
			const char *p = sc.s ? sc.s : "";
			size_t len = sc.len;
			size_t a = 0;
			bool first = true;
			for (size_t k = 0; k <= len; k++) {
				if (k < len && p[k] != ' ')
					continue;
				bool keep = false;
				if (k > a) {
					/* première lettre (caractère) du code : ASCII pour les codes connus */
					for (size_t q = 0; q < bc.ppp.n_systems; q++) {
						char l = gc_sys_letter(bc.ppp.systems[q]);
						if (l == p[a])
							keep = true;
					}
				}
				if (keep) {
					if (!first)
						mh_buf_putc(&b, ' ');
					mh_buf_put(&b, p + a, k - a);
					first = false;
				}
				a = k + 1;
			}
			mh_buf_putc(&b, '\0');
			if (mh_buf_failed(&b)) {
				rc = -1;
			} else {
				size_t bl_len;
				*signals = mh_buf_steal(&b, &bl_len);
			}
		}
		mh_buf_free(&b);
		ge_string_free(&sc);
	}
	ge_baseline_free(&bl);
	if (rc != 0) {
		if (signals) {
			free(*signals);
			*signals = nullptr;
		}
		free(v);
		*nout = 0;
		mh_ppk_summary_free(s);
		return -1;
	}
	if (s->solved > 0) {
		s->fixed_pct = 100.0 * (double)s->fixed / (double)s->solved;
		s->has_nsat = true;
		s->n_sat_mean = (double)ns / (double)s->solved;
		if (*nout) {
			const mh_ppk_epoch *l = &v[*nout - 1];
			double p[3] = {l->x, l->y, l->z}, d[3];
			ge_sub(p, base_pos, d);
			s->has_baseline = true;
			s->baseline_km = ge_norm(d) / 1000.0;
		}
	}
	if (s->fixed > 0) {
		s->has_sigma = true;
		s->mean_sigma_h_fixed_mm = 1000.0 * sh / (double)s->fixed;
		s->mean_sigma_u_fixed_mm = 1000.0 * su / (double)s->fixed;
	}
	*out = v;
	return 0;
}

static json_t *opt_real(bool has, double v)
{
	return has ? json_real(v) : json_null();
}

const char *mh_ppk_state(const mh_ppk_summary *s)
{
	return (double)s->solved >= 0.9 * (double)s->rover_epochs ? "done" : "partial";
}

json_t *mh_ppk_summary_json(const mh_ppk_summary *s)
{
	json_t *o = json_pack("{s:I, s:I, s:I, s:I, s:I, s:f, s:o, s:o, s:o, s:o, s:o, s:o, s:I, s:o, s:o, s:I}",
			 "rover_epochs", (json_int_t)s->rover_epochs, "base_epochs", (json_int_t)s->base_epochs, "paired",
			 (json_int_t)s->paired, "solved", (json_int_t)s->solved, "fixed", (json_int_t)s->fixed,
			 "fixed_pct", s->fixed_pct, "first_unix", opt_real(s->has_first, s->first_unix), "last_unix",
			 opt_real(s->has_last, s->last_unix), "baseline_km", opt_real(s->has_baseline, s->baseline_km),
			 "mean_sigma_h_fixed_mm", opt_real(s->has_sigma, s->mean_sigma_h_fixed_mm),
			 "mean_sigma_u_fixed_mm", opt_real(s->has_sigma, s->mean_sigma_u_fixed_mm), "n_sat_mean",
			 opt_real(s->has_nsat, s->n_sat_mean), "errors", (json_int_t)s->errors, "last_error",
			 s->last_error ? json_string(s->last_error) : json_null(), "interval_s",
			 opt_real(s->has_interval, s->interval_s), "min_arc_epochs", (json_int_t)s->min_arc_epochs);
	/* Propres au hub C : seulement s'il y en a, le bilan ordinaire reste celui du Rust. */
	if (o && ((s->withdrawn && json_object_set_new(o, "withdrawn", json_integer((json_int_t)s->withdrawn)) != 0) ||
		  (s->downgraded && json_object_set_new(o, "downgraded", json_integer((json_int_t)s->downgraded)) != 0))) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

/* {:.N} de Rust (NaN : « NaN » ; le reste comme printf, arrondi exact au plus proche pair). */
static void fmt(mh_buf *out, double v, int prec)
{
	if (isnan(v))
		mh_buf_puts(out, "NaN");
	else if (isinf(v))
		mh_buf_puts(out, v > 0 ? "inf" : "-inf");
	else
		mh_buf_putf(out, "%.*f", prec, v);
}

void mh_ppk_csv(const mh_ppk_epoch *e, size_t n, mh_buf *out)
{
	mh_buf_puts(out, "utc,unix_s,lat_deg,lon_deg,h_ell_m,x_m,y_m,z_m,status,sigma_e_m,sigma_n_m,sigma_u_m,n_sat,ratio\n");
	for (size_t i = 0; i < n; i++) {
		/* DateTime::from_timestamp_millis(round(t·1000) as i64).to_rfc3339_opts(Millis, true) */
		double m = round(e[i].t_unix * 1000.0);
		int64_t ms = isnan(m) ? 0 : m >= 9.2e18 ? INT64_MAX : m <= -9.2e18 ? INT64_MIN : (int64_t)m;
		int64_t sec = ms >= 0 ? ms / 1000 : (ms - 999) / 1000;
		int64_t days = sec >= 0 ? sec / 86400 : (sec - 86399) / 86400;
		int64_t y, mo, d;
		mh_civil_from_days(days, &y, &mo, &d);
		int64_t rem = sec - days * 86400;
		if (y >= 0 && y <= 9999)
			mh_buf_putf(out, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lld.%03lldZ", (long long)y, (long long)mo,
				    (long long)d, (long long)(rem / 3600), (long long)(rem / 60 % 60), (long long)(rem % 60),
				    (long long)(ms - sec * 1000));
		mh_buf_putc(out, ',');
		fmt(out, e[i].t_unix, 3);
		mh_buf_putc(out, ',');
		fmt(out, e[i].lat, 9);
		mh_buf_putc(out, ',');
		fmt(out, e[i].lon, 9);
		const double q4[4] = {e[i].h, e[i].x, e[i].y, e[i].z};
		for (int k = 0; k < 4; k++) {
			mh_buf_putc(out, ',');
			fmt(out, q4[k], 4);
		}
		mh_buf_puts(out, e[i].fixed ? ",fixed" : ",float");
		const double s3[3] = {e[i].sigma_e, e[i].sigma_n, e[i].sigma_u};
		for (int k = 0; k < 3; k++) {
			mh_buf_putc(out, ',');
			fmt(out, s3[k], 4);
		}
		mh_buf_putf(out, ",%zu,", e[i].n_sat);
		fmt(out, e[i].ratio, 2);
		mh_buf_putc(out, '\n');
	}
}

void mh_ppk_result_free(mh_ppk_result *r)
{
	mh_ppk_summary_free(&r->summary);
	mh_buf_free(&r->csv);
}

/* DateTime::<Utc>::from_timestamp(s as i64, 0) : bornes de chrono. */
static bool ts_ok(double s, int64_t *out)
{
	int64_t v = isnan(s) ? 0 : s >= 9.2e18 ? INT64_MAX : s <= -9.2e18 ? INT64_MIN : (int64_t)s;
	*out = v;
	return v >= -8334632851200LL && v <= 8210298412799LL;
}

/* Calcul à une date. *autre_date vrai (échec) : pas de position vérifiée à cette date, une autre serait à
 * essayer. */
static int calculer(const mh_ppk_job *j, const mh_ppk_date *date, mh_ppk_result *r, bool *autre_date, char *err, size_t el)
{
	memset(r, 0, sizeof *r);
	r->date = *date;
	*autre_date = false;
	mh_buf_init(&r->csv, 0);
	mh_ppk_decoded rover = {0}, base = {0};
	mh_arch_hour *files = nullptr;
	size_t nf = 0;
	mh_buf bb;
	mh_buf_init(&bb, 0);
	ge_nav_store nav;
	bool has_nav = false;
	mh_ppk_epoch *ep = nullptr;
	size_t nep = 0;
	int rc = -1;
	ge_nav_store_default(&rover.nav);
	ge_nav_store_default(&base.nav);
	if (mh_ppk_decode_bounded(j->rover, j->rover_len, r->date.debut_unix, &rover, err, el) != 0)
		goto out;
	if (rover.n == 0) {
		snprintf(err, el, "aucune époque d'observation (MSM) dans le journal du rover");
		goto out;
	}
	double first = ge_epoch_to_unix_utc(rover.epochs[0].t, nullptr);
	r->date.debut_unix = first;
	r->date_utile = true;
	double last = ge_epoch_to_unix_utc(rover.epochs[rover.n - 1].t, nullptr);
	if (last - first > MAX_SPAN_H * 3600.0) {
		snprintf(err, el, "journal de plus de 6 h");
		goto out;
	}
	if (!ts_ok(floor(first - 1.0), &r->from_s) || !ts_ok(ceil(last + 1.0), &r->to_s)) {
		snprintf(err, el, "date du journal du rover hors plage");
		goto out;
	}
	if (mh_archive_hours(j->archive_dir, j->mountpoint, r->from_s, r->to_s, &files, &nf) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	if (nf == 0) {
		*autre_date = true;
		snprintf(err, el, "aucune donnée archivée de la base pour la période du journal");
		goto out;
	}
	for (size_t i = 0; i < nf; i++) {
		mh_buf one;
		mh_buf_init(&one, MH_ARCHIVE_HOUR_MAX);
		if (mh_archive_read_hour(files[i].path, &one, err, el) != 0) {
			*autre_date = true;
			mh_buf_free(&one);
			goto out;
		}
		mh_buf_put(&bb, one.data ? one.data : "", one.len);
		mh_buf_free(&one);
	}
	if (mh_buf_failed(&bb)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	ge_nav_store_free(&base.nav);
	if (mh_ppk_decode((const uint8_t *)(bb.data ? bb.data : ""), bb.len, first, &base) != 0) {
		ge_nav_store_default(&base.nav);
		snprintf(err, el, "mémoire");
		goto out;
	}
	if (base.n == 0) {
		*autre_date = true;
		snprintf(err, el, "aucune époque d'observation de la base dans la période");
		goto out;
	}
	/* let mut nav = base.nav; nav.merge(&rover.nav) */
	nav = base.nav;
	memset(&base.nav, 0, sizeof base.nav);
	ge_nav_store_default(&base.nav);
	has_nav = true;
	if (ge_nav_store_merge(&nav, &rover.nav) != GC_OK) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	/* Date vérifiée par les mesures elles-mêmes : jamais de position avec des orbites d'une autre semaine. */
	bool vue_base, vue_rover;
	if (!mh_ppk_date_plausible(base.epochs, base.n, &nav, j->base_pos, &vue_base) ||
	    !mh_ppk_date_plausible(rover.epochs, rover.n, &nav, j->base_pos, &vue_rover)) {
		snprintf(err, el, "les mesures ne correspondent pas à la position des satellites à cette date%s : aucune position calculée",
			 r->date.confirmee ? ", qui est celle du journal (un satellite défaillant est aussi possible)" : "");
		*autre_date = true;
		goto out;
	}
	/* Ni le journal ni les mesures ne disent la date : une erreur d'une semaine ne se verrait pas. */
	if (!vue_rover && !r->date.confirmee) {
		*autre_date = true;
		snprintf(err, el, "trop peu de satellites, ou pas d'éphémérides, pour vérifier la date : aucune position calculée");
		goto out;
	}
	if (r->date.deux_semaines && vue_base && vue_rover)
		r->date.source = MH_PPK_JOURNAL;
	mh_ppk_options o = {.q = j->q,
			    .avoid_gps_l2w_base = ge_l2w_unreliable(j->base_receiver, strlen(j->base_receiver)),
			    .deadline_mono_s = j->deadline_mono_s};
	if (mh_ppk_run(&base, &rover, &nav, j->base_pos, &o, &ep, &nep, &r->summary, nullptr) != 0) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	mh_ppk_csv(ep, nep, &r->csv);
	if (mh_buf_failed(&r->csv)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	rc = 0;
out:
	free(ep);
	if (has_nav)
		ge_nav_store_free(&nav);
	mh_ppk_decoded_free(&rover);
	mh_ppk_decoded_free(&base);
	mh_archive_hours_free(files, nf);
	mh_buf_free(&bb);
	if (rc != 0)
		mh_ppk_result_free(r);
	return rc;
}

int mh_ppk_compute(const mh_ppk_job *j, mh_ppk_result *r, char *err, size_t el)
{
	mh_ppk_date d;
	bool autre;
	memset(r, 0, sizeof *r);
	mh_buf_init(&r->csv, 0);
	if (mh_ppk_dater(j->rover, j->rover_len, j->now_s, j->a_near, j->near_s, &d, err, el) != 0)
		return -1;
	int rc = calculer(j, &d, r, &autre, err, el);
	if (rc != 0 && autre && d.deux_semaines) {
		/* Deux semaines possibles : la seconde ne donne rien de sûr, la première est essayée. */
		char seconde[512], premiere[512], j1[16], j2[16];
		snprintf(seconde, sizeof seconde, "%s", err);
		d.essayees[0] = r->date.debut_unix;
		d.debut_unix -= 604800.0;
		d.essayees[1] = d.debut_unix;
		d.n_essayees = 2;
		rc = calculer(j, &d, r, &autre, err, el);
		if (rc != 0 && autre && strcmp(seconde, err) != 0) {
			snprintf(premiere, sizeof premiere, "%s", err);
			snprintf(err, el, "au %s, %s ; au %s, %s", mh_ppk_jour(d.essayees[0], j1), seconde,
				 mh_ppk_jour(d.essayees[1], j2), premiere);
		}
	}
	return rc;
}
