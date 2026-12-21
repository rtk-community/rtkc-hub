/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Passerelle WebSocket des rovers (api/rover_ws.rs, contrat R5) : routes.
 *
 *   POST /api/v1/rover/ws-ticket                → { ticket, expires_in_s, subprotocol }
 *   GET  /api/v1/rover/ntrip/{mount}?ticket=…   → WebSocket, sous-protocole ntrip.v2.rtkc
 *
 * La session elle-même tourne dans le fil réseau (rover_ws.c) ; l'état partagé (tickets, places,
 * noms des sessions d'appareil) est dans rover_gw.c.
 */
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "rover_devices.h"
#include "rover_gw.h"
#include "rover_ws.h"
#include "station.h"
#include "vbs.h"
#include "ws.h"

#include "mh_common.h"

/* POST /api/v1/rover/ws-ticket : ticket public, ou d'appareil si un jeton rv1 est fourni. */
void mh_h_rover_ws_ws_ticket(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_device d;
	int dr = mh_device_auth(c, db, &d); /* MaybeDevice */
	mh_db_release(c->app->db, db);
	if (dr < 0)
		return;
	char t[33];
	if (!mh_gw_issue_ticket(dr == 1 ? d.id : nullptr, t)) {
		mh_station_error(c, 429, "quota_exceeded", "trop de tickets en attente", 10);
		return;
	}
	/* body.to_string() du Rust : clés triées (serde_json sans preserve_order). */
	mh_station_reply(c, 200, json_pack("{s:s, s:i, s:s}", "ticket", t, "expires_in_s", MH_GW_TICKET_TTL_S,
					   "subprotocol", MH_RWS_SUBPROTOCOL));
}

/* valid_mount */
static bool valid_mount(const char *m, size_t n)
{
	if (n == 0 || n > 64)
		return false;
	for (size_t i = 0; i < n; i++) {
		char ch = m[i];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' ||
		      ch == '-' || ch == '.'))
			return false;
	}
	return true;
}

/* WebSocketUpgrade::protocols([SUBPROTOCOL]) : retenu si le client le propose (liste séparée
 * par des virgules, éléments sans blancs autour, valeur lisible en texte). */
static bool offers_protocol(const mh_ctx *c)
{
	const mh_slice *h = mh_ws_protocol_header(c);
	if (!h)
		return false;
	/* HeaderValue::to_str : ASCII visible ou tabulation seulement. */
	for (size_t i = 0; i < h->n; i++) {
		unsigned char ch = (unsigned char)h->p[i];
		if (ch != '\t' && (ch < 32 || ch > 126))
			return false;
	}
	size_t i = 0;
	static const char P[] = MH_RWS_SUBPROTOCOL;
	for (;;) {
		size_t j = i;
		while (j < h->n && h->p[j] != ',')
			j++;
		/* str::trim : blancs Unicode, ici ASCII (valeur déjà ASCII). */
		size_t a = i, b = j;
		while (a < b && (h->p[a] == ' ' || h->p[a] == '\t'))
			a++;
		while (b > a && (h->p[b - 1] == ' ' || h->p[b - 1] == '\t'))
			b--;
		if (b - a == sizeof P - 1 && !memcmp(h->p + a, P, sizeof P - 1))
			return true;
		if (j >= h->n)
			return false;
		i = j + 1;
	}
}

/* GET /api/v1/rover/ntrip/{mount} */
void mh_h_rover_ws_ws_ntrip(mh_ctx *c)
{
	if (!mh_rover_rate_limit(c))
		return;
	/* Extracteurs dans l'ordre du Rust : Path, Query, WebSocketUpgrade. */
	size_t ml;
	const char *mount = mh_bases_path(c, "mount", &ml);
	if (!mount)
		return;
	mh_qfield q[1] = {{.name = "ticket", .type = MH_Q_STR}};
	if (mh_query(c, q, 1) != 0)
		goto out;
	const mh_slice *key = mh_ws_upgrade_key(c);
	if (!key)
		goto out;
	/* Contrôles sans effet d'abord : un point de montage invalide ou une passerelle saturée ne
	 * coûtent pas son ticket au rover. */
	if (!valid_mount(mount, ml)) {
		mh_station_error(c, 404, "mountpoint_unknown", "point de montage invalide", -1);
		goto out;
	}
	if (!mh_gw_reserve_session()) {
		mh_station_error(c, 503, "quota_exceeded", "passerelle WebSocket saturée", 30);
		goto out;
	}
	char dev[13] = "";
	if (!q[0].present || !mh_gw_consume_ticket(q[0].s, q[0].len, dev)) {
		mh_gw_release_session();
		mh_station_error(c, 401, "ticket_invalid", "ticket absent, consommé ou expiré : POST /api/v1/rover/ws-ticket",
				 -1);
		goto out;
	}
	mh_rws_params *p = calloc(1, sizeof *p);
	if (!p) {
		mh_gw_release_session();
		mh_station_error(c, 500, "internal", "mémoire", -1);
		goto out;
	}
	memcpy(p->mount, mount, ml);
	p->mount[ml] = '\0';
	const mh_config *cfg = &c->app->cfg;
	p->needs_gga = !strcmp(p->mount, "NEAR") ||
		       (cfg->vbs_mountpoint && mh_vbs_actif_pool(c->app->db, cfg) && !strcmp(p->mount, cfg->vbs_mountpoint));
	memcpy(p->device, dev, sizeof p->device);
	char acc[29];
	mh_ws_accept(key->p, key->n, acc);
	c->resp.status = 101;
	mh_resp_header(&c->resp, "connection", "upgrade");
	mh_resp_header(&c->resp, "upgrade", "websocket");
	mh_resp_header(&c->resp, "sec-websocket-accept", acc);
	if (offers_protocol(c))
		mh_resp_header(&c->resp, "sec-websocket-protocol", MH_RWS_SUBPROTOCOL);
	c->ws_upgrade = true;
	c->rws = p;
out:
	mh_qfields_free(q, 1);
}
