/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Les adresses de documentation sont des octets en mémoire, sans socket. */
#include "comptes.h"
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
	mh_app app = {0};
	app.cfg.tls_admin = "vpn";
	mh_ctx ctx = {.app = &app, .transport = MH_TRANSPORT_TLS, .peer_bin = {192, 0, 2, 1}, .peer_len = 4};
	if (unsetenv("WG_SUBNET") || mh_tls_admin_allowed(&ctx))
		return 1;
	ctx.peer_bin[0] = 127;
	if (!mh_tls_admin_allowed(&ctx))
		return 1;
	ctx.peer_bin[0] = 192;
	app.cfg.tls_admin = "open";
	if (!mh_tls_admin_allowed(&ctx))
		return 1;
	puts("Administration sur le port des Stations : pair extérieur refusé, accès local et politique ouverte vérifiés");
	return 0;
}
