/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Client HTTP du serveur MCP : ce que fait reqwest 0.12 (client bloquant, rustls, sans
 * compression ni HTTP/2, réglage du hub) pour une requête du serveur MCP :
 *   - en-têtes dans l'ordre de reqwest et hyper (identifiants de l'adresse en Basic, puis
 *     content-type, authorization, content-length, accept, user-agent, referer, host) ;
 *   - délai total de 30 s (connexion, envoi, réponse et corps) ;
 *   - redirections comme tower-http FollowRedirect et la politique par défaut de reqwest
 *     (10 au plus, POST changé en GET sur 301, 302 et 303, Authorization retiré si l'hôte ou
 *     le port change, Referer), au retrait d'Authorization et au refus de http:// près (écarts) ;
 *   - TLS : TLS 1.2 ou 1.3, autorités du système et du fichier HUB_CA_FILE, nom ou adresse
 *     vérifiés ; SNI pour un nom seulement ;
 *   - réponse : statut, en-têtes, corps (Content-Length, chunked, ou jusqu'à la fermeture),
 *     réponses 1xx sautées ; le corps est rendu en UTF-8 « lossy » comme Response::text.
 * Messages d'erreur : ceux de reqwest::Error (Display) : « error sending request for url (…) »,
 * « builder error for url (…) », « error following redirect for url (…) », « builder error ».
 * Écarts : pas de mandataire (HTTP_PROXY et autres sont ignorés), une connexion par requête.
 * Écarts voulus (27/12/2026, le jeton ne part ni en clair ni ailleurs) :
 *   - http:// n'est admis que vers ce poste (mcp_http_clair_refuse), pour la première adresse
 *     comme pour chaque redirection, et la connexion n'est ouverte que vers la boucle locale ;
 *   - Authorization, retiré quand une redirection change d'hôte, de port ou de protocole, ne
 *     revient plus : le Rust compare à l'étape précédente et rend le jeton à l'étape suivante
 *     (hub vers B/1, puis B/1 vers B/2 : B reçoit le jeton).
 */
#ifndef MH_MCP_HTTP_H
#define MH_MCP_HTTP_H

#include <stddef.h>
#include <stdint.h>

#include <sys/socket.h>

#include <openssl/ssl.h>

#include "buf.h"
#include "compat.h"
#include "mcp_url.h"

typedef struct {
	int status;
	bool body_ok; /* corps lu en entier ; sinon Response::text rend une erreur (texte vide) */
	mh_buf body;
	char *loc; /* premier en-tête Location (UTF-8 valide), ou nullptr */
} mcp_resp;

/* Une requête et ses redirections. `url` : adresse de la requête (après RequestBuilder::query) ;
 * `url_ok` faux : l'adresse n'a pas été lue (builder error sans adresse). `body` nul pour un GET.
 * `ctx` : contexte TLS client prêt (autorités chargées). 0 et la réponse, ou -1 et le message de
 * reqwest::Error dans `err`. */
NODISCARD int mcp_http_send(SSL_CTX *ctx, const char *method, const mu_url *url, const char *token, const char *body,
			    size_t bl, const char *user_agent, int64_t timeout_ms, mcp_resp *out, mh_buf *err);
void mcp_resp_free(mcp_resp *r);

/* Adresse à refuser : en http://, vers un autre hôte que ce poste. Liste fermée, comparée à l'hôte
 * tel que mu_parse le rend (minuscules, IPv4 et IPv6 réécrites, identifiants à part) : 127.0.0.1,
 * [::1] et localhost. Ni les autres adresses 127.x, ni « localhost. », ni une IPv4 dans une IPv6. */
NODISCARD bool mcp_http_clair_refuse(const mu_url *u);
/* Adresse de la boucle locale (127.0.0.0/8 ou ::1) : seule jointe en http://, quoi que rende la
 * résolution de « localhost ». */
NODISCARD bool mcp_http_boucle_locale(const struct sockaddr *a);

/* Raison canonique d'un statut (crate http), ou nullptr. */
const char *mcp_status_reason(int code);

/* Lecture d'une réponse HTTP/1.x déjà reçue (pour les essais et le fuzzing) : 1 complète, 0 il
 * manque des octets, -1 refusée. `done_on_eof` : la fin du flux est atteinte. */
NODISCARD int mcp_http_parse(const unsigned char *p, size_t n, bool eof, mcp_resp *out, size_t *head_len);

#endif
