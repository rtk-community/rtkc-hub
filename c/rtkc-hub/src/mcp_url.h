/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Adresses du serveur MCP (mcp.c) comme les lit le crate url 2.x (WHATWG) dont se sert reqwest :
 * schéma, identifiants, hôte (nom en minuscules, IPv4 sous toutes ses formes, IPv6 réécrite),
 * port (le port par défaut disparaît), chemin (segments « . » et « .. » résolus, caractères
 * codés), requête, fragment, chemin opaque des schémas non spéciaux ; résolution d'une adresse
 * relative (Location d'une redirection) ; écriture (Url::as_str). Écart : les noms d'hôte non
 * ASCII (IDNA) sont refusés.
 */
#ifndef MH_MCP_URL_H
#define MH_MCP_URL_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

typedef struct {
	char *scheme;	   /* minuscules */
	bool special;	   /* http, https, ws, wss, ftp, file */
	char *user, *pass; /* codés comme dans l'écriture ; "" si absents */
	bool has_host;
	char *host; /* écrit (IPv6 entre crochets) */
	int port;   /* -1 : absent ou par défaut */
	bool opaque;
	char *path; /* écrit */
	bool has_query;
	char *query;
	bool has_frag;
	char *frag;
} mu_url;

/* Url::parse (base nul) ou base.join(input) : 0, ou -1 (adresse refusée, ou mémoire). */
NODISCARD int mu_parse(const char *input, const mu_url *base, mu_url *out);
void mu_free(mu_url *u);
NODISCARD int mu_copy(const mu_url *src, mu_url *dst);
/* Url::as_str. */
void mu_write(const mu_url *u, mh_buf *out);
/* Port effectif (port_or_known_default) : -1 si inconnu. */
int mu_port_or_default(const mu_url *u);
/* url.query_pairs_mut().extend_pairs(pairs), puis « ? » vide retiré (RequestBuilder::query) :
 * paires codées comme application/x-www-form-urlencoded. */
NODISCARD int mu_append_query(mu_url *u, const char *const *keys, const char *const *vals, const size_t *vlen,
			      size_t n);
/* Octets codés comme form_urlencoded::byte_serialize (espace → « + »). */
void mu_form_encode(const char *s, size_t n, mh_buf *out);

#endif
