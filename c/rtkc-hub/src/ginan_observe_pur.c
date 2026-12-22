/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Ginan observé, partie pure : voir ginan_observe.h. */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>

#include "ginan_observe.h"

const char *mh_gobs_nom(mh_gobs_etat e)
{
	switch (e) {
	case MH_GOBS_ABSENT:
		return "absent";
	case MH_GOBS_MUET:
		return "muet";
	case MH_GOBS_PERIME:
		return "perime";
	case MH_GOBS_PUBLIE:
		return "publie";
	}
	return "absent";
}

mh_gobs_etat mh_gobs_classer(bool connecte, uint64_t messages_ssr, size_t exploitables)
{
	if (!connecte)
		return MH_GOBS_ABSENT;
	if (!messages_ssr)
		return MH_GOBS_MUET;
	return exploitables ? MH_GOBS_PUBLIE : MH_GOBS_PERIME;
}

const char *mh_gobs_divergence(bool demande, mh_gobs_etat e, const char *cause_etat, char *cause, size_t n)
{
	const char *c = cause_etat && *cause_etat ? cause_etat : "cause inconnue";
	if (n)
		cause[0] = '\0';
	if (demande) {
		switch (e) {
		case MH_GOBS_PUBLIE:
			return nullptr;
		case MH_GOBS_ABSENT:
			snprintf(cause, n, "Ginan demandé, mais son flux est absent : %s", c);
			return "demande_absent";
		case MH_GOBS_MUET:
			snprintf(cause, n, "Ginan demandé, mais son flux est muet : %s", c);
			return "demande_muet";
		case MH_GOBS_PERIME:
			snprintf(cause, n, "Ginan demandé, mais ses corrections sont périmées : %s", c);
			return "demande_perime";
		}
		return nullptr;
	}
	switch (e) {
	case MH_GOBS_ABSENT:
		return nullptr;
	case MH_GOBS_PUBLIE:
		snprintf(cause, n, "flux publié alors que Ginan est désactivé");
		return "non_demande_publie";
	case MH_GOBS_PERIME:
		snprintf(cause, n, "flux publié alors que Ginan est désactivé (corrections périmées : %s)", c);
		return "non_demande_perime";
	case MH_GOBS_MUET:
		snprintf(cause, n, "point de montage servi alors que Ginan est désactivé (flux muet)");
		return "non_demande_muet";
	}
	return nullptr;
}

void mh_gobs_plus_recent(const ge_ssr_store *st, ge_epoch now, double *orbite_s, double *horloge_s)
{
	*orbite_s = NAN;
	*horloge_s = NAN;
	for (size_t i = 0; i < st->n_sats; i++) {
		const ge_ssr_sat *x = &st->sats[i];
		if (x->orbit.has) {
			double a = ge_epoch_diff(now, x->orbit.s.epoch);
			if (isfinite(a) && (isnan(*orbite_s) || a < *orbite_s))
				*orbite_s = a;
		}
		if (x->clock.has) {
			double a = ge_epoch_diff(now, x->clock.s.epoch);
			if (isfinite(a) && (isnan(*horloge_s) || a < *horloge_s))
				*horloge_s = a;
		}
	}
}

void mh_gobs_cause(mh_gobs_etat e, uint64_t octets, uint64_t messages_ssr, double orbite_s, double horloge_s,
		   double seuil_orbite_s, double seuil_horloge_s, int lecture_s, char *out, size_t n)
{
	if (!n)
		return;
	out[0] = '\0';
	if (e == MH_GOBS_MUET) {
		snprintf(out, n, "aucun message SSR reçu en %d s (%" PRIu64 " octets lus)", lecture_s, octets);
	} else if (e == MH_GOBS_PERIME) {
		char o[32] = "aucune", h[32] = "aucune";
		if (isfinite(orbite_s))
			snprintf(o, sizeof o, "%.1f s", orbite_s);
		if (isfinite(horloge_s))
			snprintf(h, sizeof h, "%.1f s", horloge_s);
		snprintf(out, n,
			 "aucun satellite exploitable sur %" PRIu64 " messages SSR : orbite la plus récente %s, "
			 "horloge la plus récente %s (seuils %.0f s et %.0f s)",
			 messages_ssr, o, h, seuil_orbite_s, seuil_horloge_s);
	}
}
