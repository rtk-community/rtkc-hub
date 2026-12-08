/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Demande de nouvelle moyenne par la Station, PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Décision du propriétaire du 17/12/2026, contrat
 * docs/contrat-api/23-demande-moyenne.md.
 *
 *   POST /api/v1/station/survey-request          Station (reference:declare) : demande → 201
 *   GET  /api/v1/station/survey-request          Station (status:read) : dernière demande
 *   GET  /api/v1/bases/{mp}/survey-requests      équipe, ou propriétaire de la base : 20 dernières
 *   POST /api/v1/survey-requests/{id}/accept     opérateur, administrateur : lance le levé de 24 h
 *   POST /api/v1/survey-requests/{id}/refuse     opérateur, administrateur : {"reason": "…"?}
 *
 * Rien n'est lancé à la demande : seule l'acceptation, par un compte humain de l'équipe, crée le
 * levé ordinaire (abs_surveys, mêmes requêtes que POST /api/v1/bases/{mp}/surveys) dans la même
 * transaction. Une seule demande en attente par base : une nouvelle remplace l'ancienne (état
 * « replaced »). 3 demandes par heure glissante et par base au plus (429 rate_limited). Chaque
 * étape est notée au journal de modération (cible : la base ; rendu par
 * GET /api/v1/bases/{mp}/events), au journal des bases s'il est activé ; une alerte « warning » de
 * clé « survey-request:<id> » reste ouverte tant que la demande attend.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_journal.h"
#include "comptes.h"
#include "db.h"
#include "demande_moyenne.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

/* Une demande vue par la Station (alias q) : ni coordonnée, ni nom de compte. */
#define DM_UTC(x) "to_char(" x " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"')"
#define DM_OBJ                                                                                             \
	"json_build_object('id', q.id, 'state', q.state, 'reason', q.reason, 'comment', q.comment,"        \
	" 'requested_at_utc', " DM_UTC("q.requested_at") ", 'decided_at_utc', " DM_UTC("q.decided_at") "," \
	" 'refusal_reason', q.refusal_reason, 'survey_id', q.survey_id)"
/* Vue de l'équipe : la même, plus la base, le jeton, l'auteur de la décision et les dates brutes. */
#define DM_OBJ_OP                                                                                          \
	"json_build_object('id', q.id, 'mountpoint', q.mountpoint, 'state', q.state, 'reason', q.reason,"   \
	" 'comment', q.comment, 'token_id', q.token_id, 'requested_at', q.requested_at,"                   \
	" 'requested_at_utc', " DM_UTC("q.requested_at") ", 'decided_at', q.decided_at,"                   \
	" 'decided_at_utc', " DM_UTC("q.decided_at") ", 'decided_by', du.username,"                        \
	" 'refusal_reason', q.refusal_reason, 'survey_id', q.survey_id)"
#define DM_FROM_OP " FROM base_survey_requests q LEFT JOIN users du ON du.id = q.decided_by"

static const unsigned T_I8[1] = {MH_OID_INT8};
static const unsigned T_TX[1] = {MH_OID_TEXT};

/* Libellés français des motifs (journal, alerte). */
static const char *const MOTIF_FR[4] = {"antenne déplacée", "antenne changée", "récepteur changé", "autre motif"};

/* Première cellule JSON d'un résultat, ou nullptr. Ne prend pas `r`. */
static json_t *cellule(PGresult *r)
{
	if (!mh_db_ok(r) || PQntuples(r) < 1 || PQgetisnull(r, 0, 0))
		return nullptr;
	return json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, nullptr);
}

/* Journal de modération dans la transaction ouverte (auteur 0 : la Station) : 0, ou -1 et `r`
 * d'erreur rendu dans *err (ROLLBACK à faire par l'appelant). Prend `details`. */
static int noter(mh_db *db, int64_t acteur, const char *action, const char *mp, const char *raison, json_t *details,
		 PGresult **err)
{
	*err = nullptr;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (!details || mh_json_dump(details, &d) != 0) {
		json_decref(details);
		mh_buf_free(&d);
		return -1;
	}
	json_decref(details);
	char by[32];
	mh_i64s(acteur, by);
	const char *v[5] = {by, action, mp, raison, d.data};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db,
			    "INSERT INTO moderation_log (actor, action, target, reason, details)"
			    " VALUES (NULLIF($1, 0), $2, $3, $4, $5)",
			    5, v, nullptr, t);
	mh_buf_free(&d);
	if (!mh_db_ok(r)) {
		*err = r;
		return -1;
	}
	PQclear(r);
	return 0;
}

/* Échec dans la transaction d'une route de Station : ROLLBACK, 503 (ou 500 mémoire). Prend `r`. */
static void st_echec(mh_ctx *c, mh_db *db, PGresult *r)
{
	mh_db_rollback(db);
	if (r)
		mh_station_unavailable(c, r);
	else
		mh_station_error(c, 500, "internal", "mémoire", -1);
}

/* Enveloppe des stations + `m` ; nullptr si la réponse d'erreur est écrite. Prend `m`. */
static json_t *enveloppe(mh_ctx *c, mh_db *db, const char *mp, json_t *m)
{
	char inst[64];
	if (!m) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return nullptr;
	}
	if (mh_station_instance(c, db, inst) != 0) {
		json_decref(m);
		return nullptr;
	}
	json_t *e = mh_station_envelope(mp, inst);
	if (!e || json_object_update(e, m) != 0) {
		json_decref(e);
		json_decref(m);
		mh_station_error(c, 500, "internal", "mémoire", -1);
		return nullptr;
	}
	json_decref(m);
	return e;
}

/* POST /api/v1/station/survey-request (Station, portée reference:declare) */
void mh_h_c_seul_station_demande_moyenne(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_station s;
	mh_dm_demande d = {0};
	mh_buf raison;
	mh_buf_init(&raison, 0);
	if (mh_station_auth(c, db, &s) != 0) {
		mh_db_release(c->app->db, db);
		mh_buf_free(&raison);
		return;
	}
	if (!mh_station_require(c, &s, "reference:declare"))
		goto fin;
	char champ[65];
	mh_dm_err e = mh_dm_lire(c->body, c->body_len, s.mountpoint, &d, champ);
	if (e != MH_DM_OK) {
		const char *msg = e == MH_DM_E_TROP_GROS ? "corps de 16 Kio au plus"
				  : e == MH_DM_E_JSON ? "corps JSON invalide (objet attendu, sans clé en double)"
				  : e == MH_DM_E_CHAMP ? "champ inconnu"
				  : e == MH_DM_E_IDENTITE ? "le point de montage du corps n'est pas celui du jeton"
				  : e == MH_DM_E_MOTIF ? "reason : antenna_moved, antenna_replaced, receiver_replaced ou other"
				  : e == MH_DM_E_COMMENTAIRE ? "comment : 280 octets au plus, une ligne, sans caractère de commande"
							     : "mémoire";
		mh_buf m;
		mh_buf_init(&m, 0);
		if (e == MH_DM_E_CHAMP) {
			mh_buf_puts(&m, "champ inconnu : ");
			mh_buf_puts(&m, champ);
		}
		mh_station_error(c, mh_dm_statut(e), mh_dm_code(e), e == MH_DM_E_CHAMP && !mh_buf_failed(&m) ? m.data : msg, -1);
		mh_buf_free(&m);
		goto fin;
	}
	const char *v1[1] = {s.mountpoint};
	PGresult *r = mh_qt(db, "SELECT 1 FROM bases WHERE mountpoint = $1 AND state <> 'archived'", 1, v1, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto fin;
	}
	bool connue = PQntuples(r) == 1;
	PQclear(r);
	if (!connue) {
		mh_station_error(c, 404, "base_unknown", "base inconnue ou archivée", -1);
		goto fin;
	}
	if (mh_db_begin(db) != 0) {
		mh_station_error(c, 503, "unavailable", "BEGIN refusé", -1);
		goto fin;
	}
	/* Une demande à la fois par base : le débit et le remplacement se lisent sous ce verrou. */
	r = mh_qt(db, "SELECT pg_advisory_xact_lock(hashtext('survey-request:' || $1))", 1, v1, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		st_echec(c, db, r);
		goto fin;
	}
	PQclear(r);
	r = mh_qt(db,
		  "SELECT count(*), COALESCE(floor(EXTRACT(EPOCH FROM now() - min(requested_at)))::bigint, 0)"
		  " FROM base_survey_requests WHERE mountpoint = $1 AND requested_at > now() - interval '1 hour'",
		  1, v1, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		st_echec(c, db, r);
		goto fin;
	}
	int64_t attente = mh_dm_attente(mh_db_i64(r, 0, 0), mh_db_i64(r, 0, 1));
	PQclear(r);
	if (attente) {
		mh_db_rollback(db);
		mh_station_error(c, 429, "rate_limited", "3 demandes de nouvelle moyenne par heure au plus pour cette base",
				 (long)attente);
		goto fin;
	}
	r = mh_qt(db,
		  "UPDATE base_survey_requests SET state = 'replaced', decided_at = now()"
		  " WHERE mountpoint = $1 AND state = 'pending' RETURNING id",
		  1, v1, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		st_echec(c, db, r);
		goto fin;
	}
	int64_t ancienne = PQntuples(r) == 1 ? mh_db_i64(r, 0, 0) : 0;
	PQclear(r);
	const char *vi[4] = {s.mountpoint, s.token_id, MH_DM_MOTIFS[d.motif], d.commentaire};
	static const unsigned ti[4] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	r = mh_qt(db,
		  "INSERT INTO base_survey_requests (mountpoint, token_id, reason, comment) VALUES ($1, $2, $3, $4) RETURNING id",
		  4, vi, nullptr, ti);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		st_echec(c, db, r);
		goto fin;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	mh_buf_putf(&raison, "nouvelle moyenne demandée par la Station : %s", MOTIF_FR[d.motif]);
	if (d.commentaire) {
		mh_buf_puts(&raison, " (« ");
		mh_buf_put(&raison, d.commentaire, d.commentaire_len);
		mh_buf_puts(&raison, " »)");
	}
	if (mh_buf_failed(&raison)) {
		st_echec(c, db, nullptr);
		goto fin;
	}
	PGresult *re = nullptr;
	if (ancienne &&
	    noter(db, 0, "survey_request_replaced", s.mountpoint, "demande de nouvelle moyenne remplacée par une plus récente",
		  json_pack("{s:I, s:I}", "request", (json_int_t)ancienne, "replaced_by", (json_int_t)id), &re) != 0) {
		st_echec(c, db, re);
		goto fin;
	}
	if (noter(db, 0, "survey_request_created", s.mountpoint, raison.data,
		  json_pack("{s:I, s:s, s:s?, s:s}", "request", (json_int_t)id, "reason", MH_DM_MOTIFS[d.motif], "comment",
			    d.commentaire, "token_id", s.token_id),
		  &re) != 0) {
		st_echec(c, db, re);
		goto fin;
	}
	if (mh_db_commit(db) != 0) {
		mh_station_error(c, 503, "unavailable", "COMMIT refusé", -1);
		goto fin;
	}
	char cle[64];
	if (ancienne) {
		snprintf(cle, sizeof cle, "survey-request:%" PRId64, ancienne);
		(void)!mh_alert_resolve(db, cle);
	}
	snprintf(cle, sizeof cle, "survey-request:%" PRId64, id);
	(void)!mh_alert_raise_mp(db, cle, "warning", "station", s.mountpoint, raison.data);
	mh_base_journal_noter(db, s.mountpoint, strlen(s.mountpoint), "survey_request_created", 0, raison.data,
			      json_pack("{s:I, s:s}", "request", (json_int_t)id, "reason", MH_DM_MOTIFS[d.motif]));
	mh_info("bases : nouvelle moyenne demandée par la Station de %s (demande %" PRId64 ", %s)", s.mountpoint, id,
		MH_DM_MOTIFS[d.motif]);
	char ids[32];
	mh_i64s(id, ids);
	const char *vr[1] = {ids};
	r = mh_qt(db, "SELECT " DM_OBJ " FROM base_survey_requests q WHERE q.id = $1", 1, vr, nullptr, T_I8);
	json_t *req = cellule(r);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		json_decref(req);
		goto fin;
	}
	PQclear(r);
	json_t *rep = enveloppe(c, db, s.mountpoint,
				 req ? json_pack("{s:o, s:o}", "request", req, "replaced",
						 ancienne ? json_integer((json_int_t)ancienne) : json_null())
				     : nullptr);
	if (rep)
		mh_station_reply(c, 201, rep);
fin:
	mh_dm_free(&d);
	mh_buf_free(&raison);
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/station/survey-request (Station, portée status:read) */
void mh_h_c_seul_station_demande_moyenne_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_station s;
	if (mh_station_auth(c, db, &s) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	if (!mh_station_require(c, &s, "status:read"))
		goto fin;
	const char *v1[1] = {s.mountpoint};
	PGresult *r = mh_qt(db,
			    "SELECT " DM_OBJ " FROM base_survey_requests q WHERE q.mountpoint = $1"
			    " ORDER BY q.requested_at DESC, q.id DESC LIMIT 1",
			    1, v1, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto fin;
	}
	json_t *req = PQntuples(r) ? cellule(r) : json_null();
	PQclear(r);
	json_t *rep = enveloppe(c, db, s.mountpoint, req ? json_pack("{s:o}", "request", req) : nullptr);
	if (rep)
		mh_station_reply(c, 200, rep);
fin:
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/survey-requests (équipe, ou propriétaire de la base) */
void mh_h_c_seul_bases_demandes_moyenne(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	PGresult *r = mh_qt(db, "SELECT owner_id FROM bases WHERE mountpoint = $1", 1, v, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool connue = PQntuples(r) == 1;
	bool proprio = connue && !PQgetisnull(r, 0, 0) && u.id != 0 && mh_db_i64(r, 0, 0) == u.id;
	PQclear(r);
	if (!mh_dm_peut_lire(u.role, u.agent, proprio)) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (!connue) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	mh_json_reply(c, mh_qt(db,
			       "SELECT json_build_object('mountpoint', $1::text, 'requests', COALESCE((SELECT json_agg(x.j ORDER BY x.at DESC, x.id DESC)"
			       " FROM (SELECT " DM_OBJ_OP " AS j, q.requested_at AS at, q.id" DM_FROM_OP
			       " WHERE q.mountpoint = $1 ORDER BY q.requested_at DESC, q.id DESC LIMIT 20) x), '[]'::json))",
			       1, v, nullptr, T_TX));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* split_whitespace().collect::<Vec<_>>().join(" ") (antenne du levé, comme routes_survey.c). */
static void mots(const char *s, size_t n, mh_buf *out)
{
	bool mot = false, deja = false;
	for (size_t i = 0; i < n;) {
		unsigned char ch = (unsigned char)s[i];
		size_t k = ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		if (i + k > n)
			k = n - i;
		uint32_t cp = k == 1 ? ch : k == 2 ? (ch & 0x1fu) : k == 3 ? (ch & 0x0fu) : (ch & 0x07u);
		for (size_t j = 1; j < k; j++)
			cp = (cp << 6) | ((unsigned char)s[i + j] & 0x3fu);
		if (mh_uni_space(cp)) {
			mot = false;
		} else {
			if (!mot && deja)
				mh_buf_putc(out, ' ');
			mh_buf_put(out, s + i, k);
			mot = deja = true;
		}
		i += k;
	}
}

/* Réponse 200 : {"request": demande relue (vue de l'équipe), "survey_id"?}. */
static void repondre(mh_ctx *c, mh_db *db, int64_t id, int64_t leve)
{
	char ids[32], lv[32];
	mh_i64s(id, ids);
	mh_i64s(leve, lv);
	const char *v[2] = {ids, leve ? lv : nullptr};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_INT8};
	mh_json_reply(c, mh_qt(db,
			       "SELECT json_build_object('request', " DM_OBJ_OP ", 'survey_id', $2::bigint)" DM_FROM_OP
			       " WHERE q.id = $1",
			       2, v, nullptr, t));
}

/* Accepter (lancer le levé) ou refuser la demande {id}. */
static void decider(mh_ctx *c, bool accepter)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "reason", .type = MH_T_OPT_STR, .dflt = true}};
	bool lu = false, garder = false;
	char *mp = nullptr;
	mh_buf raison, ant, msg;
	mh_buf_init(&raison, 0);
	mh_buf_init(&ant, 0);
	mh_buf_init(&msg, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0)
		goto done;
	if (!mh_dm_peut_decider(u.role, u.agent)) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (!accepter && (mh_header_str(c, "content-type") || c->body_len)) {
		if (mh_body_deny(c, "SurveyRequestRefusal", f, 1) != 0)
			goto done;
		lu = true;
		int t = f[0].present ? mh_dm_texte(f[0].s, f[0].len, MH_DM_REFUS_MAX, true) : 0;
		if (t < 0) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "motif trop long (500 octets au plus) ou avec des caractères de commande", 0);
			goto done;
		}
		garder = t == 1;
	}
	if (mh_nul_500(c, u.name, u.name_len))
		goto done;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_qt(db, "SELECT mountpoint, state = 'pending', reason FROM base_survey_requests WHERE id = $1 FOR UPDATE",
			    1, v, nullptr, T_I8);
	if (!mh_db_ok(r)) {
		(void)!mh_tx_step(c, db, r);
		goto done;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	bool en_attente = !strcmp(PQgetvalue(r, 0, 1), "t");
	mp = strdup(PQgetvalue(r, 0, 0));
	size_t mpl = (size_t)PQgetlength(r, 0, 0);
	PQclear(r);
	if (!mp) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (!en_attente) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "demande déjà traitée (acceptée, refusée ou remplacée)", 0);
		goto done;
	}
	int64_t leve = 0;
	if (accepter) {
		/* Le levé ordinaire de 24 h, comme POST /api/v1/bases/{mp}/surveys (api/survey.rs : create). */
		const char *v1[1] = {mp};
		r = mh_qt(db, SQL_SURVEY_BASE, 1, v1, nullptr, T_TX);
		if (!mh_db_ok(r)) {
			(void)!mh_tx_step(c, db, r);
			goto done;
		}
		if (PQntuples(r) == 0) {
			PQclear(r);
			mh_db_rollback(db);
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
			goto done;
		}
		bool has_ant = !PQgetisnull(r, 0, 0), has_arp = !PQgetisnull(r, 0, 1);
		if (has_ant)
			mots(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &ant);
		char arp[40];
		if (has_arp)
			mh_f64s(strtod(PQgetvalue(r, 0, 1), nullptr), arp);
		PQclear(r);
		r = mh_qt(db, SQL_SURVEY_BUSY, 1, v1, nullptr, T_TX);
		if (!mh_db_ok(r)) {
			(void)!mh_tx_step(c, db, r);
			goto done;
		}
		bool busy = mh_db_bool(r, 0, 0);
		PQclear(r);
		if (busy) {
			mh_db_rollback(db);
			mh_buf_puts(&msg, "un levé de ");
			mh_buf_put(&msg, mp, mpl);
			mh_buf_puts(&msg, " est déjà en cours : la demande reste en attente");
			mh_api_error(c, MH_E_CONFLICT, nullptr, mh_buf_failed(&msg) ? "" : msg.data, 0);
			goto done;
		}
		if (mh_buf_failed(&ant)) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		char secs[40];
		mh_f64s(24.0 * 3600.0, secs);
		const char *v5[5] = {mp, u.name, secs, has_ant ? (ant.data ? ant.data : "") : nullptr, has_arp ? arp : nullptr};
		static const unsigned t5[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_TEXT, MH_OID_FLOAT8};
		r = mh_qt(db, SQL_SURVEY_INSERT, 5, v5, nullptr, t5);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			(void)!mh_tx_step(c, db, r);
			goto done;
		}
		leve = mh_db_i64(r, 0, 0);
		PQclear(r);
	}
	char by[32], lv[32];
	mh_i64s(u.id, by);
	mh_i64s(leve, lv);
	const char *vu[5] = {ids, accepter ? "accepted" : "refused", by, garder ? f[0].s : nullptr, leve ? lv : nullptr};
	static const unsigned tu[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_INT8};
	if (mh_tx_step(c, db,
		       mh_qt(db,
			     "UPDATE base_survey_requests SET state = $2, decided_by = NULLIF($3, 0), decided_at = now(),"
			     " refusal_reason = $4, survey_id = $5 WHERE id = $1 AND state = 'pending'",
			     5, vu, nullptr, tu)) != 0)
		goto done;
	if (accepter)
		mh_buf_putf(&raison, "nouvelle moyenne acceptée : levé de 24 h n° %" PRId64 " lancé", leve);
	else
		mh_buf_puts(&raison, "nouvelle moyenne refusée");
	if (!accepter && garder) {
		mh_buf_puts(&raison, " (« ");
		mh_buf_put(&raison, f[0].s, f[0].len);
		mh_buf_puts(&raison, " »)");
	}
	if (mh_buf_failed(&raison)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *action = accepter ? "survey_request_accepted" : "survey_request_refused";
	PGresult *re = nullptr;
	if (noter(db, u.id, action, mp, raison.data,
		  json_pack("{s:I, s:o}", "request", (json_int_t)id, "survey_id",
			    leve ? json_integer((json_int_t)leve) : json_null()),
		  &re) != 0) {
		if (re)
			(void)!mh_tx_step(c, db, re);
		else {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		}
		goto done;
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	char cle[64];
	snprintf(cle, sizeof cle, "survey-request:%" PRId64, id);
	(void)!mh_alert_resolve(db, cle);
	mh_base_journal_noter(db, mp, mpl, action, u.id, raison.data,
			      json_pack("{s:I, s:o}", "request", (json_int_t)id, "survey_id",
					leve ? json_integer((json_int_t)leve) : json_null()));
	mh_info("bases : demande de nouvelle moyenne %" PRId64 " (%s) %s par %s", id, mp, accepter ? "acceptée" : "refusée",
		u.name);
	repondre(c, db, id, leve);
done:
	if (lu)
		mh_fields_free(f, 1);
	mh_user_free(&u);
out:
	free(mp);
	mh_buf_free(&raison);
	mh_buf_free(&ant);
	mh_buf_free(&msg);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/survey-requests/{id}/accept (opérateur, administrateur) */
void mh_h_c_seul_demandes_moyenne_accepter(mh_ctx *c)
{
	decider(c, true);
}

/* POST /api/v1/survey-requests/{id}/refuse (opérateur, administrateur) */
void mh_h_c_seul_demandes_moyenne_refuser(mh_ctx *c)
{
	decider(c, false);
}
