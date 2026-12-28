# SPDX-License-Identifier: AGPL-3.0-or-later
"""File RINEX sur archive fabriquée et base jetable, sans service extérieur."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import urllib.error
import urllib.request
import uuid
from pathlib import Path
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_ppk_file as banc  # noqa: E402


def refus(port, rover, t0, sql):
    def utc(t):
        return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(t))

    corps = json.dumps({'mountpoint': 'CT01', 'from_utc': utc(t0), 'to_utc': utc(t0 + 600)}).encode()
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    cle = str(uuid.uuid4())
    ids = []
    for _ in range(2):
        req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/rover/rinex', corps, {
            'Authorization': f'Bearer {rover}', 'Idempotency-Key': cle, 'Content-Type': 'application/json'})
        with client.open(req, timeout=30) as rep:
            assert rep.status == 202
            job = json.load(rep)
        assert job['state'] == 'failed' and job['error'] == 'calcul non lancé'
        assert job['job_id']
        ids.append(job['job_id'])
    assert ids[0] == ids[1]
    assert sql('SELECT id, state, error FROM rinex_jobs').strip() == f'{ids[0]}|failed|calcul non lancé'
    print('Deux réponses 202 pour un seul calcul non lancé')


def utc(t):
    return time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(t))


def appel(port, jeton, chemin, corps=None):
    """Requête d'un appareil ou d'un compte : (statut, corps en octets)."""
    entetes = {'Authorization': f'Bearer {jeton}', 'Idempotency-Key': str(uuid.uuid4()),
               'Content-Type': 'application/json'}
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}',
                                 None if corps is None else json.dumps(corps).encode(), entetes)
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(req, timeout=60) as rep:
            return rep.status, rep.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def portail_occupe(port, admin, t0):
    """Le portail attend son tour, puis dit de réessayer ; pendant ce temps le back-office répond."""
    chemin = f'/api/v1/bases/CT01/rinex?from_utc={utc(t0)}&to_utc={utc(t0 + 600)}'
    with ThreadPoolExecutor(10) as fils:  # plus que de fils de travail dans le hub
        demandes = [fils.submit(appel, port, admin, chemin) for _ in range(10)]
        time.sleep(2)
        for _ in range(3):
            for page in ('/health', '/api/v1/users'):
                st, _, duree = banc.rapide(port, 'GET', page, jeton=admin)
                assert st == 200 and duree < 2, (page, st, duree)
            time.sleep(1)
        assert not any(d.done() for d in demandes), 'les demandes devaient encore attendre'
        for occupe, js in (d.result() for d in demandes):
            assert (occupe, json.loads(js).get('code')) == (503, 'rinex_busy'), (occupe, js)
    print('Dix demandes au portail pendant un calcul : le back-office répond')


def demandes_longues(port, rover, admin, t0, etats):
    """Une demande trop grande est refusée avec ce qu'il faut demander à la place ; les autres passent."""
    def rinex(duree, pas=None):
        corps = {'mountpoint': 'CT01', 'from_utc': utc(t0 - duree + 600), 'to_utc': utc(t0 + 600)}
        st, js = appel(port, rover, '/api/v1/rover/rinex', corps if pas is None else {**corps, 'interval_s': pas})
        return st, json.loads(js)

    for duree, pas in ((86400, 1), (86400, 5.9), (4 * 3600 + 1, 1)):
        st, js = rinex(duree, pas)
        assert (st, js.get('code')) == (422, 'rinex_too_large'), (duree, pas, st, js)
    assert '4 h au plus à ce pas, ou un pas de 6 s ou plus' in rinex(86400, 1)[1]['error']
    for duree, pas, retenu in ((86400, None, 30), (86400, 6, 6), (4 * 3600, None, 1), (4 * 3600, 1, 1)):
        st, js = rinex(duree, pas)
        assert (st, js.get('interval_s')) == (202, retenu), (duree, pas, st, js)
    portail = f'/api/v1/bases/CT01/rinex?from_utc={utc(t0 - 85800)}&to_utc={utc(t0 + 600)}'
    st, js = appel(port, admin, portail + '&interval_s=1')
    assert st == 400 and '4 h au plus' in json.loads(js)['error'], (st, js)
    st, js = appel(port, admin, portail)
    assert st == 200 and json.loads(js)['epochs'] > 0, (st, js)
    assert banc.attendre(lambda: not set(etats()) & {'queued', 'running'}, 240), etats()
    print('Demandes trop grandes refusées avec le pas et la durée possibles, les autres servies')


def telecharger(port, rover, travail):
    """Les fichiers rendus sont ceux du reçu."""
    st, js = appel(port, rover, f'/api/v1/rover/rinex/{travail}/files')
    assert st == 200
    recu = json.loads(js)['receipt']
    for nom, cle in (('obs.rnx', 'obs'), ('nav.rnx', 'nav')):
        st, corps = appel(port, rover, f'/api/v1/rover/rinex/{travail}/files/{nom}')
        assert st == 200 and hashlib.sha256(corps).hexdigest() == recu['sha256'][cle], (nom, st, len(corps))
    print('Fichiers téléchargés identiques au reçu')


def jouer(args, url, dossier):
    base = 'essai_file_rinex'
    banc.socle.psql(url, 'postgres', f'CREATE DATABASE {base}')

    def sql(texte):
        return banc.socle.psql(url, base, texte)

    def etats():
        lignes = sql('SELECT state, count(*) FROM rinex_jobs GROUP BY state')
        return {k: int(v) for k, v in (s.split('|') for s in lignes.splitlines())}

    arc = banc.Archive(Path(args.gnss).resolve(), dossier, (int(time.time()) // 3600 - 3) * 3600)
    env = {'ADMIN_PASSWORD': banc.ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
           'HUB_ARCHIVE_DAYS': '30', 'MH_DB_POOL': '12'}
    hub = banc.socle.Hub(Path(args.c).resolve(), url, base, dossier / 'hub', env)
    try:
        assert hub.attendre()
        sql(banc.BASE)
        admin = banc.login(hub.port, 'admin', banc.ADMIN, '192.0.2.10')[1]['token']
        rover, _ = banc.appareil(hub, banc.compte(hub, admin, 'rinex.essai'), 'appareil de test')
        if args.refus:
            refus(hub.port, rover, arc.t0, sql)
        else:
            # Base inscrite sans accord : inconnue des rovers, comme dans leur liste.
            sql("UPDATE bases SET state='validation'; INSERT INTO base_attente(mountpoint) VALUES ('CT01')")
            assert banc.demander_rinex(hub.port, rover, arc.t0)[0] == 404
            assert banc.deposer(hub.port, rover, arc.journal)[0] == 404
            assert sql('SELECT (SELECT count(*) FROM rinex_jobs)+(SELECT count(*) FROM ppk_jobs)') == '0'
            sql("DELETE FROM base_attente; UPDATE bases SET state='active'")
            print('Base en observation : RINEX et PPK refusés')
            arc.boucher()
            try:
                ids = set()
                for i in range(12):
                    st, ident = banc.demander_rinex(hub.port, rover, arc.t0)
                    assert st == 202 and ident and ident not in ids, (i, st)
                    ids.add(ident)
                    if i == 0:
                        assert banc.attendre(lambda: etats().get('running') == 1, 20)
                # Un état persistant en base, avec un lecteur réellement retenu sur le tube.
                attendu = {'running': 1, 'queued': 11}
                assert etats() == attendu, etats()
                st, _, duree = banc.rapide(hub.port, 'GET', '/api/v1/users', jeton=admin)
                assert st == 200 and duree < 10, (st, duree)
                assert etats() == attendu, etats()
                portail_occupe(hub.port, admin, arc.t0)
                print(f'Un travail en cours, onze en attente, administration {st} en {duree:.3f} s')
            finally:
                assert arc.deboucher(), 'archive non ouverte'
            assert banc.attendre(lambda: etats() == {'done': 12}, 240), etats()
            print('Douze résultats terminés')
            telecharger(hub.port, rover, ident)
            sql('UPDATE rinex_jobs SET created_at = created_at - interval \'2 days\'')
            demandes_longues(hub.port, rover, admin, arc.t0, etats)
    finally:
        rc = hub.arreter()
    assert rc == 0 and not banc.ECHECS and not banc.socle.ECHECS
    banc.socle.sans_rapport_assainisseur(hub.chemin_journal.read_text(errors='replace'), 'RINEX')
    assert not banc.socle.ECHECS


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--refus', action='store_true')
    ap.add_argument('--c', required=True)
    ap.add_argument('--gnss', required=True)
    with tempfile.TemporaryDirectory(prefix='rinex-file-') as tmp:
        jouer(ap.parse_args(), os.environ['MH_PUB_DB_URL'], Path(tmp))
