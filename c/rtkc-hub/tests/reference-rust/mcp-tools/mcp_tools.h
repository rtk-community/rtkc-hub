/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Produit par tools/mcp_tools.py depuis crates/hub/src/bin/mcp.rs : ne pas éditer.
 * Écart voulu (CORRIGES de tools/mcp_tools.py) : propose, help corrigés en C. */
static const struct {
	const char *name, *description, *path;
	const char *query[4];
	const char *body[8]; /* POST : arguments repris dans le corps, s'ils sont présents */
	const char *schema; /* JSON */
} MCP_TOOLS[] = {
	{"brief", "Résumé de situation du réseau : bases (état, santé, référence, PPP, RTK, verdict réseau, constats), alertes ouvertes, sessions du caster, état SSR, rapports d'erreur des 24 h. À lire en premier.", "/api/v1/agent/brief", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{}}"},
	{"bases", "Liste des bases du réseau (mountpoint, état, origine, position approchée, santé, dernier flux).", "/api/v1/bases", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{}}"},
	{"base", "Fiche d'une base : configuration, référence, antenne, dernier QC, état PPP/RTK, constats.", "/api/v1/bases/{mp}", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"mountpoint\"],\"properties\":{\"mountpoint\":{\"type\":\"string\",\"description\":\"Point de montage de la base (ex. CT01)\"}}}"},
	{"qc", "Séries de contrôle qualité d'une base (score, latence, satellites, bandes, messages) sur les dernières heures.", "/api/v1/bases/{mp}/qc", {"hours", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"mountpoint\"],\"properties\":{\"mountpoint\":{\"type\":\"string\"},\"hours\":{\"type\":\"number\",\"description\":\"Profondeur (h), 6 par défaut\"}}}"},
	{"sky", "Ciel et signaux d'une base : satellites (azimut, élévation, C/N0 par signal, sauts), suite des messages RTCM, qualité par signal (multitrajet, sauts, complétude, seuils IGS).", "/api/v1/bases/{mp}/sky", {"hours", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"mountpoint\"],\"properties\":{\"mountpoint\":{\"type\":\"string\"},\"hours\":{\"type\":\"number\"}}}"},
	{"rtk", "Lignes de base RTK d'une base avec ses voisines (écarts, ratio, fixations).", "/api/v1/bases/{mp}/rtk", {"hours", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"mountpoint\"],\"properties\":{\"mountpoint\":{\"type\":\"string\"},\"hours\":{\"type\":\"number\"}}}"},
	{"hybrid", "Couplage RTK + PPP d'une base (contrôle indépendant entre les deux chaînes) : part des époques couplées, cohérence χ², écart à la référence.", "/api/v1/bases/{mp}/hybrid", {"hours", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"mountpoint\"],\"properties\":{\"mountpoint\":{\"type\":\"string\"},\"hours\":{\"type\":\"number\"}}}"},
	{"network", "Ajustement réseau d'une base : verdict (déplacée ou non), résidus, voisines.", "/api/v1/bases/{mp}/network", {"hours", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"mountpoint\"],\"properties\":{\"mountpoint\":{\"type\":\"string\"},\"hours\":{\"type\":\"number\"}}}"},
	{"stream_health", "Santé d'un flux (document 3) : verdict, latence, complétude, conseils.", "/api/v1/streams/{mp}/health", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"mountpoint\"],\"properties\":{\"mountpoint\":{\"type\":\"string\",\"description\":\"Point de montage\"}}}"},
	{"alerts", "Alertes (ouvertes par défaut), par base ou pour tout le réseau.", "/api/v1/alerts", {"mountpoint", "limit", "state", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{\"mountpoint\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\"},\"state\":{\"type\":\"string\",\"description\":\"open (défaut), resolved, all\"}}}"},
	{"rtcm_stats", "Analyse globale des flux RTCM du réseau : suites de messages, C/N0 selon l'élévation, bases comparées.", "/api/v1/stats/rtcm", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{}}"},
	{"rovers_stats", "Statistiques des rovers (sessions, types, qualité de fix, bases servies), sans trace individuelle.", "/api/v1/rovers/stats", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{}}"},
	{"ssr", "État de la combinaison SSR : sources, fournisseurs, écarts, flux publié, éphémérides du réseau.", "/api/v1/ssr", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{}}"},
	{"reports", "Rapports d'erreur reçus des stations, rovers et applications (regroupés par empreinte).", "/api/v1/reports", {"limit", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{\"limit\":{\"type\":\"integer\"}}}"},
	{"search", "Recherche dans le back-office (bases, rovers, alertes, documentation).", "/api/v1/search", {"q", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"required\":[\"q\"],\"properties\":{\"q\":{\"type\":\"string\"}}}"},
	{"help", "Manuel du hub (manuel des opérateurs /manuel, en français) : la page entière en HTML, table des matières puis texte, tronquée à la limite des réponses.", "/manuel", {nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{}}"},
	{"proposals", "Propositions des agents IA en attente ou traitées.", "/api/v1/agent/proposals", {"status", nullptr}, {nullptr},
	 "{\"type\":\"object\",\"properties\":{\"status\":{\"type\":\"string\"}}}"},
	{"propose", "Dépose une proposition qu'un opérateur approuve ou refuse : note (analyse), set_state (état d'une base), station_message (message à une station), engine_toggle (PPP ou RTK d'une base), ack_alert. Seule écriture possible ; rien n'est appliqué sans un humain. Champs attendus par le hub : kind, title, rationale, params selon le genre, mountpoint pour set_state, station_message et engine_toggle, evidence facultative.", "POST /api/v1/agent/proposals", {nullptr}, {"kind", "mountpoint", "params", "title", "rationale", "evidence", nullptr},
	 "{\"type\":\"object\",\"required\":[\"kind\",\"title\",\"rationale\"],\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"note\",\"set_state\",\"station_message\",\"engine_toggle\",\"ack_alert\"]},\"mountpoint\":{\"type\":\"string\",\"description\":\"Base visée (obligatoire pour set_state, station_message, engine_toggle)\"},\"title\":{\"type\":\"string\",\"description\":\"Titre court, lisible par l'opérateur (200 caractères au plus)\"},\"rationale\":{\"type\":\"string\",\"description\":\"Diagnostic et justification, lisibles par l'opérateur (4000 caractères au plus)\"},\"params\":{\"type\":\"object\",\"description\":\"Selon le genre : set_state {state: active|degraded|quarantine}, station_message {message, severity: info|warning|critical}, engine_toggle {ppp_enabled, rtk_enabled} (booléens), ack_alert {alert_id} ; note : {}\"},\"evidence\":{\"description\":\"Éléments à l'appui (JSON quelconque, 16 Kio au plus), facultatif\"}}}"},
};
