/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* État de l'horloge du serveur : voir horloge.h. */
#define _DEFAULT_SOURCE 1
#include "horloge.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <sys/timex.h>

static json_t *ms(long v, double div)
{
	double x = (double)v / div;
	if (!isfinite(x))
		return json_null();
	return json_real(round(x * 1000.0) / 1000.0);
}

json_t *mh_horloge_decoder(int ret, int err, int status, long maxerror_us, long esterror_us, long offset)
{
	if (ret < 0) {
		/* EPERM : filtre seccomp ou droit refusé ; ENOSYS : noyau sans l'appel */
		const char *why = err == EPERM ? "adjtimex_denied" : err == ENOSYS ? "adjtimex_missing" : "adjtimex_failed";
		return json_pack("{s:n, s:s, s:n, s:n, s:n, s:s}", "synchronized", "state", "unknown", "maxerror_ms",
				 "esterror_ms", "offset_ms", "reason", why);
	}
	bool unsync = (status & STA_UNSYNC) != 0;
	bool sync = ret != TIME_ERROR && !unsync;
	const char *state = ret == TIME_OK	  ? "ok"
			    : ret == TIME_INS	  ? "leap_insert"
			    : ret == TIME_DEL	  ? "leap_delete"
			    : ret == TIME_OOP	  ? "leap_in_progress"
			    : ret == TIME_WAIT	  ? "leap_done"
			    : ret == TIME_ERROR ? "unsynchronized"
						  : "unknown";
	double div = (status & STA_NANO) ? 1e6 : 1e3;
	/* Sans synchronisation, les erreurs estimées n'ont pas de sens (le noyau les laisse
	 * croître jusqu'à 16 s) : on ne les montre pas. */
	return json_pack("{s:b, s:s, s:o, s:o, s:o, s:s}", "synchronized", sync, "state", state, "maxerror_ms",
			 sync ? ms(maxerror_us, 1e3) : json_null(), "esterror_ms",
			 sync ? ms(esterror_us, 1e3) : json_null(), "offset_ms", sync ? ms(offset, div) : json_null(),
			 "reason", sync ? "kernel_ntp_status" : "kernel_reports_unsynchronized");
}

json_t *mh_horloge_lire(void)
{
	struct timex tx = {0};
	tx.modes = 0; /* lecture seule */
	errno = 0;
	int r = adjtimex(&tx);
	int e = errno;
	return mh_horloge_decoder(r, e, tx.status, tx.maxerror, tx.esterror, tx.offset);
}

void mh_horloge_suivre(json_t *releve, double maintenant, mh_suivi_horloge *suivi)
{
	if (!json_is_false(json_object_get(releve, "synchronized")) || !isfinite(maintenant) || maintenant < 0) {
		*suivi = (mh_suivi_horloge){0};
		json_object_del(releve, "unsynced_s");
		return;
	}
	if (!suivi->en_cours || maintenant < suivi->precedent) {
		suivi->debut = maintenant;
		suivi->en_cours = true;
	}
	suivi->precedent = maintenant;
	double duree = maintenant - suivi->debut;
	json_object_set_new(releve, "unsynced_s", json_integer((int)fmin(duree, INT_MAX)));
}
