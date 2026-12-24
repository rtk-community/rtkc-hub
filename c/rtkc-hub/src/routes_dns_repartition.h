/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* DNS dynamique : veille des alertes (voir routes_dns_repartition.c). Ne contacte jamais le fournisseur DNS et ne lance
 * jamais de cycle : elle signale qu'un serveur en panne est encore dans le DNS. */
#ifndef MH_ROUTES_DNS_REPARTITION_H
#define MH_ROUTES_DNS_REPARTITION_H

#include "compat.h"
#include "db.h"

NODISCARD int mh_dnsr_veille_demarrer(const char *database_url);
void mh_dnsr_veille_arreter(void);

#endif
