#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Adoption PPP d'une position de référence (POST /api/v1/ppp/bases/{mp}/adopt), de bout en bout,
jugée sur les critères gelés de docs/hub-c/adoption-ppp-criteres.md (C1 à C10).

Tout tourne sur 127.0.0.1 : base PostgreSQL jetable (tools/base_jetable.sh, MH_PUB_DB_URL), hub C,
tâches de fond (mh-poller, qui relit le flux des relais), relais (mh-transform, règle
position_from_reference), faux caster d'administration (build/faux-caster) et faux caster NTRIP
écrit ici : il sert la base BASE1 (une 1005 de R0 par seconde, ce que pousse la base), reçoit la
publication du relais (BASE1_T) et la renvoie aux clients qui la lisent, comme un caster. Pannes
injectées : droits SQL retirés (REVOKE), dossier du caster remplacé par un fichier, relais et
caster d'administration arrêtés, déclencheurs SQL lents (concurrence, arrêt brutal), SIGKILL du hub
et des tâches de fond. Le hub tourne sous un rôle PostgreSQL ordinaire (non superutilisateur),
propriétaire de sa base.

  tools/base_jetable.sh python3 -I tools/essai_adoption_ppp.py --c build/mh-backoffice-san \\
      --poller build/mh-poller-san --transform build/mh-transform-san --faux-caster build/faux-caster \\
      [--sortie resultats.json]

Chaque contrôle imprime « ok » ou « ÉCHEC » ; sortie 1 au moindre échec. Rien ne sort de la
machine ; mots de passe factices ; aucune donnée réelle.
"""
import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-adopt'
MP, CIBLE = 'BASE1', 'BASE1_T'
R0 = (4627851.0000, 119640.0000, 4372993.0000)   # référence d'origine (déclarée)
R1 = (4627851.1000, 119639.9500, 4372993.0800)   # moyenne PPP proposée (~14 cm plus loin)
R2 = (4627851.2000, 119639.9000, 4372993.1600)   # seconde moyenne (adoption concurrente)
TOL = 0.001
RES = {}
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)
    return cond


def note(cle, valeur):
    RES[cle] = valeur
    print(f'  {cle} = {json.dumps(valeur, ensure_ascii=False)[:600]}', flush=True)


def proche(a, b, tol=TOL):
    return a is not None and b is not None and all(abs(x - y) <= tol for x, y in zip(a, b))


# ----------------------------------------------------------------------------- RTCM 1005

def crc24q(b):
    crc = 0
    for x in b:
        crc ^= x << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame_1005(xyz, sta=42):
    champs = [(1005, 12), (sta, 12), (0, 6), (1, 1), (0, 1), (0, 1), (0, 1)]
    q = [round(v * 10000) for v in xyz]
    champs += [(q[0] & ((1 << 38) - 1), 38), (0, 1), (0, 1), (q[1] & ((1 << 38) - 1), 38), (0, 2),
               (q[2] & ((1 << 38) - 1), 38)]
    v, n = 0, 0
    for val, w in champs:
        v = (v << w) | val
        n += w
    pad = (-n) % 8
    v <<= pad
    pl = v.to_bytes((n + pad) // 8, 'big')
    tete = bytes([0xD3, (len(pl) >> 8) & 3, len(pl) & 0xFF])
    c = crc24q(tete + pl)
    return tete + pl + c.to_bytes(3, 'big')


def lire_1005(flux):
    """(positions ECEF des 1005/1006 trouvées, octets consommés) ; CRC vérifié."""
    out, i = [], 0
    while i + 6 <= len(flux):
        if flux[i] != 0xD3:
            i += 1
            continue
        L = ((flux[i + 1] & 3) << 8) | flux[i + 2]
        if i + 6 + L > len(flux):
            break
        tr = flux[i:i + 3 + L + 3]
        if crc24q(tr[:-3]) != int.from_bytes(tr[-3:], 'big'):
            i += 1
            continue
        pl = int.from_bytes(tr[3:3 + L], 'big')
        nb = 8 * L
        get = lambda off, w: (pl >> (nb - off - w)) & ((1 << w) - 1)  # noqa: E731
        sgn = lambda x: x - (1 << 38) if x & (1 << 37) else x  # noqa: E731
        if get(0, 12) in (1005, 1006):
            out.append((sgn(get(34, 38)) / 1e4, sgn(get(74, 38)) / 1e4, sgn(get(114, 38)) / 1e4))
        i += 3 + L + 3
    return out, i


# ----------------------------------------------------------------------------- faux caster NTRIP

class FauxNtrip:
    """Sert MP (une 1005 de R0 par seconde) ; reçoit les publications (POST) et les renvoie aux
    clients (GET) du point publié ; un point inconnu reçoit une sourcetable vide, comme un caster."""

    def __init__(self, xyz_source):
        self.xyz = xyz_source
        self.lock = threading.Lock()
        self.pubs = []          # [point, [(instant, position 1005)], instant d'ouverture]
        self.abonnes = {}       # point publié -> [sockets clients]
        self.publies = set()
        self.gets = {}          # point -> nombre de GET
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(32)
        self.port = self.s.getsockname()[1]
        self.arret = False
        self.conns = []
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.arret:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            self.conns.append(c)
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def _servir(self, c):
        try:
            d = b''
            while b'\r\n\r\n' not in d:
                x = c.recv(1)
                if not x:
                    return
                d += x
            ligne = d.split(b'\r\n')[0].decode('latin-1').split(' ')
            point = ligne[1].lstrip('/') if len(ligne) > 1 else ''
            if ligne[0] == 'GET':
                with self.lock:
                    self.gets[point] = self.gets.get(point, 0) + 1
                    publie = point in self.publies
                if point == MP:
                    c.sendall(b'ICY 200 OK\r\n\r\n')
                    while not self.arret:
                        c.sendall(trame_1005(self.xyz))
                        time.sleep(1.0)
                elif publie:
                    c.sendall(b'ICY 200 OK\r\n\r\n')
                    with self.lock:
                        self.abonnes.setdefault(point, []).append(c)
                    while not self.arret and c.recv(1024):
                        pass
                else:
                    c.sendall(b'SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nENDSOURCETABLE\r\n')
                    c.close()
            elif ligne[0] == 'POST':
                c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n')
                pub = [point, [], time.time()]
                with self.lock:
                    self.pubs.append(pub)
                    self.publies.add(point)
                f = c.makefile('rb')
                tampon = b''
                try:
                    while True:
                        l = f.readline()
                        if not l:
                            return
                        n = int(l.strip().split(b';')[0] or b'0', 16)
                        if n == 0:
                            return
                        dd = f.read(n)
                        f.read(2)
                        tampon += dd
                        pos, fin = lire_1005(tampon)
                        tampon = tampon[fin:]
                        t = time.time()
                        with self.lock:
                            pub[1].extend((t, p) for p in pos)
                            abonnes = list(self.abonnes.get(point, []))
                        for a in abonnes:
                            try:
                                a.sendall(dd)
                            except OSError:
                                with self.lock:
                                    if a in self.abonnes.get(point, []):
                                        self.abonnes[point].remove(a)
                finally:
                    with self.lock:
                        if not any(p is not pub and p[0] == point for p in self.pubs[-1:]):
                            self.publies.discard(point)
                        for a in self.abonnes.pop(point, []):
                            try:
                                a.close()
                            except OSError:
                                pass
        except OSError:
            pass

    def publications(self, point=CIBLE):
        with self.lock:
            return [p for p in self.pubs if p[0] == point]

    def derniere_1005(self, apres=0.0, point=CIBLE):
        with self.lock:
            l = [(t, p) for pub in self.pubs if pub[0] == point for t, p in pub[1] if t >= apres]
        return l[-1] if l else None

    def nb_get(self, point):
        with self.lock:
            return self.gets.get(point, 0)

    def fermer(self):
        self.arret = True
        self.s.close()
        for c in list(self.conns):
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


# ----------------------------------------------------------------------------- outils

class Pile:
    """Hub, tâches de fond et relais, avec la même configuration."""

    def __init__(self, a, base_url, url_role, racine, extra, nom):
        self.a, self.racine, self.nom = a, racine, nom
        self.h = socle.Hub(Path(a.c).resolve(), base_url, 'adopt', racine / nom, dict(extra, DATABASE_URL=url_role))
        self.poller = None
        self.transform = None
        self.chemin_poller = racine / f'{nom}-poller.log'
        self.chemin_transform = racine / f'{nom}-transform.log'

    def demarrer(self):
        ok = self.h.attendre()
        self.lancer_poller()
        return ok

    def lancer_poller(self):
        self.jp = self.chemin_poller.open('ab')
        self.poller = subprocess.Popen([str(Path(self.a.poller).resolve())], env=self.h.env_hubctl,
                                       cwd=self.racine, stdout=self.jp, stderr=subprocess.STDOUT)

    def lancer_transform(self):
        self.jt = self.chemin_transform.open('ab')
        env = dict(self.h.env_hubctl, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1')
        self.transform = subprocess.Popen([str(Path(self.a.transform).resolve())], env=env, cwd=self.racine,
                                          stdout=self.jt, stderr=subprocess.STDOUT)

    def arreter_transform(self):
        if self.transform and self.transform.poll() is None:
            self.transform.send_signal(signal.SIGTERM)
            self.transform.wait(timeout=30)
        rc = self.transform.returncode if self.transform else None
        self.transform = None
        return rc

    def tuer(self):
        """SIGKILL du hub, des tâches de fond et du relais (arrêt brutal de la machine)."""
        for p in (self.h.p, self.poller, self.transform):
            if p and p.poll() is None:
                p.send_signal(signal.SIGKILL)
                p.wait()
        self.h.journal.close()

    def arreter(self):
        rcs = {}
        if self.poller and self.poller.poll() is None:
            self.poller.send_signal(signal.SIGTERM)
            self.poller.wait(timeout=60)
            rcs['poller'] = self.poller.returncode
        rcs['transform'] = self.arreter_transform()
        rcs['hub'] = self.h.arreter()
        return rcs

    def journaux(self):
        t = self.h.texte()
        for c in (self.chemin_poller, self.chemin_transform):
            if c.exists():
                t += c.read_text(errors='replace')
        return t


def q(base_url, sql):
    return socle.psql(base_url, 'adopt', sql)


def adopter(port, jeton, min_n=None, cle=None, gen=None):
    params = []
    if min_n is not None:
        params.append(f'min_n={min_n}')
    if gen is not None:
        params.append(f'expected_generation={gen}')
    ch = f'/api/v1/ppp/bases/{MP}/adopt' + ('?' + '&'.join(params) if params else '')
    t0 = time.time()
    try:
        st, js = requete(port, 'POST', ch, jeton=jeton, entetes={'Idempotency-Key': cle} if cle else None)
    except OSError as e:
        return {'statut': 0, 'erreur': str(e), 'ms': round((time.time() - t0) * 1000), 't': time.time()}
    return {'statut': st, 'corps': js, 'ms': round((time.time() - t0) * 1000), 't': time.time()}


def fiches(port, jeton):
    st, js = requete(port, 'GET', f'/api/v1/ppp/bases/{MP}/adoption', jeton=jeton)
    return js if st == 200 and isinstance(js, dict) else {}


def fiche_par_id(port, jeton, ident):
    for f in fiches(port, jeton).get('adoptions', []):
        if f.get('id') == ident:
            return f
    return None


def attendre_etat(port, jeton, ident, etat, delai):
    """Secondes avant que la fiche `ident` soit à `etat` (None si pas dans le délai) et la fiche."""
    t0 = time.time()
    f = None
    while time.time() - t0 < delai:
        f = fiche_par_id(port, jeton, ident)
        if f and f.get('etat') == etat:
            return round(time.time() - t0, 1), f
        time.sleep(1.0)
    return None, f


def etat(base_url):
    ref = q(base_url, f"SELECT ref_x, ref_y, ref_z, ref_source FROM bases WHERE mountpoint = '{MP}'")
    hist = q(base_url, f"SELECT count(*) FROM base_positions WHERE mountpoint = '{MP}' AND source = 'ppp'")
    adop = q(base_url, f"SELECT count(*) FROM base_reference_adoptions WHERE mountpoint = '{MP}'")
    gen = q(base_url, f"SELECT reference_generation FROM station_state WHERE mountpoint = '{MP}'")
    x, y, z, s = ref.split('|')
    return {'ref': [float(x), float(y), float(z)], 'ref_source': s, 'historique_ppp': int(hist),
            'adoptions': int(adop), 'generation': int(gen or 0)}


def preparer_base(base_url, mean=R1, n=120):
    """Base à R0 (déclarée), historique PPP vidé, moyenne PPP `mean` sur `n` solutions."""
    q(base_url, f"DELETE FROM base_positions WHERE mountpoint = '{MP}'")
    q(base_url, f"INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_x, ref_y, ref_z, ref_source, ref_frame, "
                f"ref_point) VALUES ('{MP}', 'local', 'active', 43.6, 1.48, {R0[0]}, {R0[1]}, {R0[2]}, 'declared', "
                f"'ETRF2000', 'arp') ON CONFLICT (mountpoint) DO UPDATE SET ref_x = {R0[0]}, ref_y = {R0[1]}, "
                f"ref_z = {R0[2]}, ref_source = 'declared', ref_frame = 'ETRF2000', ref_point = 'arp'")
    q(base_url, f"INSERT INTO base_ppp_state (mountpoint, status, fixed, at, mean_x, mean_y, mean_z, mean_n) "
                f"VALUES ('{MP}', 'fixed', true, now() - interval '2 seconds', {mean[0]}, {mean[1]}, {mean[2]}, {n}) "
                f"ON CONFLICT (mountpoint) DO UPDATE SET fixed = true, at = now() - interval '2 seconds', mean_x = {mean[0]}, "
                f"mean_y = {mean[1]}, mean_z = {mean[2]}, mean_n = {n}")
    noter_reglages(base_url)


def noter_reglages(base_url, mp=MP):
    """Note, comme le service PPP avec chaque moyenne, les réglages de la base qui ont servi au calcul
    (migration 0191 ; rien à noter sur la base d'un hub d'avant)."""
    q(base_url, "DO $$ BEGIN IF to_regclass('base_ppp_mean_settings') IS NOT NULL THEN "
                f"INSERT INTO base_ppp_mean_settings SELECT '{mp}', ppp_mean_settings('{mp}') "
                "ON CONFLICT (mountpoint) DO UPDATE SET settings = EXCLUDED.settings; END IF; END $$")


def connexion(port):
    st, js = requete(port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
    return js['token'] if st == 200 and js else ''


def demarrer_faux_mapi(bin_fc, dossier, journal, port=None):
    port = port or socle.port_libre()
    dossier.mkdir(parents=True, exist_ok=True)
    env = {'PATH': '/usr/bin:/bin', 'MAPI_USER': 'admin', 'MAPI_PASSWORD': 'mapi-factice',
           'ASAN_OPTIONS': 'detect_leaks=0'}
    p = subprocess.Popen([str(bin_fc), str(port), str(dossier), str(journal)], env=env,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(50):
        try:
            socket.create_connection(('127.0.0.1', port), timeout=0.2).close()
            break
        except OSError:
            time.sleep(0.1)
    return p, port


def lignes_depuis(texte, n):
    return texte.splitlines()[n:]


def attendre_relais_a(ntrip, xyz, delai=60):
    """Attend qu'une 1005 publiée par le relais vaille `xyz` ; secondes ou None."""
    t0 = time.time()
    while time.time() - t0 < delai:
        d = ntrip.derniere_1005(apres=t0)
        if d and proche(d[1], xyz):
            return round(time.time() - t0, 1)
        time.sleep(0.2)
    return None


# ----------------------------------------------------------------------------- scénarios

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--poller', required=True)
    ap.add_argument('--transform', required=True)
    ap.add_argument('--faux-caster', required=True)
    ap.add_argument('--racine')
    ap.add_argument('--sortie')
    a = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(a.racine) if a.racine else Path(tempfile.mkdtemp(prefix='essai-adoption-'))
    racine.mkdir(parents=True, exist_ok=True)
    print(f'dossier de l\'essai : {racine}')

    # --- S-ROLE : rôle SQL ordinaire, propriétaire de sa base.
    print('== S-ROLE : hub sous un rôle PostgreSQL ordinaire')
    socle.psql(base_url, 'postgres', "CREATE ROLE hubessai LOGIN NOSUPERUSER NOCREATEDB NOCREATEROLE")
    socle.psql(base_url, 'postgres', "CREATE DATABASE adopt OWNER hubessai")
    u = urllib.parse.urlsplit(base_url)
    url_role = urllib.parse.urlunsplit((u.scheme, f'hubessai@{u.hostname}:{u.port}', '/adopt', u.query, ''))
    mapi_dir, mapi_journal = racine / 'mapi', racine / 'mapi.log'
    fc, mapi_port = demarrer_faux_mapi(Path(a.faux_caster).resolve(), mapi_dir, mapi_journal)
    ntrip = FauxNtrip(R0)
    caster_dir = racine / 'caster'
    caster_dir.mkdir(parents=True, exist_ok=True)
    extra = {'ADMIN_PASSWORD': ADMIN, 'CASTER_ADM_PORT': str(mapi_port), 'CASTER_PORT': str(ntrip.port),
             'CASTER_CONFIG_DIR': str(caster_dir), 'MAPI_PASSWORD': 'mapi-factice', 'MH_LOG': 'info'}
    pile = Pile(a, base_url, url_role, racine, extra, 'hub')
    verifier(pile.demarrer(), 'le hub démarre sous un rôle non superutilisateur')
    note('role_super', q(base_url, "SELECT rolsuper FROM pg_roles WHERE rolname = 'hubessai'"))
    jeton = connexion(pile.h.port)
    verifier(bool(jeton), 'connexion de l\'administrateur')
    admin_id = int(q(base_url, "SELECT id FROM users WHERE username = 'admin'"))

    # Relais BASE1 → BASE1_T (position_from_reference), lancé une fois la base créée.
    preparer_base(base_url)
    q(base_url, "INSERT INTO transform_rules (id, name, source_mount, target_mount, rules, enabled, target_password) "
                f"VALUES (1, 'essai', '{MP}', '{CIBLE}', '{{\"position_from_reference\": true}}', true, 'mdp-cible')")
    pile.lancer_transform()
    t = attendre_relais_a(ntrip, R0, 60)
    verifier(t is not None, f'le relais publie {CIBLE} avec la 1005 de R0 ({t} s)')

    # --- C8 / S0b : critère minimal tenu par le serveur.
    print('== S0b : critère d\'adoption (min_n du client)')
    st, js = requete(pile.h.port, 'GET', '/api/v1/ppp/adoption/settings', jeton=jeton)
    verifier(st == 200 and js and js.get('min_n') == 720, f'minimum du serveur : 720 par défaut ({st} {js})')
    preparer_base(base_url, mean=R1, n=1)
    e0 = etat(base_url)
    r1 = adopter(pile.h.port, jeton, min_n=1)
    r0 = adopter(pile.h.port, jeton, min_n=0)
    preparer_base(base_url, mean=R1, n=120)
    r720 = adopter(pile.h.port, jeton, min_n=60)
    verifier(r720['statut'] == 400, '120 mesures refusées avec le minimum initial de 720')
    st, _ = requete(pile.h.port, 'PUT', '/api/v1/ppp/adoption/settings', {'min_n': 60}, jeton=jeton)
    verifier(st == 200, 'un minimum explicite de 60 reste possible')
    r200 = adopter(pile.h.port, jeton, min_n=200)
    e1 = etat(base_url)
    note('S0b', {'min_n_1': r1['statut'], 'min_n_0': r0['statut'], 'min_n_200': r200['statut'],
                 'message': (r1.get('corps') or {}).get('error')})
    verifier(r1['statut'] == 400 and r0['statut'] == 400, 'C8 : min_n=1 et min_n=0 avec 1 solution → 400')
    verifier(r200['statut'] == 400, 'C8 : min_n=200 avec 120 solutions → 400')
    verifier(e1['ref'] == list(R0) and e1['historique_ppp'] == 0 and e1['adoptions'] == e0['adoptions'],
             'C8 : rien changé après les refus')
    st, js = requete(pile.h.port, 'PUT', '/api/v1/ppp/adoption/settings', {'min_n': 0}, jeton=jeton)
    verifier(st == 400, f'réglage : 0 refusé ({st})')
    st, js = requete(pile.h.port, 'PUT', '/api/v1/ppp/adoption/settings', {'min_n': 150}, jeton=jeton)
    r150 = adopter(pile.h.port, jeton, min_n=1)
    st2, _ = requete(pile.h.port, 'PUT', '/api/v1/ppp/adoption/settings', {'min_n': 60}, jeton=jeton)
    verifier(st == 200 and st2 == 200 and r150['statut'] == 400,
             f'C8 : minimum réglé à 150 par l\'administrateur → 120 solutions refusées malgré min_n=1 ({r150["statut"]})')

    # --- S0 / S7 : adoption nominale, relais diffusant la référence.
    print('== S0 + S7 : adoption nominale, relais position_from_reference en marche')
    preparer_base(base_url, mean=R1, n=120)
    verifier(attendre_relais_a(ntrip, R0, 30) is not None, 'le relais diffuse R0 avant l\'adoption')
    gets_source = ntrip.nb_get(MP)
    pubs_avant = len(ntrip.publications())
    e0 = etat(base_url)
    n_log = len(pile.h.texte().splitlines())
    r = adopter(pile.h.port, jeton, cle='essai-s0')
    t_rep = r['t']
    c = r.get('corps') or {}
    f = c.get('adoption') or {}
    note('S0_reponse', {k: c.get(k) for k in ('adopted', 'ecef', 'n', 'etat_texte', 'rejeu', 'deja_en_vigueur', 'sourcetable')}
         | {'etat': f.get('etat'), 'statut': r['statut'], 'ms': r['ms']})
    verifier(r['statut'] == 200 and c.get('adopted') is True and proche(c.get('ecef'), R1, 1e-9), 'S0 : 200, adoptée, ecef = R1')
    verifier(f.get('etat') == 'diffusion_en_attente', f'C2 : la réponse dit « diffusion en attente », pas « diffusée » ({f.get("etat")})')
    verifier((c.get('sourcetable') or {}).get('ok') is True, 'S0 : sourcetable à jour (ok)')
    e1 = etat(base_url)
    verifier(e1['ref'] == list(R1) and e1['ref_source'] == 'ppp' and e1['historique_ppp'] == 1 and e1['adoptions'] == e0['adoptions'] + 1,
             'S0 : référence R1, 1 ligne d\'historique, 1 fiche d\'adoption')
    verifier(e1['generation'] == e0['generation'] + 1, 'S0 : une génération de référence de plus')
    # C6 : le relais publie R1 sans reconnexion.
    t0 = time.time()
    t_r1 = None
    while time.time() - t0 < 30:
        d = ntrip.derniere_1005(apres=t_rep)
        if d and proche(d[1], R1):
            t_r1 = round(d[0] - t_rep, 1)
            break
        time.sleep(0.2)
    note('S7_1005_R1_apres_s', t_r1)
    verifier(t_r1 is not None and t_r1 < 30, f'C6 : 1005 publiée = R1 en {t_r1} s (< 30 s)')
    verifier(ntrip.nb_get(MP) == gets_source and len(ntrip.publications()) == pubs_avant,
             f'C6 : aucune nouvelle connexion à la source ({ntrip.nb_get(MP)} = {gets_source}) ni de publication '
             f'({len(ntrip.publications())} = {pubs_avant})')
    dt, fv = attendre_etat(pile.h.port, jeton, f.get('id'), 'diffusee_verifiee', 90)
    note('S0_verifiee_apres_s', dt)
    verifier(dt is not None, f'C2 : « diffusée et vérifiée » après lecture du relais ({dt} s)')
    if fv:
        rl = fv.get('relais') or []
        verifier(len(rl) == 1 and rl[0].get('cible') == CIBLE and rl[0].get('etat') == 'verifiee' and proche(rl[0].get('lu'), R1),
                 f'C2 : relais relu, 1005 lue = R1 ({rl})')
        verifier(fv.get('controle_a') and fv.get('verifiee_a'), 'C2 : contrôle et vérification datés')
        # C7 : journal complet.
        note('S0_fiche', fv)
        anc = fv.get('ancienne') or {}
        verifier((fv.get('auteur') or {}).get('id') == admin_id and (fv.get('auteur') or {}).get('nom') == 'admin',
                 'C7 : auteur (compte admin)')
        verifier(proche(anc.get('ecef'), R0, 1e-9) and anc.get('source') == 'declared', 'C7 : ancienne valeur R0, source declared')
        verifier(proche(fv.get('ecef'), R1, 1e-9), 'C7 : nouvelle valeur R1')
        verifier(fv.get('repere') == 'ETRF2000' and fv.get('point') == 'arp', 'C7 : repère et point d\'antenne de la base')
        verifier(bool(fv.get('epoque')), 'C7 : époque de la dernière solution PPP')
        verifier(fv.get('n') == 120 and fv.get('min_n') == 60 and fv.get('generation') == e1['generation'],
                 'C7 : n = 120, minimum appliqué 60, génération ouverte')
    lj = lignes_depuis(pile.h.texte(), n_log)
    verifier(any('adoption PPP de BASE1 : enregistrée' in l for l in lj), 'journal du hub : adoption enregistrée')

    # --- C5 / S6 : idempotence.
    print('== S6 : la même demande trois fois')
    preparer_base(base_url, mean=R1)
    e0 = etat(base_url)
    rr = [adopter(pile.h.port, jeton, cle='essai-s6') for _ in range(3)]
    ids = [((x.get('corps') or {}).get('adoption') or {}).get('id') for x in rr]
    e1 = etat(base_url)
    note('S6', {'statuts': [x['statut'] for x in rr], 'ids': ids, 'rejeu': [(x.get('corps') or {}).get('rejeu') for x in rr],
                'historique': e1['historique_ppp'], 'generations': [e0['generation'], e1['generation']]})
    verifier([x['statut'] for x in rr] == [200, 200, 200] and len(set(ids)) == 1 and ids[0] is not None,
             'C5 : même clé ×3 → 200 ×3, même adoption')
    verifier(e1['historique_ppp'] == 1 and e1['adoptions'] == e0['adoptions'] + 1 and e1['generation'] == e0['generation'] + 1,
             'C5 : 1 ligne d\'historique, 1 fiche, génération +1 exactement')
    rs = adopter(pile.h.port, jeton)
    e2 = etat(base_url)
    note('S6_sans_cle', {'statut': rs['statut'], 'deja_en_vigueur': (rs.get('corps') or {}).get('deja_en_vigueur')})
    verifier(rs['statut'] == 200 and (rs.get('corps') or {}).get('deja_en_vigueur') is True and e2['historique_ppp'] == 1
             and e2['generation'] == e1['generation'] and e2['adoptions'] == e1['adoptions'],
             'C5 : sans clé, valeur déjà en vigueur → 200 « déjà en vigueur », rien écrit, génération inchangée')

    # --- C1 / S1 : historique impossible à écrire.
    print("== S1 : écriture de l'historique refusée (REVOKE INSERT ON base_positions)")
    preparer_base(base_url)
    e0 = etat(base_url)
    n_log = len(pile.h.texte().splitlines())
    q(base_url, "REVOKE INSERT ON base_positions FROM hubessai")
    r = adopter(pile.h.port, jeton, cle='essai-s1')
    q(base_url, "GRANT INSERT ON base_positions TO hubessai")
    e1 = etat(base_url)
    note('S1', {'statut': r['statut'], 'avant': e0, 'apres': e1})
    verifier(r['statut'] >= 500, f'C1 : S1 → erreur ({r["statut"]})')
    verifier(e1 == e0 and e1['ref'] == list(R0) and e1['ref_source'] == 'declared' and e1['historique_ppp'] == 0,
             'C1 : S1, rien changé (référence R0, 0 ligne, 0 fiche, même génération)')
    lj = lignes_depuis(pile.h.texte(), n_log)
    verifier(any("écriture de l'historique refusée" in l for l in lj), 'C9 : S1 au journal du hub')

    print("== S1b : écriture de la référence refusée (REVOKE UPDATE ON bases)")
    preparer_base(base_url)
    e0 = etat(base_url)
    n_log = len(pile.h.texte().splitlines())
    q(base_url, "REVOKE UPDATE ON bases FROM hubessai")
    r = adopter(pile.h.port, jeton, cle='essai-s1b')
    q(base_url, "GRANT UPDATE ON bases TO hubessai")
    e1 = etat(base_url)
    note('S1b', {'statut': r['statut'], 'apres': e1})
    verifier(r['statut'] >= 500 and e1 == e0, f'C1 : S1b → erreur ({r["statut"]}), rien changé')
    lj = lignes_depuis(pile.h.texte(), n_log)
    verifier(any('adoption PPP de BASE1' in l and 'refusée par la base' in l for l in lj), 'C9 : S1b au journal du hub')

    # En plus des scénarios gelés : sans le droit UPDATE, S1b échoue dès la lecture verrouillée ;
    # ici la lecture passe et c'est la mise à jour elle-même qui est refusée.
    print("== S1c : mise à jour de la référence refusée (déclencheur qui refuse la mise à jour de bases)")
    preparer_base(base_url)
    e0 = etat(base_url)
    n_log = len(pile.h.texte().splitlines())
    q(base_url, "CREATE FUNCTION essai_refus() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN "
                "IF NEW.ref_source = 'ppp' THEN RAISE EXCEPTION 'essai : écriture refusée'; END IF; RETURN NEW; END $$")
    q(base_url, "CREATE TRIGGER essai_refus BEFORE UPDATE ON bases FOR EACH ROW EXECUTE FUNCTION essai_refus()")
    r = adopter(pile.h.port, jeton, cle='essai-s1c')
    q(base_url, "DROP TRIGGER essai_refus ON bases")
    e1 = etat(base_url)
    note('S1c', {'statut': r['statut'], 'apres': e1})
    verifier(r['statut'] >= 500 and e1 == e0, f'C1 : S1c → erreur ({r["statut"]}), rien changé')
    lj = lignes_depuis(pile.h.texte(), n_log)
    verifier(any('écriture de la référence refusée' in l for l in lj), 'C9 : S1c au journal du hub')

    # --- C2 / S2 : sourcetable en échec.
    print('== S2 : mise à jour de la sourcetable en échec (dossier du caster remplacé par un fichier)')
    preparer_base(base_url)
    cache = racine / 'caster-mis-de-cote'
    caster_dir.rename(cache)
    caster_dir.write_text('pas un dossier\n')
    # Base inconnue du caster : la sourcetable doit changer, donc être réécrite (et échouer).
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon) VALUES ('BASE2', 'local', 'active', 44.0, 2.0) "
                "ON CONFLICT DO NOTHING")
    n_log = len(pile.h.texte().splitlines())
    r = adopter(pile.h.port, jeton, cle='essai-s2')
    c = r.get('corps') or {}
    note('S2', {'statut': r['statut'], 'etat': (c.get('adoption') or {}).get('etat'), 'sourcetable': c.get('sourcetable')})
    verifier(r['statut'] == 200 and (c.get('adoption') or {}).get('etat') == 'diffusion_en_attente',
             'C2 : S2, adoption enregistrée, état « diffusion en attente »')
    verifier((c.get('sourcetable') or {}).get('ok') is False and bool((c.get('sourcetable') or {}).get('erreur')),
             f'C2 : S2, échec de la sourcetable dit dans la réponse ({c.get("sourcetable")})')
    lj = lignes_depuis(pile.h.texte(), n_log)
    verifier(any('mise à jour de la sourcetable en échec' in l for l in lj), 'C2/C9 : S2 au journal du hub')
    caster_dir.unlink()
    cache.rename(caster_dir)

    # --- C3 / S3 : relais et API d'administration du caster arrêtés, puis revenus.
    print("== S3 : relais et API d'administration du caster arrêtés pendant l'adoption, puis relancés")
    rc_t = pile.arreter_transform()
    verifier(rc_t == 0, f'relais arrêté proprement ({rc_t})')
    fc.terminate()
    fc.wait(timeout=10)
    preparer_base(base_url)
    n_poll = len(pile.chemin_poller.read_text(errors='replace').splitlines())
    r = adopter(pile.h.port, jeton, cle='essai-s3')
    f = (r.get('corps') or {}).get('adoption') or {}
    verifier(r['statut'] == 200 and f.get('etat') == 'diffusion_en_attente', 'C2 : S3, « diffusion en attente »')
    time.sleep(25)
    fa = fiche_par_id(pile.h.port, jeton, f.get('id')) or {}
    note('S3_pendant_la_panne', {k: fa.get(k) for k in ('etat', 'detail', 'controle_a', 'relais')})
    verifier(fa.get('etat') == 'diffusion_en_attente' and bool(fa.get('detail')) and bool(fa.get('controle_a')),
             'C2 : S3, toujours en attente, contrôle daté avec sa cause')
    lp = lignes_depuis(pile.chemin_poller.read_text(errors='replace'), n_poll)
    verifier(any('diffusion non vérifiée' in l for l in lp), 'C9 : S3 au journal des tâches de fond')
    fc, _ = demarrer_faux_mapi(Path(a.faux_caster).resolve(), mapi_dir, mapi_journal, port=mapi_port)
    pile.lancer_transform()
    dt, _ = attendre_etat(pile.h.port, jeton, f.get('id'), 'diffusee_verifiee', 150)
    note('S3_verifiee_apres_relance_s', dt)
    verifier(dt is not None and dt <= 120, f'C3 : S3, « diffusée et vérifiée » {dt} s après la relance (≤ 120 s)')

    # --- C4 / S4 : deux adoptions concurrentes. Deux cas, sans dépendre de l'heure : (a) la seconde
    # attend le verrou plus longtemps que le délai (2 s) ; (b) elle l'obtient quand la première est
    # validée et doit voir que la génération a changé.
    for nom, lent, decalage in (('S4a', 5, 0.5), ('S4b', 3, 2.0)):
        print(f'== {nom} : deux adoptions concurrentes sur la même base (première ralentie {lent} s, '
              f'seconde {decalage} s après)')
        preparer_base(base_url, mean=R1)
        g = etat(base_url)['generation']
        q(base_url, "CREATE OR REPLACE FUNCTION essai_lent() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN "
                    f"IF NEW.x = {R1[0]} THEN PERFORM pg_sleep({lent}); END IF; RETURN NEW; END $$")
        q(base_url, "CREATE TRIGGER essai_lent BEFORE INSERT ON base_positions FOR EACH ROW EXECUTE FUNCTION essai_lent()")
        res = {}
        ta = threading.Thread(target=lambda: res.__setitem__('A', adopter(pile.h.port, jeton, cle=f'essai-{nom}-a', gen=g)))
        ta.start()
        time.sleep(decalage)
        q(base_url, f"UPDATE base_ppp_state SET mean_x = {R2[0]}, mean_y = {R2[1]}, mean_z = {R2[2]} WHERE mountpoint = '{MP}'")
        res['B'] = adopter(pile.h.port, jeton, cle=f'essai-{nom}-b', gen=g)
        ta.join()
        q(base_url, "DROP TRIGGER essai_lent ON base_positions")
        e1 = etat(base_url)
        sts = [res['A']['statut'], res['B']['statut']]
        note(nom, {k: {'statut': v['statut'], 'ms': v['ms'], 'erreur': (v.get('corps') or {}).get('error')}
                   for k, v in res.items()} | {'apres': e1})
        verifier(sts == [200, 409], f'C4 : {nom}, la première 200, la seconde 409 ({sts})')
        verifier(e1['historique_ppp'] == 1 and proche(e1['ref'], R1, 1e-9) and e1['generation'] == g + 1,
                 f'C4 : {nom}, 1 ligne d\'historique, référence = R1 (celle du 200), génération +1')

    # --- C3 / S5a : arrêt brutal pendant la transaction.
    print('== S5a : hub et tâches de fond tués (SIGKILL) pendant la transaction')
    preparer_base(base_url, mean=R1)
    q(base_url, "CREATE OR REPLACE FUNCTION essai_lent() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN "
                "PERFORM pg_sleep(5); RETURN NEW; END $$")
    q(base_url, "CREATE TRIGGER essai_lent BEFORE INSERT ON base_positions FOR EACH ROW EXECUTE FUNCTION essai_lent()")
    res = {}
    ta = threading.Thread(target=lambda: res.__setitem__('A', adopter(pile.h.port, jeton, cle='essai-s5a')))
    ta.start()
    time.sleep(1.5)
    pile.tuer()
    ta.join()
    time.sleep(6)
    q(base_url, "DROP TRIGGER essai_lent ON base_positions")
    e1 = etat(base_url)
    n5a = int(q(base_url, f"SELECT count(*) FROM base_reference_adoptions WHERE request_id = 'essai-s5a'"))
    note('S5a_apres_arret', {'reponse': res['A']['statut'], 'etat': e1, 'fiches_cle': n5a})
    verifier(res['A']['statut'] == 0, 'S5a : le client n\'a pas eu de réponse')
    verifier(e1['ref'] == list(R0) and e1['historique_ppp'] == 0 and n5a == 0, 'C3 : S5a, rien d\'écrit (R0, 0 ligne, 0 fiche)')
    pile = Pile(a, base_url, url_role, racine, extra, 'hub2')
    verifier(pile.demarrer(), 'S5a : redémarrage')
    jeton = connexion(pile.h.port)
    pile.lancer_transform()
    t_redem = time.time()
    r = adopter(pile.h.port, jeton, cle='essai-s5a')
    f = (r.get('corps') or {}).get('adoption') or {}
    e2 = etat(base_url)
    verifier(r['statut'] == 200 and e2['historique_ppp'] == 1 and e2['ref'] == list(R1), 'C3 : S5a rejouée avec sa clé → 200, 1 ligne')
    dt, _ = attendre_etat(pile.h.port, jeton, f.get('id'), 'diffusee_verifiee', 150)
    dt = None if dt is None else round(time.time() - t_redem, 1)
    note('S5a_verifiee_apres_redemarrage_s', dt)
    verifier(dt is not None and dt <= 120, f'C3 : S5a, « diffusée et vérifiée » {dt} s après le redémarrage (≤ 120 s)')

    # --- C3 / S5b : arrêt brutal après la validation, avant la réponse.
    print('== S5b : hub et tâches de fond tués après la validation, avant la réponse')
    preparer_base(base_url, mean=R1)
    q(base_url, "CREATE OR REPLACE FUNCTION essai_lent() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN "
                "PERFORM pg_sleep(5); RETURN NULL; END $$")
    q(base_url, "CREATE CONSTRAINT TRIGGER essai_commit_lent AFTER INSERT ON base_reference_adoptions "
                "DEFERRABLE INITIALLY DEFERRED FOR EACH ROW EXECUTE FUNCTION essai_lent()")
    res = {}
    ta = threading.Thread(target=lambda: res.__setitem__('A', adopter(pile.h.port, jeton, cle='essai-s5b')))
    ta.start()
    time.sleep(1.5)
    pile.tuer()
    ta.join()
    time.sleep(6)
    q(base_url, "DROP TRIGGER essai_commit_lent ON base_reference_adoptions")
    e1 = etat(base_url)
    id5b = q(base_url, "SELECT id FROM base_reference_adoptions WHERE request_id = 'essai-s5b'")
    note('S5b_apres_arret', {'reponse': res['A']['statut'], 'etat': e1, 'fiche': id5b})
    verifier(res['A']['statut'] == 0, 'S5b : le client n\'a pas eu de réponse')
    verifier(e1['ref'] == list(R1) and e1['historique_ppp'] == 1 and bool(id5b), 'S5b : la transaction a été validée (R1, 1 ligne, 1 fiche)')
    pile = Pile(a, base_url, url_role, racine, extra, 'hub3')
    verifier(pile.demarrer(), 'S5b : redémarrage')
    jeton = connexion(pile.h.port)
    pile.lancer_transform()
    t_redem = time.time()
    r = adopter(pile.h.port, jeton, cle='essai-s5b')
    c = r.get('corps') or {}
    e2 = etat(base_url)
    verifier(r['statut'] == 200 and c.get('rejeu') is True and str((c.get('adoption') or {}).get('id')) == id5b
             and e2['historique_ppp'] == 1, f'C3 : S5b rejouée avec sa clé → 200, même adoption (n° {id5b}), 1 ligne')
    dt, _ = attendre_etat(pile.h.port, jeton, int(id5b or 0), 'diffusee_verifiee', 150)
    dt = None if dt is None else round(time.time() - t_redem, 1)
    note('S5b_verifiee_apres_redemarrage_s', dt)
    verifier(dt is not None and dt <= 120, f'C3 : S5b, « diffusée et vérifiée » {dt} s après le redémarrage (≤ 120 s)')

    # --- Fin : arrêt propre, aucun rapport des assainisseurs.
    rcs = pile.arreter()
    fc.terminate()
    fc.wait(timeout=10)
    ntrip.fermer()
    note('arret', rcs)
    verifier(rcs.get('hub') == 0 and rcs.get('poller') == 0 and rcs.get('transform') == 0,
             f'arrêt propre du hub, des tâches de fond et du relais ({rcs})')
    tout = ''
    for p in sorted(racine.glob('**/*.log')):
        if p.name != 'mapi.log':
            tout += p.read_text(errors='replace')
    for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
        verifier(m not in tout, f'aucun rapport « {m} » dans les journaux')
    RES['echecs'] = ECHECS
    if a.sortie:
        Path(a.sortie).write_text(json.dumps(RES, ensure_ascii=False, indent=1) + '\n')
    print(f'{len(ECHECS)} échec(s)')
    if not a.racine and not ECHECS:
        shutil.rmtree(racine, ignore_errors=True)  # gardé en cas d'échec, pour les journaux
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
