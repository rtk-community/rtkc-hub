/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Position calculée par la Station, PROPRE AU HUB C (contrat
 * docs/contrat-api/24-position-calculee.md).
 *
 *   POST /api/v1/station/computed-position       Station (reference:declare) : envoi → 201
 *   GET  /api/v1/station/computed-position       Station (status:read) : contrôle du dernier « applied »
 *   GET  /api/v1/bases/{mp}/computed-positions   équipe, ou propriétaire de la base : 20 derniers
 *
 * Le hub n'adopte rien et ne corrige rien : il compare la position envoyée au vecteur que ses
 * lignes de base RTK mesurent avec les voisines (base_rtk). Une seule alerte par mouvement : la clé
 * « watch:moved:<montage> » de la surveillance, niveau « warning », sans toucher à l'état de la base.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "demande_moyenne.h"
#include "json.h"
#include "leve_outils.h"
#include "log.h"
#include "outils_routes.h"
#include "position_calculee.h"
#include "ppp.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_position_calculee.h"
#include "rtk_db.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

#define PC_UTC(x) "to_char(" x " AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')"

static const unsigned T_TX[2] = {MH_OID_TEXT, MH_OID_TEXT};

static mh_pc_seuils seuils(const mh_config *cfg)
{
	json_t *v = cfg->seuils_surveillance ? json_load_file(cfg->seuils_surveillance, JSON_REJECT_DUPLICATES, nullptr)
					     : nullptr;
	mh_pc_seuils s = mh_pc_seuils_lire(v);
	json_decref(v);
	return s;
}

static double reel(const PGresult *r, int l, int c)
{
	return strtod(PQgetvalue(r, l, c), nullptr);
}

/* ------------------------------------------------------------------ alerte */

static void cle_deplacement(const char *mp, char cle[160])
{
	snprintf(cle, 160, "watch:moved:%s", mp);
}

/* Ouvre l'alerte de déplacement, sauf si la surveillance l'a déjà ouverte ou si un changement
 * déclaré la remplace. */
static void signaler(mh_db *db, const char *mp, const char *message)
{
	char cle[160], declare[160];
	cle_deplacement(mp, cle);
	snprintf(declare, sizeof declare, "watch:declared:%s", mp);
	const char *v[2] = {cle, declare};
	PGresult *r = mh_qt(db, "SELECT 1 FROM alerts WHERE key IN ($1, $2) AND resolved_at IS NULL", 2, v, nullptr, T_TX);
	if (mh_db_ok(r) && PQntuples(r) == 0)
		(void)!mh_alert_raise_mp(db, cle, "warning", "station", mp, message);
	PQclear(r);
}

/* Clôt l'alerte seulement si c'est la Station qui l'avait ouverte. */
static void lever(mh_db *db, const char *mp)
{
	char cle[160];
	cle_deplacement(mp, cle);
	const char *v[1] = {cle};
	PGresult *r = mh_qt(db, "SELECT 1 FROM alerts WHERE key = $1 AND source = 'station' AND resolved_at IS NULL", 1, v,
			    nullptr, T_TX);
	if (mh_db_ok(r) && PQntuples(r) == 1)
		(void)!mh_alert_resolve(db, cle);
	PQclear(r);
}

/* ------------------------------------------------------------------ contrôle */

typedef struct {
	const char *etat;   /* nullptr : rester en attente */
	const char *raison; /* avec « not_checkable » */
	int voisines;
	double plan, haut;
} mh_pc_controle;

/* Voisines de la base $1 : distance, position déclarée, doute, et vecteur mesuré base − voisine
 * (médiane des solutions fixées de la fenêtre du réseau, 3 au moins), dans les deux sens. */
#define SQL_VOISINES                                                                                          \
	"WITH l AS (SELECT CASE WHEN mountpoint = $1 THEN reference ELSE mountpoint END AS v, min(baseline_km) AS km" \
	"             FROM base_rtk_links WHERE (mountpoint = $1 OR reference = $1) AND mountpoint <> reference"    \
	"            GROUP BY 1),"                                                                             \
	" s AS (SELECT CASE WHEN mountpoint = $1 THEN reference ELSE mountpoint END AS v,"                       \
	"              CASE WHEN mountpoint = $1 THEN x - ref_x ELSE ref_x - x END AS dx,"                      \
	"              CASE WHEN mountpoint = $1 THEN y - ref_y ELSE ref_y - y END AS dy,"                      \
	"              CASE WHEN mountpoint = $1 THEN z - ref_z ELSE ref_z - z END AS dz"                       \
	"         FROM base_rtk WHERE (mountpoint = $1 OR reference = $1) AND at > now() - make_interval(mins => $2)" \
	"          AND fixed AND sigma_u < 0.03 AND x IS NOT NULL AND ref_x IS NOT NULL),"                     \
	" m AS (SELECT v, percentile_cont(0.5) WITHIN GROUP (ORDER BY dx) AS dx,"                               \
	"              percentile_cont(0.5) WITHIN GROUP (ORDER BY dy) AS dy,"                                 \
	"              percentile_cont(0.5) WITHIN GROUP (ORDER BY dz) AS dz"                                  \
	"         FROM s GROUP BY v HAVING count(*) >= 3)"                                                      \
	" SELECT l.km, b.ref_x, b.ref_y, b.ref_z, b.ref_frame,"                                                \
	"        b.state <> 'active' OR COALESCE(n.verdict, 'stable') <> 'stable'"                              \
	"        OR EXISTS (SELECT 1 FROM alerts a WHERE a.key = 'watch:moved:' || l.v AND a.resolved_at IS NULL)," \
	"        m.dx, m.dy, m.dz"                                                                              \
	"   FROM l JOIN bases b ON b.mountpoint = l.v LEFT JOIN base_network n ON n.mountpoint = l.v"           \
	"   LEFT JOIN m ON m.v = l.v ORDER BY l.km NULLS LAST, l.v LIMIT 32"

static bool repere_converti(const char *f)
{
	return !f || !strncmp(f, "ITRF", 4) || !strncmp(f, "ETRF", 4) || !strncmp(f, "IGS", 3);
}

/* Compare la position `pc` (repère `repere`) aux voisines de `mp`. 0, ou -1 si la base de données
 * échoue. `vieux` : envoi de plus de 24 h, qui n'attend plus de mesure. */
static int comparer(mh_db *db, const char *mp, const double pc[3], const char *repere, bool vieux,
		    const mh_pc_seuils *s, mh_pc_controle *out)
{
	char fenetre[16];
	snprintf(fenetre, sizeof fenetre, "%d", MH_RTK_NETWORK_WINDOW_MIN);
	const char *v[2] = {mp, fenetre};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT4};
	PGresult *r = mh_qt(db, SQL_VOISINES, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int64_t secondes;
	int32_t nanos;
	mh_now_utc(&secondes, &nanos);
	ge_epoch instant = ge_epoch_from_unix_utc((double)secondes, nullptr);
	ge_ref_frame reseau = mh_ppp_frame(nullptr);
	double ici[3];
	mh_ppp_change_frame(pc, mh_ppp_frame(repere), reseau, instant, ici);
	double plan[MH_PC_VOISINES_MAX], haut[MH_PC_VOISINES_MAX];
	size_t n = 0, proches = 0, sures = 0, illisibles = 0;
	int total = PQntuples(r);
	for (int i = 0; i < total; i++) {
		if (!PQgetisnull(r, i, 0) && reel(r, i, 0) > s->jusqu_a_km)
			continue;
		proches++;
		if (!strcmp(PQgetvalue(r, i, 5), "t") || PQgetisnull(r, i, 1) || PQgetisnull(r, i, 2) ||
		    PQgetisnull(r, i, 3))
			continue;
		const char *f = PQgetisnull(r, i, 4) ? nullptr : PQgetvalue(r, i, 4);
		if (!repere_converti(f)) {
			illisibles++;
			continue;
		}
		sures++;
		if (PQgetisnull(r, i, 6) || n >= MH_PC_VOISINES_MAX)
			continue;
		double p[3] = {reel(r, i, 1), reel(r, i, 2), reel(r, i, 3)}, voisine[3], vue[3], d[3];
		mh_ppp_change_frame(p, mh_ppp_frame(f), reseau, instant, voisine);
		for (int k = 0; k < 3; k++)
			vue[k] = voisine[k] + reel(r, i, 6 + k);
		mh_ppp_offset_enu(ici, vue, d);
		plan[n] = hypot(d[0], d[1]);
		haut[n] = d[2];
		n++;
	}
	PQclear(r);
	*out = (mh_pc_controle){0};
	if (total == 0) {
		out->etat = "not_checkable";
		out->raison = "no_neighbour";
	} else if (proches == 0) {
		out->etat = "not_checkable";
		out->raison = "too_far";
	} else if (sures == 0) {
		out->etat = "not_checkable";
		out->raison = illisibles ? "frame_unsupported" : "neighbour_unverified";
	} else if (n == 0) {
		if (vieux) {
			out->etat = "not_checkable";
			out->raison = "no_neighbour";
		}
	} else {
		mh_pc_verdict j = mh_pc_juger(s, plan, haut, n, &out->plan, &out->haut);
		out->etat = j == MH_PC_ACCORD ? "agrees" : j == MH_PC_DESACCORD ? "disagrees" : "measured";
		out->voisines = (int)n;
	}
	return 0;
}

/* Les envois « applied » en attente depuis 10 minutes au moins (`mp` : d'une seule base). */
static int controler(mh_db *db, const mh_config *cfg, const char *mp)
{
	const char *v[1] = {mp};
	PGresult *r = mh_qt(db,
			    "SELECT p.id, p.mountpoint, p.data->'ecef_m'->>0, p.data->'ecef_m'->>1, p.data->'ecef_m'->>2,"
			    " p.data->>'ref_frame', p.received_at < now() - interval '24 hours',"
			    " (SELECT sqrt((q.x - (p.data->'ecef_m'->>0)::float8) ^ 2 + (q.y - (p.data->'ecef_m'->>1)::float8) ^ 2"
			    "              + (q.z - (p.data->'ecef_m'->>2)::float8) ^ 2) > 0.01"
			    "    FROM base_positions q WHERE q.mountpoint = p.mountpoint AND q.source = 'rtcm1005'"
			    "   ORDER BY q.at DESC, q.id DESC LIMIT 1)"
			    " FROM station_computed_positions p"
			    " WHERE p.check_state = 'pending' AND p.received_at <= now() - interval '10 minutes'"
			    "   AND ($1::text IS NULL OR p.mountpoint = $1) ORDER BY p.id LIMIT 50",
			    1, v, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	mh_pc_seuils s = seuils(cfg);
	int rc = 0;
	for (int i = 0; i < PQntuples(r) && rc == 0; i++) {
		const char *id = PQgetvalue(r, i, 0), *base = PQgetvalue(r, i, 1);
		mh_pc_controle c = {0};
		if (!PQgetisnull(r, i, 7) && !strcmp(PQgetvalue(r, i, 7), "t")) {
			c.etat = "reference_mismatch";
		} else {
			double pc[3] = {reel(r, i, 2), reel(r, i, 3), reel(r, i, 4)};
			if (comparer(db, base, pc, PQgetvalue(r, i, 5), !strcmp(PQgetvalue(r, i, 6), "t"), &s, &c) != 0) {
				rc = -1;
				break;
			}
		}
		if (!c.etat)
			continue;
		char nb[16], plan[40], haut[40];
		snprintf(nb, sizeof nb, "%d", c.voisines);
		mh_f64s(c.plan, plan);
		mh_f64s(c.haut, haut);
		bool mesure = c.voisines > 0;
		const char *u[6] = {id, c.etat, c.raison, mesure ? nb : nullptr, mesure ? plan : nullptr, mesure ? haut : nullptr};
		static const unsigned tu[6] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT4, MH_OID_FLOAT8, MH_OID_FLOAT8};
		PGresult *w = mh_qt(db,
				    "UPDATE station_computed_positions SET check_state = $2, check_reason = $3, neighbours_used = $4,"
				    " horizontal_m = $5, up_m = $6, checked_at = now() WHERE id = $1 AND check_state = 'pending'",
				    6, u, nullptr, tu);
		bool ok = mh_db_ok(w);
		PQclear(w);
		if (!ok) {
			rc = -1;
			break;
		}
		if (!strcmp(c.etat, "disagrees")) {
			char m[320];
			snprintf(m, sizeof m,
				 "calcul de la Station de %s : la position envoyée est à %.0f mm à plat et %.0f mm en hauteur de"
				 " ce que les bases voisines mesurent : vérifier l'antenne et la position déclarée",
				 base, c.plan * 1000.0, fabs(c.haut) * 1000.0);
			signaler(db, base, m);
		} else if (!strcmp(c.etat, "agrees")) {
			lever(db, base);
		}
	}
	PQclear(r);
	return rc;
}

int mh_pc_tour(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	char jours[16];
	snprintf(jours, sizeof jours, "%d", MH_PC_JOURS_GARDES);
	const char *v[1] = {jours};
	static const unsigned t[1] = {MH_OID_INT4};
	PGresult *r = mh_qt(db,
			    "DELETE FROM station_computed_positions WHERE received_at < now() - make_interval(days => $1)", 1,
			    v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok || controler(db, cfg, nullptr) != 0) {
		snprintf(err, el, "positions calculées par les Stations : base de données");
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ routes de la Station */

/* Enveloppe des stations + `m` (pris) ; nullptr si la réponse d'erreur est écrite. */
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

static void accepter(mh_ctx *c, mh_db *db, const char *mp, bool rejoue)
{
	json_t *rep = enveloppe(c, db, mp, json_pack("{s:b, s:s}", "accepted", 1, "check", "pending"));
	if (!rep)
		return;
	if (rejoue)
		mh_resp_header(&c->resp, "idempotent-replayed", "true");
	mh_station_reply(c, 201, rep);
}

/* Suite de la surveillance d'une Station, quand son seuil est éprouvé. */
static void suivre_serie(mh_ctx *c, mh_db *db, const char *mp, const json_t *v)
{
	const json_t *serie = json_object_get(v, "series");
	const char *etat = json_string_value(json_object_get(serie, "state"));
	if (!etat || !seuils(&c->app->cfg).mouvement_eprouve)
		return;
	if (!strcmp(etat, "moved_suspected")) {
		char m[200];
		snprintf(m, sizeof m,
			 "calcul de la Station de %s : déplacement possible de l'antenne sur %lld jours, à vérifier", mp,
			 (long long)json_integer_value(json_object_get(serie, "days")));
		signaler(db, mp, m);
	} else if (!strcmp(etat, "stable")) {
		lever(db, mp);
	}
}

/* POST /api/v1/station/computed-position (Station, portée reference:declare) */
void mh_h_c_seul_station_position_calculee(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_station s;
	json_t *v = nullptr;
	char *corps = nullptr;
	bool tx = false;
	if (mh_station_auth(c, db, &s) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	if (!mh_station_require(c, &s, "reference:declare"))
		goto fin;
	char cle[37];
	const mh_slice *k = mh_header_str(c, "idempotency-key");
	if (!k || !mh_uuid_parse(k->p, k->n, cle)) {
		mh_station_error(c, 400, "idempotency_key_invalid", "en-tête Idempotency-Key (UUID) obligatoire", -1);
		goto fin;
	}
	char champ[65];
	mh_pc_err e = mh_pc_lire(c->body, c->body_len, s.mountpoint, &v, champ);
	if (e != MH_PC_OK) {
		char m[160];
		if (champ[0] && (e == MH_PC_E_CHAMPS || e == MH_PC_E_VALEUR))
			snprintf(m, sizeof m, "champ %s : %s", champ,
				 e == MH_PC_E_CHAMPS ? "inconnu ou absent" : "valeur refusée");
		else
			snprintf(m, sizeof m, "%s",
				 e == MH_PC_E_TROP_GROS	 ? "corps de 16 Kio au plus"
				 : e == MH_PC_E_IDENTITE ? "le point de montage du corps n'est pas celui du jeton"
				 : e == MH_PC_E_JSON	 ? "corps JSON invalide (objet attendu, sans clé en double)"
							 : "corps refusé");
		mh_station_error(c, mh_pc_statut(e), mh_pc_code(e), m, -1);
		goto fin;
	}
	corps = json_dumps(v, JSON_COMPACT | JSON_SORT_KEYS);
	if (!corps) {
		mh_station_error(c, 500, "internal", "mémoire", -1);
		goto fin;
	}
	char empreinte[65];
	mh_sha256_hex(c->body, c->body_len, empreinte);
	if (mh_db_begin(db) != 0) {
		mh_station_error(c, 503, "unavailable", "BEGIN refusé", -1);
		goto fin;
	}
	tx = true;
	const char *v1[1] = {s.mountpoint};
	/* Un envoi à la fois par base : la clé, le calcul et le débit se lisent sous ce verrou. */
	PGresult *r = mh_qt(db, "SELECT pg_advisory_xact_lock(hashtext('computed-position:' || $1))", 1, v1, nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	PQclear(r);
	r = mh_qt(db, "SELECT 1 FROM bases WHERE mountpoint = $1 AND state <> 'archived'", 1, v1, nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	bool connue = PQntuples(r) == 1;
	PQclear(r);
	if (!connue) {
		mh_station_error(c, 404, "base_unknown", "base inconnue ou archivée", -1);
		goto fin;
	}
	const char *v2[2] = {s.mountpoint, cle};
	r = mh_qt(db, "SELECT body_sha256 FROM station_computed_positions WHERE mountpoint = $1 AND idem_key = $2", 2, v2,
		  nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	if (PQntuples(r) == 1) {
		bool meme = !strcmp(PQgetvalue(r, 0, 0), empreinte);
		PQclear(r);
		if (meme)
			accepter(c, db, s.mountpoint, true);
		else
			mh_station_error(c, 422, "idempotency_key_reused", "clé déjà utilisée pour un autre envoi", -1);
		goto fin;
	}
	PQclear(r);
	const char *vc[2] = {s.mountpoint, json_string_value(json_object_get(v, "computation_id"))};
	r = mh_qt(db, "SELECT 1 FROM station_computed_positions WHERE mountpoint = $1 AND computation_id = $2", 2, vc,
		  nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	bool connu = PQntuples(r) == 1;
	PQclear(r);
	if (connu) {
		accepter(c, db, s.mountpoint, false);
		goto fin;
	}
	r = mh_qt(db,
		  "SELECT count(*), COALESCE(ceil(EXTRACT(EPOCH FROM min(received_at) + interval '1 day' - now()))::bigint, 1)"
		  " FROM station_computed_positions WHERE mountpoint = $1 AND received_at > now() - interval '1 day'",
		  1, v1, nullptr, T_TX);
	if (!mh_db_ok(r))
		goto panne;
	int64_t envois = mh_db_i64(r, 0, 0), attente = mh_db_i64(r, 0, 1);
	PQclear(r);
	if (envois >= MH_PC_PAR_JOUR) {
		mh_station_error(c, 429, "rate_limited", "6 envois de position par jour au plus pour cette base",
				 (long)(attente > 0 ? attente : 1));
		goto fin;
	}
	const char *vi[6] = {s.mountpoint, cle, empreinte, vc[1], json_string_value(json_object_get(v, "kind")), corps};
	static const unsigned ti[6] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	r = mh_qt(db,
		  "INSERT INTO station_computed_positions (mountpoint, idem_key, body_sha256, computation_id, kind, data,"
		  " check_state) VALUES ($1, $2, $3, $4, $5, $6, CASE WHEN $5 = 'applied' THEN 'pending' END)",
		  6, vi, nullptr, ti);
	if (!mh_db_ok(r))
		goto panne;
	PQclear(r);
	if (mh_db_commit(db) != 0) {
		tx = false;
		mh_station_error(c, 503, "unavailable", "COMMIT refusé", -1);
		goto fin;
	}
	tx = false;
	suivre_serie(c, db, s.mountpoint, v);
	accepter(c, db, s.mountpoint, false);
	goto fin;
panne:
	mh_db_rollback(db);
	tx = false;
	mh_station_unavailable(c, r);
fin:
	if (tx)
		mh_db_rollback(db);
	free(corps);
	json_decref(v);
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/station/computed-position (Station, portée status:read) : aucune coordonnée. */
void mh_h_c_seul_station_position_calculee_lire(mh_ctx *c)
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
	if (controler(db, &c->app->cfg, s.mountpoint) != 0) {
		mh_station_error(c, 503, "unavailable", "contrôle impossible pour l'instant", -1);
		goto fin;
	}
	const char *v1[1] = {s.mountpoint};
	PGresult *r = mh_qt(db,
			    "SELECT json_build_object('computation_id', computation_id, 'check', check_state, 'reason', check_reason,"
			    " 'neighbours_used', neighbours_used, 'horizontal_m', horizontal_m, 'up_m', up_m,"
			    " 'checked_at_utc', " PC_UTC("checked_at") ")"
			    " FROM station_computed_positions WHERE mountpoint = $1 AND kind = 'applied'"
			    " ORDER BY received_at DESC, id DESC LIMIT 1",
			    1, v1, nullptr, T_TX);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto fin;
	}
	json_t *m = PQntuples(r) ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : json_pack("{s:n}", "check");
	PQclear(r);
	json_t *rep = enveloppe(c, db, s.mountpoint, m);
	if (rep)
		mh_station_reply(c, 200, rep);
fin:
	mh_station_free(&s);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/computed-positions (équipe, ou propriétaire de la base) */
void mh_h_c_seul_bases_positions_calculees(mh_ctx *c)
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
	/* Mêmes lecteurs que les demandes de nouvelle moyenne de la base. */
	if (!mh_dm_peut_lire(u.role, u.agent, proprio)) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (!connue) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (controler(db, &c->app->cfg, mp) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "contrôle impossible", 0);
		goto done;
	}
	const char *vl[2] = {mp, seuils(&c->app->cfg).mouvement_eprouve ? "true" : "false"};
	static const unsigned tl[2] = {MH_OID_TEXT, MH_OID_TEXT};
	mh_json_reply(c, mh_qt(db,
			       "SELECT json_build_object('mountpoint', $1::text, 'items', COALESCE((SELECT json_agg(x.j ORDER BY x.at DESC, x.id DESC)"
			       " FROM (SELECT json_build_object('received_at_utc', " PC_UTC("received_at") ", 'kind', kind,"
			       " 'observed_day', data->>'observed_day', 'duration_h', data->'duration_h', 'verdict', data->>'verdict',"
			       " 'reasons', data->'reasons', 'pride', data->'pride'->>'status', 'from_broadcast', data->'from_broadcast',"
			       " 'series', data->'series', 'check', check_state, 'reason', check_reason,"
			       " 'neighbours_used', neighbours_used, 'horizontal_m', horizontal_m, 'up_m', up_m, 'movement_proven', $2::boolean) AS j,"
			       " received_at AS at, id FROM station_computed_positions WHERE mountpoint = $1"
			       " ORDER BY received_at DESC, id DESC LIMIT 20) x), '[]'::json))",
			       2, vl, nullptr, tl));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
