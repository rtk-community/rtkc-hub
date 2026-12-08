// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Filtre RTCM d'un point de montage (filtre.h).

#define _POSIX_C_SOURCE 200809L

#include "rtcm/filtre.h"

#include <stdlib.h>
#include <string.h>

[[nodiscard]] struct rtcm_filtre *rtcm_filtre_creer(const char *apply)
{
	struct rtcm_filtre *f = calloc(1, sizeof *f);
	if (f == nullptr) {
		return nullptr;
	}
	f->apply = strdup(apply);
	if (f->apply == nullptr) {
		free(f);
		return nullptr;
	}
	f->refs = 1;
	return f;
}

void rtcm_filtre_regle(struct rtcm_filtre *f, unsigned int type, enum rtcm_action a)
{
	if (type == 0 || type >= RTCM_TYPES || f->action[type] != RTCM_JETER) {
		return;
	}
	f->action[type] = a;
}

void rtcm_filtre_prendre(struct rtcm_filtre *f)
{
	f->refs++;
}

void rtcm_filtre_lacher(struct rtcm_filtre *f)
{
	if (f == nullptr || --f->refs > 0) {
		return;
	}
	free(f->apply);
	free(f);
}

[[nodiscard]] enum rtcm_action rtcm_filtre_action(const struct rtcm_filtre *f, const struct rtcm_paquet *p)
{
	if (p->genre == RTCM_HORS_TRAME || p->type == 0 || p->type >= RTCM_TYPES) {
		return RTCM_JETER;
	}
	enum rtcm_action a = f->action[p->type];
	if (a != RTCM_PASSER && p->genre == RTCM_TRAME_CRC_FAUX) {
		return RTCM_JETER;
	}
	return a;
}
