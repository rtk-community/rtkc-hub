/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Un tour de la surveillance, dans la base jetable de l'essai HTTP. */
#include "db.h"
#include "config.h"
#include "vbs.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

int main(int argc, char **argv)
{
	assert(argc == 2);
	mh_config cfg;
	char err[512];
	assert(mh_config_from_env(&cfg, err, sizeof err) == 0);
	mh_db_pool *pool = mh_db_pool_open(cfg.database_url, 1);
	assert(pool);
	mh_vbs_loop boucle = {0};
	int64_t debut = 30000000;
	assert(mh_vbs_coverage_tick(&boucle, pool, &cfg, debut));
	if (!strcmp(argv[1], "reprise")) {
		assert(!mh_vbs_coverage_tick(&boucle, pool, &cfg, debut + 14 * 60000));
		assert(mh_vbs_coverage_tick(&boucle, pool, &cfg, debut + 15 * 60000 + 1));
	}
	mh_vbs_loop_free(&boucle);
	mh_db_pool_close(pool);
	mh_config_free(&cfg);
	return 0;
}
