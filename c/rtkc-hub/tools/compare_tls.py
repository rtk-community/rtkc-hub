#!/usr/bin/env python3
"""AC du hub et certificat serveur 8443 du hub C (src/tls.c) comparés au VRAI tls.rs (oracle-tls).

Les mêmes commandes partent vers l'oracle (crates/hub/src/tls.rs compilé tel quel, avec rcgen,
pem, ring, x509-parser et serde_json aux versions du hub) et vers `mh-tls-cli` (le C), chacun dans
son propre dossier préparé à l'identique. Comparé : succès ou message d'erreur (dossier remplacé
par {DIR}), drapeau `renewed`, journal, empreinte de l'AC, fichiers présents et leurs modes,
ordre des champs des lots JSON, et la forme des certificats émis (tout ce qui ne dépend ni de la
clé tirée au hasard ni de l'heure : émetteur, sujet, algorithmes, extensions et leur ordre, AKI,
SAN), plus leurs invariants (numéro de série et SKI tirés de la clé, AKI de l'AC, signature
vérifiée, durées).

Cas : dossier neuf, relance, autres adresses, adresse refusée, état partiel, lot corrompu, clé
non concordante, reprise de l'ancienne disposition (et refusée), certificat d'une autre AC, clé
échangée, ancien profil, échéance proche ou non, matériel du banc (openssl), AC P-384, Ed25519,
RSA, AC sans SKI, noms distinctifs à plusieurs attributs, AC sans BasicConstraints ou CA:FALSE,
auto-signature fausse, erreurs de fichiers (dossier qui est un fichier, lot qui est un dossier,
lot non UTF-8, ca.key sans ca.pem), lots JSON altérés (CaBundle : messages de serde_json ;
ServerBundle : accepté ou non), adresses IP (analyseur de Rust), public_info ; reprise croisée
(dossier créé par le C repris par le Rust sans réémission, et l'inverse). Puis corpus : clés
(rcgen, openssl, P-256, P-384, P-521, secp256k1, Ed25519, Ed448, RSA 1 024 à 4 096, PKCS#1,
SEC1, altérées) par KeyPair::from_pem, et PEM/base64 tirés au hasard par tls::fingerprint.

    python3 -I tools/compare_tls.py --oracle …/hub-tls-oracle --c build/mh-tls-cli [--n 20000]
        [--tmp /tmp]
"""
import argparse
import base64
import datetime
import hashlib
import json
import os
import random
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, ed25519, ed448, padding, rsa
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID


class Side:
    def __init__(self, path):
        self.p = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                  encoding='utf-8', errors='surrogateescape')

    def call(self, obj):
        self.p.stdin.write(json.dumps(obj) + '\n')
        self.p.stdin.flush()
        line = self.p.stdout.readline()
        if not line:
            raise SystemExit('un côté s\'est arrêté')
        return json.loads(line)

    def close(self):
        self.p.stdin.close()
        self.p.wait(timeout=60)


ECARTS = []
VERBEUX = bool(os.environ.get('TLS_VERBEUX'))
NB = {'cas': 0}


def ecart(nom, r, c):
    ECARTS.append((nom, r, c))
    if len(ECARTS) <= 30:
        print(f'ÉCART {nom}\n  rust : {r!r:.1500}\n  c    : {c!r:.1500}', file=sys.stderr)


def egal(nom, r, c):
    NB['cas'] += 1
    if r != c:
        ecart(nom, r, c)


# ------------------------------------------------------------------ DER


def der_items(b):
    out, i = [], 0
    while i < len(b):
        tag = b[i]
        l0 = b[i + 1]
        if l0 < 0x80:
            ln, hl = l0, 2
        else:
            k = l0 & 0x7F
            ln, hl = int.from_bytes(b[i + 2:i + 2 + k], 'big'), 2 + k
        out.append((tag, b[i + hl:i + hl + ln], b[i:i + hl + ln]))
        i += hl + ln
    return out


def pem_der(p):
    lines = [l for l in p.strip().split('\n') if not l.startswith('-----')]
    return base64.b64decode(''.join(lines))


def forme(cert_pem):
    """Forme d'un certificat sans ce qui dépend de la clé du sujet ou de l'heure."""
    der = pem_der(cert_pem)
    (_, top, _), = der_items(der)
    tbs, alg, sig = der_items(top)
    it = der_items(tbs[1])
    k = 0
    f = {}
    if it[0][0] == 0xA0:
        f['version'] = it[0][2].hex()
        k = 1
    f['serial_tag'] = it[k][0]
    f['sigalg'] = it[k + 1][2].hex()
    f['issuer'] = it[k + 2][2].hex()
    f['validity'] = [t for t, _, _ in der_items(it[k + 3][1])]
    f['subject'] = it[k + 4][2].hex()
    spki = der_items(it[k + 5][1])
    f['spki_alg'] = spki[0][2].hex()
    exts = []
    for t, v, _ in it[k + 6:]:
        if t == 0xA3:
            (_, seq, _), = der_items(v)
            for _, e, _ in der_items(seq):
                parts = der_items(e)
                oid = parts[0][2].hex()
                crit = len(parts) == 3
                val = parts[-1][1].hex()
                if oid == '0603551d0e':
                    val = 'SKI'
                exts.append((oid, crit, val))
    f['exts'] = exts
    f['alg'] = alg[2].hex()
    return f


def invariants(cert_pem, ca_pem, nom):
    """Numéro de série et SKI tirés de la clé (rcgen), signature de l'AC, durée de 90 jours + 1 h."""
    c = x509.load_pem_x509_certificate(cert_pem.encode())
    ca = x509.load_pem_x509_certificate(ca_pem.encode())
    pub = c.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
    spki = c.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    h = bytearray(hashlib.sha256(pub).digest()[:20])
    h[0] &= 0x7F
    ok = c.serial_number == int.from_bytes(h, 'big')
    ski = c.extensions.get_extension_for_class(x509.SubjectKeyIdentifier).value.digest
    ok = ok and ski == hashlib.sha256(spki).digest()[:20]
    try:
        pk = ca.public_key()
        h = c.signature_hash_algorithm
        if isinstance(pk, ec.EllipticCurvePublicKey):
            pk.verify(c.signature, c.tbs_certificate_bytes, ec.ECDSA(h))
        elif isinstance(pk, rsa.RSAPublicKey):
            pk.verify(c.signature, c.tbs_certificate_bytes, padding.PKCS1v15(), h)
        else:
            pk.verify(c.signature, c.tbs_certificate_bytes)
    except Exception:
        ok = False
    try:
        aki = c.extensions.get_extension_for_class(x509.AuthorityKeyIdentifier).value.key_identifier
        try:
            want = ca.extensions.get_extension_for_class(x509.SubjectKeyIdentifier).value.digest
        except x509.ExtensionNotFound:
            want = hashlib.sha256(ca.public_key().public_bytes(
                serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)).digest()[:20]
        ok = ok and aki == want
    except x509.ExtensionNotFound:
        ok = False
    d = c.not_valid_after_utc - c.not_valid_before_utc
    ok = ok and d == datetime.timedelta(days=90, hours=1)
    if not ok:
        ecart(f'{nom} : invariants du certificat', 'ok', 'faux')


# ------------------------------------------------------------------ fixtures


def key_pem(k):
    return k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                           serialization.NoEncryption()).decode()


def cert_pem(c):
    return c.public_bytes(serialization.Encoding.PEM).decode()


def sig_hash(k):
    if isinstance(k, (ed25519.Ed25519PrivateKey, ed448.Ed448PrivateKey)):
        return None
    if isinstance(k, ec.EllipticCurvePrivateKey) and k.curve.key_size == 384:
        return hashes.SHA384()
    return hashes.SHA256()


def make_ca(key=None, name=None, bc=True, ca_true=True, ski=True, days=3650):
    key = key or ec.generate_private_key(ec.SECP256R1())
    name = name or x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'Hub de RTK Community - AC de station')])
    now = datetime.datetime.now(datetime.timezone.utc)
    b = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
         .serial_number(x509.random_serial_number()).not_valid_before(now - datetime.timedelta(hours=1))
         .not_valid_after(now + datetime.timedelta(days=days)))
    if bc:
        b = b.add_extension(x509.BasicConstraints(ca=ca_true, path_length=0 if ca_true else None), critical=True)
    b = b.add_extension(x509.KeyUsage(True, False, False, False, False, True, True, False, False), critical=True)
    if ski:
        b = b.add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
    return key, b.sign(key, sig_hash(key))


def make_server(ca_key, ca, sans, days, key=None):
    key = key or ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0)
    import ipaddress
    b = (x509.CertificateBuilder()
         .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'Hub de RTK Community')]))
         .issuer_name(ca.subject).public_key(key.public_key()).serial_number(x509.random_serial_number())
         .not_valid_before(now - datetime.timedelta(hours=1)).not_valid_after(now + datetime.timedelta(days=days))
         .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address(s)) for s in sans]),
                        critical=False)
         .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
         .add_extension(x509.KeyUsage(True, False, False, False, False, False, False, False, False), critical=True)
         .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False))
    c = b.sign(ca_key, sig_hash(ca_key))
    return key, c, int((now + datetime.timedelta(days=days)).timestamp())


def fp_of(pem):
    return ':'.join(f'{x:02X}' for x in hashlib.sha256(pem_der(pem)).digest())


def write_bundles(d, ca_key, ca, srv=None, sans=('127.0.0.1',), profile=2, fp=None, extra=None):
    d.mkdir(parents=True, exist_ok=True)
    (d / 'ca-bundle.json').write_text(json.dumps({'version': 1, 'ca_cert_pem': cert_pem(ca),
                                                  'ca_key_pem': key_pem(ca_key), 'created_at': 1}))
    (d / 'ca.pem').write_text(cert_pem(ca))
    if srv:
        k, c, na = srv
        b = {'version': 1, 'cert_pem': cert_pem(c), 'key_pem': key_pem(k), 'sans': list(sans), 'not_after': na,
             'issued_at': 1, 'profile': profile, 'ca_fingerprint_sha256': fp or fp_of(cert_pem(ca))}
        if extra:
            b.update(extra)
        (d / 'server-bundle.json').write_text(json.dumps(b))


# ------------------------------------------------------------------ comparaison d'un appel


def etat(d):
    """Fichiers du dossier, modes, ordre des champs des lots JSON."""
    if not d.is_dir():
        return None
    out = {'dir_mode': oct(stat.S_IMODE(d.stat().st_mode))}
    for f in sorted(os.listdir(d)):
        p = d / f
        e = {'mode': oct(stat.S_IMODE(p.lstat().st_mode))}
        if f.endswith('.json') and p.is_file():
            try:
                e['keys'] = json.loads(p.read_text(), object_pairs_hook=lambda kv: [k for k, _ in kv])
            except Exception:
                e['keys'] = 'illisible'
        out[f] = e
    return out


def norm(r, d):
    s = str(d)
    r = dict(r)
    if 'err' in r:
        r['err'] = r['err'].replace(s, '{DIR}')
    if 'logs' in r:
        r['logs'] = [l.replace(s, '{DIR}') for l in r['logs']]
    return r


class Paire:
    def __init__(self, rust, c, root):
        self.r, self.c, self.root = rust, c, root
        self.n = 0

    def dirs(self, nom):
        self.n += 1
        base = self.root / f'{self.n:04d}'
        return base / 'rust', base / 'c'

    def ensure(self, nom, dr, dc, sans, fixe=False, attendu=None):
        """`fixe` : même AC des deux côtés (empreinte et certificat comparables)."""
        lu = lambda d: (d / 'server-bundle.json').read_bytes() if (d / 'server-bundle.json').is_file() else None
        meme_lot = lu(dr) == lu(dc)
        a = norm(self.r.call({'cmd': 'ensure', 'dir': str(dr), 'sans': sans}), dr)
        b = norm(self.c.call({'cmd': 'ensure', 'dir': str(dc), 'sans': sans}), dc)
        if VERBEUX:
            print(f'  {nom}: ok={b.get("ok")} renewed={b.get("renewed")} {b.get("err", "")[:110]}')
        egal(f'{nom} : ok', a.get('ok'), b.get('ok'))
        attendu_err = a.get('err')
        if nom == 'adresse refusée':
            egal('adresse refusée : référence', 'HUB_TLS_SANS : adresse IP attendue, « hub..local »', attendu_err)
            attendu_err = ('HUB_TLS_SANS : adresse IP ou nom complet attendu '
                           '(exemple hub.exemple.fr, sans port), reçu « hub..local »')
        egal(f'{nom} : erreur', attendu_err, b.get('err'))
        egal(f'{nom} : renewed', a.get('renewed'), b.get('renewed'))
        egal(f'{nom} : journal', a.get('logs'), b.get('logs'))
        egal(f'{nom} : fichiers', etat(dr), etat(dc))
        if attendu is not None:
            egal(f'{nom} : attendu', attendu, a.get('ok') and a.get('renewed'))
        if a.get('ok') and b.get('ok'):
            for k in ('sans', 'profile'):
                egal(f'{nom} : meta.{k}', a['meta'][k], b['meta'][k])
            if fixe:
                egal(f'{nom} : empreinte', a['fp'], b['fp'])
                egal(f'{nom} : ca_pem', a['ca_pem'], b['ca_pem'])
                if not a['renewed'] and not b['renewed'] and meme_lot:
                    egal(f'{nom} : certificat repris', a['cert_pem'], b['cert_pem'])
            if a['renewed'] and b['renewed']:
                fa, fb = forme(a['cert_pem']), forme(b['cert_pem'])
                if not fixe:
                    # AC différentes : l'AKI (SKI de chaque AC) est vérifié par les invariants
                    for f in (fa, fb):
                        f['exts'] = [(o, cr, 'AKI' if o == '0603551d23' else v) for o, cr, v in f['exts']]
                egal(f'{nom} : forme du certificat', fa, fb)
                invariants(b['cert_pem'], b['ca_pem'], f'{nom} (C)')
                invariants(a['cert_pem'], a['ca_pem'], f'{nom} (Rust)')
                egal(f'{nom} : meta.not_after - issued_at', a['meta']['not_after'] - a['meta']['issued_at'],
                     b['meta']['not_after'] - b['meta']['issued_at'])
                egal(f'{nom} : clé PEM (forme)', len(a['key_pem'].split('\n')), len(b['key_pem'].split('\n')))
                egal(f'{nom} : clé PEM (en-tête)', a['key_pem'].split('\n')[0], b['key_pem'].split('\n')[0])
        return a, b

    def public(self, nom, dr, dc, fixe=True):
        a = self.r.call({'cmd': 'public', 'dir': str(dr)})
        b = self.c.call({'cmd': 'public', 'dir': str(dc)})
        if not fixe:
            for x in (a, b):
                if x.get('meta'):
                    x['meta'].pop('ca_fingerprint_sha256')
                    x['meta'].pop('not_after')
                    x['meta'].pop('issued_at')
                x.pop('ca', None)
                x.pop('fp', None)
        egal(f'{nom} : public_info', a, b)


def deux(fn, dr, dc):
    fn(dr)
    fn(dc)


# ------------------------------------------------------------------ scénarios


def scenarios(P):
    S = ['127.0.0.1', '10.88.0.1']
    # Dossier neuf, relance, autres adresses, adresse refusée.
    dr, dc = P.dirs('neuf')
    a, b = P.ensure('dossier neuf', dr, dc, S, attendu=True)
    egal('dossier neuf : ca_name', x509.load_pem_x509_certificate(b['ca_pem'].encode()).subject.rfc4514_string(),
         x509.load_pem_x509_certificate(a['ca_pem'].encode()).subject.rfc4514_string())
    egal('AC neuve : forme', forme(a['ca_pem']), forme(b['ca_pem']))
    P.ensure('relance', dr, dc, S, attendu=False)
    P.ensure('autres adresses', dr, dc, ['127.0.0.1'], attendu=True)
    # Le DNS complet est propre au Hub C (test_tls.c). Les deux refusent un label vide.
    P.ensure('adresse refusée', dr, dc, ['hub..local'])
    P.public('public après émission', dr, dc, fixe=False)
    # Reprise croisée : le dossier de l'un repris par l'autre, sans réémission.
    cr, cc = P.dirs('croisé')
    shutil.copytree(dc, cr)
    shutil.copytree(dr, cc)
    a2 = P.r.call({'cmd': 'ensure', 'dir': str(cr), 'sans': ['127.0.0.1']})
    b2 = P.c.call({'cmd': 'ensure', 'dir': str(cc), 'sans': ['127.0.0.1']})
    egal('croisé : dossier du C repris par le Rust', (a2.get('ok'), a2.get('renewed'), a2.get('logs')), (True, False, []))
    egal('croisé : dossier du Rust repris par le C', (b2.get('ok'), b2.get('renewed'), b2.get('logs')), (True, False, []))
    egal('croisé : même certificat (C → Rust)', a2.get('cert_pem'), json.loads((dc / 'server-bundle.json').read_text())['cert_pem'])
    egal('croisé : même certificat (Rust → C)', b2.get('cert_pem'), json.loads((dr / 'server-bundle.json').read_text())['cert_pem'])
    # AC créée par l'un, certificat émis par l'autre (empreintes identiques).
    xr, xc = P.dirs('croisé-ac')
    shutil.copytree(dc, xr)
    shutil.copytree(dc, xc)
    P.ensure('AC du C, autres adresses', xr, xc, ['::1', '127.0.0.1'], fixe=True, attendu=True)
    xr, xc = P.dirs('croisé-ac2')
    shutil.copytree(dr, xr)
    shutil.copytree(dr, xc)
    P.ensure('AC du Rust, autres adresses', xr, xc, ['::1'], fixe=True, attendu=True)

    # État partiel, lot corrompu, clé non concordante.
    for nom, prep in [
        ('ca-bundle.json perdu', lambda d: (d / 'ca-bundle.json').unlink()),
        ('lot corrompu', lambda d: (d / 'ca-bundle.json').write_text('{ pas du json')),
        ('version 2', lambda d: (d / 'ca-bundle.json').write_text(json.dumps(
            dict(json.loads((d / 'ca-bundle.json').read_text()), version=2)))),
        ('clé d\'une autre AC', lambda d: (d / 'ca-bundle.json').write_text(json.dumps(
            dict(json.loads((d / 'ca-bundle.json').read_text()), ca_key_pem=key_pem(ec.generate_private_key(ec.SECP256R1())))))),
        ('lot qui est un dossier', lambda d: ((d / 'ca-bundle.json').unlink(), (d / 'ca-bundle.json').mkdir())),
        ('lot non UTF-8', lambda d: (d / 'ca-bundle.json').write_bytes(b'{"version":1,\xff}')),
        ('seul ca.pem', lambda d: [(d / f).unlink() for f in ('ca-bundle.json', 'server-bundle.json')]),
        ('server.json seul', lambda d: [(d / f).unlink() for f in ('ca-bundle.json', 'server-bundle.json', 'ca.pem')]
         + [(d / 'server.json').write_text('{}')]),
    ]:
        pr, pc = P.dirs(nom)
        shutil.copytree(dc, pr)
        shutil.copytree(dc, pc)
        deux(prep, pr, pc)
        P.ensure(nom, pr, pc, ['127.0.0.1'], fixe=True)

    # Variantes JSON de CaBundle (messages de serde_json).
    base = json.loads((dc / 'ca-bundle.json').read_text())
    txt = json.dumps(base)
    variantes = [
        '', ' ', '[]', '{}', 'null', '1', '"x"', txt + ' x', txt + '\n', txt[:-1], txt[:len(txt) // 2],
        json.dumps([base['version'], base['ca_cert_pem'], base['ca_key_pem'], base['created_at']]),
        json.dumps([base['version'], base['ca_cert_pem']]),
        json.dumps(dict(base, version=-1)), json.dumps(dict(base, version=4294967296)),
        json.dumps(dict(base, version=1.0)), json.dumps(dict(base, created_at='1')),
        json.dumps(dict(base, created_at=9223372036854775808)), json.dumps(dict(base, created_at=-9223372036854775808)),
        txt.replace('"created_at": 1', '"created_at": -0'), txt.replace('"version": 1', '"version": 1e0'),
        json.dumps(dict(base, inconnu=[1, {"a": None}])), json.dumps({k: v for k, v in base.items() if k != 'ca_key_pem'}),
        txt[:-1] + ', "version": 1}', json.dumps(dict(base, ca_cert_pem=None)),
        json.dumps(dict(base, ca_cert_pem=base['ca_cert_pem'] + '\u0000')),
        json.dumps(dict(base, ca_cert_pem=base['ca_cert_pem'].replace('\n', '\r\n'))),
        json.dumps(dict(base, ca_key_pem=base['ca_key_pem'].replace('PRIVATE KEY', 'EC PRIVATE KEY'))),
        json.dumps(dict(base, ca_key_pem='')), json.dumps(dict(base, ca_cert_pem='')),
        json.dumps(dict(base, ca_cert_pem=base['ca_cert_pem'][:200] + base['ca_cert_pem'][260:])),
        json.dumps(dict(base, ca_cert_pem=base['ca_cert_pem'].replace('-----END CERTIFICATE', '-----END CERT'))),
        '{"version":1,"ca_cert_pem":"\\ud800","ca_key_pem":"","created_at":0}',
        '{"version" : 1 , "ca_cert_pem":"a\\u00e9","ca_key_pem":"","created_at":0}',
    ]
    for i, v in enumerate(variantes):
        pr, pc = P.dirs(f'CaBundle {i}')
        shutil.copytree(dc, pr)
        shutil.copytree(dc, pc)
        deux(lambda d: (d / 'ca-bundle.json').write_text(v, encoding='utf-8', errors='surrogatepass'), pr, pc)
        P.ensure(f'CaBundle variante {i} {v[:40]!r}', pr, pc, ['127.0.0.1'], fixe=True)

    # Variantes JSON de ServerBundle (acceptées ou non : renewed).
    sb = json.loads((dc / 'server-bundle.json').read_text())
    st = json.dumps(sb)
    for i, v in enumerate([
        st, json.dumps(dict(sb, inconnu=1)), st[:-1] + ', "sans": ["127.0.0.1"]}', st[:-1] + ', "version": 1}',
        json.dumps(dict(sb, profile=2.0)), json.dumps(dict(sb, profile=-2)), json.dumps(dict(sb, not_after=str(sb['not_after']))),
        json.dumps(dict(sb, sans='127.0.0.1')), json.dumps(dict(sb, sans=[1])), json.dumps(list(sb.values())),
        json.dumps({k: v for k, v in sb.items() if k != 'issued_at'}), json.dumps(dict(sb, issued_at=None)),
        json.dumps(dict(sb, issued_at=18446744073709551615)), json.dumps(dict(sb, version=2)),
        json.dumps(dict(sb, ca_fingerprint_sha256=sb['ca_fingerprint_sha256'].lower())),
        json.dumps(dict(sb, sans=['127.0.0.1 '])), json.dumps(dict(sb, not_after=sb['not_after'] + 1)),
        st.replace('"issued_at": ', '"issued_at": -0, "x": ') if False else st.replace(f'"issued_at": {sb["issued_at"]}', '"issued_at": -0'),
        st + 'x', '',
    ]):
        pr, pc = P.dirs(f'ServerBundle {i}')
        shutil.copytree(dc, pr)
        shutil.copytree(dc, pc)
        deux(lambda d: (d / 'server-bundle.json').write_text(v), pr, pc)
        P.ensure(f'ServerBundle variante {i} {v[:40]!r}', pr, pc, ['127.0.0.1'], fixe=True)

    # Certificat serveur d'une autre AC (empreinte recopiée), clé échangée, ancien profil.
    or_, oc = P.dirs('autre AC')
    P.ensure('autre AC (création)', or_, oc, ['127.0.0.1'])
    for nom, prep in [
        ('certificat d\'une autre AC', lambda d, o: (d / 'server-bundle.json').write_text(json.dumps(
            dict(json.loads((o / 'server-bundle.json').read_text()),
                 ca_fingerprint_sha256=json.loads((d / 'server-bundle.json').read_text())['ca_fingerprint_sha256'])))),
        ('clé échangée', lambda d, o: (d / 'server-bundle.json').write_text(json.dumps(
            dict(json.loads((d / 'server-bundle.json').read_text()), key_pem=key_pem(ec.generate_private_key(ec.SECP256R1())))))),
        ('ancien profil', lambda d, o: (d / 'server-bundle.json').write_text(json.dumps(
            dict(json.loads((d / 'server-bundle.json').read_text()), profile=1)))),
    ]:
        pr, pc = P.dirs(nom)
        shutil.copytree(dc, pr)
        shutil.copytree(dc, pc)
        prep(pr, oc)
        prep(pc, oc)
        P.ensure(nom, pr, pc, ['127.0.0.1'], fixe=True, attendu=True)

    # Ancienne disposition (ca.pem + ca.key), reprise ou refusée.
    ck, ca = make_ca()
    for nom, prep in [
        ('ancienne disposition', lambda d: (d.mkdir(parents=True), (d / 'ca.pem').write_text(cert_pem(ca)),
                                            (d / 'ca.key').write_text(key_pem(ck)), (d / 'server.json').write_text('{}'),
                                            (d / 'server.pem').write_text('x'))),
        ('ancienne disposition, clé fausse', lambda d: (d.mkdir(parents=True), (d / 'ca.pem').write_text(cert_pem(ca)),
                                                        (d / 'ca.key').write_text(key_pem(ec.generate_private_key(ec.SECP256R1()))))),
        ('ca.key sans ca.pem', lambda d: (d.mkdir(parents=True), (d / 'ca.key').write_text(key_pem(ck)))),
        ('ca.key non UTF-8', lambda d: (d.mkdir(parents=True), (d / 'ca.pem').write_text(cert_pem(ca)),
                                       (d / 'ca.key').write_bytes(b'\xfe'))),
        ('dossier qui est un fichier', lambda d: (d.parent.mkdir(parents=True, exist_ok=True), d.write_text('x'))),
        ('dossier imbriqué', lambda d: None),
    ]:
        pr, pc = P.dirs(nom)
        deux(prep, pr, pc)
        if nom == 'dossier imbriqué':
            pr, pc = pr / 'a' / 'b', pc / 'a' / 'b'
        P.ensure(nom, pr, pc, ['127.0.0.1'], fixe=nom.startswith('ancienne'))

    # Matériel du banc et AC d'autres types (P-384, Ed25519, RSA), avec ou sans SKI, noms
    # distinctifs à plusieurs attributs ; AC refusées.
    multi = x509.Name([x509.NameAttribute(NameOID.COUNTRY_NAME, 'FR'), x509.NameAttribute(NameOID.ORGANIZATION_NAME, 'Mille'),
                       x509.NameAttribute(NameOID.ORGANIZATIONAL_UNIT_NAME, 'a'),
                       x509.NameAttribute(NameOID.ORGANIZATIONAL_UNIT_NAME, 'b'),
                       x509.NameAttribute(NameOID.COMMON_NAME, 'AC é')])
    multi_rdn = x509.Name([x509.RelativeDistinguishedName([x509.NameAttribute(NameOID.COMMON_NAME, 'x'),
                                                           x509.NameAttribute(NameOID.ORGANIZATION_NAME, 'y')])])
    printable = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'AC', _type=x509.name._ASN1Type.PrintableString)])
    ac = [
        ('AC P-256 (openssl)', dict()),
        ('AC P-384', dict(key=ec.generate_private_key(ec.SECP384R1()))),
        ('AC Ed25519', dict(key=ed25519.Ed25519PrivateKey.generate())),
        ('AC RSA 2048', dict(key=rsa.generate_private_key(65537, 2048))),
        ('AC RSA 1024', dict(key=rsa.generate_private_key(65537, 1024))),
        ('AC P-521', dict(key=ec.generate_private_key(ec.SECP521R1()))),
        ('AC sans SKI', dict(ski=False)),
        ('AC à plusieurs attributs', dict(name=multi)),
        ('AC à RDN multiple', dict(name=multi_rdn)),
        ('AC PrintableString', dict(name=printable)),
        ('AC sans BasicConstraints', dict(bc=False)),
        ('AC CA:FALSE', dict(ca_true=False)),
    ]
    for nom, kw in ac:
        k, c = make_ca(**kw)
        for srv in (False, True):
            pr, pc = P.dirs(nom)
            s = make_server(k, c, ['127.0.0.1'], 60) if srv else None
            deux(lambda d: write_bundles(d, k, c, s), pr, pc)
            P.ensure(nom + (' + certificat' if srv else ''), pr, pc, ['127.0.0.1'], fixe=True)
    # Auto-signature fausse.
    k, c = make_ca()
    der = bytearray(c.public_bytes(serialization.Encoding.DER))
    der[-5] ^= 1
    bad = '-----BEGIN CERTIFICATE-----\n' + base64.encodebytes(bytes(der)).decode() + '-----END CERTIFICATE-----\n'
    pr, pc = P.dirs('signature fausse')
    deux(lambda d: (write_bundles(d, k, c), (d / 'ca-bundle.json').write_text(json.dumps(
        {'version': 1, 'ca_cert_pem': bad, 'ca_key_pem': key_pem(k), 'created_at': 0}))), pr, pc)
    P.ensure('auto-signature fausse', pr, pc, ['127.0.0.1'], fixe=True)
    # DER altéré (illisible : seul le préfixe du message est comparé, voir docs/hub-c/suivi.md).
    pr, pc = P.dirs('DER altéré')
    bad = '-----BEGIN CERTIFICATE-----\n' + base64.encodebytes(bytes(der[:100])).decode() + '-----END CERTIFICATE-----\n'
    deux(lambda d: (write_bundles(d, k, c), (d / 'ca-bundle.json').write_text(json.dumps(
        {'version': 1, 'ca_cert_pem': bad, 'ca_key_pem': key_pem(k), 'created_at': 0}))), pr, pc)
    a = P.r.call({'cmd': 'ensure', 'dir': str(pr), 'sans': ['127.0.0.1']})
    b = P.c.call({'cmd': 'ensure', 'dir': str(pc), 'sans': ['127.0.0.1']})
    pref = lambda e: e.split(' : Parsing')[0].split(' : certificat X.509')[0].replace(str(pr), '').replace(str(pc), '')
    egal('DER altéré : préfixe du refus', pref(a['err']), pref(b['err']))

    # Échéance : plus de 30 jours (repris) ou moins (réémis).
    k, c = make_ca()
    for days, att in ((31, False), (29, True), (400, False)):
        pr, pc = P.dirs(f'échéance {days}')
        s = make_server(k, c, ['127.0.0.1'], days)
        deux(lambda d: write_bundles(d, k, c, s), pr, pc)
        P.ensure(f'échéance à {days} jours', pr, pc, ['127.0.0.1'], fixe=True, attendu=att)
    # not_after de la méta différent de celui du certificat.
    pr, pc = P.dirs('échéance différente')
    s = make_server(k, c, ['127.0.0.1'], 60)
    deux(lambda d: write_bundles(d, k, c, (s[0], s[1], s[2] + 1)), pr, pc)
    P.ensure('échéance de la méta différente', pr, pc, ['127.0.0.1'], fixe=True, attendu=True)

    # Adresses IP (core::net::parser).
    ips = ['127.0.0.1', '0.0.0.0', '255.255.255.255', '256.0.0.1', '01.2.3.4', '1.2.3', '1.2.3.4.5', '1.2.3.04',
           '0.0.0.00', ' 1.2.3.4', '1.2.3.4 ', '', '::', '::1', '1::', '1:2:3:4:5:6:7:8', '1:2:3:4:5:6:7::',
           '::1:2:3:4:5:6:7', '1:2:3:4:5:6:7:8:9', '::ffff:1.2.3.4', '::ffff:1.2.3.04', '1:2:3:4:5:6:1.2.3.4',
           '1:2:3:4:5:6:7:1.2.3.4', 'fe80::1%eth0', '[::1]', 'FFFF::', '00000::1', '0000::1', '1:::2', ':1::',
           '::1.2.3.4', '1::2::3', '12345::', 'g::1', '1.2.3.4:80', '+1.2.3.4', '0x7f.0.0.1', '1.2.3.4/32',
           '::0:0:0:0:0:0:0', '0:0:0:0:0:0:0::', 'a:b:c:d:e:f:1.2.3.4', '::1.2.3.4.5', '1.2.3.4::']
    k, c = make_ca()
    for ip in ips:
        pr, pc = P.dirs(f'ip {ip}')
        deux(lambda d: write_bundles(d, k, c), pr, pc)
        P.ensure(f'adresse {ip!r}', pr, pc, [ip], fixe=True)
    pr, pc = P.dirs('aucune adresse')
    deux(lambda d: write_bundles(d, k, c), pr, pc)
    P.ensure('aucune adresse', pr, pc, [], fixe=True)
    P.ensure('aucune adresse (relance)', pr, pc, [], fixe=True)
    pr, pc = P.dirs('plusieurs adresses')
    deux(lambda d: write_bundles(d, k, c), pr, pc)
    P.ensure('plusieurs adresses, une refusée', pr, pc, ['127.0.0.1', 'x', 'y'], fixe=True)

    # public_info.
    for nom, prep in [
        ('public : dossier absent', lambda d: None),
        ('public : ca.pem seul', lambda d: (d.mkdir(parents=True), (d / 'ca.pem').write_text(cert_pem(c)))),
        ('public : ca.pem illisible', lambda d: (d.mkdir(parents=True), (d / 'ca.pem').write_text('x'))),
        ('public : lot serveur altéré', lambda d: (write_bundles(d, k, c, make_server(k, c, ['127.0.0.1'], 60)),
                                                   (d / 'server-bundle.json').write_text('{}'))),
        ('public : complet', lambda d: write_bundles(d, k, c, srv_fix)),
        ('public : ca.pem non PEM mais lu', lambda d: (d.mkdir(parents=True), (d / 'ca.pem').write_text(
            '-----BEGIN X-----\nQUJD\n-----END X-----\n'))),
    ]:
        srv_fix = make_server(k, c, ['127.0.0.1', '::1'], 60)
        pr, pc = P.dirs(nom)
        deux(prep, pr, pc)
        P.public(nom, pr, pc)


# ------------------------------------------------------------------ corpus


def corpus_cles(P, rng):
    keys = []
    for _ in range(3):
        keys.append(P.r.call({'cmd': 'keypair'})['pem'])
    gens = [ec.generate_private_key(ec.SECP256R1()), ec.generate_private_key(ec.SECP384R1()),
            ec.generate_private_key(ec.SECP521R1()), ec.generate_private_key(ec.SECP256K1()),
            ed25519.Ed25519PrivateKey.generate(), ed448.Ed448PrivateKey.generate(),
            rsa.generate_private_key(65537, 1024), rsa.generate_private_key(65537, 2048),
            rsa.generate_private_key(3, 2048), rsa.generate_private_key(65537, 3072),
            rsa.generate_private_key(65537, 4096)]
    for g in gens:
        keys.append(key_pem(g))
        try:
            keys.append(g.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.TraditionalOpenSSL,
                                        serialization.NoEncryption()).decode())
        except Exception:
            pass
    # openssl en ligne de commande (forme du banc)
    with tempfile.TemporaryDirectory() as t:
        for args in (['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256'], ['-algorithm', 'ED25519'],
                     ['-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-384', '-pkeyopt', 'ec_param_enc:explicit']):
            p = Path(t) / 'k.pem'
            subprocess.run(['openssl', 'genpkey', *args, '-out', str(p)], check=True, capture_output=True)
            keys.append(p.read_text())
    base = list(keys)
    # altérations du DER : octet changé, tronqué, octets ajoutés, longueur changée
    for k in base:
        der = pem_der(k)
        tag = k.split('\n')[0][11:-5]
        for _ in range(25):
            d = bytearray(der)
            op = rng.randrange(5)
            if op == 0:
                d[rng.randrange(len(d))] ^= 1 << rng.randrange(8)
            elif op == 1:
                d = d[:rng.randrange(len(d))]
            elif op == 2:
                d += bytes([rng.randrange(256)])
            elif op == 3 and len(d) > 8:
                i = rng.randrange(min(len(d), 40))
                d[i] = rng.randrange(256)
            else:
                d = d[:rng.randrange(len(d))] + d[rng.randrange(len(d)):]
            keys.append(f'-----BEGIN {tag}-----\n' + base64.encodebytes(bytes(d)).decode() + f'-----END {tag}-----\n')
    keys += ['', 'x', '-----BEGIN PRIVATE KEY-----\n-----END PRIVATE KEY-----\n']
    for i, k in enumerate(keys):
        egal(f'clé {i} {k[:30]!r}', P.r.call({'cmd': 'key', 'pem': k}), P.c.call({'cmd': 'key', 'pem': k}))


def corpus_pem(P, rng, n):
    alpha = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'
    morceaux = ['-----BEGIN ', '-----END ', '-----', 'CERTIFICATE', '-', '\n', '\r\n', '\n\n', '\r\n\r\n', ' ', '\t',
                '=', '==', 'Proc-Type: 4,ENCRYPTED', 'X', ':', ' ', ' ', '　', 'é', '\x0b', '\x0c',
                'QUJD', 'QUI=', 'QQ==', 'QUJ', 'Q', 'QR==', 'QUK=', '*', '\u0000']
    for i in range(n):
        if rng.random() < 0.5:
            body = ''.join(rng.choice(alpha) for _ in range(rng.randrange(0, 40)))
            if rng.random() < 0.3:
                body += '=' * rng.randrange(4)
            if rng.random() < 0.3:
                pos = rng.randrange(len(body) + 1)
                body = body[:pos] + rng.choice(morceaux) + body[pos:]
            tag = rng.choice(['A', 'CERTIFICATE', '', 'A B', 'é'])
            tag2 = tag if rng.random() < 0.85 else rng.choice(['B', '', 'A '])
            hdr = rng.choice(['', 'K: v\n\n', 'K: v\r\n\r\n', 'Kv\n\n', 'a: b\nc\n\n', '\n\n', 'x:y\r\n\n'])
            s = f'{rng.choice(["", "x", "-----"])}-----BEGIN {tag}-----{rng.choice(["", " ", chr(10), chr(13) + chr(10), chr(9)])}' \
                f'{hdr}{body}{rng.choice(["", chr(10)])}-----END {tag2}-----{rng.choice(["", chr(10), "x"])}'
        else:
            s = ''.join(rng.choice(morceaux + list(alpha[:8])) for _ in range(rng.randrange(0, 30)))
        egal(f'pem {i} {s!r}', P.r.call({'cmd': 'fingerprint', 'pem': s}), P.c.call({'cmd': 'fingerprint', 'pem': s}))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=20000)
    ap.add_argument('--graine', type=int, default=2026)
    ap.add_argument('--tmp', default=os.environ.get('TMPDIR', '/tmp'))
    a = ap.parse_args()
    rng = random.Random(a.graine)
    root = Path(tempfile.mkdtemp(prefix='hubc-tls-', dir=a.tmp))
    P = Paire(Side(a.oracle), Side(a.c), root)
    try:
        t0 = time.time()
        scenarios(P)
        print(f'scénarios : {NB["cas"]} comparaisons ({time.time() - t0:.1f} s)')
        n0 = NB['cas']
        corpus_cles(P, rng)
        print(f'clés : {NB["cas"] - n0} comparaisons')
        n0 = NB['cas']
        corpus_pem(P, rng, a.n)
        print(f'PEM : {NB["cas"] - n0} comparaisons')
    finally:
        P.r.close()
        P.c.close()
        shutil.rmtree(root, ignore_errors=True)
    print(f'{NB["cas"]} comparaisons, {len(ECARTS)} écart(s)')
    sys.exit(1 if ECARTS else 0)


if __name__ == '__main__':
    main()
