#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""File des calculs PPK des rovers et fichiers de leurs travaux (src/routes_rover_ppk.c,
src/travaux_fichiers.c, src/rover_fond.c), de bout en bout. Écarts voulus du hub C : le hub Rust
montre « running » un calcul qui attend son tour, ne clôt pas un calcul interrompu et ne ramasse
pas les dossiers sans travail en base.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, archive des bases
allumée et seulement 4 connexions à la base. Un calcul est retenu aussi longtemps que voulu : l'heure
d'archive de la base est un tube nommé, que le calcul ouvre et où l'essai n'écrit rien.

  1. un calcul en cours et cinq en attente : le hub répond toujours (connexion, API, état des
     travaux), les cinq attendent en « queued » ; la place rendue, tous finissent, calculés ;
  2. hub tué pendant un calcul : au démarrage suivant, le calcul en cours et celui qui attendait
     sont en échec, avec la raison ; un travail fini n'est pas touché ; si la base refuse cette
     clôture, le hub démarre et l'écrit au journal ;
  3. compte supprimé : ses dossiers de travaux PPK et RINEX partent tout de suite, ceux des autres
     comptes restent ; un calcul PPK ou un travail RINEX en cours pendant la suppression ne laisse
     rien ;
  4. mh-poller : dossiers des travaux finis depuis plus de 24 h effacés ; calcul ouvert depuis plus
     de 24 h clos, dossier effacé ; dossier sans travail en base ramassé s'il a plus d'une heure ;
     tout le reste (travail connu, dossier récent, dossier privé, autre nom, lien) laissé en place.

Lancé par « make essai-ppk-file » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import uuid
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0012'
DB = 'essai_ppk_file'
CONNEXIONS = 4
BASE = ("INSERT INTO bases (mountpoint, origin, state, identifier, country, network, lat, lon, ref_x, ref_y, ref_z,"
        " ref_source, ref_frame) VALUES ('CT01', 'local', 'active', 'Ct01', 'FRA', '', 45.0, 3.0, 4511611.51887119,"
        " 236443.54069182766, 4487560.540900275, 'rtcm1005', 'ITRF2020')")
ECHECS = []


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail != '' and not cond else ''), flush=True)
    if not cond:
        ECHECS.append(quoi)


def attendre(f, delai=60):
    """Attend que f() soit vrai ; rend sa dernière valeur."""
    fin = time.monotonic() + delai
    while True:
        v = f()
        if v or time.monotonic() > fin:
            return v
        time.sleep(0.2)


def demander_rinex(port, jeton, t0):
    """Demande de RINEX sur dix minutes d'archive : (statut, identifiant du travail)."""
    utc = lambda t: time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(t))  # noqa: E731
    corps = json.dumps({'mountpoint': 'CT01', 'from_utc': utc(t0), 'to_utc': utc(t0 + 600)}).encode()
    r = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/rover/rinex', corps, {
        'Authorization': f'Bearer {jeton}', 'Idempotency-Key': str(uuid.uuid4()), 'Content-Type': 'application/json'})
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(r, timeout=30) as rep:
            return rep.status, json.load(rep).get('job_id', '')
    except urllib.error.HTTPError as e:
        return e.code, ''
    except OSError:
        return 0, ''


def deposer(port, jeton, journal, attente=30):
    """Dépôt d'un journal de rover : (statut, identifiant du travail)."""
    tete = (f'POST /api/v1/rover/ppk?mountpoint=CT01 HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
            f'Authorization: Bearer {jeton}\r\nIdempotency-Key: {uuid.uuid4()}\r\n'
            f'Content-Type: application/octet-stream\r\nContent-Length: {len(journal)}\r\n\r\n').encode()
    recu = b''
    try:
        with socket.create_connection(('127.0.0.1', port), timeout=attente) as s:
            s.sendall(tete + journal)
            while c := s.recv(65536):
                recu += c
    except OSError:
        return 0, ''
    m = re.match(rb'HTTP/1\.[01] (\d{3})', recu)
    try:
        js = json.loads(recu.split(b'\r\n\r\n', 1)[1])
    except (ValueError, IndexError):
        js = {}
    return int(m.group(1)) if m else 0, js.get('job_id', '')


def rapide(*a, **k):
    """requete() bornée : (statut ou 0, réponse, durée)."""
    t = time.monotonic()
    try:
        st, js = requete(*a, **k)
    except OSError:
        st, js = 0, None
    return st, js, time.monotonic() - t


class Archive:
    """Heure d'archive de la base CT01 : vraie (observations simulées) ou bouchée (tube nommé)."""

    def __init__(self, gnss, racine, t0):
        self.racine = racine
        self.t0 = t0
        modele = racine / 'modele'
        ref = str((t0 // 86400 - 1) * 86400)
        env = {'ASAN_OPTIONS': 'detect_leaks=1'}
        subprocess.run([str(gnss), 'archive', str(modele), 'CT01', str(t0), '1200', '1', '7', '1', '45.0', '3.0',
                        '300.0', '0', ref], check=True, timeout=600, env=env)
        journal = racine / 'rover.rtcm3'
        subprocess.run([str(gnss), 'rover', str(journal), str(t0 + 300), '60', '1', '7', '9', '45.0005', '3.0',
                        '302.0', '0', '0', ref], check=True, timeout=600, env=env)
        self.journal = journal.read_bytes()
        self.vraie = next((modele / 'CT01').glob('*/*.rtcm3'))
        self.heure = racine / 'hub' / 'archive' / 'CT01' / self.vraie.parent.name / self.vraie.name
        self.heure.parent.mkdir(parents=True)

    def boucher(self):
        self.heure.unlink(missing_ok=True)
        os.mkfifo(self.heure)

    def deboucher(self):
        """Pose la vraie heure à la place du tube, puis libère le calcul qui lisait le tube (il y
        reçoit la même heure)."""
        tube = self.heure.with_name('tube')
        self.heure.rename(tube)
        shutil.copyfile(self.vraie, self.heure)
        fd = attendre(lambda: self._ouvrir(tube), 20)
        if fd:
            os.set_blocking(fd, True)
            with os.fdopen(fd, 'wb') as f:
                f.write(self.vraie.read_bytes())
        tube.unlink()
        return bool(fd)

    @staticmethod
    def _ouvrir(tube):
        try:
            return os.open(tube, os.O_WRONLY | os.O_NONBLOCK)
        except OSError:  # ENXIO : aucun lecteur
            return None


def compte(h, admin, nom):
    st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': 'operator'},
                    jeton=admin)
    st2, js = login(h.port, nom, MDP, '198.51.100.72')
    verifier(st == 200 and st2 == 200, f'compte {nom} créé et connecté', f'{st} {st2}')
    return (js or {}).get('token', '')


def appareil(h, jeton, nom):
    st, js = requete(h.port, 'POST', '/api/v1/rover/devices', {'name': nom}, jeton=jeton)
    verifier(st == 201 and js, f'appareil {nom} enregistré', st)
    return (js or {}).get('token', ''), (js or {}).get('id', '')


def etats(q):
    r = q('SELECT state, count(*) FROM ppk_jobs GROUP BY state')
    return {k: int(v) for k, v in (ligne.split('|') for ligne in r.splitlines())}


def file_attente(h, q, arc, admin, rv):
    print('== 1. un calcul retenu, cinq en attente')
    arc.boucher()
    st, premier = deposer(h.port, rv, arc.journal)
    verifier(st == 202, 'premier dépôt accepté', st)
    verifier(attendre(lambda: etats(q).get('running') == 1, 20), 'premier calcul en cours', etats(q))
    ids = [premier]
    for i in range(2, 7):
        st, j = deposer(h.port, rv, arc.journal)
        verifier(st == 202, f'dépôt {i} accepté', st)
        ids.append(j)
    time.sleep(1)
    verifier(etats(q) == {'running': 1, 'queued': 5}, 'un calcul en cours, cinq en attente', etats(q))
    st, _, d = rapide(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN},
                      ip='198.51.100.71')
    verifier(st == 200, 'connexion de l\'administrateur pendant l\'attente', f'{st} en {d:.1f} s')
    st, _, d = rapide(h.port, 'GET', '/api/v1/users', jeton=admin)
    verifier(st == 200, 'API de l\'administration pendant l\'attente', f'{st} en {d:.1f} s')
    st, js, d = rapide(h.port, 'GET', f'/api/v1/rover/ppk/{premier}', jeton=rv)
    verifier(st == 200 and js['state'] == 'running', 'état du calcul lu par le rover', f'{st} en {d:.1f} s')
    verifier(arc.deboucher(), 'le calcul en cours lisait bien l\'archive')
    verifier(attendre(lambda: not {'running', 'queued'} & etats(q).keys(), 240), 'tous les calculs finissent', etats(q))
    verifier(etats(q) == {'done': 6}, 'les six calculs sont réussis', etats(q))
    return [i for i in ids if i]


def interrompu(h, q, arc, rv, args, base_url, racine, env):
    print('== 2. hub tué pendant un calcul')
    finis = q("SELECT count(*) FROM ppk_jobs WHERE state = 'done'")
    arc.boucher()
    a = deposer(h.port, rv, arc.journal)[1]
    attendre(lambda: q(f"SELECT state FROM ppk_jobs WHERE id = '{a}'") == 'running', 20)
    b = deposer(h.port, rv, arc.journal)[1]
    h.p.send_signal(signal.SIGKILL)
    h.p.wait(timeout=20)
    h.journal.close()
    verifier(q(f"SELECT count(*) FROM ppk_jobs WHERE id IN ('{a}', '{b}') AND finished_at IS NULL") == '2',
             'les deux calculs sont restés ouverts en base')
    arc.heure.unlink()
    shutil.copyfile(arc.vraie, arc.heure)
    # Clôture refusée par la base au démarrage : le hub sert quand même, et le journal le dit.
    q("CREATE FUNCTION refus() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RAISE 'refus factice'; END $$;"
      " CREATE TRIGGER refus BEFORE UPDATE ON ppk_jobs FOR EACH STATEMENT EXECUTE FUNCTION refus()")
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', env)
    verifier(h.attendre(), 'clôture refusée par la base : le hub démarre')
    verifier(h.arreter() == 0, 'clôture refusée par la base : arrêt normal')
    verifier('non clos au démarrage' in h.texte() and 'refus factice' in h.texte(),
             'clôture refusée par la base : écrit au journal, avec la raison')
    q('DROP FUNCTION refus() CASCADE')
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', env)
    verifier(h.attendre(), 'le hub redémarre')
    for j, quoi in ((a, 'en cours'), (b, 'en attente')):
        st, js, _ = rapide(h.port, 'GET', f'/api/v1/rover/ppk/{j}', jeton=rv)
        verifier(st == 200 and js['state'] == 'failed' and 'redémarrage' in (js['error'] or '')
                 and js['finished_at_utc'], f'calcul {quoi} : en échec après le redémarrage, avec la raison',
                 json.dumps(js, ensure_ascii=False))
    verifier(q("SELECT count(*) FROM ppk_jobs WHERE state = 'done'") == finis, 'travaux finis non touchés')
    return h


def suppression(h, q, arc, jobs, admin, reste):
    print('== 3. compte supprimé')
    jeton = compte(h, admin, 'depart.essai')
    rv, dev = appareil(h, jeton, 'engin du départ')
    uid = q("SELECT id FROM users WHERE username = 'depart.essai'")
    fini = deposer(h.port, rv, arc.journal)[1]
    verifier(attendre(lambda: q(f"SELECT state FROM ppk_jobs WHERE id = '{fini}'") == 'done', 120), 'calcul du compte fini')
    q('INSERT INTO rinex_jobs (id, device_id, idem_key, body_sha256, mountpoint, from_utc, to_utc, interval_s, systems,'
      f" state, finished_at) VALUES ('RINEXdudepart001', '{dev}', '{uuid.uuid4()}', 'x', 'CT01', now(), now(), 1,"
      " '{GPS}', 'done', now())")
    (jobs / 'RINEXdudepart001').mkdir()
    (jobs / 'RINEXdudepart001' / 'obs.rnx').write_text('x')
    arc.boucher()
    encours = deposer(h.port, rv, arc.journal)[1]
    attendre(lambda: q(f"SELECT state FROM ppk_jobs WHERE id = '{encours}'") == 'running', 20)
    verifier(all((jobs / j).is_dir() for j in (fini, encours, 'RINEXdudepart001')), 'dossiers du compte présents')
    st, _ = requete(h.port, 'DELETE', '/api/v1/users/999999', jeton=admin)
    verifier(st == 404, 'compte inconnu : 404', st)
    st, js = requete(h.port, 'DELETE', f'/api/v1/users/{uid}', jeton=admin)
    verifier(st == 200 and js == {'ok': True}, 'compte supprimé', f'{st} {js}')
    verifier(q(f"SELECT count(*) FROM users WHERE id = {uid}") == '0', 'le compte n\'est plus en base')
    for j, quoi in ((fini, 'PPK fini'), (encours, 'PPK en cours'), ('RINEXdudepart001', 'RINEX')):
        verifier(j and not (jobs / j).exists(), f'dossier du travail {quoi} effacé avec le compte')
    arc.deboucher()
    # Travail RINEX en cours pendant la suppression : il recrée son dossier, puis l'efface.
    jeton = compte(h, admin, 'depart2.essai')
    rv, _ = appareil(h, jeton, 'autre engin du départ')
    uid = q("SELECT id FROM users WHERE username = 'depart2.essai'")
    st, temoin = demander_rinex(h.port, rv, arc.t0)
    verifier(st == 202 and attendre(lambda: q(f"SELECT finished_at IS NOT NULL FROM rinex_jobs WHERE id = '{temoin}'")
                                    == 't', 60), 'travail RINEX du compte fini', st)
    verifier((jobs / temoin / 'obs.rnx').is_file(), 'travail RINEX du compte : fichiers présents')
    arc.boucher()
    st, rinex = demander_rinex(h.port, rv, arc.t0)
    verifier(st == 202 and attendre(lambda: q(f"SELECT state FROM rinex_jobs WHERE id = '{rinex}'") == 'running', 20),
             'travail RINEX en cours', st)
    st, js = requete(h.port, 'DELETE', f'/api/v1/users/{uid}', jeton=admin)
    verifier(st == 200, 'compte au travail RINEX en cours supprimé', f'{st} {js}')
    verifier(not (jobs / temoin).exists(), 'dossier du travail RINEX fini effacé avec le compte')
    verifier(arc.deboucher(), 'le travail RINEX en cours lisait bien l\'archive')
    fin = deposer(h.port, reste, arc.journal)[1]
    verifier(attendre(lambda: q(f"SELECT state FROM ppk_jobs WHERE id = '{fin}'") == 'done', 120),
             'calcul suivant d\'un autre compte : fini')
    verifier(not (jobs / encours).exists(), 'le calcul en cours pendant la suppression n\'a rien laissé')
    return fin, rinex


def ramassage(h, q, args, jobs, garde):
    print('== 4. mh-poller : purge, calcul oublié, dossiers sans travail')
    dev = q("SELECT device_id FROM ppk_jobs LIMIT 1")
    for j, etat, cree, fini in (('PPKfiniilya25hrs', 'done', '26 hours', "now() - interval '25 hours'"),
                                ('PPKouvertdep25hr', 'queued', '25 hours', 'NULL'),
                                ('PPKouvertdep23hr', 'queued', '23 hours', 'NULL')):
        q('INSERT INTO ppk_jobs (id, device_id, idem_key, body_sha256, mountpoint, rover_bytes, q, state, created_at,'
          f" finished_at) VALUES ('{j}', '{dev}', '{uuid.uuid4()}', 'x', 'CT01', 1, 1, '{etat}',"
          f" now() - interval '{cree}', {fini})")
    ailleurs = jobs.parent.parent / 'ailleurs'
    ailleurs.mkdir()
    (ailleurs / 'rover.rtcm3').write_text('x')
    vieux = time.time() - 7200
    noms = ('PPKfiniilya25hrs', 'PPKouvertdep25hr', 'PPKouvertdep23hr', 'Orphelin00000001', 'Orphelin00000002',
            'autre-dossier-01', '.prive')
    for n in noms:
        (jobs / n).mkdir(exist_ok=True)
        (jobs / n / 'rover.rtcm3').write_text('x')
        if n != 'Orphelin00000002':
            os.utime(jobs / n, (vieux, vieux))
    (jobs / 'LienVersAilleurs').symlink_to(ailleurs)
    os.utime(jobs / 'LienVersAilleurs', (vieux, vieux), follow_symlinks=False)
    os.utime(jobs / garde, (vieux, vieux))
    journal = (jobs.parent.parent / 'poller.log').open('wb')
    p = subprocess.Popen([str(Path(args.poller).resolve())], env=h.env_hubctl, stdin=subprocess.DEVNULL,
                         stdout=journal, stderr=subprocess.STDOUT)
    try:
        # Le tour de l'heure passe au démarrage ; ce travail fini depuis 25 h le montre.
        verifier(attendre(lambda: not (jobs / 'PPKfiniilya25hrs').exists(), 60), 'travail fini depuis 25 h : dossier effacé')
        verifier(attendre(lambda: not (jobs / 'Orphelin00000001').exists(), 15),
                 'dossier sans travail en base, vieux de 2 h : ramassé')
        r = q("SELECT state || '|' || COALESCE(error, '') || '|' || (finished_at IS NOT NULL) FROM ppk_jobs"
              " WHERE id = 'PPKouvertdep25hr'")
        verifier(r.startswith('failed|') and r.endswith('|true') and len(r) > 14, 'calcul ouvert depuis 25 h : clos', r)
        verifier(q("SELECT state FROM ppk_jobs WHERE id = 'PPKouvertdep23hr'") == 'queued', 'calcul ouvert depuis 23 h : laissé')
        verifier(not (jobs / 'PPKouvertdep25hr').exists(), 'calcul ouvert depuis 25 h : dossier effacé aussitôt')
        for n, quoi in (('PPKouvertdep23hr', 'du travail ouvert'), (garde, 'du travail fini récent'), ('Orphelin00000002', 'sans travail mais récent'),
                        ('autre-dossier-01', 'd\'un autre nom'), ('.prive', 'privé du hub')):
            verifier((jobs / n / 'rover.rtcm3').is_file(), f'dossier {quoi} : laissé')
        verifier((ailleurs / 'rover.rtcm3').is_file(), 'lien vers un autre dossier : non suivi')
    finally:
        p.send_signal(signal.SIGTERM)
        try:
            p.wait(timeout=60)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait(timeout=5)
        journal.close()
    verifier(p.returncode == 0, 'mh-poller : arrêt normal', p.returncode)
    socle.sans_rapport_assainisseur((jobs.parent.parent / 'poller.log').read_text(errors='replace'), 'mh-poller')


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    arc = Archive(Path(args.gnss).resolve(), racine, (int(time.time()) // 3600 - 3) * 3600)
    env = {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32', 'HUB_ARCHIVE_DAYS': '30',
           'MH_DB_POOL': str(CONNEXIONS)}
    h = socle.Hub(Path(args.c).resolve(), base_url, DB, racine / 'hub', env)
    jobs = racine / 'hub' / 'archive' / '_jobs'
    textes = []
    try:
        verifier(h.attendre(), 'le hub démarre')
        q(BASE)
        admin = (login(h.port, 'admin', ADMIN, '198.51.100.70')[1] or {}).get('token', '')
        verifier(bool(admin), 'connexion de l\'administrateur')
        rv, _ = appareil(h, compte(h, admin, 'reste.essai'), 'engin qui reste')
        ids = file_attente(h, q, arc, admin, rv)
        textes.append(h.chemin_journal)
        h = interrompu(h, q, arc, rv, args, base_url, racine, env)
        fin, rinex = suppression(h, q, arc, jobs, admin, rv)
        verifier(all((jobs / i).is_dir() for i in ids + [fin]), 'dossiers de l\'autre compte laissés')
        ramassage(h, q, args, jobs, fin)
    finally:
        rc = h.arreter()
        textes.append(h.chemin_journal)
    verifier(rc == 0, 'arrêt normal du hub', rc)
    # L'arrêt normal attend la fin des travaux : le travail RINEX est fini ici, à coup sûr.
    verifier(rinex and not (jobs / rinex).exists(), 'le travail RINEX en cours pendant la suppression n\'a rien laissé')
    for t in textes:
        socle.sans_rapport_assainisseur(t.read_text(errors='replace'), t.name)
    verifier(not socle.ECHECS, 'outils communs sans échec')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    ap.add_argument('--gnss', required=True, help='mh-gnss (archive et journal simulés)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-ppk-file-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_ppk_file : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
