/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Escalade des alertes en base et envoi au deuxième destinataire (voir alertes_escalade.h). Propre
 * au hub C, éteinte d'origine.
 */
#ifndef MH_ALERTES_ESCALADE_DB_H
#define MH_ALERTES_ESCALADE_DB_H

#include <stddef.h>

#include "alertes_escalade.h"
#include "config.h"
#include "db.h"

/* L'exploitant a permis les webhooks de son réseau (ALERT_WEBHOOK_PRIVE=1) : http:// est alors accepté. */
NODISCARD bool mh_escalade_http_permis(void);

/* Réglage lu en base : absent → défaut (éteint) ; illisible → défaut et *illisible vrai. 0, ou -1 si
 * la base refuse (err). */
NODISCARD int mh_db_escalade_reglage(mh_db *db, mh_escalade *e, bool *illisible, char *err, size_t el);

/* Un passage (mh-poller, toutes les 10 s, après les envois ordinaires). Réglage éteint : une lecture
 * du réglage, rien d'autre. Allumé : les alertes dues sont réunies dans un message, envoyé par
 * courriel (si le serveur d'envoi est réglé) et au webhook ; dès qu'un canal a réussi, elles sont
 * notées escaladées. Au plus un message toutes les 5 minutes (MH_ESC_PAUSE_MS), même après un redémarrage : c'est aussi le délai
 * du nouvel essai si aucun canal ne réussit. 0, ou -1 (err). */
NODISCARD int mh_alerts_escalader(mh_db *db, const mh_config *cfg, char *err, size_t el);

#endif
