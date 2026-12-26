/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Journal des bases et réglages des données des bases, PROPRES AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Sert à :
 * « Historique — derniers évènements » de la fiche d'une base, auteur et date de la validation de
 * la position de référence.
 *
 *   GET /api/v1/bases-settings      personnel : réglages en vigueur ({"journal": bool, …})
 *   PUT /api/v1/bases-settings      administrateur : {"journal": bool, "notify_owner": bool} ;
 *                                   désactiver vide la table correspondante
 *   GET /api/v1/bases/{mp}/events   personnel : évènements de la base, du plus récent au plus ancien
 *                                   (?limit=1 à 500, 100 par défaut); « resume_state » : état que
 *                                   rendrait la remise en service d'une base en pause (active,
 *                                   degraded, ou validation si jamais validée ; null hors pause,
 *                                   voir bases_validation.h)
 *
 * Les évènements fusionnent ce que le hub garde déjà (évènements de l'API des stations :
 * changements d'état et de référence, générations ; alertes de la base, sauf les simples traces de
 * changement d'état ; journal de modération dont la cible est la base ; levés absolus) et, s'il est
 * activé, le journal des bases (base_journal : auteur des validations de position et des
 * changements d'état). Un changement de réglage est noté au journal de modération et au journal du
 * hub, sans adresse.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_journal.h"
#include "bases_validation.h"
#include "comptes.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"

#include "mh_common.h"

/* Compte vérifié ; rend la connexion à la base (à relâcher par l'appelant) ou nul, réponse écrite.
 * *id : numéro du compte. */
static mh_db *entree(mh_ctx *c, bool admin, int64_t *id)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = admin ? mh_require(c, &u, MH_ROLE_ADMIN) : mh_staff(c, &u);
	*id = u.id;
	mh_user_free(&u);
	if (!ok) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

static void repondre_reglages(mh_ctx *c, mh_db *db, int64_t erased)
{
	mh_bases_reglages r;
	bool illisible;
	if (mh_bases_reglages_charger(db, &r, &illisible) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:b, s:b}", "journal", r.journal, "notify_owner", r.notify_owner,
				"setting_unreadable", illisible);
	if (doc && erased >= 0 && json_object_set_new(doc, "erased", json_integer(erased)) != 0) {
		json_decref(doc);
		doc = nullptr;
	}
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/bases-settings */
void mh_h_c_seul_bases_reglages_lire(mh_ctx *c)
{
	int64_t id;
	mh_db *db = entree(c, false, &id);
	if (!db)
		return;
	repondre_reglages(c, db, -1);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/bases-settings : {journal, notify_owner} (chacun facultatif) → 200 et le même
 * document que GET, avec `erased` : nombre de lignes effacées (journal des bases et envois au
 * propriétaire) quand la demande désactive l'un des deux. Un réglage désactivé laisse toujours sa
 * table vide. */
void mh_h_c_seul_bases_reglages_regler(mh_ctx *c)
{
	int64_t id;
	mh_db *db = entree(c, true, &id);
	if (!db)
		return;
	enum { JOURNAL, AVIS, NF };
	mh_field f[NF] = {[JOURNAL] = {.name = "journal", .type = MH_T_OPT_BOOL},
			  [AVIS] = {.name = "notify_owner", .type = MH_T_OPT_BOOL}};
	if (mh_body_deny(c, "BasesSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	mh_bases_reglages avant;
	bool illisible;
	if (mh_bases_reglages_charger(db, &avant, &illisible) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_bases_reglages apres = avant;
	if (f[JOURNAL].present)
		apres.journal = f[JOURNAL].b;
	if (f[AVIS].present)
		apres.notify_owner = f[AVIS].b;
	bool change = apres.journal != avant.journal || apres.notify_owner != avant.notify_owner;
	char acteur[32];
	mh_i64s(id, acteur);
	const char *v[4] = {MH_BASES_REGLAGES_CLE, apres.journal ? "true" : "false", acteur,
			    apres.notify_owner ? "true" : "false"};
	static const unsigned t[4] = {MH_OID_TEXT, MH_OID_BOOL, MH_OID_INT8, MH_OID_BOOL};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	PGresult *r = mh_qt(db,
			    "INSERT INTO settings (key, value, updated_at)"
			    " VALUES ($1, jsonb_build_object('journal', $2::bool, 'notify_owner', $4::bool), now())"
			    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			    4, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	int64_t erased = -1;
	if (ok && !apres.journal) {
		r = mh_q(db, "DELETE FROM base_journal", 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		if (ok)
			erased = strtoll(PQcmdTuples(r), nullptr, 10);
		PQclear(r);
	}
	if (ok && !apres.notify_owner) {
		r = mh_q(db, "DELETE FROM base_owner_notices", 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		if (ok)
			erased = (erased < 0 ? 0 : erased) + strtoll(PQcmdTuples(r), nullptr, 10);
		PQclear(r);
	}
	if (ok && change) {
		r = mh_qt(db,
			  "INSERT INTO moderation_log (actor, action, target, details)"
			  " VALUES ($3, 'bases_settings', 'bases',"
			  " jsonb_build_object('journal', $2::bool, 'notify_owner', $4::bool))",
			  4, v, nullptr, t);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	/* `erased` seulement quand la demande éteint un réglage allumé (sinon la table est déjà vide). */
	if (!((avant.journal && !apres.journal) || (avant.notify_owner && !apres.notify_owner)))
		erased = -1;
	if (apres.journal != avant.journal)
		mh_info("bases : journal des bases %s dans le back-office%s", apres.journal ? "activé" : "désactivé",
			apres.journal ? "" : ", évènements gardés effacés");
	if (apres.notify_owner != avant.notify_owner)
		mh_info("bases : « Prévenir le propriétaire » %s dans le back-office%s",
			apres.notify_owner ? "activé" : "désactivé", apres.notify_owner ? "" : ", envois notés effacés");
	repondre_reglages(c, db, erased);
out:
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/events */
void mh_h_c_seul_bases_events(mh_ctx *c)
{
	int64_t id;
	mh_db *db = entree(c, false, &id);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "limit", .type = MH_Q_I64}};
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, 1) != 0 || mh_nul_500(c, mp, mpl))
		goto out;
	int64_t l = q[0].present ? q[0].i : 100;
	l = l < 1 ? 1 : l > 500 ? 500 : l;
	char lim[32];
	mh_i64s(l, lim);
	const char *v[3] = {mp, lim, nullptr};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = mh_qt(db, "SELECT state, (" SQL_BASES_AVANT_PAUSE ") FROM bases WHERE mountpoint = $1", 1, v,
			    nullptr, t);
	bool connue = mh_db_ok(r) && PQntuples(r) == 1;
	bool erreur = !mh_db_ok(r);
	/* État que rendrait la remise en service (nul : base pas en pause). */
	if (connue)
		v[2] = mh_bases_reprise(PQgetvalue(r, 0, 0), PQgetisnull(r, 0, 1) ? nullptr : PQgetvalue(r, 0, 1));
	if (erreur)
		mh_db_error(c, r);
	PQclear(r);
	if (erreur)
		goto out;
	if (!connue) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	mh_json_reply(
	    c,
	    mh_qt(db,
		  "WITH ev AS (\n"
		  "  SELECT at, 'station' AS source, type, severity, message, NULL::text AS by, data FROM station_events WHERE mountpoint = $1\n"
		  "  UNION ALL\n"
		  "  SELECT opened_at, 'alert', a.source, level, message, NULL::text,\n"
		  "         jsonb_build_object('key', key, 'resolved_at', resolved_at, 'acked_at', acked_at)\n"
		  "    FROM alerts a WHERE a.mountpoint = $1 AND a.key NOT LIKE 'base:state:%'\n"
		  "  UNION ALL\n"
		  "  SELECT m.at, 'moderation', m.action, 'info', COALESCE(m.reason, ''), u.username,\n"
		  "         CASE WHEN m.target = 'bases' THEN m.details - 'bases' ELSE COALESCE(m.details, '{}'::jsonb) END\n"
		  "    FROM moderation_log m LEFT JOIN users u ON u.id = m.actor WHERE m.target = $1\n"
		  /* NEAR en lot : une seule ligne pour toutes les bases, nommées dans le détail (near.h). */
		  "      OR (m.target = 'bases' AND m.action IN ('base_near_exclude', 'base_near_include') AND m.details->'bases' ? $1)\n"
		  "  UNION ALL\n"
		  "  SELECT j.at, 'journal', j.kind, 'info', j.message, u.username, j.details\n"
		  "    FROM base_journal j LEFT JOIN users u ON u.id = j.actor WHERE j.mountpoint = $1\n"
		  "  UNION ALL\n"
		  "  SELECT n.at, 'notice', 'owner_notified', CASE WHEN n.status = 'failed' THEN 'warning' ELSE 'info' END,\n"
		  "         'propriétaire prévenu par courriel', u.username, jsonb_build_object('status', n.status)\n"
		  "    FROM base_owner_notices n LEFT JOIN users u ON u.id = n.sender WHERE n.mountpoint = $1\n"
		  "  UNION ALL\n"
		  "  SELECT s.created_at, 'survey', 'survey_created', 'info', 'levé absolu ' || s.id, s.created_by,\n"
		  "         jsonb_build_object('id', s.id, 'status', s.status, 'ends_at', s.ends_at)\n"
		  "    FROM abs_surveys s WHERE s.mountpoint = $1),\n"
		  "ref AS (SELECT at, data->>'source' AS source FROM station_events\n"
		  "         WHERE mountpoint = $1 AND type = 'reference_changed' ORDER BY at DESC, seq DESC LIMIT 1)\n"
		  "SELECT json_build_object('mountpoint', $1::text, 'resume_state', $3::text,\n"
		  "  'journal_enabled', COALESCE((SELECT (value->>'journal')::bool FROM settings WHERE key = 'bases:vigie'\n"
		  "                               AND jsonb_typeof(value->'journal') = 'boolean'), false),\n"
		  "  'reference_validation', (SELECT json_build_object('at', ref.at, 'source', ref.source,\n"
		  "        'by', (SELECT u.username FROM base_journal j JOIN users u ON u.id = j.actor\n"
		  "                WHERE j.mountpoint = $1 AND j.kind IN ('reference_adopted', 'reference_set')\n"
		  "                  AND j.at BETWEEN ref.at - interval '1 minute' AND ref.at + interval '1 minute'\n"
		  "                ORDER BY abs(extract(epoch FROM j.at - ref.at)) LIMIT 1)) FROM ref),\n"
		  "  'events', COALESCE((SELECT json_agg(e ORDER BY e.at DESC) FROM\n"
		  "        (SELECT * FROM ev ORDER BY at DESC LIMIT $2) e), '[]'::json))",
		  3, v, nullptr, t));
out:
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}
