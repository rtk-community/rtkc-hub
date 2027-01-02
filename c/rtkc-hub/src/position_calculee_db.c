/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Position calculée par la Station (contrat 24), côté base de données, sans route HTTP : contrôle
 * par les voisines, alerte, purge. Lié au hub (lecture) et à mh-poller (tâche de la minute).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "leve_outils.h"
#include "outils_routes.h" /* types des paramètres SQL (constantes seules) */
#include "position_calculee.h"
#include "position_calculee_db.h"
#include "ppp.h"
#include "rtk_db.h"
#include "station.h"

#include "mh_common.h"

static const unsigned T_TX[2] = {MH_OID_TEXT, MH_OID_TEXT};

mh_pc_seuils mh_pc_seuils_de(const mh_config *cfg)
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

/* Ouvre l'alerte de déplacement, sauf si la surveillance l'a déjà ouverte ou si un changement
 * déclaré la remplace. */
void mh_pc_signaler(mh_db *db, const char *mp, const char *message)
{
	char cle[160], declare[160];
	/* Clé écrite ici : tools/essai_interne_cas.py la lit à l'endroit qui ouvre l'alerte. */
	snprintf(cle, sizeof cle, "watch:moved:%s", mp);
	snprintf(declare, sizeof declare, "watch:declared:%s", mp);
	const char *v[2] = {cle, declare};
	PGresult *r = mh_qt(db, "SELECT 1 FROM alerts WHERE key IN ($1, $2) AND resolved_at IS NULL", 2, v, nullptr, T_TX);
	if (mh_db_ok(r) && PQntuples(r) == 0)
		/* Même famille que la surveillance du réseau ; « data » dit que la Station l'a ouverte. */
		(void)!mh_alert_raise_data(db, cle, "warning", "surveillance", mp, message, "{\"origine\":\"station\"}");
	PQclear(r);
}

/* Clôt l'alerte seulement si c'est la Station qui l'avait ouverte. */
void mh_pc_lever(mh_db *db, const char *mp)
{
	char cle[160];
	snprintf(cle, sizeof cle, "watch:moved:%s", mp);
	const char *v[1] = {cle};
	PGresult *r = mh_qt(db, "SELECT 1 FROM alerts WHERE key = $1 AND data->>'origine' = 'station' AND resolved_at IS NULL", 1, v,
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
	ge_epoch instant = ge_epoch_from_unix_utc((double)time(nullptr), nullptr);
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
int mh_pc_controler(mh_db *db, const mh_config *cfg, const char *mp)
{
	char borne[16];
	snprintf(borne, sizeof borne, "%d", MH_PC_PAR_TOUR);
	const char *v[2] = {mp, borne};
	static const unsigned tv[2] = {MH_OID_TEXT, MH_OID_INT4};
	PGresult *r = mh_qt(db,
			    "SELECT p.id, p.mountpoint, p.data->'ecef_m'->>0, p.data->'ecef_m'->>1, p.data->'ecef_m'->>2,"
			    " p.data->>'ref_frame', p.received_at < now() - interval '24 hours',"
			    " (SELECT sqrt((q.x - (p.data->'ecef_m'->>0)::float8) ^ 2 + (q.y - (p.data->'ecef_m'->>1)::float8) ^ 2"
			    "              + (q.z - (p.data->'ecef_m'->>2)::float8) ^ 2) > 0.01"
			    "    FROM base_positions q WHERE q.mountpoint = p.mountpoint AND q.source = 'rtcm1005'"
			    "   ORDER BY q.at DESC, q.id DESC LIMIT 1),"
			    " b.ref_point, b.receiver->>'antenna'"
			    " FROM station_computed_positions p JOIN bases b ON b.mountpoint = p.mountpoint"
			    " WHERE p.check_state = 'pending' AND p.received_at <= now() - interval '10 minutes'"
			    "   AND ($1::text IS NULL OR p.mountpoint = $1) ORDER BY p.tried_at NULLS FIRST, p.id LIMIT $2",
			    2, v, nullptr, tv);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	mh_pc_seuils s = mh_pc_seuils_de(cfg);
	int rc = 0;
	for (int i = 0; i < PQntuples(r) && rc == 0; i++) {
		const char *id = PQgetvalue(r, i, 0), *base = PQgetvalue(r, i, 1);
		mh_pc_controle c = {0};
		if (!PQgetisnull(r, i, 7) && !strcmp(PQgetvalue(r, i, 7), "t")) {
			c.etat = "reference_mismatch";
		} else {
			double pc[3] = {reel(r, i, 2), reel(r, i, 3), reel(r, i, 4)};
			const char *point = PQgetisnull(r, i, 8) ? nullptr : PQgetvalue(r, i, 8);
			const char *annonce = PQgetisnull(r, i, 9) ? nullptr : PQgetvalue(r, i, 9);
			if (mh_ppp_ref_point_of(point, annonce) != MH_RP_ARP) {
				c.etat = "not_checkable";
				c.raison = "frame_unsupported";
			} else if (comparer(db, base, pc, PQgetvalue(r, i, 5), !strcmp(PQgetvalue(r, i, 6), "t"), &s, &c) != 0) {
				rc = -1;
				break;
			}
		}
		if (!c.etat) {
			/* Pas encore de mesure : il repasse après ceux qui n'ont pas été essayés. */
			const char *vi[1] = {id};
			static const unsigned ti[1] = {MH_OID_INT8};
			PGresult *w = mh_qt(db, "UPDATE station_computed_positions SET tried_at = now() WHERE id = $1", 1, vi,
					    nullptr, ti);
			bool ok = mh_db_ok(w);
			PQclear(w);
			if (!ok)
				rc = -1;
			continue;
		}
		char nb[16], plan[40], haut[40];
		snprintf(nb, sizeof nb, "%d", c.voisines);
		snprintf(plan, sizeof plan, "%.17g", c.plan);
		snprintf(haut, sizeof haut, "%.17g", c.haut);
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
			mh_pc_signaler(db, base, m);
		} else if (!strcmp(c.etat, "agrees")) {
			mh_pc_lever(db, base);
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
	if (!ok || mh_pc_controler(db, cfg, nullptr) != 0) {
		snprintf(err, el, "positions calculées par les Stations : base de données");
		return -1;
	}
	return 0;
}

