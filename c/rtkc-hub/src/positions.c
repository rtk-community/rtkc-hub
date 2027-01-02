/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "positions.h"
#include <math.h>
#include <string.h>

/* L’ordre des états donne aussi la priorité dans la liste. */
const char *const mh_pos_names[] = {"moved","stopped","pending","in_place","unchecked"};

static double measure(const json_t *p, const char *key)
{
	json_t *v = json_object_get(p,key);
	return json_is_number(v) ? json_number_value(v) : NAN;
}

static bool yes(const json_t *p, const char *key)
{
	return json_is_true(json_object_get(p,key));
}

static bool is(const json_t *p, const char *key, const char *value)
{
	const char *s = json_string_value(json_object_get(p,key));
	return s && !strcmp(s,value);
}

static bool down(const json_t *p, const char *key)
{
	return is(p,key,"down") || is(p,key,"error");
}

mh_pos_verdict mh_position(const json_t *row, double threshold, bool enabled)
{
	bool r = yes(row,"neighbours_on"), p = yes(row,"satellite_on");
	double c = measure(row,"confidence");
	bool moved = is(row,"verdict","moved"), single = moved && c == 0.6;
	if (!r && !p)
		return (mh_pos_verdict){MH_UNCHECKED,nullptr,single};
	if (!enabled || !yes(row,"recent"))
		return (mh_pos_verdict){MH_STOPPED,enabled ? "watch_stale" : "watch_off",single};
	if (is(row,"verdict","silent"))
		return (mh_pos_verdict){MH_STOPPED,"silent",single};
	if (!yes(row,"reference"))
		return (mh_pos_verdict){MH_STOPPED,"no_reference",single};
	if (measure(row,"solutions") >= 3) {
		if (moved && c >= 0.8)
			return (mh_pos_verdict){MH_MOVED,nullptr,false};
		double h = measure(row,"horizontal_m"), u = measure(row,"up_m"), f = measure(row,"ratio");
		if (h >= 0 && h < threshold && fabs(u) < threshold && f >= 0 && f < 0.8 && yes(row,"measured"))
			return (mh_pos_verdict){MH_IN_PLACE,nullptr,single};
		return (mh_pos_verdict){MH_PENDING,"split",single};
	}
	bool rs = r && down(row,"rtk"), ps = p && down(row,"ppp");
	bool isolated = r && is(row,"rtk","no_reference");
	bool missing = p && is(row,"ppp","waiting") && !yes(row,"ppp_live") && yes(row,"no_ssr");
	if ((!r || rs || isolated) && (!p || ps || missing))
		return (mh_pos_verdict){MH_STOPPED,rs || ps ? "no_stream" : missing ? "no_corrections" :
			yes(row,"same_site") ? "same_site" : "no_neighbour",single};
	return (mh_pos_verdict){MH_PENDING,"computing",single};
}
