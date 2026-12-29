#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Bloc « vbs: » du caster suivi par l'interrupteur du VBS (propre au hub C), de bout en bout.

Le caster ne doit essayer vbsd que si le VBS est allumé dans Vigie (Réseau › VBS). Le bloc
« vbs: » du caster.yaml effectif est entre deux balises posées par deploy/caster/entrypoint.sh
(rempli au démarrage seulement si VBS_ENABLE=1) ; le back-office l'écrit ou le vide selon le
réglage, puis recharge le caster par son API, sans le redémarrer (src/castercfg.c,
caster_yaml_vbs ; src/vbs.c, mh_vbs_bloc_caster).

Écrit en salle blanche : vbsd n'est ni lu ni lancé, un faux vbsd (simple écoute TCP qui répond
404) compte les connexions. Sur 127.0.0.1 seulement : base PostgreSQL jetable
(tools/base_jetable.sh), le VRAI caster C23 (scripts/caster-c23.sh), le VRAI entrypoint du
conteneur du caster (chemins remplacés), le hub C (mh-backoffice et mh-poller sous assainisseurs),
une base créée par l'API et sa source NTRIP. On vérifie :

  1. entrypoint : balises toujours posées ; bloc rempli seulement si VBS_ENABLE=1 (fragment du
     dépôt, point de montage de VBS_MOUNTPOINT) ;
  2. VBS éteint : bloc vide ; un rover NEAR dans la fenêtre du VBS est servi par la base la plus
     proche sans AUCUNE connexion à vbsd ; un rover sur le point de montage VBS n'est pas servi et
     vbsd n'est pas appelé ;
  3. allumé dans Vigie : bloc écrit, identique octet pour octet à celui de l'entrypoint avec
     VBS_ENABLE=1, caster rechargé sans redémarrage (même processus) ; un rover VBS dans la
     fenêtre est aiguillé vers vbsd ; un rover NEAR ne l'est toujours pas ;
  3 bis. conteneur du moteur lancé ou recréé après le caster : le bloc change avec lui, le caster est
     rechargé et relit son adresse ; ensuite, plus rien ;
  4. caster redémarré avec VBS_ENABLE=0 alors que Vigie dit allumé : mh-poller remet le bloc au
     tour suivant (une minute au plus) ;
  5. éteint dans Vigie : bloc vidé, même processus, plus aucun appel de vbsd ;
  6. balises absentes (caster pas encore redémarré après la mise à jour) : fichier laissé tel
     quel, averti une fois dans le journal ;
  7. journaux du hub sans rapport d'assainisseur.

  tools/base_jetable.sh python3 -I tools/essai_vbs_caster.py --c build/mh-backoffice-san \
      --poller build/mh-poller-san --caster …/caster

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont tirés au sort.
"""
import argparse
import json
import os
import re
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE = ICI.parents[2]
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

DEBUT = '# début : bloc VBS géré par le hub'
FIN = '# fin : bloc VBS géré par le hub'

echecs = []
passes = 0


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''), flush=True)
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None):
    d = json.dumps(corps).encode() if corps is not None else None
    r = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', data=d, method=methode)
    if d is not None:
        r.add_header('Content-Type', 'application/json')
    if jeton:
        r.add_header('Authorization', f'Bearer {jeton}')
    try:
        with urllib.request.urlopen(r, timeout=60) as rep:
            b = rep.read()
            return rep.status, (json.loads(b) if b else None)
    except urllib.error.HTTPError as e:
        b = e.read()
        try:
            return e.code, json.loads(b)
        except ValueError:
            return e.code, b.decode(errors='replace')


def attendre(cond, delai, pas=0.2):
    fin = time.time() + delai
    while time.time() < fin:
        if cond():
            return True
        time.sleep(pas)
    return cond()


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame_rtcm():
    corps = bytes([0x3E, 0xD0]) + bytes(17)  # 1005, 19 octets
    tete = bytes([0xD3, 0x00, len(corps)])
    c = crc24q(tete + corps)
    return tete + corps + bytes([c >> 16, (c >> 8) & 0xFF, c & 0xFF])


def gga(lat, lon):
    def dm(v, chiffres):
        a = abs(v)
        d = int(a)
        return '%0*d%010.7f' % (chiffres, d, (a - d) * 60)
    corps = 'GPGGA,120000.00,%s,N,%s,E,4,12,0.90,100.000,M,47.000,M,,' % (dm(lat, 2), dm(lon, 3))
    somme = 0
    for o in corps.encode():
        somme ^= o
    return ('$%s*%02X\r\n' % (corps, somme)).encode()


class Source(threading.Thread):
    """Source NTRIP 1 (comme une base) qui pousse une trame toutes les 100 ms."""

    def __init__(self, port, montage, mdp):
        super().__init__(daemon=True)
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.sendall(f'SOURCE {mdp} /{montage}\r\nSource-Agent: NTRIP essai-vbs-caster\r\n\r\n'.encode())
        self.reponse = self.s.recv(256).decode(errors='replace')
        self.arret = threading.Event()
        self.start()

    def run(self):
        t = trame_rtcm()
        while not self.arret.is_set():
            try:
                self.s.sendall(t)
            except OSError:
                return
            time.sleep(0.1)

    def fermer(self):
        self.arret.set()
        self.s.close()


class FauxVbsd(threading.Thread):
    """Écoute TCP à la place de vbsd : garde la première ligne de chaque requête, répond 404."""

    def __init__(self):
        super().__init__(daemon=True)
        self.e = socket.socket()
        self.e.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.e.bind(('127.0.0.1', 0))
        self.e.listen(16)
        self.e.settimeout(0.5)
        self.port = self.e.getsockname()[1]
        self.requetes = []
        self.verrou = threading.Lock()
        self.arret = threading.Event()
        self.start()

    def run(self):
        while not self.arret.is_set():
            try:
                c, _ = self.e.accept()
            except (socket.timeout, OSError):
                continue
            c.settimeout(3)
            brut = b''
            try:
                while b'\r\n\r\n' not in brut and len(brut) < 8192:
                    b = c.recv(4096)
                    if not b:
                        break
                    brut += b
                c.sendall(b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n')
            except OSError:
                pass
            c.close()
            with self.verrou:
                self.requetes.append(brut.split(b'\r\n')[0].decode(errors='replace'))

    def nombre(self):
        with self.verrou:
            return len(self.requetes)

    def derniere(self):
        with self.verrou:
            return self.requetes[-1] if self.requetes else ''

    def fermer(self):
        self.arret.set()
        self.e.close()


class Rover:
    """Rover NTRIP 2 : statut (« 200 », « 404 »… ou « EOF »), puis GGA et lecture du flux."""

    def __init__(self, port, montage):
        self.s = socket.create_connection(('127.0.0.1', port), timeout=10)
        self.s.sendall((f'GET /{montage} HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\n'
                        f'User-Agent: NTRIP essai-vbs-caster\r\n\r\n').encode())
        brut = b''
        while b'\r\n\r\n' not in brut:
            try:
                b = self.s.recv(4096)
            except OSError:
                b = b''
            if not b:
                break
            brut += b
        tete, _, self.reste = brut.partition(b'\r\n\r\n')
        m = re.match(rb'(?:HTTP/1\.[01]|ICY) (\d{3})', tete)
        self.statut = m.group(1).decode() if m else 'EOF'

    def envoyer(self, donnees):
        try:
            self.s.sendall(donnees)
            return True
        except OSError:
            return False

    def recoit(self, n=40, delai=8):
        d = len(self.reste)
        fin = time.time() + delai
        self.s.settimeout(0.5)
        while d < n and time.time() < fin:
            try:
                b = self.s.recv(4096)
            except socket.timeout:
                continue
            except OSError:
                return False
            if not b:
                return False
            d += len(b)
        return d >= n

    def fermer(self):
        self.s.close()


CASTER_YAML = '''---
# Caster de l'essai : comme deploy/caster/caster.yaml, sur la boucle locale, ports tirés.
listen:
  - port:   {ntrip}
    ip:     127.0.0.1
    no_adm: true
  - port:   {adm}
    ip:     127.0.0.1
host_auth_file:   {etc}/host.auth
blocklist_file:   {etc}/generated/blocklist
source_auth_file: {etc}/generated/source.auth
sourcetable_file: {etc}/generated/sourcetable.dat
access_log: {run}/access.log
log:        {run}/caster.log
log_level:  INFO
admin_user: admin
'''

# Rover à environ 22 km de la base B1 (45,0° N ; 3,0° E) : dans la fenêtre du VBS (13 à 60 km).
LAT_ROVER, LON_ROVER = 45.2, 3.0


def entrypoint(w, etc, env_vbs, mapi):
    """Joue deploy/caster/entrypoint.sh (chemins /etc/rtkc remplacés) ; rend le caster.yaml produit."""
    script = (RACINE / 'deploy' / 'caster' / 'entrypoint.sh').read_text().replace('/etc/rtkc', str(etc))
    (w / 'entrypoint.sh').write_text(script)
    env = {'PATH': '/usr/bin:/bin', 'MAPI_PASSWORD': mapi, 'FRONTAL_SUBNET_PREFIX': '172.31.254',
           'VBS_MOUNTPOINT': 'VBS'}
    env.update(env_vbs)
    r = subprocess.run(['sh', str(w / 'entrypoint.sh'), 'true'], env=env, capture_output=True, text=True,
                       timeout=60)
    if r.returncode != 0:
        raise RuntimeError(f'entrypoint : code {r.returncode} : {r.stderr[-400:]}')
    return (etc / 'generated' / 'caster.yaml').read_text()


def bloc(texte):
    """Lignes entre les balises (None si elles ne sont pas une fois chacune, dans l'ordre)."""
    lignes = texte.split('\n')
    if lignes.count(DEBUT) != 1 or lignes.count(FIN) != 1:
        return None
    d, f = lignes.index(DEBUT), lignes.index(FIN)
    return lignes[d + 1:f] if d < f else None


def journal(chemin):
    try:
        return chemin.read_text(errors='replace')
    except OSError:
        return ''


def essais(args, st, racine):
    etc = racine / 'etc' / 'rtkc'
    gen = etc / 'generated'
    run = racine / 'caster-run'
    gen.mkdir(parents=True)
    run.mkdir()
    dep = RACINE / 'deploy' / 'caster'
    ntrip, adm, port = banc.port_libre(), banc.port_libre(), banc.port_libre()
    vbsd = FauxVbsd()
    for f in ('sourcetable.header', 'blocklist'):
        shutil.copy(dep / f, etc / f)
    (etc / 'host.auth').write_text('# aucun caster amont dans cet essai\n')
    (etc / 'caster.yaml').write_text(CASTER_YAML.format(ntrip=ntrip, adm=adm, etc=etc, run=run))
    # Fragment du dépôt, hôte et port de vbsd remplacés par ceux du faux vbsd.
    frag = (dep / 'caster-vbs.yaml').read_text()
    frag2 = re.sub(r'(?m)^(  - host: +)vbsd$', r'\g<1>127.0.0.1', frag)
    frag2 = re.sub(r'(?m)^(    port: +)2102$', rf'\g<1>{vbsd.port}', frag2)
    verifier('fragment du dépôt : hôte et port de vbsd trouvés', frag2.count('127.0.0.1') == 1
             and str(vbsd.port) in frag2, frag2)
    (etc / 'caster-vbs.yaml').write_text(frag2)

    print('1. entrypoint du caster')
    allume = entrypoint(racine, etc, {'VBS_ENABLE': '1'}, st['mapi_password'])
    b1 = bloc(allume)
    verifier('VBS_ENABLE=1 : balises posées, bloc « vbs: » rempli',
             b1 is not None and 'vbs:' in b1 and '    vbs_mountpoint:  VBS' in b1, allume[-600:])
    eteint = entrypoint(racine, etc, {'VBS_ENABLE': '0'}, st['mapi_password'])
    verifier('VBS_ENABLE=0 : balises posées, bloc vide', bloc(eteint) == [], eteint[-300:])
    verifier('VBS_ENABLE absent : bloc vide', bloc(entrypoint(racine, etc, {}, st['mapi_password'])) == [])
    verifier('hors du bloc, les deux versions sont identiques',
             allume.replace('\n'.join(b1) + '\n', '', 1) == eteint if b1 else False)

    journal_caster = (racine / 'caster.out').open('wb')
    caster = subprocess.Popen([args.caster, '-c', str(gen / 'caster.yaml')], cwd=run,
                              env={'PATH': '/usr/bin:/bin'}, stdout=journal_caster, stderr=subprocess.STDOUT)
    pid = caster.pid
    hub = None
    sources = []
    try:
        if not attendre(lambda: socket.socket().connect_ex(('127.0.0.1', ntrip)) == 0, 20):
            raise RuntimeError('caster injoignable')
        env = banc.env_hub(st, 'essai', port, racine)
        env.update({'CASTER_CONFIG_DIR': str(gen), 'CASTER_PORT': str(ntrip), 'CASTER_ADM_PORT': str(adm),
                    'MH_POLLER': str(Path(args.poller).resolve()), 'VBS_MOUNTPOINT': 'VBS',
                    'CASTER_VBS_YAML': str(etc / 'caster-vbs.yaml'), 'VBSD_BIN': str(racine / 'programme' / 'vbsd'),
                    'VBS_ETAT_DIR': str(racine / 'vbs-bin'),
                    'SOURCETABLE_HEADER': str(etc / 'sourcetable.header'), 'BLOCKLIST_BASE': str(etc / 'blocklist')})
        hub = banc.Hub('c-vbs-caster', Path(args.c).resolve(), env, port, racine)
        hub.attendre(120)
        jhub = racine / 'c-vbs-caster.log'
        s, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin',
                                                                  'password': st['admin_password']})
        if s != 200:
            raise RuntimeError(f'connexion refusée ({s})')
        admin = v['token']
        s, v = appel(port, 'POST', '/api/v1/bases', admin,
                     {'mountpoint': 'B1', 'identifier': 'Base B1', 'country': 'FRA', 'lat': 45.0, 'lon': 3.0,
                      'state': 'active'})
        verifier('base B1 créée', s in (200, 201), f'{s} {v}')
        mdp = (v or {}).get('source_credentials', {}).get('password') or ''
        verifier('B1 : identifiants de source écrits pour le caster',
                 attendre(lambda: 'B1:' in journal(gen / 'source.auth'), 30))
        time.sleep(1.0)
        src = Source(ntrip, 'B1', mdp)
        sources.append(src)
        verifier('B1 : source acceptée par le caster', 'OK' in src.reponse, src.reponse.strip())

        def rover_near(texte):
            n0 = vbsd.nombre()
            r = Rover(ntrip, 'NEAR')
            ok = r.statut == '200' and r.envoyer(gga(LAT_ROVER, LON_ROVER)) and r.recoit()
            time.sleep(2.0)
            ok2 = r.envoyer(gga(LAT_ROVER + 0.01, LON_ROVER)) and r.recoit(n=200)
            r.fermer()
            verifier(f'{texte} : rover NEAR dans la fenêtre du VBS servi par B1', ok and ok2, r.statut)
            verifier(f'{texte} : rover NEAR : aucune connexion à vbsd', vbsd.nombre() == n0, vbsd.derniere())

        print('2. VBS éteint (défaut)')
        verifier('éteint : caster.yaml tel que l\'entrypoint l\'a écrit (bloc vide)',
                 (gen / 'caster.yaml').read_text() == eteint)
        rover_near('éteint')
        n0 = vbsd.nombre()
        r = Rover(ntrip, 'VBS')
        envoye = r.statut == '200' and r.envoyer(gga(LAT_ROVER, LON_ROVER))
        time.sleep(3.0)
        r.fermer()
        verifier('éteint : point de montage VBS refusé par le caster', r.statut != '200' and not envoye, r.statut)
        verifier('éteint : rover VBS : aucune connexion à vbsd', vbsd.nombre() == n0, vbsd.derniere())

        print('3. VBS allumé dans Vigie')
        s, v = appel(port, 'PUT', '/api/v1/vbs/settings', admin, {'enabled': True})
        verifier('allumer : 200, caster rechargé', s == 200 and (v or {}).get('caster', {}).get('synced') is True,
                 f'{s} {v}')
        verifier('allumé : bloc écrit, identique à celui de l\'entrypoint avec VBS_ENABLE=1',
                 (gen / 'caster.yaml').read_text() == allume, (gen / 'caster.yaml').read_text()[-500:])
        verifier('allumé : caster rechargé sans redémarrage (même processus)',
                 caster.poll() is None and caster.pid == pid)
        verifier('allumé : journal du hub (bloc ajouté, caster rechargé)',
                 'bloc VBS du caster ajouté' in journal(jhub)
                 and 'configuration du caster régénérée et rechargée' in journal(jhub))
        n0 = vbsd.nombre()
        r = Rover(ntrip, 'VBS')
        ok = r.statut == '200' and r.envoyer(gga(LAT_ROVER, LON_ROVER))
        appele = attendre(lambda: vbsd.nombre() > n0, 10)
        repli = r.recoit()
        r.fermer()
        verifier('allumé : rover VBS dans la fenêtre aiguillé vers vbsd',
                 ok and appele and vbsd.derniere().startswith('GET /45.'), f'{r.statut} {vbsd.derniere()!r}')
        verifier('allumé : vbsd refuse (404), rover servi par B1 (repli)', repli)
        rover_near('allumé')

        print('3 bis. Conteneur du moteur recréé : le caster doit relire son adresse')
        (racine / 'vbs-bin').mkdir()
        lancement = racine / 'vbs-bin' / 'moteur-etat.json'
        recharges = lambda: journal(jhub).count('configuration du caster régénérée et rechargée')  # noqa: E731
        for depart in (1700000000, 1700000900):
            avant = recharges()
            lancement.write_text(json.dumps({'schema_version': 1, 'address': '172.31.0.9', 'launched_at': depart}) + '\n')
            verifier(f'moteur lancé à {depart} : bloc changé et caster rechargé au tour suivant (90 s au plus)',
                     attendre(lambda: f'lancé à {depart}.' in (gen / 'caster.yaml').read_text()
                              and recharges() > avant, 90), (gen / 'caster.yaml').read_text()[-400:])
        verifier('... même processus du caster', caster.poll() is None and caster.pid == pid)
        n0 = vbsd.nombre()
        r = Rover(ntrip, 'VBS')
        ok = r.statut == '200' and r.envoyer(gga(LAT_ROVER, LON_ROVER))
        verifier('... un rover VBS est toujours aiguillé vers vbsd', ok and attendre(lambda: vbsd.nombre() > n0, 10))
        r.fermer()
        avant = recharges()
        time.sleep(65)
        verifier('... rien de changé : pas de nouveau rechargement', recharges() == avant)
        lancement.unlink()
        verifier('état du lanceur retiré : bloc d\'origine', attendre(
            lambda: (gen / 'caster.yaml').read_text() == allume, 90))

        print('4. Caster redémarré avec VBS_ENABLE=0, Vigie dit allumé')
        entrypoint(racine, etc, {'VBS_ENABLE': '0'}, st['mapi_password'])
        verifier('entrypoint : bloc vide au démarrage', (gen / 'caster.yaml').read_text() == eteint)
        verifier('mh-poller remet le bloc au tour suivant (90 s au plus)',
                 attendre(lambda: (gen / 'caster.yaml').read_text() == allume, 90, 1.0))

        print('5. VBS éteint dans Vigie')
        s, v = appel(port, 'PUT', '/api/v1/vbs/settings', admin, {'enabled': False})
        verifier('éteindre : 200, caster rechargé', s == 200 and (v or {}).get('caster', {}).get('synced') is True,
                 f'{s} {v}')
        verifier('éteint : bloc vidé (comme l\'entrypoint avec VBS_ENABLE=0)',
                 (gen / 'caster.yaml').read_text() == eteint)
        verifier('éteint : même processus du caster', caster.poll() is None and caster.pid == pid)
        verifier('éteint : journal du hub (bloc retiré)', 'bloc VBS du caster retiré' in journal(jhub))
        n0 = vbsd.nombre()
        r = Rover(ntrip, 'VBS')
        envoye = r.statut == '200' and r.envoyer(gga(LAT_ROVER, LON_ROVER))
        time.sleep(3.0)
        r.fermer()
        verifier('éteint : point de montage VBS refusé de nouveau', r.statut != '200' and not envoye, r.statut)
        verifier('éteint : plus aucun appel de vbsd', vbsd.nombre() == n0, vbsd.derniere())
        rover_near('éteint de nouveau')

        print('6. Balises absentes')
        sans = '\n'.join(x for x in eteint.split('\n') if x not in (DEBUT, FIN))
        (gen / 'caster.yaml').write_text(sans)
        s, v = appel(port, 'PUT', '/api/v1/vbs/settings', admin, {'enabled': True})
        verifier('allumer sans balises : 200', s == 200, f'{s} {v}')
        verifier('sans balises : caster.yaml laissé tel quel', (gen / 'caster.yaml').read_text() == sans)
        verifier('sans balises : averti dans le journal du hub',
                 'balises absentes ou en double' in journal(jhub))
        double = eteint + DEBUT + '\n' + FIN + '\n'
        (gen / 'caster.yaml').write_text(double)
        s, v = appel(port, 'PUT', '/api/v1/vbs/settings', admin, {'enabled': False})
        s, v = appel(port, 'PUT', '/api/v1/vbs/settings', admin, {'enabled': True})
        verifier('balises en double : caster.yaml laissé tel quel', (gen / 'caster.yaml').read_text() == double)
        verifier('le caster tourne toujours (même processus)', caster.poll() is None and caster.pid == pid)
        s, v = appel(port, 'PUT', '/api/v1/vbs/settings', admin, {'enabled': False})
    finally:
        for src in sources:
            src.fermer()
        code_hub = hub.arreter() if hub else None
        caster.terminate()
        try:
            caster.wait(timeout=15)
        except subprocess.TimeoutExpired:
            caster.kill()
            caster.wait(timeout=5)
        journal_caster.close()
        vbsd.fermer()

    print('7. Journaux')
    tout = ''.join(journal(p) for p in racine.glob('*.log'))
    verifier('journaux du hub sans rapport d\'assainisseur',
             'AddressSanitizer' not in tout and 'runtime error' not in tout and 'LeakSanitizer' not in tout)
    verifier('hub arrêté proprement', code_hub == 0, str(code_hub))
    verifier('mots de passe absents des journaux du hub',
             st['admin_password'] not in tout and st['mapi_password'] not in tout)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--poller', default=str(ICI.parent / 'build' / 'mh-poller-san'))
    ap.add_argument('--caster', required=True, help='le caster C23 (scripts/caster-c23.sh donne son chemin)')
    args = ap.parse_args()
    args.caster = str(Path(args.caster).resolve())
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_vbs_caster : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-caster.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        if os.environ.get('ESSAI_GARDER'):
            print(f'dossier gardé : {racine}')
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_caster : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
