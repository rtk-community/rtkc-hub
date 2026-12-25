/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles automatiques des bases : fonctions pures (voir bases_regles.h).
 */
#include "bases_regles.h"

#include <math.h>
#include <string.h>

const char *const MH_BR_CODES[MH_BR_N] = {"muette", "deplacee", "hors_plaque", "altitude", "mobile", "mer"};

int mh_br_indice(const char *code, size_t n)
{
	if (!code)
		return -1;
	for (int i = 0; i < MH_BR_N; i++)
		if (strlen(MH_BR_CODES[i]) == n && !memcmp(MH_BR_CODES[i], code, n))
			return i;
	return -1;
}

bool mh_br_coupe(uint32_t coupes, const char *code)
{
	int i = code ? mh_br_indice(code, strlen(code)) : -1;
	return i >= 0 && (coupes & (UINT32_C(1) << i)) != 0;
}

bool mh_br_altitude_hors(double du)
{
	return isfinite(du) && fabs(du) > MH_BR_ALTITUDE_M;
}

bool mh_br_mer_declaree(const char *situation)
{
	return situation && (!strcmp(situation, "offshore") || !strcmp(situation, "mobile"));
}

/* Curseur : instant en microsecondes, séquence par base, nom UTF-8 en hexadécimal. */
static bool entier(const char *s, size_t n)
{
	if (!n || n > 19 || (n > 1 && s[0] == '0') ||
	    (n == 19 && memcmp(s, "9223372036854775807", 19) > 0))
		return false;
	for (size_t i = 0; i < n; i++)
		if (s[i] < '0' || s[i] > '9')
			return false;
	return true;
}

bool mh_br_curseur(const char *s, size_t n, mh_br_page *p)
{
	if (!s || !p || !n || n > MH_BR_CURSEUR || memchr(s, 0, n))
		return false;
	const char *a = memchr(s, '.', n);
	if (!a || !entier(s, (size_t)(a - s)))
		return false;
	const char *b = memchr(a + 1, '.', n - (size_t)(a + 1 - s));
	if (!b || !entier(a + 1, (size_t)(b - a - 1)))
		return false;
	size_t m = n - (size_t)(b + 1 - s);
	if (!m || m % 2)
		return false;
	*p = (mh_br_page){0};
	memcpy(p->us, s, (size_t)(a - s));
	memcpy(p->seq, a + 1, (size_t)(b - a - 1));
	const char chiffres[] = "0123456789abcdef";
	for (size_t i = 0; i < m; i += 2) {
		const char *u = strchr(chiffres, b[i + 1]);
		const char *v = strchr(chiffres, b[i + 2]);
		if (!u || !v || (u == chiffres && v == chiffres))
			return false;
		p->mp[i / 2] = (char)((u - chiffres) * 16 + (v - chiffres));
	}
	return true;
}

bool mh_br_vu(double age_s, double avant, double actuel)
{
	return isfinite(age_s) && age_s >= 0 && age_s <= MH_BR_VU_JOURS * 86400.0 &&
	       isfinite(avant) && avant >= 0 && isfinite(actuel) && actuel >= 0 && actuel <= avant + MH_BR_VU_MM_AN;
}

const char *mh_br_action(bool active, bool degrade, bool coupe)
{
	if (!active)
		return "notify";
	if (coupe)
		return degrade ? "cut" : "custom";
	return degrade ? "degrade" : "notify";
}
