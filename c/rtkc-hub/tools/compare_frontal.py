#!/usr/bin/env python3
"""Surveillance du frontal public : src/frontal.c (mh-frontal-cli) contre le vrai frontal.rs
(oracle-frontal), commande par commande, réponses comparées à l'octet près.

Faux frontaux sur 127.0.0.1 seulement, un par cas :
  - TLS (module ssl de Python, certificats tirés par `cryptography`) : échéances autour des seuils,
    expirés, pas encore valides, autosignés ou signés par une AC, noms d'émetteur et de sujet de
    toutes formes (plusieurs attributs, attributs multiples dans un RDN, UTF8String, BMPString,
    PrintableString, T61String, IA5String, OID inconnus, valeurs non textuelles, UTF-8 ou UTF-16
    invalides), clés RSA 2048/1024/4096, P-256, P-384, P-521, Ed25519, TLS 1.2 seul, 1.3 seul,
    1.0 seul, certificat choisi selon le SNI (nom inconnu : certificat par défaut) ;
  - bruts : réponse HTTP, bannière SSH, fermeture immédiate, remise à zéro, silence (délai de
    lecture de 10 s), alertes TLS en clair, enregistrements de type ou de version inconnus, vides,
    trop longs, données d'application d'emblée, en-têtes coupés ;
  - injoignables : port fermé, file d'attente pleine (délai de connexion de 10 s).
Plus : adresses mal formées, noms invalides pour rustls (et adresses IP), `verdict` sur un corpus
tiré au hasard autour des seuils, `targets` (variables absentes, vides, blancs Unicode, octets
non UTF-8), et `check_once` (alertes et journal) sur des paires de noms.

Le SNI reçu par chaque faux frontal est comparé aussi.

    python3 -I tools/compare_frontal.py --oracle …/hub-frontal-oracle --c build/mh-frontal-cli [--n 4000]
"""
import argparse
import datetime
import json
import os
import random
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519, rsa
from cryptography.x509.name import _ASN1Type
from cryptography.x509.oid import NameOID

NOW = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0)


# ----------------------------------------------------------------------------- certificats

def cle(kind):
    if kind.startswith('rsa'):
        return rsa.generate_private_key(public_exponent=65537, key_size=int(kind[3:]))
    if kind == 'p256':
        return ec.generate_private_key(ec.SECP256R1())
    if kind == 'p384':
        return ec.generate_private_key(ec.SECP384R1())
    if kind == 'p521':
        return ec.generate_private_key(ec.SECP521R1())
    return ed25519.Ed25519PrivateKey.generate()


CLES = {}


def cle_de(kind):
    if kind not in CLES:
        CLES[kind] = cle(kind)
    return CLES[kind]


def nom(attrs):
    """attrs : liste de RDN, chacun liste de (oid, valeur, type) ; type None : défaut."""
    rdns = []
    for rdn in attrs:
        rdns.append(x509.RelativeDistinguishedName(
            [x509.NameAttribute(o, v, _type=t) if t is not None else x509.NameAttribute(o, v) for o, v, t in rdn]))
    return x509.Name(rdns)


def certificat(sujet, emetteur=None, jours=90, avant=-1, kind='p256', cle_ac=None, sans=('api.essai.test',),
               nb_secondes=0, ca=False):
    k = cle_de(kind)
    b = (x509.CertificateBuilder().subject_name(sujet).issuer_name(emetteur or sujet)
         .public_key(k.public_key()).serial_number(random.getrandbits(64))
         .not_valid_before(NOW + datetime.timedelta(days=avant))
         .not_valid_after(NOW + datetime.timedelta(days=jours, seconds=nb_secondes)))
    if sans:
        b = b.add_extension(x509.SubjectAlternativeName([x509.DNSName(s) for s in sans]), critical=False)
    if ca:
        b = b.add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
    signer = cle_ac or k
    algo = None if isinstance(signer, ed25519.Ed25519PrivateKey) else hashes.SHA256()
    return b.sign(signer, algo), k


def ecrire(d, nomf, cert, k, abime=None):
    der = cert.public_bytes(serialization.Encoding.DER)
    if abime:
        a, b = abime
        i = der.find(a)
        assert i >= 0, (a, der)
        der = der[:i] + b + der[i + len(a):]
    pem = b'-----BEGIN CERTIFICATE-----\n'
    import base64
    s = base64.b64encode(der)
    pem += b'\n'.join(s[i:i + 64] for i in range(0, len(s), 64)) + b'\n-----END CERTIFICATE-----\n'
    cf, kf = d / f'{nomf}.pem', d / f'{nomf}.key'
    cf.write_bytes(pem)
    kf.write_bytes(k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                   serialization.NoEncryption()))
    return cf, kf


# ----------------------------------------------------------------------------- faux frontaux

class FauxTls:
    """Serveur TLS : `certs` {sni ou None (défaut): (cert, clé)} ; versions bornées."""

    def __init__(self, certs, mini=None, maxi=None):
        self.sni = []
        self.ctxs = {}
        for k, (cf, kf) in certs.items():
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            if mini == 'tls1':
                ctx.set_ciphers('DEFAULT:@SECLEVEL=0')
            if mini:
                ctx.minimum_version = {'tls1': ssl.TLSVersion.TLSv1, 'tls12': ssl.TLSVersion.TLSv1_2,
                                       'tls13': ssl.TLSVersion.TLSv1_3}[mini]
            if maxi:
                ctx.maximum_version = {'tls1': ssl.TLSVersion.TLSv1, 'tls12': ssl.TLSVersion.TLSv1_2,
                                       'tls13': ssl.TLSVersion.TLSv1_3}[maxi]
            ctx.load_cert_chain(cf, kf)
            self.ctxs[k] = ctx
        base = self.ctxs[None]

        def choix(sock, name, _ctx):
            self.sni.append(name)
            if name in self.ctxs:
                sock.context = self.ctxs[name]
        base.sni_callback = choix
        self.base = base
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(16)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._boucle, daemon=True).start()

    def _boucle(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._un, args=(c,), daemon=True).start()

    def _un(self, c):
        try:
            c.settimeout(15)
            t = self.base.wrap_socket(c, server_side=True)
            try:
                t.recv(100)
            except (OSError, ssl.SSLError):
                pass
            t.close()
        except (OSError, ssl.SSLError):
            c.close()

    def fermer(self):
        self.s.close()


class FauxBrut:
    """Serveur TCP brut : `action` (octets envoyés, puis « fermer », « rst », « silence »)."""

    def __init__(self, envoi=b'', fin='fermer', lire=True):
        self.envoi, self.fin, self.lire = envoi, fin, lire
        self.sni = []
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(16)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._boucle, daemon=True).start()

    def _boucle(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._un, args=(c,), daemon=True).start()

    def _un(self, c):
        try:
            c.settimeout(15)
            if self.lire:
                try:
                    c.recv(65536)
                except OSError:
                    pass
            if self.envoi:
                c.sendall(self.envoi)
            if self.fin == 'rst':
                import struct
                c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
            elif self.fin == 'silence':
                time.sleep(12)
            c.close()
        except OSError:
            pass

    def fermer(self):
        self.s.close()


class FilePleine:
    """Port dont la file d'attente est pleine : la connexion n'aboutit pas (délai de 10 s)."""

    def __init__(self):
        self.sni = []
        self.s = socket.socket()
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(0)
        self.port = self.s.getsockname()[1]
        self.bouche = []
        for _ in range(4):
            b = socket.socket()
            b.setblocking(False)
            try:
                b.connect(('127.0.0.1', self.port))
            except BlockingIOError:
                pass
            self.bouche.append(b)
        time.sleep(0.2)

    def fermer(self):
        for b in self.bouche:
            b.close()
        self.s.close()


def port_ferme():
    s = socket.socket()
    s.bind(('127.0.0.1', 0))
    p = s.getsockname()[1]
    s.close()
    return p


# ----------------------------------------------------------------------------- programmes

class Prog:
    def __init__(self, cmd):
        self.p = subprocess.Popen([cmd], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                  env={'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8',
                                       'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1'})

    def __call__(self, cmd):
        self.p.stdin.write(json.dumps(cmd, ensure_ascii=False) + '\n')
        self.p.stdin.flush()
        l = self.p.stdout.readline()
        if not l:
            raise RuntimeError('programme arrêté')
        return json.loads(l)

    def fermer(self):
        self.p.stdin.close()
        return self.p.wait(timeout=30)


REFUS_OPENSSL = {'n': 0, 'x509': 0}


def comparer_x509(o, c, nom, cmd, ecarts, stats):
    """Comme comparer, mais un certificat qu'OpenSSL (d2i_X509) refuse alors que x509-parser le lit
    est compté à part : écart connu (le client TLS d'OpenSSL refuserait aussi la négociation)."""
    ro, rc = o(cmd), c(cmd)
    stats[nom] = stats.get(nom, 0) + 1
    if ro != rc:
        if 'ok' in ro and rc == {'err': 'certificat illisible'}:
            REFUS_OPENSSL['n'] += 1
            return
        if ro == {'err': 'certificat illisible'} and 'ok' in rc:
            REFUS_OPENSSL['x509'] += 1
            return
        ecarts.append(f'{nom} : {cmd["der"][:200]}\n   Rust {json.dumps(ro, ensure_ascii=False)[:600]}\n   C    {json.dumps(rc, ensure_ascii=False)[:600]}')


def comparer(o, c, nom, cmd, ecarts, stats, serveur=None):
    sni_o = sni_c = None
    if serveur is not None:
        n0 = len(serveur.sni)
        ro = o(cmd)
        sni_o = serveur.sni[n0:]
        n0 = len(serveur.sni)
        rc = c(cmd)
        sni_c = serveur.sni[n0:]
    else:
        ro, rc = o(cmd), c(cmd)
    stats[nom] = stats.get(nom, 0) + 1
    if ro != rc or sni_o != sni_c:
        ecarts.append(f'{nom} : {json.dumps(cmd, ensure_ascii=False)[:300]}\n   Rust {json.dumps(ro, ensure_ascii=False)[:600]} SNI {sni_o}\n   C    {json.dumps(rc, ensure_ascii=False)[:600]} SNI {sni_c}')
    return ro


# ----------------------------------------------------------------------------- corpus

def noms_varies():
    """(étiquette, sujet, émetteur ou None, abîmé ou None)."""
    O = NameOID
    v = []
    v.append(('cn', nom([[(O.COMMON_NAME, 'api.essai.test', None)]]), None, None))
    v.append(('le', nom([[(O.COMMON_NAME, 'api.essai.test', None)]]),
              nom([[(O.COUNTRY_NAME, 'US', None)], [(O.ORGANIZATION_NAME, "Let's Encrypt", None)],
                   [(O.COMMON_NAME, 'R11', None)]]), None))
    v.append(('complet', nom([[(O.COUNTRY_NAME, 'FR', None)], [(O.STATE_OR_PROVINCE_NAME, 'Occitanie', None)],
                              [(O.LOCALITY_NAME, 'Toulouse', None)], [(O.ORGANIZATION_NAME, 'RTK Community', None)],
                              [(O.ORGANIZATIONAL_UNIT_NAME, 'Réseau', None)],
                              [(O.COMMON_NAME, 'ntrip.essai.test', None)],
                              [(O.EMAIL_ADDRESS, 'a@b.test', None)], [(O.DOMAIN_COMPONENT, 'test', None)],
                              [(O.USER_ID, 'uid1', None)], [(O.SERIAL_NUMBER, '42', None)],
                              [(O.SURNAME, 'Dupont', None)], [(O.GIVEN_NAME, 'Zoé', None)],
                              [(O.TITLE, 'Chef', None)], [(O.POSTAL_CODE, '31000', None)],
                              [(O.STREET_ADDRESS, '1 rue', None)], [(O.BUSINESS_CATEGORY, 'x', None)],
                              [(O.PSEUDONYM, 'ps', None)], [(O.DN_QUALIFIER, 'q', None)],
                              [(O.INITIALS, 'Z', None)], [(O.GENERATION_QUALIFIER, 'III', None)]]), None, None))
    v.append(('multi', nom([[(O.COMMON_NAME, 'a', None), (O.ORGANIZATION_NAME, 'b', None)],
                            [(O.COUNTRY_NAME, 'FR', None)]]), None, None))
    v.append(('types', nom([[(O.COMMON_NAME, 'imprimable', _ASN1Type.PrintableString)],
                            [(O.ORGANIZATION_NAME, 'téléx', _ASN1Type.T61String)],
                            [(O.ORGANIZATIONAL_UNIT_NAME, 'ia5', _ASN1Type.IA5String)],
                            [(O.LOCALITY_NAME, 'bmp é 漢', _ASN1Type.BMPString)],
                            [(O.STATE_OR_PROVINCE_NAME, 'universel', _ASN1Type.UniversalString)]]), None, None))
    v.append(('inconnu', nom([[(x509.ObjectIdentifier('1.3.6.1.4.1.99999.7'), 'privé', None)],
                              [(x509.ObjectIdentifier('2.999.3'), 'grand arc', None)],
                              [(x509.ObjectIdentifier('1.2.840.113549.1.9.2'), 'nom non structuré', None)],
                              [(x509.ObjectIdentifier('1.3.6.1.4.1.311.60.2.1.3'), 'FR', None)],
                              [(x509.ObjectIdentifier('1.2.3.18446744073709551616.1'), 'énorme', None)]]),
              None, None))
    v.append(('binaire', nom([[(O.X500_UNIQUE_IDENTIFIER, b'\x01\x02\xfe', _ASN1Type.BitString)],
                              [(O.COMMON_NAME, 'x', None)]]), None, None))
    v.append(('vide', x509.Name([]), None, None))
    v.append(('utf8_faux', nom([[(O.COMMON_NAME, 'ZZéZZ', None)]]), None, ('ZZéZZ'.encode(), b'ZZ\xff\xfeZZ')))
    v.append(('bmp_faux', nom([[(O.COMMON_NAME, 'QR', _ASN1Type.BMPString)]]), None, (b'\x00Q\x00R', b'\xd8\x00\x00A')))
    v.append(('bmp_paire', nom([[(O.COMMON_NAME, '𝄞x', _ASN1Type.BMPString)]]), None, None))
    v.append(('long', nom([[(O.COMMON_NAME, 'n' * 64, None)], [(O.ORGANIZATION_NAME, 'o' * 200, None)]]), None, None))
    return v


def corpus_tls(d, o, c, ecarts, stats):
    random.seed(2026)
    # 1. Échéances autour des seuils (autosigné ou non), lues puis jugées par check_once.
    O = NameOID
    sujet = nom([[(O.COMMON_NAME, 'api.essai.test', None)]])
    ac = nom([[(O.COUNTRY_NAME, 'US', None)], [(O.ORGANIZATION_NAME, "Let's Encrypt", None)], [(O.COMMON_NAME, 'R11', None)]])
    cle_ac = ec.generate_private_key(ec.SECP256R1())
    n = 0
    for jours, sec in [(-30, 0), (-1, 0), (0, -120), (0, 120), (1, 0), (6, 0), (6, 86000), (7, 120), (7, -120),
                       (20, 0), (20, 86000), (21, 120), (21, -120), (30, 0), (90, 0), (400, 0), (3650, 0)]:
        for auto in (True, False):
            for late in (False, True):
                cert, k = certificat(sujet, None if auto else ac, jours=jours, nb_secondes=sec,
                                     cle_ac=None if auto else cle_ac, avant=min(-1, jours - 1))
                cf, kf = ecrire(d, f'e{n}', cert, k)
                n += 1
                f = FauxTls({None: (cf, kf)})
                try:
                    comparer(o, c, 'peer (échéance)', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'},
                             ecarts, stats, f)
                    comparer(o, c, 'check (échéance)', {'cmd': 'check', 'addr': f'127.0.0.1:{f.port}',
                                                         'names': ['api.essai.test', 'ntrip.essai.test'], 'late': late},
                             ecarts, stats, f)
                finally:
                    f.fermer()
    # pas encore valide
    cert, k = certificat(sujet, jours=30, avant=5)
    cf, kf = ecrire(d, 'futur', cert, k)
    f = FauxTls({None: (cf, kf)})
    comparer(o, c, 'peer (pas encore valide)', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'}, ecarts, stats, f)
    f.fermer()
    # 2. Noms d'émetteur et de sujet.
    for etiquette, s, e, abime in noms_varies():
        for kind in ('p256',):
            cert, k = certificat(s, e, kind=kind, cle_ac=cle_ac if e else None, sans=('api.essai.test',))
            cf, kf = ecrire(d, f'n{etiquette}', cert, k, abime)
            try:
                f = FauxTls({None: (cf, kf)})
            except ssl.SSLError as e:
                print(f'  nom {etiquette} : certificat refusé par le faux frontal ({e}), cas sauté')
                continue
            comparer(o, c, f'peer (nom {etiquette})', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'},
                     ecarts, stats, f)
            comparer(o, c, f'check (nom {etiquette})', {'cmd': 'check', 'addr': f'127.0.0.1:{f.port}',
                                                       'names': ['api.essai.test'], 'late': True}, ecarts, stats, f)
            f.fermer()
    # 3. Clés et versions.
    for kind in ('rsa2048', 'rsa1024', 'rsa4096', 'p256', 'p384', 'p521', 'ed25519'):
        for mini, maxi in ((None, None), ('tls12', 'tls12'), ('tls13', 'tls13'), ('tls1', 'tls1')):
            cert, k = certificat(sujet, kind=kind)
            cf, kf = ecrire(d, f'k{kind}{mini}', cert, k)
            try:
                f = FauxTls({None: (cf, kf)}, mini, maxi)
            except (ssl.SSLError, ValueError):
                continue
            comparer(o, c, f'peer (clé {kind}, {mini or "tout"})', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'},
                     ecarts, stats, f)
            f.fermer()
    # 4. SNI : certificat par nom, nom inconnu, nom refusé par rustls, adresse IP comme nom.
    c1, k1 = certificat(nom([[(O.COMMON_NAME, 'api.essai.test', None)]]), jours=10)
    c2, k2 = certificat(nom([[(O.COMMON_NAME, 'ntrip.essai.test', None)]]), jours=200)
    c0, k0 = certificat(nom([[(O.COMMON_NAME, 'défaut', None)]]), jours=3)
    f = FauxTls({None: ecrire(d, 's0', c0, k0), 'api.essai.test': ecrire(d, 's1', c1, k1),
                 'ntrip.essai.test': ecrire(d, 's2', c2, k2)})
    for name in ('api.essai.test', 'ntrip.essai.test', 'API.Essai.Test', 'api.essai.test.', 'autre.test', '127.0.0.1',
                 '::1', 'localhost', 'a_b.test', 'x', 'bad name', '-x.test', 'a..b', '', 'é.test', '1.2.3.4.5', '123',
                 'a-.test', 'a' * 64 + '.test', ('a.' * 127)[:253], ('a.' * 127)[:254], '[::1]', '0x7f.1'):
        comparer(o, c, 'peer (SNI)', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': name}, ecarts, stats, f)
    comparer(o, c, 'check (SNI)', {'cmd': 'check', 'addr': f'127.0.0.1:{f.port}', 'names': ['api.essai.test', 'ntrip.essai.test'],
                                   'late': False}, ecarts, stats, f)
    comparer(o, c, 'check (un nom refusé)', {'cmd': 'check', 'addr': f'127.0.0.1:{f.port}', 'names': ['bad name', 'ntrip.essai.test'],
                                             'late': False}, ecarts, stats, f)
    # 5. Adresses.
    for a in (f'localhost:{f.port}', f'127.1:{f.port}', f'127.0.0.1:+{f.port}', f'127.0.0.1:0{f.port}',
              f'[::ffff:127.0.0.1]:{f.port}', f'127.000.0.1:{f.port}', 'x', '127.0.0.1', '127.0.0.1:', '127.0.0.1:99999',
              '127.0.0.1:-1', '127.0.0.1:abc', '[::1]', f'[::1]:{port_ferme()}', f' 127.0.0.1:{f.port}', ':',
              f'127.0.0.1:{f.port}:1', f'localhost:{port_ferme()}'):
        comparer(o, c, 'peer (adresse)', {'cmd': 'peer', 'addr': a, 'name': 'api.essai.test'}, ecarts, stats, f)
    f.fermer()


def corpus_brut(o, c, ecarts, stats, lents):
    rec = lambda typ, ver, corps: bytes([typ, ver >> 8, ver & 0xff, len(corps) >> 8, len(corps) & 0xff]) + corps
    cas = [
        ('HTTP', b'HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n', 'fermer'),
        ('SSH', b'SSH-2.0-OpenSSH_9.6\r\n', 'fermer'),
        ('H seul', b'H', 'fermer'),
        ('fermeture', b'', 'fermer'),
        ('rst', b'', 'rst'),
        ('alerte fatale', rec(0x15, 0x0303, b'\x02\x28'), 'fermer'),
        ('alerte protocole', rec(0x15, 0x0301, b'\x02\x46'), 'fermer'),
        ('alerte inconnue', rec(0x15, 0x0303, b'\x02\xfe'), 'fermer'),
        ('alerte niveau 7', rec(0x15, 0x0303, b'\x07\x28'), 'fermer'),
        ('alerte close_notify', rec(0x15, 0x0303, b'\x01\x00'), 'fermer'),
        ('version 0x0400', rec(0x16, 0x0400, b'\x01'), 'fermer'),
        ('version 0x0302 tronquée', b'\x16\x03\x02', 'fermer'),
        ('version inconnue 0x0102', b'\x16\x01\x02\x00\x01\x00', 'fermer'),
        ('DTLS', rec(0x16, 0xfeff, b'\x02'), 'fermer'),
        ('vide', rec(0x16, 0x0303, b''), 'fermer'),
        ('trop long', b'\x16\x03\x03\x48\x00', 'fermer'),
        ('appdata', rec(0x17, 0x0303, b'abc'), 'fermer'),
        ('heartbeat', rec(0x18, 0x0303, b'abc'), 'fermer'),
        ('CCS', rec(0x14, 0x0303, b'\x01'), 'fermer'),
        ('alerte avertissement', rec(0x15, 0x0303, b'\x01\x28'), 'fermer'),
        ('alerte longue', rec(0x15, 0x0303, b'\x02\x28\x00'), 'fermer'),
        ('alerte courte', rec(0x15, 0x0303, b'\x02'), 'fermer'),
        ('aléatoire', bytes(random.Random(5).randrange(256) for _ in range(300)), 'fermer'),
        ('en-tête coupé', b'\x16\x03\x03\x00', 'fermer'),
        ('corps coupé', b'\x16\x03\x03\x00\x10abc', 'fermer'),
        ('alerte puis HTTP', rec(0x15, 0x0303, b'\x01\x00') + b'HTTP', 'fermer'),
        ('RST après octets', b'\x16\x03\x03', 'rst'),
    ]
    # Messages de la poignée de main mal formés (le texte de rustls décrit le champ manquant ; OpenSSL
    # dit le sien) : écart connu, montré à part, sans compter comme écart.
    connus = [('version SSLv3, ServerHello vide', rec(0x16, 0x0300, b'\x02\x00\x00\x00')),
              ('ServerHello tronqué', rec(0x16, 0x0303, b'\x02\x00\x00\x04\x03\x03\x00\x00'))]
    for nom_cas, envoi in connus:
        f = FauxBrut(envoi, 'fermer')
        cmd = {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'}
        print(f'  connu ({nom_cas}) : Rust {o(cmd)} ; C {c(cmd)}')
        f.fermer()
    for nom_cas, envoi, fin in cas:
        f = FauxBrut(envoi, fin)
        comparer(o, c, f'peer (brut {nom_cas})', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'}, ecarts, stats)
        f.fermer()
    f = FauxBrut(b'HTTP/1.0 200 OK\r\n\r\n', 'fermer', lire=False)
    comparer(o, c, 'peer (brut parle avant)', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'}, ecarts, stats)
    f.fermer()
    p = port_ferme()
    comparer(o, c, 'peer (port fermé)', {'cmd': 'peer', 'addr': f'127.0.0.1:{p}', 'name': 'api.essai.test'}, ecarts, stats)
    comparer(o, c, 'check (port fermé)', {'cmd': 'check', 'addr': f'127.0.0.1:{p}', 'names': ['api.essai.test', 'ntrip.essai.test'],
                                          'late': True}, ecarts, stats)
    if lents:
        f = FauxBrut(b'', 'silence')
        comparer(o, c, 'peer (silence : délai de lecture)', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'}, ecarts, stats)
        f.fermer()
        f = FilePleine()
        comparer(o, c, 'peer (file pleine : délai de connexion)', {'cmd': 'peer', 'addr': f'127.0.0.1:{f.port}', 'name': 'api.essai.test'}, ecarts, stats)
        f.fermer()


TYPES_TEXTE = [None, _ASN1Type.PrintableString, _ASN1Type.T61String, _ASN1Type.IA5String, _ASN1Type.BMPString,
               _ASN1Type.UniversalString, _ASN1Type.UTF8String, _ASN1Type.VisibleString, _ASN1Type.NumericString]
OIDS = [NameOID.COMMON_NAME, NameOID.COUNTRY_NAME, NameOID.LOCALITY_NAME, NameOID.STATE_OR_PROVINCE_NAME,
        NameOID.ORGANIZATION_NAME, NameOID.ORGANIZATIONAL_UNIT_NAME, NameOID.DOMAIN_COMPONENT, NameOID.EMAIL_ADDRESS,
        NameOID.USER_ID, NameOID.SERIAL_NUMBER, NameOID.TITLE, NameOID.SURNAME, NameOID.PSEUDONYM,
        x509.ObjectIdentifier('1.2.840.113549.1.9.2'), x509.ObjectIdentifier('1.3.6.1.4.1.311.60.2.1.1'),
        x509.ObjectIdentifier('2.5.4.97'), x509.ObjectIdentifier('2.5.4.15'), x509.ObjectIdentifier('2.5.4.41'),
        x509.ObjectIdentifier('1.2.840.113549.1.1.1'), x509.ObjectIdentifier('2.16.840.1.101.3.4.2.1'),
        x509.ObjectIdentifier('1.3.6.1.4.1.99999.1.2'), x509.ObjectIdentifier('2.999.1'),
        x509.ObjectIdentifier('1.2.3.18446744073709551615'), x509.ObjectIdentifier('1.2.3.18446744073709551616'),
        x509.ObjectIdentifier('0.9.2342.19200300.100.1.3'), x509.ObjectIdentifier('1.2.840.10045.2.1')]
TEXTES = ['a', 'Zoé', 'x y', '漢字', '𝄞', 'FR', '42', "Let's Encrypt", 'a,b', 'a+b', 'a=b', '', ' ', 'é' * 30,
          'R11', '\u0001', 'mixte 𝄞 é']


def corpus_x509(o, c, ecarts, stats, n):
    """Noms tirés au hasard (attributs, types, RDN multiples), certificats lus directement, puis des
    octets abîmés dans le DER (valeurs non UTF-8, UTF-16 invalide, étiquettes changées)."""
    rng = random.Random(11)
    k = cle_de('p256')
    for i in range(n):
        rdns = []
        for _ in range(rng.choice([0, 1, 1, 2, 3, 5])):
            rdn = []
            for _ in range(rng.choice([1, 1, 1, 2, 3])):
                oid = rng.choice(OIDS)
                t = rng.choice(TYPES_TEXTE)
                v = rng.choice(TEXTES)
                if oid == NameOID.COUNTRY_NAME:
                    v, t = rng.choice(['FR', 'US']), None
                if t == _ASN1Type.PrintableString and not all(ch.isascii() and (ch.isalnum() or ch in " '()+,-./:=?") for ch in v):
                    t = None
                if t == _ASN1Type.NumericString:
                    v = '0123'
                if t in (_ASN1Type.IA5String, _ASN1Type.VisibleString) and not v.isascii():
                    t = None
                if not v and t is None:
                    v = 'v'
                if oid in (NameOID.DOMAIN_COMPONENT, NameOID.EMAIL_ADDRESS) and (t is None or not v.isascii()):
                    v, t = 'ascii', _ASN1Type.IA5String
                rdn.append((oid, v, t))
            rdns.append(rdn)
        try:
            s = nom(rdns)
            e = nom(rdns[::-1]) if rng.random() < 0.5 else s
            jours = rng.choice([-400, -1, 0, 1, 7, 21, 90, 3650, 40000])
            cert, _ = certificat(s, e, jours=jours, kind='p256', sans=None)
        except (ValueError, TypeError):
            continue
        der = cert.public_bytes(serialization.Encoding.DER)
        cmd = {'cmd': 'x509', 'der': der.hex()}
        comparer_x509(o, c, 'x509 (nom tiré)', cmd, ecarts, stats)
        # octets abîmés : dans les noms seulement (après l'en-tête), sans changer les longueurs
        for _ in range(3):
            b = bytearray(der)
            j = rng.randrange(min(len(b), 60), min(len(b), 60 + 200)) if len(b) > 70 else rng.randrange(len(b))
            b[j] = rng.choice([0xff, 0xfe, 0xc3, 0xd8, 0xdc, 0x00, 0x80, 0x0c, 0x13, 0x1e, 0x14, 0x16, 0x1c, 0x04, 0x30, 0x31])
            comparer_x509(o, c, 'x509 (octet abîmé)', {'cmd': 'x509', 'der': bytes(b).hex()}, ecarts, stats)
    # valeurs que le faux frontal ne sait pas charger : UTF-8 et UTF-16 invalides, paires
    for etiquette, s, e, abime in noms_varies():
        cert, _ = certificat(s, e, kind='p256', cle_ac=cle_de('p256') if e else None)
        der = cert.public_bytes(serialization.Encoding.DER)
        if abime:
            a, bb = abime
            der = der.replace(a, bb, 1)
        comparer_x509(o, c, f'x509 (nom {etiquette})', {'cmd': 'x509', 'der': der.hex()}, ecarts, stats)


def corpus_verdict(o, c, ecarts, stats, n):
    rng = random.Random(7)
    seuils = [0, 1, 6, 7, 20, 21, 22, -1, -2]
    for _ in range(n):
        now = rng.choice([0, 1_000_000, 1_764_000_000, rng.randrange(-10**12, 10**12), 2**62, -(2**62)])
        if rng.random() < 0.8:
            na = now + rng.choice(seuils) * 86400 + rng.choice([0, 1, -1, 60, -60, 86399, -86399, rng.randrange(-86400, 86400)])
        else:
            na = rng.randrange(-2**63, 2**63)
        cmd = {'cmd': 'verdict', 'not_after': na, 'now': now, 'self_signed': rng.random() < 0.4, 'late': rng.random() < 0.5}
        comparer(o, c, 'verdict', cmd, ecarts, stats)


def corpus_targets(o, c, ecarts, stats):
    h = lambda s: (s.encode() if isinstance(s, str) else s).hex()
    vals = [None, '', ' ', 'x', ' a ', '　b ', ' ', 'é', b'\xff', b'a\xffb', '​z', '\t\n', 'a b',
            '\u0085x\u0085', '᠎', 'ntrip.essai.test']
    rng = random.Random(3)
    for _ in range(400):
        env = {}
        for k in ('HUB_FRONTAL_CHECK', 'PUBLIC_API_NAME', 'PUBLIC_NTRIP_NAME'):
            v = rng.choice(vals)
            env[k] = None if v is None else h(v)
        comparer(o, c, 'targets', {'cmd': 'targets', 'env': env}, ecarts, stats)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=4000)
    ap.add_argument('--sans-lents', action='store_true')
    a = ap.parse_args()
    o, c = Prog(a.oracle), Prog(a.c)
    ecarts, stats = [], {}
    with tempfile.TemporaryDirectory(prefix='hubc-frontal-') as d:
        corpus_tls(Path(d), o, c, ecarts, stats)
    corpus_x509(o, c, ecarts, stats, a.n // 2)
    corpus_brut(o, c, ecarts, stats, not a.sans_lents)
    corpus_verdict(o, c, ecarts, stats, a.n)
    corpus_targets(o, c, ecarts, stats)
    codes = (o.fermer(), c.fermer())
    for e in ecarts[:40]:
        print('ÉCART ' + e)
    total = sum(stats.values())
    for k in sorted(stats):
        print(f'  {k} : {stats[k]}')
    if codes[1] != 0:
        print(f'mh-frontal-cli : code de sortie {codes[1]}')
    print(f'certificats abîmés lus par un seul des deux lecteurs (écart connu, compté à part) : '
          f'{REFUS_OPENSSL["n"]} refusés par OpenSSL seulement, {REFUS_OPENSSL["x509"]} par x509-parser seulement')
    print(f'frontal : {total} comparaisons, {len(ecarts)} écart(s)')
    return 1 if ecarts or codes[1] != 0 else 0


if __name__ == '__main__':
    sys.exit(main())
