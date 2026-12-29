#!/usr/bin/env python3
"""Produit src/mcp_tools.h depuis crates/hub/src/bin/mcp.rs : la table des outils du serveur MCP
(nom, description, chemin, paramètres de requête, champs du corps, schéma d'entrée en JSON),
recopiée telle quelle, SAUF les outils de CORRIGES et de RETIRES ci-dessous.

    python3 -I tools/mcp_tools.py ../../crates/hub/src/bin/mcp.rs > src/mcp_tools.h
    python3 -I tools/mcp_tools.py ../../crates/hub/src/bin/mcp.rs --check src/mcp_tools.h

Écart voulu avec le Rust (décision du propriétaire du 29/11/2026 : « en C, le but premier est de
faire disparaître Rust ») : deux outils de mcp.rs sont faux et le C les corrige, sans toucher au
Rust. Pour chacun, CORRIGES garde l'entrée Rust telle qu'elle est lue dans mcp.rs (« rust ») et
l'entrée corrigée du C (« c »). La génération vérifie que mcp.rs contient toujours exactement
l'entrée « rust » : si le Rust change (corrigé ou modifié), le script s'arrête et l'écart est à
revoir à la main, jamais recopié en silence. Tous les autres outils restent tirés de mcp.rs.
tools/compare_mcp.py lit la même table pour vérifier que ces écarts-là, et eux seuls, sont présents.

- propose : mcp.rs envoie {kind, reason, mountpoint, payload} alors que le hub
  (POST /api/v1/agent/proposals, NewProposal de api/agent.rs) attend kind, mountpoint?, params,
  title, rationale, evidence? : toute proposition est refusée (400 « missing field `title` »).
  Le C transmet les champs de NewProposal présents dans les arguments (« body »).
- help : mcp.rs appelle /api/v1/help, qui n'existe pas (404). Le manuel du hub est GET /manuel
  (manuel des opérateurs en français, propre au hub C ; /help en anglais), sans paramètre : le C
  l'appelle. Pas /aide, que le hub Rust sert mais qui est sur le hub C la page publique Vigie des
  utilisateurs, éteinte par défaut (404 « fonction éteinte ») : l'outil ne doit pas dépendre de cet
  interrupteur (travail/vigie-publiques-manuel-liens, 17/12/2026). Contre le hub Rust, qui n'a pas
  /manuel, l'outil help du C répond donc 404, comme celui du Rust (vérifié par compare_mcp.py) ;
  contre le hub C, il rend le manuel, Aide publique éteinte ou allumée (tools/essai_manuel.py).

Second écart voulu, RETIRES (27/12/2026, docs/hub-c/assistant-ia.md) : un outil de mcp.rs que le C
n'annonce plus. La génération vérifie de la même façon que mcp.rs porte toujours l'entrée « rust ».

- reports : sa route, GET /api/v1/reports, est réservée aux opérateurs ; le hub C la refuse (403) à
  tout compte IA (liste fermée LECTURES_IA de src/garde.c), et rtkc-mcp ne porte qu'un jeton de
  compte IA. L'outil était donc annoncé à l'IA mais toujours refusé. Le texte d'un rapport d'erreur
  vient de l'extérieur (une Station, un rover, une application) : il n'est pas ouvert à une IA.
  tools/essai_portee_ia.py vérifie que chaque outil annoncé est servi à un compte IA.
"""
import json
import re
import sys


def rust_str(s, i):
    """Chaîne Rust "…" à partir de s[i] == '"' : (valeur, fin)."""
    assert s[i] == '"'
    out = []
    i += 1
    while s[i] != '"':
        if s[i] == '\\':
            c = s[i + 1]
            out.append({'n': '\n', 't': '\t', '"': '"', '\\': '\\', "'": "'"}[c])
            i += 2
        else:
            out.append(s[i])
            i += 1
    return ''.join(out), i + 1


def balanced(s, i, o='(', c=')'):
    """Texte entre s[i] == o et sa parenthèse fermante."""
    depth = 0
    j = i
    while True:
        if s[j] == '"':
            _, j = rust_str(s, j)
            continue
        if s[j] == o:
            depth += 1
        elif s[j] == c:
            depth -= 1
            if depth == 0:
                return s[i + 1:j], j + 1
        j += 1


def schema(expr, mp_body):
    expr = expr.strip()
    m = re.match(r'mp\((".*")\)$', expr, re.S)
    if m:
        desc, _ = rust_str(m.group(1), 0)
        return json.loads(re.sub(r'(?<=: )desc\b', lambda _: json.dumps(desc), mp_body))
    m = re.match(r'json!\((.*)\)$', expr, re.S)
    return json.loads(m.group(1))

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


def corriger(tools, src_nom):
    """Remplace les outils de CORRIGES et ôte ceux de RETIRES, après avoir vérifié que mcp.rs n'a
    pas changé pour eux."""
    vus = set()
    out = []
    for t in tools:
        k = CORRIGES.get(t['name']) or RETIRES.get(t['name'])
        if k is None:
            out.append(t)
            continue
        if t != k['rust']:
            sys.exit(f"{src_nom} : l'outil {t['name']} ne correspond plus à l'entrée « rust » de CORRIGES "
                     f"ou de RETIRES (tools/mcp_tools.py) ; l'écart voulu est à revoir")
        vus.add(t['name'])
        if 'c' in k:
            out.append(k['c'])
    manque = (set(CORRIGES) | set(RETIRES)) - vus
    if manque:
        sys.exit(f"{src_nom} : outil(s) {', '.join(sorted(manque))} absent(s) ; l'écart voulu est à revoir")
    return out


def main():
    src = open(sys.argv[1], encoding='utf-8').read()
    body = src[src.index('fn tools() -> Vec<Tool>'):]
    mp_def = re.search(r'let mp = \|desc: &str\| \{\s*json!\((.*?)\)\s*\};', body, re.S).group(1)
    mp_body = mp_def.replace('"description": desc', '"description": desc')
    tools = []
    i = body.index('vec![')
    while True:
        k = body.find('Tool {', i)
        if k < 0 or k > body.index('\n}\n'):
            break
        inner, i = balanced(body, k + 5, '{', '}')
        t = {}
        for key in ('name', 'description', 'path'):
            m = re.search(key + r':\s*"', inner)
            t[key], _ = rust_str(inner, m.end() - 1)
        q = re.search(r'query:\s*&\[(.*?)\]', inner, re.S).group(1)
        t['query'] = re.findall(r'"([^"]*)"', q)
        sch = re.search(r'schema:\s*(.*?),\s*$', inner, re.S).group(1)
        t['schema'] = schema(sch, mp_body)
        tools.append(t)
    lus = len(tools)
    tools = corriger(tools, sys.argv[1])
    c = lambda s: json.dumps(s, ensure_ascii=False)
    out = ['/* SPDX-License-Identifier: AGPL-3.0-or-later',
           ' * Copyright (C) 2024-2026 RTK Community */',
           '/* Produit par tools/mcp_tools.py depuis crates/hub/src/bin/mcp.rs : ne pas éditer.',
           f' * Écart voulu (CORRIGES de tools/mcp_tools.py) : {", ".join(CORRIGES)} corrigés en C.',
           f' * Écart voulu (RETIRES de tools/mcp_tools.py) : {", ".join(RETIRES)} retiré du C, sa route étant',
           ' * refusée à un compte IA. */',
           'static const struct {', '\tconst char *name, *description, *path;', '\tconst char *query[4];',
           '\tconst char *body[8]; /* POST : arguments repris dans le corps, s\'ils sont présents */',
           '\tconst char *schema; /* JSON */', '} MCP_TOOLS[] = {']
    for t in tools:
        qs = '{' + ', '.join([c(x) for x in t['query']] + ['nullptr']) + '}'
        bs = '{' + ', '.join([c(x) for x in t.get('body', [])] + ['nullptr']) + '}'
        out.append(f'\t{{{c(t["name"])}, {c(t["description"])}, {c(t["path"])}, {qs}, {bs},')
        out.append(f'\t {c(json.dumps(t["schema"], ensure_ascii=False, separators=(",", ":")))}}},')
    out.append('};')
    text = '\n'.join(out) + '\n'
    if len(sys.argv) > 3 and sys.argv[2] == '--check':
        if open(sys.argv[3], encoding='utf-8').read() != text:
            sys.exit(f'{sys.argv[3]} ne suit plus {sys.argv[1]} : relancer tools/mcp_tools.py')
        print(f'mcp-tools-check : {len(tools)} outils, table à jour ({len(tools) - len(CORRIGES)} tirés de mcp.rs, '
              f'{len(CORRIGES)} corrigés en C : {", ".join(CORRIGES)} ; {len(RETIRES)} des {lus} outils de mcp.rs '
              f'retiré du C : {", ".join(RETIRES)})')
        return
    sys.stdout.write(text)


if __name__ == '__main__':
    main()
