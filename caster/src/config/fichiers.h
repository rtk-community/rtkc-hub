// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Fichiers nommés par caster.yaml : sourcetable_file, source_auth_file, host_auth_file,
// blocklist_file, le filter_file de chaque proxy et rover_auth_file (extension). Un chemin relatif l'est au dossier du
// fichier de configuration (comportement observé de l'actuel).

#ifndef CASTER_CONFIG_FICHIERS_H
#define CASTER_CONFIG_FICHIERS_H

#include <stdio.h>

#include "acces/auth.h"
#include "acces/blocklist.h"
#include "acces/comptes.h"
#include "config/config.h"
#include "net/tls.h"
#include "table/filtre.h"
#include "table/sourcetable.h"

struct caster_fichiers {
	struct sourcetable sourcetable;
	struct table_auth source_auth;
	struct table_auth host_auth;
	struct blocklist blocklist;
	struct table_comptes rover_auth; // extension (docs/extensions/acces.md)
	struct filtre *filtres; // un par élément de cfg->proxy (vide sans filter_file)
	size_t nb_filtres;
	// Chemins résolus (nullptr pour un fichier non nommé), pour les messages.
	char *chemin_sourcetable;
	char *chemin_source_auth;
	char *chemin_host_auth;
	char *chemin_blocklist;
	char *chemin_rover_auth;
	char **chemin_filtres;
	// Clés privées TLS lisibles par le groupe ou les autres (avertissement), et leurs droits.
	char **cles_ouvertes;
	unsigned int *droits_cles_ouvertes;
	size_t nb_cles_ouvertes;
};

// Charge tous les fichiers de `cfg`. Échec : `f` est vide, `err` dit pourquoi et `*en_cause`
// reçoit le chemin du fichier fautif (à libérer par free(), nullptr si la mémoire a manqué).
[[nodiscard]] bool fichiers_charger(const char *chemin_config, const struct caster_config *cfg,
				    struct caster_fichiers *f, char **en_cause, struct erreur *err);

void fichiers_liberer(struct caster_fichiers *f);

// Contexte TLS de l'écoute `l` (`tls: true`) : chaîne et clé lues (chemins relatifs au dossier de
// `chemin_config`), version minimale de `tls_min_version`. nullptr si refusé : `err` dit pourquoi
// et `*en_cause` reçoit le chemin du fichier fautif (à libérer par free(), nullptr si la mémoire
// a manqué). `*droits_cle` (facultatif) : droits de la clé (0777) si elle est lisible par le
// groupe ou les autres, 0 sinon. Appelé par fichiers_charger (vérification, --check) puis par le
// service à l'ouverture de l'écoute et à chaque rechargement (étape 9).
[[nodiscard]] SSL_CTX *fichiers_tls(const char *chemin_config, const struct cfg_listen *l, char **en_cause,
				    struct erreur *err, unsigned int *droits_cle);

// Écrit les avertissements de chaque fichier (« CHEMIN: avertissement : … ») ; rend leur nombre.
[[nodiscard]] size_t fichiers_avertissements(const struct caster_fichiers *f, FILE *sortie);

// Résumé (nombres d'entrées), sans aucun secret.
void fichiers_resumer(const struct caster_fichiers *f, FILE *sortie);

#endif
