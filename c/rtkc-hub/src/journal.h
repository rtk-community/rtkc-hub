/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Journal des erreurs et avertissements du hub en base (crates/hub/src/reports.rs : ReportLayer et
 * spawn_writer) : chaque mh_error / mh_warn d'un module du hub devient un rapport d'origine « hub »
 * (reports::record : regroupé par empreinte et par heure), écrit par un fil à part depuis une file
 * de 1 000 messages (abandonnés si elle est pleine, comme try_send). Connexion perdue (redémarrage de
 * PostgreSQL) : elle est rouverte (après 1 s, puis le double, jusqu'à 30 s) et le message en cours
 * est réécrit ; les suivants attendent dans la file. Ils portent alors l'heure de leur écriture. Une
 * adresse qui accepte la connexion sans répondre est abandonnée après 5 s (sauf autre
 * connect_timeout dans l'adresse de la base).
 *
 * Champs : émetteur « backoffice » (le Rust fait tourner ses tâches de fond dans le même
 * programme : mh-poller écrit sous le même nom), logiciel « rtkc-hub », version du hub,
 * plateforme « linux-<arch> », niveau « error » ou « warning », code : module du hub, tiré du nom
 * du fichier C (« src/vbs.c » → « rtkc_hub::vbs », « src/routes_<m>.c » →
 * « rtkc_hub::api::<m> », « src/main.c » → « backoffice »), message expurgé (2 000
 * caractères au plus), contexte {"module": code}. Exclus comme le Rust : modules alerts et watch
 * (alertes d'exploitation, suivies à part), messages « [alerte… ».
 *
 * Les textes des messages sont ceux du hub C : ils ne reprennent pas tous ceux du Rust (erreurs de
 * reqwest, sqlx…), d'où la table error_reports hors comparaison au banc (banc/regles.json).
 */
#ifndef MH_JOURNAL_H
#define MH_JOURNAL_H

#include "compat.h"
#include <stdint.h>
uint64_t mh_journal_perdus(void);

/* Lance le fil d'écriture (connexion propre à `database_url`) ; 0, ou -1. */
NODISCARD int mh_journal_start(const char *database_url);
/* Émetteur écrit dans chaque rapport (« backoffice », « gnss-transform ») ; avant mh_journal_start. */
void mh_journal_set_reporter(const char *name);
/* Arrête le fil (les messages en attente sont abandonnés, comme à l'arrêt du Rust). Une
 * connexion en cours d'ouverture le retient 5 s au plus par adresse de la base. */
void mh_journal_stop(void);

/* Code d'un fichier source C (module du hub), écrit dans out ; faux si le module est exclu. */
NODISCARD bool mh_journal_code(const char *file, char *out, size_t n);

#endif
