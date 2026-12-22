#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Lance une commande (un essai, ou `make check` entier) sans aucune sortie réseau possible, et
relève chaque tentative de sortie : l'essai échoue s'il a essayé de joindre autre chose que la
machine elle-même (docs/hub-c/ssr-observe.md, point E).

  tools/sans_sortie.py [--journal FICHIER] -- COMMANDE [ARGUMENTS…]

La commande tourne dans un espace de noms réseau neuf (`unshare -n`, droits root ou `sudo -n`) où
seule la boucle locale existe. Toute sortie y est refusée tout de suite (pas d'attente) et notée :
  - tout paquet IPv4 ou IPv6 vers une adresse hors 127.0.0.0/8 et ::1 (pare-feu nftables du seul
    espace de noms : adresse, port, protocole) ;
  - chaque nom demandé aux serveurs DNS de /etc/resolv.conf (un faux serveur local répond
    « refusé » : le nom cherché est noté, rien n'est résolu) ;
  - chaque CONNECT envoyé au mandataire HTTP(S) de l'environnement, s'il est sur la boucle locale
    (un faux mandataire répond 403 et note l'hôte demandé).
Les connexions à 127.0.0.1 et ::1 passent normalement. Code de sortie : celui de la commande, ou 3
si elle a tenté une sortie (même si elle a réussi). Rien n'est changé hors de l'espace de noms.
"""
import json
import os
import re
import shutil
import socket
import socketserver
import subprocess
import sys
import threading
import time

MARQUE = 'SANS_SORTIE_DEDANS'
TABLE = 'sans_sortie'


def serveurs_dns():
    out = []
    try:
        # SANS_SORTIE_RESOLV : autre fichier resolv.conf, pour l'essai seulement (tools/essai_sans_sortie.py).
        for l in open(os.environ.get('SANS_SORTIE_RESOLV') or '/etc/resolv.conf', encoding='utf-8', errors='replace'):
            m = re.match(r'\s*nameserver\s+(\S+)', l)
            if m:
                out.append(m.group(1))
    except OSError:
        pass
    return out


def mandataire():
    """Port du mandataire de l'environnement s'il est sur la boucle locale (http://127.0.0.1:PORT)."""
    ports = set()
    for k, v in os.environ.items():
        if k.lower() in ('http_proxy', 'https_proxy', 'all_proxy') and v:
            m = re.match(r'^(?:https?://)?(?:[^@/]*@)?(127\.0\.0\.1|localhost|\[::1\]):(\d+)', v)
            if m:
                ports.add(int(m.group(2)))
    return sorted(ports)


def nom_dns(paquet):
    """Nom de la première question d'une requête DNS, ou None."""
    i, morceaux = 12, []
    try:
        while paquet[i]:
            n = paquet[i]
            morceaux.append(paquet[i + 1:i + 1 + n].decode('ascii', 'replace'))
            i += 1 + n
    except IndexError:
        return None
    return '.'.join(morceaux) or '.'


class Releve:
    def __init__(self):
        self.lock = threading.Lock()
        self.noms = []
        self.connects = []

    def nom(self, n):
        with self.lock:
            self.noms.append(n)
        print(f'sans_sortie : {time.strftime("%H:%M:%S")} nom DNS demandé : {n}', file=sys.stderr, flush=True)

    def connect(self, h):
        with self.lock:
            self.connects.append(h)
        print(f'sans_sortie : {time.strftime("%H:%M:%S")} CONNECT au mandataire : {h}', file=sys.stderr, flush=True)


def faux_dns(adresse, releve):
    fam = socket.AF_INET6 if ':' in adresse else socket.AF_INET
    s = socket.socket(fam, socket.SOCK_DGRAM)
    s.bind((adresse, 53))

    def boucle():
        while True:
            try:
                d, qui = s.recvfrom(4096)
            except OSError:
                return
            if len(d) < 12:
                continue
            n = nom_dns(d)
            if n:
                releve.nom(n)
            # Réponse « REFUSED » (rcode 5), même identifiant, même question.
            rep = d[:2] + bytes([0x81, 0x85]) + d[4:6] + b'\0\0\0\0\0\0' + d[12:]
            try:
                s.sendto(rep, qui)
            except OSError:
                pass
    threading.Thread(target=boucle, daemon=True).start()


def faux_mandataire(port, releve):
    class H(socketserver.StreamRequestHandler):
        def handle(self):
            try:
                l = self.rfile.readline(4096).decode('latin-1').strip()
            except OSError:
                return
            m = re.match(r'^(\S+)\s+(\S+)', l)
            if m:
                cible = m.group(2)
                if m.group(1) != 'CONNECT':
                    cible = re.sub(r'^\w+://([^/]+).*$', r'\1', cible)
                releve.connect(cible)
            try:
                self.wfile.write(b'HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
            except OSError:
                pass

    class S(socketserver.ThreadingTCPServer):
        allow_reuse_address = True
        daemon_threads = True
    srv = S(('127.0.0.1', port), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()


def sh(*cmd, entree=None):
    subprocess.run(cmd, check=True, input=entree, text=True, capture_output=True)


def dedans(journal, commande):
    dns = serveurs_dns()
    sh('ip', 'link', 'set', 'lo', 'up')
    # Adresse source fixe (plage de documentation 192.0.2.0/24) : sans elle, si les seuls serveurs DNS sont
    # en 127.0.0.0/8 (ex. 127.0.0.53), le noyau choisit 0.0.0.0 comme source, le refus renvoyé à
    # 0.0.0.0 n'est pas local et se perd, et la connexion attend son délai au lieu d'être refusée.
    sh('ip', 'addr', 'add', '192.0.2.254/32', 'dev', 'lo')
    sh('ip', 'route', 'add', 'default', 'dev', 'lo', 'src', '192.0.2.254')
    # IPv6 : route par défaut posée si le noyau a IPv6 ; sinon une connexion IPv6 échoue d'elle-même
    # (réseau injoignable) sans qu'aucun paquet ne parte : il n'y a rien à relever.
    subprocess.run(['ip', '-6', 'route', 'add', 'default', 'dev', 'lo'], capture_output=True)
    for a in dns:
        sh('ip', 'addr', 'add', a + ('/128' if ':' in a else '/32'), 'dev', 'lo')
    regles = f"""table inet {TABLE} {{
  set sorties4 {{ type ipv4_addr . inet_proto . inet_service; flags dynamic; size 65535; }}
  set sorties6 {{ type ipv6_addr . inet_proto . inet_service; flags dynamic; size 65535; }}
  chain sortie {{
    type filter hook output priority 0; policy accept;
    ip daddr 127.0.0.0/8 accept
    ip6 daddr ::1 accept
    # Adresses de la machine dans cet espace de noms : la boucle locale et les faux serveurs DNS
    # (ainsi que les refus que la règle ci-dessous renvoie à l'expéditeur).
    fib daddr type local accept
    meta nfproto ipv4 meta l4proto {{ tcp, udp }} add @sorties4 {{ ip daddr . meta l4proto . th dport }}
    meta nfproto ipv6 meta l4proto {{ tcp, udp }} add @sorties6 {{ ip6 daddr . meta l4proto . th dport }}
    meta l4proto tcp reject with tcp reset
    reject
  }}
}}
"""
    sh('nft', '-f', '-', entree=regles)
    releve = Releve()
    for a in dns:
        faux_dns(a, releve)
    for p in mandataire():
        faux_mandataire(p, releve)
    env = dict(os.environ)
    env.pop(MARQUE, None)
    pre = []
    # Commande lancée avec les droits de l'utilisateur qui a appelé sudo (jamais root sans raison).
    if os.geteuid() == 0 and os.environ.get('SUDO_UID') and shutil.which('setpriv'):
        pre = ['setpriv', '--reuid', os.environ['SUDO_UID'], '--regid', os.environ.get('SUDO_GID', os.environ['SUDO_UID']),
               '--init-groups', '--']
    rc = subprocess.call(pre + commande, env=env)
    sorties = []
    try:
        js = json.loads(subprocess.run(['nft', '-j', 'list', 'table', 'inet', TABLE], check=True, capture_output=True, text=True).stdout)
        for o in js.get('nftables', []):
            st = o.get('set')
            if st and st.get('name', '').startswith('sorties'):
                for e in st.get('elem', []) or []:
                    v = e.get('elem', {}).get('val', e) if isinstance(e, dict) else e
                    c = v.get('concat') if isinstance(v, dict) else None
                    sorties.append(' '.join(str(x) for x in c) if c else json.dumps(v))
    except (subprocess.CalledProcessError, ValueError) as exc:
        sorties.append(f'relevé du pare-feu illisible : {exc}')
    with releve.lock:
        noms = sorted(set(releve.noms))
        connects = sorted(set(releve.connects))
    rapport = {'commande': commande, 'code': rc, 'paquets_sortants': sorted(set(sorties)),
               'noms_dns_demandes': noms, 'mandataire_connect': connects}
    texte = json.dumps(rapport, ensure_ascii=False, indent=1)
    if journal:
        with open(journal, 'w', encoding='utf-8') as f:
            f.write(texte + '\n')
    tente = bool(sorties or noms or connects)
    if tente:
        print('sans_sortie : ÉCHEC, tentative(s) de sortie réseau :\n' + texte, file=sys.stderr)
        return rc or 3
    print(f'sans_sortie : aucune tentative de sortie réseau (code de la commande : {rc})', file=sys.stderr)
    return rc


def main():
    args = sys.argv[1:]
    journal = None
    if args[:1] == ['--journal']:
        journal, args = os.path.abspath(args[1]), args[2:]
    if args[:1] == ['--']:
        args = args[1:]
    if not args:
        print(__doc__, file=sys.stderr)
        return 2
    if os.environ.get(MARQUE) == '1':
        return dedans(journal, args)
    lanceur = ['unshare', '-n'] if os.geteuid() == 0 else ['sudo', '-n', '--preserve-env', 'unshare', '-n']
    env = dict(os.environ, **{MARQUE: '1'})
    if os.geteuid() != 0:
        env['SUDO_UID'], env['SUDO_GID'] = str(os.getuid()), str(os.getgid())
    moi = [sys.executable, '-I', os.path.abspath(__file__)] + (['--journal', journal] if journal else []) + ['--'] + args
    try:
        return subprocess.call(lanceur + moi, env=env)
    except FileNotFoundError as exc:
        print(f'sans_sortie : {exc} (il faut unshare, ip et nft, et root ou sudo sans mot de passe)', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
