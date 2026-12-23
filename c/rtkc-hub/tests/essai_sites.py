# SPDX-License-Identifier: AGPL-3.0-or-later
"""Trois sites simulés, sans ouverture de réseau. Chaque commande redémarre le processus."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

OUTIL = Path(sys.argv[1]).resolve()


def point(nom):
    return ';'.join(['STR', nom, 'point', 'RTCM 3.3', '1077(1)', '2', 'GPS', 'TEST', 'FRA',
                     '46.0', '2.0', '0', '0', 'essai', 'none', 'B', 'N', '', ''])


def appel(dossier, site, origine, commande, code=0, evenement=None, ttl=300):
    data = json.dumps(evenement).encode() if not isinstance(evenement, bytes) else evenement
    p = subprocess.run([OUTIL, dossier, site, origine, str(ttl), commande],
                       input=data, capture_output=True, timeout=5)
    assert p.returncode == code and not p.stderr, (commande, p.returncode, p.stderr[:200])
    if code != 0:
        assert not p.stdout
    return p.stdout.decode()


def scenario(racine):
    date = int(time.time())
    def evt(seq, points, t='delta', age=0, origine='NORD'):
        return dict(origine=origine, sequence=seq, collecte=date - age, type=t, points=points)

    premier = evt(1, {'A': point('A')}, 'photo')
    second = evt(2, {'B': point('B')})
    troisieme = evt(3, {'A': None})
    reprise = evt(3, {'B': point('B')}, 'photo')
    fin = 'ENDSOURCETABLE\n'
    for site in ('EST', 'OUEST'):
        d = racine / site
        d.mkdir(mode=0o700)

        def faire(cmd, code=0, obj=None):
            return appel(d, site, 'NORD', cmd, code, obj)

        faire('table', 3)
        faire('recevoir', 0, premier)
        # Un producteur qui ne termine pas son entrée ne doit pas geler les retraits.
        with subprocess.Popen([OUTIL, d, site, 'NORD', '120', 'recevoir'],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as en_cours:
            en_cours.stdin.write(b'{')
            en_cours.stdin.flush()
            try:
                time.sleep(0.1)
                assert en_cours.poll() is None
                faire('retirer')
                faire('table', 4)
                faire('autoriser')
            finally:
                en_cours.communicate(timeout=5)
            assert en_cours.returncode == 1
        ancien = (d / 'etat.json').read_bytes()
        faire('recevoir', 2, premier)
        assert ancien == (d / 'etat.json').read_bytes()
        assert faire('table') == point('A') + '\n' + fin
        if site == 'EST':
            faire('recevoir', 0, second)
            assert faire('table') == point('A') + '\n' + point('B') + '\n' + fin
            faire('recevoir', 0, troisieme)
        else:
            faire('recevoir', 3, troisieme)
            assert json.loads(faire('statut'))['manque'] == 3
            faire('table', 3)
            faire('recevoir', 2, second)
            faire('table', 3)
            faire('recevoir', 0, reprise)
        assert faire('table') == point('B') + '\n' + fin
        assert 'STR;' not in faire('statut')
        faire('recevoir', 2, premier)
        faire('retirer')
        faire('table', 4)
        faire('recevoir', 0, evt(4, {'C': point('C')}))
        faire('table', 4)
        faire('autoriser')
        assert faire('table') == point('B') + '\n' + point('C') + '\n' + fin
        ref = (d / 'etat.json').read_bytes()
        for e in [evt(5, {}, origine=site), evt(5, {}, age=1000), evt(5, {}, age=-1000),
                  evt(5, {'../A': None}), evt(5, {'VBS': None}), evt(5, {'..': None}),
                  json.dumps(evt(5, {})).replace('"points": {}', '"points": {}, "points": {}').encode(),
                  evt(5, {'A': point('B')}), evt(5, {'A': 'STR;invalide'}),
                  evt(5, {'A': point('A') + '\n' + point('C')}),
                  evt(5, {'VBS': point('VBS')}), evt(5, {'C': None}, 'photo'),
                  b'{"a":1,"a":2}', b'{"sequence":']:
            faire('recevoir', 1, e)
            assert (d / 'etat.json').read_bytes() == ref
        appel(d, site, site, 'table', 1)
        appel(d, site, 'AUTRE', 'table', 1)
        faire('recevoir', 0, evt(5, {}, 'photo'))
        assert faire('table') == fin
        for invalide in [dict(sequence=0), dict(sequence=0, collecte=0), dict(collecte=0),
                         dict(manque=4), dict(inattendu=True)]:
            casse = dict(json.loads(ref), **invalide)
            (d / 'etat.json').write_text(json.dumps(casse))
            faire('table', 1)
            faire('autoriser', 1)
            assert json.loads((d / 'etat.json').read_text()) == casse
        (d / 'etat.json').write_bytes(b'{')
        faire('table', 1)
        faire('recevoir', 1, premier)

    d = racine / 'trous'
    d.mkdir(mode=0o700)
    appel(d, 'EST', 'NORD', 'recevoir', 0, premier)
    for seq in (3, 5):
        appel(d, 'EST', 'NORD', 'recevoir', 3, evt(seq, {}))
    appel(d, 'EST', 'NORD', 'recevoir', 2, evt(4, {}, 'photo'))
    appel(d, 'EST', 'NORD', 'retirer')
    appel(d, 'EST', 'NORD', 'autoriser')
    appel(d, 'EST', 'NORD', 'table', 3)
    appel(d, 'EST', 'NORD', 'recevoir', 0, evt(5, {}, 'photo'))
    assert appel(d, 'EST', 'NORD', 'table') == fin

    d = racine / 'peremption'
    d.mkdir(mode=0o700)
    appel(d, 'EST', 'NORD', 'recevoir', 0, evt(1, {}, 'photo', age=90))
    appel(d, 'EST', 'NORD', 'table', 3, ttl=60)
    appel(d, 'EST', 'NORD', 'recevoir', 3, evt(2, {'B': point('B')}), ttl=60)
    appel(d, 'EST', 'NORD', 'recevoir', 0, evt(2, {'B': point('B')}, 'photo'), ttl=60)
    assert appel(d, 'EST', 'NORD', 'table', ttl=60) == point('B') + '\n' + fin


AVANCE_MAX_S = 2


def avance(racine):
    """Horloge de l'origine en avance : admise jusqu'à AVANCE_MAX_S, refusée une seconde plus loin.

    L'outil lit l'heure après l'essai. Un passage n'est retenu que si la seconde n'a pas changé
    entre-temps, sinon il est rejoué dans un dossier neuf.
    """
    for tentative in range(50):
        d = racine / f'avance-{tentative}'
        d.mkdir(mode=0o700)

        def lancer(commande, evenement=None, ttl=300):
            p = subprocess.run([OUTIL, d, 'EST', 'NORD', str(ttl), commande],
                               input=json.dumps(evenement).encode(), capture_output=True, timeout=5)
            assert not p.stderr, p.stderr[:200]
            return p.returncode, p.stdout.decode()

        def evt(seq, decalage, points, t='photo'):
            return dict(origine='NORD', sequence=seq, collecte=date + decalage, type=t, points=points)

        while time.time() % 1 > 0.2:
            time.sleep(0.01)
        date = int(time.time())
        # Bord refusé, en premier : état encore vide, rien n'est écrit, la lacune n'est pas notée.
        trop = lancer('recevoir', evt(1, AVANCE_MAX_S + 1, {'A': point('A')}))
        vide = lancer('table')
        # Bord admis : la table est servie tout de suite, l'âge affiché vaut zéro.
        juste = lancer('recevoir', evt(1, AVANCE_MAX_S, {'A': point('A')}))
        table = lancer('table')
        statut = lancer('statut')
        # La tolérance ne s'ajoute pas du côté des dates anciennes.
        delta_trop = lancer('recevoir', evt(2, AVANCE_MAX_S + 1, {'B': point('B')}, 'delta'))
        table_ttl = lancer('table', ttl=1)
        if int(time.time()) != date:
            continue
        assert trop == (1, '') and vide == (3, ''), (trop, vide)
        assert juste == (0, ''), juste
        assert table == (0, point('A') + '\nENDSOURCETABLE\n'), table
        etat = json.loads(statut[1])
        assert statut[0] == 0 and etat['age'] == 0 and etat['manque'] == 0 and etat['sequence'] == 1, statut
        assert delta_trop == (1, ''), delta_trop
        assert json.loads(lancer('statut')[1])['manque'] == 0
        assert table_ttl == (0, point('A') + '\nENDSOURCETABLE\n'), table_ttl
        # Une origine à l'heure : le delta suivant porte une date au moins égale et passe.
        assert lancer('recevoir', evt(2, AVANCE_MAX_S, {'B': point('B')}, 'delta')) == (0, '')
        # Bord ancien inchangé : âge égal à la durée admis, une seconde de plus refusé.
        d2 = racine / f'age-{tentative}'
        d2.mkdir(mode=0o700)
        d = d2
        date = int(time.time())
        vieux = lancer('recevoir', evt(1, -61, {}), ttl=60)
        limite = lancer('recevoir', evt(1, -60, {}), ttl=60)
        if int(time.time()) != date:
            continue
        assert vieux == (1, '') and limite == (0, ''), (vieux, limite)
        return
    raise AssertionError('horloge instable, bords non vérifiés')


with tempfile.TemporaryDirectory() as dossier:
    scenario(Path(dossier))
    avance(Path(dossier))
print('mh-sites — trois sites, perte, reprise, retraits, rejoués, péremption, refus '
      'et avance d\'horloge aux deux bords vérifiés')
