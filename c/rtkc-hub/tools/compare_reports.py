#!/usr/bin/env python3
"""Comparaison avec l'oracle Rust (étape 3c) : expurgation des rapports d'erreur
(reports::scrub, scrub_context), empreinte de regroupement (reports::fingerprint) et messages
d'erreur de uuid::Uuid::parse_str, contre src/reports.c.

  python3 -I tools/compare_reports.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 4000]
"""
import argparse
import json
import random
import subprocess
import sys

FRAGMENTS = [
    'st1.AbCdEf123456.secret', 'rv1.x', 'xra1.y', 'Bearer', 'bearer', 'BASIC', 'abc123', 'Authorization:',
    'proxy-authorization:', 'password=hunter2', 'Password:', 'token:', 'api_key=zz', 'mdp=x', 'key=', 'pass:word',
    'https://user:pw@host.example/path?token=abc&x=1&api_key=zz#f', 'http://h/?user=bob', 'ftp://a@b@c/',
    '://@', '?pwd=', '&secret=val ue', '?=x', '&é=1', 'mailto:a@b', '$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47',
    '$GNRMC,1', '$gpgga,1', '$GPGé,1', '$ABCDé, x', '$$$', '$GPGGA', '$GPGGA,', '8.8.8.8', '10.0.0.1', '172.16.5.4',
    '172.32.0.1', '192.168.1.1', '100.64.0.1', '100.128.0.1', '127.0.0.1', '1.2.3.4.5', '256.1.1.1', '01.002.3.4',
    'v1.2.3.4', 'a8.8.8.8', '.8.8.8.8', '8.8.8.8.', '1.2.3', '9999.1.1.1', '+1.2.3.4', '1..2.3', 'é1.2.3.4',
    '"', "'", ',', ';', ' ', '\t', '\n', '\r', ' ', ' ', '\u0085', '\x07', '\x7f', '\u0090', 'é', '😀',
    'x', '42', 'token', '=', ':', 'secretkey=1', 'passwd:abc', 'MotDePasse=x', 'user:pw', 'a=b',
]


def texte(r):
    n = r.randint(0, 12)
    sep = lambda: r.choice(['', ' ', ' ', ',', '; ', '"', '\n', ' ', ''])
    return ''.join(r.choice(FRAGMENTS) + sep() for _ in range(n))


def contexte(r, d=0):
    k = r.random()
    if d > 5 or k < 0.3:
        return r.choice([texte(r), 1, -2.5, 1e300, True, None, 0, 18446744073709551615 if False else 7])
    if k < 0.6:
        return [contexte(r, d + 1) for _ in range(r.choice([0, 1, 3, 60] if d == 0 else [0, 1, 2]))]
    keys = ['a', 'lat', 'LON', 'my_position', 'x_m', 'gga', 'Token', 'secret_token', 'cookie', 'note',
            'url', 'é', 'password', 'pos', 'mypos', 'z', 'b_c', texte(r)[:10]]
    o = {}
    for _ in range(r.choice([0, 1, 3, 8, 60] if d == 0 else [0, 1, 3])):
        o[r.choice(keys) + (str(r.randint(0, 99)) if r.random() < 0.5 else '')] = contexte(r, d + 1)
    return o


def uuid_txt(r):
    base = '%032x' % r.getrandbits(128)
    h = f'{base[:8]}-{base[8:12]}-{base[12:16]}-{base[16:20]}-{base[20:]}'
    c = r.choice([base, h, h.upper(), '{' + h + '}', 'urn:uuid:' + h, 'URN:UUID:' + h, '', 'x', h[:-1], h + 'a',
                  h.replace('-', '', 1), base[:31] + 'g', h[:8] + '-' + h[9:], '{' + h, h + '}', '{' + base + '}',
                  'urn:uuid:' + base, '-' * 36, h.replace('-', ':'), 'é' + h[1:], h[:10] + '-' + h[10:],
                  '{}', 'urn:uuid:', h[:35] + 'é'])
    return c


def run(binary, lines):
    p = subprocess.run([binary], input=("\n".join(lines) + "\n").encode(), capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}\n{p.stderr.decode(errors='replace')[-3000:]}")
    return p.stdout.decode().split("\n")[:-1]


def hx(s):
    return s.encode().hex()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--n', type=int, default=4000)
    ap.add_argument('--graine', type=int, default=3)
    a = ap.parse_args()
    r = random.Random(a.graine)
    lignes = []
    for _ in range(a.n):
        lignes.append('scrub ' + hx(texte(r)))
    for _ in range(a.n // 4):
        lignes.append('scrubctx ' + hx(json.dumps(contexte(r), ensure_ascii=False)))
    for _ in range(a.n // 4):
        lignes.append('fp ' + ' '.join(hx(x) for x in (r.choice(['station', 'rover', 'app']), texte(r)[:20], texte(r)[:10],
                                                        texte(r) + ''.join(r.choice('0123456789#  x') for _ in range(10)))))
    for _ in range(a.n // 4):
        lignes.append('uuid ' + hx(uuid_txt(r)))
    o, c = run(a.oracle, lignes), run(a.c, lignes)
    if len(o) != len(c):
        sys.exit(f'réponses : {len(o)} de l\'oracle, {len(c)} du C')
    ecarts = 0
    for ligne, x, y in zip(lignes, o, c):
        if x != y:
            ecarts += 1
            if ecarts <= 15:
                cmd, arg = ligne.split(' ', 1)
                dec = lambda t: bytes.fromhex(t).decode(errors='replace') if all(ch in '0123456789abcdef' for ch in t) and len(t) % 2 == 0 else t
                print(f'ÉCART {cmd} {dec(arg.split(" ")[0])!r}\n  oracle : {dec(x)!r}\n  C      : {dec(y)!r}')
    print(f'compare_reports : {len(lignes)} cas, {ecarts} écarts')
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
