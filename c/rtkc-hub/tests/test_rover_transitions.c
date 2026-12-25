/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "rover_transitions.h"

static void changement(bool degradee, bool quarantaine, const char *attendu)
{
	const seen_t a = {.served = "A", .degraded = true, .quarantined = quarantaine};
	const seen_t b = {.served = "B", .degraded = degradee, .quarantined = quarantaine};
	trans_t v[5];
	size_t n = transitions(&a, &b, v);
	assert(n == (attendu ? 2u : 1u));
	assert(!strcmp(v[0].kind, "base_switched"));
	if (attendu)
		assert(!strcmp(v[1].kind, attendu));
	for (size_t i = 0; i < n; i++) {
		free(v[i].msg);
		free(v[i].data);
	}
}

int main(void)
{
	changement(true, false, "base_degraded");
	changement(false, true, "base_quarantined");
	changement(false, false, nullptr);
	const seen_t a = {.served = "A", .out_of_coverage = true};
	const seen_t b = {.served = "B", .out_of_coverage = true};
	trans_t v[5];
	assert(transitions(&a, &b, v) == 2);
	assert(!strcmp(v[1].kind, "out_of_coverage"));
	for (size_t i = 0; i < 2; i++) {
		free(v[i].msg);
		free(v[i].data);
	}
	return 0;
}
