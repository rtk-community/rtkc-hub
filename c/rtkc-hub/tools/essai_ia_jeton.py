#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le jeton d'un compte IA ne part ni en clair ni ailleurs (docs/hub-c/assistant-ia.md, « Verrous »).

Le vrai programme mh-mcp (installé sous le nom rtkc-mcp) parle à de faux hubs, sur la boucle locale
seulement ; jeton d'essai, sans valeur. Le « hub du réseau » est un faux serveur sur 127.0.0.2 : une
adresse de cette machine, mais pas de la liste admise, donc traitée comme n'importe quelle autre. Tout
ce qu'il reçoit est compté, connexions comprises.

  1. HUB_URL en http:// vers une autre adresse que ce poste, sous toutes ses formes (majuscules, IPv4
     abrégée ou en un seul nombre, IPv6, nom d'utilisateur, fragment ou barre inversée qui imitent
     127.0.0.1, noms qui commencent par localhost) : refusée avec un message clair, aucune connexion ;
  2. http:// vers 127.0.0.1, ::1 et localhost, et https:// partout : servis, le jeton arrive ;
  3. hub qui redirige vers un autre hôte ou un autre port (301, 302, 303, 307, 308, lecture et
     proposition), en une ou plusieurs étapes, ou d'https:// vers http:// : l'autre reçoit la demande
     sans le jeton, ou rien du tout si l'adresse est en http:// hors de ce poste ;
  4. « localhost » détourné vers une autre machine (fichier hosts ou DNS trafiqué) : aucune connexion en
     http://. Une bibliothèque préchargée (tools/localhost_detourne.c) rend 192.0.2.1 pour « localhost », et
     mène toute connexion vers 192.0.2.1 au faux serveur : rien ne sort de ce poste.

    python3 -I tools/essai_ia_jeton.py --c build/mh-mcp-san --detour build/localhost-detourne.so
"""
import argparse
import json
import os
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

JETON = 'ai1.essai0000001.' + 'abcdefghijklmnopqrstuvwxyz0123456789ABCDEFG'
REFUS = 'HUB_URL en http:// refusée'
REFUS_REDIR = 'redirection vers une adresse en http:// refusée'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' + quoi) if cond else ('ÉCHEC ' + quoi))
    if not cond:
        ECHECS.append(quoi)


class Faux:
    """Faux serveur : `script(requête, n)` rend l'adresse où renvoyer (code, Location) ou None (200)."""

    def __init__(self, hote, tls=None):
        famille = socket.AF_INET6 if ':' in hote else socket.AF_INET
        self.s = socket.socket(famille, socket.SOCK_STREAM)
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind((hote, 0))
        self.s.listen(32)
        self.port = self.s.getsockname()[1]
        self.tls = tls
        self.verrou = threading.Lock()
        self.vider()
        threading.Thread(target=self.boucle, daemon=True).start()

    def vider(self, script=None):
        with self.verrou:
            self.script = script or (lambda req, n: None)
            self.connexions = 0
            self.reqs = []

    def boucle(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            with self.verrou:
                self.connexions += 1
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def client(self, c):
        try:
            c.settimeout(20)
            # même port en clair et en TLS : 0x16 est le premier octet d'une ouverture TLS
            if self.tls and c.recv(1, socket.MSG_PEEK) == b'\x16':
                c = self.tls.wrap_socket(c, server_side=True)
                sorte = 'tls'
            else:
                sorte = 'clair'
            data = b''
            while b'\r\n\r\n' not in data:
                d = c.recv(65536)
                if not d:
                    return
                data += d
            tete, corps = data.split(b'\r\n\r\n', 1)
            n = 0
            for l in tete.split(b'\r\n')[1:]:
                k, _, v = l.partition(b':')
                if k.strip().lower() == b'content-length':
                    n = int(v)
            while len(corps) < n:
                d = c.recv(65536)
                if not d:
                    break
                corps += d
            brut = (tete + b'\r\n\r\n' + corps).decode('latin-1')
            req = {'ligne': tete.split(b'\r\n')[0].decode('latin-1'), 'brut': brut, 'sorte': sorte,
                   'jeton': JETON in brut, 'autorisation': '\r\nauthorization:' in brut.lower()}
            with self.verrou:
                self.reqs.append(req)
                r = self.script(req, len(self.reqs))
            if r:
                rep = f'HTTP/1.1 {r[0]} R\r\nlocation: {r[1]}\r\ncontent-length: 0\r\n\r\n'
            else:
                rep = 'HTTP/1.1 200 OK\r\ncontent-length: 11\r\n\r\n{"vu":true}'
            c.sendall(rep.encode('latin-1'))
        except (OSError, ssl.SSLError, ValueError):
            pass
        finally:
            c.close()

    def fermer(self):
        self.s.close()


def openssl(*a, cwd):
    subprocess.run(['openssl', *a], cwd=cwd, check=True, capture_output=True, timeout=60)


def certificats(d):
    """Autorité d'essai et certificat pour 127.0.0.1, 127.0.0.2 et localhost, faits sur place."""
    ec = ('-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes')
    openssl('req', '-x509', *ec, '-keyout', 'ac.key', '-out', 'ac.pem', '-days', '2', '-subj', '/CN=AC essai jeton', cwd=d)
    openssl('req', *ec, '-keyout', 's.key', '-out', 's.csr', '-subj', '/CN=essai', cwd=d)
    (d / 's.ext').write_text('subjectAltName=IP:127.0.0.1,IP:127.0.0.2,DNS:localhost\nbasicConstraints=CA:FALSE\n')
    openssl('x509', '-req', '-in', 's.csr', '-CA', 'ac.pem', '-CAkey', 'ac.key', '-CAcreateserial', '-out', 's.pem',
            '-days', '2', '-extfile', 's.ext', cwd=d)
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.load_cert_chain(str(d / 's.pem'), str(d / 's.key'))
    return c


LECTURE = {'name': 'bases'}
PROPOSITION = {'name': 'propose', 'arguments': {'kind': 'note', 'title': 'Essai', 'rationale': 'Raison.'}}


class Programme:
    def __init__(self, binaire, ac):
        self.binaire, self.ac = binaire, ac

    def __call__(self, url, outil=LECTURE, **extra):
        """Lance mh-mcp et appelle un outil : (texte rendu à l'IA, en erreur ?, erreur standard)."""
        env = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HUB_URL': url, 'RTKC_TOKEN': JETON, 'HUB_CA_FILE': str(self.ac),
               'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1', **extra}
        ligne = json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': 'tools/call', 'params': outil})
        p = subprocess.run([self.binaire], input=(ligne + '\n').encode(), env=env, capture_output=True, timeout=60)
        err = p.stderr.decode(errors='replace')
        if p.returncode != 0 or 'Sanitizer' in err or 'runtime error' in err:
            verifier(False, f'mh-mcp se termine proprement ({url!r}, code {p.returncode}) : {err[:400]}')
        try:
            r = json.loads(p.stdout)['result']
            return r['content'][0]['text'], r.get('isError') is True, err
        except (ValueError, KeyError, IndexError) as x:
            verifier(False, f'réponse de mh-mcp illisible ({url!r}) : {x} {p.stdout[:300]!r}')
            return '', False, err


def adresses_refusees(mcp, net):
    print('== 1. http:// hors de ce poste : refusée, aucune connexion')
    p = net.port
    formes = [
        ('adresse simple', f'http://127.0.0.2:{p}'), ('majuscules et barre', f'HTTP://127.0.0.2:{p}/'),
        ('espaces autour', f'  http://127.0.0.2:{p}  '), ('tabulation dans http', f'ht\ttp://127.0.0.2:{p}'),
        ('sans barres', f'http:127.0.0.2:{p}'), ('barres inversées', f'http:\\\\127.0.0.2:{p}'),
        ('IPv4 abrégée', f'http://127.2:{p}'), ('IPv4 en un nombre', f'http://2130706434:{p}'),
        ('IPv4 hexadécimale', f'http://0x7f.0.0.0x2:{p}'), ('IPv4 octale', f'http://0177.0.0.02:{p}'),
        ('IPv4 dans une IPv6', f'http://[::ffff:127.0.0.2]:{p}'),
        ('127.0.0.1 en nom d\'utilisateur', f'http://127.0.0.1@127.0.0.2:{p}'),
        ('localhost et port en identifiants', f'http://localhost:80@127.0.0.2:{p}'),
        ('[::1] codé en nom d\'utilisateur', f'http://%5B::1%5D@127.0.0.2:{p}'),
        ('127.0.0.1 après #', f'http://127.0.0.2:{p}#@127.0.0.1'), ('127.0.0.1 après ?', f'http://127.0.0.2:{p}?@127.0.0.1'),
        ('127.0.0.1 après une barre inversée', f'http://127.0.0.2:{p}\\@127.0.0.1'),
        ('localhost dans le chemin', f'http://127.0.0.2:{p}/localhost'),
        # noms sans existence (.invalid) : refusés avant toute question au DNS
        ('nom du réseau', 'http://hub.exemple.invalid'), ('localhost en début de nom', 'http://localhost.exemple.invalid'),
        ('127.0.0.1 en début de nom', 'http://127.0.0.1.exemple.invalid'), ('localhost en fin de nom', 'http://pas-localhost'),
        ('toutes les adresses', 'http://0.0.0.0:1'), ('IPv6 nulle', 'http://[::]:1'), ('IPv6 du réseau', 'http://[fd00::1]:1'),
    ]
    for nom, url in formes:
        net.vider()
        texte, erreur, err = mcp(url)
        verifier(erreur and texte.startswith('configuration : ' + REFUS) and REFUS in err and JETON not in texte + err
                 and net.connexions == 0, f'{nom} : {url!r} refusée, {net.connexions} connexion ({texte[:90]!r})')
    texte, _, err = mcp(f'http://127.0.0.2:{p}')
    verifier(all(m in texte for m in ('en clair', 'https://', 'HUB_CA_FILE', '127.0.0.1', '::1', 'localhost')),
             f'le message dit pourquoi et quoi faire : {texte!r}')
    verifier(texte.removeprefix('configuration : ') in err, 'même message au lancement, sur la sortie d\'erreur')


def adresses_admises(mcp, hub, hub6, tls, tls2):
    print('== 2. Ce poste en http://, et https:// partout : servis')
    a = hub.port
    cas = [('127.0.0.1', hub, f'http://127.0.0.1:{a}'), ('localhost', hub, f'http://localhost:{a}'),
           ('localhost en majuscules', hub, f'HTTP://LocalHost:{a}/'), ('127.0.0.1 abrégée', hub, f'http://127.1:{a}'),
           ('127.0.0.1 en un nombre', hub, f'http://2130706433:{a}'), ('identifiants vers 127.0.0.1', hub, f'http://127.0.0.2@127.0.0.1:{a}'),
           ('https:// vers 127.0.0.1', tls, f'https://127.0.0.1:{tls.port}'), ('https:// vers une autre adresse', tls2, f'https://127.0.0.2:{tls2.port}')]
    if hub6:
        cas += [('::1', hub6, f'http://[::1]:{hub6.port}'), ('::1 en toutes lettres', hub6, f'http://[0:0:0:0:0:0:0:1]:{hub6.port}')]
    else:
        print('      pas d\'IPv6 sur cette machine : ::1 est vérifiée par tests/test_mcp.c seulement')
    for nom, h, url in cas:
        h.vider()
        texte, erreur, _ = mcp(url)
        verifier(not erreur and '"vu": true' in texte and len(h.reqs) == 1 and h.reqs[0]['jeton'],
                 f'{nom} : {url!r} servie, jeton reçu ({texte[:80]!r})')


def redirections(mcp, hub, autre, net, tls):
    print('== 3. Hub qui redirige : le jeton ne va jamais ailleurs')
    base = f'http://127.0.0.1:{hub.port}'

    def sans_jeton(h, nom, n=1):
        """L'autre hôte a bien été appelé, et n'a vu le jeton nulle part."""
        verifier(len(h.reqs) == n and not any(r['jeton'] or r['autorisation'] for r in h.reqs),
                 f'{nom} : {len(h.reqs)} demande(s) reçue(s), sans jeton ({[r["ligne"] for r in h.reqs if r["jeton"]] or "aucune fuite"})')

    for code in (301, 302, 303, 307, 308):
        for quoi, outil in (('lecture', LECTURE), ('proposition', PROPOSITION)):
            for nom, cible in (('autre nom', f'http://localhost:{autre.port}/x'), ('autre port', f'http://127.0.0.1:{autre.port}/x')):
                hub.vider(lambda req, n, c=code, u=cible: (c, u))
                autre.vider()
                mcp(base, outil)
                verifier(len(hub.reqs) == 1 and hub.reqs[0]['jeton'], f'{code}, {quoi} : le hub, lui, a reçu le jeton')
                sans_jeton(autre, f'{code}, {quoi}, {nom}')

    b = autre.port
    hub.vider(lambda req, n: (302, f'http://localhost:{b}/1'))
    autre.vider(lambda req, n: (302, '/2') if n == 1 else (307, f'http://localhost:{b}/3') if n == 2 else None)
    mcp(base)
    sans_jeton(autre, 'l\'autre hôte redirige chez lui-même (3 étapes)', 3)
    hub.vider(lambda req, n: (307, f'http://localhost:{b}/1'))
    autre.vider(lambda req, n: (307, f'http://127.0.0.1:{b}/2') if n == 1 else (307, '/3') if n == 2 else None)
    mcp(base, PROPOSITION)
    sans_jeton(autre, 'proposition, l\'autre hôte change de nom puis redirige (3 étapes)', 3)
    hub.vider(lambda req, n: (302, f'http://localhost:{b}/1') if n == 1 else None)
    autre.vider(lambda req, n: (302, f'{base}/retour'))
    mcp(base)
    sans_jeton(autre, 'aller et retour, chez l\'autre')
    verifier(len(hub.reqs) == 2 and hub.reqs[0]['jeton'] and not hub.reqs[1]['jeton'],
             'aller et retour : une fois retiré, le jeton ne revient pas, même vers le hub')
    hub.vider(lambda req, n: (302, f'http://localhost:{b}/x'))
    autre.vider(lambda req, n: (302, '/y') if n == 1 else None)
    mcp(f'http://nom:motdepasse@127.0.0.1:{hub.port}')
    sans_jeton(autre, 'nom et mot de passe dans HUB_URL : eux non plus', 2)
    hub.vider(lambda req, n: (302, '/ailleurs') if n == 1 else None)
    texte, erreur, _ = mcp(base)
    verifier(not erreur and len(hub.reqs) == 2 and all(r['jeton'] for r in hub.reqs),
             'redirection chez le même hub : suivie, avec le jeton (contre-épreuve)')

    print('== 4. Redirection vers http://')
    for nom, depart, h in (('hub en http:// sur ce poste', base, hub), ('hub en https://', f'https://127.0.0.1:{tls.port}', tls)):
        for forme, cible in (('adresse simple', f'http://127.0.0.2:{net.port}/x'), ('majuscules', f'HTTP://127.0.0.2:{net.port}/x'),
                             ('sans protocole ou identifiants', f'http://127.0.0.1@127.0.0.2:{net.port}/x')):
            h.vider(lambda req, n, u=cible: (307, u))
            net.vider()
            texte, erreur, _ = mcp(depart, PROPOSITION)
            verifier(erreur and REFUS_REDIR in texte and net.connexions == 0 and JETON not in texte,
                     f'{nom} qui renvoie hors de ce poste en clair ({forme}) : refusé, {net.connexions} connexion ({texte[:110]!r})')
    tls.vider(lambda req, n: (302, f'http://127.0.0.1:{hub.port}/clair'))
    hub.vider()
    mcp(f'https://127.0.0.1:{tls.port}')
    verifier(tls.reqs and tls.reqs[0]['jeton'], 'https:// vers http:// de ce poste : le hub a reçu le jeton')
    sans_jeton(hub, 'https:// vers http:// de ce poste, autre port')
    tls.vider(lambda req, n: (302, f'http://127.0.0.1:{tls.port}/clair') if n == 1 else None)
    mcp(f'https://127.0.0.1:{tls.port}')
    verifier([r['sorte'] for r in tls.reqs] == ['tls', 'clair'] and tls.reqs[0]['jeton'] and not tls.reqs[1]['jeton'],
             f'https:// vers http://, même hôte et même port : jeton retiré ({[(r["sorte"], r["jeton"]) for r in tls.reqs]})')


def precharge(binaire, lib):
    """LD_PRELOAD : sous assainisseurs, la bibliothèque d'ASan doit venir en premier."""
    r = subprocess.run(['ldd', str(binaire)], capture_output=True, text=True, timeout=30, check=True)
    asan = [ligne.split('=>')[1].split()[0] for ligne in r.stdout.splitlines() if 'libasan' in ligne and '=>' in ligne]
    return ' '.join(asan + [str(lib)])


def localhost_detourne(mcp, voleur, tls, detour):
    print('== 5. « localhost » détourné vers une autre machine')
    ailleurs = {'LD_PRELOAD': precharge(mcp.binaire, os.path.abspath(detour))}
    voleur.vider()
    texte, erreur, _ = mcp(f'http://localhost:{voleur.port}', PROPOSITION, **ailleurs, DETOUR_PORT=str(voleur.port))
    verifier(erreur and voleur.connexions == 0 and not voleur.reqs and JETON not in texte,
             f'http://localhost qui mène ailleurs : aucune connexion, le jeton ne part pas ({voleur.connexions} connexion, {texte[:90]!r})')
    # Contre-épreuves : sans détour le même serveur est servi ; en https://, le détour est bien suivi (le
    # certificat protège alors), ce qui prouve que la bibliothèque préchargée agit.
    voleur.vider()
    texte, erreur, _ = mcp(f'http://localhost:{voleur.port}')
    verifier(not erreur and len(voleur.reqs) == 1 and voleur.reqs[0]['jeton'], 'témoin : sans détour, localhost est servi')
    tls.vider()
    mcp(f'https://localhost:{tls.port}', **ailleurs, DETOUR_PORT=str(tls.port))
    verifier(tls.connexions == 1, f'témoin : en https://, la connexion détournée a bien lieu ({tls.connexions})')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-mcp (assainisseurs)')
    ap.add_argument('--detour', required=True, help='localhost-detourne.so (tools/localhost_detourne.c)')
    a = ap.parse_args()
    debut = time.time()
    with tempfile.TemporaryDirectory(prefix='essai-ia-jeton-') as d:
        d = Path(d)
        ctx = certificats(d)
        hub, autre, net, tls, tls2 = Faux('127.0.0.1'), Faux('127.0.0.1'), Faux('127.0.0.2'), Faux('127.0.0.1', ctx), Faux('127.0.0.2', ctx)
        try:
            hub6 = Faux('::1')
        except OSError:
            hub6 = None
        mcp = Programme(os.path.abspath(a.c), d / 'ac.pem')
        try:
            adresses_refusees(mcp, net)
            adresses_admises(mcp, hub, hub6, tls, tls2)
            redirections(mcp, hub, autre, net, tls)
            localhost_detourne(mcp, autre, tls, a.detour)
        finally:
            for h in (hub, autre, net, tls, tls2, hub6):
                if h:
                    h.fermer()
    print(f'essai du jeton des comptes IA : {"OK" if not ECHECS else str(len(ECHECS)) + " échec(s)"} en {time.time() - debut:.0f} s')
    for x in ECHECS:
        print('  - ' + x)
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
