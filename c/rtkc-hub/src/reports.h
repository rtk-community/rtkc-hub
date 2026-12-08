/* Rapports d'erreur (reports.rs) : expurgation, empreinte ; erreur de uuid (reports.c). */
#ifndef MH_REPORTS_H
#define MH_REPORTS_H

#include <jansson.h>
#include <stddef.h>

#include "buf.h"
#include "compat.h"

#define MH_REPORT_MAX_MESSAGE 2000
#define MH_REPORT_MAX_CONTEXT 8192

/* reports::scrub (UTF-8 valide), écrit dans `out` (erreur collante). */
void mh_report_scrub(const char *s, size_t n, mh_buf *out);
/* api::reports::short : scrub des `max` premiers caractères. */
void mh_report_short(const char *s, size_t n, size_t max, mh_buf *out);
/* reports::scrub_context : nouvelle valeur, ou nullptr. */
NODISCARD json_t *mh_report_scrub_context(const json_t *v, size_t depth);
/* reports::fingerprint (24 caractères hexadécimaux). */
void mh_report_fingerprint(const char *origin, const char *software, const char *code, const char *message,
			   char out[25]);
/* Texte de l'erreur de uuid::Uuid::parse_str (uuid 1.29) pour un texte refusé. */
void mh_uuid_error(const char *s, size_t n, mh_buf *out);

/* uuid::Uuid::parse_str puis forme canonique (minuscules, tirets). */
NODISCARD bool mh_uuid_canon(const char *s, size_t n, char out[37]);

#endif
