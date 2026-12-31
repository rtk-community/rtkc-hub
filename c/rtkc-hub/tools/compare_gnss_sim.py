#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""`gnss-sim files` et `gnss-sim network` (Rust : oracle-gnss lancé sous le nom gnss-sim, qui
exécute le vrai main de crates/hub/src/bin/gnss_sim.rs) contre src/gnss_sim.c (C, mh-gnss-sim),
au bit près. Graine fixe.

Chaque cas lance les deux programmes avec les mêmes arguments, chacun dans un dossier de travail
vide : code de sortie, sortie standard, sortie d'erreur et tous les fichiers écrits (noms et
octets) doivent être identiques. Rien n'est masqué : les RINEX sont datés du début de la
simulation.

Cas tirés : dossier de sortie (simple, imbriqué, « / » final, vide, dans un fichier, déjà là),
positionnels (durée, intervalle, graine ; nombres mal écrits, négatifs, très grands, absents),
options de `files` (lieu, graine du récepteur, repère UTF-8, hauteur d'antenne) et de `network`
(maillages triangle, grille, maillage à trous ; bases et rovers en km ou en degrés, en ligne ou en
cercle ; ionosphère, bosse, onde, rayons ; troposphère ; bruit, sauts, orbites, constellations),
justes, mal écrites ou incomplètes ; aide (commande absente, arguments manquants).

    python3 -I tools/compare_gnss_sim.py --oracle …/hub-gnss-oracle --c build/mh-gnss-sim-san

Sortie du Rust (étape 6) : avec --gel, le côté Rust de chaque cas (code, sorties, fichiers écrits)
vient du gel (tools/rust_fige.py) : enregistré avec l'oracle (RUST_FIGE_ENREGISTRER=1), rejoué
sans lui ; le C est comparé de la même façon, au bit près. Le relevé date d'avant le changement de
nom du logiciel : les champs d'en-tête du C qui portent ce nom y sont ramenés (NOMS), après le contrôle du champ GLONASS ci-dessous.
"""
import argparse
import base64
from datetime import datetime
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from rust_fige import Gel, cle_de, forme, taille  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'c_port' / 'tools'))
import corpus_igs_norme as igs  # noqa: E402

GRAINE = 20261217

# Champs d'en-tête qui portent le nom du logiciel : (début de ligne, nom écrit par le C, nom du relevé,
# largeur du champ, fin de ligne). L'ancien nom n'est écrit qu'en base64, comme dans banc/copie_publique.py.
B = base64.b64decode
PGM = rb'(?=.*PGM / RUN BY / DATE *$)'
NOMS = [(re.compile(rb'^(' + avant + rb')' + re.escape(c.ljust(n)) + suite, re.M), r.ljust(n))
        for avant, c, r, n, suite in (
    (b'', b'rtkc-hub', B('bWlsbGlwZWRlLWh1Yg=='), 20, PGM),
    (b'', b'rtkc-hub 0.1.0', B('bWlsbGlwZWRlLWh1YiAwLjEuMA=='), 20, PGM),
    (b'.{20}', b'Hub de RTK Community', B('TWlsbGlwZWRlIEh1Yg=='), 20, PGM),
    (b'.{20}', b'Hub de RTK Community', B('TWlsbGlwZWRlIEh1Yg=='), 40, rb'(?=OBSERVER / AGENCY *$)'),
    (b'.{20}', b'RTKC GNSS-SIM', B('TUlMTElQRURFIEdOU1MtU0lN'), 20, rb'(?=.{20}REC # / TYPE / VERS *$)'),
    (rb'/\* ', b'Hub de RTK Community', B('TWlsbGlwZWRlIEh1Yg=='), 0, b''))]  # SP3 : sans remplissage


# Métiers propres au C (src/sim_scenarios.h, 75b52a2b), que l'aide nomme après ceux du Rust : seule
# différence admise, à cette place exacte et en entier.
METIERS_C = b'avion|navire|drone_marin|drone_agricole|helicoptere|engin|metier:'


def nom_du_releve(fichiers):
    """Fichiers du C, nom du logiciel des en-têtes RINEX et SP3 ramené à celui du relevé figé."""
    r = {}
    for n, v in fichiers.items():
        for motif, nom in NOMS:
            v = motif.sub(lambda m, nom=nom: m[1] + nom, v, count=1)
        r[n] = v
    return r


def entrees_du_releve(dossiers):
    """Au rejeu du gel, les fichiers d'un jeu simulé redeviennent ceux que le Rust a reçus, au nom du logiciel
    près : la clé d'un cas couvre tous les octets de ses entrées."""
    fichiers = {f: f.read_bytes() for d in dossiers for f in (Path(d) / n for n in ('sim.obs', 'sim.nav', 'sim.sp3', 'sim.clk'))}
    for f, v in nom_du_releve(fichiers).items():
        if v != fichiers[f]:
            f.write_bytes(v)


# Nom du client NTRIP et du récepteur simulé (message 1033) : nom écrit par le C, nom du relevé.
AGENT = (b'\r\nUser-Agent: NTRIP RtkcHub/0.1.0\r\n', b'\r\nUser-Agent: ' + B('TlRSSVAgTWlsbGlwZWRlSHViLzAuMS4w') + b'\r\n')
RECEPTEURS = {b'RTKC GNSS-SIM': B('TUlMTElQRURFIEdOU1MtU0lN'), b'RTKC GNSS-SIM WORLD': B('TUlMTElQRURFIEdOU1MtU0lNIFdPUkxE')}


def agent_du_releve(requete):
    """Requête NTRIP du C, nom du client ramené à celui du relevé figé. Celles que le relevé garde en texte
    (vbsd) y portent déjà le nom actuel : seuls ses octets, écrits en base64, ont gardé l'ancien."""
    return requete.replace(*AGENT, 1) if isinstance(requete, bytes) else requete


# Point de montage proposé d'office pour la sortie SSR combinée : les scénarios le tirent parmi d'autres. Au
# rejeu, ils reprennent celui du relevé ; le C le reçoit et le rend comme toute autre valeur.
SORTIE_DU_RELEVE = 'SSRA00HUB0'

# Nom du client NTRIP du service SSR, champ de ssr_calc : (nom écrit par le C, nom du relevé).
AGENT_SSR = (b'NTRIP RtkcHub-internal/0.1.0', b'NTRIP ' + B('TWlsbGlwZWRlSHViLWludGVybmFsLzAuMS4w'))


def calcul_du_releve(reponse):
    """Réponse du C à ssr_calc (« ok » puis des champs) : le 9e champ, nom du client, ramené à celui du relevé."""
    mots = reponse.split(' ')
    if mots[0] == 'ok' and len(mots) > 9 and mots[9] == AGENT_SSR[0].hex():
        mots[9] = AGENT_SSR[1].hex()
    return ' '.join(mots)


# Fichiers de Ginan écrits par le C : première ligne de chacun, et étiquette commune des stations.
GINAN_TITRES = {
    'stations.yaml': ' (gnss-ssr) — ne pas modifier : réécrit quand les bases ou les\n',
    'secret.yaml': ' — secret : compte de la source Ginan sur le caster du hub.\n'}
GINAN_NOMS = ('Hub de RTK Community'.encode(), B('TWlsbGlww6hkZSBIdWI='))
GINAN_ETIQUETTE = (b'\n    aliases: [RTKC]\n', b'\n    aliases: [' + B('TUlMTElQRURF') + b']\n')


def ginan_du_releve(chemin, contenu):
    """Fichier de Ginan du C : nom du logiciel de la première ligne et étiquette des stations ramenés à ceux du
    relevé figé. Tout le reste, et tout autre fichier, passe tel quel."""
    nom = chemin.rsplit('/', 1)[-1]
    if contenu is None or nom not in GINAN_TITRES:
        return contenu
    c, r = ('# Généré par le '.encode() + n + GINAN_TITRES[nom].encode() for n in GINAN_NOMS)
    if not contenu.startswith(c):
        return contenu
    contenu = r + contenu[len(c):]
    return contenu.replace(*GINAN_ETIQUETTE) if nom == 'stations.yaml' else contenu


def _crc24q(b):
    crc = 0
    for x in b:
        crc ^= x << 16
        for _ in range(8):
            crc = (crc << 1) ^ (0x1864CFB if crc & 0x800000 else 0)
    return crc.to_bytes(3, 'big')


def rtcm_du_releve(flux):
    """Flux RTCM du C : dans un message 1033 entier et juste, le nom du récepteur simulé est ramené à celui
    du relevé (longueurs et contrôle refaits). Tout le reste passe tel quel."""
    out, i = b'', 0
    while i < len(flux):
        n = int.from_bytes(flux[i + 1:i + 3], 'big')
        t = flux[i:i + n + 6]
        if flux[i] != 0xD3 or n > 1023 or len(t) != n + 6 or _crc24q(t[:-3]) != t[-3:]:
            return out + flux[i:]
        p = t[3:-3]
        i += len(t)
        if p[:1] == b'\x40' and len(p) > 4 and p[1] >> 4 == 9:   # 1033 sur 12 bits
            champs, k = [], 3                                    # antenne (et sa pose), série, récepteur, version, série
            for apres in (1, 0, 0, 0, 0):
                fin = k + 1 + p[k] if k < len(p) else len(p) + 1
                champs.append((k, fin))
                k = fin + apres
            debut, fin = champs[2]
            if k == len(p) and p[debut + 1:fin] in RECEPTEURS:
                nom = RECEPTEURS[p[debut + 1:fin]]
                p = p[:debut] + bytes([len(nom)]) + nom + p[fin:]
                t = b'\xd3' + len(p).to_bytes(2, 'big') + p
                t += _crc24q(t)
        out += t
    return out


def heure_trame(nav):
    """UTC depuis dimanche en C, heure de Moscou dans la référence historique."""
    lignes = nav.splitlines(keepends=True)
    total = 0
    corps = False
    for i, ligne in enumerate(lignes):
        if not corps:
            corps = ligne[60:].strip() == b'END OF HEADER'
        elif re.match(rb'^R[0-9]{2} ', ligne):
            t = datetime(*map(int, ligne[4:23].split()))
            jour = t.hour * 3600 + t.minute * 60 + t.second
            semaine = (t.isoweekday() % 7) * 86400 + jour
            if ligne[61:80] != f'{semaine:19.12E}'.replace('E', 'D').encode():
                raise ValueError(f'heure de trame GLONASS incorrecte ligne {i+1}')
            ancien = (jour + 10800) % 86400
            lignes[i] = ligne[:61] + f'{ancien:19.12E}'.replace('E', 'D').encode() + ligne[80:]
            total += 1
    return b''.join(lignes), total


def essai():
    """Seuls les champs prévus changent."""
    debut = b' ' * 60 + b'END OF HEADER\nR03 2026 12 26 23 00 00' + b'x' * 38
    fin = b'\n' + b'x' * 4500
    assert heure_trame(debut + b' 6.012000000000D+05' + fin) == (debut + b' 7.200000000000D+03' + fin, 1)
    try:
        heure_trame(debut + b' 6.012010000000D+05' + fin)
    except ValueError:
        pass
    else:
        raise AssertionError('heure de trame erronée acceptée')
    pgm = b'20261031 000000 GPS PGM / RUN BY / DATE'
    t = b'x\n' + b'rtkc-hub'.ljust(40) + pgm + b'\nsuite rtkc-hub\n'
    assert nom_du_releve({'a': t})['a'] == b'x\n' + B('bWlsbGlwZWRlLWh1Yg==').ljust(40) + pgm + b'\nsuite rtkc-hub\n'
    for v in (b'autre'.ljust(40) + pgm, b'rtkc-hub'.ljust(60) + b'COMMENT', b'rtkc-hub', b'<dossier>',
              b'rtkc-hub 9.9.9'.ljust(40) + pgm, b'Hub de RTK Community'.ljust(60) + b'OBSERVER / AGENCY'):
        assert nom_du_releve({'a': v})['a'] == v, v
    requete = b'GET /M HTTP/1.1\r\nUser-Agent: NTRIP %s\r\n\r\n'
    assert agent_du_releve(requete % b'RtkcHub/0.1.0') == requete % B('TWlsbGlwZWRlSHViLzAuMS4w')
    assert agent_du_releve((requete % b'RtkcHub/0.1.0').decode()) == (requete % b'RtkcHub/0.1.0').decode()
    assert agent_du_releve(requete % b'RtkcHub/0.2.0') == requete % b'RtkcHub/0.2.0'

    calcul = 'ok ~ 0 2330 ~ 61 443 ~ ~ %s 0 ~'
    c, r = (x.hex() for x in AGENT_SSR)
    assert calcul_du_releve(calcul % c) == calcul % r
    for v in (calcul % b'NTRIP RtkcHub-internal/0.2.0'.hex(), f'ok ~ 0 2330 ~ {c} 443 ~ ~ 61 0 ~', f'err {c}', 'ok', 'skip'):
        assert calcul_du_releve(v) == v, v

    def yaml(k, nom, etiquette=b'RTKC'):
        return '# Généré par le '.encode() + k + GINAN_TITRES[nom].encode() + b'x:\n    aliases: [' + etiquette + b']\n    y: 1\n'
    c, r = GINAN_NOMS
    for nom, etiquette in (('stations.yaml', B('TUlMTElQRURF')), ('secret.yaml', b'RTKC')):
        assert ginan_du_releve('neuf/ginan/' + nom, yaml(c, nom)) == yaml(r, nom, etiquette)
        for v in (yaml(b'Hub', nom), b'\n' + yaml(c, nom), b'', None):
            assert ginan_du_releve(nom, v) == v, v
    assert ginan_du_releve('stations.yaml', yaml(c, 'stations.yaml', b'RTKC2')) == yaml(r, 'stations.yaml', b'RTKC2')
    assert ginan_du_releve('autre.yaml', yaml(c, 'stations.yaml')) == yaml(c, 'stations.yaml')

    def m1033(recepteur, station=b'\x07'):
        p = b'\x40\x90' + station + b'\x06SIMANT\x00\x00' + bytes([len(recepteur)]) + recepteur + b'\x050.1.0\x00'
        t = b'\xd3' + len(p).to_bytes(2, 'big') + p
        return t + _crc24q(t)
    autre = b'\xd3\x00\x02\x3e\xd0' + _crc24q(b'\xd3\x00\x02\x3e\xd0')
    for c, r in RECEPTEURS.items():
        assert rtcm_du_releve(autre + m1033(c) + autre) == autre + m1033(r) + autre
    for v in (m1033(b'RTKC GNSS-SIM 2'), m1033(b'RTKC GNSS-SIM')[:-1] + b'x', m1033(b'RTKC GNSS-SIM')[:-4], b'texte', b'', autre * 3):
        assert rtcm_du_releve(v) == v, v


# Deux relevés figés dont sim.rtcm change : intervalles de 1 s et de 7,5 s (annoncé 5 s), où le Rust ne prend pas
# l'instant de référence de la norme (gc_ssr_reference_offset_s). Empreinte du Rust → empreinte attendue. La nouvelle a
# été vérifiée hors du codec (tools/ssr_independant.py) : mêmes trames ailleurs, mêmes vitesses et mêmes éphémérides ;
# orbites et horloges égales à celles du Rust plus la vitesse fois le décalage (-0,5 s et -1,25 s), à un pas du champ
# près, sur 5 808 et 672 satellites.
INSTANT_DE_REFERENCE = {
    b'<sha256 1021a252cd98f11d1d1140d20118896a53a6c9bdc430e6a7c823f9158b735b20, 364691 octets>':
    b'<sha256 05d1bffc79d98fcecc1737ad97b65042cc3edf79bd5cc8bfa467e2ea0ef91b0f, 364691 octets>',
    b'<sha256 ece6bc7a92fbf93f1a47cd08804746b7658140e30fa90d2e83b1d8d2e3599242, 46062 octets>':
    b'<sha256 a229549af526e636f926a17083cc8ffe75d9879585304907b794192fd8623c5f, 46062 octets>',
}


class Banc:
    def __init__(self, oracle, c, vg, racine, gel=None):
        self.oracle, self.c, self.vg, self.racine = oracle, c, vg, racine
        self.gel = gel
        self.cas = self.trames = 0
        self.ecarts = 0
        self.fichiers = 0
        self.octets = 0
        self.erreurs = 0
        self.transposes = 0
        self.declares = 0

    def ecart(self, quoi, a, b):
        self.ecarts += 1
        if self.ecarts <= 30:
            print(f'ÉCART {quoi}\n  Rust : {a[:600]!r}\n  C    : {b[:600]!r}')

    @staticmethod
    def contenu(d):
        r = {}
        for p in sorted(d.rglob('*')):
            rel = str(p.relative_to(d))
            if p.is_symlink():
                r[rel] = b'<lien>'
            elif p.is_dir():
                r[rel] = b'<dossier>'
            else:
                r[rel] = p.read_bytes()
        return r

    def lancer(self, args, prep=None):
        self.cas += 1
        env = {k: v for k, v in os.environ.items() if not k.startswith(('RTKC_STORAGE', 'RTKC_STORAGE'))}

        def un(k, prog):
            d = self.racine / f'travail{k}'
            shutil.rmtree(d, ignore_errors=True)
            d.mkdir()
            if prep:
                prep(d)
            p = subprocess.run(prog + args, cwd=d, env=env, capture_output=True, timeout=1800)
            return (p.returncode, p.stdout, p.stderr, self.contenu(d))
        rust = lambda: un(0, [str(self.racine / 'gnss-sim')])  # noqa: E731
        c = un(1, self.vg + [self.c])
        for nom, donnees in c[3].items():
            if nom.endswith('.nav'):
                try:
                    c[3][nom], compte = heure_trame(donnees)
                    self.trames += compte
                except ValueError as exc:
                    self.ecart(nom, 'heure de trame UTC', str(exc))
            elif nom.endswith('.rtcm'):
                # Le Rust place autrement un bit de l'en-tête des orbites IGS SSR (c_port/tools/corpus_igs_norme.py).
                c[3][nom] = igs.trames(donnees, retour=True)
                self.transposes += c[3][nom] != donnees
        if self.gel:
            # Avant la réduction des gros fichiers à leur empreinte.
            res = [self.gel.rust(cle_de(self.cas, args, prep.__name__ if prep else None), rust),
                   forme((*c[:3], nom_du_releve(c[3])))]
        else:
            res = [rust(), c]
        (ro, so, eo, fo), (rc, sc, ec, fc) = res
        if ec.startswith(b'usage : gnss-sim flotte'):
            if METIERS_C not in ec:
                ec += b'\nm\xc3\xa9tiers propres au C absents de l\'aide'
            ec = ec.replace(METIERS_C, b'avion|metier:', 1)
        for n, v in fo.items():
            if n.endswith('.rtcm') and v in INSTANT_DE_REFERENCE:
                fo[n] = INSTANT_DE_REFERENCE[v]
                self.declares += 1
        quoi = ' '.join(args)[:300]
        if ro != rc:
            self.ecart(f'code de sortie ({quoi})', str(ro), str(rc))
            print(f'  erreurs Rust : {eo[-400:]!r}\n  erreurs C    : {ec[-400:]!r}')
        elif so != sc:
            self.ecart(f'sortie ({quoi})', so, sc)
        elif eo != ec:
            self.ecart(f'erreurs ({quoi})', eo, ec)
        elif sorted(fo) != sorted(fc):
            self.ecart(f'fichiers écrits ({quoi})', str(sorted(fo)), str(sorted(fc)))
        else:
            for n in fo:
                if fo[n] != fc[n]:
                    self.ecart(f'fichier {n} ({quoi})', fo[n], fc[n])
                    break
            else:
                self.fichiers += sum(1 for v in fo.values() if v not in (b'<dossier>', b'<lien>'))
                self.octets += sum(taille(v) for v in fo.values())
                self.erreurs += ro != 0
        return ro


# ------------------------------------------------------------------ tirages

NOMBRES_FAUX = ['abc', '', ' ', '1,5', '1e', '--1', 'NaN', 'nan', 'inf', '-inf', '1e400', '0x10', '½']


def dossier(rnd):
    if rnd.random() < 0.08:
        return rnd.choice(['f', 'f/sous'])
    return rnd.choice(['out', 'out', 'out', 'a/b/c', 'a/b/', 'x//y', './z', '', 'déjà', 'é t é', '.'])


def prep_dossier(d):
    (d / 'f').write_bytes(b'fichier')
    (d / 'déjà').mkdir()
    (d / 'déjà' / 'sim.obs').write_bytes(b'ancien')


def positionnels(rnd, net):
    durees = ['30', '60', '90', '120', '150.5', '300', '600', '+120', '1e2', '0', '-60', 'abc', ' 60']
    intervalles = ['1', '5', '10', '15', '30', '60', '7.5', '+30', '1e1', 'x']
    if net:
        durees += ['inf', 'NaN', '-inf']
        intervalles += ['0', '-5', 'inf', 'NaN']
    graines = ['0', '1', '2', '7', '42', '-3', '1e30', '18446744073709551615', '3.9', 'abc', '1e19']
    n = rnd.choice([0, 1, 2, 3, 3, 3, 3])
    v = [rnd.choice(durees), rnd.choice(intervalles), rnd.choice(graines)][:n]
    # Coût : durées longues seulement avec un pas raisonnable.
    return v


def opt_files(rnd):
    o = []
    for _ in range(rnd.choice([0, 0, 1, 2, 3, 4, 6])):
        k = rnd.random()
        if k < 0.15:
            o.append(f'lat={rnd.uniform(-89.9, 89.9):.6f}')
        elif k < 0.3:
            o.append(f'lon={rnd.uniform(-180, 180):.6f}')
        elif k < 0.4:
            o.append(f'h={rnd.choice([-50, 0, 87.3, 150, 2500, 1e4])}')
        elif k < 0.5:
            o.append(f'rcv_seed={rnd.choice(["0", "1", "2", "3", "+4", "18446744073709551615"])}')
        elif k < 0.6:
            o.append(f'marker={rnd.choice(["SIMB", "TLSE", "", "Zéro", "A B", "TRÈS-LONG-NOM-DE-REPÈRE-1234567890", "日本"])}')
        elif k < 0.7:
            o.append(f'arp_h={rnd.choice([0, 0.8, 1.2, 1.5, -0.3, 2.0])}')
        elif k < 0.95:
            o.append(f'lat={rnd.uniform(30, 60):.3f}')
        elif k < 0.98:
            o.append(rnd.choice(['lat', 'lat=abc', 'inconnue=1', 'h=NaN', 'h=inf', 'rcv_seed=-1',
                                 'rcv_seed=18446744073709551616', 'rcv_seed=', 'rcv_seed=1.5',
                                 'arp_h=', 'lon= 1', '=3', 'systems=G', 'marker']))
        else:
            o.append(f'{rnd.choice(["lat", "lon", "h", "arp_h"])}={rnd.choice(NOMBRES_FAUX + ["1.5", "-0", "+3"])}')
    return o


def km(rnd):
    return f'{rnd.uniform(-40, 40):.3f}'


def recepteur(rnd, cle, nom):
    if rnd.random() < 0.3:
        pos = f'{nom}@{rnd.uniform(42, 46):.5f},{rnd.uniform(2, 6):.5f}'
    else:
        pos = f'{nom}:{km(rnd)},{km(rnd)}'
    if rnd.random() < 0.4:
        pos += f',{rnd.choice([0, 87.3, 150, 420, -20])}'
    extra = []
    if rnd.random() < 0.3:
        extra.append(f'arp_h={rnd.choice([0, 0.8, 1.5, 2])}')
    if cle == 'rover' and rnd.random() < 0.7:
        if rnd.random() < 0.5:
            m = f'line:{rnd.choice([1, 3, 8, 20])}:{rnd.choice([0, 45, 60, 270, -30])}'
            if rnd.random() < 0.6:
                m += f':{rnd.choice(["2", "5", "0.5", "-1", "nan", "inf", "x"])}'
        else:
            m = f'circle:{rnd.choice([10, 50, 200])}:{rnd.choice([60, 120, 600])}'
        extra.insert(rnd.randint(0, len(extra)), m)
    if rnd.random() < 0.3 and extra:
        rnd.shuffle(extra)
    return ':'.join([pos] + extra)


MAUVAIS_NET = ['base', 'base=AA', 'base=../A:1,2', 'base=TROPLONGNOM:1,2', 'base=A:1', 'base=A:1,2:line:3:4',
               'base=A@95,2', 'rover=R:1,2:line:3', 'rover=R:1,2:circle:10:0', 'rover=R:1,2:vole',
               'net=grid:3:40', 'net=grid:0x3:40', 'net=triangle:0', 'net=cercle:10', 'iono=1:2', 'iono=abc',
               'iono_bump=4:0,0:0', 'iono_wave=1:0:10:90', 'iono_rays=plan', 'tropo=0.1:2', 'tropo_grad=1',
               'orbit_errors=oui', 'noise=1', 'lat=89.5', 'inconnue=1', 'base=:1,2', 'base=Aé:1,2',
               'base=A:1,2,3,4', 'base=A:,', 'rover=R:1,2:circle:10', 'rover=R:1,2:line', 'net=grid:31x2:10',
               'net=grid:2x2', 'net=sparse:axb:10', 'net=grid:+2x2:10', 'net=triangle:5:6', 'net=',
               'systems=GX', 'systems=Gé', 'iono_bump=1:2', 'iono_bump=1:0,0:5:1', 'iono_bump=x:0,0:5',
               'noise=-1:0', 'noise=0:0:0', 'tropo_p=1:2', 'slips=x', 'iono_wave=1:10:0:9', 'h=1e999',
               'base=A@1,2:arp_h=x', 'base=A:1,2:arp_h', 'noise', 'lat=-89.5', 'lon=abc']


def opt_network(rnd):
    o = []
    noms = iter(['R1', 'R2', 'TEMO', 'LOIN', 'MOBI', 'X1', 'B001', 'Ab9', 'ROV1', 'DRON'])
    for _ in range(rnd.choice([0, 1, 2, 3, 4, 5, 7])):
        k = rnd.random()
        if k < 0.12:
            o.append(rnd.choice(['net=triangle:' + rnd.choice(['10', '25', '40', '50']),
                                 f'net=grid:{rnd.randint(1, 3)}x{rnd.randint(1, 3)}:{rnd.choice([10, 20, 35])}',
                                 f'net=sparse:{rnd.randint(2, 4)}x{rnd.randint(2, 4)}:{rnd.choice([15, 35])}']))
        elif k < 0.3:
            cle = rnd.choice(['base', 'rover', 'rover'])
            o.append(f'{cle}={recepteur(rnd, cle, next(noms, "Z9"))}')
        elif k < 0.36:
            o.append(f'lat={rnd.uniform(-60, 60):.4f}')
        elif k < 0.4:
            o.append(f'lon={rnd.uniform(-170, 170):.4f}')
        elif k < 0.43:
            o.append(f'h={rnd.choice([0, 150, 900])}')
        elif k < 0.47:
            o.append(rnd.choice(['iono=20', 'iono=25:1:-2', 'iono=10:0.5:-1:2', 'iono= 15 : 1 : 1 ']))
        elif k < 0.5:
            o.append(f'iono_bump={rnd.choice([3, 5, -2])}:{km(rnd)},{km(rnd)}:{rnd.choice([10, 40])}'
                     + rnd.choice(['', ':60,0', ':-20,30']))
        elif k < 0.53:
            o.append(f'iono_wave={rnd.choice([0.4, 2])}:{rnd.choice([50, 150])}:{rnd.choice([15, 30])}:{rnd.choice([45, 135])}')
        elif k < 0.56:
            o.append(rnd.choice(['iono_rays=shell', 'iono_rays=parallel']))
        elif k < 0.6:
            o.append(rnd.choice(['tropo=0.1', 'tropo=0.2:10:-4', 'tropo=0.12:5:3:0.02:3600']))
        elif k < 0.63:
            o.append(rnd.choice(['tropo_p=3', 'tropo_p=-5:1:0.5']))
        elif k < 0.66:
            o.append(rnd.choice(['tropo_grad=1:2', 'tropo_grad=-0.5:0.3']))
        elif k < 0.7:
            o.append(rnd.choice(['noise=0', 'noise=-0', 'noise=0.5:0.003', 'noise=0:0']))
        elif k < 0.73:
            o.append(rnd.choice(['slips=100', 'slips=0', 'slips=-5', 'slips=60']))
        elif k < 0.76:
            o.append(rnd.choice(['orbit_errors=0', 'orbit_errors=1']))
        elif k < 0.95:
            o.append('systems=' + rnd.choice(['G', 'E', 'GE', 'gerc', 'R', 'C', 'GEC', 'ER', '', 'gg']))
        else:
            o.append(rnd.choice(MAUVAIS_NET))
    rnd.shuffle(o)
    return o


def cout_raisonnable(args):
    """Évite les cas trop longs : durée par défaut (3 600 s) seulement à pas ≥ 30 s, et réseaux
    nombreux seulement courts."""
    try:
        d = float(args[2]) if len(args) > 2 else 3600.0
    except ValueError:
        d = 3600.0
    try:
        i = float(args[3]) if len(args) > 3 else 30.0
    except ValueError:
        i = 30.0
    if d != d or d == float('inf') or i != i or i <= 0:
        return True  # refusé d'entrée (network) ; files n'en reçoit pas
    if d <= 0:
        return True
    return d / i <= 400 and d <= 7200


def main():
    essai()
    ap = argparse.ArgumentParser()
    ap.add_argument('--oracle', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--cas', type=int, default=400)
    ap.add_argument('--valgrind', action='store_true')
    ap.add_argument('--gel', help='cible du gel du côté Rust (tools/rust_fige.py)')
    a = ap.parse_args()
    gel = Gel(a.gel) if a.gel else None
    vg = ['valgrind', '--leak-check=full', '--errors-for-leak-kinds=all', '--error-exitcode=99', '-q'] if a.valgrind else []
    rnd = random.Random(GRAINE)
    with tempfile.TemporaryDirectory(prefix='cmp-gnss-sim-') as t:
        racine = Path(t)
        if not gel or gel.enregistrer:
            (racine / 'gnss-sim').symlink_to(Path(a.oracle).resolve())
        b = Banc(a.oracle, str(Path(a.c).resolve()), vg, racine, gel)
        # Aide et cas fixes.
        for args in [[], ['files'], ['network'], ['inconnue', 'x'], ['files', 'out', '60', '30', '1'],
                     ['network', 'out', '60', '30', '1'], ['files', 'out', '30', '10', '3', 'lat=43.6', 'lon=1.48',
                     'h=150', 'rcv_seed=2', 'marker=SIMB', 'arp_h=1.2'],
                     ['network', 'out', '300', '30', '4', 'lat=43.6', 'lon=1.4', 'h=150', 'net=triangle:40',
                      'rover=MOBI:-5,-4,180:line:20:45:3:arp_h=1.8', 'iono_bump=3:10,0:40:60,0', 'noise=0']]:
            b.lancer(args, prep_dossier)
        for m in MAUVAIS_NET:
            b.lancer(['network', 'out', '60', '30', '1', m], prep_dossier)
        while b.cas < a.cas:
            net = rnd.random() < 0.5
            args = ['network' if net else 'files', dossier(rnd)] + positionnels(rnd, net)
            args += opt_network(rnd) if net else opt_files(rnd)
            if not cout_raisonnable(args):
                continue
            b.lancer(args, prep_dossier)
            if b.cas % 50 == 0:
                print(f'{b.cas} cas, {b.ecarts} écarts', flush=True)
        print(f'{b.trames} heures de trame GLONASS vérifiées')
        if a.cas >= 100 and not b.trames:
            b.ecart('GLONASS', 'au moins une trame', 'aucune')
        defauts = gel.fin() if gel else []
        if gel and b.declares != len(INSTANT_DE_REFERENCE):
            defauts.append(f'{b.declares} relevés à l\'instant de référence de la norme, {len(INSTANT_DE_REFERENCE)} attendus')
        for x in defauts:
            print('DÉFAUT ' + x)
        print(f'TOTAL : {b.cas} cas ({b.cas - b.erreurs} sans erreur et {b.erreurs} refus ou erreurs ; '
              f'{b.fichiers} fichiers, {b.octets} octets comparés, {b.transposes} flux IGS SSR transposés, '
              f'{b.declares} à l\'instant de référence de la norme), {b.ecarts} écarts')
        return 1 if b.ecarts or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
