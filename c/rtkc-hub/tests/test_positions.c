/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "positions.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check(json_t *row, enum mh_pos_state state, const char *why)
{
	mh_pos_verdict v = mh_position(row,0.05,true);
	assert(v.state == state);
	assert(why ? v.reason && !strcmp(why,v.reason) : v.reason == nullptr);
}

int main(void)
{
	json_t *p = json_object();
	check(p,MH_UNCHECKED,nullptr);
	json_object_set_new(p,"neighbours_on",json_true());
	check(p,MH_STOPPED,"watch_stale");
	json_object_set_new(p,"recent",json_true());
	check(p,MH_STOPPED,"no_reference");
	json_object_set_new(p,"reference",json_true());
	json_object_set_new(p,"verdict",json_string("silent"));
	check(p,MH_STOPPED,"silent");
	json_object_set_new(p,"verdict",json_string("ok"));
	check(p,MH_PENDING,"computing");
	json_object_set_new(p,"rtk",json_string("no_reference"));
	check(p,MH_STOPPED,"no_neighbour");
	json_object_set_new(p,"same_site",json_true());
	check(p,MH_STOPPED,"same_site");
	json_object_set_new(p,"satellite_on",json_true());
	check(p,MH_PENDING,"computing");
	json_object_set_new(p,"ppp",json_string("waiting"));
	json_object_set_new(p,"no_ssr",json_true());
	check(p,MH_STOPPED,"no_corrections");
	json_object_set_new(p,"rtk",json_string("down"));
	check(p,MH_STOPPED,"no_stream");
	json_object_set_new(p,"rtk",json_string("float"));
	json_object_set_new(p,"solutions",json_integer(2));
	check(p,MH_PENDING,"computing");
	json_object_set_new(p,"solutions",json_integer(3));
	check(p,MH_PENDING,"split");
	json_object_set_new(p,"ratio",json_real(0.79));
	json_object_set_new(p,"horizontal_m",json_real(0.04));
	json_object_set_new(p,"up_m",json_real(-0.02));
	check(p,MH_PENDING,"split");
	json_object_set_new(p,"measured",json_true());
	check(p,MH_IN_PLACE,nullptr);
	json_object_set_new(p,"verdict",json_string("network"));
	check(p,MH_IN_PLACE,nullptr);
	json_object_set_new(p,"verdict",json_string("equipment"));
	check(p,MH_IN_PLACE,nullptr);
	json_object_set_new(p,"verdict",json_string("ok"));
	json_object_set_new(p,"up_m",json_real(-0.05));
	check(p,MH_PENDING,"split");
	json_object_set_new(p,"up_m",json_real(-0.02));
	json_object_set_new(p,"horizontal_m",json_real(0.05));
	check(p,MH_PENDING,"split");
	json_object_set_new(p,"horizontal_m",json_real(0.04));
	json_object_set_new(p,"ratio",json_real(0.8));
	check(p,MH_PENDING,"split");
	json_object_set_new(p,"verdict",json_string("moved"));
	json_object_set_new(p,"confidence",json_real(0.6));
	assert(mh_position(p,0.05,true).check_1005);
	check(p,MH_PENDING,"split");
	json_object_set_new(p,"confidence",json_real(0.79));
	check(p,MH_PENDING,"split");
	json_object_set_new(p,"confidence",json_real(0.8));
	check(p,MH_MOVED,nullptr);
	assert(!strcmp(mh_position(p,0.05,false).reason,"watch_off"));
	json_decref(p);
	puts("Position des bases · états et seuils vérifiés");
}
