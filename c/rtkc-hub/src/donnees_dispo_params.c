/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/availability : lecture des paramètres et calculs sans base (voir
 * donnees_dispo.h). Essayé par tests/test_donnees_dispo.c et fuzz/fuzz_donnees_dispo.c.
 */
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "donnees_dispo.h"
#include "query.h"

#include "mh_common.h"

static int64_t borne(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

bool mh_dispo_mountpoint_ok(const char *s, size_t n)
{
	if (!s || n == 0 || n > 100)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		      c == '.'))
			return false;
	}
	return true;
}

bool mh_dispo_pays_ok(const char *s, size_t n)
{
	if (!s || n == 0 || n > MH_DISPO_PAYS_MAX)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-'))
			return false;
	}
	return true;
}

static void refus(mh_ctx *c, const char *m)
{
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
}

int mh_dispo_params_lire(mh_ctx *c, mh_dispo_params *p)
{
	memset(p, 0, sizeof *p);
	mh_qfield q[5] = {{.name = "hours", .type = MH_Q_I64},
			  {.name = "days", .type = MH_Q_I64},
			  {.name = "mountpoint", .type = MH_Q_STR},
			  {.name = "country", .type = MH_Q_STR},
			  {.name = "windows", .type = MH_Q_BOOL}};
	if (mh_query(c, q, 5) != 0) {
		mh_qfields_free(q, 5);
		return -1;
	}
	int rc = -1;
	if (q[2].present && !mh_dispo_mountpoint_ok(q[2].s, q[2].len)) {
		refus(c, "mountpoint invalide");
		goto out;
	}
	if (q[3].present && !mh_dispo_pays_ok(q[3].s, q[3].len)) {
		refus(c, "country invalide : 1 à 16 lettres, chiffres, espaces ou tirets");
		goto out;
	}
	p->fenetres = q[4].present && q[4].b;
	if (p->fenetres && (!q[2].present || q[0].present || q[1].present || q[3].present)) {
		refus(c, "windows=true demande seulement un mountpoint");
		goto out;
	}
	if (q[1].present) {
		p->par_jour = true;
		p->jours = borne(q[1].i, 1, MH_DISPO_JOURS_MAX);
		p->secondes = p->jours * 86400;
		p->pas = 86400;
	} else {
		p->heures = borne(q[0].present ? q[0].i : 24, 1, MH_DISPO_HEURES_MAX);
		p->secondes = p->heures * 3600;
		p->pas = 900;
	}
	if (q[2].present) {
		p->mountpoint = q[2].s;
		q[2].s = nullptr;
	}
	if (q[3].present) {
		p->pays = q[3].s;
		q[3].s = nullptr;
	}
	rc = 0;
out:
	mh_qfields_free(q, 5);
	return rc;
}

void mh_dispo_params_free(mh_dispo_params *p)
{
	free(p->mountpoint);
	free(p->pays);
	p->mountpoint = p->pays = nullptr;
}

size_t mh_dispo_coupures(const int64_t *muets, size_t n, int64_t pas, int64_t (*out)[2])
{
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		int64_t debut = muets[i], fin;
		if (ckd_add(&fin, debut, pas))
			fin = INT64_MAX;
		if (k > 0 && out[k - 1][1] == debut) {
			out[k - 1][1] = fin;
		} else {
			out[k][0] = debut;
			out[k][1] = fin;
			k++;
		}
	}
	return k;
}

bool mh_dispo_date(int64_t s, char out[32])
{
	/* 0000-01-01 et 9999-12-31 23:59:59 */
	if (s < -62167219200LL || s > 253402300799LL) {
		out[0] = 0;
		return false;
	}
	time_t t = (time_t)s;
	struct tm tm;
	if (!gmtime_r(&t, &tm)) {
		out[0] = 0;
		return false;
	}
	/* années de 0 à 9999 : %Y écrit au plus 4 chiffres, complétés à 4 ci-dessous */
	char an[8];
	if (strftime(an, sizeof an, "%Y", &tm) == 0 || strftime(out, 32, "-%m-%dT%H:%M:%SZ", &tm) != 16) {
		out[0] = 0;
		return false;
	}
	size_t la = strlen(an);
	if (la > 4) {
		out[0] = 0;
		return false;
	}
	memmove(out + 4, out, 17);
	memset(out, '0', 4 - la);
	memcpy(out + 4 - la, an, la);
	return true;
}
