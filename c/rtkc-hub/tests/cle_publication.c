/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Banc uniquement. La clé de la version distribuée reste une constante. */
#include <stdlib.h>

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
