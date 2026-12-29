/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Serveur MCP « rtkc » (crates/hub/src/bin/mcp.rs) : met le hub à la portée d'un agent
 * (clients MCP, agent local) comme un jeu d'outils, par-dessus l'API des comptes
 * IA. JSON-RPC 2.0 sur l'entrée et la sortie standard, un message par ligne ; protocole MCP
 * 2025-06-18 (initialize, tools/list, tools/call, ping). Droits : ceux du jeton `ai1.…`
 * (RTKC_TOKEN ou RTKC_TOKEN_FILE ; anciens noms RTKC_* acceptés, avec un avertissement) ;
 * une seule écriture, une proposition qu'un opérateur approuve. Réponses tronquées à RTKC_MCP_MAX_CHARS caractères (60 000).
 * Écart voulu avec mcp.rs (29/11/2026) : les outils propose et help, faux dans le Rust, sont
 * corrigés ici (CORRIGES de tools/mcp_tools.py) ; l'outil reports du Rust n'est plus annoncé, sa
 * route étant refusée à un compte IA (RETIRES, 27/12/2026). Autre écart voulu (27/12/2026) : HUB_URL
 * en http:// est refusée sauf vers ce poste (127.0.0.1, ::1, localhost), et une redirection ne rend
 * plus le jeton à un autre hôte (mcp_http.h). Tout le reste suit le Rust à l'octet près.
 */
#ifndef MH_MCP_H
#define MH_MCP_H

#include <stddef.h>

#include <openssl/ssl.h>

#include "buf.h"
#include "compat.h"
#include "mcp_json.h"

typedef struct {
	SSL_CTX *ctx;
	char *url; /* HUB_URL sans « / » final */
	char *token;
	size_t max_chars;
} mcp_hub;

/* Hub::from_env : 0, ou -1 et le message dans `err`. */
NODISCARD int mcp_hub_from_env(mcp_hub *h, mh_buf *err);
void mcp_hub_free(mcp_hub *h);

/* handle : réponse (à libérer), ou nullptr pour une notification. `hub` nul et `hub_err` : la
 * configuration a échoué avec ce message. */
NODISCARD mj *mcp_handle(const mcp_hub *hub, const char *hub_err, const mj *msg);

/* Une ligne de l'entrée (sans fin de ligne) : la ligne de sortie dans `out` (rien pour une
 * notification ou une ligne vide). */
void mcp_line(const mcp_hub *hub, const char *hub_err, const char *line, size_t n, mh_buf *out);

/* truncate(s, n) du Rust. */
void mcp_truncate(const char *s, size_t len, size_t n, mh_buf *out);

/* --list-tools. */
void mcp_list_tools(mh_buf *out);

#endif
