/*
 * Étape 2 : lecture des bases et des bancs (api/bases.rs : list, get_one, list_benches,
 * get_bench ; api/core.rs : overview). Le JSON est composé par PostgreSQL (json_build_object,
 * row_to_json, json_agg), relu comme serde_json::Value puis réécrit comme serde_json.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_contexte.h"
#include "banc.h"
#include "bases_absentes.h"
#include "comptes.h"
#include "decipede_position.h"
#include "json.h"
#include "query.h"
#include "routes_bases.h"
#include "routes_near.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_search.h"
#include "score_base.h"
#include "sql_bases.h"
#include "station.h"

#include "mh_common.h"

/* Résultat d'une requête rendant une valeur JSON (query_scalar::<Value>) : réponse 200, 404
 * si aucune ligne et `opt` (fetch_optional), sinon erreur de la base. */
static void json_scalar(mh_ctx *c, PGresult *r, bool opt)
{
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
	} else if (PQntuples(r) == 0 || PQgetisnull(r, 0, 0)) {
		if (opt)
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_resp_json(c, 200, json_null());
	} else {
		json_t *v = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		if (v)
			mh_resp_json(c, 200, v);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	}
	PQclear(r);
}

/* Path<String> : texte décodé et sa longueur, ou nullptr et 400 « Invalid URL: Invalid UTF-8 in
 * `nom` ». */
const char *mh_bases_path(mh_ctx *c, const char *name, size_t *len)
{
	const char *v = mh_param_len(c, name, len);
	if (v && !c->params_bad)
		return v;
	char m[128];
	snprintf(m, sizeof m, "Invalid URL: Invalid UTF-8 in `%s`", name);
	mh_resp_text(c, 400, "text/plain; charset=utf-8", m, strlen(m));
	return nullptr;
}

/* bases::load : 0 et la valeur (à libérer), ou -1 et l'erreur écrite (404 si absente). */
int mh_bases_load(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, json_t **out)
{
	*out = nullptr;
	if (memchr(mp, 0, mpl)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
		return -1;
	}
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, SQL_BASES_LOAD, 1, v, nullptr);
	int rc = -1;
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
	} else if (PQntuples(r) == 0 || PQgetisnull(r, 0, 0)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else if (!(*out = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0)))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
	} else {
		rc = 0;
	}
	PQclear(r);
	return rc;
}

static bool staff(mh_ctx *c, const mh_user *u)
{
	if (u->role != MH_ROLE_OWNER)
		return true;
	mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	return false;
}

enum { ORIGINE, ETAT, TERME, QC, BANC, LIMITE, DEBUT, DROITS, PROPRIO, NQ_BASES };

/* Vigie, administration des droits. L'aperçu inclut les propriétaires sans base et
 * les archives. Les propositions NTRIP écartent les archives avant la pagination. */
static void bases_droits(mh_ctx *c, mh_db *db, const mh_user *u, const mh_qfield *q)
{
	if (!mh_require(c, u, MH_ROLE_ADMIN))
		return;
	const char *mode = q[DROITS].s;
	bool resume = !strcmp(mode, "owners"), proprio = !strcmp(mode, "owner");
	if (memchr(mode, 0, q[DROITS].len) || (q[TERME].present && memchr(q[TERME].s, 0, q[TERME].len)) ||
	    (!resume && !proprio && strcmp(mode, "rover")) ||
	    proprio != q[PROPRIO].present || (proprio && q[PROPRIO].i < 1) ||
	    q[ORIGINE].present || q[ETAT].present || q[QC].present || q[BANC].present ||
	    (resume && (q[TERME].present || q[LIMITE].present || q[DEBUT].present))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "paramètres de recherche des droits invalides", 0);
		return;
	}
	if (resume) {
		mh_json_reply(c, mh_q(db,
			"WITH noms AS (SELECT owner_id, mountpoint, row_number() OVER (PARTITION BY owner_id"
			" ORDER BY mountpoint COLLATE \"C\") AS rang FROM bases WHERE owner_id IS NOT NULL),"
			" apercu AS (SELECT u.id AS owner_id, count(n.mountpoint) AS total,"
			" COALESCE(json_agg(n.mountpoint ORDER BY n.rang) FILTER (WHERE n.rang <= 10), '[]'::json) AS items"
			" FROM users u LEFT JOIN noms n ON n.owner_id = u.id"
			" WHERE u.kind = 'human' AND u.role = 'owner' GROUP BY u.id)"
			" SELECT json_build_object('rights', 'owners', 'owners',"
			" COALESCE(json_agg(a ORDER BY a.owner_id), '[]'::json)) FROM apercu a",
			0, nullptr, nullptr));
		return;
	}
	int64_t l = q[LIMITE].present ? q[LIMITE].i : 20, o = q[DEBUT].present ? q[DEBUT].i : 0;
	char owner[32], lim[32], off[32];
	if (proprio)
		mh_i64s(q[PROPRIO].i, owner);
	mh_i64s(l < 1 ? 1 : l > 100 ? 100 : l, lim);
	mh_i64s(o < 0 ? 0 : o, off);
	const char *v[] = {proprio ? owner : nullptr, q[TERME].present ? q[TERME].s : "", lim, off};
	mh_json_reply(c, mh_q(db,
		"WITH choix AS (SELECT mountpoint, owner_id, state FROM bases"
		" WHERE (($1::bigint IS NULL AND state <> 'archived') OR owner_id = $1)"
		" AND (strpos(lower(mountpoint), lower($2)) > 0 OR"
		" ($1 IS NULL AND strpos(lower(identifier), lower($2)) > 0))),"
		" page AS (SELECT * FROM choix ORDER BY mountpoint COLLATE \"C\" LIMIT $3 OFFSET $4)"
		" SELECT json_build_object('rights', CASE WHEN $1 IS NULL THEN 'rover' ELSE 'owner' END,"
		" 'total', (SELECT count(*) FROM choix), 'items',"
		" COALESCE(json_agg(p ORDER BY p.mountpoint COLLATE \"C\"), '[]'::json)) FROM page p",
		4, v, nullptr));
}

/* Filtres d'un compte IA : comme pour la recherche, une base n'est ni rendue ni comptée parce qu'un texte
 * masqué contient la question. Écrit dans `noms` (text[]) les bases dont le nom ou l'identifiant lisible la
 * contient ; 0, ou -1 et l'erreur écrite. */
static int bases_visibles(mh_ctx *c, mh_db *db, const mh_qfield *terme, const mh_qfield *banc, mh_buf *noms)
{
	size_t n = 0;
	char *p = banc->present ? mh_ai_texte_proteger(banc->s, banc->len, &n, nullptr) : nullptr;
	bool cache = banc->present && (!p || n != banc->len || memcmp(p, banc->s, n) != 0);
	free(p);
	mh_buf q;
	mh_buf_init(&q, 0);
	mh_recherche_minuscules(terme->present ? terme->s : "", terme->present ? terme->len : 0, &q);
	mh_buf_puts(&q, "");
	PGresult *r = mh_q(db, "SELECT mountpoint, COALESCE(identifier, '') FROM bases", 0, nullptr, nullptr);
	size_t nb = mh_db_ok(r) ? (size_t)PQntuples(r) : 0, k = 0;
	char **v = calloc(nb + 1, sizeof *v);
	size_t *l = calloc(nb + 1, sizeof *l);
	int rc = -1;
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto fin;
	}
	for (int i = 0; v && l && !cache && !mh_buf_failed(&q) && i < (int)nb; i++)
		if (mh_recherche_visible(PQgetvalue(r, i, 0), q.data) || mh_recherche_visible(PQgetvalue(r, i, 1), q.data)) {
			v[k] = PQgetvalue(r, i, 0);
			l[k++] = strlen(PQgetvalue(r, i, 0));
		}
	if (v && l)
		mh_pg_text_array(v, l, k, noms);
	if (!v || !l || mh_buf_failed(&q) || mh_buf_failed(noms))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	else
		rc = 0;
fin:
	PQclear(r);
	free(v);
	free(l);
	mh_buf_free(&q);
	return rc;
}

/* GET /api/v1/bases?origin&state&q&qc&bench&limit&offset ou ?rights=owners|owner|rover */
void mh_h_bases_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_buf noms;
	mh_buf_init(&noms, 0);
	mh_qfield q[NQ_BASES] = {[ORIGINE] = {.name = "origin", .type = MH_Q_STR},
			     [ETAT] = {.name = "state", .type = MH_Q_STR},
			     [TERME] = {.name = "q", .type = MH_Q_STR},
			     [QC] = {.name = "qc", .type = MH_Q_BOOL},
			     [BANC] = {.name = "bench", .type = MH_Q_STR},
			     [LIMITE] = {.name = "limit", .type = MH_Q_I64},
			     [DEBUT] = {.name = "offset", .type = MH_Q_I64},
			     [DROITS] = {.name = "rights", .type = MH_Q_STR},
			     [PROPRIO] = {.name = "owner_id", .type = MH_Q_I64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, NQ_BASES) != 0)
		goto done;
	if (q[DROITS].present) {
		bases_droits(c, db, &u, q);
		goto done;
	}
	for (int k = 0; k < LIMITE; k++)
		if (q[k].present && q[k].type == MH_Q_STR && memchr(q[k].s, 0, q[k].len)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
			goto done;
		}
	char owner[32], lim[32], off[32];
	if (u.role == MH_ROLE_OWNER)
		mh_i64s(u.id, owner);
	int64_t l = q[LIMITE].present ? q[LIMITE].i : 200, o = q[DEBUT].present ? q[DEBUT].i : 0;
	l = l < 1 ? 1 : l > 2000 ? 2000 : l;
	o = o < 0 ? 0 : o;
	mh_i64s(l, lim);
	mh_i64s(o, off);
	bool choix = u.agent && (q[TERME].present || q[BANC].present);
	if (choix && bases_visibles(c, db, &q[TERME], &q[BANC], &noms) != 0)
		goto done;
	const char *v[9] = {q[ORIGINE].present ? q[ORIGINE].s : nullptr, q[ETAT].present ? q[ETAT].s : nullptr,
			    q[TERME].present && !choix ? q[TERME].s : nullptr, q[QC].present ? (q[QC].b ? "true" : "false") : nullptr,
			    q[BANC].present ? q[BANC].s : nullptr, u.role == MH_ROLE_OWNER ? owner : nullptr, lim, off,
			    choix ? noms.data : nullptr};
	/* Score d'une base muette : null, avec son état (score_base.h, propre au hub C). */
	json_t *lv = mh_json_cell(c, mh_q(db, SQL_BASES_LIST, 9, v, nullptr));
	if (lv && mh_near_joindre_ou_liberer(c, db, lv, nullptr) == 0 && mh_dp_joindre_ou_liberer(c, db, lv) == 0)
		mh_score_repondre(c, db, lv, MH_SCORE_ITEMS, nullptr);
done:
	mh_qfields_free(q, NQ_BASES);
	mh_user_free(&u);
out:
	mh_buf_free(&noms);
	mh_db_release(c->app->db, db);
}

/* bases::check_owner : 0, ou -1 (erreur écrite). `mpl` : longueur de mp (octet nul possible :
 * PostgreSQL refuse alors le texte, erreur interne comme sqlx). */
int mh_bases_check_owner(mh_ctx *c, mh_db *db, const mh_user *u, const char *mp, size_t mpl)
{
	if (u->role >= MH_ROLE_OPERATOR)
		return 0;
	if (u->role == MH_ROLE_OWNER) {
		if (memchr(mp, 0, mpl)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
			return -1;
		}
		const char *v[1] = {mp};
		PGresult *r = mh_q(db, "SELECT owner_id FROM bases WHERE mountpoint = $1", 1, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			return -1;
		}
		bool mine = PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) && mh_db_i64(r, 0, 0) == u->id;
		PQclear(r);
		if (mine)
			return 0;
	}
	mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
	return -1;
}

/* Une fiche seulement. Rien dans les listes ni dans les réponses publiques. */
static int etat_enregistrement(mh_ctx *c, mh_db *db, const char *mp, json_t *base)
{
	const char *args[] = {mp};
	PGresult *r = mh_q(db, "SELECT data->'recording', to_char(at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"'), "
			      "at < now()-interval '5 minutes' "
			      "FROM telemetry WHERE mountpoint=$1 ORDER BY at DESC LIMIT 1", 1, args, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		json_decref(base);
		return -1;
	}
	if (PQntuples(r) && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1)) {
		json_t *rec = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		/* Une ancienne télémétrie sans schéma ne doit pas exposer de champs libres. */
		if (mh_station_recording_ok(rec) &&
		    (json_object_set_new(rec, "observed_at_utc", json_string(PQgetvalue(r, 0, 1))) ||
		     json_object_set_new(rec, "stale", json_boolean(mh_db_bool(r, 0, 2))) ||
		     json_object_set(base, "recording", rec))) {
			json_decref(rec);
			PQclear(r);
			json_decref(base);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "état de l’enregistrement indisponible", 0);
			return -1;
		}
		json_decref(rec);
	}
	PQclear(r);
	return 0;
}

/* GET /api/v1/bases/{mp} */
void mh_h_bases_get_one(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	if (u.role == MH_ROLE_OWNER && mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto done;
	json_t *v;
	if (mh_bases_load(c, db, mp, mpl, &v) == 0 && mh_near_joindre_ou_liberer(c, db, v, mp) == 0 &&
	    mh_dp_joindre_ou_liberer(c, db, v) == 0 &&
	    ((u.role != MH_ROLE_OWNER && u.role < MH_ROLE_OPERATOR) || etat_enregistrement(c, db, mp, v) == 0))
		mh_score_repondre(c, db, v, MH_SCORE_OBJET, mp);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/benches. Propre au hub C : avec ?detail=true (page Vigie « Banc »), chaque banc porte
 * en plus « sky_1h » (par base membre, sur la dernière heure de stream_sky : sauts de cycle comptés,
 * instantanés et secondes couvertes ; rien d'inventé quand il n'y a pas d'instantané) et « rules »
 * (les règles que gnss-qc applique, banc.h : écart maximal avant l'alerte, cadence de comparaison,
 * durée d'un instantané du ciel). Sans ce paramètre, la réponse est celle du hub Rust. */
#define SQL_BENCHES(EN_PLUS)                                                                                        \
	"SELECT COALESCE(json_agg(t ORDER BY t.name), '[]'::json) FROM (\n"                                          \
	"           SELECT n.name, n.description, n.created_at,\n"                                                    \
	"                  (SELECT json_agg(b.mountpoint ORDER BY b.mountpoint) FROM bases b WHERE b.bench = n.name) AS mountpoints,\n" \
	"                  (SELECT value FROM settings WHERE key = 'bench:' || n.name) AS comparison" EN_PLUS "\n"     \
	"             FROM benches n) t"
void mh_h_bases_list_benches(mh_ctx *c)
{
	mh_qfield q[] = {{.name = "detail", .type = MH_Q_BOOL}};
	if (mh_query(c, q, 1) != 0)
		return;
	bool detail = q[0].present && q[0].b;
	mh_qfields_free(q, 1);
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (staff(c, &u)) {
		/* mh_q ne prend qu'une requête écrite en toutes lettres : deux appels. */
		if (detail) {
			char ecart[32], cadence[16], fenetre[16];
			snprintf(ecart, sizeof ecart, "%.17g", MH_BANC_ECART_MAX_M);
			snprintf(cadence, sizeof cadence, "%d", MH_BANC_CADENCE_MS / 1000);
			snprintf(fenetre, sizeof fenetre, "%d", MH_BANC_CIEL_FENETRE_S);
			const char *v[3] = {ecart, cadence, fenetre};
			json_scalar(c,
				    mh_q(db,
					 SQL_BENCHES(",\n                  (SELECT json_object_agg(b.mountpoint, json_build_object("
						     "'slips', k.slips, 'snapshots', k.snapshots, 'seconds', k.seconds))\n"
						     "                     FROM bases b CROSS JOIN LATERAL (\n"
						     "                       SELECT COALESCE(sum((SELECT COALESCE(sum((e->>'slips')::numeric), 0)\n"
						     "                                             FROM jsonb_array_elements(CASE WHEN jsonb_typeof(s.sats) = 'array'\n"
						     "                                                    THEN s.sats ELSE '[]'::jsonb END) e\n"
						     "                                            WHERE jsonb_typeof(e->'slips') = 'number')), 0) AS slips,\n"
						     "                              count(*) AS snapshots, COALESCE(sum(s.window_s), 0) AS seconds\n"
						     "                         FROM stream_sky s\n"
						     "                        WHERE s.mountpoint = b.mountpoint AND s.at > now() - interval '1 hour') k\n"
						     "                    WHERE b.bench = n.name) AS sky_1h,\n"
						     "                  json_build_object('spread_max_m', $1::float8, 'compare_every_s', $2::int,"
						     " 'sky_window_s', $3::int) AS rules"),
					 3, v, nullptr),
				    false);
		} else {
			json_scalar(c, mh_q(db, SQL_BENCHES(""), 0, nullptr, nullptr), false);
		}
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/benches/{name} */
void mh_h_bases_get_bench(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t nl;
	const char *name = mh_bases_path(c, "name", &nl);
	if (name && staff(c, &u)) {
		const char *v[1] = {name};
		if (memchr(name, 0, nl))
			mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
		else
			json_scalar(c, mh_q(db, SQL_BENCH_GET, 1, v, nullptr), true);
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/overview. Propre au hub C : avec ?unacked=true, la réponse ajoute « alerts_unacked »
 * (alertes ouvertes pas encore acquittées, par niveau), le compteur « en cours » de l'en-tête Vigie,
 * et « bases_comptees » (bases non archivées, sans les entrées absentes de la table des sources), le
 * nombre de bases de l'en-tête, le même que « bases_total » de GET /api/v1/bases-live ;
 * sans ce paramètre, la réponse est celle du hub Rust. Écart voulu : « qc_score_avg » ne compte pas
 * les bases muettes (aucune donnée depuis 5 minutes, score_base.h) ; le Rust gardait leur dernier
 * score. */
#define SQL_OVERVIEW(EN_PLUS)                                                                                         \
	"SELECT json_build_object(\n"                                                                                 \
	"            'bases', (SELECT json_object_agg(origin, n) FROM (SELECT origin, count(*) n FROM bases WHERE state <> 'archived' GROUP BY origin) a),\n" \
	"            'bases_by_state', (SELECT json_object_agg(state, n) FROM (SELECT state, count(*) n FROM bases GROUP BY state) s),\n" \
	"            'qc_monitored', (SELECT count(*) FROM bases WHERE (qc_enabled OR origin = 'local') AND state NOT IN ('archived', 'quarantine')),\n" \
	"            'qc_score_avg', (SELECT round(avg(health_score)) FROM bases WHERE (qc_enabled OR origin = 'local') AND last_qc_at > now() - interval '5 minutes'\n" \
	"                                AND last_seen_at > now() - interval '5 minutes'),\n" \
	"            'sessions_open', (SELECT json_object_agg(kind, n) FROM (SELECT kind, count(*) n FROM sessions WHERE ended_at IS NULL GROUP BY kind) k),\n" \
	"            'alerts_open', (SELECT json_object_agg(level, n) FROM (SELECT level, count(*) n FROM alerts WHERE resolved_at IS NULL GROUP BY level) l),\n" \
	"            'traffic_24h', (SELECT json_build_object('rx_bytes', COALESCE(sum(rx_bytes), 0), 'tx_bytes', COALESCE(sum(tx_bytes), 0))\n" \
	"                              FROM traffic WHERE minute > now() - interval '24 hours'),\n"               \
	"            'transforms', (SELECT count(*) FROM transform_rules WHERE enabled)" EN_PLUS "\n"                 \
	"         )"
void mh_h_core_overview(mh_ctx *c)
{
	mh_qfield q[] = {{.name = "unacked", .type = MH_Q_BOOL}};
	if (mh_query(c, q, 1) != 0)
		return;
	bool non_acq = q[0].present && q[0].b;
	mh_qfields_free(q, 1);
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		/* mh_q ne prend qu'une requête écrite en toutes lettres : deux appels. */
		if (non_acq) {
			/* Un propriétaire ne compte que les alertes de ses bases, comme dans /api/v1/alerts : le
			 * compteur de l'en-tête et la liste disent la même chose. */
			char id[24];
			snprintf(id, sizeof id, "%lld", (long long)u.id);
			const char *v[1] = {u.role == MH_ROLE_OWNER ? id : nullptr};
			json_scalar(c,
				    mh_q(db,
					 SQL_OVERVIEW(",\n            'alerts_unacked', (SELECT json_object_agg(level, n) FROM "
						      "(SELECT level, count(*) n FROM alerts WHERE resolved_at IS NULL AND "
						      "acked_at IS NULL AND ($1::bigint IS NULL OR mountpoint IN "
						      "(SELECT mountpoint FROM bases WHERE owner_id = $1)) GROUP BY level) l),\n"
						      "            'bases_comptees', (SELECT count(*) FROM bases WHERE state <> "
						      "'archived' AND NOT " MH_BA_SQL_ABSENTE("bases") ")"),
					 1, v, nullptr),
				    false);
		} else
			json_scalar(c, mh_q(db, SQL_OVERVIEW(""), 0, nullptr, nullptr), false);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}
