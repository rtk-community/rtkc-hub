#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""`gnss-sim flotte` et le rover de métier seul (Rust : crates/hub/src/sim_flotte, lancé par le vrai
main de gnss_sim.rs dans oracle-gnss) contre src/sim_flotte*.c (C, mh-gnss-sim), sur 127.0.0.1
seulement, graines fixes.

1. Fichiers de flotte (TOML et JSON ; programmes lancés sans aucun réseau, `unshare -n`) tirés
   puis abîmés (champ enlevé, inconnu, mauvais type,
   nombre hors bornes, octets changés, coupés, doublés…), et options de la ligne de commande :
   message d'erreur et code de sortie au bit près. Un fichier resté valide lance une vraie flotte
   vers un port fermé (sans réseau) : seule sa première ligne (« flotte : N rovers vers … ») est
   comparée, sa marche l'est dans la partie 2.
2. Flottes tirées (1 à 8 rovers, scénarios, cadences GGA, temps accéléré, paliers, durée bornée,
   mot de passe faux) contre un faux caster réactif (ci-dessous ; un par côté), sous
   tools/horloge_pas.c (même heure de départ, secondes entières). Montages : NEAR, VBS, BASExx,
   ICY 200, HTTP sans chunked, coupure du flux, silence, CRC faux, et réponses de refus (401, 403,
   404, 409, 503, 302, sourcetable, « ERROR - Bad Password », en-tête inconnu, fermeture sans
   réponse, pas de réponse du tout). Comparés : sortie, messages, rapport JSON
   et Markdown, fichier de détail, code de sortie. Masqués : les mesures du simulateur lui-même
   (mémoire, processeur : `simulateur`, et ceux de la machine dans les paliers), qui dépendent du
   programme et pas du caster ; sous valgrind, la limite de descripteurs (valgrind en garde 12).
   Différence admise et comptée à part : avec plusieurs rovers, le Rust additionne les distances
   et les heures simulées dans l'ordre où ses tâches finissent (ordre non déterministe du
   moteur tokio) ; ces deux sommes peuvent alors différer au dernier bit (écart relatif ≤ 1e-12).
   Le fichier de détail (une ligne par rover, dans l'ordre où ils finissent) est comparé trié.
   Flottes à paliers : l'oracle n'est pas reproductible contre lui-même (la fin d'un palier et
   le pas des rovers tombent dans la même seconde d'horloge, l'ordre des tâches tokio décide) ;
   seuls la forme du rapport, les cibles et rovers lancés par palier, la fin et l'en-tête sont
   comparés. Le banc se vérifie lui-même en passant l'oracle des deux côtés (--c vers un lien
   nommé gnss-sim) : 0 écart hors paliers.
3. Arrêt de sécurité (garde : processus surveillé trop gros) : code 3, raison, rapport.
4. Rover de métier seul (`gnss-sim rover <hôte> <port> <montage> <u> <mdp> <durée> <scénario>`) :
   ligne de bilan et code de sortie.

    python3 -I tools/compare_sim_flotte.py --oracle …/hub-gnss-oracle --c build/mh-gnss-sim-san \\
      --horloge build/horloge_pas.so [--cas N] [--flottes N] [--valgrind]

Sortie du Rust (étape 7) : avec --gel, le côté Rust de chaque cas vient du gel (tools/rust_fige.py),
enregistré avec l'oracle (RUST_FIGE_ENREGISTRER=1, tokio sur un seul fil : TOKIO_WORKER_THREADS=1),
rejoué sans lui. Le relevé gardé est ce que la comparaison regarde, sous la forme où elle le
regarde (port remplacé par PORT, mesures du simulateur et des paliers masquées, fichier de détail
trié) ; ce qu'elle ne compare pas n'est pas gardé : marche d'un fichier valide (première ligne
seulement), rapport d'une flotte à paliers réduit à sa forme, ses cibles, ses rovers lancés et
aux clés comparées (sortie, rapport Markdown et détail non comparés pour elle), rapport de l'arrêt
de sécurité réduit aux clés comparées. Deux gels doivent être identiques.
"""
import argparse
import base64
import concurrent.futures
import json
import math
import os
import random
import re
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rust_fige import Gel, cle_de  # noqa: E402

DEPART_MS = 1793440800000  # 31/10/2026 10:00:00 UTC

SCENARIOS = ['statique', 'pieton', 'geometre', 'tracteur', 'moissonneuse', 'pulverisateur', 'voiture',
             'train', 'bateau', 'drone', 'avion', 'Géomètre', ' piéton ', 'PULVÉRISATEUR']

# Métiers propres au C (src/sim_scenarios.h), que la liste des métiers connus nomme après ceux du Rust :
# seule différence admise, à cette place exacte et en entier.
METIERS_C = 'bateau, drone, avion, navire, drone_marin, drone_agricole, helicoptere, engin)'

VG_ERREUR = re.compile(r'^==\d+== ', re.M)


def txt(b):
    return b.decode('utf-8', 'surrogateescape')


def sans_reseau():
    """Préfixe d'une commande lancée sans aucun réseau : `unshare -n` sous root ; sinon `sudo -n`
    (comme tools/sans_sortie.py), puis retour au compte d'origine avant de lancer le programme."""
    if os.geteuid() == 0:
        return ['unshare', '-n']
    return ['sudo', '-n', '--preserve-env', 'unshare', '-n', 'setpriv', f'--reuid={os.getuid()}',
            f'--regid={os.getgid()}', '--init-groups', '--']


class Banc:
    def __init__(self, racine, c, horloge, vg, gel=None):
        self.racine, self.c, self.horloge, self.vg, self.gel = racine, c, horloge, vg, gel

    def rust(self, cle, calcul):
        """Relevé du côté Rust (cote 0) : lancé (sans gel), ou à travers le gel."""
        return calcul() if self.gel is None else self.gel.rust(cle, calcul)

    def env(self, horloge=True):
        env = dict(os.environ)
        for k in ('SIM_NO_1230', 'GNSS_SIM_UA', 'RUST_LOG', 'LD_PRELOAD'):
            env.pop(k, None)
        if horloge:
            env['MH_HORLOGE_DEPART_MS'] = str(DEPART_MS)
            env['LD_PRELOAD'] = self.horloge
        if self.gel is not None:
            env['TOKIO_WORKER_THREADS'] = '1'  # gel : ordre des tâches de l'oracle le plus stable
        env['ASAN_OPTIONS'] = 'verify_asan_link_order=0:abort_on_error=0:detect_leaks=1'
        return env

    def prog(self, cote):
        return [str(self.racine / 'gnss-sim')] if cote == 0 else self.vg + [self.c]

    def lancer(self, cote, args, dossier, horloge=True, nom=None, isole=False):
        """isole : sans aucun réseau (espace de noms réseau vide, `unshare -n`), pour les fichiers
        tirés au hasard dont l'hôte pourrait ne pas être 127.0.0.1."""
        nom = nom or str(cote)
        sortie = open(Path(dossier) / f'{nom}.out', 'wb+')
        erreur = open(Path(dossier) / f'{nom}.err', 'wb+')
        p = subprocess.Popen((sans_reseau() if isole else []) + self.prog(cote) + args, stdin=subprocess.DEVNULL, stdout=sortie, stderr=erreur,
                             env=self.env(horloge), cwd=dossier)
        p.fichiers = (sortie, erreur)
        return p

    @staticmethod
    def finir(p, attendre=None):
        code = None
        try:
            code = p.wait(timeout=attendre) if attendre else None
        except subprocess.TimeoutExpired:
            code = 'trop long'
        if p.poll() is None:
            p.send_signal(signal.SIGTERM)
            try:
                p.wait(timeout=20)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait()
        elif code is None:
            code = p.returncode
        res = []
        for f in p.fichiers:
            f.seek(0)
            res.append(f.read())
            f.close()
        return code, res[0], res[1]

    def messages(self, b):
        t = txt(b)
        if self.vg:
            t = '\n'.join(x for x in t.split('\n') if not VG_ERREUR.match(x))
        return t


# ---- 1. fichiers de flotte ----------------------------------------------------------------------

def tirer_groupe(rng):
    g = {}
    if rng.random() < 0.6:
        g['nom'] = rng.choice(['g', 'géomètres Avignon', 'tracteurs "Comtat"', 'é\\t', ''])
    g['scenario'] = rng.choice(SCENARIOS)
    g['nombre'] = rng.choice([1, 2, 3, 5, 10, 0, 49, 51])
    g['centre'] = [round(rng.uniform(-80, 80), rng.randint(0, 6)), round(rng.uniform(-179, 179), rng.randint(0, 6))]
    for k, f in (('rayon_km', lambda: rng.choice([0, 0.5, 5, 30, -1])),
                 ('montage', lambda: rng.choice(['NEAR', 'VBS', 'BASE11', 'A B', '', 'X' * 40, 'm/n'])),
                 ('utilisateur', lambda: rng.choice(['u', 'centipede', ''])),
                 ('mot_de_passe', lambda: rng.choice(['p', 'centipede', ''])),
                 ('graine', lambda: rng.choice([0, 1, 2 ** 64 - 1, 123456789])),
                 ('decalage_s', lambda: rng.choice([0, 1.5, -1, 30])),
                 ('etalement_s', lambda: rng.choice([0, 10, 60.5, -2])),
                 ('gga_hz', lambda: rng.choice([1, 10, 0, 0.2, 25, -1])),
                 ('sol_m', lambda: rng.choice([0, 100.5, -50]))):
        if k == 'montage' or rng.random() < 0.3:
            g[k] = f()
    return g


def tirer_fichier(rng):
    d = {'caster': {'hote': rng.choice(['127.0.0.1', 'localhost', '::1', '[::1]', '127.0.0.2', 'crtk.net',
                                        'caster.invalid', 'CRTK.NET', '192.0.2.1', '0x7f.0.0.1', '127.1']),
                    'port': rng.choice([1, 2101, 65535])}}
    for k, f in (('utilisateur', lambda: 'centipede'), ('mot_de_passe', lambda: 'centipede'),
                 ('agent', lambda: rng.choice(['NTRIP x/1', '']))):
        if rng.random() < 0.3:
            d['caster'][k] = f()
    fl = {}
    for k, f in (('graine', lambda: rng.choice([0, 42, 2 ** 63])),
                 ('echelle_temps', lambda: rng.choice([1.0, 10, 0, -1, 1000, 0.5, 1e9])),
                 ('duree_max_s', lambda: rng.choice([60, 0, -5, 7200.5])),
                 ('connexions_par_s', lambda: rng.choice([20, 0, 0.5, 1e6, -1])),
                 ('concurrence_max', lambda: rng.choice([0, 1, 10])),
                 ('paliers', lambda: rng.choice([[], [1, 2], [5, 2], [0], [100001]])),
                 ('palier_duree_s', lambda: rng.choice([0, 5, 300])),
                 ('rapport', lambda: rng.choice(['r', ''])),
                 ('detail', lambda: 'd.jsonl'),
                 ('reconnexion_s', lambda: rng.choice([0, 1, 5])),
                 ('silence_s', lambda: rng.choice([0, 1, 30])),
                 ('delai_connexion_s', lambda: rng.choice([0, 1, 10]))):
        if rng.random() < 0.25:
            fl[k] = f()
    if fl or rng.random() < 0.5:
        d['flotte'] = fl
    ga = {}
    for k, f in (('actif', lambda: rng.choice([True, False])), ('max_cpu_pct', lambda: rng.choice([85, 0, 150])),
                 ('fenetre_cpu_s', lambda: rng.choice([30, 0])), ('min_mem_disponible_pct', lambda: rng.choice([15, 0, 100])),
                 ('cible_pid', lambda: rng.choice([1, 0, 4294967295])), ('cible_nom', lambda: rng.choice(['caster', ''])),
                 ('cible_rss_max_mo', lambda: rng.choice([0, 100])), ('cible_cpu_max_pct', lambda: rng.choice([90, -1])),
                 ('periode_s', lambda: rng.choice([1, 0.01, 100]))):
        if rng.random() < 0.2:
            ga[k] = f()
    if ga or rng.random() < 0.3:
        d['garde'] = ga
    if rng.random() < 0.95:
        d['groupe'] = [tirer_groupe(rng) for _ in range(rng.choice([1, 1, 2, 3, 0]))]
    return d


def toml_val(v):
    if isinstance(v, bool):
        return 'true' if v else 'false'
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        return repr(v) if math.isfinite(v) else ('inf' if v > 0 else '-inf') if not math.isnan(v) else 'nan'
    if isinstance(v, str):
        return json.dumps(v, ensure_ascii=False)
    if isinstance(v, list):
        return '[' + ', '.join(toml_val(x) for x in v) + ']'
    if isinstance(v, dict):
        return '{ ' + ', '.join(f'{k} = {toml_val(x)}' for k, x in v.items()) + ' }'
    raise TypeError(v)


def en_toml(rng, d):
    out = []
    for k, v in d.items():
        if k == 'groupe' and isinstance(v, list) and all(isinstance(x, dict) for x in v) and rng.random() < 0.8:
            for g in v:
                out.append('[[groupe]]')
                out += [f'{a} = {toml_val(b)}' for a, b in g.items()]
                out.append('')
        elif isinstance(v, dict) and rng.random() < 0.85:
            out.append(f'[{k}]')
            out += [f'{a} = {toml_val(b)}' for a, b in v.items()]
            out.append('')
        else:
            out.insert(0, f'{k} = {toml_val(v)}')
    return '\n'.join(out) + '\n'


VALEURS_FAUTIVES = [True, False, -1, 0, 1, 65536, 2 ** 32, 2 ** 64, -2 ** 63 - 1, 1.5, -0.0, float('inf'),
                    float('nan'), 1e308, 'x', '', '1', [], [1], [1, 2, 3], ['a', 'b'], [1.5, 'a'], {}, {'a': 1},
                    None, '1979-05-27T07:32:00Z', 'NEAR']


def muter_donnees(rng, d):
    """Une à trois retouches de la structure (avant écriture)."""
    for _ in range(rng.randint(1, 3)):
        chemins = []

        def parcourir(x, chemin):
            chemins.append(chemin)
            if isinstance(x, dict):
                for k, v in x.items():
                    parcourir(v, chemin + [k])
            elif isinstance(x, list):
                for i, v in enumerate(x):
                    parcourir(v, chemin + [i])
        parcourir(d, [])
        ch = rng.choice(chemins)
        if not ch:
            continue
        parent = d
        for k in ch[:-1]:
            parent = parent[k]
        k = ch[-1]
        r = rng.random()
        if r < 0.3 and isinstance(parent, dict):
            del parent[k]
        elif r < 0.45 and isinstance(parent, dict):
            parent[rng.choice(['inconnu', 'Port', 'hote ', 'groupes', 'nombre', 'scenario', 'actif'])] = rng.choice(VALEURS_FAUTIVES)
        else:
            parent[k] = rng.choice(VALEURS_FAUTIVES)
    return d


def sans_none(x):
    if isinstance(x, dict):
        return {k: sans_none(v) for k, v in x.items() if v is not None}
    if isinstance(x, list):
        return [sans_none(v) for v in x if v is not None]
    return x


def datetime_toml(t):
    return re.sub(r'"(1979-05-27T07:32:00Z)"', r'\1', t)


def muter_octets(rng, b):
    b = bytearray(b)
    for _ in range(rng.randint(1, 4)):
        r = rng.random()
        if not b:
            b += b'x'
        i = rng.randrange(len(b))
        if r < 0.3:
            b[i] = rng.choice(b'"\'[]{}=.,#\n\\ 0x-+eE_:\t\xff\xc3\x00')
        elif r < 0.5:
            del b[i:i + rng.randint(1, 8)]
        elif r < 0.7:
            b[i:i] = rng.choice([b'"', b'[', b'\n[caster]\n', b'\n[[groupe]]\n', b' = 1', b'\\u00', b'"""', b"'''",
                                 b'\r', b'\xe9', b'1979-05-27', b'nan', b'+inf', b'0b2', b'1__0', b'.5', b'{a=1,}'])
        elif r < 0.85:
            j = rng.randrange(len(b))
            b[i:i] = b[min(i, j):max(i, j)][:64]
        else:
            b = b[:i]
    return bytes(b)


def tirer_cas_fichiers(n, graine):
    rng = random.Random(graine)
    cas = []
    for i in range(n):
        d = tirer_fichier(rng)
        json_ = rng.random() < 0.4
        r = rng.random()
        if r < 0.45:
            d = muter_donnees(rng, d)
        d = sans_none(d) if not json_ else d
        try:
            corps = json.dumps(d, ensure_ascii=rng.random() < 0.3,
                               indent=rng.choice([None, 2])) if json_ else datetime_toml(en_toml(rng, d))
        except (TypeError, ValueError):
            corps = json.dumps(sans_none(d))
            json_ = True
        b = corps.encode('utf-8', 'surrogatepass')
        if r >= 0.45 and r < 0.8:
            b = muter_octets(rng, b)
        ext = rng.choice(['.json', '.JSON', '.Json']) if json_ else rng.choice(['.toml', '', '.txt', '.json.toml'])
        if json_ and rng.random() < 0.05:
            ext = '.toml'
        if not json_ and rng.random() < 0.03:
            ext = '.json'
        opts = []
        if rng.random() < 0.3:
            opts = tirer_options(rng)
        if '--accord-proprietaire' in opts and not (isinstance(d, dict) and isinstance(d.get('caster'), dict)
                                                   and d['caster'].get('hote') in ('127.0.0.1', 'localhost')):
            opts.remove('--accord-proprietaire')  # deuxième garde : jamais d'accord pour un hôte distant
        cas.append({'i': i, 'corps': b, 'ext': ext, 'opts': opts})
    return cas


def tirer_options(rng):
    o = []
    for _ in range(rng.randint(1, 3)):
        k = rng.choice(['--max-cpu', '--fenetre-cpu', '--max-mem', '--cible-pid', '--cible-nom', '--cible-rss-max-mo',
                        '--cible-cpu-max', '--sans-garde', '--echelle', '--duree-max', '--connexions-par-s',
                        '--rapport', '--detail', '--accord-proprietaire', '--inconnue', '-h', 'x'])
        o.append(k)
        if k in ('--sans-garde', '--accord-proprietaire', 'x', '--inconnue', '-h'):
            continue
        if rng.random() < 0.9:
            o.append(rng.choice(['1', '0', '-1', '1.5', 'nan', 'inf', 'x', '', '4294967296', '1e3', ' 2', '+3',
                                 '0x10', 'rap', '1_0', '99999999999999999999']))
    return o


def flotte_lancee(r):
    return r[0] != 1 and r[2].startswith('flotte : ')


def un_cas_fichier(banc, c, t):
    d = Path(tempfile.mkdtemp(dir=t))
    nom = 'f' + c['ext']
    (d / nom).write_bytes(c['corps'])

    def lancer(cote):
        p = banc.lancer(cote, ['flotte', nom] + c['opts'], d, horloge=False, isole=True)
        code, out, err = banc.finir(p, 4 * banc.lent)
        e = banc.messages(err)
        if cote != 0 and 'scénario inconnu : ' in e:
            if METIERS_C not in e:
                e += '\nmétiers propres au C absents de la liste'
            e = e.replace(METIERS_C, 'bateau, drone, avion)')
        return (code, out, e)

    def rust():
        r = lancer(0)
        if flotte_lancee(r):
            # flotte lancée : seule la première ligne de ses messages est comparée (plus bas)
            return ['flotte lancée (marche non comparée)', '', r[2].split('\n')[0]]
        return [r[0], txt(r[1]), r[2]]
    ra = banc.rust(cle_de('fichier', c['i'], c['ext'], c['opts'], c['corps']), rust)
    a, b = (ra[0], ra[1].encode('utf-8', 'surrogateescape'), ra[2]), lancer(1)
    if flotte_lancee(a) and flotte_lancee(b):
        # fichier valide : flotte lancée vers un port fermé, sans réseau ; sa marche (heure réelle,
        # charge de la machine pour la garde) n'est pas comparée ici (partie 2), seulement sa
        # première ligne
        diffs = [] if a[2].split('\n')[0] == b[2].split('\n')[0] else [f'messages\n  R: {a[2][:300]!r}\n  C: {b[2][:300]!r}']
        return diffs, 'valide'
    diffs = []
    if a[0] != b[0]:
        diffs.append(f'code {a[0]!r} / {b[0]!r}')
    if a[2] != b[2]:
        diffs.append(f'messages\n  R: {a[2][:900]!r}\n  C: {b[2][:900]!r}')
    if a[1] != b[1] and a[0] != 'trop long':
        diffs.append(f'sortie\n  R: {txt(a[1])[:300]!r}\n  C: {txt(b[1])[:300]!r}')
    return diffs, 'erreur' if a[0] == 1 else 'autre'


# ---- faux caster réactif ------------------------------------------------------------------------
# Le caster factice du Rust émet sur sa propre horloge : le nombre de trames reçues avant la fin
# d'une séance et l'âge des corrections dépendent alors de la phase entre deux programmes, pas du
# code comparé. Ce caster-ci ne parle qu'en réponse : à chaque GGA reçue, une 1005 et une MSM4
# (1074) datée de l'heure de la GGA ; tout ce que voit le rover découle donc de sa propre horloge
# (à pas d'une seconde) et le rapport est reproductible au bit près. Un montage par comportement.

def crc24q(b):
    crc = 0
    for x in b:
        crc ^= x << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def trame(payload, faux=False):
    t = bytes([0xD3, len(payload) >> 8 & 3, len(payload) & 0xFF]) + payload
    c = crc24q(t) ^ (1 if faux else 0)
    return t + bytes([c >> 16 & 0xFF, c >> 8 & 0xFF, c & 0xFF])


def bits(champs):
    v, n = 0, 0
    for val, w in champs:
        v = (v << w) | (val & ((1 << w) - 1))
        n += w
    pad = (-n) % 8
    return (v << pad).to_bytes((n + pad) // 8, 'big')


def ecef(lat, lon, h=100.0):
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    la, lo = math.radians(lat), math.radians(lon)
    n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
    return ((n + h) * math.cos(la) * math.cos(lo), (n + h) * math.cos(la) * math.sin(lo), (n * (1 - e2) + h) * math.sin(la))


def t1005(station, lat, lon):
    x, y, z = (round(c * 1e4) for c in ecef(lat, lon))
    return trame(bits([(1005, 12), (station, 12), (0, 6), (1, 1), (0, 1), (1, 1), (0, 1), (x, 38), (0, 1), (0, 1),
                       (y, 38), (0, 2), (z, 38)]))


def t1074(station, tow_ms):
    return trame(bits([(1074, 12), (station, 12), (tow_ms, 30), (0, 30), (0, 64), (0, 32)]))


JOUR_GPS = 6  # 31/10/2026, samedi


def lire_gga(l):
    c = l.split(',')
    if len(c) < 6 or not c[0].endswith('GGA'):
        return None
    try:
        h = c[1]
        sod = int(h[0:2]) * 3600 + int(h[2:4]) * 60 + float(h[4:])
        lat = lon = None
        if c[2] and c[4]:
            lat = (int(c[2][:2]) + float(c[2][2:]) / 60) * (1 if c[3] == 'N' else -1)
            lon = (int(c[4][:3]) + float(c[4][3:]) / 60) * (1 if c[5] == 'E' else -1)
        return sod, lat, lon
    except ValueError:
        return None


REPONSES = {
    'R404': b'HTTP/1.1 404 Not Found\r\n\r\n', 'R409': b'HTTP/1.1 409 Conflict\r\n\r\n',
    'R503': b'HTTP/1.1 503 Service Unavailable\r\n\r\n', 'R403': b'HTTP/1.0 403 Forbidden\r\n\r\n',
    'R302': b'HTTP/1.1 302 Found\r\nLocation: /\r\n\r\n', 'RST': b'SOURCETABLE 200 OK\r\n\r\n',
    'RCT': b'HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\n\r\n', 'BADPW': b'ERROR - Bad Password\r\n\r\n',
    'POUBELLE': b'BONJOUR\r\n\r\n', 'H2': b'HTTP/1.1 2\r\n\r\n', 'INCONNU': b'HTTP/1.1 404 Not Found\r\n\r\n',
}
MONTAGES_FLUX = ['NEAR', 'VBS', 'BASE11', 'BASE22', 'ICY', 'BRUT', 'COUPE', 'MUET', 'CRC']


class FauxCaster:
    def __init__(self, port):
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', port))
        self.s.listen(256)
        self.ouvertes = []
        self.fini = False
        threading.Thread(target=self.boucle, daemon=True).start()

    def boucle(self):
        while not self.fini:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            self.ouvertes.append(c)
            threading.Thread(target=self.client, args=(c,), daemon=True).start()

    def client(self, c):
        try:
            self.servir(c)
        except OSError:
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def servir(self, c):
        acc = b''
        while b'\r\n\r\n' not in acc:
            d = c.recv(4096)
            if not d:
                return
            acc += d
        i = acc.index(b'\r\n\r\n')
        tete, reste = acc[:i].decode('latin-1'), acc[i + 4:]
        lignes = tete.split('\r\n')
        m = re.match(r'GET /(\S*) HTTP', lignes[0])
        montage = m.group(1) if m else ''
        auth = [x for x in lignes if x.lower().startswith('authorization:')]
        if montage == 'FERME':
            return
        if montage == 'SOURD':
            while c.recv(4096):
                pass
            return
        if not auth or auth[0].split()[-1] != base64.b64encode(b'centipede:centipede').decode():
            c.sendall(b'HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm="x"\r\n\r\n')
            return
        if montage in REPONSES or montage not in MONTAGES_FLUX:
            c.sendall(REPONSES.get(montage, REPONSES['INCONNU']))
            return
        v2 = any(x.lower() == 'ntrip-version: ntrip/2.0' for x in lignes)
        chunked = v2 and montage not in ('ICY', 'BRUT')
        if montage == 'ICY':
            entete = b'ICY 200 OK\r\n\r\n'
        else:
            entete = (b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n' + (b'Transfer-Encoding: chunked\r\n' if chunked else b'')
                      + b'\r\n')
        n_gga = 0
        pos = [43.9, 4.8]
        envoi = [entete]

        def repondre(g):
            nonlocal n_gga
            n_gga += 1
            sod, lat, lon = g
            if lat is not None:
                pos[0], pos[1] = lat, lon
            if montage == 'MUET':
                return
            if montage.startswith('BASE'):
                st, alat, alon = int(montage[4:]), 43.9 + int(montage[4:]) / 100, 4.8
            elif montage == 'VBS':
                st, alat, alon = 4000, round(pos[0] * 50) / 50, round(pos[1] * 50) / 50
            else:
                st = (int(math.floor(pos[0] * 20)) % 64) * 64 + int(math.floor(pos[1] * 20)) % 64
                alat, alon = math.floor(pos[0] * 20) / 20, math.floor(pos[1] * 20) / 20
            tow = int(round((JOUR_GPS * 86400 + sod + 18) * 1000)) % (7 * 86400000)
            corps = b''
            if montage == 'CRC' and n_gga % 3 == 0:
                corps += trame(b'\x3e\x80' + bytes(10), faux=True)
            corps += t1005(st, alat, alon) + t1074(st, tow)
            if n_gga % 4 == 1:
                corps += b'\x00\x55'  # octets hors trame
            if chunked:
                k = 1 + n_gga % 3
                coupe = [0] + sorted({(len(corps) * j) // k for j in range(1, k)}) + [len(corps)]
                corps = b''.join(b'%x\r\n' % (b - a) + corps[a:b] + b'\r\n' for a, b in zip(coupe, coupe[1:]) if b > a)
            envoi.append(corps)

        for x in tete.split('\r\n'):
            if x.lower().startswith('ntrip-gga:'):
                g = lire_gga(x.split(':', 1)[1].strip())
                if g:
                    repondre(g)
        ligne = reste
        vu_tete = any(x.lower().startswith('ntrip-gga:') for x in lignes)
        while True:
            while b'\n' in ligne:
                j = ligne.index(b'\n')
                l, ligne = ligne[:j].strip().decode('latin-1'), ligne[j + 1:]
                g = lire_gga(l)
                if g and vu_tete:
                    vu_tete = False  # même GGA que l'en-tête Ntrip-GGA, relue sur la connexion
                    continue
                if g:
                    repondre(g)
            if envoi:
                c.sendall(b''.join(envoi))
                envoi.clear()
            if montage == 'COUPE' and n_gga >= 3:
                if chunked:
                    c.sendall(b'0\r\n\r\n')
                return
            d = c.recv(4096)
            if not d:
                return
            ligne += d

    def fermer(self):
        self.fini = True
        try:
            self.s.close()
        except OSError:
            pass
        for c in self.ouvertes:
            try:
                c.close()
            except OSError:
                pass


# ---- 2. flottes contre le faux caster --------------------------------------------------------

def port_libre(i, cote):
    return 21000 + (2 * i + cote) % 10000


def tirer_flotte(rng, i):
    groupes = []
    reste = rng.randint(1, 8)
    while reste > 0:
        n = rng.randint(1, reste)
        reste -= n
        g = {'scenario': rng.choice(SCENARIOS[:11]), 'nombre': n,
             'centre': [round(rng.uniform(43.6, 44.3), 4), round(rng.uniform(4.3, 5.3), 4)],
             'rayon_km': rng.choice([0, 2, 10, 30]),
             'montage': rng.choice(['NEAR', 'NEAR', 'VBS', 'VBS', 'BASE11', 'BASE22'] + MONTAGES_FLUX
                                   + ([rng.choice(['INCONNU', 'FERME', 'SOURD'] + list(REPONSES))] if rng.random() < 0.3 else [])),
             'etalement_s': rng.choice([0, 0, 5, 30])}
        if rng.random() < 0.5:
            g['nom'] = f'groupe {len(groupes)}'
        if rng.random() < 0.3:
            g['gga_hz'] = rng.choice([0.2, 1, 5, 10])
        if rng.random() < 0.15:
            g['mot_de_passe'] = 'faux'
        if rng.random() < 0.3:
            g['graine'] = rng.randrange(1000)
        if rng.random() < 0.2:
            g['decalage_s'] = rng.choice([1, 10])
        if rng.random() < 0.2:
            g['sol_m'] = rng.choice([50, 300])
        groupes.append(g)
    echelle = rng.choice([20.0, 50.0, 100.0, 200.0])
    fl = {'graine': rng.randrange(10 ** 6), 'echelle_temps': echelle,
          'duree_max_s': rng.choice([d for d in (60, 120, 300, 600, 1200, 2400) if d / echelle <= 15]), 'connexions_par_s': rng.choice([5, 20, 100]),
          'rapport': 'R', 'detail': 'D.jsonl',
          'reconnexion_s': rng.choice([1, 2, 5]), 'silence_s': rng.choice([3, 10, 30]),
          'delai_connexion_s': rng.choice([2, 10])}
    if rng.random() < 0.2:
        fl['concurrence_max'] = rng.randint(1, 4)
    if rng.random() < 0.2:
        fl['paliers'] = sorted({rng.randint(1, 8) for _ in range(rng.randint(1, 3))})
        fl['palier_duree_s'] = rng.choice([2, 3])
    caster = {'hote': '127.0.0.1', 'port': 0, 'utilisateur': 'centipede', 'mot_de_passe': 'centipede'}
    if rng.random() < 0.1:
        caster['agent'] = 'NTRIP essai/1.0'
    return {'i': i, 'caster': caster, 'flotte': fl, 'garde': {'actif': False}, 'groupe': groupes}


def ecrire_toml(d):
    out = []
    for k in ('caster', 'flotte', 'garde'):
        out.append(f'[{k}]')
        out += [f'{a} = {toml_val(b)}' for a, b in d[k].items()]
    for g in d['groupe']:
        out.append('[[groupe]]')
        out += [f'{a} = {toml_val(b)}' for a, b in g.items()]
    return '\n'.join(out) + '\n'


MASQUES_PALIER = re.compile(r'^(cpu_machine_pct|mem_disponible_pct|rss_simulateur_mo)$')


def masquer(j):
    j = json.loads(j)
    j['simulateur'] = 'masqué'
    for p in j.get('paliers', []):
        for k in list(p):
            if MASQUES_PALIER.match(k):
                p[k] = 'masqué'
    return j


SIMU_MD = re.compile(r'^- Simulateur : .*$', re.M)


PALIER_MD = re.compile(r'^(\| \d+ \| \d+ \|(?: [^|]* \|){4}) [^|]* \| [^|]* \|$', re.M)


def masquer_md(t):
    t = SIMU_MD.sub('- Simulateur : masqué', t)
    return PALIER_MD.sub(r'\1 masqué | masqué |', t)


def proches(a, b, chemin=''):
    """Écarts entre deux rapports ; renvoie (écarts stricts, écarts admis de sommes flottantes)."""
    if isinstance(a, dict) and isinstance(b, dict):
        if list(a) != list(b):
            return [f'{chemin} : clés {list(a)} / {list(b)}'], []
        s, t = [], []
        for k in a:
            x, y = proches(a[k], b[k], f'{chemin}.{k}')
            s += x
            t += y
        return s, t
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            return [f'{chemin} : longueurs {len(a)} / {len(b)}'], []
        s, t = [], []
        for i, (x, y) in enumerate(zip(a, b)):
            u, v = proches(x, y, f'{chemin}[{i}]')
            s += u
            t += v
        return s, t
    if a == b and type(a) is type(b):
        return [], []
    if (isinstance(a, float) and isinstance(b, float) and chemin.rsplit('.', 1)[-1] in ('distance_km', 'heures_simulees')
            and abs(a - b) <= 1e-12 * max(abs(a), abs(b))):
        return [], [chemin]
    return [f'{chemin} : {a!r} / {b!r}'], []


def stats_flotte(rjson):
    try:
        j = json.loads(rjson)
        return {'rovers': j['rovers_lances'], 'octets': j['global']['octets'],
                'trames': sum(j['global']['trames'].values())}
    except (TypeError, KeyError, ValueError):
        return {}


CLES_PALIERS = ('caster', 'debut', 'echelle_temps', 'fin', 'arret_securite', 'rovers_prevus', 'rovers_lances',
                'descripteurs')


def reduit(v):
    """Valeur réduite à sa forme (ce que compare la forme() des flottes à paliers)."""
    if isinstance(v, dict):
        return {k: reduit(w) for k, w in v.items()}
    if isinstance(v, list):
        return [reduit(w) for w in v]
    if isinstance(v, bool) or v is None:
        return v
    return 0 if isinstance(v, (int, float)) else ''


def releve_flotte(f, r):
    """Relevé gardé du côté Rust d'une flotte : ce que un_cas_flotte compare, sous la forme où elle
    le compare (voir la docstring du module) ; textes en clair, statistiques du rapport d'origine."""
    code, out, err, fichiers, port = r
    p = str(port)
    tx = {n: (None if x is None else txt(x).replace(p, 'PORT')) for n, x in fichiers.items()}
    stats = stats_flotte(fichiers.get('R.json'))
    if f['flotte'].get('paliers'):
        # octets et trames d'une flotte à paliers : pas reproductibles (Rust contre lui-même), hors
        # des totaux affichés ; seuls ses rovers lancés (clé comparée) y comptent
        stats = {k: v for k, v in stats.items() if k == 'rovers'}
        if tx['R.json'] is not None:
            j = json.loads(tx['R.json'])
            g = reduit(j)
            for k in CLES_PALIERS:
                g[k] = j[k]
            for gp, jp in zip(g.get('paliers', []), j.get('paliers', [])):
                gp['cible'], gp['lances'] = jp['cible'], jp['lances']
            tx['R.json'] = json.dumps(g, ensure_ascii=False, indent=2)
        for n in ('R.md', 'D.jsonl'):
            if tx[n] is not None:
                tx[n] = '(non comparé : flotte à paliers)'
        sortie = '(non comparée : flotte à paliers)'
    else:
        if tx['R.json'] is not None:
            tx['R.json'] = re.sub(r'"simulateur": \{[^}]*\}', '"simulateur": {}', tx['R.json'])
        if tx['R.md'] is not None:
            tx['R.md'] = masquer_md(tx['R.md'])
        if tx['D.jsonl'] is not None:
            tx['D.jsonl'] = '\n'.join(sorted(tx['D.jsonl'].split('\n')))
        sortie = masquer_md(txt(out).replace(p, 'PORT'))
    return [code, sortie, err, tx, stats]


# Écart déclaré de gnss-sim C (24/12/2026). Le détail inclut le temps perdu
# avant la tentative, les coupures finales et celles après la 64e reconnexion.
# Le témoin Rust est inchangé. Valider chaque ajout puis garder strictement les
# octets historiques, y compris les temps de reconnexion.
AJOUT_SERVICE = re.compile(
    r',"coupures_plus_10s":([0-9]+),"coupure_max_ms":([0-9.eE+-]+)(?=,"gga_envoyees":)')


def detail_historique(ligne):
    if not ligne:
        return ligne
    r = json.loads(ligne)
    n, ms = r.get('coupures_plus_10s'), r.get('coupure_max_ms')
    if (type(n) is not int or n < 0 or type(ms) not in (int, float)
            or not math.isfinite(ms) or ms < 0 or (ms > 10000) != (n > 0)):
        raise ValueError('compteurs de coupure absents ou incohérents')
    ancien, nb = AJOUT_SERVICE.subn('', ligne)
    if nb != 1 or '"coupures_plus_10s":' in ancien or '"coupure_max_ms":' in ancien:
        raise ValueError('ajout absent, déplacé ou répété')
    return ancien


def un_cas_flotte(banc, f, t, oracle_caster):
    d = Path(tempfile.mkdtemp(dir=t))

    def lancer(cote):
        dc = d / str(cote)
        dc.mkdir()
        port = port_libre(f['i'], cote)
        cfg = json.loads(json.dumps(f))
        cfg.pop('i')
        cfg['caster']['port'] = port
        (dc / 'f.toml').write_text(ecrire_toml(cfg))
        cs = FauxCaster(port)
        p = banc.lancer(cote, ['flotte', 'f.toml'], dc)
        code, out, err = banc.finir(p, 120 * banc.lent)
        cs.fermer()
        fichiers = {}
        for n in ('R.json', 'R.md', 'D.jsonl'):
            fichiers[n] = (dc / n).read_bytes() if (dc / n).exists() else None
        return (code, out, banc.messages(err).replace(str(port), 'PORT'), fichiers, port)
    code, sortie, err, tx, stats = banc.rust(cle_de('flotte', f), lambda: releve_flotte(f, lancer(0)))
    enc = lambda x: None if x is None else x.encode('utf-8', 'surrogateescape')  # noqa: E731
    a = (code, enc(sortie), err, {n: enc(x) for n, x in tx.items()}, 'PORT')
    b = lancer(1)
    diffs, admis = [], []
    if a[0] != b[0]:
        diffs.append(f'code {a[0]!r} / {b[0]!r}')
    if a[2] != b[2]:
        diffs.append(f'messages\n  R: {a[2][:900]!r}\n  C: {b[2][:900]!r}')
    for n in ('R.json', 'R.md', 'D.jsonl'):
        x, y = a[3][n], b[3][n]
        if (x is None) != (y is None):
            diffs.append(f'{n} présent {x is not None} / {y is not None}')
            continue
        if x is None:
            continue
        if n == 'D.jsonl':
            try:
                y = '\n'.join(detail_historique(l) for l in txt(y).split('\n')).encode('utf-8', 'surrogateescape')
            except (ValueError, AttributeError, OverflowError):
                diffs.append('D.jsonl : détail des coupures absent, répété ou incohérent')
                continue
        x, y = txt(x).replace(str(a[4]), 'PORT'), txt(y).replace(str(b[4]), 'PORT')
        if banc.vg:
            # valgrind garde 12 descripteurs pour lui et montre une limite plus basse au programme
            y = re.sub(r'limite \d+ \(dure \d+\)', 'limite 20000 (dure 20000)', y)
            y = re.sub(r'"(souple_avant|souple|dur)": \d+', lambda m: f'"{m.group(1)}": 20000', y)
            x = re.sub(r'limite \d+ \(dure \d+\)', 'limite 20000 (dure 20000)', x)
            x = re.sub(r'"(souple_avant|souple|dur)": \d+', lambda m: f'"{m.group(1)}": 20000', x)
        if n == 'R.json' and f['flotte'].get('paliers'):
            # Paliers : l'oracle n'est pas reproductible contre lui-même (fin de palier et pas des
            # rovers dans le même pas d'horloge, ordre des tâches tokio) ; comparés la forme du
            # rapport et ce qui ne dépend pas de cet ordre.
            jx, jy = masquer(x), masquer(y)
            def forme(v):
                if isinstance(v, dict):
                    return {k: forme(w) for k, w in v.items()}
                if isinstance(v, list):
                    return [forme(w) for w in v]
                return type(v).__name__ if not isinstance(v, (int, float)) or isinstance(v, bool) else 'nombre'
            if forme(jx) != forme(jy):
                diffs.append('R.json : forme différente (paliers)')
            for k in ('caster', 'debut', 'echelle_temps', 'fin', 'arret_securite', 'rovers_prevus', 'rovers_lances',
                      'descripteurs'):
                if jx[k] != jy[k]:
                    diffs.append(f'R.json {k} : {jx[k]!r} / {jy[k]!r}')
            if [(p['cible'], p['lances']) for p in jx['paliers']] != [(p['cible'], p['lances']) for p in jy['paliers']]:
                diffs.append(f'R.json paliers : {jx["paliers"]!r} / {jy["paliers"]!r}')
            admis.append('paliers')
            break
        if n == 'R.json':
            s, t2 = proches(masquer(x), masquer(y))
            diffs += [f'R.json {e}' for e in s[:8]]
            admis += t2
            if not s and not t2:
                # forme exacte du texte (ordre des champs, écriture des nombres), mesures masquées
                xm = re.sub(r'"simulateur": \{[^}]*\}', '', x)
                ym = re.sub(r'"simulateur": \{[^}]*\}', '', y)
                xm = re.sub(r'"(cpu_machine_pct|mem_disponible_pct|rss_simulateur_mo)": [^,\n]*', '', xm)
                ym = re.sub(r'"(cpu_machine_pct|mem_disponible_pct|rss_simulateur_mo)": [^,\n]*', '', ym)
                if xm != ym:
                    diffs.append('R.json : texte différent (mêmes valeurs)')
        elif n == 'R.md':
            xm, ym = masquer_md(x), masquer_md(y)
            if xm != ym:
                if admis:
                    admis.append('R.md (sommes)')
                    xl, yl = xm.split('\n'), ym.split('\n')
                    if len(xl) != len(yl) or sum(u != v for u, v in zip(xl, yl)) > 2:
                        diffs.append('R.md : plus que les sommes')
                else:
                    xl, yl = xm.split('\n'), ym.split('\n')
                    ecarts = [(u, v) for u, v in zip(xl, yl) if u != v][:4]
                    diffs.append(f'R.md : {ecarts}')
        else:
            # une ligne par rover, dans l'ordre où les rovers finissent (dans le même pas
            # d'horloge, ordre des tâches tokio) : comparées triées
            xl, yl = sorted(x.split('\n')), sorted(y.split('\n'))
            if xl != yl:
                from itertools import zip_longest
                ecarts = [(k + 1, u, v) for k, (u, v) in enumerate(zip_longest(xl, yl)) if u != v][:3]
                diffs.append(f'D.jsonl : {len(xl)} / {len(yl)} lignes, {ecarts}')
    if a[1] != b[1] and 'paliers' not in admis:
        xo, yo = masquer_md(txt(a[1]).replace(str(a[4]), 'PORT')), masquer_md(txt(b[1]).replace(str(b[4]), 'PORT'))
        if banc.vg:
            xo, yo = (re.sub(r'limite \d+ \(dure \d+\)', 'limite L', z) for z in (xo, yo))
        if xo != yo and not admis:
            diffs.append('sortie différente')
    return diffs, admis, stats


# ---- 3. arrêt de sécurité, 4. rover seul --------------------------------------------------------

def cas_garde(banc, t, oracle_caster, i):
    """Le caster factice surveillé (cible_pid), plafond de mémoire 0 Mo : arrêt, code 3."""
    f = tirer_flotte(random.Random(i), 9000 + i)
    f['flotte']['echelle_temps'] = 20.0
    f['flotte']['duree_max_s'] = 600
    d = Path(tempfile.mkdtemp(dir=t))
    cles = ('arret_securite', 'fin', 'rovers_prevus', 'caster', 'debut', 'echelle_temps')

    def lancer(cote):
        dc = d / str(cote)
        dc.mkdir()
        port = port_libre(9000 + i, cote)
        fc = FauxCaster(port)
        cs = subprocess.Popen(['sleep', '600'], stdin=subprocess.DEVNULL)  # processus surveillé
        cfg = json.loads(json.dumps(f))
        cfg.pop('i')
        cfg['caster']['port'] = port
        cfg['garde'] = {'actif': True, 'max_cpu_pct': 100, 'min_mem_disponible_pct': 0, 'cible_pid': cs.pid,
                        'cible_rss_max_mo': 0, 'periode_s': 1}
        (dc / 'f.toml').write_text(ecrire_toml(cfg))
        p = banc.lancer(cote, ['flotte', 'f.toml'], dc)
        code, out, err = banc.finir(p, 120 * banc.lent)
        cs.kill()
        cs.wait()
        fc.fermer()
        e = banc.messages(err).replace(str(port), 'PORT').replace(str(cs.pid), 'PID')
        e = re.sub(r'\d+(\.\d+)? Mo', 'N Mo', e)
        j = masquer((dc / 'R.json').read_text().replace(str(port), 'PORT').replace(str(cs.pid), 'PID'))
        j['arret_securite'] = re.sub(r'\d+(\.\d+)? Mo', 'N Mo', j['arret_securite'] or '')
        j['fin'] = re.sub(r'\d+(\.\d+)? Mo', 'N Mo', j['fin'])
        return [code, e, {k: j[k] for k in cles}]
    # rapport réduit aux clés comparées (le reste dépend de l'instant de l'arrêt)
    res = [banc.rust(cle_de('garde', i, f), lambda: lancer(0)), lancer(1)]
    diffs = []
    if res[0][0] != res[1][0] or res[0][0] != 3:
        diffs.append(f'code {res[0][0]!r} / {res[1][0]!r}')
    if res[0][1] != res[1][1]:
        diffs.append(f'messages\n  R: {res[0][1][:900]!r}\n  C: {res[1][1][:900]!r}')
    # le nombre de rovers lancés et leurs mesures dépendent de l'instant de l'arrêt : comparés seulement
    # la raison, la fin et la présence du rapport
    for k in cles:
        if res[0][2][k] != res[1][2][k]:
            diffs.append(f'R.json {k} : {res[0][2][k]!r} / {res[1][2][k]!r}')
    return diffs


def cas_rover_seul(banc, t, oracle_caster, i, rng):
    d = Path(tempfile.mkdtemp(dir=t))
    sc = rng.choice(SCENARIOS)
    montage = rng.choice(MONTAGES_FLUX + ['INCONNU', 'R503', 'SOURD', 'FERME'])
    mdp = rng.choice(['centipede', 'centipede', 'faux'])
    duree = rng.choice(['3', '5', '0', '2.5'])

    def lancer(cote):
        dc = d / str(cote)
        dc.mkdir()
        port = port_libre(8000 + i, cote)
        cs = FauxCaster(port)
        p = banc.lancer(cote, ['rover', '127.0.0.1', str(port), montage, 'centipede', mdp, duree, sc], dc)
        code, out, err = banc.finir(p, 60 * banc.lent)
        cs.fermer()
        return [code, txt(out), banc.messages(err).replace(str(port), 'PORT')]
    res = [banc.rust(cle_de('rover', i, sc, montage, mdp, duree), lambda: lancer(0)), lancer(1)]
    diffs = []
    if res[0] != res[1]:
        diffs.append(f'rover {sc} {montage} {mdp} {duree}\n  R: {res[0]!r}\n  C: {res[1]!r}')
    return diffs


ARGS_FAUX = [['flotte'], ['flotte', 'a', 'b'], ['flotte', '--sans-garde'], ['rover', '127.0.0.1', '1', 'M', 'u', 'p', '5', 'inconnu'],
             ['rover', '127.0.0.1', 'x', 'M', 'u', 'p', '5', 'tracteur'], ['rover', '127.0.0.1', '1', 'M', 'u', 'p', 'x', 'tracteur'],
             ['rover', '127.0.0.1', '70000', 'M', 'u', 'p', '5', 'drone'], ['rover', '127.0.0.1', '1', 'M', 'u', 'p', '5', 'drone', 'x'],
             ['rover', '127.0.0.1', '1', 'M', 'u', 'p', 'nan', 'avion'], ['rover', '127.0.0.1', '+1', 'M', 'u', 'p', '-1', 'Géomètre'],
             ['rover', '127.0.0.1', '1', 'M', 'u', 'p', '1e400', 'train']]


def cas_args(banc, t):
    diffs = []
    for a in ARGS_FAUX:
        d = Path(tempfile.mkdtemp(dir=t))

        def lancer(cote):
            p = banc.lancer(cote, a, d, horloge=False, isole=True)
            code, out, err = banc.finir(p, 10 * banc.lent)
            return [code, txt(out), banc.messages(err)]
        res = [banc.rust(cle_de('args', a), lambda: lancer(0)), lancer(1)]
        if res[0] != res[1]:
            diffs.append(f'{a}\n  R: {res[0]!r}\n  C: {res[1]!r}')
    return diffs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--horloge', required=True)
    ap.add_argument('--cas', type=int, default=3000)
    ap.add_argument('--flottes', type=int, default=60)
    ap.add_argument('--graine', type=int, default=20261215)
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    a = ap.parse_args()
    gel = Gel(a.gel) if a.gel else None
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] if a.valgrind else []
    oracle = str(Path(a.oracle).resolve())
    echecs = 0
    with tempfile.TemporaryDirectory(prefix='cmp-flotte-') as t:
        racine = Path(t)
        (racine / 'gnss-sim').symlink_to(oracle)
        banc = Banc(racine, os.path.abspath(a.c), str(Path(a.horloge).resolve()), vg, gel)
        banc.lent = 4 if vg else 1
        # 1. fichiers
        cas = tirer_cas_fichiers(a.cas, a.graine)
        sortes = {}
        with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs * 2) as ex:
            futs = [ex.submit(un_cas_fichier, banc, c, t) for c in cas]
            for c, f in zip(cas, futs):
                diffs, sorte = f.result()
                sortes[sorte] = sortes.get(sorte, 0) + 1
                if diffs:
                    echecs += 1
                    print(f'ÉCART fichier {c["i"]} ({c["ext"]}, {c["opts"]}) : {c["corps"][:400]!r}')
                    for d in diffs[:4]:
                        print('   ', d[:1500])
                    sys.stdout.flush()
        print(f'fichiers de flotte : {len(cas)} cas ({sortes}), {echecs} écart(s)')
        d = cas_args(banc, t)
        for x in d:
            print('ÉCART arguments', x[:1500])
        echecs += len(d)
        print(f'arguments : {len(ARGS_FAUX)} cas, {len(d)} écart(s)')
        # 2. flottes
        rng = random.Random(a.graine + 1)
        flottes = [tirer_flotte(rng, i) for i in range(a.flottes)]
        n_ech, n_adm, n_pal, tot = 0, 0, 0, {'rovers': 0, 'octets': 0, 'trames': 0}
        with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
            futs = [ex.submit(un_cas_flotte, banc, f, t, str(racine / 'gnss-sim')) for f in flottes]
            for f, fu in zip(flottes, futs):
                diffs, admis, st = fu.result()
                for k in tot:
                    tot[k] += st.get(k, 0)
                if 'paliers' in admis:
                    n_pal += 1
                elif admis:
                    n_adm += 1
                if diffs:
                    n_ech += 1
                    print(f'ÉCART flotte {f["i"]} : {json.dumps(f, ensure_ascii=False)[:600]}')
                    for d in diffs[:8]:
                        print('   ', d[:1500])
                    sys.stdout.flush()
        echecs += n_ech
        print(f'flottes : {len(flottes)} cas, {tot["rovers"]} rovers, {tot["octets"]} octets, {tot["trames"]} trames, '
              f'{n_adm} avec sommes flottantes au dernier bit près (ordre de fin des tâches tokio), '
              f'{n_pal} à paliers (forme et cibles seulement), {n_ech} écart(s)')
        # 3. garde, 4. rover seul
        n_g = 0
        for i in range(2 if vg else 4):
            d = cas_garde(banc, t, str(racine / 'gnss-sim'), i)
            for x in d:
                print('ÉCART garde', x[:1500])
            n_g += bool(d)
        echecs += n_g
        print(f'arrêt de sécurité : {2 if vg else 4} cas, {n_g} écart(s)')
        rng = random.Random(a.graine + 2)
        n_r = 0
        nr = 6 if vg else 24
        with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
            futs = [ex.submit(cas_rover_seul, banc, t, str(racine / 'gnss-sim'), i, random.Random(rng.random())) for i in range(nr)]
            for fu in futs:
                d = fu.result()
                for x in d:
                    print('ÉCART', x[:1500])
                n_r += bool(d)
        echecs += n_r
        print(f'rover de métier seul : {nr} cas, {n_r} écart(s)')
    defauts = gel.fin() if gel else []
    for x in defauts:
        print('DÉFAUT ' + x)
    print(f'total : {echecs} écart(s)')
    return 1 if echecs or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
