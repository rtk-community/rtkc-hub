/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Commandes ssr_* de mh-service-cli (tools/mh_ssr_cli.c). */
#ifndef MH_SSR_CLI_H
#define MH_SSR_CLI_H

#include <stddef.h>

/* Commande `cmd` (longueur `len`) traitée, réponse écrite sur la sortie standard (sans fin de
 * ligne) ; faux si la commande n'est pas une commande ssr_*. */
bool mh_ssr_cli(const char *cmd, size_t len, const char *arg);
/* Fin du programme : scénario en cours arrêté. */
void mh_ssr_cli_end(void);

#endif
