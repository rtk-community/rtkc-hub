/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "choix_ssr.h"

int main(void)
{
	mh_ssr_task t = {0};
	assert(pthread_mutex_init(&t.mu_stats, nullptr) == 0);
	t.stats.n_sats = 10;
	t.stats.last_rx_ms = 70000;
	t.feeder.ssr.opts.max_age_clock_s = 60;
	t.feeder.ssr.opts.max_age_orbit_s = 120;
	int erreurs = 0;
	if (fresh(&t, 71000))
		erreurs++;
	t.stats.has_age_clock = true;
	t.stats.age_clock_s = 300;
	if (fresh(&t, 71000))
		erreurs++;
	/* Le moteur calcule aussi l'état dix secondes plus tard : une horloge de plus de 50 s ne lui sert plus, et une
	 * orbite de plus de 110 s non plus. */
	t.stats.age_clock_s = 50.5;
	assert(!fresh(&t, 71000));
	t.stats.age_clock_s = 50;
	assert(fresh(&t, 71000));
	t.stats.has_age_orbit = true;
	t.stats.age_orbit_s = 110.5;
	assert(!fresh(&t, 71000));
	t.stats.age_orbit_s = 110;
	assert(fresh(&t, 71000));
	assert(fresh(&t, 69999));
	assert(!fresh(&t, 39999));
	t.connexion_ms = 100;
	assert(!retard_confirme(&t, &t.stats, 60001));
	t.stats.age_clock_s = 120;
	assert(!retard_confirme(&t, &t.stats, 60100));
	assert(retard_confirme(&t, &t.stats, 70100));
	t.connexion_ms = 70100;
	assert(!retard_confirme(&t, &t.stats, 75000));
	assert(!retard_confirme(&t, &t.stats, 85000));
	t.stats.has_age_clock = false;
	assert(!retard_confirme(&t, &t.stats, 150000));
	t.stats.has_age_clock = true;
	t.stats.age_clock_s = 60;
	assert(!fresh(&t, 100000));
	pthread_mutex_destroy(&t.mu_stats);
	mh_ssr_loop lp = {.last_reload_ms = 4000000, .last_stats_ms = 4000000, .next_combine_ms = 4001000};
	if (!recharger(&lp, 400000) || lp.next_combine_ms > 400000 || lp.last_stats_ms > 390000)
		erreurs++;
	assert(erreurs == 0);
	return 0;
}
