#!/usr/bin/env python3
"""Essais de sécurité de la lecture du corps des requêtes par le hub C (audit de décembre 2026).

Lance le hub C seul sur une copie de la base modèle du banc (boucle locale), puis joue les
attaques H-01 à H-03 de docs/securite/audit-hub-c-2026-12.md et mesure la mémoire et le temps de
calcul du hub :

  H-01  limite du corps : un Content-Length à zéros de tête ou en liste ne fait plus garder en
        mémoire ce qui suit ;
  H-02  dépôt volumineux sans jeton : refusé avant la lecture du corps, rien n'est gardé ;
  H-03  corps « en morceaux » : décodé au fil de l'eau (coût proportionnel à la taille).

Avant la correction, neuf des treize vérifications échouent (pas de réponse et corps gardé en
mémoire, « 100 Continue » envoyé à un inconnu, dizaines de secondes de calcul). Le banc doit être prêt (« banc.py preparer », ou « make banc »).

  essai_corps.py [--c build/mh-backoffice]

Avec un programme compilé sous assainisseurs (nom en « -san »), la mémoire n'est pas jugée (ASan
garde un moment ce qui est libéré) : seuls les réponses, le temps de calcul et l'absence de rapport
ASan ou UBSan le sont.

Code de sortie : 0 si tout passe, 1 sinon. Aucun secret n'est écrit : le mot de passe d'essai vient
du dossier du banc.
"""
import argparse
import json
import os
import shutil
import socket
import sys
import time
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

MIO = 1024 * 1024
echecs = []
passes = 0
SANS_MEMOIRE = False


def peu(delta):
    """La mémoire du hub n'a pas grossi (moins de 8 Mio), si elle est jugée."""
    return SANS_MEMOIRE or delta < 8


def verifier(nom, ok, detail):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom} : {detail}")
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def rss_mio(pid):
    for ligne in Path(f'/proc/{pid}/status').read_text().splitlines():
        if ligne.startswith('VmRSS'):
            return int(ligne.split()[1]) / 1024
    return 0.0


def cpu_s(pid):
    f = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
    return (int(f[11]) + int(f[12])) / os.sysconf('SC_CLK_TCK')


def connecter(port, delai=10):
    s = socket.create_connection(('127.0.0.1', port))
    s.settimeout(delai)
    return s


def lire_reponse(s, delai=10):
    """Première réponse complète (tête et corps selon content-length), ou ce qui est arrivé."""
    s.settimeout(delai)
    rep = b''
    try:
        while b'\r\n\r\n' not in rep:
            x = s.recv(65536)
            if not x:
                return rep
            rep += x
        tete, _, corps = rep.partition(b'\r\n\r\n')
        n = 0
        for ligne in tete.split(b'\r\n')[1:]:
            if ligne.lower().startswith(b'content-length:'):
                n = int(ligne.split(b':')[1])
        while len(corps) < n:
            x = s.recv(65536)
            if not x:
                break
            corps += x
        return tete + b'\r\n\r\n' + corps
    except OSError:
        return rep


def statut(rep):
    try:
        return int(rep.split(b' ', 2)[1])
    except (IndexError, ValueError):
        return 0


def envoyer(s, octets):
    """Envoie tout ; rend le nombre d'octets partis avant une coupure éventuelle."""
    try:
        s.sendall(octets)
        return len(octets)
    except OSError:
        return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice'))
    args = ap.parse_args()
    global SANS_MEMOIRE
    SANS_MEMOIRE = Path(args.c).name.endswith('-san')
    st = banc.etat()
    racine = banc.BANC_DIR / 'essai-corps'
    if racine.exists():
        shutil.rmtree(racine)
    racine.mkdir(parents=True)
    db = 'essai_corps'
    banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
    port = banc.port_libre()
    hub = banc.Hub('c', Path(args.c).resolve(), banc.env_hub(st, db, port, racine), port, racine)
    code = 1
    try:
        hub.attendre()
        pid = hub.p.pid
        essais(port, pid, st['admin_password'])
        code = 1 if echecs else 0
    finally:
        rc = hub.arreter()
        journal = (racine / 'c.log').read_text(errors='replace')
        propre = rc == 0 and 'ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal
        verifier('arrêt propre du hub', propre, f'code {rc}, journal sans rapport d\'assainisseur')
        if not propre:
            code = 1
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    print(f'essai_corps : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


def essais(port, pid, mdp):
    tete = 'Host: 127.0.0.1\r\n'
    bloc = b'a' * MIO

    print('H-01 : limite du corps, écritures inhabituelles de Content-Length')
    for nom, cl, attendu in (('zéros de tête (1 Gio annoncé)', '0000000000000000000001073741824', 413),
                             ('zéros de tête sur /health', '00000000000000000000000000000999999999', 413),
                             ('liste « n, n »', '1073741824, 1073741824', 400)):
        chemin = '/health' if 'health' in nom else '/api/v1/auth/login'
        methode = 'GET' if 'health' in nom else 'POST'
        avant = rss_mio(pid)
        s = connecter(port)
        s.sendall(f'{methode} {chemin} HTTP/1.1\r\n{tete}Content-Type: application/json\r\n'
                  f'Content-Length: {cl}\r\n\r\n'.encode())
        rep = lire_reponse(s, 3)
        partis = 0
        for _ in range(32):
            n = envoyer(s, bloc)
            if not n:
                break
            partis += n
        time.sleep(0.3)
        delta = rss_mio(pid) - avant
        s.close()
        verifier(nom, statut(rep) == attendu and peu(delta),
                 f'réponse {statut(rep)} (attendu {attendu}) dès la tête ; {partis // MIO} Mio envoyés ensuite, '
                 f'mémoire du hub {delta:+.1f} Mio')

    print('H-02 : dépôt volumineux sans jeton')
    for chemin in ('/api/v1/updates/releases/upload', '/api/v1/receivers/firmwares/upload',
                   '/api/v1/rover/ppk?mountpoint=AAAA'):
        avant = rss_mio(pid)
        s = connecter(port)
        s.sendall(f'POST {chemin} HTTP/1.1\r\n{tete}Content-Length: {30 * MIO}\r\n'
                  f'Expect: 100-continue\r\n\r\n'.encode())
        rep = lire_reponse(s, 3)
        partis = 0
        for _ in range(29):
            n = envoyer(s, bloc)
            if not n:
                break
            partis += n
        time.sleep(0.3)
        delta = rss_mio(pid) - avant
        s.close()
        verifier(f'sans jeton sur {chemin.split("?")[0]}', statut(rep) == 401 and peu(delta),
                 f'réponse {statut(rep)} (attendu 401, sans « 100 Continue ») avant le corps ; '
                 f'{partis // MIO} Mio envoyés ensuite, mémoire du hub {delta:+.1f} Mio')
    # Petit corps déjà reçu en entier avec la tête : refusé, et la connexion reste utilisable.
    s = connecter(port)
    s.sendall(f'POST /api/v1/updates/releases/upload HTTP/1.1\r\n{tete}Content-Length: 5\r\n\r\nabcde'
              f'GET /health HTTP/1.1\r\n{tete}\r\n'.encode())
    r1 = lire_reponse(s, 3)
    r2 = lire_reponse(s, 3)
    s.close()
    verifier('petit dépôt sans jeton puis requête suivante sur la même connexion',
             statut(r1) == 401 and statut(r2) == 200, f'réponses {statut(r1)} puis {statut(r2)} (attendu 401 puis 200)')

    req = urllib.request.Request(f'http://127.0.0.1:{port}/api/v1/auth/login',
                                 data=json.dumps({'username': 'admin', 'password': mdp}).encode(),
                                 headers={'Content-Type': 'application/json'})
    jeton = json.load(urllib.request.urlopen(req, timeout=20))['token']
    auth = f'Authorization: Bearer {jeton}\r\n'

    print('H-02 : dépôt avec un compte (le corps est lu après le contrôle du compte)')
    s = connecter(port)
    s.sendall(f'POST /api/v1/updates/releases/upload HTTP/1.1\r\n{tete}{auth}X-Version: 9.9.9\r\n'
              f'X-Arch: x86_64-gnu\r\nContent-Length: {2 * MIO}\r\nExpect: 100-continue\r\n\r\n'.encode())
    cont = s.recv(64)
    s.sendall(bloc + bloc)
    rep = lire_reponse(s, 20)
    s.close()
    verifier('compte admin : « 100 Continue », corps lu, réponse de la route',
             cont.startswith(b'HTTP/1.1 100 Continue') and statut(rep) == 400 and b'ELF' in rep,
             f'{cont[:21]!r} puis {statut(rep)} (attendu 400 : le corps d\'essai n\'est pas un binaire ELF)')
    # Corps en morceaux coupé octet par octet : le corps reconstitué est bien celui envoyé.
    corps = json.dumps({'username': 'admin', 'password': mdp}).encode()
    morceaux = b''.join(b'%x\r\n%s\r\n' % (len(corps[i:i + 7]), corps[i:i + 7]) for i in range(0, len(corps), 7))
    s = connecter(port)
    s.sendall(f'POST /api/v1/auth/login HTTP/1.1\r\n{tete}Content-Type: application/json\r\n'
              f'Transfer-Encoding: chunked\r\n\r\n'.encode())
    for o in morceaux + b'0\r\n\r\n':
        s.sendall(bytes([o]))
    rep = lire_reponse(s, 20)
    s.close()
    verifier('connexion en morceaux envoyés octet par octet', statut(rep) == 200 and b'"token"' in rep,
             f'réponse {statut(rep)} (attendu 200 avec un jeton)')

    print('H-03 : corps en morceaux, coût du décodage')
    gros = (b'400\r\n' + b'a' * 1024 + b'\r\n') * 1024
    for mio in (16, 64):
        s = connecter(port, 300)
        s.sendall(f'POST /api/v1/updates/releases/upload HTTP/1.1\r\n{tete}{auth}X-Version: 9.9.9\r\n'
                  f'X-Arch: x86_64-gnu\r\nTransfer-Encoding: chunked\r\n\r\n'.encode())
        c0, t0 = cpu_s(pid), time.time()
        for _ in range(mio):
            s.sendall(gros)
        s.sendall(b'0\r\n\r\n')
        rep = lire_reponse(s, 300)
        duree, calcul = time.time() - t0, cpu_s(pid) - c0
        s.close()
        verifier(f'dépôt de {mio} Mio en morceaux de 1 Kio', statut(rep) == 400 and calcul < (10.0 if SANS_MEMOIRE else 2.0),
                 f'réponse {statut(rep)} en {duree:.1f} s, {calcul:.2f} s de calcul du hub (attendu moins de 2 s ; '
                 f'avant la correction : 3,8 s pour 16 Mio, quatre fois plus à chaque doublement)')
    # Remorques sans fin : refusées, sans rien garder.
    avant = rss_mio(pid)
    s = connecter(port)
    s.sendall(f'POST /api/v1/updates/releases/upload HTTP/1.1\r\n{tete}{auth}X-Version: 9.9.9\r\n'
              f'X-Arch: x86_64-gnu\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n'.encode())
    partis = 0
    for _ in range(8):
        n = envoyer(s, b'Remorque: ' + b'x' * (MIO - 12) + b'\r\n')
        if not n:
            break
        partis += n
    rep = lire_reponse(s, 5)
    delta = rss_mio(pid) - avant
    s.close()
    verifier('remorques de plus de 16 Kio', statut(rep) == 400 and peu(delta),
             f'réponse {statut(rep)} (attendu 400), mémoire du hub {delta:+.1f} Mio')


if __name__ == '__main__':
    main()
