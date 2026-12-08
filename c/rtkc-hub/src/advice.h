/* Constats sur le flux (api/station.rs : advice_findings, telemetry_findings), règles pures : advice.c. */
#ifndef MH_ADVICE_H
#define MH_ADVICE_H

#include <jansson.h>
#include <stddef.h>

/* station::advice_findings : constats ajoutés à `out` (tableau). */
void mh_advice_findings(json_t *receiver, json_t *declared, json_t *suite, json_t *sats, json_t *const *others,
			size_t nothers, json_t *out);
/* station::telemetry_findings */
void mh_telemetry_findings(json_t *tel, json_t *out);

#endif
