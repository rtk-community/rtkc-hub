/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Adresses à la manière de la bibliothèque standard de Rust (lot D) : lecture de `IpAddr` et de
 * `SocketAddr` (core::net::parser : pas de zéro initial en IPv4, au plus quatre chiffres
 * hexadécimaux par groupe IPv6, `::`, IPv4 final, portée `%n`), affichage (RFC 5952 comme
 * `Display`), égalité, `is_loopback`. */
#ifndef RV_NET_H
#define RV_NET_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "../../engine/src/ge_text.h"

typedef struct {
    bool v6;
    uint8_t a[16]; /* v4 : a[0..4] */
    uint32_t scope_id, flowinfo;
    uint16_t port;
} rv_sockaddr;

/* `s.parse::<IpAddr>()` (port nul). */
[[nodiscard]] bool rv_ip_parse(const char *s, size_t n, rv_sockaddr *out);
/* `s.parse::<SocketAddr>()`. */
[[nodiscard]] bool rv_sockaddr_parse(const char *s, size_t n, rv_sockaddr *out);
bool rv_sockaddr_eq(const rv_sockaddr *a, const rv_sockaddr *b);
bool rv_ip_is_loopback(const rv_sockaddr *a);
/* `Display` de l'adresse IP seule, puis de l'adresse et du port. */
void rv_ip_display(ge_ds *d, const rv_sockaddr *a);
void rv_sockaddr_display(ge_ds *d, const rv_sockaddr *a);

#endif
