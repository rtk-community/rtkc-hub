/*
 * Cible libFuzzer : extracteur Query (src/query.c) sur une chaîne de requête quelconque.
 * Propriétés : jamais de plantage ; en cas de succès, les textes lus sont de l'UTF-8 valide
 * (décodage « avec pertes ») ; en cas de refus, une réponse 400.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "query.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = (const char *)data;
	h.query.n = size;
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	mh_qfield f[5] = {{.name = "a", .type = MH_Q_STR}, {.name = "b", .type = MH_Q_BOOL},
			  {.name = "n", .type = MH_Q_I64}, {.name = "u", .type = MH_Q_U64},
			  {.name = "f", .type = MH_Q_F64}};
	if (mh_query(&c, f, 5) == 0) {
		if (f[0].present && !mh_utf8_valid(f[0].s, f[0].len))
			abort();
	} else if (c.resp.status != 400) {
		abort();
	}
	mh_qfields_free(f, 5);
	mh_resp_free(&c.resp);
	/* #[serde(deny_unknown_fields)] (MembersPage) : clé inconnue refusée en 400. */
	mh_resp_init(&c.resp);
	mh_qfield g[1] = {{.name = "after", .type = MH_Q_STR}};
	if (mh_query_deny(&c, g, 1) == 0) {
		if (g[0].present && !mh_utf8_valid(g[0].s, g[0].len))
			abort();
	} else if (c.resp.status != 400) {
		abort();
	}
	mh_qfields_free(g, 1);
	mh_resp_free(&c.resp);
	return 0;
}
