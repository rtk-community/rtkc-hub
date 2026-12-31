/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Banc uniquement. La clé de la version distribuée reste une constante. */
#include <stdlib.h>
#include "publication.h"

/* Le scénario figé crée les plans avant le premier appel des Stations.
 * Dans son processus d'essai seulement, dater quatre contacts de boucle
 * locale. Le choix des destinataires reste celui du programme. */
[[gnu::constructor]] static void contacts_du_scenario(void)
{
	if (!getenv("BANC_CONTACTS_PUBLICATION"))
		return;
	mh_http_head head = {0};
	mh_ctx ctx = {.req = &head, .transport = MH_TRANSPORT_PLAIN, .peer_bin = {127, 0, 0, 1}, .peer_len = 4};
	const char *const noms[] = {"ALPHA", "BRAVO", "DELTA", "ECHO"};
	for (size_t i = 0; i < sizeof noms / sizeof *noms; i++)
		if (!mh_publication_transport(&ctx, noms[i]))
			abort();
}

const char *__real_mh_publication_key(void);
const char *__wrap_mh_publication_key(void);
const char *__wrap_mh_publication_key(void)
{
	const char *cle = getenv("ESSAI_PUBLICATION");
	return cle ? cle : __real_mh_publication_key();
}

/* Représenter une Station hors tunnel avec une connexion locale. L'essai peut
 * retirer le privilège de la boucle locale, jamais en ajouter un. */
bool __real_mh_peer_tunnel(const unsigned char *ip, size_t len);
bool __wrap_mh_peer_tunnel(const unsigned char *ip, size_t len);
bool __wrap_mh_peer_tunnel(const unsigned char *ip, size_t len)
{
	return !getenv("ESSAI_HORS_TUNNEL") && __real_mh_peer_tunnel(ip, len);
}
