/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * ROTI d'une base à partir de son flux RTCM. Voir iono_flux.h.
 */
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "iono_flux.h"

#include "mh_common.h"

void mh_iono_flux_init(mh_iono_flux *f, double masque_deg)
{
	memset(f, 0, sizeof *f);
	ge_feeder_new(&f->feeder);
	mh_roti_init(&f->roti, masque_deg);
}

void mh_iono_flux_free(mh_iono_flux *f)
{
	ge_feeder_free(&f->feeder);
}

void mh_iono_flux_station(mh_iono_flux *f, const double *xyz)
{
	f->a_station = xyz && isfinite(xyz[0]) && isfinite(xyz[1]) && isfinite(xyz[2]) &&
		       (xyz[0] != 0 || xyz[1] != 0 || xyz[2] != 0);
	if (f->a_station) {
		memcpy(f->station, xyz, sizeof f->station);
		f->geo = ge_geodetic_from_ecef(xyz);
	}
}

void mh_iono_flux_partage(mh_iono_flux *f, mh_shared_nav *shared)
{
	f->shared = shared;
}

/* Paires de bandes essayées dans l'ordre, par constellation. */
static size_t paires(gc_constellation sys, const uint8_t (**p)[2])
{
	static const uint8_t gps[][2] = {{1, 2}, {1, 5}}, glo[][2] = {{1, 2}}, gal[][2] = {{1, 5}, {1, 7}},
			     bds[][2] = {{2, 7}, {2, 6}, {1, 5}}, qzs[][2] = {{1, 2}, {1, 5}};
	switch (sys) {
	case GC_GPS: *p = gps; return 2;
	case GC_GLONASS: *p = glo; return 1;
	case GC_GALILEO: *p = gal; return 2;
	case GC_BEIDOU: *p = bds; return 3;
	case GC_QZSS: *p = qzs; return 2;
	default: return 0;
	}
}

static const ge_obs_signal *phase_bande(const ge_sat_obs *so, uint8_t bande)
{
	for (size_t j = 0; j < so->n_signals; j++)
		if (so->signals[j].sig.band == bande && so->signals[j].has_phase && isfinite(so->signals[j].phase))
			return &so->signals[j];
	return nullptr;
}

static mh_iono_arc *arc_de(mh_iono_flux *f, gc_sat s)
{
	for (size_t i = 0; i < f->narcs; i++)
		if (f->arcs[i].sat.sys == s.sys && f->arcs[i].sat.prn == s.prn)
			return &f->arcs[i];
	if (f->narcs >= MH_ROTI_SATS_MAX)
		return nullptr;
	f->arcs[f->narcs] = (mh_iono_arc){.sat = s};
	return &f->arcs[f->narcs++];
}

static double elevation(mh_iono_flux *f, gc_sat sat, ge_epoch t)
{
	if (!f->a_station)
		return NAN;
	ge_epoch t_tx = ge_epoch_add_secs(t, -0.075);
	double pos[3];
	bool a = false;
	const ge_ephemeris *eph = ge_nav_store_select(&f->feeder.nav, sat, t_tx);
	if (eph) {
		ge_sat_state st = ge_eph_state(eph, t_tx);
		memcpy(pos, st.pos, sizeof pos);
		a = true;
	} else if (f->shared) {
		pthread_mutex_lock(&f->shared->mu);
		const ge_ephemeris *g = ge_nav_store_select(&f->shared->nav, sat, t_tx);
		if (g) {
			ge_sat_state st = ge_eph_state(g, t_tx);
			memcpy(pos, st.pos, sizeof pos);
			a = true;
		}
		pthread_mutex_unlock(&f->shared->mu);
	}
	if (!a)
		return NAN;
	double az, el;
	ge_azimuth_elevation(&f->geo, f->station, pos, &az, &el);
	return el * (180.0 / 3.14159265358979323846);
}

void mh_iono_flux_epoque(mh_iono_flux *f, const ge_epoch_obs *e)
{
	double t = ge_epoch_to_unix_utc(e->t, nullptr);
	/* Les observations suivent la semaine GPS. Les blocs restent datés en UTC. */
	int64_t semaine;
	double tow;
	ge_epoch_to_gps(e->t, &semaine, &tow);
	f->roti.phase_s = remainder(t - tow, MH_ROTI_PAS_S);
	for (size_t i = 0; i < e->n_sats; i++) {
		const ge_sat_obs *so = &e->sats[i];
		const uint8_t(*p)[2] = nullptr;
		size_t np = paires(so->sat.sys, &p);
		if (!np)
			continue;
		mh_iono_arc *a = arc_de(f, so->sat);
		if (!a)
			continue;
		const ge_obs_signal *s1 = nullptr, *s2 = nullptr;
		double f1 = 0, f2 = 0;
		for (size_t k = 0; k < np && !(s1 && s2); k++) {
			s1 = phase_bande(so, p[k][0]);
			s2 = phase_bande(so, p[k][1]);
			if (s1 && s2 && (ge_sat_obs_frequency(so, p[k][0], &f1) != GC_OK ||
					 ge_sat_obs_frequency(so, p[k][1], &f2) != GC_OK))
				s1 = s2 = nullptr;
		}
		double stec = NAN;
		bool rupture = !s1 || !s2 || !mh_roti_stec(s1->phase, f1, s2->phase, f2, &stec);
		if (!rupture) {
			/* même paire de signaux, pas de saut, verrou qui ne recule pas */
			bool meme = a->a_paire && gc_signal_eq(a->s1, s1->sig) && gc_signal_eq(a->s2, s2->sig);
			bool lock = s1->has_lock && s2->has_lock;
			rupture = !meme || s1->slip || s2->slip ||
				  (lock && a->a_lock && (s1->lock_ms < a->lock1 || s2->lock_ms < a->lock2));
			a->a_paire = true;
			a->s1 = s1->sig;
			a->s2 = s2->sig;
			a->a_lock = lock;
			a->lock1 = lock ? s1->lock_ms : 0;
			a->lock2 = lock ? s2->lock_ms : 0;
			if (rupture && !meme) {
				/* nouvel arc : le premier échantillon le commence */
				mh_roti_obs(&f->roti, so->sat, t, NAN, true, NAN);
				rupture = false;
			}
		} else {
			a->a_paire = false;
		}
		double el = rupture || f->roti.masque_deg <= 0 ? NAN : elevation(f, so->sat, e->t);
		mh_roti_obs(&f->roti, so->sat, t, stec, rupture, el);
	}
}

void mh_iono_flux_push(mh_iono_flux *f, const uint8_t *data, size_t n, int64_t now_ms)
{
	ge_epoch now = ge_epoch_from_unix_utc((double)now_ms / 1000.0, nullptr);
	ge_epoch_obs *eps = nullptr;
	size_t ne = 0;
	if (ge_feeder_push(&f->feeder, data, n, now, &eps, &ne) != GC_OK)
		f->oom = true;
	for (size_t i = 0; i < ne; i++) {
		mh_iono_flux_epoque(f, &eps[i]);
		ge_epoch_obs_free(&eps[i]);
	}
	free(eps);
}
