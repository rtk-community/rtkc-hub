/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Ce que l'IA interne lit dans la base de données : voir interne_lecture.h. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "interne_lecture.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"

#include "mh_common.h"

/* Ce qui est lu au plus. Au-delà, la page dit combien d'alertes n'ont pas été lues. */
#define LUES_AUTRES "5000"
#define LUES_SECURITE "20000"
#define LUES_FERMEES "2000"
/* Le caster est relu toutes les 5 s (mh-poller) : vue depuis moins longtemps que cela, une base est branchée. */
enum { BRANCHEE_S = 30 };
/* Au-delà, le programme qui relit le caster est arrêté : personne ne sait plus quelles bases sont branchées. */
enum { RELEVE_S = 600 };

/* Une heure à venir (horloge reculée) compte pour maintenant. (GREATEST de PostgreSQL ne sert pas : il ignore
 * NULL.) */
int64_t mh_interne_age(const PGresult *r, int i, int col)
{
	int64_t s = mh_db_i64(r, i, col);
	return PQgetisnull(r, i, col) ? MH_ITN_ABSENT : s > 0 ? s : 0;
}

/* L'erreur va au journal tout de suite : après le ROLLBACK, elle est perdue. */
bool mh_interne_lue(const PGresult *r, const char *quoi)
{
	if (mh_db_ok(r))
		return true;
	mh_warn("page « À faire », %s : %s", quoi, r ? PQresultErrorMessage(r) : "base injoignable");
	return false;
}

/* Vers où arrondir, pour qu'un seuil soit franchi ici comme dans la surveillance, qui compare des nombres à virgule :
 * « au moins 1 % » vers le bas, « plus de 5 cm » en s'éloignant de zéro. */
typedef enum { PROCHE, BAS, LOIN } arrondi;

/* Nombre d'une cellule, multiplié et arrondi ; rien si elle est absente, ou n'en est pas un. */
static mh_interne_nombre nombre(const PGresult *r, int i, int col, double fois, arrondi vers)
{
	const char *s = PQgetvalue(r, i, col);
	char *fin;
	if (PQgetisnull(r, i, col) || !*s)
		return (mh_interne_nombre){0};
	double v = strtod(s, &fin) * fois;
	if (*fin || !(fabs(v) < 1e15))
		return (mh_interne_nombre){0};
	if (vers == BAS)
		v = floor(v + 1e-6);
	else if (vers == LOIN)
		v = copysign(ceil(fabs(v) - 1e-6), v);
	return (mh_interne_nombre){true, llround(v)};
}

static mh_interne_nombre depuis(const PGresult *r, int i, int col)
{
	int64_t s = mh_interne_age(r, i, col);
	return s == MH_ITN_ABSENT ? (mh_interne_nombre){0} : (mh_interne_nombre){true, s};
}

static mh_interne_trois trois(const PGresult *r, int i, int col)
{
	return PQgetisnull(r, i, col) ? MH_ITN_INCONNU : mh_db_bool(r, i, col) ? MH_ITN_OUI : MH_ITN_NON;
}

enum {
	F_SUIVIES, F_ALERTES, F_SURVEILLANCE, F_SURVEILLANCE_S, F_MACHINE_S, F_CALCULE, F_VUE, F_QC, F_SYNCHRO, F_DECALAGE, F_SSR, F_RELAYEES
};
enum { A_ID, A_CLE, A_NIVEAU, A_BASE, A_MESSAGE, A_DONNEES, A_OUVERTE, A_FERMEE, A_VUE };
enum {
	B_NOM, B_IDENT, B_PROPRIO, B_ETAT, B_VUE, B_QUALITE, B_N, B_DH, B_DU, B_PART, B_CONNEXIONS, B_LATENCE, B_LATENCE_24H,
	B_CRC, B_TROUS, B_SATS, B_SATS_24H, B_1005, B_RECEPTION, B_RECUES, B_RECEPTION_S, B_DECALAGE, B_TELEMETRIE, B_OCTET,
	B_MARCHE, B_SORTIE, B_CRC_MONTE, B_CONTACT, B_CHANGEE, B_COUPURE_DE, B_COUPURE_A, B_RELAYEE,
	B_RECEPTION_DURE, B_PREMIERE
};

static bool lire_faits(mh_db *db, mh_interne_lecture *l)
{
	const char *v[1] = {l->owner};
	static const unsigned t[1] = {MH_OID_INT8};
	l->faits = mh_qt(db,
			 "SELECT (SELECT count(*) FROM bases WHERE state IN ('active', 'degraded', 'quarantine')),\n"
			 "       (SELECT count(*) FROM alerts WHERE resolved_at IS NULL\n"
			 "           AND ($1::bigint IS NULL OR mountpoint IN (SELECT mountpoint FROM bases WHERE owner_id = $1))),\n"
			 "       (SELECT enabled FROM watch_config WHERE id = 1),\n"
			 "       (SELECT floor(extract(epoch FROM now() - max(updated_at)))::bigint FROM base_watch),\n"
			 "       (SELECT floor(extract(epoch FROM now() - updated_at))::bigint FROM host_state\n"
			 "         WHERE id = 1 AND inventory <> '{}'::jsonb),\n"
			 "       to_char(now() AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),\n"
			 "       (SELECT floor(extract(epoch FROM now() - (max(last_seen_at) FILTER (WHERE last_seen_at <= now() + interval '1 minute'))))::bigint FROM bases),\n"
			 "       (SELECT floor(extract(epoch FROM now() - max(fin)))::bigint FROM vigie_dernier WHERE (b->>'recues')::int > 0),\n"
			 "       (SELECT CASE WHEN jsonb_typeof(data#>'{clock,synchronized}') = 'boolean'\n"
			 "               THEN (data#>>'{clock,synchronized}')::boolean END FROM host_metrics\n"
			 "         WHERE at > now() - interval '10 minutes' ORDER BY at DESC LIMIT 1),\n"
			 "       (SELECT CASE WHEN count(*) >= 3 THEN vigie_horloge_decalee() END FROM vigie_dernier\n"
			 "         WHERE fin BETWEEN now() - interval '25 seconds' AND now() + interval '1 second'\n"
			 "           AND (b->>'recues')::int > 0 AND b->>'decalage_ms' IS NOT NULL),\n"
			 "       COALESCE((SELECT enabled OR ginan_enabled FROM ssr_config WHERE id = 1), false)\n"
			 "         OR EXISTS (SELECT 1 FROM ssr_sources WHERE enabled),\n"
			 "       (SELECT count(*) FROM bases WHERE state IN ('active', 'degraded', 'quarantine') AND origin <> 'local')",
			 1, v, nullptr, t);
	if (!mh_interne_lue(l->faits, "état du hub") || PQntuples(l->faits) != 1)
		return false;
	const PGresult *r = l->faits;
	l->hub = (mh_interne_hub){.bases_suivies = (uint32_t)mh_db_i64(r, 0, F_SUIVIES),
				  .demarre_s = l->demarre_s,
				  .relayees = (uint32_t)mh_db_i64(r, 0, F_RELAYEES)};
	l->alertes_ouvertes = mh_db_i64(r, 0, F_ALERTES);
	l->calcule_le = PQgetvalue(r, 0, F_CALCULE);
	l->surveillance_s = mh_interne_age(r, 0, F_SURVEILLANCE_S);
	l->machine_s = mh_interne_age(r, 0, F_MACHINE_S);
	l->mh = (mh_interne_mesures_hub){.qc_s = depuis(r, 0, F_QC),
					 .agent_s = depuis(r, 0, F_MACHINE_S),
					 .horloge_ok = trois(r, 0, F_SYNCHRO),
					 .decalage_commun = trois(r, 0, F_DECALAGE),
					 .surveillance = mh_db_bool(r, 0, F_SURVEILLANCE),
					 .ssr_suivi = mh_db_bool(r, 0, F_SSR)};
	return true;
}

static bool lire_alertes(mh_db *db, mh_interne_lecture *l)
{
	const char *v[2] = {l->owner, l->sans_securite ? "true" : "false"};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_BOOL};
	/* Les colonnes lourdes ne sont lues que si elles servent. Une alerte de sécurité : ni message, ni données. */
	l->ra = mh_qt(db,
		      "WITH mes AS MATERIALIZED (SELECT mountpoint FROM bases WHERE owner_id = $1),\n"
		      "a AS (\n"
		      "  (SELECT id, key, level, mountpoint, left(message, 1000) AS message, data, opened_at, resolved_at, acked_at, acked_by\n"
		      "     FROM alerts WHERE resolved_at IS NULL AND key NOT LIKE 'securite:%'\n"
		      "      AND ($1::bigint IS NULL OR mountpoint IN (SELECT mountpoint FROM mes))\n"
		      "    ORDER BY (level = 'critical') DESC, opened_at DESC, id DESC LIMIT " LUES_AUTRES ")\n"
		      "  UNION ALL\n"
		      "  (SELECT id, key, level, mountpoint, '', NULL::jsonb, opened_at, resolved_at, acked_at, acked_by\n"
		      "     FROM alerts WHERE resolved_at IS NULL AND key LIKE 'securite:%' AND NOT $2::boolean\n"
		      "      AND ($1::bigint IS NULL OR mountpoint IN (SELECT mountpoint FROM mes))\n"
		      "    ORDER BY (level = 'critical') DESC, opened_at DESC, id DESC LIMIT " LUES_SECURITE ")\n"
		      "  UNION ALL\n"
		      "  (SELECT id, key, level, mountpoint, '', data, opened_at, resolved_at, acked_at, acked_by\n"
		      "     FROM alerts WHERE resolved_at > now() - interval '24 hours' AND key NOT LIKE 'securite:%'\n"
		      "      AND ($1::bigint IS NULL OR mountpoint IN (SELECT mountpoint FROM mes))\n"
		      "    ORDER BY resolved_at DESC, id DESC LIMIT " LUES_FERMEES "))\n"
		      "SELECT a.id, a.key, a.level, COALESCE(a.mountpoint, ''), a.message,\n"
		      "       CASE WHEN (a.key LIKE 'fleet:%' OR a.key = 'bases:silence' OR a.key LIKE 'qc:duplicate:%') AND octet_length(a.data::text) <= 65536\n"
		      "            THEN a.data::text END,\n"
		      "       floor(extract(epoch FROM now() - a.opened_at))::bigint,\n"
		      "       floor(extract(epoch FROM now() - a.resolved_at))::bigint,\n"
		      "       floor(extract(epoch FROM now() - a.acked_at))::bigint, COALESCE(a.acked_by, ''),\n"
		      /* Comme mh_alerts_escalader (alertes_escalade_db.c) : le délai part de la dernière hausse, et une
		       * alerte devenue critique est à signaler de nouveau. */
		      "       floor(extract(epoch FROM now() - COALESCE(m.at, a.opened_at)))::bigint,\n"
		      "       floor(extract(epoch FROM now() - x.at))::bigint\n"
		      "  FROM a LEFT JOIN alert_level_rises m ON m.alert_id = a.id\n"
		      "  LEFT JOIN alert_escalations x ON x.alert_id = a.id AND (x.level = 'critical' OR a.level <> 'critical')",
		      2, v, nullptr, t);
	if (!mh_interne_lue(l->ra, "alertes"))
		return false;
	int n = PQntuples(l->ra);
	l->a = calloc((size_t)n + 1, sizeof *l->a);
	l->messages = calloc((size_t)n + 1, sizeof *l->messages);
	l->donnees = calloc((size_t)n + 1, sizeof *l->donnees);
	if (!l->a || !l->messages || !l->donnees)
		return false;
	l->n = (size_t)n;
	for (int i = 0; i < n; i++) {
		if (!PQgetisnull(l->ra, i, A_DONNEES))
			l->donnees[i] = mh_json_parse_serde(PQgetvalue(l->ra, i, A_DONNEES),
							    (size_t)PQgetlength(l->ra, i, A_DONNEES));
		l->messages[i] = PQgetvalue(l->ra, i, A_MESSAGE);
		l->a[i] = (mh_interne_alerte){.id = mh_db_i64(l->ra, i, A_ID),
					      .cle = PQgetvalue(l->ra, i, A_CLE),
					      .niveau = PQgetvalue(l->ra, i, A_NIVEAU),
					      .base = PQgetvalue(l->ra, i, A_BASE),
					      .ouverte_s = mh_interne_age(l->ra, i, A_OUVERTE),
					      .fermee_s = mh_interne_age(l->ra, i, A_FERMEE),
					      .vue = !PQgetisnull(l->ra, i, A_VUE),
					      .vue_s = mh_interne_age(l->ra, i, A_VUE),
					      .donnees = l->donnees[i]};
	}
	return true;
}

/* Branchée au caster ? Le relevé du caster est fait par mh-poller ; s'il est arrêté, personne ne sait. */
static mh_interne_trois branchee(const mh_interne_lecture *l, const mh_interne_base *b, bool caster_muet)
{
	int64_t derniere = mh_interne_age(l->faits, 0, F_VUE), surv = l->surveillance_s;
	if (b->vue_s >= 0 && b->vue_s < BRANCHEE_S)
		return MH_ITN_OUI;
	if (caster_muet)
		return MH_ITN_INCONNU;
	bool releve = (derniere >= 0 && derniere < RELEVE_S) || (surv >= 0 && surv < RELEVE_S) || !l->mh.surveillance ||
		      (l->demarre_s >= 0 && l->demarre_s < RELEVE_S);
	return releve ? MH_ITN_NON : MH_ITN_INCONNU;
}

static bool lire_bases(mh_db *db, mh_interne_lecture *l)
{
	const char *v[1] = {l->owner};
	static const unsigned t[1] = {MH_OID_INT8};
	/* Qualité et position : ce que la surveillance vient de juger (watch.c, mh_evidence_json). Réception et compte
	 * rendu : comme le trajet de la fiche (vigie_continuite, migration 0197). Coupure : la plus récente des alertes
	 * « muette » refermées depuis 24 h ; elle est tue si la Station a envoyé un compte rendu dans sa première moitié,
	 * car elle avait alors du courant et internet. Trop courte pour en contenir un à coup sûr : interne_causes.c
	 * (MH_ITN_COUPURE_COURTE_S). */
	l->rb = mh_qt(db,
		      "WITH changees AS MATERIALIZED (\n"
		      "  SELECT target, max(at) AS at FROM moderation_log WHERE at > now() - interval '24 hours'\n"
		      "     AND actor IN (SELECT id FROM users WHERE role IN ('admin', 'operator', 'owner')) GROUP BY target),\n"
		      "jetons AS MATERIALIZED (\n"
		      "  SELECT mountpoint, max(last_used_at) AS at FROM station_tokens WHERE revoked_at IS NULL\n"
		      "     AND (expires_at IS NULL OR expires_at > now()) GROUP BY mountpoint),\n"
		      "coupures AS MATERIALIZED (\n"
		      "  SELECT DISTINCT ON (mountpoint) mountpoint, opened_at - interval '60 seconds' AS de, resolved_at AS a FROM alerts\n"
		      "   WHERE resolved_at > now() - interval '24 hours' AND key LIKE 'base:silent:%' AND mountpoint IS NOT NULL\n"
		      "   ORDER BY mountpoint, resolved_at DESC)\n"
		      "SELECT b.mountpoint, left(COALESCE(b.identifier, ''), 300), COALESCE(b.owner_id, 0), b.state,\n"
		      "       floor(extract(epoch FROM now() - b.last_seen_at))::bigint, (b.qc_enabled OR b.origin = 'local'),\n"
		      "       w.evidence->>'ppp_n', w.evidence->>'ppp_dh_med', w.evidence->>'ppp_du_med', w.evidence->>'ppp_off_ratio',\n"
		      "       w.evidence->>'reconnects_1h', w.evidence->>'latency_ms', w.evidence->>'latency_ms_24h', w.evidence->>'crc_ratio',\n"
		      "       w.evidence->>'epoch_gap_ratio', w.evidence->>'sats', w.evidence->>'sats_24h', w.evidence->>'pos1005_dev_m',\n"
		      "       r.etat, r.b->>'recues', floor(extract(epoch FROM now() - r.fin))::bigint, r.b->>'decalage_ms',\n"
		      "       floor(extract(epoch FROM now() - t.at))::bigint, vigie_nombre(t.data#>'{receiver,last_byte_age_s}'),\n"
		      "       vigie_nombre(t.data#>'{host,uptime_s}'),\n"
		      "       CASE WHEN jsonb_typeof(t.data#>'{network,outputs}') = 'array'\n"
		      "            THEN (t.data#>'{network,outputs}') @> '[{\"connected\":true}]'::jsonb END,\n"
		      "       t.at > now() - interval '180 seconds' AND p.at > now() - interval '360 seconds'\n"
		      "         AND vigie_nombre(t.data#>'{host,uptime_s}') > vigie_nombre(p.data#>'{host,uptime_s}')\n"
		      "         AND vigie_nombre(t.data#>'{receiver,crc_errors}') > vigie_nombre(p.data#>'{receiver,crc_errors}'),\n"
		      "       floor(extract(epoch FROM now() - j.at))::bigint, floor(extract(epoch FROM now() - c.at))::bigint,\n"
		      "       CASE WHEN x.entendue THEN NULL ELSE floor(extract(epoch FROM now() - k.de))::bigint END,\n"
		      "       floor(extract(epoch FROM now() - k.a))::bigint, b.origin <> 'local',\n"
		      "       floor(extract(epoch FROM r.fin))::bigint - r.depuis,\n"
		      /* Lue seulement pour une base branchée que le contrôle qualité n'a jamais mesurée : elles sont rares. */
		      "       CASE WHEN r.mp IS NULL AND b.last_seen_at > now() - interval '30 seconds' THEN\n"
		      "            (SELECT floor(extract(epoch FROM now() - min(s.started_at)))::bigint FROM sessions s\n"
		      "              WHERE s.mountpoint = b.mountpoint AND s.kind = 'source') END\n"
		      "  FROM bases b LEFT JOIN base_watch w ON w.mountpoint = b.mountpoint AND w.updated_at > now() - interval '10 minutes'\n"
		      "  LEFT JOIN vigie_dernier r ON r.mp = b.mountpoint\n"
		      "  LEFT JOIN LATERAL (SELECT at, data FROM telemetry WHERE mountpoint = b.mountpoint ORDER BY at DESC LIMIT 1) t ON true\n"
		      "  LEFT JOIN LATERAL (SELECT at, data FROM telemetry WHERE mountpoint = b.mountpoint AND at < t.at\n"
		      "                       AND t.at > now() - interval '180 seconds' ORDER BY at DESC LIMIT 1) p ON true\n"
		      "  LEFT JOIN jetons j ON j.mountpoint = b.mountpoint LEFT JOIN changees c ON c.target = b.mountpoint\n"
		      "  LEFT JOIN coupures k ON k.mountpoint = b.mountpoint\n"
		      "  LEFT JOIN LATERAL (SELECT EXISTS (SELECT 1 FROM telemetry e WHERE e.mountpoint = b.mountpoint\n"
		      "       AND e.at > k.de + interval '2 minutes' AND e.at < k.de + (k.a - k.de) / 2) AS entendue) x ON k.de IS NOT NULL\n"
		      " WHERE $1::bigint IS NULL OR b.owner_id = $1\n"
		      " ORDER BY b.mountpoint COLLATE \"C\"",
		      1, v, nullptr, t);
	if (!mh_interne_lue(l->rb, "bases"))
		return false;
	const PGresult *r = l->rb;
	int n = PQntuples(r);
	bool caster_muet = false;
	for (size_t i = 0; i < l->n; i++)
		caster_muet |= l->a[i].fermee_s == MH_ITN_ABSENT && !strcmp(l->a[i].cle, "caster:down");
	l->b = calloc((size_t)n + 1, sizeof *l->b);
	l->m = calloc((size_t)n + 1, sizeof *l->m);
	l->v = calloc((size_t)n + 1, sizeof *l->v);
	if (!l->b || !l->m || !l->v)
		return false;
	l->nb = (size_t)n;
	for (int i = 0; i < n; i++) {
		mh_interne_base *b = &l->b[i];
		mh_interne_mesures *m = &l->m[i];
		mh_interne_nombre recues = nombre(r, i, B_RECUES, 1, PROCHE), marche = nombre(r, i, B_MARCHE, 1, PROCHE);
		*b = (mh_interne_base){.nom = PQgetvalue(r, i, B_NOM),
				       .etat = mh_interne_etat_de(PQgetvalue(r, i, B_ETAT)),
				       .vue_s = PQgetisnull(r, i, B_VUE) ? MH_ITN_JAMAIS : mh_interne_age(r, i, B_VUE),
				       .relayee = mh_db_bool(r, i, B_RELAYEE)};
		bool future = !PQgetisnull(r, i, B_VUE) && mh_db_i64(r, i, B_VUE) < -60;
		if (future)
			b->vue_s = MH_ITN_ABSENT;
		*m = (mh_interne_mesures){
			.vue_future = future,
			.source_ouverte = future ? MH_ITN_INCONNU : branchee(l, b, caster_muet),
			.connexions_1h = nombre(r, i, B_CONNEXIONS, 1, PROCHE),
			.reception = mh_interne_reception_de(PQgetisnull(r, i, B_RECEPTION) ? nullptr : PQgetvalue(r, i, B_RECEPTION),
							     recues.la ? recues.v : 0, nombre(r, i, B_RECEPTION_DURE, 1, PROCHE)),
			.reception_s = depuis(r, i, B_RECEPTION_S),
			.decalage_ms = nombre(r, i, B_DECALAGE, 1, PROCHE),
			.telemetrie_s = depuis(r, i, B_TELEMETRIE),
			.octet_s = nombre(r, i, B_OCTET, 1, PROCHE),
			.sortie = trois(r, i, B_SORTIE),
			.latence_ms = nombre(r, i, B_LATENCE, 1, LOIN),
			.latence_24h_ms = nombre(r, i, B_LATENCE_24H, 1, PROCHE),
			.crc_pm = nombre(r, i, B_CRC, 1000, BAS),
			.trous_pm = nombre(r, i, B_TROUS, 1000, BAS),
			.sats = nombre(r, i, B_SATS, 1, BAS),
			.sats_24h = nombre(r, i, B_SATS_24H, 1, PROCHE),
			.solutions = nombre(r, i, B_N, 1, PROCHE),
			.ecart_h_mm = nombre(r, i, B_DH, 1000, LOIN),
			.ecart_v_mm = nombre(r, i, B_DU, 1000, LOIN),
			.part_pm = nombre(r, i, B_PART, 1000, BAS),
			.ecart_1005_mm = nombre(r, i, B_1005, 1000, LOIN),
			.changee_s = depuis(r, i, B_CHANGEE),
			.coupure_debut_s = depuis(r, i, B_COUPURE_DE),
			.coupure_fin_s = depuis(r, i, B_COUPURE_A),
			.contact_s = depuis(r, i, B_CONTACT),
			.crc_monte = !PQgetisnull(r, i, B_CRC_MONTE) && mh_db_bool(r, i, B_CRC_MONTE),
			.premiere_s = depuis(r, i, B_PREMIERE),
		};
		if (m->octet_s.la && m->octet_s.v < 0) /* la Station ne sait pas */
			m->octet_s.la = false;
		if (marche.la && m->telemetrie_s.la) /* depuis son démarrage, à présent et non au compte rendu */
			m->marche_s = (mh_interne_nombre){true, marche.v + m->telemetrie_s.v};
		mh_interne_faits_base f;
		mh_interne_faits_de_base(b, m, &f);
		/* Au moindre doute, faux : l'alerte garde son dossier. */
		b->position_bonne = f.v[MH_ITN_B_POSITION] == MH_ITN_NON;
		l->v[i] = (mh_interne_vue_base){.ident = PQgetvalue(r, i, B_IDENT),
						.owner = mh_db_i64(r, i, B_PROPRIO),
						.recues = recues.la && recues.v > 0 && m->reception_s.la && mh_db_i64(r, i, B_RECEPTION_S) >= 0,
						.suivie = mh_interne_suivie(b),
						.position_mesuree = m->solutions.la && m->solutions.v >= 1,
						.qualite = mh_db_bool(r, i, B_QUALITE),
						.station = m->telemetrie_s.la && m->telemetrie_s.v < 900};
	}
	return true;
}

/* ---- l'ensemble ---- */

bool mh_interne_ouvrir(mh_db *db)
{
	if (mh_db_begin(db) != 0)
		return false;
	PGresult *r = mh_q(db, "SET TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY", 0, nullptr, nullptr);
	bool ok = mh_interne_lue(r, "transaction");
	PQclear(r);
	return ok;
}

mh_interne_entree mh_interne_lecture_entree(const mh_interne_lecture *l)
{
	return (mh_interne_entree){.a = l->a, .n = l->n, .b = l->b, .m = l->m, .nb = l->nb, .hub = &l->hub, .mh = &l->mh, .d = &l->d};
}

bool mh_interne_lire(mh_db *db, mh_interne_lecture *l)
{
	if (!lire_faits(db, l) || !lire_alertes(db, l) || !lire_bases(db, l) ||
	    mh_interne_ranger(l->a, l->n, l->b, l->nb, &l->hub, &l->d) != 0)
		return false;
	mh_interne_entree e = mh_interne_lecture_entree(l);
	return mh_interne_chercher(&e, &l->c) == 0;
}

void mh_interne_lecture_free(mh_interne_lecture *l)
{
	mh_interne_causes_free(&l->c);
	mh_interne_dossiers_free(&l->d);
	for (size_t i = 0; l->donnees && i < l->n; i++)
		json_decref(l->donnees[i]);
	free(l->a);
	free(l->messages);
	free(l->donnees);
	free(l->b);
	free(l->m);
	free(l->v);
	PQclear(l->faits);
	PQclear(l->ra);
	PQclear(l->rb);
	*l = (mh_interne_lecture){0};
}

static int par_nom(const void *nom, const void *base)
{
	return strcmp(nom, ((const mh_interne_base *)base)->nom);
}

size_t mh_interne_lecture_base(const mh_interne_lecture *l, const char *nom)
{
	const mh_interne_base *b = l->nb ? bsearch(nom, l->b, l->nb, sizeof *l->b, par_nom) : nullptr;
	return b ? (size_t)(b - l->b) : l->nb;
}

const mh_interne_cause *mh_interne_cause_alerte(const mh_interne_lecture *l, int64_t id)
{
	for (size_t i = 0; i < l->d.n; i++)
		for (size_t k = 0; k < l->d.v[i].n_alertes; k++)
			if (l->a[l->d.v[i].alertes[k]].id == id)
				return &l->c.dossiers[i];
	return nullptr;
}

int64_t mh_interne_demarre(const mh_app *app)
{
	struct timespec t;
	if (!app->lancement_s || clock_gettime(CLOCK_MONOTONIC, &t) != 0)
		return MH_ITN_ABSENT;
	return t.tv_sec - app->lancement_s;
}

size_t mh_interne_sans_cause(const mh_interne_regle *r, const char *message)
{
	const char *fin = nullptr;
	if (!strcmp(r->forme, "watch:silent:*"))
		fin = strstr(message, " : ");
	else if (!strncmp(r->forme, "watch:", 6) || (r->lien == MH_ITN_L_COMMUNE && r->cible != MH_ITN_L_SEULE &&
						      strcmp(r->forme, "fleet:signal.sats") != 0))
		fin = strstr(message, " ; cause probable");
	return fin ? (size_t)(fin - message) : strlen(message);
}
