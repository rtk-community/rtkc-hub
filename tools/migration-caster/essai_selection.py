#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""python3 essai_selection.py DOSSIER_PREPARE [scénario ...]"""

import os
import sys
import time
from pathlib import Path

racine = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(racine / 'tests'))
import service as s

cas = {}


def base(i):
    sock = s.cnx(s.PORT + 3)
    mdp = ('un', 'deux')[i - 1]
    sock.sendall(f'SOURCE mdp-essai-{mdp} /BASE{i}\r\n\r\n'.encode())
    assert s.lire(sock, jusqua=b'\r\n\r\n')[0].startswith(b'ICY 200 OK')
    return sock


def rover(montage='NEAR', lat=48.85, lon=2.35):
    time.sleep(0.1)
    sock = s.cnx(s.PORT + 3)
    gga = s.gga_vbs(lat, lon).decode().strip()
    sock.sendall((f'GET /{montage} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n'
                  f'Ntrip-GGA: {gga}\r\n\r\n').encode())
    assert s.tete(s.lire(sock, jusqua=b'\r\n\r\n')[0]) == 'HTTP/1.1 200 OK'
    time.sleep(0.1)
    return sock


def recoit(r, f, attendu, nom):
    data = s.lire(r, 1 if attendu else 0.35, jusqua=f)[0]
    s.verifie((f in data) == attendu, nom)


def fraicheur(travail, proc):
    with base(1) as a, base(2) as b:
        meta = s.trame(1005, 19)
        fige = s.msm_essai(1077, False)
        with rover() as r:
            a.sendall(meta)
            recoit(r, meta, True, 'données encore inconnues')
        for i in range(7):
            if i:
                time.sleep(5.1)
            a.sendall(meta)
            b.sendall(fige)
        with rover() as r, rover(lat=45.76, lon=4.84) as r2, rover('BASE1') as d, rover('BASE2') as e:
            a.sendall(meta)
            b.sendall(fige)
            recoit(r, meta, True, 'métadonnées en dernier recours')
            recoit(r2, fige, True, 'époque figée en dernier recours')
            recoit(d, meta, True, 'accès direct aux métadonnées')
            recoit(e, fige, True, 'accès direct à la base figée')
        nouveau = s.msm_essai(1077, False, epoch=124456)
        b.sendall(nouveau)
        with rover(lat=45.76, lon=4.84) as r:
            b.sendall(nouveau)
            recoit(r, nouveau, True, 'maintien pendant la reprise')
        for t in (1001, 1004, 1009, 1012, 4072, 1137):
            f = s.msm_essai(t, False) if t == 1137 else s.trame(t, 38)
            a.sendall(f)
            with rover() as r:
                a.sendall(f)
                recoit(r, f, True, f'compatibilité {t}')


cas['fraicheur'] = ('', s.SOURCETABLE, fraicheur)



def parametres(*options):
    lignes = s.SOURCETABLE.splitlines()
    for i, texte in enumerate(options):
        lignes[-1 - i] += texte
    return '\n'.join(lignes) + '\n'


def qualification(travail, proc):
    with base(1) as a, base(2) as b:
        meta = s.trame(1005, 19)
        obs = s.msm_essai(1077, False)
        suite = s.msm_essai(1077, False, epoch=124456)
        a.sendall(meta)
        b.sendall(meta + obs)
        with rover() as r:
            a.sendall(meta)
            recoit(r, meta, True, 'aucune base qualifiée, choix usuel')
        b.sendall(suite)
        with rover() as r:
            b.sendall(suite)
            recoit(r, suite, True, 'préférence à la base qualifiée')
        a.sendall(obs + suite)
        with rover() as r:
            a.sendall(suite)
            recoit(r, suite, True, 'base proche qualifiée à son tour')
        a.sendall(s.trame(1004, 19))
        time.sleep(0.1)
        with rover() as r:
            b.sendall(suite)
            recoit(r, suite, True, 'progression perdue après changement de format')
    with base(1) as a, base(2) as b:
        b.sendall(meta + obs + suite)
        with rover() as r:
            b.sendall(suite)
            recoit(r, suite, True, 'nouvelle connexion, qualification à refaire')


cas['qualification'] = ('', parametres('near-qualify'), qualification)



def limites(travail, proc):
    with base(1) as a, rover(lat=45.76, lon=4.84) as loin, rover() as r, rover('BASE1') as d, rover() as fixe:
        f = s.msm_essai(1077, False)
        a.sendall(f)
        recoit(loin, f, False, 'distance maximale')
        recoit(r, f, True, 'position récente')
        time.sleep(1)
        r.sendall(s.gga_vbs(48.85, 2.35))
        time.sleep(1.35)
        a.sendall(f)
        recoit(r, f, True, 'GGA renouvelée sans mouvement')
        r.sendall(b'$GPGGA,incorrect*00\r\n')
        time.sleep(1.8)
        a.sendall(f)
        recoit(r, f, True, 'poste fixe conservé malgré le délai et la GGA invalide')
        r.sendall(s.gga_vbs(48.85, 2.35))
        time.sleep(0.1)
        a.sendall(f)
        recoit(r, f, True, 'reprise sur GGA valide')
        r.sendall(s.gga_vbs(45.76, 4.84))
        time.sleep(0.1)
        a.sendall(f)
        recoit(r, f, False, 'sortie du rayon malgré hystérésis')
        recoit(d, f, True, 'direct inchangé')
        fin = s.msm_essai(1077, False, epoch=129456)
        a.sendall(fin)
        recoit(fixe, fin, True, 'une seule GGA pendant toute la session')


cas['limites'] = ('', parametres('near-km=30 near-gga=2'), limites)



def reperes(travail, proc):
    with base(1) as a, base(2) as b:
        x = s.msm_essai(1077, False)
        y = s.msm_essai(1097, False)
        with rover() as r, rover('BASE1') as d:
            a.sendall(x)
            b.sendall(y)
            recoit(r, y, True, 'repère compatible avant la distance')
            recoit(d, x, True, 'repère sans effet en accès direct')
        b.close()
        with rover() as r:
            a.sendall(x)
            recoit(r, x, False, 'pas de substitution entre deux repères connus')


def inconnu(travail, proc):
    with base(1) as a, rover() as r:
        f = s.msm_essai(1077, False)
        a.sendall(f)
        recoit(r, f, True, 'repère inconnu, choix géographique maintenu')


etrf = 'near-frame=ETRF2000'
cas['reperes'] = ('', parametres(etrf, etrf, 'near-frame=ITRF2020'), reperes)
cas['inconnu'] = ('', parametres(etrf), inconnu)



def signal(identifiant, epoch, type_msm=1077):
    '''Un satellite, une et une seule cellule MSM7 du signal choisi.'''
    t = s.msm_essai(type_msm, False, epoch=epoch)
    m = int.from_bytes(t[3:-3], 'big')
    decalage = 8 * (len(t) - 6) - 169
    m = (m & ~(0xffffffff << decalage)) | ((1 << (32 - identifiant)) << decalage)
    entete = t[:3] + m.to_bytes(len(t) - 6, 'big')
    return entete + s.crc24q(entete).to_bytes(3, 'big')


def frequences(travail, proc):
    with base(1) as a, base(2) as b:
        l1, l2, l5 = (signal(i, 123456) for i in (2, 8, 22))
        a.sendall(l1 + l5)
        b.sendall(l1)
        with rover() as r:
            a.sendall(l5)
            recoit(r, l5, True, 'profil absent des observations, priorité à la distance')
        b.sendall(l2)
        with rover() as r, rover('BASE1') as d:
            b.sendall(l2)
            a.sendall(l5)
            recoit(r, l2, True, 'préférence au récepteur L1+L2')
            recoit(d, l5, True, 'accès direct multibande intact')
        a.sendall(l2)
        with rover() as r:
            a.sendall(l2)
            recoit(r, l2, True, 'deux bases compatibles, priorité à la distance')


cas['frequences'] = ('', parametres('near-bands=L1+L2'), frequences)


def multiconstellation(travail, proc):
    with base(1) as a, base(2) as b:
        meta = s.trame(1005, 19)
        with rover() as r:
            a.sendall(meta)
            recoit(r, meta, True, 'bandes inconnues des deux côtés, choix habituel')
        g2 = signal(9, 10905456, 1087)
        e5a = signal(24, 123456, 1097)
        b1c = signal(32, 109456, 1127)
        # Identifiant 32 également valable en GPS, mais sur une autre bande.
        b.sendall(g2 + e5a + signal(32, 123456))
        with rover() as r:
            a.sendall(meta)
            recoit(r, meta, True, 'profil incomplet malgré le même numéro de signal')
        b.sendall(b1c)
        with rover() as r:
            b.sendall(b1c)
            recoit(r, b1c, True, 'GLONASS G2, Galileo E5a et BeiDou B1C')


cas['constellations'] = ('', parametres('near-bands=G2+E5a+B1C'), multiconstellation)


def profil_invalide(travail, proc):
    with base(1) as a, base(2) as b:
        l1 = signal(2, 123456)
        b.sendall(l1)
        with rover() as r:
            f = signal(8, 123456)
            a.sendall(f)
            recoit(r, f, True, 'une bande inconnue désactive toute la préférence')


cas['profil-invalide'] = ('', parametres('near-bands=L1+inconnue'), profil_invalide)


def expiration(travail, proc):
    with base(1) as a, base(2) as b:
        meta = s.trame(1005, 19)
        l1 = signal(2, 123456)
        b.sendall(l1 + signal(8, 123456))
        a.sendall(l1)
        with rover() as r:
            b.sendall(l1)
            recoit(r, l1, True, 'profil complet avant expiration')
        # La base proche alterne observations lentes et métadonnées. Sur
        # l’autre base, seule L1 reste active, sans renouveler L2.
        for i in range(1, 8):
            time.sleep(4.5)
            suite = signal(2, 123456 + i * 4500)
            a.sendall(meta + (suite if i % 4 == 0 else b''))
            b.sendall(suite)
        with rover() as r:
            a.sendall(suite)
            recoit(r, suite, True, 'L2 expirée, retour à la base lente et mixte')


cas['expiration'] = ('', parametres('near-bands=L1+L2'), expiration)


def main():
    caster = os.environ.get('CASTER_TESTE', str(racine / 'build/test/caster'))
    for nom in sys.argv[2:] or cas:
        options, table, scenario = cas[nom]
        fichiers = [('caster.yaml', s.config_filtre(options)), ('sourcetable.dat', table),
                    ('source.auth', s.AUTH)]
        s.executer(caster, [], nom, fichiers, s.PORT + 3, scenario, [])
        print(nom, s.nb, s.echecs, flush=True)
    sys.exit(bool(s.echecs))


if __name__ == '__main__':
    main()
