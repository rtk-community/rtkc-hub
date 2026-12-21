/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_VBS_RUNTIME_H
#define MH_VBS_RUNTIME_H
#include <jansson.h>
#include <stddef.h>

int mh_vbs_manifest(const char *cache, size_t nc, const char *coords, size_t nx, char out[512]);
json_t *mh_vbs_runtime(bool enabled, bool executable, const char *bin, const char *dir, double now);
#endif
