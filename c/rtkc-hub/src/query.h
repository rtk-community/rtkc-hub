/* Extracteur Query d'axum pour des champs facultatifs (query.c). */
#ifndef MH_QUERY_H
#define MH_QUERY_H

#include <stdint.h>

#include "app.h"
#include "compat.h"

typedef enum { MH_Q_STR, MH_Q_BOOL, MH_Q_I64, MH_Q_U64, MH_Q_F64, MH_Q_I32 } mh_qtype;

typedef struct {
	const char *name;
	mh_qtype type;
	bool present;
	char *s; /* MH_Q_STR : texte UTF-8 (alloué) */
	size_t len;
	bool b;
	int64_t i;
	uint64_t u; /* MH_Q_U64 */
	double f;   /* MH_Q_F64 */
} mh_qfield;

/* 0, ou -1 et la réponse 400 d'axum écrite. */
NODISCARD int mh_query(mh_ctx *c, mh_qfield *f, size_t nf);
/* Idem pour une structure en #[serde(deny_unknown_fields)] : clé inconnue refusée. */
NODISCARD int mh_query_deny(mh_ctx *c, mh_qfield *f, size_t nf);
/* f64::from_str : nullptr et la valeur, ou le message de ParseFloatError. */
NODISCARD const char *mh_parse_f64(const char *s, size_t n, double *out);
void mh_qfields_free(mh_qfield *f, size_t nf);
/* SQuery des stations et des rovers (routes_rover_public.c) : rejet 400 « invalid_query » au
 * format des stations, avec le texte d'axum. */
NODISCARD int mh_squery(mh_ctx *c, mh_qfield *f, size_t nf);

#endif
