/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Inspection d'un flux RTCM (crates/hub/src/api/ops.rs : inspect) : GET /api/v1/rtcm/inspect/{mp}
 * (opérateur) ; abonnement NTRIP v2 au mountpoint (caster du hub, ou caster externe d'une base
 * « remote » : streams::endpoint_for), lecture pendant `seconds` (1 à 15, 5 par défaut) ou
 * jusqu'à 300 trames, puis la liste des trames : type, famille, longueur, en-tête MSM, et le
 * décodage complet (classify::decode_full_json, c_port/gc_rtcm_full.c) pour 1005, 1006, 1033,
 * 1230 et 4076, ou pour toutes avec `full=true`.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "castercfg.h"
#include "engine.h"
#include "gnss_codec/gc_rtcm_full.h"
#include "ntrip.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "rovers_comptes.h"
#include "rtcm_inspect.h"
#include "sql_rust.h"

#include "mh_common.h"

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Trames disponibles ajoutées à `frames` (frame::drain_frames, puis l'objet de chaque trame). */
static int drain(mh_framer *fr, json_t *frames, bool full, int64_t received_ms)
{
	const uint8_t *f;
	size_t n;
	while ((received_ms < 0 || json_array_size(frames) < 300) && mh_framer_next(fr, &f, &n)) {
		const uint8_t *pl = f + 3;
		size_t pn = n - 6;
		uint16_t t = mh_rtcm_msg_type(pl, pn);
		json_t *item = json_pack("{s:i, s:s, s:I}", "type", (int)t, "family", mh_rtcm_family(t), "len", (json_int_t)n);
		if (!item || json_array_append_new(frames, item) != 0)
			return -1;
		if (received_ms >= 0 && json_object_set_new(item, "received_ms", json_integer(received_ms)) != 0)
			return -1;
		bool nomem;
		json_t *m = mh_rtcm_msm_json(pl, pn, &nomem);
		if (nomem || (m && json_object_set_new(item, "msm", m) != 0))
			return -1;
		if (full || t == 1005 || t == 1006 || t == 1033 || t == 1230 || t == 4076) {
			json_t *d = gc_decode_full_json(f, n, nullptr);
			if (!d || json_object_set_new(item, "decoded", d) != 0)
				return -1;
		}
	}
	return 0;
}

/* Lecture de la table au même point d'accès que la sonde, avec son agent.
 * Le fichier généré sur le Hub peut différer de la table actuellement servie.
 * La table publique est lue sans identifiants, avec le plafond du lecteur NTRIP. */
static json_t *public_announcements(const mh_ntrip_ep *ep, const char *mp, size_t mpl)
{
	mh_buf body, err;
	mh_buf_init(&body, 0);
	mh_buf_init(&err, 0);
	int rc = mh_srctab_fetch_sourcetable_agent(ep->host, strlen(ep->host), ep->port, ep->tls, 2.0, ep->agent,
						  &body, &err);
	json_t *annonce = rc == 0 ? mh_srctab_announcements(body.data, body.len, mp, mpl) : json_null();
	mh_buf_free(&body);
	mh_buf_free(&err);
	return annonce;
}

/* GET /api/v1/rtcm/inspect/{mp}?seconds=&full=&timing=&compare= */
void mh_h_ops_inspect(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[4] = {{.name = "seconds", .type = MH_Q_U64}, {.name = "full", .type = MH_Q_BOOL},
			   {.name = "timing", .type = MH_Q_BOOL}, {.name = "compare", .type = MH_Q_BOOL}};
	mh_ntrip *cl = nullptr;
	mh_framer fr;
	mh_framer_init(&fr);
	json_t *frames = nullptr;
	PGresult *r = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 4) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	if (!mh_valid_mountpoint(mp, mpl)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint invalide", 0);
		goto done;
	}
	uint64_t seconds = q[0].present ? q[0].u : 5;
	seconds = seconds < 1 ? 1 : seconds > 15 ? 15 : seconds;
	bool full = q[1].present && q[1].b;
	bool timing = q[2].present && q[2].b;
	/* streams::endpoint_for */
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	r = mh_qt(db, SQL_STREAM_ENDPOINT, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto done;
	}
	const mh_config *cfg = &c->app->cfg;
	char agent[64];
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	mh_ntrip_ep ep = {.host = cfg->caster_host ? cfg->caster_host : "127.0.0.1",
			  .port = (uint16_t)cfg->caster_port,
			  .agent = agent};
	if (PQntuples(r) == 1 && !strcmp(PQgetvalue(r, 0, 0), "remote") && !PQgetisnull(r, 0, 1)) {
		ep.host = PQgetvalue(r, 0, 1);
		/* remote_port.unwrap_or(2101) as u16 */
		ep.port = PQgetisnull(r, 0, 2) ? 2101 : (uint16_t)(uint32_t)mh_db_i64(r, 0, 2);
		if (!PQgetisnull(r, 0, 4)) {
			ep.password = PQgetvalue(r, 0, 4);
			ep.user = PQgetisnull(r, 0, 3) ? "" : PQgetvalue(r, 0, 3);
		}
	} else if (cfg->ntrip_service_password) {
		/* Caster local : compte de service (rover.auth), qui ouvre aussi les bases réservées. */
		ep.user = MH_RC_SERVICE;
		ep.password = cfg->ntrip_service_password;
	}
	char err[9216]; /* BadResponse : ligne d'état entière (8 Kio au plus) */
	cl = mh_ntrip_connect(&ep, mp, err, sizeof err);
	if (!cl) {
		mh_api_error(c, MH_E_CASTER, nullptr, err, 0);
		goto done;
	}
	frames = json_array();
	if (!frames)
		goto mem;
	uint8_t *buf = malloc(8192);
	if (!buf)
		goto mem;
	int64_t start = mono_ms(), end = start + (int64_t)seconds * 1000;
	uint64_t bytes = 0;
	int rc = 0;
	while (mono_ms() < end && json_array_size(frames) < 300) {
		size_t n = 0;
		rc = mh_ntrip_read(cl, buf, 8192, end, &n, err, sizeof err);
		if (rc != 1)
			break;
		bytes += n;
		/* Instant du dernier bloc lu par la sonde, distinct de l'époque GNSS. */
		int64_t received_ms = timing ? mono_ms() - start : -1;
		if (mh_framer_push(&fr, buf, n) != 0 || drain(&fr, frames, full, received_ms) != 0) {
			rc = -2;
			break;
		}
	}
	free(buf);
	if (rc == -2)
		goto mem;
	if (rc == -1) {
		mh_api_error(c, MH_E_CASTER, nullptr, err, 0);
		goto done;
	}
	json_t *o = json_pack("{s:s%, s:I, s:I, s:I, s:O}", "mountpoint", mp, mpl, "seconds", (json_int_t)seconds,
			      "bytes", (json_int_t)bytes, "crc_errors", (json_int_t)fr.crc_errors, "frames", frames);
	if (!o)
		goto mem;
	if (timing) {
		const char *stop = json_array_size(frames) == 300 ? "limit" : rc == 0 ? "eof" : "timeout";
		if (json_object_set_new(o, "elapsed_ms", json_integer(mono_ms() - start)) != 0 ||
		    json_object_set_new(o, "stop", json_string(stop)) != 0) {
			json_decref(o);
			goto mem;
		}
	}
	if (q[3].present && q[3].b) {
		mh_ntrip_close(cl);
		cl = nullptr;
		json_t *annonce = public_announcements(&ep, mp, mpl);
		if (json_is_null(annonce))
			annonce = json_pack("{s:n,s:n}", "announced_types", "announced_period_ms");
		bool ok = annonce && json_object_update(o, annonce) == 0 &&
			  json_object_set_new(o, "base_registered", json_boolean(PQntuples(r) == 1)) == 0;
		json_decref(annonce);
		if (!ok) {
			json_decref(o);
			goto mem;
		}
	}
	mh_resp_json(c, 200, o);
	goto done;
mem:
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	PQclear(r);
	json_decref(frames);
	mh_ntrip_close(cl);
	mh_framer_free(&fr);
	mh_qfields_free(q, 4);
	mh_db_release(c->app->db, db);
}
