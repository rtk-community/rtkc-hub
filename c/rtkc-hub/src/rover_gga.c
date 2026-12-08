/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover_ws::accept_gga et ligne d'état du caster (voir rover_ws.h) : fonctions pures,
 * comparées à l'oracle (GGA) et fuzzées. */
#include <string.h>

#include "gnss_codec/gc_nmea.h"
#include "rover_ws.h"
#include "text.h"

#include "mh_common.h"

static bool starts(const char *p, size_t n, const char *lit)
{
	size_t l = strlen(lit);
	return n >= l && !memcmp(p, lit, l);
}

static bool has(const char *p, size_t n, const char *lit)
{
	size_t l = strlen(lit);
	for (size_t i = 0; i + l <= n; i++)
		if (!memcmp(p + i, lit, l))
			return true;
	return false;
}

mh_rws_status_kind mh_rws_status(const char *line, size_t n)
{
	size_t a, l;
	mh_trim_unicode(line, n, &a, &l);
	const char *st = line + a;
	if (starts(st, l, "SOURCETABLE") || has(st, l, " 404"))
		return MH_RWS_UNKNOWN_MOUNT;
	if (has(st, l, " 401"))
		return MH_RWS_UNAUTHORIZED;
	if (!starts(st, l, "ICY 200") && !has(st, l, " 200"))
		return MH_RWS_REFUSED;
	return starts(st, l, "ICY") ? MH_RWS_ICY : MH_RWS_HTTP;
}

bool mh_rws_accept_gga(const char *text, size_t n, char out[124], size_t *out_len)
{
	size_t a, l;
	mh_trim_unicode(text, n, &a, &l);
	const char *t = text + a;
	/* t.len() > 120 || !t.starts_with('$') || !t.contains('*') */
	if (l > 120 || l == 0 || t[0] != '$' || !memchr(t, '*', l))
		return false;
	gc_gga g;
	if (gc_parse_gga(t, l, &g) != GC_OK)
		return false;
	memcpy(out, t, l);
	out[l] = '\r';
	out[l + 1] = '\n';
	*out_len = l + 2;
	return true;
}
