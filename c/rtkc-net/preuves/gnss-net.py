#!/usr/bin/env python3
"""mnet-gnss-net (C) comparé au vrai `gnss-net` du hub (crates/hub/src/bin/gnss_net.rs).

Réseaux tirés par `gnss-sim network` (triangle, maillages, GERC, 1 Hz, sauts, ionosphère forte),
puis des variantes de fichiers (ANTEX pour toutes les bases ou une partie, base en double, base
absente des coordonnées, en-tête sans nom, coordonnées absentes avec --approx, UTF-8 invalide,
RINEX illisible), et des fichiers de vérité abîmés de toutes les façons (troncatures, valeurs de
tout type à la place de chaque champ, champs retirés, doublés, inconnus, structures en tableaux,
échappements, UTF-8 invalide, imbrication profonde : messages de serde_json). Chaque cas lance les deux programmes avec les mêmes options, chacun dans sa copie
du dossier, et compare : code de sortie, sortie standard (bilan JSON au caractère près), sortie
d'erreur (résumé), fichier --json, fichier --corrections (octet pour octet). Seuls sont masqués le
coût du calcul (temps) et la mémoire lue dans /proc : les valeurs de « cost » dans le JSON et la
ligne « coût : » du résumé.

    python3 -I preuves/gnss-net.py --rust …/gnss-net --sim …/gnss-sim --c ./mnet-gnss-net [--tmp DIR]
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ECARTS = []
NB = {'cas': 0}
COUT = re.compile(r'("(cpu_s|ms_per_epoch|us_per_link_epoch|core_share_pct|rss_before_mb|rss_after_mb|rss_peak_mb)": )'
                  r'[^,\n]*(,?)$', re.M)


def masque_json(t):
    return COUT.sub(r'\1X\3', t)


def masque_err(t):
    return re.sub(r'^coût : .*$', 'coût : X', t, flags=re.M)


def egal(nom, r, c):
    NB['cas'] += 1
    if r != c:
        ECARTS.append(nom)
        if len(ECARTS) <= 30:
            import difflib
            print(f'ÉCART {nom}', file=sys.stderr)
            if isinstance(r, str) and isinstance(c, str):
                for l in list(difflib.unified_diff(r.splitlines(), c.splitlines(), 'rust', 'c', lineterm='', n=1))[:20]:
                    print('   ', l[:300], file=sys.stderr)
            else:
                print(f'    rust {r!r:.500}\n    c    {c!r:.500}', file=sys.stderr)


def lancer(binaire, args, cwd):
    p = subprocess.run([str(binaire), *args], cwd=cwd, capture_output=True, timeout=1800)
    return p.returncode, p.stdout.decode('utf-8', 'replace'), p.stderr.decode('utf-8', 'replace')


def cas(nom, a, jeu, args, fichiers=('out.json', 'corr.csv'), prep=None):
    """Lance les deux programmes dans deux copies de `jeu` (chemins relatifs identiques)."""
    racine = Path(tempfile.mkdtemp(prefix='gnet-', dir=a.tmp))
    try:
        res = {}
        for cote, b in (('rust', a.rust), ('c', a.c)):
            d = racine / cote
            if jeu:
                shutil.copytree(jeu, d / 'jeu')
            else:
                (d / 'jeu').mkdir(parents=True)
            if prep:
                prep(d / 'jeu')
            code, out, err = lancer(b, args, d)
            sorties = {}
            for f in fichiers:
                p = d / f
                sorties[f] = p.read_bytes() if p.is_file() else None
            res[cote] = (code, out, err, sorties)
        (rc, ro, re_, rf), (cc, co, ce, cf) = res['rust'], res['c']
        egal(f'{nom} : code de sortie', rc, cc)
        egal(f'{nom} : sortie standard', masque_json(ro), masque_json(co))
        egal(f'{nom} : résumé', masque_err(re_), masque_err(ce))
        for f in fichiers:
            x, y = rf[f], cf[f]
            if f.endswith('.json') and x is not None and y is not None:
                x, y = masque_json(x.decode()), masque_json(y.decode())
            egal(f'{nom} : fichier {f}', x, y)
        if a.verbeux:
            print(f'  {nom}: code {cc}, {len(co)} octets de JSON, résumé {ce.splitlines()[:1]}')
        return res
    finally:
        shutil.rmtree(racine, ignore_errors=True)


# ------------------------------------------------------------------ variantes de fichiers


def entete(path, label, valeur):
    """Remplace le contenu (colonnes 0-59) de la ligne d'en-tête `label`."""
    lignes = path.read_text().split('\n')
    for i, l in enumerate(lignes):
        if l[60:].strip() == label:
            lignes[i] = valeur.ljust(60)[:60] + l[60:]
            break
    path.write_text('\n'.join(lignes))


def antenne(noms, type_='AS-ANT3BCAL01   NONE', atx=None):
    def prep(d):
        for n in noms:
            entete(d / f'{n}.obs', 'ANT # / TYPE', '1234'.ljust(20) + type_)
        if atx:
            shutil.copy(atx, d / 'ant.atx')
    return prep


# ------------------------------------------------------------------ fichiers de vérité abîmés

VALEURS = ['3', '-3', '1.5', '-0', '0.0', '1e400', '-1e400', '1e-400', '18446744073709551615', '18446744073709551616',
           '9223372036854775808', '-9223372036854775808', '-9223372036854775809', '123456789012345678901234.5e-3',
           'true', 'false', 'null', '"x"', '"\\u00e9\\n\\"\\\\\\t\\u0000\\u0007"', '[]', '{}', '[1,2]', '[1,2,3]',
           '[1,2,3,4]', '[1,2,3,]', '{"a":1}', 'nul', 'tru', 'fals', '01', '1.', '1.e3', '1e', '1e+', '-', '.5',
           '+1', '"', '"\\x"', '"\\ud800"', '"\\udc00"', '"\\ud800\\u0041"', '"\\ud800x"', '"\\ud83d\\ude00"',
           '"\\u12"', '"\\u12G4"', '"a\x01b"', '"\xff"', '"\xc3\xa9"', '"chef"', '"base"', '"rover"', '"parallel"',
           '{"base":null}', '{"rover":null}', '{"base":1}', '{"chef":null}', '{}', '{"base":null,}', '{"base" null}',
           '{"base":null', '{1:null}', '1e308', '2e308', '4.9e-324', '1.7976931348623157e308', '0.1', '100000000000000000000',
           '123e-20', '1e16', '1e15', '0.00001', '0.000001', '-1.5e-7', '[1, 2, 3 ]', '[1;2]', 'x']


def valeur_de(t, cle):
    """Début et fin de la valeur de la première clé `cle` du texte compact `t`."""
    k = t.find(f'"{cle}":'.encode())
    if k < 0:
        return None
    i = k + len(cle) + 3
    reste = t[i:].decode()
    _, fin = json.JSONDecoder().raw_decode(reste)
    return i, i + len(reste[:fin].encode())


def verites(t):
    """Variantes d'un fichier de vérité compact (octets) : (nom, octets)."""
    v = [('vide', b''), ('espaces', b' \n\t'), ('nul', b'null'), ('tableau vide', b'[]'), ('objet vide', b'{}'),
         ('chaîne', b'"x"'), ('nombre', b'12'), ('suivi de x', t.rstrip() + b'x'), ('suivi d\'espaces', t.rstrip() + b' \n '),
         ('suivi d\'une virgule', t.rstrip() + b','), ('suivi de }', t.rstrip() + b'}'), ('deux fois', t.rstrip() + t),
         ('BOM', b'\xef\xbb\xbf' + t)]
    n = len(t)
    for k in sorted(set(list(range(0, 48)) + [n * q // 97 for q in range(1, 97)] + [n - 3, n - 2, n - 1])):
        v.append((f'tronqué à {k}', t[:k]))
    cles = ['format', 'start_utc', 'start_gps_week', 'start_gps_tow', 'duration_s', 'interval_s', 'seed', 'orbit_errors',
            'noise_code_m', 'noise_phase_m', 'center', 'lat_deg', 'plane_radius_km', 'atmosphere', 'origin', 'lat', 't0',
            'sec', 'frac', 'iono', 'shell_km', 'bump', 'wave', 'rays', 'tropo', 'zwd_m', 'nav', 'receivers', 'name',
            'role', 'obs', 'ecef', 'receiver_seed', 'moving', 'epochs', 't_s', 'sats', 'sat', 'az_deg', 'amb', '1C']
    for cle in cles:
        span = valeur_de(t, cle)
        if not span:
            continue
        i, j = span
        for x in VALEURS:
            v.append((f'{cle} = {x!r}', t[:i] + x.encode('latin-1') + t[j:]))
        # champ retiré, en double, clé inconnue avant lui, espaces autour
        k = t.rfind(b'"', 0, i - 2)
        avant = t[:k].rstrip()
        sep = b',' if avant.endswith(b',') else b''
        retire = (avant[:-1] if sep else avant) + (t[j:] if sep else t[j:].lstrip(b','))
        v.append((f'{cle} retiré', retire))
        v.append((f'{cle} en double', t[:j] + b',' + t[k:j] + t[j:]))
        v.append((f'{cle} : clé inconnue avant', t[:k] + b'"zz":[{"a":[1,{"b":null}]},"\\u0041",-1.5e3,true],' + t[k:]))
        v.append((f'{cle} : espaces', t[:k] + b'\n  ' + t[k:i] + b' \r\n\t' + t[i:j] + b'\n ' + t[j:]))
        v.append((f'{cle} : deux-points absents', t[:i - 1] + b' ' + t[i:]))
        v.append((f'{cle} : clé non terminée', t[:k + 2]))
    # structures écrites en tableaux
    for cle, noms in (('center', ['lat_deg', 'lon_deg', 'h_m']), ('origin', ['lat', 'lon', 'h']), ('t0', ['sec', 'frac'])):
        i, j = valeur_de(t, cle)
        o = json.loads(t[i:j])
        vals = [json.dumps(o[x]) for x in noms]
        for nom, arr in (('tableau', vals), ('tableau court', vals[:-1]), ('tableau vide', []), ('tableau long', vals + ['1']),
                         ('tableau à virgule finale', None)):
            texte = ('[' + ','.join(vals) + ',]') if arr is None else ('[' + ','.join(arr) + ']')
            v.append((f'{cle} en {nom}', t[:i] + texte.encode() + t[j:]))
    # le tout en clair, sur plusieurs lignes
    jolie = json.dumps(json.loads(t), indent=2).encode()
    v.append(('indenté', jolie))
    for cle in ('seed', 'role', 'amb', 'rays', 'moving'):
        i, j = valeur_de(jolie.replace(b'": ', b'":'), cle)
        cj = jolie.replace(b'": ', b'":')
        v.append((f'indenté, {cle} faux', cj[:i] + b'"\\u00e9t\\u00e9"' + cj[j:]))
    v.append(('indenté, tronqué', jolie[:len(jolie) // 3]))
    v.append(('UTF-8 invalide dans une clé', t.replace(b'"format"', b'"form\xffat"', 1)))
    v.append(('UTF-8 invalide dans une valeur ignorée', t.replace(b'{', b'{"zz":"\xff\xfe",', 1)))
    v.append(('échappement dans une clé', t.replace(b'"format"', b'"\\u0066ormat"', 1)))
    v.append(('imbrication profonde ignorée', t.replace(b'{', b'{"zz":' + b'[' * 5000 + b']' * 5000 + b',', 1)))
    v.append(('imbrication profonde non fermée', t.replace(b'{', b'{"zz":' + b'[' * 3000, 1)))
    return v


def verite_abimee(a, tri):
    """Chaque variante en --truth, sur le même réseau : code, sortie et résumé identiques."""
    t = (tri / 'truth.json').read_bytes()
    d = Path(tempfile.mkdtemp(prefix='gnet-v-', dir=a.tmp))
    try:
        shutil.copytree(tri, d / 'jeu')
        nb = {}
        for nom, x in verites(t):
            (d / 'v.json').write_bytes(x)
            r = lancer(a.rust, ['--dir', 'jeu', '--truth', 'v.json'], d)
            c = lancer(a.c, ['--dir', 'jeu', '--truth', 'v.json'], d)
            egal(f'vérité {nom} : code de sortie', r[0], c[0])
            egal(f'vérité {nom} : sortie standard', masque_json(r[1]), masque_json(c[1]))
            egal(f'vérité {nom} : résumé', masque_err(r[2]), masque_err(c[2]))
            nb[r[0]] = nb.get(r[0], 0) + 1
            if a.verbeux:
                print(f'  vérité {nom}: code {c[0]}, {c[2].splitlines()[:1]}'[:300])
        print(f'vérités abîmées : {sum(nb.values())} variantes, codes {dict(sorted(nb.items()))}')
    finally:
        shutil.rmtree(d, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--sim', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--atx', default=str(Path(__file__).resolve().parents[3] / 'deploy/rtkbase-54/antenne/AS-ANT3BCAL01_NONE.atx'))
    ap.add_argument('--tmp', default=os.environ.get('TMPDIR', '/tmp'))
    ap.add_argument('-v', '--verbeux', action='store_true')
    a = ap.parse_args()
    a.rust, a.sim, a.c = (str(Path(x).resolve()) for x in (a.rust, a.sim, a.c))
    jeux = Path(tempfile.mkdtemp(prefix='gnet-jeux-', dir=a.tmp))
    try:
        reseaux = {
            'tri30': ['2400', '30', '31', 'net=triangle:30'],
            'grille': ['1800', '30', '7', 'net=grid:2x2:25', 'systems=G'],
            'gerc': ['1200', '30', '11', 'net=triangle:40', 'systems=GERC', 'slips=300', 'noise=0.5:0.004'],
            'hz1': ['300', '1', '5', 'net=triangle:15'],
            'clairseme': ['1800', '30', '3', 'net=sparse:3x2:30'],
            'iono': ['1800', '30', '9', 'net=triangle:50', 'iono=40:3:-2', 'iono_bump=15:0,0:20'],
            'galileo': ['1500', '30', '13', 'net=triangle:20', 'systems=E'],
        }
        for nom, opts in reseaux.items():
            subprocess.run([a.sim, 'network', str(jeux / nom), *opts], check=True, capture_output=True, timeout=1800)
        tri = jeux / 'tri30'
        # Modes d'entrée, sur chaque réseau.
        for nom in reseaux:
            j = jeux / nom
            cas(f'{nom} --dir', a, j, ['--dir', 'jeu', '--corrections', 'corr.csv'])
            obs = sorted(p.name for p in j.glob('*.obs'))
            explicite = [x for o in obs for x in ('--obs', f'jeu/{o}')] + ['--nav', 'jeu/brdc.nav', '--coords', 'jeu/coordonnees.csv']
            cas(f'{nom} --obs explicites', a, j, explicite + ['--json', 'out.json'])
            cas(f'{nom} --obs + vérité', a, j, explicite + ['--truth', 'jeu/truth.json', '--corrections', 'corr.csv'])
            for l2 in ('declare', 'suivi'):
                cas(f'{nom} --l2 {l2}', a, j, ['--dir', 'jeu', '--l2', l2])
        # Constellations, fenêtre, masque, longueur des liaisons.
        start = json.loads(cas('référence de la fenêtre', a, tri, ['--dir', 'jeu'])['rust'][1])['start_gps_s']
        for s in ('G', 'E', 'g,e', 'E,G', 'GE', 'G E C', 'GEC', 'R', 'G,R', '', '1,2', 'x', 'Gé', 'J', 'é'):
            cas(f'--systems {s!r}', a, tri, ['--dir', 'jeu', '--systems', s])
        for d0, d1 in ((0, 600), (300, 1500), (None, 900), (1200, None), (0, 120), (0, 0), (5000, 6000), (-10, 30)):
            args = ['--dir', 'jeu', '--corrections', 'corr.csv']
            if d0 is not None:
                args += ['--start', repr(start + d0)]
            if d1 is not None:
                args += ['--end', repr(start + d1)]
            cas(f'fenêtre {d0}..{d1}', a, tri, args)
        for k in ('5', '25.5', '30.5', '100', '1e3'):
            cas(f'--max-km {k}', a, tri, ['--dir', 'jeu', '--max-km', k])
        for e in ('0', '12.5', '20', '45'):
            cas(f'--elev {e}', a, tri, ['--dir', 'jeu', '--elev', e])
        # ANTEX : toutes les bases, une partie, antenne inconnue, ANTEX vide.
        cas('ANTEX : toutes les bases', a, tri, ['--dir', 'jeu', '--atx', 'jeu/ant.atx'],
            prep=antenne(['B001', 'B002', 'B003'], atx=a.atx))
        cas('ANTEX : radôme absent du fichier (repli NONE)', a, tri, ['--dir', 'jeu', '--atx', 'jeu/ant.atx'],
            prep=antenne(['B001', 'B002', 'B003'], type_='AS-ANT3BCAL01   SCIS', atx=a.atx))
        cas('ANTEX : une base sans calibration', a, tri, ['--dir', 'jeu', '--atx', 'jeu/ant.atx'],
            prep=antenne(['B001', 'B002'], atx=a.atx))
        cas('ANTEX : vide', a, tri, ['--dir', 'jeu', '--atx', 'jeu/vide.atx'],
            prep=lambda d: (d / 'vide.atx').write_text(''))
        cas('ANTEX : absent', a, tri, ['--dir', 'jeu', '--atx', 'jeu/absent.atx'])
        # Bases : en double, absente des coordonnées, sans nom, --approx.
        cas('base en double', a, tri, ['--dir', 'jeu'], prep=lambda d: shutil.copy(d / 'B001.obs', d / 'B001b.obs'))
        def sans_ligne(d):
            t = (d / 'coordonnees.csv').read_text().split('\n')
            (d / 'coordonnees.csv').write_text('\n'.join(l for l in t if not l.startswith('B003')))
        cas('base absente des coordonnées', a, tri, ['--dir', 'jeu'], prep=sans_ligne)
        def deux_absentes(d):
            t = (d / 'coordonnees.csv').read_text().split('\n')
            (d / 'coordonnees.csv').write_text('\n'.join(l for l in t if not l.startswith(('B003', 'B002'))))
        cas('deux bases absentes', a, tri, ['--dir', 'jeu'], prep=deux_absentes)
        cas('en-tête sans nom (nom du fichier)', a, tri, ['--dir', 'jeu'],
            prep=lambda d: entete(d / 'B002.obs', 'MARKER NAME', ''))
        cas('nom en minuscules et accents', a, tri, ['--dir', 'jeu'],
            prep=lambda d: (entete(d / 'B002.obs', 'MARKER NAME', ' b002ée '),
                            (d / 'coordonnees.csv').write_text((d / 'coordonnees.csv').read_text().replace('B002', 'b002é'))))
        cas('--approx sans coordonnées', a, tri,
            [x for o in ('B001', 'B002', 'B003') for x in ('--obs', f'jeu/{o}.obs')] + ['--nav', 'jeu/brdc.nav', '--approx'])
        cas('--approx et coordonnées partielles', a, tri, ['--dir', 'jeu', '--approx'], prep=sans_ligne)
        # Coordonnées : titres, commentaires, champs illisibles.
        for i, texte in enumerate([
                'Station,X,Y,Z\n# rien\nnom,x\n',
                'B001,1,2\n',
                'B001,1,2,x\n',
                'B001,inf,0,0\n',
                '  \n\n',
        ]):
            def prep_c(d, texte=texte):
                (d / 'coordonnees.csv').write_text(texte + (d / 'coordonnees.csv').read_text().split('\n', 1)[1])
            cas(f'coordonnées {i}', a, tri, ['--dir', 'jeu'], prep=prep_c)
        # Fichiers : UTF-8 invalide dans un commentaire, RINEX illisible, navigation absente.
        def utf8(d):
            b = (d / 'B001.obs').read_bytes().replace(b'GEODETIC', b'GEOD\xffTIC', 1)
            (d / 'B001.obs').write_bytes(b)
        cas('UTF-8 invalide', a, tri, ['--dir', 'jeu'], prep=utf8)
        cas('RINEX illisible', a, tri, ['--dir', 'jeu'], prep=lambda d: (d / 'B002.obs').write_text('pas un rinex\n'))
        cas('navigation absente', a, tri, ['--dir', 'jeu'], prep=lambda d: (d / 'brdc.nav').unlink())
        cas('navigation illisible', a, tri, ['--dir', 'jeu'], prep=lambda d: (d / 'brdc.nav').write_text('x\n'))
        cas('vérité absente (--truth)', a, tri, ['--dir', 'jeu', '--truth', 'jeu/absente.json'])
        cas('vérité d\'un autre réseau', a, tri, ['--dir', 'jeu', '--truth', 'autre.json'],
            prep=lambda d: shutil.copy(jeux / 'iono' / 'truth.json', d.parent / 'autre.json'))
        cas('vérité d\'un autre réseau (même début)', a, tri, ['--dir', 'jeu', '--truth', 'autre.json'],
            prep=lambda d: shutil.copy(jeux / 'grille' / 'truth.json', d.parent / 'autre.json'))
        cas('vérité illisible', a, tri, ['--dir', 'jeu'], prep=lambda d: (d / 'truth.json').write_text('{"format": 3}'))
        cas('vérité vide', a, tri, ['--dir', 'jeu'], prep=lambda d: (d / 'truth.json').write_text(''))
        verite_abimee(a, tri)
        cas('vérité absente du dossier', a, tri, ['--dir', 'jeu'], prep=lambda d: (d / 'truth.json').unlink())
        # Sorties impossibles à écrire.
        cas('--json dans un dossier', a, tri, ['--dir', 'jeu', '--json', 'jeu'])
        cas('--corrections dans un dossier', a, tri, ['--dir', 'jeu', '--corrections', 'jeu'])
        # Options.
        for args in ([], ['--help'], ['--dir', 'jeu', '-h'], ['--dir'], ['--inconnue', '1'], ['--max-km', 'loin'],
                     ['--max-km', 'inf'], ['--elev', 'NaN'], ['--start', '1e400'], ['--l2', 'autre'],
                     ['--obs', 'a.obs'], ['--obs', 'a', '--obs', 'b', '--nav', 'n'], ['--dir', 'absent'],
                     ['--dir', 'jeu', '--obs'], ['--obs', 'x', '--obs', 'y', '--nav', 'n', '--approx'],
                     ['--dir', 'jeu', '--dir', 'jeu', '--nav', 'jeu/brdc.nav', '--coords', 'jeu/coordonnees.csv']):
            cas(f'options {args}', a, tri, args)
        cas('dossier sans observation', a, None, ['--dir', 'jeu'])
    finally:
        shutil.rmtree(jeux, ignore_errors=True)
    print(f'gnss-net : {NB["cas"]} comparaisons, {len(ECARTS)} écart(s)')
    sys.exit(1 if ECARTS else 0)


if __name__ == '__main__':
    main()
