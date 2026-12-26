#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Manuel des opérateurs du hub C : il ne disparaît pas quand la page publique Aide est éteinte.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1. Les liens d'aide du
back-office sont relevés là où le navigateur les lit : les scripts Vigie servis sous /vigie/ (« / »
mène à l'accueil Vigie, l'ancien back-office index.html n'est plus servi). Pour chaque lien, page publique Aide éteinte (défaut) puis allumée par l'administrateur
(PUT /api/v1/public-pages/settings, journalisé) :
  - la page répond 200, c'est le manuel des opérateurs (titre « Aide — … », sans la feuille des
    pages publiques), et son ancre existe (`id="…"`) ;
  - aucun lien d'aide du back-office ne mène encore à /aide ;
  - /aide suit l'interrupteur (404 « fonction éteinte », puis la page publique des utilisateurs) ;
  - /help (anglais) : son lien « Français » mène à /manuel?lang=fr, jamais à /aide (écart voulu avec
    help.rs, banc/scenarios/aide.json), et ce lien est essayé comme les autres ;
  - /manuel suit la langue demandée : « lang=fr|en » d'abord, sinon la langue préférée du navigateur
    (Accept-Language), sinon le français ; en anglais, c'est la page de /help, octet pour octet
    (Content-Language, Vary: Accept-Language) ;
  - l'outil « help » du serveur MCP (mh-mcp, --mcp) rend le manuel des opérateurs, octet pour octet
    la page /manuel, et non la page « fonction éteinte » (écart voulu avec mcp.rs : CORRIGES de
    tools/mcp_tools.py).

Lancé par « make essai-manuel » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402
from essai_vigie_ui import brut  # noqa: E402  (requête brute : statut, en-têtes, corps)

ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'essai_manuel'
ICI = Path(__file__).resolve().parent.parent
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def liens_aide(port):
    """Liens d'aide du back-office tels que servis : [(origine, lien)]."""
    out = []
    # « / » mène à l'accueil Vigie (décision du 17/12/2026) : l'ancien back-office index.html et ses
    # liens d'aide ne sont plus servis ; les liens d'aide sont ceux des scripts Vigie.
    st, ent, corps = brut(port, 'GET', '/')
    loc = {k.lower(): v for k, v in dict(ent).items()}.get('location', '')
    verifier(st == 302 and loc == '/vigie/accueil.html', f'GET / : 302 vers l\'accueil Vigie ({st} {loc})')
    verifier(b'index.html' not in corps and b'href=' not in corps, 'GET / : rien de l\'ancien back-office')
    for f in sorted((ICI / 'vigie').glob('*.js')):
        st, _, corps = brut(port, 'GET', f'/vigie/{f.name}')
        t = corps.decode()
        verifier(not re.search(r'["\']/aide(?:#[^"\']*)?["\']', t), f'/vigie/{f.name} : aucun lien vers /aide')
        out += [(f'vigie/{f.name}', x) for x in re.findall(r'["\'](/manuel(?:#[^"\']*)?)["\']', t)]
    verifier(any(o.startswith('vigie/') for o, _ in out), 'scripts Vigie : au moins un lien vers le manuel (vbs.js, ginan.js)')
    # /help (manuel anglais) : lien « Français » de son en-tête
    st, _, corps = brut(port, 'GET', '/help')
    t = corps.decode()
    fr = re.findall(r'<a href="([^"]*)">Français</a>', t)
    verifier(st == 200 and '<html lang="en"' in t, f'/help : manuel anglais servi ({st})')
    verifier(fr == ['/manuel?lang=fr'], f'/help : un lien « Français », vers /manuel?lang=fr et non /aide ({fr})')
    verifier('href="/aide' not in t, '/help : aucun lien vers /aide')
    out += [('help', x) for x in fr]
    return out


def brut_langue(port, chemin, langues):
    """GET avec un en-tête Accept-Language (ou sans, langues=None) : (statut, en-têtes, corps)."""
    import socket
    tete = f'GET {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
    if langues is not None:
        tete += f'Accept-Language: {langues}\r\n'
    with socket.create_connection(('127.0.0.1', port), timeout=30) as s:
        s.sendall((tete + '\r\n').encode())
        recu = b''
        while True:
            c = s.recv(1 << 20)
            if not c:
                break
            recu += c
    t, _, corps = recu.partition(b'\r\n\r\n')
    lignes = t.decode('latin-1').split('\r\n')
    ent = {}
    for l in lignes[1:]:
        k, _, v = l.partition(':')
        ent[k.strip().lower()] = v.strip()
    if ent.get('transfer-encoding', '').lower() == 'chunked':
        out, reste = b'', corps
        while reste:
            taille, _, reste = reste.partition(b'\r\n')
            n = int(taille.split(b';')[0], 16)
            if n == 0:
                break
            out, reste = out + reste[:n], reste[n + 2:]
        corps = out
    return int(lignes[0].split()[1]), ent, corps


def langue_manuel(port):
    """/manuel dans la langue demandée (recette de l'interface Vigie : il restait en français)."""
    _, _, help_en = brut(port, 'GET', '/help')
    _, _, fr = brut_langue(port, '/manuel', None)
    for chemin, document in [('/manuel', fr), ('/help', help_en)]:
        nav = document.decode().partition('<nav>')[2].partition('</nav>')[0]
        verifier('<details open>' in nav and '<a href="#' in nav,
                 f'{chemin} sans JavaScript : sommaire ouvert avec ses liens')
        verifier('<input hidden type="search"' in nav,
                 f'{chemin} sans JavaScript : le filtre inactif reste masqué')
    cas = [('/manuel', None, 'fr'), ('/manuel', 'fr-FR,fr;q=0.9', 'fr'), ('/manuel', 'en-GB,en;q=0.9', 'en'),
           ('/manuel', 'de-DE, en;q=0.5, fr;q=0.4', 'en'), ('/manuel', 'pt-BR', 'fr'),
           ('/manuel?lang=fr', 'en-GB', 'fr'), ('/manuel?lang=en', 'fr-FR', 'en'), ('/manuel?lang=en', None, 'en')]
    for chemin, langues, attendu in cas:
        st, ent, corps = brut_langue(port, chemin, langues)
        t = corps.decode(errors='replace')
        bon = (corps == help_en) if attendu == 'en' else (corps == fr and '<html lang="fr"' in t)
        verifier(st == 200 and bon and ent.get('content-language') == attendu and ent.get('vary') == 'Accept-Language',
                 f'{chemin} (Accept-Language : {langues}) : manuel en « {attendu} » ({st}, '
                 f'{ent.get("content-language")}, vary {ent.get("vary")!r})')


def aide_mcp(mcp, port, etat):
    """Outil « help » de mh-mcp contre ce hub : le manuel des opérateurs, page /manuel entière."""
    st, _, manuel = brut(port, 'GET', '/manuel')
    entree = (json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': 'initialize', 'params': {}}) + '\n'
              + json.dumps({'jsonrpc': '2.0', 'id': 2, 'method': 'tools/call',
                            'params': {'name': 'help', 'arguments': {'q': 'rtk'}}}) + '\n').encode()
    # Jeton factice à la forme d'un jeton d'agent (compare_mcp.py) : la page est publique, un jeton
    # invalide y est sans effet. Limite des réponses
    # levée : la page entière revient, comparée octet pour octet.
    env = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HUB_URL': f'http://127.0.0.1:{port}',
           'RTKC_TOKEN': 'ai1.essai0000001.' + 'abcdefghijklmnopqrstuvwxyz0123456789ABCDEFG', 'RTKC_MCP_MAX_CHARS': '100000000',
           'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'}
    p = subprocess.run([str(mcp)], input=entree, env=env, capture_output=True, timeout=60)
    rep = None
    for l in p.stdout.splitlines():
        try:
            m = json.loads(l)
        except ValueError:
            continue
        if m.get('id') == 2:
            rep = m.get('result', {})
    texte = ((rep or {}).get('content') or [{}])[0].get('text', '')
    verifier(p.returncode == 0 and rep is not None and not rep.get('isError'),
             f'Aide {etat} : outil MCP « help » sans erreur (code {p.returncode}, {texte[:80]!r})')
    verifier(st == 200 and texte.encode() == manuel,
             f'Aide {etat} : outil MCP « help » : la page /manuel, octet pour octet ({len(texte.encode())} / {len(manuel)} octets)')
    verifier('<title>Aide — RTKC Hub</title>' in texte and 'est éteinte sur ce hub' not in texte,
             f'Aide {etat} : outil MCP « help » : le manuel des opérateurs, pas la page « fonction éteinte »')
    socle.sans_rapport_assainisseur(p.stderr.decode(errors='replace'), 'mh-mcp')


def essayer_liens(port, liens, etat):
    pages = {}
    for origine, lien in liens:
        chemin, _, ancre = lien.partition('#')
        if chemin not in pages:
            pages[chemin] = brut(port, 'GET', chemin)
        st, ent, corps = pages[chemin]
        t = corps.decode(errors='replace')
        manuel = st == 200 and re.search(r'<title>Aide — [^<]*</title>', t) and '/vigie/publiques.css' not in t
        verifier(bool(manuel), f'Aide {etat} : {lien} ({origine}) : 200, manuel des opérateurs ({st})')
        if ancre:
            verifier(f'id="{ancre}"' in t, f'Aide {etat} : {lien} ({origine}) : l\'ancre « {ancre} » existe')


def jouer(binaire, mcp, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    h = socle.Hub(binaire, base_url, DB, racine / 'hub', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h.attendre(), 'le hub démarre')
        liens = liens_aide(h.port)
        langue_manuel(h.port)
        st, _, corps = brut(h.port, 'GET', '/aide')
        verifier(st == 404 and 'Cette page est éteinte sur ce hub.' in corps.decode(), f'/aide éteinte (défaut) : 404 « fonction éteinte » ({st})')
        essayer_liens(h.port, liens, 'éteinte')
        aide_mcp(mcp, h.port, 'éteinte')
        st, js = login(h.port, 'admin', ADMIN, None)
        jeton = (js or {}).get('token', '')
        st, _ = requete(h.port, 'PUT', '/api/v1/public-pages/settings', {'pages_publiques.aide': True}, jeton=jeton)
        verifier(st == 200, f'page publique Aide allumée par l\'administrateur ({st})')
        st, _, corps = brut(h.port, 'GET', '/aide')
        verifier(st == 200 and '/vigie/publiques.css' in corps.decode(), f'/aide allumée : la page publique des utilisateurs ({st})')
        verifier(liens == liens_aide(h.port), 'Aide allumée : mêmes liens d\'aide dans le back-office')
        essayer_liens(h.port, liens, 'allumée')
        aide_mcp(mcp, h.port, 'allumée')
    finally:
        code = h.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--mcp', required=True, help='mh-mcp (assainisseurs)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-manuel-') as d:
        jouer(Path(a.c).resolve(), Path(a.mcp).resolve(), base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai du manuel des opérateurs : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
