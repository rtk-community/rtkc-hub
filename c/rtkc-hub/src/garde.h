/*
 * Garde du navigateur et adresses (conversion de crates/hub/src/garde.rs et clientip.rs).
 */
#ifndef MH_GARDE_H
#define MH_GARDE_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#include "http.h"

typedef struct {
	unsigned char addr[16];
	size_t len; /* 4 ou 16 */
	unsigned prefix;
} mh_net;

typedef struct {
	mh_net *v;
	size_t n;
} mh_netlist;

typedef struct {
	char **v;
	size_t n;
} mh_strlist;

/* clientip::Net::parse : « adresse » ou « adresse/préfixe », blancs autour ignorés. */
NODISCARD bool mh_net_parse(const char *s, size_t n, mh_net *out);
/* Net::contains, avec l'adresse IPv4 vue en IPv6 ramenée à IPv4. */
NODISCARD bool mh_net_contains(const mh_net *net, const unsigned char *ip, size_t len);
/* clientip::parse_list : éléments vides sautés, illisibles ignorés ; rend le nombre lu. */
NODISCARD int mh_netlist_parse(const char *s, mh_netlist *out);
void mh_netlist_free(mh_netlist *l);
NODISCARD bool mh_netlist_contains(const mh_netlist *l, const unsigned char *ip, size_t len);

/* Lecture d'une adresse texte (IPv4 ou IPv6) ; IPv4 vue en IPv6 ramenée à 4 octets. */
NODISCARD bool mh_ip_parse(const char *s, size_t n, unsigned char out[16], size_t *len);
void mh_ip_canonical(unsigned char ip[16], size_t *len);
/* Adresse abrégée pour les journaux et les alertes (audit de conservation, décision D4 du
 * propriétaire du 08/12/2026 : jamais d'adresse IP complète dans un journal ni dans une alerte).
 * IPv4 : « a.b.c.x » (les 24 premiers bits) ; IPv6 : « h1:h2:h3::x » (les 48 premiers bits) ; IPv4
 * projetée en IPv6 : comme une IPv4. « a.b.c.d:port », « [adresse]:port » et « adresse/masque »
 * sont acceptés, port et masque retirés. Texte illisible : « adresse illisible » (le texte reçu
 * n'est jamais recopié : il peut contenir autre chose qu'une adresse). */
enum { MH_IP_TRONQUEE_MAX = 48 };
void mh_ip_tronquee(const char *s, size_t n, char out[MH_IP_TRONQUEE_MAX]);
/* Ipv6Addr::fmt de Rust (texte d'une adresse IPv6, « ::ffff:a.b.c.d » pour une IPv4 projetée). */
void mh_ipv6_text(const unsigned char ip[16], char out[64]);
/* station::vpn_allowed(peer, vpn, "required") sur l'adresse BRUTE de la connexion : la boucle locale
 * (127.0.0.0/8 ou ::1) ou une adresse du tunnel « <sous-réseau>.<octet> », en IPv4 ou en IPv4
 * projetée (::ffff:a.b.c.d). Comme IpAddr::is_loopback du Rust, « ::ffff:127.0.0.1 » n'est PAS la
 * boucle locale : c'est un client IPv4 local vu par un écouteur « [::] », donc hors tunnel. */
NODISCARD bool mh_peer_vpn_allowed(const unsigned char *ip, size_t len, const char *subnet);

/* garde::host_name (dans `out`, minuscules) et garde::host_allowed. */
void mh_host_name(mh_slice host, mh_buf *out);
NODISCARD bool mh_host_allowed(mh_slice host, const mh_strlist *declared);
/* Autorité « nom[:port] » reconstruite depuis l'en-tête Host, pour écrire une adresse que quelqu'un
 * ouvrira (propre au hub C : le Rust recopie l'en-tête). Seuls sont admis un nom d'hôte (lettres
 * ASCII, chiffres, « - », « _ », « . »), une adresse IPv4, ou une adresse IPv6 entre crochets,
 * suivis ou non de « : » et d'un port décimal de 1 à 65535. Faux pour tout autre texte, sans rien
 * garder. `nom` reçoit le nom seul (sans crochets), `out` l'autorité, en minuscules. Dit la forme
 * seulement : l'appelant décide si ce nom est permis. */
NODISCARD bool mh_host_autorite(mh_slice host, mh_buf *nom, mh_buf *out);
/* garde::is_write : méthode autre que GET/HEAD/OPTIONS, ou ouverture de WebSocket. */
NODISCARD bool mh_is_write(const mh_http_head *h);
/* garde::origin_allowed : NULL si permis, sinon le code d'erreur (« origin_refused »). */
NODISCARD const char *mh_origin_allowed(const mh_http_head *h, const mh_strlist *allowed);

/* clientip::resolve : adresse retenue (X-Forwarded-For de droite à gauche derrière un
 * mandataire de confiance). `out` reçoit 4 ou 16 octets. */
void mh_client_ip(const unsigned char *peer, size_t peer_len, const mh_http_head *h,
		  const mh_netlist *trusted, unsigned char out[16], size_t *out_len);

void mh_strlist_free(mh_strlist *l);
NODISCARD int mh_strlist_push(mh_strlist *l, const char *s, size_t n);

/* Portée d'un jeton de compte IA (ai1), agent::check_scope du Rust : lecture (GET, HEAD) sauf le
 * détail d'un rover, la modération et le flux temps réel ; écriture de ses seules propositions.
 * Fonction pure, jugée sur le chemin que le routeur sert (mh_http_request_path). */
NODISCARD bool mh_agent_in_scope(const mh_http_head *h);

#endif
