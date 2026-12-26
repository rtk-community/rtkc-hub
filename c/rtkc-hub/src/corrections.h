/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_CORRECTIONS_H
#define MH_CORRECTIONS_H
#include "compat.h"
#include <jansson.h>
#include <stdint.h>

typedef struct {
	json_t *net, *clients, *traffic, *near, *plus, *runtime;
	const char *vbs_mount;
	bool privileged, vbs;
	int64_t now_ms, snapshot_ms, included;
} mh_corr_input;

NODISCARD json_t *mh_corr_report(const mh_corr_input *in);
NODISCARD json_t *mh_corr_mounts(const json_t *snapshot);
#endif
