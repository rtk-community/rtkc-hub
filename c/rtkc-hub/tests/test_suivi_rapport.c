/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include <string.h>
#include "../src/routes_updates_st.c"

bool mh_station_require(mh_ctx *c, const mh_station *s, const char *scope)
{
	(void)c;
	for (size_t i = 0; i < s->nscopes; i++)
		if (!strcmp(scope, s->scopes[i]))
			return true;
	return false;
}

int main(void)
{
	mh_station s = {0};
	assert(!compte_rendu_permis(nullptr, &s));
	char *droits[] = {"status:read", "telemetry:write", "metadata:write"};
	s.nscopes = 1;
	for (size_t i = 0; i < 3; i++) {
		s.scopes = droits + i;
		assert(compte_rendu_permis(nullptr, &s) == (i < 2));
	}
	return 0;
}
