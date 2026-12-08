/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Durée de coupure d'une mise à jour du hub : voir coupure.h. */
#include "coupure.h"

#include <math.h>
#include <stdlib.h>

static int croissant(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y ? 1 : 0;
}

static json_t *rond(double v)
{
	return isfinite(v) ? json_real(round(v * 10.0) / 10.0) : json_null();
}

json_t *mh_coupure_mesurer(double *t, size_t n, double debut, double fin, double intervalle, double maintenant)
{
	if (!isfinite(debut) || !isfinite(fin) || !isfinite(intervalle) || intervalle <= 0.0 || fin < debut)
		return json_pack("{s:s, s:n, s:n, s:n, s:I, s:n}", "state", "no_reports", "gap_s", "lower_s", "upper_s",
				 "reports", (json_int_t)0, "interval_s");
	size_t m = 0;
	for (size_t i = 0; i < n; i++)
		if (isfinite(t[i]))
			t[m++] = t[i];
	qsort(t, m, sizeof *t, croissant);
	bool avant = false, apres = false;
	double gap = 0.0;
	for (size_t i = 0; i < m; i++) {
		avant = avant || t[i] <= debut;
		apres = apres || t[i] >= fin;
		if (i > 0 && t[i] - t[i - 1] > gap)
			gap = t[i] - t[i - 1];
	}
	if (!avant || !apres) {
		bool ouverte = isfinite(maintenant) && maintenant < fin + MH_COUPURE_APRES_S;
		return json_pack("{s:s, s:n, s:n, s:n, s:I, s:o}", "state", ouverte ? "pending" : "no_reports", "gap_s",
				 "lower_s", "upper_s", "reports", (json_int_t)m, "interval_s", rond(intervalle));
	}
	double bas = gap - intervalle;
	return json_pack("{s:s, s:o, s:o, s:o, s:I, s:o}", "state", "measured", "gap_s", rond(gap), "lower_s",
			 rond(bas > 0.0 ? bas : 0.0), "upper_s", rond(gap), "reports", (json_int_t)m, "interval_s",
			 rond(intervalle));
}
