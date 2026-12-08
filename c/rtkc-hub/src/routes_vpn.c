/*
 * Étape 2 (suite) : tunnel WireGuard des bases (api/bases.rs : vpn_create, vpn_delete,
 * vpn_list ; vpn.rs). La clé privée de la base est rendue une seule fois, jamais gardée.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "vpn.h"

#include "mh_common.h"

/* POST /api/v1/bases/{mp}/vpn */
void mh_h_bases_vpn_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	char priv[45] = "", pub[45], skey[45];
	mh_buf cfg, m;
	mh_buf_init(&cfg, 0);
	mh_buf_init(&m, 0);
	char *prev = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto done;
	mh_vpn vpn;
	mh_vpn_from_env(&vpn);
	if (!vpn.enabled) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "VPN désactivé (WG_ENABLE=1 dans .env, puis ./deploy/install.sh)", 0);
		goto done;
	}
	if (!mh_vpn_server_key(&vpn, skey)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "clé publique du serveur WireGuard absente (WG_DIR/server.pub)", 0);
		goto done;
	}
	if (!vpn.has_endpoint) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "WG_ENDPOINT non défini", 0);
		goto done;
	}
	if (mh_nul_500(c, mp, mpl))
		goto done;
	const char *v1[1] = {mp};
	static const unsigned t1[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_VPN_BASE_EXISTS, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool exists = PQntuples(r) > 0;
	PQclear(r);
	if (!exists) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_vpn_keypair(priv, pub) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "clés WireGuard", 0);
		goto done;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "transaction", 0);
		goto done;
	}
	r = mh_qt(db, SQL_VPN_CURRENT, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		mh_db_rollback(db);
		goto done;
	}
	char address[160];
	if (PQntuples(r) > 0) {
		snprintf(address, sizeof address, "%s", PQgetvalue(r, 0, 0));
		prev = strdup(PQgetvalue(r, 0, 1));
		PQclear(r);
		if (!prev) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
	} else {
		PQclear(r);
		/* vpn::allocate lit hors de la transaction (groupe), comme le Rust. */
		mh_db *d2 = mh_db_acquire(c->app->db, 10000);
		int a = d2 ? mh_vpn_allocate(d2, &vpn, address) : -1;
		if (d2)
			mh_db_release(c->app->db, d2);
		if (a != 0) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, a > 0 ? "sous-réseau VPN plein (253 bases)" : "base", 0);
			goto done;
		}
	}
	const char *v3[3] = {mp, address, pub};
	static const unsigned t3[3] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	if (mh_tx_step(c, db, mh_qt(db, SQL_VPN_UPSERT, 3, v3, nullptr, t3)) != 0)
		goto done;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "transaction", 0);
		goto done;
	}
	mh_buf_putf(&m, "Pair WireGuard %s pour la base %s (adresse %s).", prev ? "remplacé" : "nouveau", mp, address);
	if (!mh_buf_failed(&m))
		mh_securite_evenement(c, db, "pair-wireguard", m.data);
	char err[512];
	if (mh_vpn_write_peers(db, &vpn, err, sizeof err) != 0) {
		PGresult *u2;
		if (!prev) {
			u2 = mh_qt(db, SQL_VPN_UNDO_DELETE, 1, v1, nullptr, t1);
		} else {
			const char *v2[2] = {mp, prev};
			static const unsigned t2[2] = {MH_OID_TEXT, MH_OID_TEXT};
			u2 = mh_qt(db, SQL_VPN_UNDO_KEY, 2, v2, nullptr, t2);
		}
		if (!mh_db_ok(u2))
			mh_error("VPN %s : retour à l'état précédent impossible", mp);
		PQclear(u2);
		mh_error("VPN %s : écriture de %s/peers.conf impossible : %s", mp, vpn.dir, err);
		mh_buf e;
		mh_buf_init(&e, 0);
		mh_buf_putf(&e,
			    "écriture du fichier des pairs WireGuard impossible (%s) : sur le Pi, sudo chown -R 10001 data/wireguard",
			    err);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&e) ? "" : e.data, 0);
		mh_buf_free(&e);
		goto done;
	}
	char server[160];
	snprintf(server, sizeof server, "%s.1", vpn.subnet);
	mh_vpn_client_config(priv, address, skey, vpn.endpoint, server, &cfg);
	json_t *o = json_pack("{s:s%,s:s,s:s%,s:{s:s,s:i,s:s%},s:s}", "mountpoint", mp, mpl, "address", address,
			      "wireguard_config", cfg.data ? cfg.data : "", cfg.len, "ntrip_server", "host", server,
			      "port", 2101, "mountpoint", mp, mpl, "note",
			      "clé privée affichée une seule fois ; une nouvelle génération révoque la précédente");
	if (!o || mh_buf_failed(&cfg))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	else
		mh_resp_json(c, 200, o);
done:
	mh_user_free(&u);
out:
	free(prev);
	mh_wipe(priv, sizeof priv);
	if (cfg.data)
		mh_wipe(cfg.data, cfg.len);
	mh_buf_free(&cfg);
	mh_buf_free(&m);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/bases/{mp}/vpn */
void mh_h_bases_vpn_delete(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || !mh_require(c, &u, MH_ROLE_OPERATOR) || mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_VPN_DELETE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	long n = strtol(PQcmdTuples(r), nullptr, 10);
	PQclear(r);
	if (n == 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	mh_vpn vpn;
	mh_vpn_from_env(&vpn);
	char err[512];
	if (mh_vpn_write_peers(db, &vpn, err, sizeof err) != 0)
		mh_api_error(c, MH_E_INTERNAL, nullptr, err, 0);
	else
		mh_resp_json(c, 200, json_pack("{s:b}", "ok", true));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/vpn */
void mh_h_bases_vpn_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	json_t *peers = mh_json_cell(c, mh_q(db, SQL_VPN_LIST, 0, nullptr, nullptr));
	if (!peers)
		goto done;
	mh_vpn vpn;
	mh_vpn_from_env(&vpn);
	char skey[45], server[160];
	bool has_key = mh_vpn_server_key(&vpn, skey);
	snprintf(server, sizeof server, "%s.1", vpn.subnet);
	json_t *o = json_pack("{s:b,s:o,s:s,s:o,s:o}", "enabled", vpn.enabled, "endpoint",
			      vpn.has_endpoint ? json_string(vpn.endpoint) : json_null(), "server_address", server,
			      "server_public_key", has_key ? json_string(skey) : json_null(), "peers", peers);
	if (o)
		mh_resp_json(c, 200, o);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
