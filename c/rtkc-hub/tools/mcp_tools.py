"""Différences documentées entre les outils MCP du Hub C et la référence.

Les deux tables sont lues par compare_mcp.py. La liste livrée dans
src/mcp_tools.h est contrôlée par make mcp-tools-check.
"""
DESC_PROPOSE = ("Dépose une proposition qu'un opérateur approuve ou refuse : note (analyse), set_state (état d'une "
                "base), station_message (message à une station), engine_toggle (PPP ou RTK d'une base), ack_alert. "
                "Seule écriture possible ; rien n'est appliqué sans un humain.")
CORRIGES = {
    'propose': {
        'rust': {
            'name': 'propose', 'description': DESC_PROPOSE, 'path': 'POST /api/v1/agent/proposals', 'query': [],
            'schema': {'type': 'object', 'required': ['kind', 'reason'], 'properties': {
                'kind': {'type': 'string', 'enum': ['note', 'set_state', 'station_message', 'engine_toggle', 'ack_alert']},
                'mountpoint': {'type': 'string'},
                'reason': {'type': 'string', 'description': "Diagnostic et justification, lisibles par l'opérateur"},
                'payload': {'type': 'object', 'description': 'Selon le genre : {state}, {message}, {engine, enabled}, {alert_id}'}}},
        },
        'c': {
            'name': 'propose',
            'description': DESC_PROPOSE + (" Champs attendus par le hub : kind, title, rationale, params selon le genre, "
                                           "mountpoint pour set_state, station_message et engine_toggle, evidence facultative."),
            'path': 'POST /api/v1/agent/proposals', 'query': [],
            'body': ['kind', 'mountpoint', 'params', 'title', 'rationale', 'evidence'],
            'schema': {'type': 'object', 'required': ['kind', 'title', 'rationale'], 'properties': {
                'kind': {'type': 'string', 'enum': ['note', 'set_state', 'station_message', 'engine_toggle', 'ack_alert']},
                'mountpoint': {'type': 'string', 'description': 'Base visée (obligatoire pour set_state, station_message, engine_toggle)'},
                'title': {'type': 'string', 'description': "Titre court, lisible par l'opérateur (200 caractères au plus)"},
                'rationale': {'type': 'string', 'description': "Diagnostic et justification, lisibles par l'opérateur (4000 caractères au plus)"},
                'params': {'type': 'object', 'description': ('Selon le genre : set_state {state: active|degraded|quarantine}, '
                                                             'station_message {message, severity: info|warning|critical}, '
                                                             'engine_toggle {ppp_enabled, rtk_enabled} (booléens), '
                                                             'ack_alert {alert_id} ; note : {}')},
                'evidence': {'description': 'Éléments à l\'appui (JSON quelconque, 16 Kio au plus), facultatif'}}},
        },
    },
    'help': {
        'rust': {
            'name': 'help', 'description': 'Documentation du hub (manuel) : sections et recherche.',
            'path': '/api/v1/help', 'query': ['q'],
            'schema': {'type': 'object', 'properties': {'q': {'type': 'string'}}},
        },
        'c': {
            'name': 'help',
            'description': ("Manuel du hub (manuel des opérateurs /manuel, en français) : la page entière en HTML, table "
                            "des matières puis texte, tronquée à la limite des réponses."),
            'path': '/manuel', 'query': [],
            'schema': {'type': 'object', 'properties': {}},
        },
    },
}

RETIRES = {
    'reports': {
        'rust': {
            'name': 'reports',
            'description': "Rapports d'erreur reçus des stations, rovers et applications (regroupés par empreinte).",
            'path': '/api/v1/reports', 'query': ['limit'],
            'schema': {'type': 'object', 'properties': {'limit': {'type': 'integer'}}},
        },
    },
}
