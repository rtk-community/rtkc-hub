/*
 * Étape 2 : temps réel (api/core.rs : ws) : l'extracteur WebSocketUpgrade d'axum 0.8 (mêmes
 * refus, même ordre, mêmes textes), les bases d'un propriétaire lues à l'ouverture, puis la
 * réponse 101. La suite (trames, événements) est dans server.c (fil réseau) et ws.c.
 */
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "comptes.h"
#include "routes.h"
#include "ws.h"

#include "mh_common.h"

/* Première valeur d'un en-tête (HeaderMap::get), ou nullptr. */
static const mh_slice *first(const mh_ctx *c, const char *name)
{
	for (size_t i = 0; i < c->req->nheaders; i++)
		if (mh_slice_ieq(c->req->headers[i].name, name))
			return &c->req->headers[i].value;
	return nullptr;
}

/* header_contains : UTF-8 valide, en minuscules ASCII, contient `v`. */
static bool contains(const mh_ctx *c, const char *name, const char *v)
{
	const mh_slice *h = first(c, name);
	if (!h || !mh_utf8_valid(h->p, h->n))
		return false;
	size_t l = strlen(v);
	for (size_t i = 0; i + l <= h->n; i++) {
		size_t k = 0;
		while (k < l) {
			char ch = h->p[i + k];
			if (ch >= 'A' && ch <= 'Z')
				ch = (char)(ch + 32);
			if (ch != v[k])
				break;
			k++;
		}
		if (k == l)
			return true;
	}
	return false;
}

/* header_eq : égal sans tenir compte de la casse ASCII. */
static bool eq(const mh_ctx *c, const char *name, const char *v)
{
	const mh_slice *h = first(c, name);
	return h && h->n == strlen(v) && !strncasecmp(h->p, v, h->n);
}

static void reject(mh_ctx *c, int status, const char *body)
{
	mh_resp_text(c, status, "text/plain; charset=utf-8", body, strlen(body));
}

/* WebSocketUpgrade::from_request_parts (HTTP/1.x) : clé du client, ou nullptr et le refus
 * d'axum écrit (mêmes refus, même ordre, mêmes textes). */
const mh_slice *mh_ws_upgrade_key(mh_ctx *c)
{
	const mh_slice *key = nullptr;
	if (c->req->method != MH_M_GET)
		reject(c, 405, "Request method must be `GET`");
	else if (!contains(c, "connection", "upgrade"))
		reject(c, 400, "Connection header did not include 'upgrade'");
	else if (!eq(c, "upgrade", "websocket"))
		reject(c, 400, "`Upgrade` header did not include 'websocket'");
	else if (!(key = first(c, "sec-websocket-key")))
		reject(c, 400, "`Sec-WebSocket-Key` header missing");
	else if (!eq(c, "sec-websocket-version", "13"))
		reject(c, 400, "`Sec-WebSocket-Version` header did not include '13'");
	else if (c->req->minor == 0) /* hyper : pas de mise à niveau en HTTP/1.0 */
		reject(c, 426, "WebSocket request couldn't be upgraded since no upgrade state was present");
	else
		return key;
	return nullptr;
}

/* Première valeur de Sec-WebSocket-Protocol, ou nullptr. */
const mh_slice *mh_ws_protocol_header(const mh_ctx *c)
{
	return first(c, "sec-websocket-protocol");
}

/* GET /api/v1/ws */
void mh_h_core_ws(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	const mh_slice *key = mh_ws_upgrade_key(c);
	if (key) {
		if (u.role == MH_ROLE_OWNER) {
			char id[32];
			mh_i64s(u.id, id);
			const char *v[1] = {id};
			PGresult *r = mh_q(db, "SELECT mountpoint FROM bases WHERE owner_id = $1", 1, v, nullptr);
			if (!mh_db_ok(r)) {
				mh_db_error(c, r);
				PQclear(r);
				goto out;
			}
			size_t n = (size_t)PQntuples(r);
			c->ws_owned = n ? calloc(n, sizeof *c->ws_owned) : nullptr;
			for (size_t i = 0; c->ws_owned && i < n; i++)
				if ((c->ws_owned[i] = strdup(PQgetvalue(r, (int)i, 0))))
					c->ws_nowned = i + 1;
			PQclear(r);
			if (n && c->ws_nowned != n) {
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
				goto out;
			}
			c->ws_owner = true;
		}
		char acc[29];
		mh_ws_accept(key->p, key->n, acc);
		c->resp.status = 101;
		mh_resp_header(&c->resp, "connection", "upgrade");
		mh_resp_header(&c->resp, "upgrade", "websocket");
		mh_resp_header(&c->resp, "sec-websocket-accept", acc);
		c->ws_upgrade = true;
	}
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
