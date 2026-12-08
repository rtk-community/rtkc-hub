// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Effacement des octets reçus dans un tampon libevent (evbuffer) avant de les rendre : une
// requête porte des secrets (« Authorization: Basic … », « SOURCE motdepasse /M ») que la
// mémoire libérée ne doit pas garder (AGENTS.md § 2).

#ifndef CASTER_NET_TAMPON_H
#define CASTER_NET_TAMPON_H

#include <event2/buffer.h>
#include <stddef.h>

// Met à zéro, sur place, les `n` premiers octets de `e` (moins s'il en a moins).
void tampon_effacer(struct evbuffer *e, size_t n);

// Met à zéro tout le contenu de `e`, puis le vide.
void tampon_vider(struct evbuffer *e);

#endif
