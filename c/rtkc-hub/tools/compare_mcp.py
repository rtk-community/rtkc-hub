#!/usr/bin/env python3
"""Serveur MCP en service : rtkc-mcp (Rust, crates/hub/src/bin/mcp.rs) et mh-mcp (C) comparés.

Les deux programmes reçoivent les mêmes lignes JSON-RPC sur leur entrée, avec le même
environnement, et parlent aux mêmes faux hubs (ci-dessous, 127.0.0.1 seulement), lancés l'un
après l'autre. Comparés : sortie standard (à l'octet près), erreur standard, code de sortie, et
les requêtes reçues par les faux hubs (ligne de requête, en-têtes dans l'ordre et à la casse
près, corps).

Phase 1 (faux hubs) : configuration (HUB_URL, jetons, fichier de jeton, AC, limite), lignes de
l'entrée (JSON invalide, fins de ligne, UTF-8 invalide, notifications), adresses (normalisation,
requête et fragment existants, IPv4 abrégée, IPv6, identifiants dans l'adresse, hôte absent,
schéma inconnu, port invalide), réponses du hub (JSON relu et remis en forme, texte, octets
invalides, codes d'erreur connus et inconnus, troncatures, « chunked », sans longueur, corps
coupé, 100 Continue, réponse illisible, connexion fermée ou refusée, délai de 30 s), redirections
(301/302/303/307/308, POST, boucle au-delà de 10, autre hôte, schéma inconnu), HTTPS (AC du hub,
AC absente, nom faux, PEM invalide), puis ALEA appels tirés au hasard (arguments quelconques :
encodage de la requête et du corps) et ALEA corps JSON tirés au hasard (relecture et écriture
« pretty » de serde_json).

Phase 2 (--backoffice, vrai back-office Rust) : banc PostgreSQL 16 (banc.py preparer, BANC_DIR
propre), compte IA créé par l'administrateur (POST /api/v1/agents), une copie de la base par
côté ; chaque programme appelle les 18 outils du Rust et dépose des propositions. Comparés : sorties
(horodatages et identifiants masqués) et propositions enregistrées dans la base.

Écarts voulus (propose et help, faux dans mcp.rs, corrigés en C : CORRIGES de tools/mcp_tools.py,
décision du propriétaire du 29/11/2026) : ils sont vérifiés, pas ignorés. Phase 1 : chaque
différence doit être exactement celle de la correction (voir « écarts voulus » plus bas), et elle
doit apparaître. Phase 2 : côté Rust, toute proposition reste refusée (400) et l'aide introuvable
(404), aucune proposition en base ; côté C, les propositions valides sont enregistrées (genre, base,
params, titre, justification, pièces) et refusées sinon ; l'aide du C appelle /manuel (manuel des
opérateurs, propre au hub C), que le back-office Rust n'a pas : 404 lui aussi, même réponse que le
Rust à l'octet près, requête vers /manuel vérifiée. Que l'aide du C rende le manuel contre le hub C,
page publique Aide éteinte ou allumée, est vérifié par tools/essai_manuel.py (make essai-manuel).

Autre écart voulu, vérifié de la même façon (RETIRES de tools/mcp_tools.py, 27/12/2026) : l'outil
reports, que le Rust annonce et que le C n'annonce plus (sa route est refusée à un compte IA).
Phase 1 : il manque à tools/list et à --list-tools du C, et lui seul ; à son appel, le Rust lit
GET …/api/v1/reports, le C n'appelle pas le hub et répond « outil inconnu : reports ». Phase 2 :
même réponse du C, quelle que soit celle du back-office Rust.

Deux écarts voulus encore, vérifiés eux aussi (src/mcp_http.h, 27/12/2026) : le jeton ne part ni en
clair ni ailleurs. HUB_URL en http:// vers un autre hôte que ce poste (scénarios « clair ») : le Rust
tente la requête, le C répond CLAIR_REFUSE à chaque appel, sans connexion. Redirection vers un autre
hôte qui redirige chez lui (scénario « jeton_rendu ») : le Rust rend le jeton à cet hôte à la deuxième
étape, le C jamais. Le parcours complet du C est fait par tools/essai_ia_jeton.py.

    python3 -I tools/compare_mcp.py --rust …/rtkc-mcp --c build/mh-mcp-san [--backoffice …/backoffice]
"""
import argparse
import json
import os
import random
import re
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
from mcp_tools import CORRIGES, RETIRES  # noqa: E402  (tables des écarts voulus, partagées avec la génération)

VOULUS = tuple(CORRIGES)  # outils corrigés en C : écarts voulus avec le Rust
CHAMPS_PROPOSE = CORRIGES['propose']['c']['body']
CHEMIN_HELP = CORRIGES['help']['c']['path']  # /manuel : manuel des opérateurs du hub C

# Refus du C pour HUB_URL en http:// hors de ce poste (src/mcp.c), texte exact.
CLAIR_REFUSE = ("HUB_URL en http:// refusée : le jeton passerait en clair sur le réseau. Mettre l'adresse https:// du hub "
                "(HUB_CA_FILE : son autorité, si elle est privée) ; http:// n'est admis que vers ce poste (127.0.0.1, ::1 "
                "ou localhost)")

# Jeton d'essai (faux hubs seulement) : forme d'un jeton d'agent, aucune valeur réelle.
JETON = 'ai1.essai0000001.' + 'abcdefghijklmnopqrstuvwxyz0123456789ABCDEFG'


# ----------------------------------------------------------------------------- faux hub

def reponse(code, corps=b'', raison=None, entetes=None, longueur=True):
    if isinstance(corps, str):
        corps = corps.encode()
    r = f'HTTP/1.1 {code} {raison if raison is not None else "X"}\r\n'.encode()
    for k, v in (entetes or []):
        r += f'{k}: {v}\r\n'.encode()
    if longueur:
        r += f'content-length: {len(corps)}\r\n'.encode()
    return r + b'\r\n' + corps


class FauxHub:
    """Serveur HTTP(S) minimal : `script(req, n)` rend les octets à envoyer (ou une action :
    'muet' ne répond pas, 'fermer' ferme, ('lent', octets) envoie puis se tait)."""

    def __init__(self, tls=None):
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(64)
        self.port = self.s.getsockname()[1]
        self.tls = tls
        self.script = lambda req, n: reponse(200, '{}', 'OK')
        self.reqs = []
        self.verrou = threading.Lock()
        self.fin = False
        threading.Thread(target=self.boucle, daemon=True).start()

    def boucle(self):
        while not self.fin:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def client(self, c):
        try:
            c.settimeout(40)
            if self.tls:
                try:
                    c = self.tls.wrap_socket(c, server_side=True)
                except (OSError, ssl.SSLError):
                    c.close()
                    return
            data = b''
            while True:
                while b'\r\n\r\n' not in data:
                    d = c.recv(65536)
                    if not d:
                        return
                    data += d
                tete, data = data.split(b'\r\n\r\n', 1)
                lignes = tete.decode('latin-1').split('\r\n')
                n = 0
                for l in lignes[1:]:
                    k, _, v = l.partition(':')
                    if k.strip().lower() == 'content-length':
                        n = int(v.strip())
                while len(data) < n:
                    d = c.recv(65536)
                    if not d:
                        break
                    data += d
                corps, data = data[:n], data[n:]
                req = {'ligne': lignes[0], 'entetes': lignes[1:], 'corps': corps.decode('latin-1')}
                with self.verrou:
                    self.reqs.append(req)
                    k = len(self.reqs)
                r = self.script(req, k)
                if r == 'muet':
                    time.sleep(35)
                    return
                if r == 'fermer':
                    return
                if isinstance(r, tuple) and r[0] == 'lent':
                    c.sendall(r[1])
                    time.sleep(35)
                    return
                if isinstance(r, tuple) and r[0] == 'puis_fermer':
                    c.sendall(r[1])
                    return
                c.sendall(r)
        except (OSError, ssl.SSLError, ValueError):
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def fermer(self):
        self.fin = True
        self.s.close()


# ----------------------------------------------------------------------------- AC d'essai

def openssl(*a, cwd):
    subprocess.run(['openssl', *a], cwd=cwd, check=True, capture_output=True, timeout=60)


def fabriquer_ac(d):
    """AC d'essai et deux certificats de serveur : « bon » (127.0.0.1, localhost) et « autre »
    (autre.invalid seulement)."""
    openssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
            '-keyout', 'ac.key', '-out', 'ac.pem', '-days', '30', '-subj', '/CN=AC essai MCP', cwd=d)
    for nom, san in (('bon', 'IP:127.0.0.1,DNS:localhost'), ('autre', 'DNS:autre.invalid')):
        openssl('req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-keyout',
                f'{nom}.key', '-out', f'{nom}.csr', '-subj', f'/CN={nom}', cwd=d)
        (d / f'{nom}.ext').write_text(f'subjectAltName={san}\nbasicConstraints=CA:FALSE\n'
                                      'extendedKeyUsage=serverAuth\n')
        openssl('x509', '-req', '-in', f'{nom}.csr', '-CA', 'ac.pem', '-CAkey', 'ac.key',
                '-CAcreateserial', '-out', f'{nom}.pem', '-days', '30', '-extfile', f'{nom}.ext', cwd=d)
    ctxs = {}
    for nom in ('bon', 'autre'):
        c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        c.load_cert_chain(str(d / f'{nom}.pem'), str(d / f'{nom}.key'))
        ctxs[nom] = c
    return ctxs


# ----------------------------------------------------------------------------- exécution

def lancer(binaire, env, entree, delai=200):
    e = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8',
         'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'}
    e.update({k: v for k, v in env.items() if v is not None})
    p = subprocess.run([binaire], input=entree, env=e, capture_output=True, timeout=delai)
    return p.returncode, p.stdout, p.stderr


def appel(nom, args=None, id_=1):
    m = {'jsonrpc': '2.0', 'id': id_, 'method': 'tools/call', 'params': {'name': nom}}
    if args is not None:
        m['params']['arguments'] = args
    return json.dumps(m, ensure_ascii=False)


def entree_de(lignes):
    out = b''
    for l in lignes:
        out += (l if isinstance(l, bytes) else l.encode()) + b'\n'
    return out


# ----------------------------------------------------------------------------- scénarios

def ok_json(corps):
    return lambda req, n: reponse(200, corps, 'OK', [('content-type', 'application/json')])


def redirige(code, cible_fn, final=None):
    """Première requête : redirection `code` vers cible_fn(req) ; ensuite `final`."""
    def f(req, n):
        if n == 1:
            return reponse(code, '', 'R', [('location', cible_fn(req))])
        return final(req, n) if final else reponse(200, json.dumps({'vu': req['ligne']}), 'OK')
    return f


GROS = json.dumps({'liste': [{'n': i, 'nom': 'é' * (i % 7), 'v': i * 0.1} for i in range(4000)]})
PROFOND = '[' * 200 + ']' * 200
TOUS = ['brief', 'bases', 'base', 'qc', 'sky', 'rtk', 'hybrid', 'network', 'stream_health', 'alerts',
        'rtcm_stats', 'rover_stats', 'ssr', 'reports', 'search', 'help', 'proposals', 'propose']


def scenarios(ac):
    S = {}
    tous = [appel(t, {'mountpoint': 'SRC', 'hours': 6, 'limit': 5, 'q': 'gnss', 'status': 'pending',
                      'kind': 'note', 'reason': 'essai', 'payload': {'a': [1, 2]}, 'title': 'T é',
                      'rationale': 'R', 'params': {'state': 'active'}, 'evidence': [1, {'b': None}]}, i)
            for i, t in enumerate(TOUS)]
    # --- configuration
    S['config_sans_url'] = {'env': {}, 'lignes': [appel('brief')]}
    S['config_sans_jeton'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'}, 'lignes': [appel('brief')], 'jeton': None}
    S['config_jeton_vide_sans_fichier'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN': '  '},
                                           'lignes': [appel('brief')], 'jeton': None}
    S['config_jeton_pas_agent'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN': 'eyJ.abc'},
                                   'lignes': [appel('brief')], 'jeton': None}
    S['config_jeton_espaces'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN': '\t ' + JETON + ' \n'},
                                 'lignes': [appel('brief')], 'jeton': None}
    S['config_fichier_jeton'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN_FILE': '{D}/jeton'},
                                 'fichiers': {'jeton': (JETON + '\n').encode()}, 'lignes': [appel('brief')], 'jeton': None}
    S['config_fichier_jeton_absent'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN_FILE': '{D}/absent'},
                                        'lignes': [appel('brief')], 'jeton': None}
    S['config_fichier_jeton_dossier'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN_FILE': '{D}'},
                                         'lignes': [appel('brief')], 'jeton': None}
    S['config_fichier_jeton_latin1'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN_FILE': '{D}/jeton'},
                                        'fichiers': {'jeton': b'ai1.\xe9t\xe9'}, 'lignes': [appel('brief')], 'jeton': None}
    S['config_jeton_vide_fichier'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_TOKEN': '',
                                              'RTKC_TOKEN_FILE': '{D}/jeton'},
                                      'fichiers': {'jeton': (' ' + JETON).encode()}, 'lignes': [appel('brief')], 'jeton': None}
    S['config_ac_absente'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{D}/absent.pem'},
                              'lignes': [appel('brief')]}
    S['config_ac_invalide'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{D}/ac.pem'},
                               'fichiers': {'ac.pem': b'-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n'},
                               'lignes': [appel('brief')]}
    S['config_ac_vide'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{D}/ac.pem'},
                           'fichiers': {'ac.pem': b''}, 'lignes': [appel('brief')]}
    for v in ('abc', '+40', '-1', '0', '18446744073709551616', ' 40', '40 ', '٤٠'):
        S[f'config_max_{v.strip() or "x"}'.replace('+', 'plus').replace('-', 'moins')
          .replace(' ', '')] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_MCP_MAX_CHARS': v},
                                'script': ok_json(GROS[:3000]), 'lignes': [appel('bases')]}
    S['config_max_ecrase'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_MCP_MAX_CHARS': '41'},
                              'script': ok_json('"' + 'é' * 100 + '"'), 'lignes': [appel('bases')]}
    S['list_tools'] = {'env': {}, 'args': ['--list-tools'], 'lignes': []}
    S['list_tools_avec_autres'] = {'env': {}, 'args': ['x', '--list-tools', 'y'], 'lignes': [appel('brief')]}
    # --- lignes de l'entrée
    S['protocole'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'}, 'lignes': [
        '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}',
        '{"jsonrpc":"2.0","method":"notifications/initialized"}',
        '{"jsonrpc":"2.0","id":"deux","method":"tools/list"}',
        '{"jsonrpc":"2.0","id":null,"method":"ping"}',
        '{"jsonrpc":"2.0","id":[1,{"b":2,"a":1}],"method":"ping"}',
        '{"jsonrpc":"2.0","id":18446744073709551615,"method":"ping"}',
        '{"jsonrpc":"2.0","id":-9223372036854775808,"method":"ping"}',
        '{"jsonrpc":"2.0","id":1.5e300,"method":"ping"}',
        '{"jsonrpc":"2.0","id":0.1,"method":"ping"}',
        '{"jsonrpc":"2.0","id":1e2,"method":"ping"}',
        '{"jsonrpc":"2.0","id":-0.0,"method":"ping"}',
        '{"jsonrpc":"2.0","id":3,"method":"inconnue/é"}',
        '{"jsonrpc":"2.0","id":4,"method":7}',
        '{"jsonrpc":"2.0","id":5}',
        '{"id":6,"method":"tools/call"}',
        '{"id":7,"method":"tools/call","params":[1]}',
        '{"id":8,"method":"tools/call","params":{"name":"outil-inconnu\\u0000\\"x"}}',
        '{"id":9,"method":"tools/call","params":{"name":"qc","arguments":"pas un objet"}}',
        '{"id":10,"method":"tools/call","params":{"name":"qc","arguments":{"mountpoint":"../x"}}}',
        '{"id":11,"method":"tools/call","params":{"name":"qc","arguments":{"mountpoint":""}}}',
        '{"id":12,"method":"tools/call","params":{"name":"qc","arguments":{"mountpoint":"é"}}}',
        '{"id":13,"method":"tools/call","params":{"name":"qc","arguments":{"mountpoint":42}}}',
        '[{"id":14,"method":"ping"}]', '42', '"ping"', 'null',
        '{"id":15,"method":"ping","id":16}',
        '{"method":"ping","method":"initialize","id":17}',
        '{"id":"\\ud83d\\ude00 \\u00e9\\t\\/","method":"ping"}',
    ]}
    S['json_invalide'] = {'env': {}, 'lignes': [
        '{', '[1,2', '{"a":}', 'tru', 'nul', '"\\ud800"', '"\\ud800\\u0041"', '"\\udc00"', '1e999', '-1e999',
        '{"a":1}x', '{"a":1} ', '{"a" 1}', '{a:1}', "{'a':1}", '[1,]', '{"a":1,}', '01', '-', '1.', '1e', '1e+',
        '.5', '+1', '"\\x"', '"\\u12"', '"a\tb"', '"a\x01b"', '[' * 127 + ']' * 127, '[' * 128 + ']' * 128,
        '[' * 129 + ']' * 129, '{"a":' * 130, '\ufeff{"id":1,"method":"ping"}', '{"id":1,"method":"ping"}\x00',
        '1' * 400, '-' + '9' * 30, '0.' + '1' * 400 + 'e-400', '123456789012345678901234567890e-10',
        '{"a":1e-400}', '[1e308, 2e308]', '"\\u0000"', '"' + 'é' * 10 + '\\', '[1 2]', '{"a":1 "b":2}',
        '[true,false,null,"x",{},[]]x',
    ]}
    S['lignes'] = {'env': {}, 'brut': b'\n\r\n   \n\t\x0b\x0c\n\xc2\xa0\xe2\x80\x83\n'
                   b'{"id":1,"method":"ping"}\r\n'
                   b'{"id":2,"method":"ping"}\r\r\n'
                   b'\r{"id":3,"method":"ping"}\n'
                   b'  {"id":4,"method":"ping"}  \t\n'
                   b'{"id":5,"method":"ping"}'}
    S['ligne_utf8_invalide'] = {'env': {}, 'brut': b'{"id":1,"method":"ping"}\n{"id":2,"x":"\xff"}\n'
                                b'{"id":3,"method":"ping"}\n'}
    S['ligne_utf8_tronque'] = {'env': {}, 'brut': b'{"id":1,"method":"ping"}\n\xe2\x82'}
    S['ligne_surrogat_cesu'] = {'env': {}, 'brut': b'{"id":1,"method":"ping"}\n"\xed\xa0\x80"\n{"id":2,"method":"ping"}\n'}
    S['ligne_longue'] = {'env': {}, 'lignes': ['{"id":1,"method":"ping","x":"' + 'a' * 300000 + '"}']}
    # --- adresses (sans l'outil reports, retiré du C : le scénario outil_retire le vérifie à part ; avec
    # une adresse à requête ou à fragment, sa requête ne se distinguerait plus des autres)
    adr = [appel('qc', {'mountpoint': 'SRC', 'hours': [1, 'a b']}),
           appel('alerts', {'mountpoint': 'a&b é+/?#', 'limit': 2.0, 'state': None}),
           appel('propose', {'kind': 'note', 'reason': 'r', 'payload': {'x': 1}, 'title': 't', 'rationale': 'r'}),
           appel('search', {'q': 'é "x" <>%20 \u00a0\u2028\U0001f600 ~*\'()!'}),
           appel('help', {'q': ''}), appel('alerts', {}), appel('base', {'mountpoint': '..'}),
           appel('base', {'mountpoint': '.'}), appel('base', {'mountpoint': 'a.b-c_D9'})]
    for nom, url in (('simple', 'http://127.0.0.1:{A}'), ('barre', 'http://127.0.0.1:{A}///'),
                     ('casse', 'HTTP://LocalHost:{A}/x/'), ('ipv4_courte', 'http://127.1:{A}'),
                     ('ipv4_hexa', 'http://0x7f.0.0.1:{A}'), ('ipv4_octal', 'http://0177.0.0.01:{A}'),
                     ('ipv4_entier', 'http://2130706433:{A}'), ('point_final', 'http://localhost.:{A}'),
                     ('sans_schema', 'localhost:{A}'), ('ipv6_refus', 'http://[::1]:1'),
                     ('ipv6_long', 'http://[0:0:0:0:0:0:0:1]:1/'), ('ipv6_v4', 'http://[::ffff:127.0.0.1]:1'),
                     ('ftp', 'ftp://x'), ('nope', 'nope'), ('vide', ''), ('port_trop_grand', 'http://127.0.0.1:99999'),
                     ('port_defaut', 'http://127.0.0.1:80'), ('port_zero_tete', 'http://127.0.0.1:0{A}'),
                     ('requete_fragment', 'http://127.0.0.1:{A}/p?x=1#f'), ('requete', 'http://127.0.0.1:{A}/p?x=1&y'),
                     ('requete_vide', 'http://127.0.0.1:{A}/p?'), ('identifiants', 'http://u:p@127.0.0.1:{A}'),
                     ('identifiant_seul', 'http://u%40x@127.0.0.1:{A}'), ('mdp_seul', 'http://:p%3a@127.0.0.1:{A}'),
                     ('identifiants_utf8', 'http://é:ü @127.0.0.1:{A}'), ('chemin_points', 'http://127.0.0.1:{A}/a/b/../../c/./'),
                     ('chemin_encode', 'http://127.0.0.1:{A}/%2e%2E/é x|`{{}}'), ('antislash', 'http:\\\\127.0.0.1:{A}\\p'),
                     ('espaces', '  http://127.0.0.1:{A}  '), ('tab', 'http://127.0.0.1:{A}/a\tb'),
                     ('https_sur_http', 'https://127.0.0.1:{A}'), ('hote_vide', 'http://:{A}'),
                     ('hote_interdit', 'http://a<b:{A}'), ('hote_idna', 'http://exämple.invalid:{A}'),
                     ('hote_pourcent', 'http://%6c%6fcalhost:{A}'), ('ipv4_invalide', 'http://1.2.3.4.5'),
                     ('ipv4_256', 'http://256.0.0.1'), ('mailto', 'mailto:a@b'), ('data', 'data:text/plain,x'),
                     ('relatif', '/api'), ('schema_seul', 'http:'), ('schema_barres', 'http://'),
                     ('file', 'file:///tmp/x'), ('ws', 'ws://127.0.0.1:{A}'),
                     ('anarchiste', 'web+demo:/..//x'), ('anarchiste_base', 'web+demo:/.//'),
                     ('opaque', 'urn:x:y'), ('opaque_espace', 'urn:x y  '),
                     ('file_localhost', 'file://localhost/a/../b?q#f'), ('file_hote', 'FILE://h.x/p'),
                     ('file_court', 'file:x'), ('file_antislash', 'file:\\\\h\\a')):
        # « http: » et « http:// » : le chemin y tient lieu d'hôte (« api »)
        S[f'url_{nom}'] = {'env': {'HUB_URL': url}, 'clair': nom in ('point_final', 'ipv6_v4', 'schema_seul', 'schema_barres'),
                           'connu': ('hôte non ASCII : le Rust le convertit (IDNA, punycode) et tente la '
                                     'connexion, le C le refuse (« builder error ») sans rien envoyer')
                           if nom == 'hote_idna' else None, 'script': lambda req, n: reponse(200, json.dumps({'cible': req['ligne']}), 'OK'),
                           'lignes': adr}
    # --- réponses du hub
    def corps_fixe(code, corps, raison='X', **kw):
        return lambda req, n: reponse(code, corps, raison, **kw)
    rep = {
        'json': ok_json('{"b":[1,2.5,{"z":null,"a":"\\u00e9"}],"a":18446744073709551615,"c":-9223372036854775808,'
                        '"d":1e300,"e":0.1,"f":-0.0,"g":1E2,"h":"\\ud83d\\ude00\\n\\"\\\\\\/\\u001f\\u007f","i":{},"j":[],'
                        '"k":[[]],"l":[{}],"m":123456789012345678901234567890,"n":5e-324,"o":1.7976931348623157e308}'),
        'json_dupliques': ok_json('{"a":1,"b":2,"a":{"x":3}}'),
        'json_espaces': ok_json(' \n\t {"a" : [ 1 , 2 ] } \r\n '),
        'json_scalaire': ok_json('42'), 'json_chaine': ok_json('"texte"'), 'json_null': ok_json('null'),
        'json_profond': ok_json(PROFOND), 'json_127': ok_json('[' * 127 + ']' * 127),
        'json_128': ok_json('[' * 128 + ']' * 128),
        'json_suivi': ok_json('{"a":1} {"b":2}'), 'json_bom': ok_json('\ufeff{"a":1}'),
        'texte': corps_fixe(200, 'pas du JSON é\r\n\x00fin', 'OK'),
        'vide': corps_fixe(200, '', 'OK'),
        'latin1': corps_fixe(200, b'caf\xe9 \xff\xfe \xc3\x28 \xed\xa0\x80 \xf4\x90\x80\x80 \xe2\x82', 'OK'),
        'latin1_json': corps_fixe(200, b'{"a":"\xe9"}', 'OK'),
        'gros': ok_json(GROS), 'gros_texte': corps_fixe(200, 'é' * 70000, 'OK'),
        'c201': corps_fixe(201, '{"cree":true}', 'Created'), 'c204': corps_fixe(204, '', 'No Content', longueur=False),
        'c299': corps_fixe(299, '"x"', 'Bizarre'),
        'e300': corps_fixe(300, 'choix', 'Multiple'), 'e304': corps_fixe(304, '', 'NM', longueur=False),
        'e400': corps_fixe(400, '{"error":"requête invalide"}', 'Bad Request'),
        'e401': corps_fixe(401, '{"error":"jeton"}', 'Unauthorized'), 'e403': corps_fixe(403, 'interdit', 'Forbidden'),
        'e404': corps_fixe(404, '', 'Not Found'), 'e418': corps_fixe(418, 'théière', 'I am'),
        'e429': corps_fixe(429, 'lent', 'TMR'), 'e451': corps_fixe(451, 'x', 'x'), 'e499': corps_fixe(499, 'x', 'x'),
        'e500': corps_fixe(500, 'é' * 600, 'ISE'), 'e503': corps_fixe(503, b'\xff' * 10, 'x'),
        'e599': corps_fixe(599, 'x', 'x'), 'e999': corps_fixe(999, 'x', 'x'), 'e100x': corps_fixe(600, 'x', 'x'),
        'e000': corps_fixe(0, 'x', 'x'), 'e1000': corps_fixe(1000, 'x', 'x'), 'e_2xx': corps_fixe(200, '', ''),
        'statut_sans_raison': lambda req, n: b'HTTP/1.1 200\r\ncontent-length: 2\r\n\r\n{}',
        'http10': lambda req, n: b'HTTP/1.0 200 OK\r\ncontent-length: 2\r\n\r\n[]',
        'http11_sans_longueur': ('puis_fermer', b'HTTP/1.1 200 OK\r\n\r\n{"fin":"fermeture"}'),
        'http10_sans_longueur': ('puis_fermer', b'HTTP/1.0 200 OK\r\n\r\n{"fin":"fermeture"}'),
        'chunked': lambda req, n: (b'HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\n'
                                   b'3\r\n{"a\r\nB;ext=1\r\n":[1,2,3,4]\r\n1\r\n}\r\n0\r\nx-fin: 1\r\n\r\n'),
        'chunked_majuscules': lambda req, n: (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n'
                                              b'2\r\n{}\r\n0\r\n\r\n'),
        'chunked_coupe': ('puis_fermer', b'HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\n5\r\n{"a"'),
        'chunked_invalide': ('puis_fermer', b'HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\nzz\r\n{}\r\n0\r\n\r\n'),
        'chunked_404': lambda req, n: (b'HTTP/1.1 404 NF\r\ntransfer-encoding: chunked\r\n\r\n'
                                       b'4\r\nabsc\r\n0\r\n\r\n'),
        'corps_coupe': ('puis_fermer', b'HTTP/1.1 200 OK\r\ncontent-length: 100\r\n\r\n{"a":1}'),
        'corps_coupe_500': ('puis_fermer', b'HTTP/1.1 500 E\r\ncontent-length: 100\r\n\r\nerreur'),
        'corps_trop_long': lambda req, n: b'HTTP/1.1 200 OK\r\ncontent-length: 2\r\n\r\n{}EXTRA',
        'longueurs_doubles': lambda req, n: b'HTTP/1.1 200 OK\r\ncontent-length: 2\r\ncontent-length: 2\r\n\r\n{}',
        'longueurs_differentes': ('puis_fermer', b'HTTP/1.1 200 OK\r\ncontent-length: 2\r\ncontent-length: 3\r\n\r\n{}x'),
        'longueur_invalide': ('puis_fermer', b'HTTP/1.1 200 OK\r\ncontent-length: +2\r\n\r\n{}'),
        'longueur_liste': ('puis_fermer', b'HTTP/1.1 200 OK\r\ncontent-length: 2, 2\r\n\r\n{}'),
        'chunked_et_longueur': lambda req, n: (b'HTTP/1.1 200 OK\r\ncontent-length: 50\r\ntransfer-encoding: chunked\r\n\r\n'
                                               b'2\r\n{}\r\n0\r\n\r\n'),
        'continue': lambda req, n: b'HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\ncontent-length: 2\r\n\r\n{}',
        'continue_deux': lambda req, n: (b'HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 102 Processing\r\nx: y\r\n\r\n'
                                         b'HTTP/1.1 201 C\r\ncontent-length: 2\r\n\r\n[]'),
        'en_tete_plie': ('puis_fermer', b'HTTP/1.1 200 OK\r\nx-a: 1\r\n  suite\r\ncontent-length: 2\r\n\r\n{}'),
        'en_tete_sans_deux_points': ('puis_fermer', b'HTTP/1.1 200 OK\r\nmauvais\r\ncontent-length: 2\r\n\r\n{}'),
        'lf_seuls': lambda req, n: b'HTTP/1.1 200 OK\ncontent-length: 2\n\n{}',
        'statut_illisible': ('puis_fermer', b'HTTP/1.1 2x0 OK\r\ncontent-length: 2\r\n\r\n{}'),
        'pas_http': ('puis_fermer', b'SSH-2.0-OpenSSH\r\n'),
        'http2': ('puis_fermer', b'HTTP/2 200\r\ncontent-length: 2\r\n\r\n{}'),
        'http09': ('puis_fermer', b'{"a":1}'),
        'ferme': 'fermer', 'en_tetes_coupes': ('puis_fermer', b'HTTP/1.1 200 OK\r\ncontent-le'),
        # hyper : refus quand une lecture laisse plus de 417 792 octets sans fin des en-têtes ; entre
        # cette borne et environ le double, l'issue dépend du découpage des lectures (non comparé).
        'en_tetes_enormes': ('puis_fermer', b'HTTP/1.1 200 OK\r\n' + b'x-a: ' + b'b' * 300000 + b'\r\ncontent-length: 2\r\n\r\n{}'),
        'en_tetes_trop_gros': ('puis_fermer', b'HTTP/1.1 200 OK\r\n' + b'x-a: ' + b'b' * 4000000 + b'\r\n\r\n{}'),
        'cent_en_tetes': lambda req, n: (b'HTTP/1.1 200 OK\r\n' + b''.join(b'x-%d: %d\r\n' % (i, i) for i in range(99))
                                         + b'content-length: 2\r\n\r\n{}'),
        'trop_en_tetes': ('puis_fermer', b'HTTP/1.1 200 OK\r\n' + b''.join(b'x-%d: %d\r\n' % (i, i) for i in range(101))
                          + b'content-length: 2\r\n\r\n{}'),
        'connexion_close': lambda req, n: b'HTTP/1.1 200 OK\r\nconnection: close\r\ncontent-length: 2\r\n\r\n{}',
        'muet': 'muet', 'corps_lent': ('lent', b'HTTP/1.1 200 OK\r\ncontent-length: 10\r\n\r\n{"a"'),
    }
    for nom, s in rep.items():
        f = s if callable(s) else (lambda v: (lambda req, n: v))(s)
        lignes = [appel('bases'), appel('propose', {'kind': 'k', 'reason': 'r', 'mountpoint': 'M'}, 2)]
        if nom in ('muet', 'corps_lent'):
            lignes = [appel('bases')]
        S[f'rep_{nom}'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'}, 'script': f, 'lignes': lignes}
    # --- redirections
    for code in (301, 302, 303, 307, 308):
        S[f'redir_{code}'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                              'script': redirige(code, lambda req: '/ailleurs?x=1#frag'),
                              'lignes': [appel('bases'), appel('propose', {'kind': 'k', 'reason': 'r'}, 2)]}
        S[f'redir_{code}_hote'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                                   'script': redirige(code, lambda req: 'http://localhost:{B}/autre'),
                                   'script_b': lambda req, n: reponse(200, json.dumps({'b': req['ligne']}), 'OK'),
                                   'lignes': [appel('bases'), appel('propose', {'kind': 'k', 'reason': 'r'}, 2)]}
    S['redir_hote_puis_chez_lui'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'}, 'jeton_rendu': True,
                                     'script': redirige(302, lambda req: 'http://localhost:{B}/1'),
                                     'script_b': lambda req, n: reponse(302, '', 'X', [('location', '/2')]) if n == 1
                                     else reponse(200, '{"fin":1}', 'OK'), 'lignes': [appel('bases')]}
    S['redir_relative'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}/racine/'},
                           'script': redirige(302, lambda req: '../x/./y?z'), 'lignes': [appel('alerts', {'limit': 3})]}
    # --- outil retiré du C (RETIRES) : le Rust lit sa route, le C répond « outil inconnu » sans appel
    S['outil_retire'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                         'script': lambda req, n: reponse(200, json.dumps(req), 'OK'),
                         'lignes': [appel('reports', {'limit': 3}), appel('bases', None, 2), appel('reports', {}, 3)]}
    S['redir_sans_location'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                                'script': corps_fixe(302, 'pas de location'), 'lignes': [appel('bases')]}
    S['redir_location_vide'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                                'script': redirige(302, lambda req: ''), 'lignes': [appel('bases')]}
    S['redir_location_invalide'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                                    'script': redirige(302, lambda req: 'http://[::1'), 'lignes': [appel('bases')]}
    S['redir_location_utf8'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                                'script': lambda req, n: (reponse(302, '', 'R', [('location', '/é x')]) if n == 1
                                                          else reponse(200, json.dumps({'vu': req['ligne']}), 'OK')),
                                'lignes': [appel('bases')]}
    S['redir_location_octets'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                                  'script': lambda req, n: (b'HTTP/1.1 302 R\r\nlocation: /\xe9\xff\r\ncontent-length: 0\r\n\r\n'
                                                            if n == 1 else reponse(200, json.dumps({'vu': req['ligne']}), 'OK')),
                                  'lignes': [appel('bases')]}
    S['redir_ftp'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                      'script': redirige(302, lambda req: 'ftp://127.0.0.1/x'), 'lignes': [appel('bases')]}
    S['redir_boucle'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                         'script': lambda req, n: reponse(302, '', 'R', [('location', f'/boucle/{n}')]),
                         'lignes': [appel('bases'), appel('propose', {'kind': 'k', 'reason': 'r'}, 2)]}
    S['redir_dix'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                      'script': lambda req, n: (reponse(302, '', 'R', [('location', f'/r/{n}')]) if n <= 10
                                                else reponse(200, '{"fin":1}', 'OK')),
                      'lignes': [appel('bases')]}
    S['redir_onze'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                       'script': lambda req, n: (reponse(302, '', 'R', [('location', f'/r/{n}')]) if n <= 11
                                                 else reponse(200, '{"fin":1}', 'OK')),
                       'lignes': [appel('bases')]}
    S['redir_refus'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                        'script': redirige(307, lambda req: 'http://127.0.0.1:1/x'), 'lignes': [appel('bases')]}
    S['redir_identifiants'] = {'env': {'HUB_URL': 'http://u:p@127.0.0.1:{A}'},
                               'script': redirige(302, lambda req: 'http://v:q@127.0.0.1:{A}/y'), 'lignes': [appel('bases')]}
    S['redir_https'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'HUB_CA_FILE': '{AC}'},
                        'script': redirige(302, lambda req: 'https://127.0.0.1:{T}/tls'),
                        'script_t': lambda req, n: reponse(200, json.dumps({'tls': req['ligne']}), 'OK'),
                        'lignes': [appel('bases')]}
    S['redir_https_vers_http'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{AC}'},
                                  'script_t': redirige(302, lambda req: 'http://127.0.0.1:{A}/clair'),
                                  'lignes': [appel('bases')]}
    S['redir_puis_404'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                           'script': redirige(301, lambda req: '/x', lambda req, n: reponse(404, 'non', 'NF')),
                           'lignes': [appel('bases')]}
    # --- HTTPS
    S['tls_ac'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{AC}'}, 'lignes': tous[:4]}
    S['tls_ac_localhost'] = {'env': {'HUB_URL': 'https://localhost:{T}', 'HUB_CA_FILE': '{AC}'}, 'lignes': tous[:2]}
    S['tls_ac_double'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{D}/deux.pem'},
                          'fichiers_ac': 2, 'lignes': [appel('bases')]}
    S['tls_ac_texte_autour'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{D}/autour.pem'},
                                'fichiers_ac': 'autour', 'lignes': [appel('bases')]}
    S['tls_sans_ac'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}'}, 'lignes': [appel('bases')]}
    S['tls_nom_faux'] = {'env': {'HUB_URL': 'https://127.0.0.1:{X}', 'HUB_CA_FILE': '{AC}'}, 'lignes': [appel('bases')]}
    S['tls_vers_http'] = {'env': {'HUB_URL': 'https://127.0.0.1:{A}', 'HUB_CA_FILE': '{AC}'}, 'lignes': [appel('bases')]}
    S['http_vers_tls'] = {'env': {'HUB_URL': 'http://127.0.0.1:{T}'}, 'lignes': [appel('bases')]}
    S['tls_chunked'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{AC}'},
                        'script_t': rep['chunked'], 'lignes': [appel('bases')]}
    S['tls_coupe'] = {'env': {'HUB_URL': 'https://127.0.0.1:{T}', 'HUB_CA_FILE': '{AC}'},
                      'script_t': (lambda v: (lambda req, n: v))(rep['http11_sans_longueur']), 'lignes': [appel('bases')]}
    # --- tous les outils, faux hub qui renvoie la requête vue
    S['tous_les_outils'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                            'script': lambda req, n: reponse(200, json.dumps(req), 'OK'), 'lignes': tous}
    S['tous_sans_arguments'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                                'script': lambda req, n: reponse(200, json.dumps(req), 'OK'),
                                'lignes': [appel(t, None, i) for i, t in enumerate(TOUS)]}
    return S


# ----------------------------------------------------------------------------- aléatoire

def valeur_alea(r, prof=0):
    k = r.randrange(9 if prof < 3 else 6)
    if k == 0:
        return None
    if k == 1:
        return r.random() < 0.5
    if k == 2:
        return r.choice([0, -1, 1, 2 ** 63 - 1, -2 ** 63, 2 ** 64 - 1, r.randrange(-10 ** 6, 10 ** 6)])
    if k == 3:
        return r.choice([0.5, -0.0, 1e300, 1e-300, 0.1, 1 / 3, r.uniform(-1e6, 1e6), 1e21, 1e-7, 123456.789e3])
    if k in (4, 5):
        return chaine_alea(r)
    if k == 6:
        return [valeur_alea(r, prof + 1) for _ in range(r.randrange(4))]
    return {chaine_alea(r): valeur_alea(r, prof + 1) for _ in range(r.randrange(4))}


ALPHA = 'aZ09 _-.~!*\'();:@&=+$,/?#[]%"<>\\^`{|}\t\n\r\x00\x7féü€\u2028\U0001f600'


def chaine_alea(r):
    return ''.join(r.choice(ALPHA) for _ in range(r.randrange(8)))


def appels_alea(r, n):
    lignes = []
    for i in range(n):
        t = r.choice(TOUS)
        args = {}
        for k in ('mountpoint', 'hours', 'limit', 'state', 'q', 'status', 'kind', 'reason', 'payload', 'autre',
                  'title', 'rationale', 'params', 'evidence'):
            if r.random() < 0.5:
                args[k] = valeur_alea(r)
        if r.random() < 0.5 and 'mountpoint' in args:
            args['mountpoint'] = r.choice(['SRC', 'a.b', '..', 'X-1_y', 'é'])
        lignes.append(appel(t, args, i))
    return lignes


def json_alea(r, prof=0):
    """Texte JSON (parfois invalide) écrit à la main : nombres et chaînes de toutes formes."""
    k = r.randrange(10 if prof < 4 else 6)
    if k == 0:
        return r.choice(['null', 'true', 'false', 'nul', 'True'])
    if k == 1:
        return r.choice(['0', '-0', '1', '-1', '18446744073709551615', '18446744073709551616', '-9223372036854775808',
                         '-9223372036854775809', '1.0', '1e2', '1E+2', '1e-2', '0.1', '2.2250738585072014e-308',
                         '4.9e-324', '2e-324', '1.7976931348623157e308', '1.8e308', '00', '1.', '.1', '-',
                         '123456789012345678901234567890', '0.30000000000000004', '9007199254740993',
                         '1' + '0' * 30 + 'e-30', '3.141592653589793238462643383279', '1e400', '-1e-400',
                         str(r.randrange(-10 ** 20, 10 ** 20)), repr(r.uniform(-1e10, 1e10)), f'{r.random():.17e}'])
    if k in (2, 3):
        s = ''.join(r.choice(['a', 'é', '\\n', '\\"', '\\\\', '\\/', '\\u00e9', '\\ud83d\\ude00', '\\ud800', '\\u0000',
                              '\\x', ' ', '\u2028', '\\b\\f\\r\\t', '\\u001F', '\x7f', '\x01']) for _ in range(r.randrange(6)))
        return '"' + s + '"'
    if k in (4, 5):
        return r.choice(['[]', '{}', ' ', '[', '{', ',', ':'])
    if k in (6, 7):
        return '[' + ','.join(json_alea(r, prof + 1) for _ in range(r.randrange(4))) + ']'
    return '{' + ','.join(f'"{chaine_alea(r).replace(chr(92), "").replace(chr(34), "")}":{json_alea(r, prof + 1)}'
                          for _ in range(r.randrange(4))) + '}'


# ----------------------------------------------------------------------------- comparaison

def preparer_fichiers(sc, d, ac_dir):
    for nom, contenu in sc.get('fichiers', {}).items():
        (d / nom).write_bytes(contenu)
    fa = sc.get('fichiers_ac')
    if fa == 2:
        (d / 'deux.pem').write_bytes((ac_dir / 'bon.pem').read_bytes() + (ac_dir / 'ac.pem').read_bytes())
    elif fa == 'autour':
        (d / 'autour.pem').write_bytes(b'texte avant\n' + (ac_dir / 'ac.pem').read_bytes() + b'\nfin\n')


def env_c(env):
    """Renommage rtkc (docs/renommage-rtkc.md) : le C lit d'abord RTKC_* (son nom principal), le
    Rust RTKC_*. Le C reçoit donc chaque variable sous son nouveau nom ; l'ancien nom, accepté
    avec un avertissement, est essayé à part (tests/test_mcp.c, test_anciens_noms)."""
    return {('RTKC_' + k[len('RTKC_'):] if k.startswith('RTKC_') else k): v for k, v in env.items()}


def stderr_c(b):
    """Seul écart voulu de la sortie d'erreur : le C nomme ses variables RTKC_* (message « RTKC_TOKEN
    ou RTKC_TOKEN_FILE manquant ») ; ramené à l'ancien nom pour la comparaison."""
    return b.replace(b'RTKC_', b'RTKC_')


# Écart voulu de la réponse JSON-RPC (renommage rtkc) : texte exact attendu de chaque côté. Chacun
# est remplacé par la même marque, seulement du côté qui doit le dire : un C qui écrirait l'ancien
# texte (ou un Rust le nouveau) reste un écart ; tout le reste est comparé au bit près.
JETON_MANQUANT_RUST = b'"configuration : RTKC_TOKEN ou RTKC_TOKEN_FILE manquant"'
JETON_MANQUANT_C = b'"configuration : RTKC_TOKEN ou RTKC_TOKEN_FILE manquant"'
JETON_MANQUANT_MARQUE = b'"<configuration : jeton manquant, nom propre a chaque cote>"'


def stdout_cote(b, c):
    """Sortie standard avec l'écart voulu déclaré ramené à la marque commune."""
    return b.replace(JETON_MANQUANT_C if c else JETON_MANQUANT_RUST, JETON_MANQUANT_MARQUE)


def tourner(binaire, sc, hubs, d, ac_dir, c=False):
    rempl = {'{A}': str(hubs['A'].port), '{B}': str(hubs['B'].port), '{T}': str(hubs['T'].port),
             '{X}': str(hubs['X'].port), '{D}': str(d), '{AC}': str(ac_dir / 'ac.pem')}

    def r(v):
        for k, x in rempl.items():
            v = v.replace(k, x)
        return v
    for nom, cle in (('A', 'script'), ('B', 'script_b'), ('T', 'script_t'), ('X', 'script_x')):
        h = hubs[nom]
        with h.verrou:
            h.reqs = []
        s = sc.get(cle)
        if s is None:
            s = lambda req, n: reponse(200, json.dumps({'cible': req['ligne']}), 'OK')
        h.script = (lambda f: (lambda req, n: (lambda v: v.encode() if isinstance(v, str) and v not in ('muet', 'fermer') else v)(
            (lambda w: r(w.decode('latin-1')).encode('latin-1') if isinstance(w, bytes) else w)(f(req, n)))))(s)
    env = {k: r(v) for k, v in sc['env'].items()}
    if 'RTKC_TOKEN' not in env and sc.get('jeton', JETON) is not None:
        env['RTKC_TOKEN'] = JETON
    if c:
        env = env_c(env)
    entree = sc['brut'] if 'brut' in sc else entree_de(sc['lignes'])
    try:
        p = subprocess.run([binaire, *sc.get('args', [])], input=entree, capture_output=True, timeout=120,
                           env={'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8',
                                'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
                                'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1', **env})
    except subprocess.TimeoutExpired as x:
        p = argparse.Namespace(returncode='délai dépassé (120 s)', stdout=x.stdout or b'', stderr=x.stderr or b'')
    time.sleep(0.05)
    reqs = {}
    for nom in 'ABTX':
        with hubs[nom].verrou:
            reqs[nom] = list(hubs[nom].reqs)
    return {'code': p.returncode, 'stdout': stdout_cote(p.stdout, c),
            'stderr': stderr_c(p.stderr) if c else p.stderr, 'reqs': reqs}


def differences(a, b):
    e = []
    for k in ('code', 'stdout', 'stderr', 'reqs'):
        if k in a and a[k] != b[k]:
            if k in ('stdout', 'stderr'):
                la, lb = a[k].split(b'\n'), b[k].split(b'\n')
                for i in range(max(len(la), len(lb))):
                    x = la[i] if i < len(la) else b'<absent>'
                    y = lb[i] if i < len(lb) else b'<absent>'
                    if x != y:
                        e.append(f'{k} ligne {i + 1} : rust {x[:600]!r} / c {y[:600]!r}')
                        break
            elif k == 'reqs':
                for h in a[k]:
                    if a[k][h] != b[k][h]:
                        e.append(f'requêtes au faux hub {h} : rust {json.dumps(a[k][h], ensure_ascii=False)[:1500]} / '
                                 f'c {json.dumps(b[k][h], ensure_ascii=False)[:1500]}')
            else:
                e.append(f'{k} : rust {a[k]} / c {b[k]}')
    return e


# ----------------------------------------------------------------------------- écarts voulus
#
# propose et help sont faux dans mcp.rs et corrigés en C (CORRIGES de tools/mcp_tools.py,
# décision du propriétaire du 29/11/2026). Pour eux, l'égalité à l'octet n'est plus attendue :
# chaque différence doit être exactement celle que la correction produit, sinon c'est un écart.
#   - tools/list : les deux descripteurs (et eux seuls) diffèrent, chacun égal à la table ;
#   - --list-tools : les deux lignes de ces outils, et elles seules ;
#   - requête de help : GET <base>/manuel sans « q » au lieu de GET <base>/api/v1/help[?q=…] ;
#   - requête de propose : même ligne et mêmes en-têtes (sauf content-length, juste), corps
#     {kind, reason, mountpoint?, payload?} côté Rust et champs de NewProposal présents côté C,
#     tirés des arguments d'un même appel ;
#   - réponse à un appel help ou propose : la même, une fois la requête du Rust remplacée par
#     celle du C (faux hub qui renvoie la requête vue, ou adresse citée dans une erreur).
# Une requête de help ou de propose identique des deux côtés est aussi un écart (correction absente).

def corps_rust(args):
    a = args if isinstance(args, dict) else {}
    b = {'kind': a.get('kind'), 'reason': a.get('reason')}
    for k in ('mountpoint', 'payload'):
        if k in a:
            b[k] = a[k]
    return b


def corps_c(args):
    a = args if isinstance(args, dict) else {}
    return {k: a[k] for k in CHAMPS_PROPOSE if k in a}


def proche(a, b):
    """Égalité, réels à 1e-12 près : serde_json (sans float_roundtrip), et le C comme lui, relit
    un réel à un ulp près ; les arguments écrits par Python ne reviennent donc pas toujours au bit."""
    if isinstance(a, bool) or isinstance(b, bool) or a is None or b is None:
        return type(a) is type(b) and a == b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return a == b or abs(a - b) <= 1e-12 * max(abs(a), abs(b))
    if isinstance(a, dict) and isinstance(b, dict):
        return a.keys() == b.keys() and all(proche(a[k], b[k]) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(proche(x, y) for x, y in zip(a, b))
    return type(a) is type(b) and a == b


def appels_de(sc):
    """id JSON (texte canonique) → [(outil, arguments)], depuis les lignes de l'entrée."""
    if 'brut' in sc:
        lignes = sc['brut'].split(b'\n')
    else:
        lignes = [l if isinstance(l, bytes) else l.encode() for l in sc.get('lignes', [])]
    out = {}
    for l in lignes:
        try:
            m = json.loads(l.decode('utf-8'))
        except (ValueError, UnicodeDecodeError):
            continue
        if not isinstance(m, dict) or m.get('method') != 'tools/call' or 'id' not in m:
            continue
        pa = m.get('params') if isinstance(m.get('params'), dict) else {}
        nom = pa.get('name')
        out.setdefault(json.dumps(m['id'], sort_keys=True), []).append((nom, pa.get('arguments', {})))
    return out


def objets_outils(ligne):
    """[(début, fin, objet)] des descripteurs d'outils d'une réponse tools/list (octets)."""
    k = ligne.find(b'"tools":[')
    if k < 0:
        return []
    i = k + len(b'"tools":[')
    out = []
    while i < len(ligne) and ligne[i:i + 1] == b'{':
        d, j, chaine, ech = 0, i, False, False
        while j < len(ligne):
            c = ligne[j:j + 1]
            if chaine:
                if ech:
                    ech = False
                elif c == b'\\':
                    ech = True
                elif c == b'"':
                    chaine = False
            elif c == b'"':
                chaine = True
            elif c == b'{':
                d += 1
            elif c == b'}':
                d -= 1
                if d == 0:
                    break
            j += 1
        out.append((i, j + 1, json.loads(ligne[i:j + 1])))
        i = j + 2 if ligne[j + 1:j + 2] == b',' else j + 1
    return out


def descripteur(t):
    return {'name': t['name'], 'description': t['description'], 'inputSchema': t['schema']}


def requete_retiree(r):
    """Requête du Rust pour un outil retiré du C (RETIRES) : GET de son chemin, avec ou sans requête."""
    m = re.match(r'GET (\S*) HTTP/1\.1$', r['ligne'])
    return bool(m) and any(m.group(1).split('?')[0].split('#')[0].endswith(k['rust']['path']) for k in RETIRES.values())


def reponse_retiree(lc, nom):
    """Réponse du C à l'appel d'un outil retiré : l'erreur « outil inconnu », sans appel au hub."""
    try:
        j = json.loads(lc)
    except ValueError:
        return False
    return (isinstance(j, dict) and set(j) == {'jsonrpc', 'id', 'error'}
            and j['error'] == {'code': -32602, 'message': f'outil inconnu : {nom}'})


def ligne_tools_list(lr, lc):
    """Réponse tools/list du Rust où les descripteurs de help et propose (vérifiés égaux à
    l'entrée « rust » de la table) sont remplacés par les octets du C (vérifiés égaux à l'entrée
    « c ») et où le descripteur d'un outil retiré du C (RETIRES, vérifié égal à son entrée « rust »)
    est ôté ; None si ce n'en est pas une ou si un descripteur ne suit pas la table. Le reste de la
    ligne (autres outils, enveloppe) reste celui du Rust, comparé ensuite à l'octet."""
    orr, oc = objets_outils(lr), objets_outils(lc)
    # Outils retirés du C (RETIRES) : leur descripteur, vérifié égal à l'entrée « rust », est ôté
    # de la ligne du Rust avec sa virgule ; le C ne doit pas les annoncer.
    garde, retraits = [], []
    for a, b, o in orr:
        k = RETIRES.get(o.get('name'))
        if k is None:
            garde.append((a, b, o))
        elif o != descripteur(k['rust']):
            return None
        else:
            retraits.append((a, b))
    if not orr or len(garde) != len(oc) or any(p.get('name') in RETIRES for _, _, p in oc):
        return None
    for a, b in reversed(retraits):
        if lr[b:b + 1] == b',':
            lr = lr[:a] + lr[b + 1:]
        elif lr[a - 1:a] == b',':
            lr = lr[:a - 1] + lr[b:]
        else:
            lr = lr[:a] + lr[b:]
    orr = objets_outils(lr)
    if len(orr) != len(oc):
        return None
    out, fin = b'', 0
    for (a, b, o), (ca, cb, p) in zip(orr, oc):
        if o.get('name') in VOULUS:
            if o != descripteur(CORRIGES[o['name']]['rust']) or p != descripteur(CORRIGES[o['name']]['c']):
                return None
            out += lr[fin:a] + lc[ca:cb]
            fin = b
    return out + lr[fin:]


def ligne_liste_outils(l):
    for nom in VOULUS:
        r, c = CORRIGES[nom]['rust'], CORRIGES[nom]['c']
        if l == f'{r["name"]:<14} {r["description"]}'.encode():
            return f'{c["name"]:<14} {c["description"]}'.encode(), True
    return l, False


def cible_help(ligne):
    """Ligne de requête du Rust pour help → celle attendue du C (None si ce n'en est pas une)."""
    m = re.match(r'GET (\S*) HTTP/1\.1$', ligne)
    if not m:
        return None
    t = m.group(1).replace('/api/v1/help', CHEMIN_HELP, 1)
    t = re.sub(r'[?&]q=[^&]*$', '', t)
    return None if t == m.group(1) else f'GET {t} HTTP/1.1'


def requete_voulue(r, c, appels):
    """(outil, None) si la paire (Rust, C) est l'écart voulu ; (None, raison) sinon."""
    if r['ligne'].startswith('GET '):
        if cible_help(r['ligne']) == c['ligne'] and r['entetes'] == c['entetes'] and r['corps'] == c['corps']:
            return 'help', None
        return None, 'requête GET différente, hors correction de help'
    if not r['ligne'].startswith('POST ') or r['ligne'] != c['ligne']:
        return None, 'ligne de requête différente'
    he = lambda h: [x for x in h if not x.lower().startswith('content-length:')]
    if he(r['entetes']) != he(c['entetes']):
        return None, 'en-têtes différents (hors content-length)'
    cc = c['corps'].encode('latin-1')
    if f'content-length: {len(cc)}' not in c['entetes']:
        return None, 'content-length du C faux'
    try:
        jr, jc = json.loads(r['corps'].encode('latin-1')), json.loads(cc)
    except ValueError:
        return None, 'corps illisible'
    for nom, args in [x for v in appels.values() for x in v]:
        if nom != 'propose' or not proche(jr, corps_rust(args)) or not proche(jc, corps_c(args)):
            continue
        # champs communs (kind, mountpoint) : mêmes valeurs des deux côtés, au bit près
        if all(jr[k] == jc[k] and type(jr[k]) is type(jc[k]) for k in jr.keys() & jc.keys()):
            return 'propose', None
    return None, 'corps de proposition sans appel correspondant'


def doit_differer(r):
    """Requête du Rust que la correction change forcément (propose, ou help par son chemin)."""
    return (r['ligne'].startswith('POST ') and r['corps'] != '') or '/api/v1/help' in r['ligne'].split(' ')[1].split('#')[0]


def remplacer(v, a, b):
    if type(v) is type(a) and v == a:
        return b
    if isinstance(v, dict):
        return {k: remplacer(x, a, b) for k, x in v.items()}
    if isinstance(v, list):
        return [remplacer(x, a, b) for x in v]
    return v


def texte_de(ligne):
    """(avant, texte, après) d'une réponse tools/call à un seul contenu texte (octets), ou None."""
    i = ligne.find(b'"content":[{"text":')
    j = ligne.rfind(b',"type":"text"}]')
    if i < 0 or j < 0:
        return None
    try:
        t = json.loads(ligne[i + len(b'"content":[{"text":'):j])
    except ValueError:
        return None
    return ligne[:i], t, ligne[j:]


def reponse_voulue(lr, lc, paires):
    """Réponse à un appel help/propose : égale une fois les requêtes du Rust remplacées par celles du C."""
    a, b = texte_de(lr), texte_de(lc)
    if not a or not b or a[0] != b[0] or a[2] != b[2]:
        return False
    tr, tc = a[1], b[1]
    # erreur qui cite l'adresse : chemin de help corrigé
    t2 = re.sub(r'\(([^()]*)\)', lambda m: '(' + re.sub(r'[?&]q=[^&]*$', '', m.group(1).replace('/api/v1/help', CHEMIN_HELP, 1)) + ')', tr)
    if t2 == tc:
        return True
    # adresse dégénérée (« http: », « http:// ») : l'hôte vient du chemin, « api » d'un côté,
    # « manuel » de l'autre ; même texte hors des parenthèses, « help » côté Rust seulement.
    mr, mc = re.fullmatch(r'(.*)\(([^()]*)\)(.*)', tr, re.S), re.fullmatch(r'(.*)\(([^()]*)\)(.*)', tc, re.S)
    if (mr and mc and mr.group(1) == mc.group(1) and mr.group(3) == mc.group(3) and 'help' in mr.group(2)
            and CHEMIN_HELP.strip('/') in mc.group(2) and 'help' not in mc.group(2)):
        return True
    try:
        jr, jc = json.loads(tr), json.loads(tc)
    except ValueError:
        return False
    for r, c in paires:
        if remplacer(remplacer(jr, r, c), r['ligne'], c['ligne']) == jc:
            return True
    return False


def clair_refuse(a, b):
    """HUB_URL en http:// hors de ce poste : le Rust tente la requête, le C refuse tout, sans connexion."""
    e = []
    if a['code'] != b['code']:
        e.append(f'code : rust {a["code"]} / c {b["code"]}')
    if a['stderr']:
        e.append(f'écart voulu absent : le Rust refuse aussi ({a["stderr"][:200]!r})')
    if b['stderr'] != f'rtkc-mcp : {CLAIR_REFUSE} (les outils répondront par une erreur)\n'.encode():
        e.append(f'refus attendu sur la sortie d\'erreur du C : {b["stderr"][:300]!r}')
    if any(b['reqs'].values()):
        e.append(f'le C a envoyé une requête : {json.dumps(b["reqs"], ensure_ascii=False)[:600]}')
    refus = json.dumps(f'configuration : {CLAIR_REFUSE}', ensure_ascii=False)
    attendu = b''.join(f'{{"id":{json.dumps(json.loads(x)["id"])},"jsonrpc":"2.0","result":{{"content":[{{"text":{refus},'
                       '"type":"text"}],"isError":true}}\n'.encode() for x in a['stdout'].split(b'\n') if x)
    if b['stdout'] != attendu:
        e.append(f'réponses du C : {b["stdout"][:600]!r} au lieu de {attendu[:600]!r}')
    return e, {'clair': a['stdout'].count(b'\n')}


def jeton_rendu(a, b):
    """Redirection en deux étapes chez un autre hôte (faux hub B) : mêmes requêtes, sans le jeton côté C."""
    e = differences({k: a[k] for k in ('code', 'stdout', 'stderr')}, {k: b[k] for k in ('code', 'stdout', 'stderr')})
    aut = lambda r: [x for x in r['entetes'] if x.lower().startswith('authorization:')]
    sans = lambda r: {**r, 'entetes': sorted(x for x in r['entetes'] if x not in aut(r))}
    if a['reqs']['A'] != b['reqs']['A'] or not all(aut(r) for r in b['reqs']['A']):
        e.append(f'requête au hub : rust {a["reqs"]["A"]} / c {b["reqs"]["A"]}')
    ra, rc = a['reqs']['B'], b['reqs']['B']
    if [sans(r) for r in ra] != [sans(r) for r in rc] or len(rc) < 2:
        e.append(f'requêtes à l\'autre hôte : rust {ra} / c {rc}')
    if any(aut(r) for r in rc):
        e.append('le C a donné le jeton à l\'autre hôte')
    n = sum(bool(aut(r)) for r in ra)
    if not n:
        e.append('écart voulu absent : le Rust ne donne plus le jeton à l\'autre hôte')
    return e, {'jeton rendu': n}


def differences_voulues(a, b, sc):
    """Écarts entre Rust et C, hors écarts voulus (rendus à part, par outil)."""
    if sc.get('clair'):
        return clair_refuse(a, b)
    if sc.get('jeton_rendu'):
        return jeton_rendu(a, b)
    e, voulus = [], {}
    appels = appels_de(sc)
    for k in ('code', 'stderr'):
        if a[k] != b[k]:
            e += differences({k: a[k]}, {k: b[k]}) if k == 'stderr' else [f'{k} : rust {a[k]} / c {b[k]}']
    paires = []
    for h in a['reqs']:
        ra, rc = a['reqs'][h], b['reqs'][h]
        # Outil retiré du C : le Rust lit sa route, le C n'appelle pas le hub.
        for r in rc:
            if requete_retiree(r):
                e.append(f'requête du C pour un outil retiré : {r["ligne"]}')
        nra = len(ra)
        ra = [r for r in ra if not requete_retiree(r)]
        if nra != len(ra):
            voulus['retiré'] = voulus.get('retiré', 0) + nra - len(ra)
        if len(ra) != len(rc):
            e.append(f'requêtes au faux hub {h} : {len(ra)} côté Rust, {len(rc)} côté C')
            continue
        for r, c in zip(ra, rc):
            if r == c:
                if doit_differer(r):
                    e.append(f'écart voulu absent (requête identique) : {r["ligne"]}')
                continue
            nom, raison = requete_voulue(r, c, appels)
            if nom is None:
                e.append(f'requête au faux hub {h} ({raison}) : rust {json.dumps(r, ensure_ascii=False)[:1200]} / '
                         f'c {json.dumps(c, ensure_ascii=False)[:1200]}')
            else:
                voulus[nom] = voulus.get(nom, 0) + 1
                paires.append((r, c))
    la, lb = a['stdout'].split(b'\n'), b['stdout'].split(b'\n')
    if sc.get('args') and '--list-tools' in sc['args']:
        # les lignes des outils retirés du C manquent à sa liste, et elles seules
        lignes_retirees = {f'{k["rust"]["name"]:<14} {k["rust"]["description"]}'.encode() for k in RETIRES.values()}
        if lignes_retirees & set(lb):
            e.append('--list-tools : le C annonce un outil retiré')
        if lignes_retirees <= set(la):
            voulus['retiré'] = voulus.get('retiré', 0) + len(lignes_retirees)
        else:
            e.append('--list-tools : le Rust n\'annonce plus un outil de RETIRES')
        la = [x for x in la if x not in lignes_retirees]
    if len(la) != len(lb):
        e.append(f'stdout : {len(la)} lignes côté Rust, {len(lb)} côté C')
    for i, (x, y) in enumerate(zip(la, lb)):
        if b'"tools":[' in x and objets_outils(x):
            tl = ligne_tools_list(x, y)
            if tl == y and x != y:
                voulus['tools/list'] = voulus.get('tools/list', 0) + 1
            else:
                e.append(f'stdout ligne {i + 1} (tools/list) : rust {x[:300]!r} / c {y[:300]!r}')
            continue
        if sc.get('args') and '--list-tools' in sc['args']:
            z, change = ligne_liste_outils(x)
            if z != y:
                e.append(f'stdout ligne {i + 1} (--list-tools) : rust {x[:300]!r} / c {y[:300]!r}')
            elif change:
                voulus['--list-tools'] = voulus.get('--list-tools', 0) + 1
            continue
        if x == y:
            continue
        try:
            ident = json.dumps(json.loads(x)['id'], sort_keys=True)
        except (ValueError, KeyError, TypeError):
            ident = None
        noms = {n for n, _ in appels.get(ident, [])}
        # outil retiré du C : « outil inconnu » côté C, quoi que le Rust ait répondu (plusieurs
        # appels d'un scénario peuvent porter le même identifiant : la réponse du C nomme l'outil)
        if any(n in RETIRES and reponse_retiree(y, n) for n in noms):
            voulus['retiré'] = voulus.get('retiré', 0) + 1
            continue
        if noms & set(VOULUS) and reponse_voulue(x, y, paires):
            voulus['réponse'] = voulus.get('réponse', 0) + 1
            continue
        e.append(f'stdout ligne {i + 1} : rust {x[:600]!r} / c {y[:600]!r}')
    return e, voulus


def phase_faux_hubs(args):
    total, n = 0, 0
    nreq = connus = 0
    voulus_tot = {}
    with tempfile.TemporaryDirectory(prefix='hubc-mcp-') as td:
        td = Path(td)
        ac_dir = td / 'ac'
        ac_dir.mkdir()
        ctxs = fabriquer_ac(ac_dir)
        hubs = {'A': FauxHub(), 'B': FauxHub(), 'T': FauxHub(ctxs['bon']), 'X': FauxHub(ctxs['autre'])}
        S = scenarios(ac_dir)
        r = random.Random(args.graine)
        S['alea_appels'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}'},
                            'script': lambda req, n: reponse(200, json.dumps(req), 'OK'),
                            'lignes': appels_alea(r, args.alea)}
        corps = [json_alea(r) for _ in range(args.alea)]
        S['alea_corps'] = {'env': {'HUB_URL': 'http://127.0.0.1:{A}', 'RTKC_MCP_MAX_CHARS': '100000'},
                           'script': lambda req, n: reponse(200, corps[(n - 1) % len(corps)], 'OK'),
                           'lignes': [appel('bases', None, i) for i in range(len(corps))]}
        S['alea_lignes'] = {'env': {}, 'lignes': [json_alea(r) for _ in range(args.alea)]}
        choisis = args.scenarios or list(S)
        for nom in choisis:
            sc = S[nom]
            d = td / nom
            d.mkdir()
            preparer_fichiers(sc, d, ac_dir)
            ra = tourner(args.rust, sc, hubs, d, ac_dir)
            rc = tourner(args.c, sc, hubs, d, ac_dir, c=True)
            e, voulus = differences_voulues(ra, rc, sc)
            for k, v in voulus.items():
                voulus_tot[k] = voulus_tot.get(k, 0) + v
            for m in (b'AddressSanitizer', b'LeakSanitizer', b'runtime error:'):
                if m in rc['stderr']:
                    e.append(f'rapport « {m.decode()} » du côté C')
            n += 1
            if sc.get('connu'):
                print(f'== {nom} : écart connu ({sc["connu"]}) : {"présent" if e else "ABSENT (à retirer des écarts connus)"}')
                connus += 1
                e = [] if e else ['écart connu absent']
            k = sum(len(v) for v in ra['reqs'].values())
            nreq += k
            nl = ra['stdout'].count(b'\n')
            if args.verbeux or e:
                vv = ', '.join(f'{x} {y}' for x, y in sorted(voulus.items()))
                print(f'== {nom} : {nl} réponse(s), {k} requête(s) au hub : '
                      f'{"identiques" if not e else str(len(e)) + " ÉCART(S)"}'
                      f'{" (écarts voulus : " + vv + ")" if vv else ""}')
            for x in e:
                print('  ÉCART ' + x)
            if args.verbeux > 1:
                print(ra['stdout'].decode(errors='replace')[:3000], ra['stderr'].decode(errors='replace')[:500])
            total += len(e)
        for h in hubs.values():
            h.fermer()
    # Les écarts voulus doivent être là : sinon la correction du C n'est pas vue.
    if not args.scenarios:
        for k in ('help', 'propose', 'tools/list', '--list-tools', 'réponse', 'retiré', 'clair', 'jeton rendu'):
            if not voulus_tot.get(k):
                print(f'  ÉCART écart voulu jamais vu : {k}')
                total += 1
    vv = ', '.join(f'{x} {y}' for x, y in sorted(voulus_tot.items()))
    print(f'faux hubs : {n} scénarios, {nreq} requêtes reçues, {total} écart(s), {connus} écart(s) connu(s), '
          f'écarts voulus (propose et help corrigés en C, reports retiré du C, jeton ni en clair ni ailleurs) : '
          f'{vv or "aucun"}')
    return total


# ----------------------------------------------------------------------------- vrai back-office

MASQUES = [
    (re.compile(rb'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(\.\d+)?(Z|[+-]\d\d:\d\d)?'), b'<date>'),
    (re.compile(rb'\d{4}-\d\d-\d\d \d\d:\d\d(:\d\d(\.\d+)?)?( ?UTC|[+-]\d\d(:\d\d)?)?'), b'<date>'),
    (re.compile(rb'(\\"(id|uptime_s|age_s|elapsed_s|duration_ms|took_ms)\\": )\d+'), rb'\1<n>'),
    # identifiant de requête du hub (tiré au hasard à chaque requête)
    (re.compile(rb'(\\"request_id\\":\\")[A-Za-z0-9]+'), rb'\1<id>'),
]


def masquer(b):
    for rx, rpl in MASQUES:
        b = rx.sub(rpl, b)
    return b


def phase_backoffice(args):
    sys.path.insert(0, str(ICI.parent / 'banc'))
    import banc  # noqa: E402
    if not (banc.BANC_DIR / 'etat.json').exists():
        banc.preparer(argparse.Namespace(rust=args.backoffice))
    st = banc.etat()
    total = 0
    base = 'mcp_modele'
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {base} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {base} TEMPLATE modele OWNER hub')
    for q in ("INSERT INTO bases (mountpoint, origin, state) VALUES ('SRC', 'local', 'active') ON CONFLICT DO NOTHING",
              "INSERT INTO bases (mountpoint, origin, state) VALUES ('B-2.x', 'local', 'active') ON CONFLICT DO NOTHING"):
        banc.psql(st, base, q)
    with tempfile.TemporaryDirectory(prefix='hubc-mcp-bo-') as td:
        td = Path(td)
        port = banc.port_libre()
        h = banc.Hub('rust-mcp-modele', args.backoffice, banc.env_hub(st, base, port, td), port, td)
        try:
            h.attendre(120)
            corps = json.dumps({'username': 'admin', 'password': st['admin_password']}).encode()
            r = banc.requete_brute(port, b'POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\n'
                                   b'Content-Type: application/json\r\nContent-Length: ' + str(len(corps)).encode()
                                   + b'\r\n\r\n' + corps)
            if r['statut'] != 200:
                raise RuntimeError(f'connexion admin : {r["statut"]} {r["corps"][:200]!r}')
            jwt = json.loads(r['corps'])['token']
            corps = json.dumps({'name': 'essai MCP', 'missions': 'comparaison', 'expires_days': 2}).encode()
            r = banc.requete_brute(port, b'POST /api/v1/agents HTTP/1.1\r\nHost: 127.0.0.1\r\n'
                                   b'Authorization: Bearer ' + jwt.encode() + b'\r\n'
                                   b'Content-Type: application/json\r\nContent-Length: ' + str(len(corps)).encode()
                                   + b'\r\n\r\n' + corps)
            if r['statut'] != 200:
                raise RuntimeError(f'création du compte IA : {r["statut"]} {r["corps"][:200]!r}')
            jeton = json.loads(r['corps'])['token']
        finally:
            h.arreter()
        lignes = ['{"jsonrpc":"2.0","id":0,"method":"initialize","params":{}}']
        commun = {'mountpoint': 'SRC', 'hours': 6, 'limit': 5, 'q': 'base', 'status': 'pending',
                  'kind': 'note', 'reason': 'essai de comparaison', 'payload': {'x': [1, 'é']}}
        for i, t in enumerate(TOUS):
            if t != 'propose':
                lignes.append(appel(t, commun, i + 1))
        lignes += [appel('base', {'mountpoint': 'B-2.x'}, 40), appel('base', {'mountpoint': 'ABSENT'}, 41),
                   appel('alerts', {'mountpoint': 'SRC', 'limit': 'abc'}, 45),
                   appel('help', {'q': 'rtk'}, 46), appel('help', {}, 47), appel('proposals', {}, 48),
                   appel('search', {'q': 'é'}, 49)]
        # Propositions en dernier : une proposition enregistrée lève une alerte et change la suite
        # (brief, alerts, proposals) ; seul l'appel final `proposals` (60) la montre, et il est
        # vérifié à part. Attendu côté C : « ok » (enregistrée) ou le code du refus du hub.
        PROPOSITIONS = [
            (18, {**commun, 'title': 'Essai de comparaison', 'rationale': 'Proposition déposée par compare_mcp.py',
                  'params': {}, 'evidence': {'x': [1, 'é']}}, 'ok'),
            (42, {'kind': 'k', 'reason': ''}, 400), (43, {}, 400),
            (44, {'kind': 'note', 'reason': 'x' * 5000}, 400),
            (50, {'kind': 'set_state', 'mountpoint': 'SRC', 'title': 'Base SRC dégradée',
                  'rationale': 'Latence élevée depuis 2 h', 'params': {'state': 'degraded'}}, 'ok'),
            (51, {'kind': 'set_state', 'mountpoint': 'ABSENT', 'title': 't', 'rationale': 'r',
                  'params': {'state': 'degraded'}}, 400),
            (52, {'kind': 'station_message', 'mountpoint': 'B-2.x', 'title': 'Message à B-2.x',
                  'rationale': 'Antenne à vérifier', 'params': {'message': 'Vérifier le câble', 'severity': 'warning'},
                  'evidence': [{'snr': 31.5}]}, 'ok'),
            (53, {'kind': 'note', 'title': '', 'rationale': 'r'}, 400),
            (54, {'kind': 'set_state', 'mountpoint': 'SRC', 'title': 't', 'rationale': 'r',
                  'params': {'state': 'autre'}}, 400),
        ]
        lignes += [appel('propose', a_, i_) for i_, a_, _ in PROPOSITIONS]
        lignes.append(appel('proposals', {}, 60))
        AIDE = {16, 46, 47}  # identifiants des appels help (TOUS[15] a l'identifiant 16)
        RETIRE = {i + 1: t for i, t in enumerate(TOUS) if t in RETIRES}  # reports : identifiant 14
        # params tels que le hub les range (validate de api/agent.rs) : {} pour une note
        attendu_db = [(a_['kind'], a_.get('mountpoint', ''), {} if a_['kind'] == 'note' else a_['params'],
                       a_['title'], a_['rationale'], a_.get('evidence'), 'pending')
                      for _, a_, x in PROPOSITIONS if x == 'ok']
        res = {}
        for cote, binaire in (('rust', args.rust), ('c', args.c)):
            db = f'mcp_{cote}'
            banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
            banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE {base} OWNER hub')
            port = banc.port_libre()
            racine = td / cote
            racine.mkdir()
            h = banc.Hub(f'rust-mcp-{cote}', args.backoffice, banc.env_hub(st, db, port, racine), port, racine)
            try:
                h.attendre(120)
                time.sleep(1)
                env = {'HUB_URL': f'http://127.0.0.1:{port}', 'RTKC_TOKEN': jeton}
                res[cote] = lancer(binaire, env_c(env) if cote == 'c' else env, entree_de(lignes))
                if cote == 'c':
                    res[cote] = (res[cote][0], res[cote][1], stderr_c(res[cote][2]))
            finally:
                h.arreter()
            res[cote + '_db'] = banc.psql(st, db, 'SELECT kind, mountpoint, params::text, title, rationale, evidence::text, status FROM '
                                                  'agent_proposals ORDER BY id')
            banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {base} WITH (FORCE)')
        (ca, oa, ea), (cc, oc, ec) = res['rust'], res['c']
        e = []
        voulus = []
        if ca != cc:
            e.append(f'code : rust {ca} / c {cc}')
        la, lc = masquer(oa).split(b'\n'), masquer(oc).split(b'\n')
        if len(la) != len(lc):
            e.append(f'réponses : {len(la)} côté Rust, {len(lc)} côté C')
        attente = {i_: x for i_, _, x in PROPOSITIONS}
        # masquées pour l'égalité, brutes (identifiants non masqués) pour relire le JSON
        for x, y, bx, by in zip(la, lc, oa.split(b'\n'), oc.split(b'\n')):
            try:
                jx, jy = json.loads(bx), json.loads(by)
                ident = jx['id']
            except (ValueError, KeyError, TypeError):
                ident, jx, jy = None, None, None
            tx = (jx or {}).get('result', {}).get('content', [{}])[0].get('text', '') if isinstance(jx, dict) else ''
            ty = (jy or {}).get('result', {}).get('content', [{}])[0].get('text', '') if isinstance(jy, dict) else ''
            ex = isinstance(jx, dict) and jx.get('result', {}).get('isError') is True
            ey = isinstance(jy, dict) and jy.get('result', {}).get('isError') is True
            # Écarts voulus : le Rust garde ses erreurs (400 pour toute proposition, 404 pour
            # l'aide), le C fait ce que le hub attend ; vérifiés des deux côtés. L'aide du C appelle
            # /manuel, propre au hub C : ce back-office Rust ne l'a pas et répond 404 aux deux.
            if ident in attente:
                ok_r = ex and tx.startswith('hub : HTTP 400 Bad Request ')
                if attente[ident] == 'ok':
                    ok_c = not ey and json.loads(ty).get('status') == 'pending'
                else:
                    ok_c = ey and ty.startswith(f'hub : HTTP {attente[ident]} ')
                if ok_r and ok_c:
                    voulus.append(f'propose {ident} : rust {tx[:60]!r} / c {ty[:60]!r}')
                else:
                    e.append(f'propose {ident} : rust {x[:400]!r} / c {y[:400]!r}')
                continue
            if ident in RETIRE:
                # outil retiré du C : « outil inconnu », quoi que réponde le back-office Rust
                if isinstance(jx, dict) and 'result' in jx and reponse_retiree(by, RETIRE[ident]):
                    voulus.append(f'{RETIRE[ident]} {ident} : rust {tx[:40]!r} / c outil inconnu (retiré du C)')
                else:
                    e.append(f'{RETIRE[ident]} {ident} : rust {x[:300]!r} / c {y[:300]!r}')
                continue
            if ident in AIDE:
                ok_r = ex and tx.startswith('hub : HTTP 404 Not Found ')
                ok_c = ey and ty.startswith('hub : HTTP 404 Not Found ')
                if ok_r and ok_c:
                    voulus.append(f'help {ident} : rust {tx[:40]!r} / c {ty[:40]!r} (/manuel absent du hub Rust)')
                else:
                    e.append(f'help {ident} : rust {x[:300]!r} / c {y[:300]!r}')
                continue
            if ident == 60:
                lr_, lc_ = json.loads(tx), json.loads(ty)
                titres = sorted(p_['title'] for p_ in (lc_.get('proposals', lc_) if isinstance(lc_, dict) else lc_))
                vide = not (lr_.get('proposals', lr_) if isinstance(lr_, dict) else lr_)
                if vide and titres == sorted(t[3] for t in attendu_db):
                    voulus.append(f'proposals 60 : rust aucune / c {len(titres)}')
                else:
                    e.append(f'proposals 60 : rust {tx[:300]!r} / c {ty[:300]!r}')
                continue
            if x != y:
                e.append(f'réponse {ident} : rust {x[:800]!r} / c {y[:800]!r}')
        if ea != ec:
            e.append(f'stderr : rust {ea[:300]!r} / c {ec[:300]!r}')
        # Base : rien côté Rust (toute proposition refusée), les propositions attendues côté C.
        def relue(l):
            k, mp_, pa, ti, ra_, ev, st_ = l.split('|')
            return (k, mp_, json.loads(pa), ti, ra_, json.loads(ev) if ev else None, st_)
        lignes_c = [relue(l) for l in res['c_db'].splitlines()]
        if res['rust_db'] != '':
            e.append(f'propositions côté Rust : {res["rust_db"]!r} (attendu : aucune, outil propose faux)')
        if lignes_c != attendu_db:
            e.append(f'propositions côté C : {lignes_c!r} / attendu {attendu_db!r}')
        else:
            voulus.append(f'base : rust 0 proposition / c {len(lignes_c)}')
        for m in (b'AddressSanitizer', b'LeakSanitizer', b'runtime error:'):
            if m in ec:
                e.append(f'rapport « {m.decode()} » du côté C')
        nv = len(PROPOSITIONS) + len(AIDE) + len(RETIRE) + 2
        if not e and len(voulus) != nv:
            e.append(f'{len(voulus)} écarts voulus vus, {nv} attendus')
        erreurs, erreurs_c = oa.count(b'"isError":true'), oc.count(b'"isError":true')
        print(f'vrai back-office : {len(lignes)} messages, {erreurs} réponses en erreur côté Rust, '
              f'{erreurs_c} côté C, {len(lignes_c)} proposition(s) enregistrée(s) '
              f'côté C, {res["rust_db"].count(chr(10))} côté Rust : '
              f'{"identiques hors écarts voulus" if not e else str(len(e)) + " ÉCART(S)"} ; '
              f'{len(voulus)} écarts voulus vérifiés (propose et help corrigés en C)')
        if args.verbeux:
            print(masquer(oa).decode(errors='replace')[:6000])
            for v in voulus:
                print('  voulu ' + v)
        for x in e:
            print('  ÉCART ' + x)
        total += len(e)
    return total


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--backoffice')
    ap.add_argument('--alea', type=int, default=400)
    ap.add_argument('--graine', type=int, default=2026)
    ap.add_argument('--sans-faux-hubs', action='store_true')
    ap.add_argument('-v', '--verbeux', action='count', default=0)
    ap.add_argument('scenarios', nargs='*')
    a = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)
    a.rust = str(Path(a.rust).resolve())
    a.c = str(Path(a.c).resolve())
    total = 0
    if not a.sans_faux_hubs:
        total += phase_faux_hubs(a)
    if a.backoffice and not a.scenarios:
        total += phase_backoffice(a)
    print(f'TOTAL : {total} écart(s)')
    return 1 if total else 0


if __name__ == '__main__':
    sys.exit(main())
