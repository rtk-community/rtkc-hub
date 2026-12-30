#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""survey.rs et `gnss-ppp post` / `gnss-ppp survey` (Rust, oracle-gnss) contre src/survey.c,
src/ppp_post.c et src/ppp_main.c (C, mh-ppp et mh-survey-cli), au bit près. Graine fixe.

1. Jeux simulés : le vrai gnss-sim (`hub-gnss-oracle` lancé par un lien nommé gnss-sim, commande
   `files`) écrit des RINEX (observations, éphémérides), SP3, CLK, BIA et un enregistrement RTCM,
   pour des lieux, durées, cadences, graines et hauteurs d'antenne tirés. Sur chaque jeu, les deux
   programmes reçoivent les MÊMES commandes `post` (RINEX ou RTCM, avec ou sans produits précis,
   modes, fenêtres, constellations, options fausses) et `survey` (produits fournis, dépôt manuel,
   produits absents, antennes de fichiers ANTEX tirés, hauteur d'ARP, options fausses). Comparés :
   code de sortie, sortie standard, erreurs, fichiers --json et --csv, octet par octet ; seule
   la durée de calcul (`elapsed_s`) est retirée.
   Jamais de téléchargement ici : SURVEY_DOWNLOAD=0 (le C irait sur Internet, l'oracle sur le
   miroir local).

2. Calculs sans réseau (mh-survey-cli et les commandes survey_* de l'oracle) : jours couverts et
   URL de toutes les familles (survey_days), résultat publié à partir de résumés tirés
   (survey_assemble : solutions fixées ou non, antennes, calibrations partielles, hauteur d'ARP,
   produits rapides, sans biais, sessions courtes, réels spéciaux), dépôt manuel (survey_manual :
   noms tirés, casse, jours manquants).

3. Téléchargements contre un faux serveur HTTP sur 127.0.0.1:18573 (les URL des familles y sont
   réécrites des deux côtés, voir oracle-gnss/build.rs) : fichiers présents ou non, en .gz ou
   non, gzip à plusieurs membres, en-têtes gzip complets, gzip abîmé (en-tête, données, somme de
   contrôle, fin), pages HTML ou trop courtes servies en 200, erreurs 404 et 500, redirections ;
   survey_fetch (un fichier) et survey_find (recherche complète, finaux seuls ou non, avec un
   dossier de produits propre à chaque programme). Comparés : réponses et fichiers écrits.

4. Écart voulu « antennes_satellite » (banc/ecarts_c.json) : le C applique la variation du centre de
   phase des antennes de satellite, le Rust non. Avec une variation nulle les deux rendent la même
   chose ; avec une variation, le Rust ne change pas et le C s'écarte dans la limite déclarée. Oracle
   vivant seulement (pas avec --gel).

5. Les tables des autres cas n'ont l'antenne d'aucun satellite. Le C le dit (`post`) ou refuse le levé (`survey`) ; le
   Rust ne disait rien. Au rejeu, les 8 lancements concernés sont comparés à la réponse du C, enregistrée à la place de
   celle du Rust (liste et raison : tests/reference-rust/oracle-effets/LISEZ-MOI). Chaque levé refusé est refait avec
   une table complète (leve_table_complete) : même réponse que le Rust, position proche de la vraie. Contre l'oracle
   vivant, ces lancements restent des écarts.

    python3 -I tools/compare_survey.py --oracle …/hub-gnss-oracle --c build/mh-ppp-san \
        --cli build/mh-survey-san
"""
import argparse
import http.server
import json
import math
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import zlib
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402
import essai_antenne_satellite as eas  # noqa: E402
from compare_gnss import gz_fixe  # noqa: E402
from compare_gnss_sim import entrees_du_releve  # noqa: E402
from rust_fige import Gel, ProgFige, cle_cas, forme, sans_racine  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'c_port' / 'tools'))
import corpus_igs_norme as igs  # noqa: E402

PORT = 18573
ELAPSED = re.compile(rb'"elapsed_s":\s*[-0-9.eE+]+')
SPECIAUX = [float('nan'), float('inf'), float('-inf'), -0.0, 0.0]


def env_propre(**extra):
    """Environnement sans mandataire (les clients HTTP iraient sinon vers lui) ni PPP_ANTEX."""
    e = {k: v for k, v in os.environ.items()
         if k.lower() not in ('http_proxy', 'https_proxy', 'all_proxy', 'no_proxy', 'ppp_antex',
                              'survey_dir', 'survey_download')}
    e['ASAN_OPTIONS'] = 'detect_leaks=1'
    e.update({k: v for k, v in extra.items() if v is not None})
    return e


def norm(b):
    return ELAPSED.sub(b'"elapsed_s": X', b)


class Banc:
    def __init__(self, oracle, c, vg, racine, gel=None):
        self.oracle, self.c, self.vg, self.racine = oracle, c, vg, racine
        self.gel = gel
        self.cas = 0
        self.ecarts = 0
        self.transposes = 0

    def ecart(self, quoi, a, b):
        self.ecarts += 1
        if self.ecarts <= 30:
            print(f'ÉCART {quoi}\n  Rust : {a[:600]!r}\n  C    : {b[:600]!r}')

    def lancer(self, args, env, sorties=(), prep=None):
        """Mêmes arguments aux deux ; `sorties` : noms de fichiers (relatifs au dossier de
        travail de chaque programme) à comparer ; `prep(dossier)` le prépare."""
        self.cas += 1

        def un(k, prog):
            d = self.racine / f'travail{k}'
            shutil.rmtree(d, ignore_errors=True)
            d.mkdir()
            if prep:
                prep(d)
            e = dict(env)
            if 'SURVEY_DIR' in e:
                e['SURVEY_DIR'] = str(d / e['SURVEY_DIR'])
            p = subprocess.run(prog + args, cwd=d, env=e, capture_output=True, timeout=1200)
            fichiers = []
            for s in sorties:
                f = d / s
                fichiers.append(norm(f.read_bytes()) if f.exists() else None)
            # Dossier du passage remplacé des deux côtés (relevé du Rust figé, sans_racine).
            return sans_racine([p.returncode, norm(p.stdout), p.stderr, fichiers], self.racine)
        rust = lambda: un(0, [self.oracle])  # noqa: E731
        cle = cle_cas(self.cas, args, env, self.racine, list(sorties), prep.__name__ if prep else None) if self.gel else None
        r = self.gel.rust(cle, rust) if self.gel else rust()
        # Le C lit les corrections IGS SSR dans la disposition de la norme (c_port/tools/corpus_igs_norme.py).
        rtcm = {Path(a): Path(a).read_bytes() for a in args if a.endswith('.rtcm') and Path(a).is_file()}
        for f, b in rtcm.items():
            f.write_bytes(igs.trames(b))
            self.transposes += f.read_bytes() != b
        c = un(1, self.vg + [self.c])
        for f, b in rtcm.items():
            f.write_bytes(b)
        res = [r, forme(c) if self.gel else c]
        (ro, so, eo, fo), (rc, sc, ec, fc) = res
        quoi = ' '.join(args)[:300]
        if ro != rc:
            self.ecart(f'code de sortie ({quoi})', str(ro), str(rc))
            print(f'  erreurs Rust : {eo[-400:]!r}\n  erreurs C    : {ec[-400:]!r}')
        elif so != sc:
            self.ecart(f'sortie ({quoi})', so, sc)
        elif eo != ec:
            self.ecart(f'erreurs ({quoi})', eo, ec)
        else:
            for s, a, b in zip(sorties, fo, fc):
                if a != b:
                    self.ecart(f'fichier {s} ({quoi})', a or b'<absent>', b or b'<absent>')
                    break
        return ec


# ------------------------------------------------------------------ 1. jeux simulés

FREQS = [['G01', 'G02'], ['G01', 'G02', 'G05', 'E01', 'E05'], ['G01'], ['G02'], ['E01', 'E05'],
         ['G01', 'G02', 'E01']]
ANTENNES = ['TRM59800.00     NONE', 'TRM59800.00     SCIS', 'LEIAR20         LEIM', 'SEPCHOKE_B3E6   SPKE',
            'TRM57971.00     NONE']


def antex(d, rnd):
    d.mkdir(parents=True, exist_ok=True)
    chemins = []
    for k in range(rnd.randint(1, 3)):
        txt = cg.ANTEX_TETE
        for nom in ANTENNES:
            if rnd.random() < 0.7:
                txt += '                                                            START OF ANTENNA\n'
                txt += f'{nom:<20}{"":<20}                    TYPE / SERIAL NO\n'
                for fq in rnd.choice(FREQS):
                    n, e, u = (round(rnd.uniform(-5, 5), 2), round(rnd.uniform(-5, 5), 2),
                               round(rnd.uniform(40, 160), 2))
                    txt += (f'   {fq}                                                      START OF FREQUENCY\n'
                            f'{n:10.2f}{e:10.2f}{u:10.2f}                              NORTH / EAST / UP\n'
                            f'   {fq}                                                      END OF FREQUENCY\n')
                txt += '                                                            END OF ANTENNA\n'
        p = d / f'a{k}.atx'
        p.write_text(txt)
        chemins.append(str(p))
    return chemins


def jeu(sim, d, rnd, k):
    duree = rnd.choice([1800, 3600, 5400, 7200]) if k else 3600
    pas = rnd.choice([15, 30, 30, 60])
    opts = [f'lat={rnd.uniform(-60, 70):.4f}', f'lon={rnd.uniform(-180, 180):.4f}',
            f'h={rnd.uniform(0, 1500):.1f}']
    if rnd.random() < 0.5:
        opts.append(f'arp_h={rnd.uniform(0, 2):.4f}')
    if rnd.random() < 0.3:
        opts.append(f'marker=B{k:03d}')
    subprocess.run([str(sim), 'files', str(d), str(duree), str(pas), str(rnd.randint(1, 10 ** 6))] + opts,
                   check=True, capture_output=True, env=env_propre(), timeout=600)


def blq(d, rnd):
    """Fichier BLQ (format d'Onsala) : stations des jeux, un bloc cassé."""
    t = '$$ essai\n'
    for nom in ['SIM0', 'B000', 'B003', 'B007', 'ONSA']:
        t += f'  {nom}\n'
        for ligne in range(6):
            t += ''.join(f' {rnd.uniform(0, 0.01):.5f}' if ligne < 3 else f' {rnd.uniform(-180, 180):6.1f}'
                         for _ in range(11)) + '\n'
    t += '  CASSE\n .001 .002\n'
    p = d / 'site.blq'
    p.write_text(t)
    return str(p)


def variantes_post(rnd, j, fblq):
    o, n, s, c, b, r = (f'{j}/sim.{x}' for x in ['obs', 'nav', 'sp3', 'clk', 'bia', 'rtcm'])
    prec = ['--sp3', s, '--clk', c]
    v = [
        ['--obs', o, '--nav', n] + prec + ['--bia', b, '--blq', fblq],
        ['--obs', o, '--nav', n] + prec + ['--blq', fblq, '--blq-station', rnd.choice(['onsa', 'XXXX', 'sim0']),
                                           '--pole', '0.152,0.371'],
        ['--obs', o, '--blq', 'absent.blq'],
        ['--obs', o, '--nav', n] + prec + ['--bia', b],
        ['--obs', o, '--nav', n] + prec,
        ['--obs', o, '--nav', n],
        ['--rtcm', r],
        ['--rtcm', r] + prec + ['--bia', b],
        ['--obs', o, '--nav', n] + prec + ['--bia', b, '--mode', rnd.choice(['kinematic', 'kinematic=0.5'])],
        ['--obs', o, '--nav', n] + prec + ['--bia', b, '--no-ar', '--systems', rnd.choice(['G', 'E', 'G,E', 'G,E,R'])],
        ['--obs', o, '--nav', n] + prec + ['--bia', b, '--elev', str(rnd.choice([5, 15, 30])), '--decimate',
                                           str(rnd.choice([30, 60, 120]))],
        ['--obs', o, '--nav', n] + prec + ['--ar', '--ref', '4583281.3,385314.2,4404099.5'],
        ['--obs', o] + prec + ['--atx', 'absent.atx'],
        ['--obs', o, '--nav', n, '--mode', 'fixed=4583281.3,385314.2,4404099.5'],
        ['--obs', o, '--elev'],
        ['--obs', o, '--mode', 'immobile'],
        ['--obs', o, '--systems', 'X'],
        ['--obs', 'absent.obs'],
        ['--obs', o, '--pole', '0.1'],
        ['--obs', o, '--nav', n, '--inconnue', '1'],
        [],
    ]
    rnd.shuffle(v)
    return v


def jeux(banc, sim, rnd, n_jeux):
    for k in range(n_jeux):
        j = banc.racine / f'jeu{k}'
        jeu(sim, j, rnd, k)
        if banc.gel and not banc.gel.enregistrer:
            # Au rejeu, redonner au C les mêmes entrées qu’au témoin, jusqu’au
            # nom du logiciel dans les en-têtes RINEX et SP3 du simulateur.
            # La clé couvre tous les octets des entrées. Les sorties restent intactes.
            entrees_du_releve([j])
            # Et jusqu'au bit de l'en-tête des orbites IGS SSR que le Rust place autrement (lancer le remet pour le C).
            (j / 'sim.rtcm').write_bytes(igs.trames((j / 'sim.rtcm').read_bytes(), retour=True))
        atx = antex(banc.racine / f'atx{k}', rnd)
        fblq = blq(banc.racine, rnd)
        for a in variantes_post(rnd, j, fblq)[:10]:
            sorties = []
            if rnd.random() < 0.5 and a:
                a = a + ['--json', 'sortie.json']
                sorties.append('sortie.json')
            if rnd.random() < 0.4 and a:
                a = a + ['--csv', 'sortie.csv']
                sorties.append('sortie.csv')
            if rnd.random() < 0.2:
                a = a + ['--quiet']
            banc.lancer(['post'] + a, env_propre(), sorties)
        # levés
        o, n, s, c, b, r = (f'{j}/sim.{x}' for x in ['obs', 'nav', 'sp3', 'clk', 'bia', 'rtcm'])
        for v in range(4):
            a = ['survey', '--obs', o, '--nav', n]
            env = env_propre(SURVEY_DIR='leves', SURVEY_DOWNLOAD='0')
            choix = rnd.random()
            prep = None
            if choix < 0.5:
                a += ['--sp3', s, '--clk', c] + (['--bia', b] if rnd.random() < 0.7 else [])
            elif choix < 0.8:
                prep = depot_manuel(s, c, b if rnd.random() < 0.6 else None)
            if rnd.random() < 0.7:
                a += ['--atx', rnd.choice(atx)]
            if rnd.random() < 0.7:
                a += ['--antenna', rnd.choice(ANTENNES + ['ADVNULLANTENNA', 'INCONNUE X', '  '])]
            if rnd.random() < 0.6:
                a += ['--arp-height', rnd.choice(['1.5', '0', '2.0315', '-0.1', 'abc', '1e3'])]
            if rnd.random() < 0.3:
                a += ['--json', 'leve.json']
            if rnd.random() < 0.05:
                a += ['--inconnue']
            erreurs = banc.lancer(a, env, ['leve.json'], prep)
            if "n'a l'antenne d'aucun satellite" in erreurs.decode() and '--sp3' in a:
                # Jeu enregistré : une heure, position connue à 5 cm. Jeux tirés : parfois une demi-heure sans biais.
                leve_table_complete(banc, a, env, j, banc.racine / f'complete{k}-{v}', 0.06 if banc.gel else 0.5)
        # RTCM : --start et --end obligatoires
        debut = rnd.choice(['2026-10-31T10:00:00Z', '2026-10-31T10:00:00.5Z', '2026-10-31T12:00:00+02:00',
                            '2026-10-31t10:00:00z', 'demain', '2026-10-31T10:00:00'])
        banc.lancer(['survey', '--rtcm', r, '--start', debut, '--end', '2026-10-31T11:00:00Z', '--sp3', s,
                     '--clk', c], env_propre(SURVEY_DIR='leves', SURVEY_DOWNLOAD='0'), [])
        banc.lancer(['survey', '--rtcm', r], env_propre(SURVEY_DIR='leves', SURVEY_DOWNLOAD='0'), [])
        shutil.rmtree(j, ignore_errors=True)
        print(f'jeu {k} : {banc.cas} cas, {banc.ecarts} écarts', flush=True)


def leve_table_complete(banc, args, env, j, dossier, limite_m):
    """Le même levé que `args`, refusé faute d'antenne de satellite, avec une table qui les a toutes (et l'antenne
    déclarée, si aucune table ne l'avait), aux corrections nulles comme dans le monde simulé. Même réponse que le Rust,
    octet pour octet sauf la promesse de précision, et position à moins de `limite_m` de la vraie."""
    a = list(args)
    if '--json' in a:
        del a[a.index('--json'):a.index('--json') + 2]
    donnee = Path(a[a.index('--atx') + 1]).read_text() if '--atx' in a else ''
    if re.search(r'(?m)^.{20}[A-Z]\d\d .{36}TYPE / SERIAL NO', donnee):
        banc.ecart('levé refusé alors que la table a des satellites', donnee, '')
    t = donnee or cg.ANTEX_TETE
    antenne = a[a.index('--antenna') + 1] if '--antenna' in a else ''
    if antenne.strip() and not donnee:
        vide = ' ' * 60
        t += (f'{vide}START OF ANTENNA\n{antenne:<60}TYPE / SERIAL NO\n'
              + ''.join(f'{f"   {f}":<60}START OF FREQUENCY\n{0:10.2f}{0:10.2f}{0:10.2f}{"":<30}NORTH / EAST / UP\n'
                        f'{f"   {f}":<60}END OF FREQUENCY\n' for f in ('G01', 'G02', 'G05', 'E01', 'E05'))
              + f'{vide}END OF ANTENNA\n')
    dossier.mkdir()
    table = dossier / 'a.atx'
    table.write_text(t + eas.table(0).split('END OF HEADER\n', 1)[1])
    if donnee:
        a[a.index('--atx') + 1] = str(table)
    else:
        a += ['--atx', str(table)]

    def un(prog):
        e = dict(env, SURVEY_DIR=str(dossier / 'leves'))
        p = subprocess.run(prog + a, cwd=dossier, env=e, capture_output=True, timeout=1200)
        return sans_racine([p.returncode, norm(p.stdout), p.stderr], banc.racine)
    rust = lambda: un([banc.oracle])  # noqa: E731
    ro = banc.gel.rust(cle_cas('table complète', a, env, banc.racine), rust) if banc.gel else rust()
    rc = un(banc.vg + [banc.c])
    ro, vu = list(ro), forme(rc) if banc.gel else rc
    # Seul écart voulu : le C ne promet pas de précision (« pour le centimètre en hauteur » n'est que chez le Rust).
    dit, promesse = ' : 24 h recommandées', ' pour le centimètre en hauteur'
    ro[1] = ro[1].replace((dit + promesse).encode(), dit.encode())
    if ro != list(vu):
        banc.ecart('levé avec une table complète (' + ' '.join(a)[:300] + ')', str(ro), str(rc))
        return
    vrai = json.loads((j / 'truth.json').read_text())
    lat, lon = math.radians(vrai['lat']), math.radians(vrai['lon'])
    haut = (math.cos(lat) * math.cos(lon), math.cos(lat) * math.sin(lon), math.sin(lat))
    # Le fichier RINEX donne une hauteur d'antenne : retirée par le levé, sauf si --arp-height la remplace.
    entete = re.search(r'(?m)^ *([-0-9.]+) .*ANTENNA: DELTA H/E/N', (j / 'sim.obs').read_text())
    h = float(entete[1]) if '--arp-height' in a else 0.0
    arp = json.loads(rc[1].decode().replace('"elapsed_s": X', '"elapsed_s": 0'))['itrf2020']['arp']
    e = math.dist(arp, [v + h * u for v, u in zip(vrai['ecef'], haut)])
    print(f'levé avec une table complète : {e * 1000:.0f} mm de la position vraie')
    if not e < limite_m:
        banc.ecart('levé avec une table complète : position', str(vrai['ecef']), str(arp))


def antennes_satellite(banc, sim):
    """Écart voulu, vérifié des deux côtés : rien n'est mis de côté."""
    regle = json.loads((ICI.parent / 'banc/ecarts_c.json').read_text(encoding='utf-8'))['antennes_satellite']
    if not all(regle.get(k) for k in ('raison', 'commit', 'commandes', 'ecart_max_m')):
        raise ValueError("écart « antennes_satellite » incomplet")
    d = banc.racine / 'satellites'
    subprocess.run([str(sim), 'files', str(d), '7200', '30', '7'], check=True, capture_output=True, env=env_propre(),
                   timeout=600)
    tables = {}
    for nom, k in (('nulle', 0), ('variation', 1)):
        tables[nom] = d / nom / 'a.atx'
        tables[nom].parent.mkdir()
        tables[nom].write_text(eas.table(k))
    env = env_propre(SURVEY_DIR=str(d / 'leves'), SURVEY_DOWNLOAD='0')
    for commande in regle['commandes']:
        a = [commande] + [x for o, e in (('--obs', 'obs'), ('--nav', 'nav'), ('--sp3', 'sp3'), ('--clk', 'clk'),
                                         ('--bia', 'bia')) for x in (o, str(d / f'sim.{e}'))]
        r = {}
        for qui, prog in (('rust', [banc.oracle]), ('c', banc.vg + [banc.c])):
            for nom, t in tables.items():
                banc.cas += 1
                p = subprocess.run(prog + a + ['--atx', str(t)], cwd=d, env=env, capture_output=True, timeout=1200)
                r[qui, nom] = (p.returncode, norm(p.stdout), p.stderr)
        if r['rust', 'nulle'] != r['c', 'nulle']:
            banc.ecart(f'{commande}, variation satellite nulle', r['rust', 'nulle'][1], r['c', 'nulle'][1])
        if r['rust', 'variation'] != r['rust', 'nulle']:
            banc.ecart(f'{commande} : le Rust applique la variation satellite', *(r['rust', x][1] for x in tables))
        x, y = (json.loads(r['c', n][1].replace(b'"elapsed_s": X', b'"elapsed_s": 0')) for n in tables)
        p, q = ([v['last'][k] for k in 'xyz'] if commande == 'post' else v['itrf2020']['arp'] for v in (x, y))
        ec = math.dist(p, q)
        print(f'antennes de satellite, {commande} : écart voulu de {ec * 1000:.1f} mm ({regle["commit"]})')
        if not 0.001 < ec <= regle['ecart_max_m']:
            banc.ecart(f'{commande} : variation satellite', str(regle['ecart_max_m']), str(ec))


def depot_manuel(s, c, b):
    """Dépôt manuel (SURVEY_DIR/products/manuel) aux noms IGS du jour des jeux (2026-10-31, jour
    304), casse mêlée, un intrus compressé ; préparé dans le dossier de travail de chaque programme."""
    def prep(d):
        m = d / 'leves' / 'products' / 'manuel'
        m.mkdir(parents=True)
        shutil.copy(s, m / 'cod0opsfin_20263040000_01D_05M_orb.sp3')
        shutil.copy(c, m / 'COD0OPSFIN_20263040000_01D_30S_CLK.CLK')
        shutil.copy(c, m / 'ZZZ0OPSFIN_20263040000_01D_30S_CLK.CLK.gz')
        if b:
            shutil.copy(b, m / 'COD0OPSFIN_20263040000_01D_01D_OSB.BIA')
    return prep


# ------------------------------------------------------------------ 2. calculs sans réseau

def hdate(rnd):
    k = rnd.random()
    if k < 0.05:
        s = rnd.choice([0, -1, 86399, 86400, 315964800, 1798761599, 1798761600, 4102444799])
    else:
        s = rnd.randint(315964800, 4102444800)
    return [s, rnd.choice([0, 0, 999999999, rnd.randint(0, 999999999)])]


def periode(rnd):
    a = hdate(rnd)
    k = rnd.random()
    if k < 0.1:
        b = [a[0] - rnd.randint(0, 100000), rnd.randint(0, 999999999)]
    elif k < 0.2:
        b = [a[0], rnd.randint(0, 999999999)]
    else:
        b = [a[0] + rnd.choice([60, 3599, 3600, 82800, 82799, 86400, 86401, 172800, rnd.randint(0, 400000)]),
             rnd.randint(0, 999999999) if rnd.random() < 0.5 else a[1]]
    return a, b


def reel(rnd, centre, ecart, p=0.03):
    if rnd.random() < p:
        return rnd.choice(SPECIAUX)
    return centre + rnd.uniform(-ecart, ecart)


def ecef(rnd):
    lat, lon = math.radians(rnd.uniform(-89, 89)), math.radians(rnd.uniform(-180, 180))
    h = rnd.uniform(-100, 3000)
    a, e2 = 6378137.0, 6.69437999014e-3
    n = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
    return [(n + h) * math.cos(lat) * math.cos(lon), (n + h) * math.cos(lat) * math.sin(lon),
            (n * (1 - e2) + h) * math.sin(lat)]


def jnum(x):
    """Réel JSON : les non-finis deviennent null (serde)."""
    return x if math.isfinite(x) else None


def resume(rnd):
    p = ecef(rnd)
    s = {}
    if rnd.random() > 0.05:
        last = {k: jnum(reel(rnd, v, 1.0)) for k, v in zip('xyz', p)}
        if rnd.random() < 0.05:
            last.pop(rnd.choice('xyz'))
        if rnd.random() < 0.03:
            last['x'] = 'texte'
        for k in ['sigma_e', 'sigma_n', 'sigma_u']:
            if rnd.random() < 0.9:
                last[k] = jnum(reel(rnd, 0.01, 0.01))
        s['last'] = last
    if rnd.random() < 0.9:
        s['solutions'] = rnd.choice([0, 1, 10, 2880, rnd.randint(0, 5000), 12.5])
    if rnd.random() < 0.9:
        s['fixed'] = rnd.choice([0, 1, 5, 2880, rnd.randint(0, 5000)])
    if rnd.random() < 0.8:
        m = [jnum(reel(rnd, v, 0.05)) for v in p]
        if rnd.random() < 0.05:
            m = m[:2]
        if rnd.random() < 0.05:
            m = m + [1.0]
        s['fixed_mean_ecef'] = m
    k = rnd.random()
    if k < 0.3:
        s['antenna'] = None
    elif k < 0.9:
        pco = {}
        for f in rnd.choice([['G1', 'G2'], ['G1', 'G2', 'G5', 'E1', 'E5'], ['G1'], ['G2'], ['E1'], []]):
            pco[f] = [round(rnd.uniform(-5, 5), 4) / 1000, round(rnd.uniform(-5, 5), 4) / 1000,
                      round(rnd.uniform(40, 160), 4) / 1000]
        a = {'name': rnd.choice(ANTENNES + [None]), 'pco_neu': pco, 'calibration': rnd.choice(['exact', 'no_radome'])}
        if rnd.random() < 0.1:
            a['pco_neu'] = None
        if rnd.random() < 0.05 and a['pco_neu'] is not None:
            a['pco_neu']['G1'] = ['a', 1, 2]
        s['antenna'] = a
    return s


def assemble_cas(rnd):
    a, b = periode(rnd)
    arp = None if rnd.random() < 0.4 else cg.bits(reel(rnd, 1.5, 1.5, 0.05))
    return {'sum': resume(rnd), 'a': a, 'b': b,
            'antenna': rnd.choice([None, 'TRM59800.00 NONE', 'ADVNULLANTENNA', ' none ', '', 'unknown x',
                                   'LEIAR20 LEIM', 'é « x »']),
            'arp': arp, 'kind': rnd.choice(['final', 'rapid']), 'bia': rnd.choice([0, 0, 1, 2])}


def depot(d, rnd):
    d.mkdir(parents=True, exist_ok=True)
    jours = [rnd.choice(['2026304', '2026305', '2026001', '2025365', '2026366', '2024366'])
             for _ in range(rnd.randint(0, 8))]
    for j in jours:
        for suf in rnd.sample(['_01D_05M_ORB.SP3', '_01D_30S_CLK.CLK', '_01D_01D_OSB.BIA', '_ORB.sp3',
                               '_clk.clk', '.bia', '_ORB.SP3.gz', 'ORB.SP3', '.SP3'], rnd.randint(1, 4)):
            pre = rnd.choice(['COD0OPSFIN_', 'igs0opsrap_', 'ZZ', '', 'É'])
            (d / f'{pre}{j}0000{suf}').write_text('x')
    if rnd.random() < 0.1:
        (d / 'sous2026304ORB.SP3').mkdir()


def verifier_leve(ligne, ro, rc, regle):
    """Les champs hors contrat restent identiques, y compris les autres avertissements."""
    if regle['champs'] != ['hours', 'sigma_enu', 'warnings'] or not all(
            regle.get(k) for k in ('raison', 'decision', 'commit')):
        raise ValueError("contrat de durée des levés incomplet")
    cas = json.loads(bytes.fromhex(ligne.split()[1]))
    a, b = cas['a'], cas['b']
    ns = (b[0] - a[0]) * 10**9 + b[1] - a[1]
    h = (abs(ns) // (60 * 10**9)) * (-1 if ns < 0 else 1) / 60
    donnees = cas['sum']
    sol = donnees.get('solutions', 0)
    utile = min(h, sol * 30.0 / 3600.0)
    rust = json.loads(ro)
    sigma = rust['sigma_enu']
    fixe = rust['solution'].startswith('fixée')
    attendu = [None] * 3 if fixe and (donnees.get('last') or {}).get('fixed') is not True else sigma

    def reste(texte, duree, ecarts, promesse=''):
        # Le C ne promet pas de précision : « pour le centimètre en hauteur » n'est que dans la phrase du Rust.
        obj = json.loads(texte)
        if obj.pop('hours') != duree or obj.pop('sigma_enu') != ecarts:
            raise ValueError("durée ou précision du levé")
        avert = obj['warnings']
        if duree < 23:
            msg = f'session de {duree:.1f} h : 24 h recommandées{promesse}'
            if not avert or avert.pop() != msg:
                raise ValueError("avertissement de durée")
        if any(m.startswith('session de ') for m in avert):
            raise ValueError("avertissement de durée inattendu")
        return json.dumps(obj, ensure_ascii=False)
    return reste(ro, h, sigma, ' pour le centimètre en hauteur') == reste(rc, utile, attendu)


def calculs(banc, o, c, rnd, n_cas):
    regle = json.loads((ICI.parent / 'banc/ecarts_c.json').read_text(encoding='utf-8'))['leves_position']
    verifies = 0
    ecarts = 0
    d = banc.racine / 'depots'
    for i in range(n_cas):
        k = rnd.random()
        if k < 0.3:
            a, b = periode(rnd)
            b = [min(b[0], a[0] + 40 * 86400), b[1]]
            ligne = 'survey_days ' + json.dumps({'a': a, 'b': b}).encode().hex()
        elif k < 0.9:
            ligne = 'survey_assemble ' + json.dumps(assemble_cas(rnd), allow_nan=False).encode().hex()
        else:
            dd = d / f'd{i}'
            depot(dd, rnd)
            a = [1793440800 + rnd.randint(-86400 * 2, 86400), 0]
            b = [a[0] + rnd.choice([0, 3600, 86400, 172800]), 0]
            ligne = 'survey_manual ' + json.dumps({'dir': str(dd if rnd.random() < 0.95 else d / 'absent'),
                                                    'a': a, 'b': b}).encode().hex()
        ro, rc = o.ask(ligne), c.ask(ligne)
        if ligne.startswith('survey_assemble ') and ro != rc:
            try:
                if verifier_leve(ligne, ro, rc, regle):
                    verifies += 1
                    continue
            except (KeyError, ValueError, TypeError, IndexError):
                pass
        if ro == 'skip':
            print(f'commande refusée par l\'oracle : {bytes.fromhex(ligne.split(" ")[1])[:300]!r}')
            ecarts += 1
        elif ro != rc:
            ecarts += 1
            if ecarts <= 20:
                print(f'ÉCART {ligne[:20]} {bytes.fromhex(ligne.split(" ")[1])[:400]!r}\n  Rust : {ro[:800]}\n  C    : {rc[:800]}')
    print(f"Levés contrôlés selon {regle['commit']} : {verifies}")
    if n_cas >= 200 and not verifies:
        raise AssertionError('contrat de durée inutilisé')
    shutil.rmtree(d, ignore_errors=True)
    return ecarts


# ------------------------------------------------------------------ 3. miroir local

class Miroir:
    """Faux serveur de produits : chemin → (code, en-têtes, corps)."""

    def __init__(self):
        self.pages = {}
        miroir = self

        class H(http.server.BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def do_GET(self):
                code, entetes, corps = miroir.pages.get(self.path, (404, {}, b'introuvable'))
                self.send_response(code)
                for k, v in entetes.items():
                    self.send_header(k, v)
                self.send_header('Content-Length', str(len(corps)))
                self.end_headers()
                self.wfile.write(corps)

            def log_message(self, *a):
                pass

        class S(http.server.ThreadingHTTPServer):
            daemon_threads = True

            def handle_error(self, *a):
                pass   # client parti avant la fin (connexion refermée) : sans intérêt ici

        self.srv = S(('127.0.0.1', PORT), H)
        self.t = threading.Thread(target=self.srv.serve_forever, daemon=True)
        self.t.start()

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()


def produit(rnd, n=None):
    n = n or rnd.choice([150, 199, 200, 201, 5000, 70000])
    lignes = []
    while sum(len(x) for x in lignes) < n:
        lignes.append(f'PG{rnd.randint(1, 32):02d} {rnd.uniform(-3e4, 3e4):14.6f} {rnd.uniform(-3e4, 3e4):14.6f}\n'.encode())
    return b''.join(lignes)[:n]


# Le miroir utilise gz_fixe comme le banc GNSS. Le témoin fige tous les octets,
# y compris la date et le système des en-têtes gzip.
def gz_entete_complet(data, rnd):
    """gzip avec FTEXT, FEXTRA, FNAME, FCOMMENT et FHCRC."""
    flg = 0
    extra = b''
    if rnd.random() < 0.5:
        flg |= 4
        x = bytes(rnd.randint(0, 255) for _ in range(rnd.randint(0, 40)))
        extra += struct.pack('<H', len(x)) + x
    if rnd.random() < 0.5:
        flg |= 8
        extra += b'nom.sp3\0'
    if rnd.random() < 0.5:
        flg |= 16
        extra += 'commentaire é\0'.encode()
    if rnd.random() < 0.3:
        flg |= 1
    tete = b'\x1f\x8b\x08' + bytes([flg]) + b'\0\0\0\0\0\xff' + extra
    if rnd.random() < 0.5:
        tete = bytes([tete[0], tete[1], tete[2], tete[3] | 2]) + tete[4:]
        tete += struct.pack('<H', zlib.crc32(tete) & 0xffff)
    co = zlib.compressobj(9, zlib.DEFLATED, -15)
    corps = co.compress(data) + co.flush()
    return tete + corps + struct.pack('<II', zlib.crc32(data), len(data) & 0xffffffff)


def abime(rnd, data):
    g = gz_fixe(data)
    k = rnd.randint(0, 9)
    if k == 0:
        return b'\x1f\x8c' + g[2:]                       # mauvaise signature
    if k == 1:
        return g[:-8] + struct.pack('<II', zlib.crc32(data) ^ 1, len(data))   # somme fausse
    if k == 2:
        return g[:-8] + struct.pack('<II', zlib.crc32(data), len(data) + 1)   # taille fausse
    if k == 3:
        return g[:rnd.randint(1, len(g) - 1)]           # tronqué
    if k == 4:
        return g + b'\0\0\0'                             # déchets après le membre
    if k == 5:
        return g + gz_fixe(b'second membre ' * 30)  # deux membres
    if k == 6:
        b = bytearray(g)
        for _ in range(rnd.randint(1, 4)):
            p = rnd.randint(10, len(b) - 9)
            b[p] ^= 1 << rnd.randint(0, 7)
        return bytes(b)                                  # données abîmées
    if k == 7:
        return g[:3] + bytes([0xe0]) + g[4:]             # drapeaux réservés
    if k == 8:
        return b'\x1f\x8b\x07' + g[3:]                   # méthode inconnue
    return b''                                           # vide


def corps_tire(rnd, data, gz_url):
    """Ce que le miroir rend pour une URL : (code, en-têtes, corps) ou None (absent)."""
    k = rnd.random()
    if k < 0.3:
        return None
    if k < 0.35:
        return (rnd.choice([500, 403, 302]), {}, b'erreur')
    if k < 0.4:
        return (200, {}, b'<html>pas un produit</html>' + b' ' * 300)
    if k < 0.43:
        return (200, {}, data[:150])
    if gz_url:
        r = rnd.random()
        if r < 0.5:
            return (200, {}, gz_fixe(data))
        if r < 0.7:
            return (200, {}, gz_entete_complet(data, rnd))
        return (200, {}, abime(rnd, data))
    r = rnd.random()
    if r < 0.15:
        return (200, {}, gz_fixe(data))                # gzip servi sans .gz
    return (200, {}, data)


def pages(m):
    """Ce que sert le miroir local (clé d'une demande au Rust figé)."""
    return sorted([k, v[0], sorted(v[1].items()), v[2]] for k, v in m.pages.items())


def telechargements(banc, o, c, rnd, n_cas):
    ecarts = 0
    m = Miroir()
    try:
        d0, d1 = banc.racine / 'tel0', banc.racine / 'tel1'
        for i in range(n_cas):
            m.pages.clear()
            for d in (d0, d1):
                shutil.rmtree(d, ignore_errors=True)
                d.mkdir()
            if rnd.random() < 0.7:
                # un fichier
                chemin = f'/hote.exemple/produits/f{i}.SP3'
                data = produit(rnd)
                for url, gz in ((chemin + '.gz', True), (chemin, False)):
                    r = corps_tire(rnd, data, gz)
                    if r:
                        if r[0] == 302 and rnd.random() < 0.7:
                            cible = f'/ailleurs/{i}{".gz" if gz else ""}'
                            m.pages[cible] = (200, {}, gz_fixe(data) if gz else data)
                            r = (302, {'Location': f'http://127.0.0.1:{PORT}{cible}'}, b'')
                        m.pages[url] = r
                if rnd.random() < 0.05:
                    (d0 / 'deja.SP3').write_text('là')
                    (d1 / 'deja.SP3').write_text('là')
                    nom = 'deja.SP3'
                else:
                    nom = 'f.SP3'
                url = f'http://127.0.0.1:{PORT}{chemin}' if rnd.random() < 0.95 else f'http://127.0.0.1:1{chemin}'
                def plats(d):
                    return sorted((p.name, p.read_bytes()) for p in d.iterdir())
                ro, fo = o.ask('survey_fetch ' + json.dumps({'url': url, 'dest': str(d0 / nom)}).encode().hex(),
                               effets=lambda: plats(d0), contexte=pages(m))
                rc = c.ask('survey_fetch ' + json.dumps({'url': url, 'dest': str(d1 / nom)}).encode().hex())
                ro = ro.replace(str(d0), 'D')
                rc = rc.replace(str(d1), 'D')
                fc = forme(sans_racine(plats(d1), banc.racine))
                quoi = f'survey_fetch {chemin} {sorted((k, v[0], len(v[2])) for k, v in m.pages.items())}'
            else:
                # recherche complète sur des jours tirés
                a = [1793440800 + rnd.randint(-86400 * 400, 0), 0]
                b = [a[0] + rnd.choice([0, 3600, 86400, 100000]), 0]
                ro_days = json.loads(o.ask('survey_days ' + json.dumps({'a': a, 'b': b}).encode().hex()))
                for jd in ro_days['days']:
                    for u in jd['urls']:
                        chemin = u[len(f'http://127.0.0.1:{PORT}'):]
                        data = produit(rnd, rnd.choice([300, 4000]))
                        for url, gz in ((chemin + '.gz', True), (chemin, False)):
                            if rnd.random() < 0.6:
                                r = corps_tire(rnd, data, gz)
                                if r and r[0] == 302:
                                    r = (404, {}, b'')
                                if r:
                                    m.pages[url] = r
                fo_ = rnd.random() < 0.3
                dl = rnd.choice([None, None, None, '1', '0'])
                q = {'a': a, 'b': b, 'final_only': fo_, 'download': dl}
                def arbre(d):
                    return sorted((str(p.relative_to(d)), p.read_bytes() if p.is_file() else b'/')
                                  for p in d.rglob('*'))
                ro, fo = o.ask('survey_find ' + json.dumps(dict(q, dir=str(d0))).encode().hex(),
                               effets=lambda: arbre(d0), contexte=pages(m))
                ro = ro.replace(str(d0), 'D')
                rc = c.ask('survey_find ' + json.dumps(dict(q, dir=str(d1))).encode().hex()).replace(str(d1), 'D')
                fc = forme(sans_racine(arbre(d1), banc.racine))
                quoi = f'survey_find {q}'
            banc.cas += 1
            if ro != rc:
                ecarts += 1
                if ecarts <= 20:
                    print(f'ÉCART {quoi[:600]}\n  Rust : {ro[:600]}\n  C    : {rc[:600]}')
            elif fo != fc:
                ecarts += 1
                if ecarts <= 20:
                    print(f'ÉCART fichiers {quoi[:600]}\n  Rust : {[x[0] for x in fo]}\n  C    : {[x[0] for x in fc]}')
    finally:
        m.close()
    return ecarts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--cli', required=True)
    ap.add_argument('--jeux', type=int, default=12)
    ap.add_argument('--cas', type=int, default=2000)
    ap.add_argument('--telechargements', type=int, default=600)
    ap.add_argument('--graine', type=int, default=20261214)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gnss-sim', help='générateur des jeux (défaut : l\'oracle, sous le nom gnss-sim)')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    args = ap.parse_args()
    gel = Gel(args.gel) if args.gel else None
    rnd = random.Random(args.graine)
    racine = Path(tempfile.mkdtemp(prefix='leve-'))
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] \
        if args.valgrind else []
    try:
        oracle = str(Path(args.oracle).resolve())
        sim = racine / 'gnss-sim'
        sim.symlink_to(str(Path(args.gnss_sim).resolve()) if args.gnss_sim else oracle)
        banc = Banc(oracle, str(Path(args.c).resolve()), vg, racine, gel=gel)
        c = subprocess.Popen(vg + [str(Path(args.cli).resolve())], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             text=True, env=env_propre())
        pc = cg.Prog.__new__(cg.Prog)
        pc.p = c
        po = None
        if gel is None or gel.enregistrer:
            o = subprocess.Popen([oracle], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env_propre())
            po = cg.Prog.__new__(cg.Prog)
            po.p = o
        # Avec --gel, l'oracle n'est lancé qu'à l'enregistrement ; au rejeu ses réponses (et ce
        # qu'il a écrit) viennent du gel. Sans --gel, ProgFige passe tout droit à l'oracle.
        po = ProgFige(gel, po, racine)
        ecarts = calculs(banc, po, pc, rnd, args.cas)
        print(f'calculs : {args.cas} cas, {ecarts} écarts', flush=True)
        e2 = telechargements(banc, po, pc, rnd, args.telechargements)
        print(f'téléchargements : {args.telechargements} cas, {e2} écarts', flush=True)
        ecarts += e2
        po.close()
        if pc.close() != 0:
            ecarts += 1
            print('ÉCART : mh-survey-cli ne s\'est pas arrêté proprement (valgrind ou ASan)')
        jeux(banc, sim, rnd, args.jeux)
        if gel is None:
            antennes_satellite(banc, sim)
        ecarts += banc.ecarts
        defauts = gel.fin() if gel else []
        for x in defauts:
            print('DÉFAUT ' + x)
        print(f'TOTAL : {args.cas} calculs, {args.telechargements} téléchargements, {args.jeux} jeux, {banc.transposes} flux IGS SSR transposés '
              f'({banc.cas - args.telechargements} lancements de mh-ppp), {ecarts} écarts')
        sys.exit(1 if ecarts or defauts else 0)
    finally:
        shutil.rmtree(racine, ignore_errors=True)


if __name__ == '__main__':
    main()
