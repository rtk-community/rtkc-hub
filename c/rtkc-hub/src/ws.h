/*
 * WebSocket (RFC 6455), côté serveur, comme tungstenite 0.29 derrière axum (core::ws) : clé
 * d'acceptation, lecture des trames du client (masquées, sans bit réservé, contrôle ≤ 125 octets
 * et non fragmenté, messages fragmentés réassemblés, texte en UTF-8), trames du serveur. Fonctions
 * pures (fuzz_ws) ; le serveur (server.c) les emploie dans le fil réseau.
 */
#ifndef MH_WS_H
#define MH_WS_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "http.h"

/* Taille maximale d'une trame et d'un message reçus (tungstenite : 16 et 64 Mio ; le hub C :
 * 1 Mio, borne mémoire, voir suivi.md). */
#define MH_WS_MAX ((size_t)1024 * 1024)

struct mh_ctx;
/* Extracteur WebSocketUpgrade d'axum (routes_ws.c) : clé du client, ou nullptr et le refus écrit. */
const mh_slice *mh_ws_upgrade_key(struct mh_ctx *c);
/* Première valeur de Sec-WebSocket-Protocol, ou nullptr. */
const mh_slice *mh_ws_protocol_header(const struct mh_ctx *c);

/* Sec-WebSocket-Accept : base64(SHA-1(clé + GUID)), 28 caractères et un zéro. */
void mh_ws_accept(const char *key, size_t n, char out[29]);

typedef enum {
	MH_WS_NONE,  /* rien de complet (trame de données intermédiaire, pong) */
	MH_WS_TEXT,  /* message texte complet (ignoré par core::ws) */
	MH_WS_BINARY,
	MH_WS_PING,  /* répondre par un pong de même charge */
	MH_WS_CLOSE, /* fin de la boucle de core::ws : connexion fermée sans réponse */
} mh_ws_kind;

typedef struct {
	mh_buf msg;     /* message en cours de réassemblage */
	bool frag;      /* un message fragmenté est en cours */
	bool frag_text;
} mh_ws_reader;

void mh_ws_reader_init(mh_ws_reader *r);
/* Idem avec une taille maximale de message (max_message_size de tungstenite) ; un message plus
 * long est une erreur (-1). Le message complet (TEXT, BINARY) reste dans r->msg jusqu'à la
 * lecture suivante. */
void mh_ws_reader_init_max(mh_ws_reader *r, size_t max);
void mh_ws_reader_free(mh_ws_reader *r);

/* Lit une trame en tête de buf : octets consommés (> 0) et *kind (charge d'un ping dans *ping,
 * ≤ 125 octets), 0 s'il manque des octets, -1 si le client viole le protocole (connexion fermée,
 * comme l'erreur de tungstenite qui termine la boucle). */
NODISCARD long mh_ws_read(mh_ws_reader *r, const unsigned char *buf, size_t n, mh_ws_kind *kind,
			   unsigned char ping[125], size_t *ping_len);

/* Trame du serveur (non masquée, finale) : opcode 1 (texte) ou 10 (pong). */
void mh_ws_frame(int opcode, const void *payload, size_t n, mh_buf *out);

#endif
