/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include <stdint.h>
#include <stdlib.h>

#include "vbs_plus_read.h"
#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > MH_VP_JSON_MAX)
		return 0;
	for (unsigned int i = 0; i < MH_VP_SOURCES; i++) {
		enum mh_vbs_plus_source kind = (enum mh_vbs_plus_source)i;
		json_t *v = mh_vbs_plus_parse(kind, (const char *)data, size, 1700000001., -1, 0, 0);
		if (!json_is_object(v) || !json_is_string(json_object_get(v, "state")) ||
		    json_object_get(v, "config") || json_object_get(v, "rover") || json_object_get(v, "positions"))
			abort();
		if (kind == MH_VP_EVENTS && json_array_size(json_object_get(v, "items")) > MH_VP_EVENTS_MAX)
			abort();
		json_decref(v);
	}
	return 0;
}
