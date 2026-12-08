// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Service NTRIP (étape 3) : écoutes IPv4 et IPv6 en clair, une boucle libevent, sources et
// rovers NTRIP 1 et 2, sourcetable ; SIGHUP recharge la configuration et ses fichiers (en gardant
// l'ancienne version de tout fichier invalide) ; SIGTERM et SIGINT arrêtent proprement.

#ifndef CASTER_NTRIP_SERVICE_H
#define CASTER_NTRIP_SERVICE_H

#include "config/config.h"
#include "config/fichiers.h"

// Sert jusqu'à SIGTERM ou SIGINT. Prend possession de `cfg` et `fichiers` (libérés au retour).
// Rend le code de sortie du programme (0 arrêt normal, 1 démarrage impossible).
[[nodiscard]] int service_executer(const char *chemin_config, struct caster_config *cfg,
				   struct caster_fichiers *fichiers);

#endif
