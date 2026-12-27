/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Étiquette d'une version publiée du hub (« v1.2.3 », « v1.2.3-rc.4 ») et demande qui la porte
 * (« hub-update@v1.2.3 »), PROPRE AU HUB C. Partagé par le hub et par l'agent de la machine : la
 * même forme stricte partout où une étiquette passe vers l'hôte (qui la contrôle aussi).
 */
#ifndef MH_VERSIONS_ETIQUETTE_H
#define MH_VERSIONS_ETIQUETTE_H

#include <stddef.h>

#include "compat.h"

#define MH_VH_ETIQUETTE_MAX 40
#define MH_VH_RECHERCHE "hub-check"
#define MH_VH_INSTALLER "hub-update@"

/* Majeur, mineur, correctif, 0 pour une candidate et 1 pour une version définitive, numéro rc. */
typedef struct {
	unsigned n[5];
} mh_vh_rang;

/* Lit une étiquette (n octets) ; faux si la forme n'est pas exactement vX.Y.Z ou vX.Y.Z-rc.N. */
NODISCARD bool mh_vh_etiquette(const char *s, size_t n, mh_vh_rang *r);
/* Ordre des versions : < 0, 0, > 0 (rc.2 < rc.10 < version définitive). */
NODISCARD int mh_vh_comparer(const mh_vh_rang *a, const mh_vh_rang *b);
/* Étiquette portée par une demande « hub-update@v… » bien formée, sinon nullptr. */
NODISCARD const char *mh_vh_demandee(const char *action);
/* Version à dire à l'exploitant : « X.Y.Z-rc.N » quand l'étiquette installée est une candidate de la
 * version du programme (« X.Y.Z »), sinon `programme`. Rend un des deux textes reçus. */
NODISCARD const char *mh_vh_installee(const char *etiquette, const char *programme);

#endif
