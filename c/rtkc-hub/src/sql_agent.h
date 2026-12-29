/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Requêtes des comptes IA propres au hub C (routes_agent.c, routes_search.c). */
#ifndef MH_SQL_AGENT_H
#define MH_SQL_AGENT_H

/* Alerte à acquitter : clé et source, pour savoir si un compte IA la lit. */
#define SQL_IA_ALERTE_OUVERTE \
	"SELECT key, source FROM alerts WHERE id = $1 AND acked_at IS NULL"

/* Compte IA de la proposition `p` : ni échu, ni retiré (mêmes conditions que mh_agent_auth). */
#define SQL_IA_VALABLE \
	"EXISTS (SELECT 1 FROM ai_agents a JOIN users u ON u.id = a.user_id\n" \
	"                 WHERE a.id = p.agent_id AND a.revoked_at IS NULL AND a.expires_at >= now() AND NOT u.disabled)"

/* Périme les propositions de plus de 7 jours, ou dont le compte IA est échu ou retiré. */
#define SQL_IA_PERIMER \
	"UPDATE agent_proposals p SET status = 'expired', decided_at = now(),\n" \
	"          decision_note = CASE WHEN created_at < now() - interval '7 days' THEN NULL ELSE 'compte IA échu ou retiré' END\n" \
	"          WHERE status = 'pending' AND (created_at < now() - interval '7 days' OR NOT " SQL_IA_VALABLE ")"

/* Alertes encore ouvertes de propositions périmées, détachées de leur base : leur fermeture ne part pas à la Station.
 * Celles qu'une autre lecture ferme au même instant lui sont laissées. */
#define SQL_IA_ALERTES_PERIMEES \
	"UPDATE alerts SET mountpoint = NULL WHERE id IN (SELECT x.id FROM alerts x JOIN agent_proposals p\n" \
	"            ON x.key = 'agent:proposal:' || p.id WHERE x.resolved_at IS NULL AND p.status = 'expired'\n" \
	"            ORDER BY x.id FOR UPDATE OF x SKIP LOCKED) RETURNING key"

/* Alertes d'un compte IA, sans celles qu'il ne lit pas (débuts de clé $4, sources $5) : la limite compte après. */
#define SQL_IA_ALERTES \
	"SELECT COALESCE(json_agg(t), '[]'::json) FROM (\n" \
	"           SELECT id, key, level, source, mountpoint, message, data, opened_at, resolved_at, acked_at, acked_by\n" \
	"             FROM alerts WHERE ($1::bool IS NULL OR (resolved_at IS NULL) = $1) AND ($2::text IS NULL OR mountpoint = $2)\n" \
	"              AND NOT EXISTS (SELECT 1 FROM unnest($4::text[]) d WHERE starts_with(key, d)) AND source <> ALL ($5::text[])\n" \
	"            ORDER BY opened_at DESC LIMIT $3) t"

/* Propositions, avec l'alerte à acquitter telle que le hub la connaît. */
#define SQL_IA_PROPOSITIONS \
	"SELECT p.*, a.name AS agent_name, d.username AS decided_by_name,\n" \
	"            CASE WHEN p.kind = 'ack_alert' THEN (SELECT json_build_object('level', x.level, 'mountpoint', x.mountpoint, 'message', x.message,\n" \
	"                    'open', x.resolved_at IS NULL) FROM alerts x WHERE x.id::text = p.params->>'alert_id') END AS alerte\n" \
	"           FROM agent_proposals p\n" \
	"           JOIN ai_agents a ON a.id = p.agent_id LEFT JOIN users d ON d.id = p.decided_by\n" \
	"          WHERE ($1::text IS NULL OR p.status = $1) AND ($2::bigint IS NULL OR a.user_id = $2)\n" \
	"          ORDER BY p.status = 'pending' DESC, p.created_at DESC LIMIT $3"

/* Prend la proposition par une seule écriture, avant le geste. Une seule réponse la prend ; l'échéance et le
 * compte IA sont jugés au même instant. */
#define SQL_IA_PRENDRE \
	"UPDATE agent_proposals p SET status = $2, decided_by = NULLIF($3, 0), decided_at = now(), decision_note = $4, result = $5\n" \
	"          WHERE id = $1 AND status = 'pending' AND created_at >= now() - interval '7 days' AND " SQL_IA_VALABLE "\n" \
	"          RETURNING kind, mountpoint, params"

/* Issue du geste, écrite par la réponse qui a pris la proposition. */
#define SQL_IA_ISSUE \
	"UPDATE agent_proposals SET status = $2, result = $3 WHERE id = $1"

/* Recherche d'alertes, avec leur source (écartée ou non pour un compte IA). */
#define SQL_IA_CHERCHER_ALERTES \
	"SELECT a.key, a.source, a.level, a.message, a.mountpoint, a.resolved_at IS NULL AS open FROM alerts a\n" \
	"          WHERE (a.resolved_at IS NULL OR a.opened_at > now() - interval '7 days')\n" \
	"            AND ($3::bigint IS NULL OR a.mountpoint IN (SELECT mountpoint FROM bases WHERE owner_id = $3))\n" \
	"            AND (a.key ILIKE $1 OR a.message ILIKE $1 OR a.mountpoint ILIKE $1)\n" \
	"          ORDER BY a.resolved_at IS NULL DESC, a.opened_at DESC LIMIT $2"

#endif
