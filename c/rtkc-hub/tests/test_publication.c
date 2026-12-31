/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Appels fabriqués, sans connexion ni émission. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "publication.h"

static void cas(mh_transport transport, bool tunnel, const char *annonce, bool attendu,
		const char *cible, const char *arch, const char *motif)
{
	mh_http_head head = {0};
	mh_ctx c = {.req = &head, .transport = transport, .peer_bin = {192, 0, 2, 1}, .peer_len = 4};
	if (tunnel)
		c.peer_bin[0] = 127;
	if (annonce) {
		const char *nom = "x-station-update";
		head.headers[0] = (mh_http_header){{nom, strlen(nom)}, {annonce, strlen(annonce)}};
		head.nheaders = 1;
	}
	assert(mh_publication_transport(&c, "ESSAI") == attendu);
	json_t *v = json_object();
	assert(mh_publication_possible("ESSAI", "station", "aarch64-musl", "1.0.0", cible, arch, v)
	       == !strcmp(motif, "ready"));
	assert(!strcmp(json_string_value(json_object_get(v, "reason")), motif));
	json_decref(v);
}

int main(void)
{
	const char *ok = "project-v1/1.0.0/aarch64-musl";
	const char *a = "aarch64-musl";
	assert(!mh_publication_possible("SANS", "", "", "", "1.1.0", a, nullptr));
	cas(MH_TRANSPORT_PLAIN, false, ok, false, "1.1.0", a, "vpn_required");
	cas(MH_TRANSPORT_TLS, false, nullptr, false, "1.1.0", a, "vpn_required");
	cas(MH_TRANSPORT_TLS, false, "project-v1/1.0.0-rc.3/aarch64-musl", false, "1.1.0", a, "vpn_required");
	cas(MH_TRANSPORT_TLS, false, "project-v1/0.8.2/aarch64-musl", false, "1.1.0", a, "vpn_required");
	cas(MH_TRANSPORT_TLS, false, "project-v1/1.0.0/", false, "1.1.0", a, "vpn_required");
	cas(MH_TRANSPORT_TLS, false, ok, true, "1.0.0", a, "current");
	cas(MH_TRANSPORT_TLS, false, ok, true, "0.9.9", a, "current");
	cas(MH_TRANSPORT_TLS, false, ok, true, "1.0.0-rc.3", a, "current");
	cas(MH_TRANSPORT_TLS, false, ok, true, "1.1.0", "armv7-musl", "architecture");
	cas(MH_TRANSPORT_TLS, false, ok, true, "1.1.0", a, "ready");
	cas(MH_TRANSPORT_TLS, false, nullptr, false, "1.1.0", a, "vpn_required");
	cas(MH_TRANSPORT_PLAIN, true, nullptr, true, "1.1.0", a, "ready");
	puts("Transport et choix des Stations : 13 contrôles réussis");
	return 0;
}
