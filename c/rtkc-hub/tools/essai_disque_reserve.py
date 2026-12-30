#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Réserve du disque (src/disque_reserve.h), de bout en bout, sur de vrais petits disques remplis.

Le hub C, mh-qc, mh-ppp et mh-poller (assainisseurs) tournent sur une base jetable, avec un faux caster qui
sert deux bases. L'archive et les levés sont sur deux disques en mémoire (tmpfs), montés dans un espace de
montage privé : le disque de la machine n'est jamais rempli. Sans droit de monter, l'essai échoue et le dit.

  1. disque de l'archive déjà plein au démarrage : rien d'écrit, une ligne au journal, Vigie le dit, alerte
     critique pour ce disque seul ; le contrôle des bases continue sur les mêmes connexions ;
  2. la place revient : reprise sans relance, alerte résolue toute seule ;
  3. la place descend pendant l'enregistrement : arrêt au-dessus de zéro ; autour du seuil, pas d'oscillation ;
  4. mh-qc relancé sous la réserve : toujours rien d'écrit ;
  5. demandes des rovers et de Vigie : 507 « disk_reserve », texte français et anglais ; rien n'est effacé ;
  6. levé en cours, sur l'autre disque : suspendu puis repris à la suite, mesures déjà prises gardées ;
  7. écriture refusée par le système malgré la place : journal borné, « write_error » dans Vigie ;
  8. disque vu par l'agent seulement (base de données) : même alerte ;
     alerte que la base refuse d'inscrire : une seule par clé, quel que soit le nombre de tours, de relances et de
     programmes ; inscrite sans second envoi quand la base accepte de nouveau, sa fin dite une fois ; /health « degraded », toujours en 200 ;
  9. base PostgreSQL et archive sur le même disque : la base coupée net après l'arrêt de l'enregistrement repart ;
 10. disque à part de l'archive ou des levés absent : pas un octet sur le disque du système, alerte, reprise au
     retour du disque, ou au choix de l'administrateur d'écrire ici.

Lancé par « make essai-disque-reserve » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import hashlib
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import uuid
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_qc_service as flux  # noqa: E402  (faux caster)
import essai_enregistrement_bases as enr  # noqa: E402  (flux simulés, programmes)
import essai_ppk_file as rover  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402

socle, verifier, attendre = rover.socle, rover.verifier, rover.attendre
DB = 'essai_disque_reserve'
MIO = 1 << 20
TAILLE = 100 * MIO
RESERVE = 10 * MIO  # réduite, programmes d'essai seulement ; reprise à 12,5 Mio
TOUR = 60  # mh-qc publie toutes les 30 s, mh-poller fait son tour toutes les 30 s
JETON_AGENT = 'jeton-agent-factice-0001'


def espace_prive():
    """Relance l'essai dans un espace de montage privé, avec le droit d'y monter un disque en mémoire."""
    if os.environ.get('DISQUE_ESPACE') == '1':
        return
    env = dict(os.environ, DISQUE_ESPACE='1')
    if os.geteuid() == 0:
        tetes = [['unshare', '-m', '--propagation', 'private']]
    else:
        tetes = [['unshare', '-r', '-m'], ['sudo', '-n', '--preserve-env', 'unshare', '-m', '--propagation', 'private']]
    epreuve = 'd=$(mktemp -d) && mount -t tmpfs -o size=1m tmpfs "$d" && umount "$d" && rmdir "$d"'
    for t in tetes:
        try:
            if subprocess.run([*t, 'sh', '-c', epreuve], env=env, capture_output=True).returncode == 0:
                os.execvpe(t[0], [*t, sys.executable, '-I', str(Path(__file__).resolve()), *sys.argv[1:]], env)
        except FileNotFoundError:
            pass
    sys.exit('ÉCHEC essai-disque-reserve : impossible de monter un petit disque ici (unshare ou sudo sans mot de passe) ;'
             ' rien n\'a été vérifié')


class Disque:
    """Petit disque en mémoire, dont on règle la place libre avec un fichier de lest."""

    def __init__(self, point, taille=TAILLE):
        self.point = point
        point.mkdir(parents=True, exist_ok=True)
        subprocess.run(['mount', '-t', 'tmpfs', '-o', f'size={taille}', 'tmpfs', str(point)], check=True)
        self.lest = point / 'lest'

    def retirer(self):
        subprocess.run(['umount', '-l', str(self.point)], check=True)

    def libre(self):
        v = os.statvfs(self.point)
        return v.f_bavail * v.f_frsize

    def remplir(self):
        """Plus un octet libre, quel que soit ce que le système compte pour lui-même."""
        with self.lest.open('ab', buffering=0) as f:
            try:
                while True:
                    f.write(b'x' * 4096)
            except OSError:
                pass

    def laisser(self, octets):
        """Laisse `octets` libres."""
        actuel = self.lest.stat().st_size if self.lest.exists() else 0
        voulu = actuel + self.libre() - octets
        with self.lest.open('ab') as f:
            f.truncate(max(0, min(actuel, voulu)))
            if voulu > actuel:
                os.posix_fallocate(f.fileno(), 0, voulu)


class Essai(enr.Essai):
    def __init__(self, args, url, racine):
        super().__init__(args, url, racine)
        self.levs = racine / 'hub' / 'survey'
        self.env['HOST_AGENT_TOKEN'] = JETON_AGENT
        self.env['MH_RESERVE_ESSAI_OCTETS'] = str(RESERVE)
        self.poller = self.ppp = None
        self.recus = []  # ce que reçoit le webhook des alertes

        class Webhook(http.server.BaseHTTPRequestHandler):
            def do_POST(moi):
                self.recus.append(json.loads(moi.rfile.read(int(moi.headers['Content-Length']))))
                moi.send_response(204)
                moi.end_headers()

            def log_message(moi, *a):
                pass
        w = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Webhook)
        threading.Thread(target=w.serve_forever, daemon=True).start()
        self.env['ALERT_WEBHOOK_URL'] = f'http://127.0.0.1:{w.server_port}/'

    def q(self, sql):
        return socle.psql(self.url, DB, sql)

    def suspendu(self, mp=None):
        """Raison dite par Vigie : liste du réglage, ou celle d'une base."""
        st, js = self.api('GET', enr.RB % mp if mp else enr.R)
        assert st == 200, js
        return js.get('suspended', 'absent')

    def alertes(self, cle='host:reserve:%'):
        r = self.q(f"SELECT level || '|' || message FROM alerts WHERE resolved_at IS NULL AND key LIKE '{cle}' ORDER BY key")
        return [x for x in r.splitlines() if x]

    def journal(self, nom, motif):
        return [x for x in (self.racine / nom).read_text(errors='replace').splitlines() if motif in x]

    def programme(self, binaire, nom, *arguments):
        env = {**self.h.env_hubctl, 'CASTER_PORT': str(self.fc.port), 'MH_LOG': 'info', **self.env}
        return enr.Qc(binaire.resolve(), env, self.racine / nom, *arguments)

    # ------------------------------------------------------------------ étapes

    def demarrage_plein(self):
        print('== 1. disque de l\'archive déjà plein au démarrage')
        ancien = self.ancien('EA01', 1, b'a garder')
        self.da.laisser(5 * MIO)
        st, js = self.api('PUT', enr.R, {'enabled': True, 'days': 5})
        verifier(st == 200, 'enregistrement allumé', js)
        self.poller = self.programme(self.args.poller, 'poller.log')
        self.lancer_qc()
        attendre(lambda: self.fc.connexions.get('EA01') and self.fc.connexions.get('EA02'), 60)
        time.sleep(20)
        verifier(self.taille('EA02') == 0 and self.taille('EA01') == len(b'a garder') and ancien.is_dir(),
                 'rien d\'écrit sous la réserve, rien d\'effacé', f'{self.taille("EA01")} {self.taille("EA02")}')
        s = self.suspendu()
        verifier(isinstance(s, list) and s and s[0]['reason'] == 'disk_reserve' and s[0]['bases'] is None,
                 'Vigie : enregistrement suspendu, disque presque plein', s)
        verifier(self.suspendu('EA01') == 'disk_reserve', 'dit aussi dans la fiche de la base')
        verifier(attendre(lambda: len(self.journal('qc.log', 'enregistrement des bases suspendu, disque presque plein')) == 1, TOUR),
                 'une ligne au journal de mh-qc', self.journal('qc.log', 'archive'))
        a = attendre(self.alertes, TOUR + 30)
        verifier(len(a) == 1 and a[0].startswith('critical|disque presque plein (data/archive)'), 'une alerte critique, pour ce disque seul', a)
        verifier(attendre(lambda: int(self.q('SELECT count(DISTINCT mountpoint) FROM stream_qc')) == 2, 60)
                 and all(self.fc.connexions[mp] == 1 for mp in ('EA01', 'EA02')), 'les bases restent suivies, sans reconnexion',
                 dict(self.fc.connexions))

    def retour(self):
        print('== 2. la place revient')
        self.da.laisser(60 * MIO)
        verifier(attendre(lambda: self.taille('EA02') and self.grandit('EA01', 2), 40), 'l\'enregistrement reprend sans relance')
        verifier(attendre(lambda: self.suspendu() == [] and self.suspendu('EA01') is None, TOUR), 'Vigie : plus rien de suspendu', self.suspendu())
        verifier(attendre(lambda: not self.alertes(), TOUR + 30), 'l\'alerte se résout toute seule', self.alertes())
        verifier(attendre(lambda: len(self.journal('qc.log', 'la place est revenue')) == 1, TOUR), 'la reprise est au journal')

    def descente(self):
        print('== 3. la place descend, puis oscille autour du seuil')
        self.da.laisser(11 * MIO)  # entre la réserve (10) et la reprise (12,5)
        time.sleep(12)
        verifier(self.grandit('EA02'), 'au-dessus de la réserve : l\'enregistrement continue')
        self.da.laisser(9 * MIO)
        verifier(attendre(lambda: not self.grandit('EA01', 3) and not self.grandit('EA02', 3), 40), 'sous la réserve : arrêt')
        verifier(self.da.libre() > 8 * MIO, 'la réserve n\'est pas entamée', self.da.libre())
        verifier(self.suspendu('EA02') == 'disk_reserve', 'Vigie le dit')
        fige = self.taille('EA01'), self.taille('EA02')
        verifier(attendre(self.alertes, TOUR + 30) != [], 'alerte critique')
        for _ in range(3):
            self.da.laisser(11 * MIO)
            time.sleep(11)
            self.da.laisser(9 * MIO + MIO // 2)
            time.sleep(4)
        self.da.laisser(11 * MIO)
        time.sleep(35)
        verifier((self.taille('EA01'), self.taille('EA02')) == fige, 'autour du seuil : pas de reprise à chaque battement')
        verifier(len(self.alertes()) == 1 and self.q("SELECT count(*) FROM alerts WHERE key LIKE 'host:reserve:%'") == '2',
                 'ni alerte à chaque battement', self.q("SELECT count(*) FROM alerts WHERE key LIKE 'host:reserve:%'"))
        verifier(len(self.journal('qc.log', 'enregistrement des bases suspendu')) == 2, 'ni ligne à chaque battement')
        verifier(self.suspendu('EA01') == 'disk_reserve', 'entre les deux seuils, Vigie dit l\'état réel')

    def relance(self):
        print('== 4. mh-qc relancé sous la réserve')
        self.da.laisser(9 * MIO)
        verifier(self.qc.arreter() == 0, 'arrêt propre de mh-qc')
        fige = self.taille('EA01'), self.taille('EA02')
        self.lancer_qc()
        time.sleep(35)
        verifier((self.taille('EA01'), self.taille('EA02')) == fige, 'relancé : toujours rien d\'écrit')

    def demandes(self):
        print('== 5. demandes des rovers et de Vigie')
        op = rover.compte(self.h, self.admin, 'pilote.dr')
        self.appareil, _ = rover.appareil(self.h, op, 'appareil factice')
        travaux = self.arch / '_jobs'
        cas = [('RINEX d\'un rover', lambda: requete(self.h.port, 'POST', '/api/v1/rover/rinex', self.periode(), jeton=self.appareil,
                                                    entetes={'Idempotency-Key': str(uuid.uuid4())})),
               ('PPK d\'un rover', lambda: requete(self.h.port, 'POST', '/api/v1/rover/ppk?mountpoint=EA01', {'journal': 'x' * 100},
                                                  jeton=self.appareil, entetes={'Idempotency-Key': str(uuid.uuid4())}))]
        for nom, f in cas:
            st, js = f()
            verifier(st == 507 and js.get('code') == 'disk_reserve' and js['error'].startswith('disque presque plein')
                     and js.get('error_en', '').startswith('disk almost full') and js.get('retry_after_s'), f'{nom} : 507 disk_reserve, français et anglais', f'{st} {js}')
        reste = [p.name for p in travaux.iterdir() if p.name != '.prive'] if travaux.exists() else []  # .prive : témoin du hub
        verifier(not reste, 'aucun fichier laissé', reste)
        verifier(self.q('SELECT count(*) FROM rinex_jobs') == '0', 'aucun travail en attente')
        st, _ = self.rinex('EA01')
        verifier(st in (200, 400), 'le RINEX de Vigie, sans écriture, reste possible', st)
        self.dl.laisser(5 * MIO)
        st, js = self.api('POST', '/api/v1/bases/EA01/surveys', {'hours': 1})
        verifier(st == 507 and js['code'] == 'disk_reserve' and js.get('error_en'), 'nouveau levé absolu : 507 disk_reserve', f'{st} {js}')
        verifier(self.q('SELECT count(*) FROM abs_surveys') == '0', 'et rien de lancé')
        self.dl.laisser(60 * MIO)

    def periode(self):
        t = int(time.time())
        utc = lambda x: time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(x))  # noqa: E731
        return {'mountpoint': 'EA01', 'from_utc': utc(t - 900), 'to_utc': utc(t)}

    def leve(self):
        print('== 6. levé absolu, sur l\'autre disque')
        self.ppp = self.programme(self.args.ppp, 'ppp.log', 'live')
        st, js = self.api('POST', '/api/v1/bases/EA01/surveys', {'hours': 1})
        verifier(st == 200, 'l\'archive pleine n\'empêche pas un levé sur l\'autre disque', f'{st} {js}')
        n = js['id']
        f = self.levs / f'leve-{n}-EA01.rtcm'
        ligne = lambda c: self.q(f'SELECT {c} FROM abs_surveys WHERE id = {n}')  # noqa: E731
        verifier(attendre(lambda: f.exists() and f.stat().st_size > 3000, 90), 'il s\'écrit')
        self.dl.laisser(9 * MIO)
        verifier(attendre(lambda: 'suspendu, disque presque plein' in ligne('detail'), 40) and ligne('status') == 'recording',
                 'sous la réserve : suspendu, toujours ouvert', f"{ligne('status')} {ligne('detail')}")
        garde = f.read_bytes()
        time.sleep(5)
        verifier(f.read_bytes() == garde and len(garde) > 3000, 'les mesures déjà prises sont gardées, rien ne s\'ajoute')
        verifier(self.dl.libre() > 8 * MIO, 'la réserve n\'est pas entamée')
        # mh-ppp n'écrit pas sur sa sortie : son journal est celui de Vigie (Système › Journal).
        verifier(attendre(lambda: self.q("SELECT sum(count) FROM error_reports WHERE reporter = 'gnss-ppp' AND message LIKE '%enregistrement suspendu, disque presque plein%'") == '1', 30),
                 'une ligne au journal, visible dans Vigie', self.q("SELECT reporter, count, message FROM error_reports")[-600:])
        a = attendre(lambda: len(self.alertes()) == 2 and self.alertes(), TOUR + 30) or self.alertes()
        verifier(len(a) == 2 and any('(data/surveys)' in x for x in a), 'chaque disque a son alerte', a)
        self.dl.laisser(60 * MIO)
        verifier(attendre(lambda: f.stat().st_size > len(garde), 60) and f.read_bytes().startswith(garde), 'la place revient : suite du même fichier')
        verifier(attendre(lambda: ligne('detail') == '', 60), 'le levé ne dit plus être suspendu', ligne('detail'))
        verifier(attendre(lambda: len(self.alertes()) == 1, TOUR + 30), 'son alerte se résout, l\'autre reste', self.alertes())
        verifier(self.ppp.arreter() == 0, 'arrêt propre de mh-ppp')

    def refus_du_systeme(self):
        print('== 7. écriture refusée malgré la place')
        self.da.laisser(60 * MIO)
        attendre(lambda: self.grandit('EA02', 2), 40)
        self.qc.arreter()
        shutil.rmtree(self.arch / 'EA02')
        for s in (0, 3600):  # l'heure en cours et la suivante ; toute écriture y rend ENOSPC
            f = self.arch / 'EA02' / time.strftime('%Y%m%d/%H.rtcm3', time.gmtime(time.time() + s))
            f.parent.mkdir(parents=True, exist_ok=True)
            f.symlink_to('/dev/full')
        self.lancer_qc()
        attendu = [{'reason': 'write_error', 'bases': ['EA02']}]
        verifier(attendre(lambda: self.suspendu() == attendu, TOUR), 'Vigie : écriture en échec pour cette base seule', self.suspendu())
        verifier(self.suspendu('EA02') == 'write_error' and self.suspendu('EA01') is None and self.grandit('EA01'), 'sa fiche le dit, l\'autre base continue')
        time.sleep(30)
        l = self.journal('qc.log', 'No space left on device')
        verifier(1 <= len(l) <= 3, 'au journal, sans une ligne par morceau', len(l))
        shutil.rmtree(self.arch / 'EA02')
        verifier(attendre(lambda: self.taille('EA02') and self.suspendu() == [], TOUR + 30), 'cause levée : tout s\'écrit de nouveau')

    def agent(self):
        print('== 8. disque vu par l\'agent seulement')
        attendre(lambda: not self.alertes(), TOUR + 30)
        def releve(libre_pg):
            v = [{'data': ['PostgreSQL', 'backups'], 'dev': 66307, 'total_bytes': TAILLE, 'free_bytes': libre_pg},
                 {'data': ['data/archive'], 'dev': os.stat(self.arch).st_dev, 'total_bytes': TAILLE, 'free_bytes': 60 * MIO}]
            return requete(self.h.port, 'POST', '/api/v1/host/report', {'disk_used_pct': 10, 'data': {'hub_volumes': v}},
                           entetes={'X-Host-Token': JETON_AGENT})
        st, js = releve(9 * MIO)
        verifier(st == 200, 'relevé de l\'agent reçu', js)
        a = attendre(self.alertes, TOUR + 30)
        verifier(len(a) == 1 and a[0].startswith('critical|disque presque plein (PostgreSQL, backups) : 9 Mo libres, réserve de 10 Mo'),
                 'disque de la base de données sous la réserve : alerte critique, sans l\'alerte à 90 %', a)
        verifier(self.alertes('host:disk') == [], 'le premier disque à 10 % : pas d\'alerte host:disk')
        releve(12 * MIO)
        time.sleep(35)
        verifier(len(self.alertes()) == 1, 'entre les deux seuils : elle reste')
        releve(13 * MIO)
        verifier(attendre(lambda: not self.alertes(), TOUR + 30), 'la place revient : résolue')

    def sante(self):
        st, js = requete(self.h.port, 'GET', '/health')
        return st, js['status'], js.get('disk')

    def alerte_refusee(self):
        print('== 8 bis. alerte que la base refuse d\'inscrire, /health')
        # Le compteur survit au refus : nombre de fois où l'alerte de data/surveys a été refusée.
        refus = ("CREATE SEQUENCE refus; CREATE FUNCTION plein() RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN"
                 " IF TG_TABLE_NAME = 'alerts' AND to_jsonb(NEW)->>'message' LIKE '%(data/surveys)%' THEN PERFORM nextval('refus'); END IF;"
                 " RAISE EXCEPTION 'could not extend file' USING ERRCODE = '53100'; END $$;"
                 " CREATE TRIGGER plein AFTER INSERT ON alerts FOR EACH ROW EXECUTE FUNCTION plein();")
        verifier(attendre(lambda: self.sante() == (200, 'ok', None), 60), '/health : ok', self.sante())
        self.q(refus)
        self.dl.laisser(9 * MIO)
        verifier(self.sante() == (200, 'degraded', 'reserve'), '/health : « degraded » sous la réserve, code 200', self.sante())
        debut = len(self.recus)
        recus = lambda nom, fin=False: [m for m in self.recus[debut:] if nom in m['text'] and m['resolved'] == fin]  # noqa: E731
        refusee = lambda: int(self.q('SELECT CASE WHEN is_called THEN last_value ELSE 0 END FROM refus'))  # noqa: E731
        verifier(attendre(lambda: recus('(data/surveys)'), TOUR + 30) and recus('(data/surveys)')[0]['level'] == 'critical'
                 and "pas pu l'enregistrer" in recus('(data/surveys)')[0]['text'], 'alerte non inscrite : partie par le webhook', self.recus[-3:])
        verifier(self.alertes() == [], 'elle n\'est bien pas dans la base')
        verifier(attendre(lambda: refusee() >= 4, 5 * TOUR), 'refusée de nouveau pendant trois tours de plus', refusee())
        verifier(len(recus('(data/surveys)')) == 1, 'une seule alerte pour cette clé', recus('(data/surveys)'))
        self.q('CREATE TRIGGER plein BEFORE INSERT ON host_metrics FOR EACH ROW EXECUTE FUNCTION plein()')

        def releve(libre):
            v = [{'data': ['PostgreSQL'], 'dev': 66307, 'total_bytes': TAILLE, 'free_bytes': libre}]
            return requete(self.h.port, 'POST', '/api/v1/host/report', {'data': {'hub_volumes': v}}, entetes={'X-Host-Token': JETON_AGENT})[0]
        st = [releve(0) for _ in range(3)]
        verifier(st == [500] * 3 and attendre(lambda: recus('(PostgreSQL)'), 20),
                 'relevé de l\'agent que la base ne range pas : son disque plein est dit quand même', f'{st} {self.recus[-3:]}')
        verifier(self.sante() == (200, 'degraded', 'write_refused'), '/health : écriture refusée', self.sante())
        # mh-poller repart : ce qui a été dit reste connu.
        verifier(self.poller.arreter() == 0, 'arrêt propre de mh-poller')
        self.poller = self.programme(self.args.poller, 'poller.log')
        n = refusee()
        verifier(attendre(lambda: refusee() >= n + 2, 4 * TOUR), 'mh-poller relancé : refusée encore deux tours', refusee())
        verifier(len(recus('(data/surveys)')) == 1 and len(recus('(PostgreSQL)')) == 1, 'une par clé, pas plus', self.recus[debut:])
        self.q('DROP FUNCTION plein CASCADE; DROP SEQUENCE refus')
        verifier(releve(0) == 200 and attendre(lambda: len(self.alertes()) == 2, 2 * TOUR), 'la base accepte de nouveau : les deux sont inscrites', self.alertes())
        time.sleep(30)
        verifier(len(recus('(data/surveys)')) == 1 and len(recus('(PostgreSQL)')) == 1, 'sans second envoi', self.recus[debut:])
        self.dl.laisser(60 * MIO)
        releve(60 * MIO)
        verifier(attendre(lambda: recus('(data/surveys)', True) and recus('(PostgreSQL)', True), 2 * TOUR), 'la place revient : la fin est dite')
        time.sleep(30)
        verifier(len(recus('(data/surveys)', True)) == 1 and len(recus('(PostgreSQL)', True)) == 1, 'une seule fois chacune', self.recus[debut:])
        # Pour toutes les alertes reçues : jamais deux fois la même sans une fin entre les deux.
        etat, doubles = {}, []
        for m in self.recus[debut:]:
            cle = (m['source'], m['mountpoint'], m['message'].split(' : ')[0][:60], m['level'])
            if etat.get(cle) == m['resolved']:
                doubles.append(m['text'])
            etat[cle] = m['resolved']
        verifier(not doubles, f'{len(self.recus) - debut} messages en tout, aucun en double', doubles)

    def postgresql(self):
        print('== 9. PostgreSQL sur le même disque')
        pg = Path(os.environ.get('PG_BIN') or sorted(Path('/usr/lib/postgresql').glob('*/bin'))[-1])
        d = Disque(self.racine / 'commun', 300 * MIO)
        archive, donnees = d.point / 'archive', d.point / 'pg'
        archive.mkdir()
        os.chmod(self.racine, 0o755)
        compte = []
        if os.geteuid() == 0:
            donnees.mkdir()
            compte = ['runuser', '-u', 'postgres', '--']
            try:
                shutil.chown(donnees, 'postgres', 'postgres')
            except OSError:
                # Espace privé d'un compte ordinaire (unshare -r) : lui seul y existe, sous le nom de root, que PostgreSQL
                # refuse. Il y prend le nom de postgres.
                compte = ['unshare', '--map-user=postgres', '--map-group=postgres']
        port = socle.port_libre()
        lancer = lambda *a: subprocess.run([*compte, *map(str, a)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode  # noqa: E731
        demarrer = lambda: lancer(pg / 'pg_ctl', '-D', donnees, '-l', donnees / 'journal', '-w', '-t', '20', '-o',  # noqa: E731
                                  f'-h 127.0.0.1 -p {port} -k {donnees}', 'start') == 0
        couper = lambda: subprocess.run(['kill', '-9', (donnees / 'postmaster.pid').read_text().split()[0]], check=True)  # noqa: E731
        assert lancer(pg / 'initdb', '-D', donnees, '-U', 'postgres', '--auth=trust', '--no-locale', '-E', 'UTF8') == 0 and demarrer()
        url = f'postgres://postgres@127.0.0.1:{port}/postgres?gssencmode=disable'
        try:
            socle.psql(url, 'postgres', f'CREATE DATABASE {DB}')
            env = {**self.h.env_hubctl, 'DATABASE_URL': socle.url_pour(url, DB), 'HUB_ARCHIVE_DIR': str(archive), 'HUB_ARCHIVE_DAYS': '5',
                   'CASTER_PORT': str(self.fc.port), 'MH_LOG': 'info', 'MH_RESERVE_ESSAI_OCTETS': str(80 * MIO)}
            assert subprocess.run([str(self.args.hubctl.resolve()), 'migrate'], env=env, capture_output=True).returncode == 0
            socle.psql(url, DB, rover.BASE.replace('CT01', 'EA01').replace('Ct01', 'Ea01'))
            d.laisser(110 * MIO)
            qc = enr.Qc(self.args.qc.resolve(), env, self.racine / 'qc-pg.log')
            taille = lambda: sum(f.stat().st_size for f in archive.glob('EA01/2*/*'))  # noqa: E731
            verifier(attendre(taille, 60), 'archive et base sur le même disque : enregistrement en marche')
            d.laisser(79 * MIO)
            verifier(attendre(lambda: self.journal('qc-pg.log', 'suspendu, disque presque plein'), TOUR), 'sous la réserve : enregistrement suspendu')
            couper()
            time.sleep(2)
            # Une seule tentative : avec la réserve, il doit toujours repartir.
            verifier(demarrer() and socle.psql(url, DB, 'SELECT count(*) FROM bases') == '1', 'PostgreSQL coupé net : il repart, la réserve lui a gardé la place')
            verifier(qc.arreter() == 0, 'arrêt propre de mh-qc')
            # Contre-épreuve : sans réserve, plus rien de libre, la même coupure peut la laisser arrêtée.
            couper()
            time.sleep(2)
            # Un autre programme continue d'écrire : ce que PostgreSQL efface en démarrant est repris aussitôt.
            fini = threading.Event()

            def ecrire():
                while not fini.is_set():
                    d.remplir()
            f = threading.Thread(target=ecrire)
            d.remplir()
            f.start()
            # Il arrive qu'il prenne à temps la place d'un fichier qu'il vient d'effacer : recoupé, cinq fois au plus.
            essais = 1
            try:
                while (parti := demarrer()) and essais < 5:
                    couper()
                    time.sleep(2)
                    essais += 1
            finally:
                fini.set()
                f.join()
            verifier(not parti, f'contre-épreuve : sans réserve, PostgreSQL coupé net PEUT rester arrêté (coupure n° {essais} sur 5)')
            # Arrêt complet avant de juger le redémarrage : « déjà en marche » n'est pas « il repart ».
            lancer(pg / 'pg_ctl', '-D', donnees, '-m', 'immediate', 'stop')
            d.laisser(50 * MIO)
            verifier(demarrer() and socle.psql(url, DB, 'SELECT count(*) FROM bases') == '1', 'place rendue : il repart, avec ses données')
        finally:
            lancer(pg / 'pg_ctl', '-D', donnees, '-m', 'immediate', 'stop')
            d.retirer()

    def absent(self):
        print('== 10. disque à part absent')
        self.da.laisser(60 * MIO)
        self.dl.laisser(60 * MIO)
        attendre(lambda: self.grandit('EA01', 2) and self.suspendu() == [], TOUR)
        verifier(self.q("SELECT value FROM settings WHERE key = 'disques:separes'") == '{"archive": true, "surveys": true}', 'disques à part notés',
                 self.q("SELECT value FROM settings WHERE key = 'disques:separes'"))
        self.q("UPDATE abs_surveys SET status = 'cancelled'")
        verifier(self.qc.arreter() == 0, 'arrêt de mh-qc')
        self.da.retirer()
        self.dl.retirer()
        self.lancer_qc()
        verifier(attendre(lambda: self.suspendu() == [{'reason': 'disk_missing', 'bases': None}], 10), 'Vigie : le disque des enregistrements manque', self.suspendu())
        a = attendre(lambda: len(self.alertes('host:disk_missing:%')) == 2 and self.alertes('host:disk_missing:%'), TOUR + 30) or []
        verifier(len(a) == 2 and all(x.startswith('critical|le disque des enregistrements manque (data/') for x in a), 'alerte critique pour l\'archive et pour les levés', a)
        st, js = self.api('POST', '/api/v1/bases/EA01/surveys', {'hours': 1})
        verifier(st == 503 and js['code'] == 'disk_missing' and js.get('error_en'), 'nouveau levé : 503 disk_missing', f'{st} {js}')
        if not hasattr(self, 'appareil'):
            self.appareil, _ = rover.appareil(self.h, rover.compte(self.h, self.admin, 'pilote.dr'), 'appareil factice')
        st, js = requete(self.h.port, 'POST', '/api/v1/rover/rinex', self.periode(), jeton=self.appareil, entetes={'Idempotency-Key': str(uuid.uuid4())})
        verifier(st == 503 and js['code'] == 'disk_missing', 'RINEX d\'un rover : 503 disk_missing', f'{st} {js}')
        verifier(attendre(lambda: self.journal('qc.log', 'le disque des enregistrements manque'), TOUR), 'au journal de mh-qc')
        reste = [str(p) for d in (self.arch, self.levs) for p in d.rglob('*') if p.is_file() and '.prive' not in p.parts]
        verifier(not reste and not self.taille('EA01'), 'pas un octet de mesures sur le disque du système', reste)
        self.da = Disque(self.arch)
        verifier(attendre(lambda: self.taille('EA01') and self.taille('EA02'), 40), 'le disque revient : reprise seule')
        verifier(attendre(lambda: len(self.alertes('host:disk_missing:%')) == 1, TOUR + 30), 'son alerte se résout, celle des levés reste', self.alertes('host:disk_missing:%'))
        verifier(self.qc.arreter() == 0, 'arrêt de mh-qc')
        self.da.retirer()
        self.lancer_qc()
        time.sleep(12)
        verifier(not self.taille('EA01'), 'de nouveau absent : rien')
        self.api('PUT', enr.R, {'enabled': False})
        self.api('PUT', enr.R, {'enabled': True, 'days': 5})
        verifier(attendre(lambda: self.taille('EA01'), TOUR), 'éteint puis rallumé par l\'administrateur : écrit ici')

    def jouer(self):
        socle.psql(self.url, 'postgres', f'CREATE DATABASE {DB}')
        self.da, self.dl = Disque(self.arch), Disque(self.levs)
        self.h = socle.Hub(self.args.c.resolve(), self.url, DB, self.racine / 'hub', self.env)
        self.qc = None
        assert self.h.attendre()
        self.admin = login(self.h.port, 'admin', rover.ADMIN, '198.51.100.60')[1]['token']
        for mp in ('EA01', 'EA02'):
            self.q(rover.BASE.replace('CT01', mp).replace('Ct01', mp))
        self.fc = flux.FauxCaster({mp: enr.simuler(self.args.gnss.resolve(), self.racine, mp, g, 2400)
                                   for mp, g in (('EA01', 3), ('EA02', 4))}, {})
        try:
            for etape in (self.demarrage_plein, self.retour, self.descente, self.relance, self.demandes, self.leve,
                          self.refus_du_systeme, self.agent, self.alerte_refusee, self.postgresql, self.absent):
                if self.args.seulement and etape.__name__ not in self.args.seulement:
                    continue
                etape()
        finally:
            for nom, p in (('mh-qc', self.qc), ('mh-ppp', self.ppp), ('mh-poller', self.poller)):
                if p and p.p.poll() is None:
                    verifier(p.arreter() == 0, f'arrêt propre de {nom}')
            verifier(self.h.arreter() == 0, 'arrêt propre du hub')
            self.fc.fermer()
        for nom in ('qc.log', 'ppp.log', 'poller.log'):
            if (self.racine / nom).exists():
                socle.sans_rapport_assainisseur((self.racine / nom).read_text(errors='replace'), nom)
        socle.sans_rapport_assainisseur(self.h.texte(), 'hub')
        rover.ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    for nom, aide in (('c', 'mh-backoffice'), ('qc', 'mh-qc'), ('ppp', 'mh-ppp'), ('poller', 'mh-poller'), ('gnss', 'mh-gnss'),
                      ('hubctl', 'mh-hubctl')):
        ap.add_argument('--' + nom, required=True, type=Path, help=aide + ' (assainisseurs)')
    ap.add_argument('--seulement', nargs='*', help='ces étapes seulement')
    args = ap.parse_args()
    espace_prive()
    url = os.environ.get('MH_PUB_DB_URL') or sys.exit('à lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-disque-'))
    try:
        Essai(args, url, racine).jouer()
    finally:
        if rover.ECHECS:
            for nom in ('qc.log', 'qc-pg.log', 'ppp.log', 'poller.log'):
                if (racine / nom).exists():
                    print(f'--- {nom}\n' + '\n'.join((racine / nom).read_text(errors='replace').splitlines()[-25:]))
        for d in ('hub/archive', 'hub/survey', 'commun'):
            subprocess.run(['umount', str(racine / d)], capture_output=True)
        # Registre des alertes non inscrites (src/alertes_directes.c), en mémoire partagée.
        adresse = socle.url_pour(url, DB)
        Path('/dev/shm/rtkc-alertes-' + hashlib.sha256(adresse[adresse.rindex('@'):].encode()).hexdigest()[:16]).unlink(missing_ok=True)
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai-disque-reserve : {len(rover.ECHECS)} échec(s)' + (f' : {rover.ECHECS}' if rover.ECHECS else ''))
    sys.exit(1 if rover.ECHECS else 0)


if __name__ == '__main__':
    main()
