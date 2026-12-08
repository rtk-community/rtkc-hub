/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Commandes `convert`, `record` et `ppk` de gnss-ppp (voir ppp_outils.c). */
#ifndef MH_PPP_OUTILS_H
#define MH_PPP_OUTILS_H
#include <stddef.h>

#include "compat.h"

/* argv sans le nom de la commande ; 0, ou -1 et le message (sortie « Error: … »). */
NODISCARD int mh_ppp_convert(int argc, char **argv, char *err, size_t el);
NODISCARD int mh_ppp_record(int argc, char **argv, char *err, size_t el);
NODISCARD int mh_ppp_ppk(int argc, char **argv, char *err, size_t el);

#endif
