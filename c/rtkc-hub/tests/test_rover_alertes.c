/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "rover/rv_services.h"

int main(void)
{
	rv_hub_status h;
	rv_hub_status_init(&h, "listening");
	rj ev = rj_obj();
	rj_set(&ev, "type", rj_str("base_degraded"));
	rj_set(&ev, "mountpoint", rj_str("A"));
	rv_hub_status_apply(&h, &ev);
	assert(h.alerts.a.n == 1);
	rv_hub_nouvelle_session(&h);
	assert(h.active.o.n == 0 && h.alerts.a.n == 0 && h.recent.a.n == 1);
	rv_hub_status_apply(&h, &ev);
	assert(h.alerts.a.n == 1 && h.recent.a.n == 2);
	rv_hub_nouvelle_session(&h);
	assert(h.active.o.n == 0 && h.alerts.a.n == 0 && h.recent.a.n == 2);
	rj_free(&ev);
	rv_hub_status_free(&h);
	return 0;
}
