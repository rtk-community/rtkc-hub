// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Schéma des réglages de `caster.yaml`, lisible par une machine (JSON Schema annoté), pour le
// back-office du hub : docs/contrats/caster-yaml.md § Schéma des réglages. Genre, bornes,
// obligation et défaut viennent des tables de lecture (config_decrire_cle) ; ce module n'ajoute
// que ce que la lecture ne sait pas : groupe d'affichage, unité, aide, secret, et moment où la
// clé prend effet. Copie versionnée : docs/contrats/caster-yaml.schema.json (`make schema`).

#ifndef CASTER_CONFIG_SCHEMA_H
#define CASTER_CONFIG_SCHEMA_H

#include <stdio.h>

#include "commun/erreur.h"

// Version du format du schéma (champ « x-version-format ») : changée seulement si un champ
// change de sens ou disparaît ; une clé ou une annotation ajoutée ne la change pas.
enum { SCHEMA_VERSION_FORMAT = 1 };

// Écrit le schéma en JSON (indenté, ordre fixe, fin de ligne finale). Faux, avec `err`, si une
// clé lue par config.c n'a pas sa description ici, si une description ne correspond à aucune
// clé, ou si l'écriture échoue : c'est ce qui fait échouer `make test` quand les deux divergent.
[[nodiscard]] bool schema_ecrire(FILE *f, struct erreur *err);

#endif
