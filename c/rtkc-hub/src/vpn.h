/* Tunnel WireGuard entre les bases et le caster (vpn.rs) : configuration, pairs, clés. */
#ifndef MH_VPN_H
#define MH_VPN_H

#include "buf.h"
#include "compat.h"
#include "db.h"

typedef struct {
	bool enabled;
	char dir[512];
	bool has_endpoint;
	char endpoint[256];
	char subnet[128]; /* « 10.88.0 » ; le caster est en .1 */
} mh_vpn;

/* VpnConfig::from_env (WG_ENABLE, WG_DIR, WG_ENDPOINT, WG_SUBNET ; valeurs blanches ignorées). */
void mh_vpn_from_env(mh_vpn *v);
/* VpnConfig::contains : « <subnet>.<u8> ». */
NODISCARD bool mh_vpn_contains(const mh_vpn *v, const char *ip);
/* server_public_key : contenu de WG_DIR/server.pub sans blancs autour, s'il fait 44 octets. */
NODISCARD bool mh_vpn_server_key(const mh_vpn *v, char out[45]);
/* keypair : clés X25519 en base64 (44 caractères). 0, ou -1. */
NODISCARD int mh_vpn_keypair(char priv[45], char pub[45]);
/* allocate : première adresse libre (.2 à .254) ; 0, 1 (sous-réseau plein), ou -1 (base). */
NODISCARD int mh_vpn_allocate(mh_db *db, const mh_vpn *v, char out[160]);
/* write_peers : 0, ou -1 et le message (comme anyhow, avec la cause) dans err. */
NODISCARD int mh_vpn_write_peers(mh_db *db, const mh_vpn *v, char *err, size_t el);
/* client_config */
void mh_vpn_client_config(const char *priv, const char *addr, const char *server_pub, const char *endpoint,
			  const char *server_addr, mh_buf *out);

#endif
