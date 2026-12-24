#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle du faux contrôleur local du banc (banc.py `FauxControle`) et de l'horloge du passage
(`env_horloge`), sans hub ni base.

Étape 5 bis (sortie du Rust) : des appels du hub ou de hubctl vers le faux contrôleur se
perdaient sous charge (« control reply missing », « contrôleur local indisponible »), sans que le
faux contrôleur les ait vus. Il servait les connexions une à une dans le fil qui les acceptait :
une connexion lente (jusqu'à 5 s d'attente de sa ligne) bloquait les suivantes ; et son arrêt
laissait ce fil bloqué dans accept(), vivant jusqu'au scénario suivant. Vérifie :
  - une connexion muette n'empêche pas une deuxième d'avoir sa réponse tout de suite ;
  - 40 connexions simultanées ont toutes leur réponse, et toutes les lignes sont gardées ;
  - `arreter` réveille et termine le fil d'acceptation et efface la socket ;
  - contre-épreuve : un serveur qui sert dans le fil d'acceptation (l'ancien) fait attendre la
    deuxième connexion derrière la muette (le défaut est bien celui-là, et l'essai sait le voir) ;
  - segments partagés de libfaketime laissés par un programme arrêté de force : effacés avant
    chaque pg_ctl (un numéro de processus réutilisé arrêtait pg_ctl, lancé sous postgres) ;
  - `port_libre()` donne des ports sous la plage éphémère du système (qu'aucun bind sur le port 0
    ni aucune connexion sortante ne peut prendre), jamais deux fois ; un faux serveur SMTP, NTRIP
    ou sourcetable arrêté ne répond plus (avant, une prise fermée sans shutdown restait à
    l'écoute et répondait « 220 faux-smtp » ; contre-épreuve avec close() seul) ;
  - sous les variables d'horloge du banc (décalage d'une heure), l'heure murale est décalée et
    time.sleep() d'un programme Python marche (FAKETIME_DONT_FAKE_MONOTONIC, essayé le 17/12/2026,
    le casse : EINVAL) ;
  - étape « horloge_hub » (scénario `inscription`) : l'horloge d'un programme (murale et monotone)
    s'arrête à l'instant F puis reprend l'heure du passage, sans jamais reculer.
libfaketime est obligatoire pour le banc figé : absente, l'essai échoue (jamais sauté).

    python3 -I banc/essai_faux_controle.py        (aussi : make banc-faux-controle)
"""
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import banc  # noqa: E402


def demander(chemin, ligne, delai=10):
    c = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    c.settimeout(delai)
    c.connect(str(chemin))
    c.sendall(ligne.encode() + b'\n')
    d = b''
    while b'\n' not in d:
        x = c.recv(512)
        if not x:
            break
        d += x
    c.close()
    return d


class AncienFauxControle(banc.FauxControle):
    """Contre-épreuve : la connexion servie dans le fil qui accepte (banc d'avant le 17/12)."""

    def _accepter(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            self._servir(c)


class FauxControleEssai(unittest.TestCase):
    def setUp(self):
        self.dossier = tempfile.TemporaryDirectory()
        self.d = Path(self.dossier.name) / 'ctl'

    def tearDown(self):
        self.dossier.cleanup()

    def deux_connexions(self, classe):
        fc = classe(self.d, 'maintenance.sock', {'status': {'ok': True}})
        muette = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        muette.connect(str(fc.chemin))
        time.sleep(0.2)
        t = time.monotonic()
        r = demander(fc.chemin, json.dumps({'command': 'status'}))
        duree = time.monotonic() - t
        muette.close()
        fc.arreter()
        return r, duree

    def test_connexion_muette_ne_bloque_pas(self):
        r, duree = self.deux_connexions(banc.FauxControle)
        self.assertEqual(json.loads(r), {'ok': True})
        self.assertLess(duree, 1.0)

    def test_contre_epreuve_service_dans_le_fil_d_acceptation(self):
        r, duree = self.deux_connexions(AncienFauxControle)
        self.assertGreater(duree, 3.0)

    def test_connexions_simultanees(self):
        fc = banc.FauxControle(self.d, 'bascule.sock', {'status': {'ok': True, 'role': 'primary'}})
        res = []
        fils = [threading.Thread(target=lambda i=i: res.append(demander(fc.chemin, json.dumps({'command': 'status', 'n': i}))))
                for i in range(40)]
        for f in fils:
            f.start()
        for f in fils:
            f.join(20)
        fc.arreter()
        self.assertEqual(len(res), 40)
        self.assertTrue(all(json.loads(r) == {'ok': True, 'role': 'primary'} for r in res))
        self.assertEqual(sorted(json.loads(x)['n'] for x in fc.recus), list(range(40)))

    def test_arret_termine_le_fil(self):
        fc = banc.FauxControle(self.d, 'maintenance.sock', {})
        self.assertTrue(fc.fil.is_alive())
        fc.arreter()
        self.assertFalse(fc.fil.is_alive())
        self.assertFalse(fc.chemin.exists())


class SegmentsFaketime(unittest.TestCase):
    """Segments partagés de libfaketime laissés par un programme arrêté de force : effacés ;
    ceux d'un processus vivant : gardés."""

    def test_nettoyage(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            p = subprocess.Popen([sys.executable, '-c', 'pass'])
            p.wait()
            mort, vivant = p.pid, os.getpid()
            for nom in (f'faketime_shm_{mort}', f'sem.faketime_sem_{mort}', f'faketime_shm_{vivant}',
                        f'sem.faketime_sem_{vivant}', f'PostgreSQL.{mort}', 'faketime_shm_x'):
                (d / nom).write_bytes(b'x')
            self.assertEqual(banc.nettoyer_shm_faketime(d), 2)
            self.assertEqual(sorted(f.name for f in d.iterdir()),
                             sorted([f'faketime_shm_{vivant}', f'sem.faketime_sem_{vivant}', f'PostgreSQL.{mort}',
                                     'faketime_shm_x']))


ENFANT = r'''
import time
t = time.perf_counter()
time.sleep(0.3)
print(repr(time.time()), repr(time.perf_counter() - t), flush=True)
'''


class PortsEtArrets(unittest.TestCase):
    def test_ports_sous_la_plage_ephemere(self):
        bas = int(Path('/proc/sys/net/ipv4/ip_local_port_range').read_text().split()[0])
        vus = [banc.port_libre() for _ in range(200)]
        self.assertEqual(len(set(vus)), len(vus))
        self.assertTrue(all(1024 < p < bas for p in vus), vus)
        # un bind sur le port 0 (ce que font les faux serveurs) ne tombe jamais dessus
        prises = []
        try:
            for _ in range(200):
                s = socket.socket()
                s.bind(('127.0.0.1', 0))
                prises.append(s)
                self.assertNotIn(s.getsockname()[1], vus)
        finally:
            for s in prises:
                s.close()

    def test_plage_par_defaut(self):
        self.assertEqual(banc.plage_ports_banc('/inexistant'), (20768, 32767))

    @staticmethod
    def repond(port):
        try:
            with socket.create_connection(('127.0.0.1', port), timeout=2) as c:
                c.settimeout(2)
                return c.recv(64)
        except OSError:
            return None

    def test_faux_smtp_arrete_ne_repond_plus(self):
        f = banc.FauxSmtp()
        self.assertTrue(self.repond(f.port).startswith(b'220 faux-smtp'))
        f.arreter()
        time.sleep(0.2)
        self.assertIsNone(self.repond(f.port))

    def test_contre_epreuve_close_seul(self):
        # l'ancien arrêt (close sans shutdown) : le fil reste dans accept() et répond encore
        f = banc.FauxSmtp()
        time.sleep(0.2)
        f.fini = True
        f.s.close()
        time.sleep(0.2)
        self.assertTrue((self.repond(f.port) or b'').startswith(b'220 faux-smtp'))

    def test_faux_ntrip_et_sourcetable_arretes(self):
        n = banc.FauxNtrip({})
        avant = banc.BANC_DIR
        with tempfile.TemporaryDirectory() as d:
            banc.BANC_DIR = Path(d)  # AC et certificat du faux caster TLS : dossier jetable
            try:
                t = banc.FauxSourcetable()
            finally:
                banc.BANC_DIR = avant
        ports = [n.port] + list(t.ports.values())
        time.sleep(0.2)
        n.arreter()
        t.arreter()
        time.sleep(0.2)
        for p in ports:
            with self.assertRaises(OSError):
                socket.create_connection(('127.0.0.1', p), timeout=2).close()


class HorlogeDuPassage(unittest.TestCase):
    def setUp(self):
        self.assertTrue(banc.FAKETIME.exists(), f'{banc.FAKETIME} absent : paquet libfaketime obligatoire pour le banc')
        self.dossier = tempfile.TemporaryDirectory()
        self.avant = banc.BANC_DIR
        banc.BANC_DIR = Path(self.dossier.name)
        banc.fichier_horloge().write_text('-3600s\n')

    def tearDown(self):
        banc.BANC_DIR = self.avant
        self.dossier.cleanup()

    def lancer(self, env):
        return subprocess.run([sys.executable, '-I', '-c', ENFANT], env={**os.environ, **env},
                              capture_output=True, text=True, timeout=10)

    def test_pas_totp_commun_des_le_debut(self):
        from unittest.mock import patch
        avec_code = {'requetes': [{}, {'code': '${TOTP_CODE}'}]}
        with patch.object(banc.time, 'time', return_value=28.0), patch.object(banc.time, 'sleep') as attente:
            banc.attendre_debut_totp({'requetes': [{}]})
            attente.assert_not_called()
            banc.attendre_debut_totp(avec_code)
            attente.assert_called_once_with(2.3)
        with patch.object(banc.time, 'time', return_value=10.0), patch.object(banc.time, 'sleep') as attente:
            banc.attendre_debut_totp(dict(avec_code, totp_marge_s=15))
            attente.assert_not_called()
            banc.attendre_debut_totp(avec_code)
            attente.assert_called_once_with(20.3)

    def test_pg_ctl_conserve_le_delai_et_les_erreurs(self):
        with self.assertRaises(subprocess.TimeoutExpired):
            banc.attendre_pg_ctl([sys.executable, '-I', '-c', 'import time; time.sleep(10)'], os.environ, 1)
        with self.assertRaises(subprocess.CalledProcessError) as err:
            banc.attendre_pg_ctl([sys.executable, '-I', '-c', 'raise SystemExit(7)'], os.environ)
        self.assertEqual(err.exception.returncode, 7)

    def test_pg_ctl_saut_en_avant(self):
        # Une avance de 3600 s en cours de démarrage ne doit pas consommer les 120 s
        # de délai réel. Le processus enfant remplace pg_ctl et touche seulement l'horloge du test.
        code = '''import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
import banc
banc.BANC_DIR = Path(sys.argv[2])
banc.pg_cmd = lambda _: [sys.executable, '-I', '-c', sys.argv[3], str(banc.fichier_horloge())]
banc.pg_ctl({'pg_port': 1}, 'start')
'''
        enfant = '''import sys, time
from pathlib import Path
Path(sys.argv[1]).write_text('+0s' + chr(10))
time.sleep(0.35)
'''
        r = subprocess.run([sys.executable, '-I', '-c', code, str(Path(banc.__file__).parent),
                            str(banc.BANC_DIR), enfant], capture_output=True, text=True, timeout=10,
                           env={**os.environ, **banc.env_horloge(), 'FAKETIME_NO_CACHE': '1'})
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(banc.fichier_horloge().read_text().strip(), '+0s')

    def test_heure_decalee_et_sommeil(self):
        env = banc.env_horloge()
        self.assertNotIn('FAKETIME_DONT_FAKE_MONOTONIC', env)
        reel = time.time()
        r = self.lancer(env)
        self.assertEqual(r.returncode, 0, r.stderr)
        mur, duree = (float(x) for x in r.stdout.split())
        self.assertLess(abs(mur - (reel - 3600)), 60, 'heure murale non décalée')
        self.assertGreaterEqual(duree, 0.25)
        self.assertLess(duree, 3.0)

    def test_contre_epreuve_monotone_vraie(self):
        r = self.lancer({**banc.env_horloge(), 'FAKETIME_DONT_FAKE_MONOTONIC': '1'})
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('Invalid argument', r.stderr)


class DepartDansLHeure(unittest.TestCase):
    """« depart_dans_l_heure_s » d'un scénario : départ de l'enregistrement à une place fixe de
    l'heure, au plus près de l'heure réelle."""

    def test_sans_declaration(self):
        self.assertEqual(banc.decalage_depart(1_797_557_046, 0, None), 0)
        self.assertEqual(banc.decalage_depart(1_797_557_046, -7200, None), -7200)

    def test_place_dans_l_heure(self):
        for reel in (1_797_557_046, 1_797_553_200, 1_797_556_799, 1_797_556_800, 1_797_558_600, 1_797_559_000):
            for dec in (0, 3601, -86_400):
                for depart in (0, 1800, 1830, 3599):
                    d = banc.decalage_depart(reel, dec, depart)
                    self.assertEqual((reel + d) % 3600, depart, (reel, dec, depart))
                    self.assertLessEqual(abs(d - dec), 1800, (reel, dec, depart))

    def test_contre_epreuve_deja_a_sa_place(self):
        # 01:30:00 pile : aucun décalage ajouté ; une seconde plus tard : une seconde en arrière.
        self.assertEqual(banc.decalage_depart(1_797_557_400, 0, 1800), 0)
        self.assertEqual(banc.decalage_depart(1_797_557_401, 0, 1800), -1)


LECTEUR = r'''
import sys, time
for _ in sys.stdin:
    print(repr(time.time()), repr(time.monotonic()), flush=True)
'''


class JugeMuet:
    def __init__(self):
        self.notes = []

    def noter(self, nom, v):
        self.notes.append((nom, v))


class HubFactice:
    def __init__(self, fichier):
        self.horloge_hub = fichier


class HorlogeDesHubs(unittest.TestCase):
    """Étape « horloge_hub » (inscription, 17/12/2026) : l'horloge d'un hub (murale et monotone)
    s'arrête à F puis repart à l'heure du passage, sans jamais reculer ; le temps écoulé entre deux
    lectures pendant le gel est nul (seau de jetons déterministe)."""

    def setUp(self):
        self.assertTrue(banc.FAKETIME.exists(), f'{banc.FAKETIME} absent : paquet libfaketime obligatoire pour le banc')
        self.dossier = tempfile.TemporaryDirectory()
        self.avant = banc.BANC_DIR
        banc.BANC_DIR = Path(self.dossier.name)
        banc.fichier_horloge().write_text('+0s\n')
        self.fichier = Path(self.dossier.name) / 'horloge-hub'
        self.fichier.write_text(banc.texte_horloge_passage())
        env = {**os.environ, 'LD_PRELOAD': str(banc.FAKETIME), 'FAKETIME_TIMESTAMP_FILE': str(self.fichier),
               'FAKETIME_CACHE_DURATION': '1', 'FAKETIME_FMT': '%s'}
        self.p = subprocess.Popen([sys.executable, '-I', '-c', LECTEUR], env=env, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True)

    def tearDown(self):
        self.p.stdin.close()
        self.p.wait(timeout=10)
        banc.BANC_DIR = self.avant
        self.dossier.cleanup()

    def lire(self):
        self.p.stdin.write('\n')
        self.p.stdin.flush()
        return tuple(float(x) for x in self.p.stdout.readline().split())

    def test_figer_puis_liberer(self):
        hubs = [HubFactice(self.fichier)]
        J = JugeMuet()
        avant = self.lire()
        self.assertLess(abs(avant[0] - time.time()), 2.0)
        f = banc.figer_horloge_hub(hubs, J)
        figees = []
        for _ in range(4):
            figees.append(self.lire())
            time.sleep(0.4)
        self.assertEqual({x[0] for x in figees}, {float(f)}, 'heure murale non figée à F')
        self.assertEqual(len({x[1] for x in figees}), 1, 'horloge monotone non figée')
        self.assertGreaterEqual(figees[0][1], avant[1], 'horloge monotone revenue en arrière au gel')
        self.assertEqual(J.notes[0][0], 'HEURE_REQUETE')
        banc.liberer_horloge_hub(hubs, f)
        apres = [self.lire()]
        time.sleep(0.3)
        apres.append(self.lire())
        self.assertLess(abs(apres[0][0] - time.time()), 2.0, 'heure du passage non reprise')
        self.assertGreater(apres[1][1], apres[0][1], 'horloge arrêtée après la libération')
        self.assertGreaterEqual(apres[0][1], figees[-1][1], 'horloge monotone revenue en arrière')

    def test_liberer_apres_lecture_en_debut_de_seconde(self):
        # Le lecteur recharge le fichier figé juste avant sa réécriture. Une
        # lecture en début de seconde expose la granularité du cache libfaketime.
        hubs = [HubFactice(self.fichier)]
        self.lire()
        f = banc.figer_horloge_hub(hubs, JugeMuet())
        time.sleep(max(0.0, f + 2.1 - time.time()))
        figee = self.lire()
        self.assertEqual(figee[0], float(f))
        banc.liberer_horloge_hub(hubs, f)
        reprise = self.lire()
        self.assertGreater(reprise[0], f, 'première lecture encore figée')
        self.assertLess(abs(reprise[0] - time.time()), 2.0)
        self.assertGreater(reprise[1], figee[1])

    def test_sans_horloge_propre(self):
        with self.assertRaises(RuntimeError):
            banc.figer_horloge_hub([HubFactice(None)], JugeMuet())


if __name__ == '__main__':
    unittest.main(verbosity=2)
