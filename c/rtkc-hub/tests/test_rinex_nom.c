/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "../src/routes_rinex_portal.c"

int main(void)
{
	char obs[200], nav[200];
	file_names("TEST", 0, 9000, 5, obs, nav);
	assert(strstr(obs, "_03H_05S_MO.rnx.gz"));
	assert(strstr(nav, "_03H_MN.rnx.gz"));
	file_names("TEST", 0, 5940, 30, obs, nav);
	assert(strstr(obs, "_99M_30S_MO.rnx.gz"));
	return 0;
}
