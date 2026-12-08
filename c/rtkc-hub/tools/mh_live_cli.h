/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Commandes live_* de mh-service-cli (tools/mh_live_cli.c). */
#ifndef MH_LIVE_CLI_H
#define MH_LIVE_CLI_H

#include <stddef.h>

/* Commande `cmd` (longueur `len`) traitée, réponse écrite sur la sortie standard (sans fin de
 * ligne) ; faux si la commande n'est pas une commande live_*. */
bool mh_live_cli(const char *cmd, size_t len, const char *arg);
/* Fin du programme : service en cours arrêté. */
void mh_live_cli_end(void);

#endif
