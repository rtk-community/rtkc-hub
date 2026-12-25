/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_CHOIX_SSR_H
#define MH_CHOIX_SSR_H
#include "ssr_service.h"
#include <math.h>
#include <stdatomic.h>

static inline bool horloge_recente(const mh_ssr_stats *s, double maximum)
{
	return s->has_age_clock && fabs(s->age_clock_s) <= maximum;
}

/* Les sources sans horloge ne participent pas à la combinaison. Aucune
 * alerte avant deux relevés périmés et une minute de connexion continue. */
static inline bool retard_confirme(mh_ssr_task *t, const mh_ssr_stats *s, int64_t maintenant)
{
	int64_t depuis = atomic_load(&t->connexion_ms);
	if (depuis != t->tour_connexion) {
		t->tour_connexion = depuis;
		t->perimees = 0;
	}
	if (!s || !s->has_age_clock || horloge_recente(s, t->feeder.ssr.opts.max_age_clock_s)) {
		t->perimees = 0;
		return false;
	}
	if (t->perimees < 2)
		t->perimees++;
	return t->perimees == 2 && maintenant - depuis >= 60000;
}

static inline bool fresh(mh_ssr_task *t, int64_t now_ms)
{
	pthread_mutex_lock(&t->mu_stats);
	const mh_ssr_stats *s = &t->stats;
	bool f = s->last_rx_ms > 0 && now_ms - s->last_rx_ms >= -30000 &&
		 now_ms - s->last_rx_ms < 30000 &&
		 s->n_sats > 0 && horloge_recente(s, t->feeder.ssr.opts.max_age_clock_s);
	pthread_mutex_unlock(&t->mu_stats);
	return f;
}

static inline bool recharger(mh_ssr_loop *lp, int64_t now_ms)
{
	if (now_ms < lp->last_reload_ms || now_ms < lp->last_stats_ms) {
		lp->last_stats_ms = now_ms - 10000;
		lp->next_combine_ms = now_ms;
		return true;
	}
	return now_ms - lp->last_reload_ms >= 10000;
}
#endif
