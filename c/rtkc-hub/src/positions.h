/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_POSITIONS_H
#define MH_POSITIONS_H
#include "compat.h"
#include <jansson.h>

enum mh_pos_state { MH_MOVED, MH_STOPPED, MH_PENDING, MH_IN_PLACE, MH_UNCHECKED, MH_POS_STATES };
typedef struct {
	enum mh_pos_state state;
	const char *reason;
	bool check_1005;
} mh_pos_verdict;

extern const char *const mh_pos_names[MH_POS_STATES];
NODISCARD mh_pos_verdict mh_position(const json_t *row, double threshold, bool enabled);
#endif
