# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essais du contrôle à blanc et de l'activation des casters publics, sur 127.0.0.1 seulement.

Un serveur DNS d'essai (UDP, zone fabriquée), un serveur TLS d'essai qui répond comme un caster
(certificats auto-signés faits par openssl à chaque passage) et un faux « docker » qui note ses
arguments. Aucun vrai nom, aucun vrai DNS, aucun vrai certificat, aucun vrai Docker.

    python3 -m unittest discover -s deploy/public_casters -p 'test_mise_en_service.py' -v
"""
import io
import contextlib
import os
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import activer_mise_en_service as act  # noqa: E402
import controle_mise_en_service as cms  # noqa: E402

NTRIP = 'caster.essai.test'
API = 'api.essai.test'
IP = '203.0.113.10'  # adresse de documentation (RFC 5737), jamais une vraie machine


class DnsEssai:
    """Serveur DNS d'essai : répond aux questions A et AAAA depuis un dictionnaire."""

    def __init__(self):
        self.zone = {}
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(('127.0.0.1', 0))
        self.port = self.s.getsockname()[1]
        self.fin = False
        threading.Thread(target=self.servir, daemon=True).start()

    def servir(self):
        while not self.fin:
            try:
                q, ou = self.s.recvfrom(512)
            except OSError:
                return
            ident = q[:2]
            i = 12
            etiquettes = []
            while q[i]:
                etiquettes.append(q[i + 1:i + 1 + q[i]].decode())
                i += 1 + q[i]
            qtype = struct.unpack('!H', q[i + 1:i + 3])[0]
            question = q[12:i + 5]
            nom = '.'.join(etiquettes).lower()
            adresses = [a for a in self.zone.get(nom, []) if (':' in a) == (qtype == 28)]
            rcode = 0 if nom in self.zone else 3
            rep = ident + struct.pack('!HHHHH', 0x8180 | rcode, 1, len(adresses), 0, 0) + question
            for a in adresses:
                donnees = socket.inet_pton(socket.AF_INET6 if ':' in a else socket.AF_INET, a)
                rep += b'\xc0\x0c' + struct.pack('!HHIH', qtype, 1, 60, len(donnees)) + donnees
            self.s.sendto(rep, ou)

    def arreter(self):
        self.fin = True
        self.s.close()


class TlsEssai:
    """Serveur TLS d'essai qui répond « SOURCETABLE 200 OK » ; un port 80 qui accepte et ferme."""

    def __init__(self, cert, cle):
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.load_cert_chain(cert, cle)
        self.tls = socket.create_server(('127.0.0.1', 0))
        self.http = socket.create_server(('127.0.0.1', 0))
        self.port_tls = self.tls.getsockname()[1]
        self.port_http = self.http.getsockname()[1]
        threading.Thread(target=self.servir_tls, daemon=True).start()
        threading.Thread(target=self.servir_http, daemon=True).start()

    def servir_tls(self):
        while True:
            try:
                c, _ = self.tls.accept()
            except OSError:
                return
            try:
                with self.ctx.wrap_socket(c, server_side=True) as s:
                    s.settimeout(3)
                    if s.recv(1024):
                        s.sendall(b'SOURCETABLE 200 OK\r\n\r\nENDSOURCETABLE\r\n')
            except (OSError, ssl.SSLError):
                pass

    def servir_http(self):
        while True:
            try:
                c, _ = self.http.accept()
            except OSError:
                return
            c.close()

    def arreter(self):
        self.tls.close()
        self.http.close()


def openssl(d, *args):
    subprocess.run(['openssl', *args], cwd=d, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                   timeout=30)


def certificat(d, nom, ca, noms, jours='30', recule=False):
    openssl(d, 'req', '-new', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-subj',
            '/CN=' + noms[0], '-keyout', nom + '.key', '-out', nom + '.csr')
    (Path(d) / (nom + '.ext')).write_text('subjectAltName=' + ','.join('DNS:' + n for n in noms) + '\n')
    openssl(d, 'x509', '-req', '-in', nom + '.csr', '-CA', ca + '.pem', '-CAkey', ca + '.key',
            '-CAcreateserial', '-days', jours, '-out', nom + '.pem', '-extfile', nom + '.ext')


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix='essai-mise-en-service-')
        d = cls.d = cls.tmp.name
        for ca, cn in (('ca', 'Autorite essai'), ('autre', 'Autre autorite'),
                       ('staging', '(STAGING) Fausse autorite essai')):
            openssl(d, 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
                    '-subj', '/CN=' + cn, '-days', '30', '-keyout', ca + '.key', '-out', ca + '.pem',
                    '-addext', 'basicConstraints=critical,CA:TRUE',
                    '-addext', 'keyUsage=critical,keyCertSign,cRLSign')
        certificat(d, 'bon', 'ca', [NTRIP, API])
        certificat(d, 'bientot', 'ca', [NTRIP, API], jours='5')
        certificat(d, 'autre-nom', 'ca', ['autre.essai.test'])
        certificat(d, 'essai-acme', 'staging', [NTRIP, API])
        cls.ca = os.path.join(d, 'ca.pem')
        # Le magasin « de l'installation » connaît aussi l'autorité d'essai d'ACME.
        cls.ca_et_staging = os.path.join(d, 'ca-et-staging.pem')
        Path(cls.ca_et_staging).write_text(Path(cls.ca).read_text() + Path(d, 'staging.pem').read_text())
        cls.dns = DnsEssai()
        cls.serveurs = {}

    @classmethod
    def tearDownClass(cls):
        cls.dns.arreter()
        for s in cls.serveurs.values():
            s.arreter()
        cls.tmp.cleanup()

    def serveur(self, nom):
        if nom not in self.serveurs:
            self.serveurs[nom] = TlsEssai(os.path.join(self.d, nom + '.pem'), os.path.join(self.d, nom + '.key'))
        return self.serveurs[nom]

    def setUp(self):
        self.dns.zone = {NTRIP: [IP], API: [IP]}

    def controle(self, *extra, serveur='bon', ca=None, cas='vps', depuis='serveur'):
        s = self.serveur(serveur)
        args = ['--cas', cas, '--nom-ntrip', NTRIP, '--nom-api', API, '--ip-publique', IP,
                '--resolveur', f'127.0.0.1:{self.dns.port}', '--joindre', '127.0.0.1',
                '--port-http', str(s.port_http), '--port-tls', str(s.port_tls), '--ca', ca or self.ca,
                '--delai', '2', '--depuis', depuis, *extra]
        a = cms.analyser(args)
        r = cms.controler(a)
        return {q: (e, d) for e, q, d in r.lignes}, r


class Controle(Base):
    def test_classes_adresses(self):
        self.assertEqual(cms.classe_adresse('8.8.8.8'), 'publique')
        self.assertEqual(cms.classe_adresse('2a00:1450:4007:80c::200e'), 'publique')
        self.assertEqual(cms.classe_adresse('100.64.3.7'), 'cgnat')
        self.assertEqual(cms.classe_adresse('192.168.1.7'), 'privee')
        self.assertEqual(cms.classe_adresse('10.0.0.1'), 'privee')
        self.assertEqual(cms.classe_adresse('127.0.0.1'), 'bouclage')
        self.assertEqual(cms.classe_adresse('203.0.113.10'), 'documentation')
        self.assertEqual(cms.classe_adresse('caster'), 'invalide')

    def test_tout_bon_vu_du_serveur(self):
        c, r = self.controle()
        for q in ('nom NTRIP', 'nom API', 'DNS NTRIP', 'DNS API', 'certificat NTRIP', 'certificat API',
                  'caster NTRIP en TLS'):
            self.assertEqual(c[q][0], cms.OK, (q, c[q]))
        # Vu du serveur, un port ouvert reste à vérifier (pare-feu de l'hébergeur pas traversé).
        ports = [q for q in c if q.startswith('port ')]
        self.assertEqual(len(ports), 2)
        self.assertTrue(all(c[q][0] == cms.A_VERIFIER for q in ports), c)
        # La seule erreur : l'adresse de documentation de l'essai n'est pas publique.
        self.assertEqual([q for e, q, _ in r.echecs()], ['adresse publique'])

    def test_vu_de_l_exterieur(self):
        c, _ = self.controle(depuis='exterieur')
        self.assertTrue(all(c[q][0] == cms.OK for q in c if q.startswith('port ')), c)

    def test_dns(self):
        self.dns.zone = {NTRIP: ['203.0.113.99'], API: [IP, '2001:db8::1']}
        c, _ = self.controle()
        self.assertEqual(c['DNS NTRIP'][0], cms.ECHEC)
        self.assertIn('203.0.113.99', c['DNS NTRIP'][1])
        self.assertEqual(c['DNS API'][0], cms.OK)
        self.assertEqual(c['DNS API (IPv6)'][0], cms.A_VERIFIER)
        self.dns.zone = {API: [IP]}
        c, _ = self.controle()
        self.assertEqual(c['DNS NTRIP'][0], cms.ECHEC)
        self.assertIn('aucun enregistrement A', c['DNS NTRIP'][1])

    def test_certificats_refuses(self):
        c, _ = self.controle(serveur='autre-nom')
        self.assertEqual(c['certificat NTRIP'][0], cms.ECHEC)
        self.assertEqual(c['caster NTRIP en TLS'][0], cms.ECHEC)
        c, _ = self.controle(ca=os.path.join(self.d, 'autre.pem'))
        self.assertEqual(c['certificat API'][0], cms.ECHEC)
        c, _ = self.controle(serveur='essai-acme', ca=self.ca_et_staging)
        self.assertEqual(c['certificat NTRIP'][0], cms.ECHEC)
        self.assertIn('préproduction', c['certificat NTRIP'][1])
        c, _ = self.controle(serveur='bientot')
        self.assertEqual(c['certificat NTRIP'][0], cms.A_VERIFIER)

    def test_port_ferme(self):
        ferme = socket.socket()
        ferme.bind(('127.0.0.1', 0))
        port = ferme.getsockname()[1]
        ferme.close()
        c, _ = self.controle('--port-http', str(port))
        self.assertEqual(c[f'port {port} (défi ACME), adresse publique'][0], cms.ECHEC)

    def test_cas_maison(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e:
            cms.analyser(['--cas', 'maison', '--nom-ntrip', NTRIP, '--nom-api', API, '--ip-publique', IP])
        self.assertEqual(e.exception.code, 2)
        c, _ = self.controle('--ip-locale', '192.168.1.7', cas='maison')
        self.assertEqual(c['adresse locale de la machine'][0], cms.OK)
        self.assertEqual(c['adresse de la box fixe'][0], cms.A_VERIFIER)
        self.assertIn('routeur', c[[q for q in c if q.startswith('port ')][0]][1])
        c, _ = self.controle('--ip-locale', '8.8.8.8', cas='maison')
        self.assertEqual(c['adresse locale de la machine'][0], cms.ECHEC)

    def test_cas_vps_dedie_sans_ip_locale(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            cms.analyser(['--cas', 'dedie', '--nom-ntrip', NTRIP, '--nom-api', API, '--ip-publique', IP,
                          '--ip-locale', '192.168.1.7'])
        c, _ = self.controle(cas='dedie')
        self.assertIn('pare-feu de l\'hébergeur', c[[q for q in c if q.startswith('port ')][0]][1])

    def test_noms_d_exemple_refuses(self):
        a = cms.analyser(['--cas', 'vps', '--nom-ntrip', 'caster.exemple.fr', '--nom-api', 'caster.exemple.fr',
                          '--ip-publique', IP, '--resolveur', f'127.0.0.1:{self.dns.port}', '--delai', '1',
                          '--joindre', '127.0.0.1', '--port-http', '1', '--port-tls', '1'])
        c = {q: (e, d) for e, q, d in cms.controler(a).lignes}
        self.assertEqual(c['nom NTRIP'][0], cms.ECHEC)
        self.assertEqual(c['noms distincts'][0], cms.ECHEC)

    def test_ne_change_rien(self):
        avant = sorted(os.listdir(self.d))
        with contextlib.redirect_stdout(io.StringIO()):
            code = cms.main(['--cas', 'vps', '--nom-ntrip', NTRIP, '--nom-api', API, '--ip-publique', IP,
                             '--resolveur', f'127.0.0.1:{self.dns.port}', '--joindre', '127.0.0.1',
                             '--port-http', str(self.serveur('bon').port_http),
                             '--port-tls', str(self.serveur('bon').port_tls), '--ca', self.ca, '--delai', '2'])
        self.assertEqual(code, 1)  # adresse de documentation
        self.assertEqual(sorted(os.listdir(self.d)), avant)


class Activation(Base):
    def setUp(self):
        super().setUp()
        self.hub = Path(tempfile.mkdtemp(dir=self.d))
        self.env = self.hub / '.env'
        self.env.write_text('POSTGRES_PASSWORD=secret-essai\nCOMPOSE_PROFILES=vbs\nHUB_HTTP_PORT=80\n')
        os.chmod(self.env, 0o600)
        self.journal = self.hub / 'docker.log'
        self.docker = self.hub / 'faux-docker'
        self.docker.write_text(f'#!/bin/sh\necho "$*" >> {self.journal}\n')
        os.chmod(self.docker, 0o700)

    def lancer(self, *extra):
        args = ['--cas', 'vps', '--dossier-hub', str(self.hub), '--nom-ntrip', NTRIP, '--nom-api', API,
                '--courriel-acme', 'exploitant@essai.test', '--ip-publique', IP,
                '--resolveur', f'127.0.0.1:{self.dns.port}', '--docker', str(self.docker), '--delai', '2', *extra]
        sortie, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(sortie), contextlib.redirect_stderr(err):
            code = act.main(args)
        return code, sortie.getvalue() + err.getvalue()

    def test_a_blanc_par_defaut(self):
        avant = self.env.read_bytes()
        code, sortie = self.lancer()
        self.assertEqual(code, 3)
        self.assertIn('À BLANC', sortie)
        self.assertIn('PUBLIC_NTRIP_NAME : (absente) → caster.essai.test', sortie)
        self.assertIn('ACME_STAGING : (absente) → 1', sortie)
        self.assertIn('compose up -d', sortie)
        self.assertEqual(self.env.read_bytes(), avant)
        self.assertFalse(self.journal.exists())
        self.assertEqual(sorted(p.name for p in self.hub.iterdir()), ['.env', 'faux-docker'])
        self.assertNotIn('secret-essai', sortie)

    def test_refus_si_dns_pas_pret(self):
        self.dns.zone = {NTRIP: ['203.0.113.99'], API: [IP]}
        avant = self.env.read_bytes()
        code, sortie = self.lancer('--appliquer')
        self.assertEqual(code, 1)
        self.assertIn('refusé', sortie)
        self.assertEqual(self.env.read_bytes(), avant)
        self.assertFalse(self.journal.exists())

    def test_appliquer(self):
        code, sortie = self.lancer('--appliquer')
        self.assertEqual(code, 0, sortie)
        env = act.lire_env(self.env)
        self.assertEqual(env['PUBLIC_NTRIP_NAME'], NTRIP)
        self.assertEqual(env['PUBLIC_API_NAME'], API)
        self.assertEqual(env['ACME_STAGING'], '1')
        self.assertEqual(env['HUB_PUBLIC_CASTER_HOST'], NTRIP)
        self.assertEqual(env['HUB_PUBLIC_CASTER_PORT'], '443')
        self.assertEqual(env['HUB_TRUSTED_PROXIES'], '172.31.254.2')
        self.assertEqual(env['HUB_FRONTAL_CHECK'], '172.31.254.2:443')
        self.assertEqual(env['COMPOSE_PROFILES'], 'vbs,public')
        self.assertEqual(env['POSTGRES_PASSWORD'], 'secret-essai')
        self.assertEqual(self.env.stat().st_mode & 0o777, 0o600)
        copies = [p for p in self.hub.iterdir() if p.name.startswith('.env.avant-casters-publics-')]
        self.assertEqual(len(copies), 1)
        self.assertEqual(copies[0].stat().st_mode & 0o777, 0o600)
        self.assertNotIn('PUBLIC_NTRIP_NAME', copies[0].read_text())
        self.assertEqual(self.journal.read_text(), 'compose up -d\n')
        # Relancé : rien à écrire de plus ; certificat réel seulement sur demande.
        code, sortie = self.lancer('--appliquer')
        self.assertEqual(code, 0)
        self.assertIn('.env déjà à jour', sortie)
        code, sortie = self.lancer('--certificat-reel')
        self.assertEqual(code, 3)
        self.assertIn('ACME_STAGING : 1 → 0', sortie)
        self.assertEqual(act.lire_env(self.env)['ACME_STAGING'], '1')

    def test_valeur_personnelle_gardee(self):
        self.env.write_text('HUB_TRUSTED_PROXIES=10.9.9.2\nFRONTAL_SUBNET_PREFIX=10.20.30\n')
        code, _ = self.lancer('--appliquer')
        self.assertEqual(code, 0)
        env = act.lire_env(self.env)
        self.assertEqual(env['HUB_TRUSTED_PROXIES'], '10.9.9.2')
        self.assertEqual(env['HUB_FRONTAL_CHECK'], '10.20.30.2:443')

    def test_refus_usage(self):
        for extra in (['--nom-ntrip', 'caster.exemple.fr'], ['--nom-api', NTRIP],
                      ['--courriel-acme', 'exploitant@exemple.fr'], ['--cas', 'cloud']):
            args = ['--cas', 'vps', '--dossier-hub', str(self.hub), '--nom-ntrip', NTRIP, '--nom-api', API,
                    '--courriel-acme', 'exploitant@essai.test', '--ip-publique', IP]
            for i in range(0, len(extra), 2):
                args[args.index(extra[i]) + 1] = extra[i + 1]
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e:
                act.analyser(args)
            self.assertEqual(e.exception.code, 2, extra)

    def test_prefixe_invalide_refuse(self):
        self.env.write_text('FRONTAL_SUBNET_PREFIX=8.8.8\n')
        code, sortie = self.lancer('--appliquer')
        self.assertEqual(code, 1)
        self.assertIn('FRONTAL_SUBNET_PREFIX', sortie)


if __name__ == '__main__':
    unittest.main()
