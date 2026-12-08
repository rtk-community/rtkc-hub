/*
 * Premier démarrage (crates/hub/src/db.rs : bootstrap) : compte « admin » (ADMIN_PASSWORD, ou
 * mot de passe généré écrit dans le fichier privé cfg->admin_password_file, jamais affiché ni
 * journalisé : premier_mdp.h), banc par défaut (BENCH_NAME), configuration SSR. Idempotent.
 */
#ifndef MH_BOOTSTRAP_H
#define MH_BOOTSTRAP_H

#include "compat.h"
#include "config.h"
#include "db.h"

/* 0 si tout est fait ; sinon -1 et un message (sans secret) dans err. */
NODISCARD int mh_bootstrap(mh_db *db, const mh_config *cfg, char *err, size_t errlen);

#endif
