/* Migrations compatibles sqlx (migrate.c). */
#ifndef MH_MIGRATE_H
#define MH_MIGRATE_H

#include "compat.h"
#include <stddef.h>

#include "db.h"

/* Vérifie la table _sqlx_migrations contre les fichiers de `dir` et, si `apply`, applique les
 * migrations manquantes comme sqlx. 0 si la base est à jour ; sinon -1 et un message. */
NODISCARD int mh_migrate(const char *url, const char *dir, bool apply, char *err, size_t errlen);

/* Sur hub_restauration seulement. Préparer le schéma local à la version indiquée,
 * ou vérifier son historique complet après import et appliquer les versions suivantes. */
NODISCARD int mh_migrate_restore(const char *url, const char *dir, int64_t version, bool prepare,
				 char *err, size_t errlen);

#endif
