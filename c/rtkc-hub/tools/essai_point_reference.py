#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Point de la position de référence d'une base (repère au sol, ARP, centre de phase), de bout en bout
(docs/hub-c/point-reference.md) : ce que le relais diffuse en 1005 et 1006 quel que soit le chemin qui
écrit la référence (levé, 1005 déclarée, réseau, API), ce que l'adoption PPP accepte, ce que RINEX et PPK
annoncent, ce que le hub suggère à la Station.

Même montage que tools/essai_adoption_ppp.py (hub, tâches de fond, relais et faux casters sur 127.0.0.1,
base PostgreSQL jetable). Les positions attendues sont calculées ici, sans le code du hub : latitude
géodésique par bissection, puis coordonnées ECEF à la hauteur ellipsoïdale h + hauteur d'antenne.

  tools/base_jetable.sh python3 -I tools/essai_point_reference.py --c build/mh-backoffice-san \\
      --poller build/mh-poller-san --transform build/mh-transform-san --faux-caster build/faux-caster \\
      --gnss build/mh-gnss

Chaque contrôle imprime « ok » ou « ÉCHEC » ; sortie 1 au moindre échec. Rien ne sort de la machine ;
mots de passe factices ; observations simulées.
"""
import argparse
import datetime
import gzip
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_adoption_ppp as ad
from essai_leve_regles import table  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402

MP, CIBLE = ad.MP, ad.CIBLE
verifier, proche, q = ad.verifier, ad.proche, ad.q
A, F = 6378137.0, 1 / 298.257223563
E2 = F * (2 - F)


def ecef(lat, lon, h):
    n = A / math.sqrt(1 - E2 * math.sin(lat) ** 2)
    return ((n + h) * math.cos(lat) * math.cos(lon), (n + h) * math.cos(lat) * math.sin(lon),
            (n * (1 - E2) + h) * math.sin(lat))


def monter(xyz, dh):
    """Le point à `dh` mètres au-dessus de `xyz`, à la verticale de l'ellipsoïde."""
    x, y, z = xyz
    r, bas, haut = math.hypot(x, y), -math.pi / 2, math.pi / 2
    for _ in range(200):
        p = (bas + haut) / 2
        n = A / math.sqrt(1 - E2 * math.sin(p) ** 2)
        if (z + E2 * n * math.sin(p)) * math.cos(p) > r * math.sin(p):
            bas = p
        else:
            haut = p
    h = r * math.cos(p) + z * math.sin(p) - A * math.sqrt(1 - E2 * math.sin(p) ** 2)
    return ecef(p, math.atan2(y, x), h + dh)


def http(port, chemin, jeton, corps=None, entetes=None):
    r = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', data=corps,
                               headers={'Authorization': f'Bearer {jeton}', **(entetes or {})})
    try:
        with urllib.request.urlopen(r, timeout=60) as f:
            return f.status, f.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def statut_relais(base_url):
    return q(base_url, 'SELECT COALESCE(status, \'\') FROM transform_rules WHERE id = 1')


def attendre(fct, delai):
    t0 = time.time()
    while time.time() - t0 < delai:
        v = fct()
        if v:
            return v
        time.sleep(0.5)
    return None


def alerte_ouverte(base_url):
    return q(base_url, f"SELECT message FROM alerts WHERE key = 'transform:{CIBLE}' AND resolved_at IS NULL")


def trame_1006(xyz, hauteur, sta=42):
    """Une 1006 : les champs de la 1005, puis DF028 (hauteur d'antenne, 16 bits, 0,1 mm)."""
    v = (1006 << 12 | sta) << 6
    v = (v << 4) | 0b1000
    for i, c in enumerate(xyz):
        v = (v << 38) | (round(c * 10000) & ((1 << 38) - 1))
        v = v << 2 if i < 2 else v
    v = (v << 16) | round(hauteur * 10000)
    pl = v.to_bytes(21, 'big')
    tr = bytes([0xD3, 0, len(pl)]) + pl
    return tr + ad.crc24q(tr).to_bytes(3, 'big')


class Source1006:
    """La base émet des 1006 (hauteur `h`) au lieu de 1005 tant que `h` est donnée ; type et hauteur de
    chaque message publié par le relais notés dans `vus` (instant, type, hauteur ou None)."""

    def __init__(self):
        self.h, self.vus = None, []
        self.t1005, self.lire = ad.trame_1005, ad.lire_1005
        ad.trame_1005 = lambda xyz: self.t1005(xyz) if self.h is None else trame_1006(xyz, self.h)
        ad.lire_1005 = self.lire_1005

    def lire_1005(self, flux):
        out, fin = self.lire(flux)
        i = 0
        while i + 6 <= fin:
            n = ((flux[i + 1] & 3) << 8) | flux[i + 2]
            pl = int.from_bytes(flux[i + 3:i + 3 + n], 'big')
            typ = pl >> (8 * n - 12)
            if typ in (1005, 1006):
                self.vus.append((time.time(), typ, (pl & 0xFFFF) / 1e4 if typ == 1006 else None))
            i += 6 + n
        return out, fin

    def dernier(self, apres):
        vus = [v for v in self.vus if v[0] >= apres]
        return vus[-1][1:] if vus else None


def poser(base_url, xyz, point, hauteur, source='levé'):
    """Référence, point et hauteur de MP, écrits ensemble."""
    q(base_url, f"UPDATE bases SET ref_x = {xyz[0]}, ref_y = {xyz[1]}, ref_z = {xyz[2]}, ref_source = '{source}', "
                f"ref_point = {'NULL' if point is None else repr(point)}, "
                f"arp_height_m = {'NULL' if hauteur is None else hauteur} WHERE mountpoint = '{MP}'")


def caster_voit(racine, positions):
    """Positions 1005 que l'API d'administration du faux caster rend au hub (/rtcm, lu après une table des
    sources, ici vide)."""
    (racine / 'mapi' / 'sourcetables').write_text(json.dumps([{'host': 'LOCAL', 'port': 2101, 'mountpoints': {}}]))
    f = racine / 'mapi' / 'rtcm'
    tmp = racine / 'rtcm.tmp'
    tmp.write_text(json.dumps({mp: {'pos': dict(zip('xyz', (round(c * 10000) for c in xyz)))} for mp, xyz in positions.items()}))
    tmp.rename(f)


def autres_chemins(base_url, port, jeton, ntrip, racine, source):
    """Tous les autres chemins qui écrivent la référence, le point ou la hauteur, relais en marche."""
    point = lambda mp=MP: q(base_url, f"SELECT COALESCE(ref_point, 'NULL') FROM bases WHERE mountpoint = '{mp}'")  # noqa: E731
    patch = lambda corps: requete(port, 'PATCH', f'/api/v1/bases/{MP}', corps, jeton=jeton)  # noqa: E731
    arrive = lambda xyz, delai=30: ad.attendre_relais_a(ntrip, xyz, delai)  # noqa: E731
    derniere = lambda: (ntrip.derniere_1005() or [0, None])[1]  # noqa: E731
    q(base_url, f"DELETE FROM base_reference_adoptions WHERE mountpoint = '{MP}'")

    print('== C1 : la Station déclare un changement de référence, puis envoie une nouvelle 1005')
    poser(base_url, ad.R0, 'marker', 1.5)
    verifier(arrive(monter(ad.R0, 1.5)) is not None, 'C1 : départ, repère au sol + 1,50 m')
    q(base_url, "INSERT INTO station_reference_declarations (mountpoint, effective_at, reason, source_generation, "
                f"reference_generation_at_declaration, idem_key) VALUES ('{MP}', now(), 'antenna_moved', 0, 0, '{uuid.uuid4()}')")
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_point, arp_height_m) VALUES "
                "('NEUVE', 'local', 'active', 43.6, 1.48, 'marker', 1.5)")
    caster_voit(racine, {MP: ad.R2, 'NEUVE': ad.R1})
    ok = attendre(lambda: q(base_url, f"SELECT ref_source FROM bases WHERE mountpoint = '{MP}'") == 'rtcm1005', 130)
    t = arrive(ad.R2)
    verifier(ok and point() == 'NULL' and t is not None,
             f'C1 : 1005 déclarée diffusée telle quelle, sans hauteur ajoutée (point {point()}, {t} s, {derniere()})')

    print('== C2 : première 1005 d\'une base sans référence')
    attendre(lambda: q(base_url, "SELECT ref_source FROM bases WHERE mountpoint = 'NEUVE'"), 20)
    r = q(base_url, "SELECT ref_source, round(ref_x::numeric, 4), COALESCE(ref_point, 'NULL') FROM bases WHERE mountpoint = 'NEUVE'")
    verifier(r == f'rtcm1005|{ad.R1[0]:.4f}|NULL', f'C2 : la 1005 devient la référence, point « repère au sol » effacé ({r})')
    for nom in ('rtcm', 'sourcetables'):
        (racine / 'mapi' / nom).unlink()

    print('== C3 : reset_reference avec un point donné dans la même demande')
    poser(base_url, ad.R0, 'arp', 1.5)
    s, _ = patch({'reset_reference': True, 'ref_point': 'marker'})
    t = arrive(monter(ad.R2, 1.5))
    verifier(s == 200 and point() == 'marker' and t is not None, f'C3 : point donné gardé ({s}, {point()}, {t} s)')

    print('== C4 : alignement sur le réseau d\'une référence au repère au sol')
    poser(base_url, ad.R0, 'marker', 1.5)
    verifier(arrive(monter(ad.R0, 1.5)) is not None, 'C4 : départ, repère au sol + 1,50 m')
    antenne = monter(ad.R1, 1.5)  # position calculée par le réseau, à l'antenne
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_x, ref_y, ref_z, ref_source, ref_point) VALUES "
                f"('VOISINE', 'local', 'active', 43.6, 1.48, {ad.R0[0]}, {ad.R0[1]}, {ad.R0[2]}, 'levé', 'arp')")
    q(base_url, 'DELETE FROM base_network')
    for mp in (MP, 'VOISINE'):
        q(base_url, "INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs, "
                    f"component_size, identifiable) VALUES ('{mp}', now(), 'stable', 0, 0, 0, {antenne[0]}, {antenne[1]}, "
                    f"{antenne[2]}, 1, 3, 30, 4, true)")
    adopter = lambda corps: requete(port, 'POST', '/api/v1/network/adopt', corps, jeton=jeton)  # noqa: E731
    e0 = ad.etat(base_url)
    s, js = adopter({'mountpoints': [MP]})
    verifier(s == 409 and 'repère au sol' in str(js) and MP in str(js) and ad.etat(base_url) == e0,
             f'C4 : base seule refusée, rien de changé ({s} {js})')
    s, js = adopter({})
    verifier(s == 200 and js.get('mountpoints') == ['VOISINE'] and js.get('adopted') == 1 and js.get('refused') == [MP],
             f'C4 : réseau entier : la voisine est alignée, la base au repère au sol est écartée et nommée ({s} {js})')
    t0 = time.time()
    time.sleep(8)
    d = ntrip.derniere_1005(apres=t0)
    verifier(d and proche(d[1], monter(ad.R0, 1.5)), f'C4 : 1005 inchangée ({d and d[1]})')

    print('== C5 : changer « repère au sol » en ARP sans les coordonnées')
    for p in ('arp', 'apc_l1', ''):
        s, js = patch({'ref_point': p})
        verifier(s == 400 and 'ref_x' in str(js) and point() == 'marker', f'C5 : « {p} » seul refusé ({s} {js})')
    s, _ = patch(dict(zip(('ref_x', 'ref_y', 'ref_z'), ad.R1), ref_point='arp'))
    t = arrive(ad.R1)
    verifier(s == 200 and point() == 'arp' and t is not None, f'C5 : point et coordonnées ensemble acceptés ({s}, {t} s)')

    print('== C6 : génération de référence')
    gen = lambda: ad.etat(base_url)['generation']  # noqa: E731
    evt = lambda: int(q(base_url, f"SELECT count(*) FROM station_events WHERE mountpoint = '{MP}' AND type = 'reference_changed'"))  # noqa: E731
    g, e = gen(), evt()
    patch({'arp_height_m': 1.6})
    verifier((gen(), evt()) == (g, e), 'C6 : référence à l\'ARP : la hauteur ne change pas la position, même génération')
    patch({'ref_point': 'marker'})
    verifier((gen(), evt()) == (g + 1, e + 1), f'C6 : ARP → repère au sol : nouvelle génération et évènement ({g} → {gen()})')
    patch({'arp_height_m': 1.7})
    verifier((gen(), evt()) == (g + 2, e + 2), f'C6 : hauteur changée : nouvelle génération et évènement ({g} → {gen()})')
    patch({'arp_height_m': 1.7, 'ref_point': 'marker'})
    verifier((gen(), evt()) == (g + 2, e + 2), 'C6 : mêmes valeurs : même génération')

    print('== C7 : écart suggéré à la Station (position-check)')
    s, js = requete(port, 'POST', f'/api/v1/bases/{MP}/station-tokens', {'scopes': ['status:read']}, jeton=jeton)
    jst = (js or {}).get('token', '')
    verifier(s == 200 and bool(jst), f'C7 : jeton de station ({s})')

    def ecart(xyz_1005, hauteur):
        poser(base_url, ad.R0, 'marker', hauteur)
        q(base_url, f"DELETE FROM base_positions WHERE mountpoint = '{MP}' AND source = 'rtcm1005'")
        q(base_url, "INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES "
                    f"('{MP}', 'rtcm1005', {xyz_1005[0]}, {xyz_1005[1]}, {xyz_1005[2]})")
        s, js = requete(port, 'GET', '/api/v1/station/position-check', jeton=jst)
        return (js or {}).get('suggested_delta_enu_m', 'absent') if s == 200 else f'statut {s}'

    d = ecart(monter(ad.R0, 1.5), 1.5)
    verifier(d is None, f'C7 : 1005 à l\'ARP juste : rien à corriger ({d})')
    d = ecart(ad.R0, 1.5)
    verifier(isinstance(d, list) and proche(d, (0, 0, 1.5), 2e-4), f'C7 : 1005 au repère au sol : monter de 1,50 m ({d})')
    d = ecart(monter(ad.R0, 1.5), None)
    verifier(d is None, f'C7 : hauteur inconnue : aucune suggestion ({d})')

    print('== C8 : 1006 de bout en bout')
    source.h = 0.2
    poser(base_url, ad.R0, 'marker', 1.5)
    t0 = time.time()
    t = arrive(monter(ad.R0, 1.5))
    time.sleep(2)
    verifier(t is not None and source.dernier(t0) == (1006, 1.5), f'C8 : 1006, position à l\'ARP, hauteur 1,50 m ({source.dernier(t0)})')
    poser(base_url, ad.R0, 'marker', 10)
    t0 = time.time()
    t = arrive(monter(ad.R0, 10))
    time.sleep(2)
    verifier(t is not None and source.dernier(t0) == (1005, None), f'C8 : 10 m ne tient pas dans une 1006 : 1005 ({source.dernier(t0)})')
    poser(base_url, ad.R0, 'arp', 1.5)
    t0 = time.time()
    t = arrive(ad.R0)
    time.sleep(2)
    verifier(t is not None and source.dernier(t0) == (1006, 0.2), f'C8 : référence à l\'ARP : hauteur de la source gardée ({source.dernier(t0)})')
    source.h = None

    print('== C9 : hauteur du hub contredite par celle que la Station déclare')
    poser(base_url, ad.R0, 'marker', 1.5)
    verifier(arrive(monter(ad.R0, 1.5)) is not None, 'C9 : départ, 1,50 m')
    q(base_url, "INSERT INTO station_metadata (mountpoint, doc) VALUES "
                f"('{MP}', '{{\"antenna\": {{\"arp_height_m\": 1.2}}}}')")
    st = attendre(lambda: 'incertaine' in statut_relais(base_url) and statut_relais(base_url), 20)
    verifier(bool(st) and '1.5000' in st and '1.2000' in st, f'C9 : refus, les deux hauteurs sont dites ({st or statut_relais(base_url)})')
    verifier('incertaine' in alerte_ouverte(base_url), 'C9 : alerte ouverte')
    q(base_url, f"UPDATE station_metadata SET doc = '{{\"antenna\": {{\"arp_height_m\": 1.5}}}}' WHERE mountpoint = '{MP}'")
    verifier(attendre(lambda: not alerte_ouverte(base_url), 20) is True, 'C9 : hauteurs d\'accord : alerte close')
    q(base_url, f"UPDATE station_metadata SET doc = '{{\"antenna\": {{\"arp_height_m\": null}}}}' WHERE mountpoint = '{MP}'")
    poser(base_url, ad.R0, 'marker', 1.4)
    verifier(arrive(monter(ad.R0, 1.4)) is not None, 'C9 : Station sans hauteur déclarée : celle du hub suffit')

    print('== C10 : relais désactivé pendant le refus')
    poser(base_url, ad.R0, 'marker', None)
    verifier(attendre(lambda: 'repère au sol' in alerte_ouverte(base_url), 20) is True, 'C10 : alerte ouverte')
    q(base_url, 'UPDATE transform_rules SET enabled = false WHERE id = 1')
    verifier(attendre(lambda: not alerte_ouverte(base_url), 45) is True, 'C10 : alerte close, le relais n\'existe plus')


def reglages_changes(base_url, port, jeton):
    """Réglage de la base changé après le calcul de la moyenne, service PPP arrêté (aucun ne tourne ici) :
    la moyenne de l'ancien réglage est toujours en base."""
    print('== P4d : moyenne PPP calculée avec d\'autres réglages que ceux de la base')
    au_repere, a_l_arp = 'solutions exprimées au repère au sol de la référence', 'solutions à l\'ARP'
    q(base_url, f"DELETE FROM base_reference_adoptions WHERE mountpoint = '{MP}'")
    refus = 'ont changé depuis le calcul de la moyenne PPP'

    def cas(nom, avant, feed, pendant, attendu, message=refus):
        poser(base_url, ad.R0, *avant)
        q(base_url, f"UPDATE bases SET ref_frame = 'ETRF2000', antenna_real = 'ESSAIUNE        NONE' WHERE mountpoint = '{MP}'")
        q(base_url, f"UPDATE base_ppp_state SET at = now(), mean_x = {ad.R1[0]}, mean_y = {ad.R1[1]}, mean_z = {ad.R1[2]}, "
                    f"mean_n = 200, feed = jsonb_build_object('point', '{feed.replace(chr(39), chr(39) * 2)}') "
                    f"WHERE mountpoint = '{MP}'")
        ad.noter_reglages(base_url)
        q(base_url, pendant)
        e = ad.etat(base_url)
        r = ad.adopter(port, jeton, cle=f'point-p4d-{uuid.uuid4()}')
        msg = str((r.get('corps') or {}).get('error'))
        ok = r['statut'] == attendu and (attendu == 200 or (message in msg and ad.etat(base_url) == e))
        verifier(ok, f'P4d : {nom} : {r["statut"]} (attendu {attendu}) {"" if attendu == 200 else msg}')

    base = lambda x: f"UPDATE bases SET {x} WHERE mountpoint = '{MP}'"  # noqa: E731
    sol, arp = ('marker', 2.0), ('arp', 2.0)
    cas('rien de changé, repère au sol', sol, au_repere, 'SELECT 1', 200)
    cas('hauteur 2,00 m puis 1,50 m', sol, au_repere, base('arp_height_m = 1.5'), 409)
    cas('hauteur retirée', sol, au_repere, base('arp_height_m = NULL'), 409)
    cas('ARP devenu centre de phase L1', arp, a_l_arp, base("ref_point = 'apc_l1'"), 409)
    cas('autre antenne', arp, a_l_arp, base("antenna_real = 'ESSAIDEUX       NONE'"), 409)
    cas('autre repère de coordonnées', arp, a_l_arp, base("ref_frame = 'ITRF2020'"), 409)
    cas('réglages du calcul non notés', arp, a_l_arp, f"DELETE FROM base_ppp_mean_settings WHERE mountpoint = '{MP}'", 409,
        'rien ne dit avec quels réglages')
    cas('hauteur changée, référence à l\'ARP (sans effet)', arp, a_l_arp, base('arp_height_m = 1.5'), 200)
    cas('réglage changé puis remis', sol, au_repere, base('arp_height_m = 1.5') + ';' + base('arp_height_m = 2.0'), 200)
    cas('nom de la base changé (sans effet)', arp, a_l_arp, base("identifier = 'autre nom'"), 200)


CLES_N = ('changement', 'reglage_differe', 'jour_orbites', 'famille_biais', 'duree_h', 'trou_h', 'part_5gps', 'part_4gal', 'moities_plan_m',
          'moities_haut_m', 'part_calculee', 'duree_calcul_h', 'trou_calcul_h', 'part_4gal_calcul', 'fin_plan_m', 'fin_haut_m',
          'satellites_ecartes', 'satellites_dans_table', 'antenne', 'antenne_dans_table', 'radome_exact', 'etalonnage_l2', 'moyenne_retenue')


def resultat_leve(ecart=(0.002, 0.001, -0.004), epoques=(2800, 2880), sigma=(0.001, 0.001, 0.003), derniere=(0.001, 0, 0.002),
                  antenne=True, **autres):
    """Résultat d'un levé comme l'écrit le calcul (survey.c), bon d'origine ; None retire la valeur."""
    d = {r: {'arp': ad.R1, 'marker': ad.R1, 'l1_pc': ad.R1} for r in ('etrf2000', 'itrf2020')}
    # Ce que juge la règle N (leve_controle.h), écrit par le calcul dans « mesures_n ».
    n = {'antenne': antenne if isinstance(antenne, str) else 'ESSAIUNE        NONE' if antenne else '',
         **{k: bool(antenne) for k in ('antenne_dans_table', 'radome_exact', 'etalonnage_l1', 'etalonnage_l2')}, 'satellites_dans_table': True, 'changement': False, 'reglage_differe': False, 'antenne_confirmee': True,
         **{k: '2026-348' for k in ('jour', 'jour_orbites', 'jour_horloges', 'jour_biais')},
         **{f'famille_{k}': 'final' for k in ('orbites', 'horloges', 'biais')},
         'duree_h': 24.0, 'trou_h': 0.0, 'part_5gps': 1.0, 'part_4gal': 1.0, 'moyenne_retenue': True,
         'part_calculee': 1.0, 'duree_calcul_h': 24.0, 'trou_calcul_h': 0.0, 'part_4gal_calcul': 1.0, 'satellites_ecartes': 0,
         'fin_plan_m': 0.003, 'fin_haut_m': 0.005,
         'moities_plan_m': 0.002, 'moities_haut_m': 0.004, 'voisine': 'sans_objet', 'autonome_plan_m': 'sans_objet'}
    for cle, nom, v in (('ecart', 'check_retained_enu', ecart), ('moyenne', 'check_retained_minus_last_enu', derniere),
                        ('sigma', 'sigma_enu', sigma)):
        if v is not None:
            d[nom] = v
        if v is not None and None not in v:
            n[f'{cle}_plan_m'], n[f'{cle}_haut_m'] = math.hypot(v[0], v[1]), abs(v[2])
    if ecart is not None:
        d['check_ge_minus_g_enu'] = ecart
    if antenne:
        d['antenna'] = {'name': 'ESSAIUNE        NONE'}
    if epoques is not None:
        d['fixed'], d['solutions'] = epoques
    d['mesures_n'] = {**n, **{k: v for k, v in autres.items() if k in CLES_N}}
    d.update({k: v for k, v in autres.items() if k not in CLES_N})
    return json.dumps(d).replace("'", "''")


def leves(base_url, port, jeton):
    """Adoption d'un levé absolu : son repère au sol a été calculé avec la hauteur de l'antenne ce jour-là."""
    print('== P4e : adoption d\'un levé, hauteur ou antenne changée depuis')
    pos = resultat_leve()

    def cas(nom, point, hauteur, antenne, attendu, message='', leve='ESSAIUNE        NONE'):
        poser(base_url, ad.R0, 'marker', 2.0)
        q(base_url, f"UPDATE bases SET antenna_real = 'ESSAIUNE        NONE' WHERE mountpoint = '{MP}'")
        ident = q(base_url, "INSERT INTO abs_surveys (mountpoint, ends_at, status, antenna, arp_height_m, result) VALUES "
                            f"('{MP}', now(), 'done', {'NULL' if leve is None else repr(leve)}, 2.0, '{pos}') RETURNING id").split()[0]
        q(base_url, f"UPDATE bases SET arp_height_m = {hauteur}, antenna_real = '{antenne}' WHERE mountpoint = '{MP}'")
        e = ad.etat(base_url)
        s, js = requete(port, 'POST', f'/api/v1/surveys/{ident}/adopt', {'point': point}, jeton=jeton)
        apres = ad.etat(base_url)
        src = q(base_url, f"SELECT ref_source FROM bases WHERE mountpoint = '{MP}'")
        ok = s == attendu and ((apres == e and message in str(js)) if attendu == 409 else proche(apres['ref'], ad.R1))
        verifier(ok, f'P4e : {nom} : {s} (attendu {attendu}), source {src} {js if s != 200 else ""}')

    cas('rien de changé', 'marker', 2.0, 'ESSAIUNE        NONE', 200)
    cas('hauteur changée, repère au sol', 'marker', 1.5, 'ESSAIUNE        NONE', 409, "la hauteur d'antenne de la base a changé")
    cas('hauteur changée, ARP : à confirmer', 'arp', 1.5, 'ESSAIUNE        NONE', 409, "la hauteur d'antenne de la base a changé")
    cas('antenne changée', 'arp', 2.0, 'ESSAIDEUX       NONE', 409, "l'antenne de la base n'est plus celle")
    cas('même antenne écrite autrement', 'arp', 2.0, 'essaiune', 200)
    cas('levé sans antenne connue', 'arp', 2.0, 'ESSAIUNE        NONE', 200, leve=None)

    def pendant(nom, point, change, attendu, message=''):
        """Base modifiée par une transaction encore ouverte quand la demande arrive : la demande attend le
        verrou, la transaction se termine, et la réponse doit tenir compte de ce qu'elle a changé."""
        poser(base_url, ad.R0, 'marker', 2.0)
        q(base_url, f"UPDATE bases SET antenna_real = 'ESSAIUNE        NONE' WHERE mountpoint = '{MP}'")
        ident = q(base_url, "INSERT INTO abs_surveys (mountpoint, ends_at, status, antenna, arp_height_m, result) VALUES "
                            f"('{MP}', now(), 'done', 'ESSAIUNE        NONE', 2.0, '{pos}') RETURNING id").split()[0]
        avant = ad.etat(base_url)['ref']
        u = urllib.parse.urlsplit(base_url)
        tr = subprocess.Popen([str(socle.pg_bin() / 'psql'), '-X', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                               '-d', 'adopt', '-v', 'ON_ERROR_STOP=1', '-Atq'], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, text=True)
        try:
            tr.stdin.write(f"BEGIN;\nUPDATE bases SET {change} WHERE mountpoint = '{MP}';\nSELECT 'ouverte';\n")
            tr.stdin.flush()
            ouverte = tr.stdout.readline().strip() == 'ouverte'
            rep = []
            fil = threading.Thread(target=lambda: rep.append(requete(
                port, 'POST', f'/api/v1/surveys/{ident}/adopt', {'point': point}, jeton=jeton)))
            fil.start()
            attente = attendre(lambda: q(base_url, "SELECT count(*) FROM pg_stat_activity WHERE datname = 'adopt' AND "
                                                   "wait_event_type = 'Lock' AND query LIKE '%FROM bases%FOR UPDATE%'") != '0', 10)
            tr.stdin.write('COMMIT;\n')
            tr.stdin.close()
            fini = tr.wait(timeout=30) == 0
            fil.join(60)
        finally:
            if tr.poll() is None:
                tr.kill()
                tr.wait()
            tr.stdout.close()
        s, js = rep[0] if rep else (None, 'aucune réponse')
        apres = ad.etat(base_url)['ref']
        ok = ouverte and attente and fini and s == attendu and (
            (apres == avant and message in str(js)) if attendu == 409 else proche(apres, ad.R1))
        verifier(ok, f'P4e : {nom} : {s} (attendu {attendu}), demande en attente du verrou : {bool(attente)} '
                     f'{js if s != 200 else ""}')

    pendant('antenne en cours de changement', 'arp', "antenna_real = 'ESSAIDEUX       NONE'", 409,
            "l'antenne de la base n'est plus celle")
    pendant('hauteur en cours de changement, repère au sol', 'marker', 'arp_height_m = 1.5', 409,
            "la hauteur d'antenne de la base a changé")
    pendant('nom de la base en cours de changement (sans effet)', 'arp', "identifier = 'autre nom'", 200)

    # Levé recalculé pendant que la demande attend le verrou de la base : c'est le nouveau qui est jugé.
    def recalcul(nom, resultat, code, corps):
        poser(base_url, ad.R0, 'arp', None)
        ident = q(base_url, "INSERT INTO abs_surveys (mountpoint, ends_at, status, result, computed_at) VALUES "
                            f"('{MP}', now(), 'done', '{pos}', '2026-12-01 10:00:00+00') RETURNING id").split()[0]
        u = urllib.parse.urlsplit(base_url)
        tr = subprocess.Popen([str(socle.pg_bin() / 'psql'), '-X', '-h', u.hostname, '-p', str(u.port), '-U', u.username,
                               '-d', 'adopt', '-v', 'ON_ERROR_STOP=1', '-Atq'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        rep = []
        try:
            tr.stdin.write(f"BEGIN;\nSELECT 'ouverte' FROM bases WHERE mountpoint = '{MP}' FOR UPDATE;\n")
            tr.stdin.flush()
            ouverte = tr.stdout.readline().strip() == 'ouverte'
            fil = threading.Thread(target=lambda: rep.append(requete(
                port, 'POST', f'/api/v1/surveys/{ident}/adopt', {'point': 'arp', **corps}, jeton=jeton)))
            fil.start()
            attente = attendre(lambda: q(base_url, "SELECT count(*) FROM pg_stat_activity WHERE datname = 'adopt' AND "
                                                   "wait_event_type = 'Lock' AND query LIKE '%FROM bases%FOR UPDATE%'") != '0', 10)
            q(base_url, f"UPDATE abs_surveys SET result = {resultat}, computed_at = '2026-12-15 10:00:00+00' WHERE id = {ident}")
            tr.stdin.write('COMMIT;\n')
            tr.stdin.close()
            tr.wait(timeout=30)
            fil.join(60)
        finally:
            if tr.poll() is None:
                tr.kill()
                tr.wait()
            tr.stdout.close()
        s, js = rep[0] if rep else (None, {})
        ok = ouverte and attente and s == (409 if code else 400) and proche(ad.etat(base_url)['ref'], ad.R0) and (not code or js.get('code') == code)
        verifier(ok, f'P4e : {nom} : {s} {js.get("code")} (attendu {code or 400}), demande en attente du verrou : {bool(attente)}')

    vu = {'confirm': True, 'expected_computed_at': '2026-12-01T10:00:00+00:00', 'expected_reasons': []}
    recalcul('levé recalculé, devenu contradictoire', f"'{resultat_leve(ecart=(0.3, 0, 0))}'", 'survey_unreliable', vu)
    recalcul('levé recalculé, toujours bon', f"'{resultat_leve(ecart=(0.003, 0, 0))}'", 'survey_changed', vu)
    recalcul('levé recalculé, sans date attendue', f"'{resultat_leve(ecart=(0.3, 0, 0))}'", 'survey_unreliable', {'confirm': True})
    recalcul('résultat retiré', 'NULL', None, vu)
    q(base_url, f"UPDATE bases SET antenna_real = NULL WHERE mountpoint = '{MP}'; DELETE FROM abs_surveys")
    ad.preparer_base(base_url)
    q(base_url, f"UPDATE bases SET ref_point = 'marker', arp_height_m = 2.0 WHERE mountpoint = '{MP}'")


def leves_base_changee(base_url, port, jeton):
    """La base a pu changer depuis le levé : la liste et l'adoption disent la même chose, et c'est la liste qui le dit d'abord."""
    print('== P4h : adoption d\'un levé, la base d\'aujourd\'hui')
    ant = 'ESSAIUNE        NONE'
    loin = lambda d: (ad.R1[0] + d, ad.R1[1], ad.R1[2])  # noqa: E731
    paris = (4201792.0, 177945.0, 4779286.0)             # à environ 600 km

    def cas(nom, avant='', verdict='ok', raisons=(), point='arp', texte='', conseil='', corps=None, code=None):
        """`avant` : ce qui change entre le levé et l'adoption, en SQL ({mp} : la base, {n} : le levé)."""
        poser(base_url, ad.R0, 'arp', 2.0)
        q(base_url, f"DELETE FROM base_positions; DELETE FROM station_reference_declarations; DELETE FROM abs_surveys; "
                    f"UPDATE bases SET state = 'active', ref_frame = 'ETRF2000', antenna_real = '{ant}' WHERE mountpoint = '{MP}'")
        n = q(base_url, "INSERT INTO abs_surveys (mountpoint, starts_at, ends_at, computed_at, status, antenna, arp_height_m, result) VALUES "
                        f"('{MP}', now() - interval '10 days', now() - interval '9 days', now(), 'done', '{ant}', 2.0, '{resultat_leve()}') "
                        "RETURNING id").split()[0]
        # Le repère est lu avant le changement, comme sur une page restée ouverte.
        s, js = requete(port, 'GET', f'/api/v1/bases/{MP}/surveys', jeton=jeton)
        repere = js.get('frame')
        if avant:
            q(base_url, avant.format(mp=f"'{MP}'", n=n))
        s, js = requete(port, 'GET', f'/api/v1/bases/{MP}/surveys', jeton=jeton)
        avis = (js.get('adoption_checks') or {}).get(n) or {}
        avis = (avis.get('points') or {}).get(point, avis)
        verifier(s == 200 and avis.get('verdict') == verdict and avis.get('reasons') == list(raisons) and texte in avis.get('fr', '')
                 and bool(avis.get('en')) == bool(raisons) and conseil in avis.get('advice_fr', '')
                 and bool(avis.get('advice_en')) == (verdict == 'refused'), f'P4h : {nom} : liste {avis}')
        # Sans accord : la réponse de l'adoption est l'avis de la liste.
        attendu = code or {'ok': None, 'confirm': 'survey_confirm_required', 'refused': 'survey_unreliable'}[verdict]
        envoi = {'point': point, 'expected_reasons': list(raisons), 'expected_frame': repere, **(corps or {})}
        e = ad.etat(base_url)
        s, js = requete(port, 'POST', f'/api/v1/surveys/{n}/adopt', envoi, jeton=jeton)
        apres = ad.etat(base_url)
        if attendu is None:
            verifier(s == 200 and proche(apres['ref'], ad.R1), f'P4h : {nom} : adopté ({s} {js if s != 200 else ""})')
            return
        verifier(s == 409 and apres == e and js.get('code') == attendu and js.get('reasons') == list(raisons)
                 and avis.get('fr', '-') in js.get('error', '') and avis.get('en', '-') in js.get('error_en', '')
                 and conseil in js.get('error', ''), f'P4h : {nom} : {s} {js}')
        s, js = requete(port, 'POST', f'/api/v1/surveys/{n}/adopt', {**envoi, 'confirm': True}, jeton=jeton)
        verifier(s == (200 if attendu == 'survey_confirm_required' else 409), f'P4h : {nom}, avec accord : {s} {js if s != 200 else ""}')

    declare = ("INSERT INTO station_reference_declarations (mountpoint, effective_at, reason, source_generation, "
               "reference_generation_at_declaration, idem_key) VALUES ({{mp}}, now() - interval '{} days', '{}', 0, 0, gen_random_uuid());").format
    annonce = lambda p: ("INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES ({mp}, 'rtcm1005', "  # noqa: E731
                         f"{p[0]}, {p[1]}, {p[2]});")
    reference = lambda p: f"UPDATE bases SET ref_x = {p[0]}, ref_y = {p[1]}, ref_z = {p[2]} WHERE mountpoint = {{mp}};"  # noqa: E731
    cas('rien de changé')
    cas('antenne déclarée déplacée depuis', declare(3, 'antenna_moved'), 'confirm', ['antenna_moved_since'], texte='déclarée déplacée le 20')
    cas('antenne déclarée remplacée pendant les mesures', declare(9.5, 'antenna_replaced'), 'confirm', ['antenna_moved_since'], texte='déclarée remplacée le 20')
    cas('antenne déplacée avant le levé', declare(11, 'antenna_moved'))
    cas('récepteur remplacé depuis', declare(3, 'receiver_replaced'))
    cas('1005 à 9 m', annonce(loin(9)))
    cas('1005 à 523,4 m', annonce(loin(523.4)), 'confirm', ['far_from_base'], texte='à 523,40 m de la position que la base annonce (1005)')
    cas('référence à 800 m (appairage au centième de degré)', reference(loin(800)), 'confirm', ['far_from_base'],
        texte='à 800,00 m de la position de référence actuelle')
    cas('ancienne 1005 loin, dernière au bon endroit', annonce(loin(700)).replace("source, x", "at, source, x").replace("'rtcm1005'", "now() - interval '1 day', 'rtcm1005'") + annonce(loin(1)))
    cas('1005 à 600 km, référence au bon endroit', annonce(paris), 'confirm', ['far_from_base'], texte=' km de la position que la base annonce')
    cas('tout ce que le hub sait est à 600 km', reference(paris) + annonce(paris), 'refused', ['too_far_from_base'], texte='(limite : 50 km)',
        conseil='Vérifier la position de la base')
    cas('1005 vide d\'un récepteur qui démarre', annonce((0, 0, 0)))
    cas('hauteur changée, ARP', 'UPDATE bases SET arp_height_m = 3.0 WHERE mountpoint = {mp}', 'confirm', ['antenna_height_changed'],
        texte='(2,000 m, puis 3,000 m)')
    cas('hauteur changée, repère au sol', 'UPDATE bases SET arp_height_m = 3.0 WHERE mountpoint = {mp}', 'refused', ['marker_height_changed'],
        point='marker', conseil="refaire un levé ; si seule la valeur saisie était fausse, adopter l'ARP")
    cas('hauteur déclarée après un levé fait sans elle', 'UPDATE abs_surveys SET arp_height_m = NULL WHERE id = {n}')
    cas('autre antenne', "UPDATE bases SET antenna_real = 'ESSAIDEUX       NONE' WHERE mountpoint = {mp}", 'refused', ['antenna_changed_since'],
        conseil='Si l\'antenne a été remplacée')
    cas('base archivée', "UPDATE bases SET state = 'archived' WHERE mountpoint = {mp}", 'refused', ['base_archived'], conseil='Réactiver la base')
    itrf = "UPDATE bases SET ref_frame = 'ITRF2020' WHERE mountpoint = {mp}"
    cas('repère changé entre la lecture et l\'accord', itrf, code='survey_changed')
    cas('repère changé, client qui ne dit pas le sien', itrf, corps={'expected_frame': None})
    cas('tout à la fois', declare(3, 'antenna_moved') + annonce(loin(20)) + 'UPDATE bases SET arp_height_m = 3.0 WHERE mountpoint = {mp}', 'confirm',
        ['antenna_moved_since', 'antenna_height_changed', 'far_from_base'])
    q(base_url, "DELETE FROM base_positions; DELETE FROM station_reference_declarations; DELETE FROM abs_surveys; "
                f"UPDATE bases SET state = 'active', ref_frame = 'ETRF2000', antenna_real = NULL WHERE mountpoint = '{MP}'")


def leves_avant(base_url, port, jeton):
    """Ce qui empêchera d'adopter un levé se dit avant de le lancer, dans la liste et dans la réponse au lancement."""
    print('== P4i : avant de lancer un levé')

    def cas(nom, antenne, codes, controles=''):
        q(base_url, f"DELETE FROM abs_surveys; DELETE FROM stream_qc; UPDATE bases SET antenna_real = {antenne} WHERE mountpoint = '{MP}'; {controles}")
        s, js = requete(port, 'GET', f'/api/v1/bases/{MP}/surveys', jeton=jeton)
        avant = js.get('launch_checks') or []
        verifier(s == 200 and [x['code'] for x in avant] == codes and all(x['fr'] and x['en'] and x['verdict'] in ('confirm', 'refused') for x in avant),
                 f'P4i : {nom} : liste {avant}')
        s, js = requete(port, 'POST', f'/api/v1/bases/{MP}/surveys', {'hours': 24}, jeton=jeton)
        verifier(s == 200 and js.get('id') and (js.get('warnings') or []) == avant, f'P4i : {nom} : lancé, avec le même avertissement ({s} {js})')

    qc = lambda epoques, fenetres=30: ("INSERT INTO stream_qc (mountpoint, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats, bands, has_1005, "  # noqa: E731
                                       f"has_1033, has_1230, has_eph, score) SELECT '{MP}', 60, 1, 1, 0, {epoques}, '{{{{}}}}', '{{{{}}}}', '{{{{}}}}', true, true, "
                                       f"true, true, 100 FROM generate_series(1, {fenetres}) i").replace('{{', '{').replace('}}', '}')
    cas('antenne étalonnée', "'ESSAIUNE        NONE'", [])
    cas('aucune antenne', 'NULL', ['antenna_missing'])
    cas('ADVNULLANTENNA', "'ADVNULLANTENNA'", ['antenna_missing'])
    cas('antenne absente de la table', "'ESSAITROIS      NONE'", ['antenna_not_in_table'])
    cas('radôme non étalonné', "'ESSAIUNE        SCIS'", ['radome_not_calibrated'])
    bonne = "'ESSAIUNE        NONE'"
    for t, codes in ((1, []), (15, []), (30, []), (60, []), (45, ['interval_not_supported']), (120, ['interval_not_supported'])):
        # Époques par fenêtre de 60 s, en moyenne.
        cas(f'une mesure toutes les {t} s', bonne, codes, qc(60 // t) if 60 % t == 0 else qc(f'(i * 60 / {t}) - ((i - 1) * 60 / {t})', 60))
    cas('cadence de 45 s vue pendant dix minutes seulement', bonne, [], qc('1 + (i % 3 = 0)::int', 10))
    q(base_url, f"DELETE FROM abs_surveys; DELETE FROM stream_qc; UPDATE bases SET antenna_real = NULL WHERE mountpoint = '{MP}'")


def leves_douteux(base_url, port, jeton):
    """Un levé douteux ne devient la référence qu'avec l'accord de l'opérateur, ou pas du tout (docs/hub-c/adoption-leve.md)."""
    print('== P4f : adoption d\'un levé selon sa qualité')
    q(base_url, f"DELETE FROM abs_surveys; UPDATE bases SET antenna_real = NULL WHERE mountpoint = '{MP}'")

    def cas(nom, resultat, verdict, raisons):
        poser(base_url, ad.R0, 'arp', None)
        ident = q(base_url, "INSERT INTO abs_surveys (mountpoint, ends_at, status, result) VALUES "
                            f"('{MP}', now(), 'done', '{resultat}') RETURNING id").split()[0]
        s, js = requete(port, 'GET', f'/api/v1/bases/{MP}/surveys', jeton=jeton)
        avis = (js.get('adoption_checks') or {}).get(ident) or {}
        verifier(s == 200 and avis.get('verdict') == verdict and avis.get('reasons') == raisons
                 and bool(avis.get('fr')) == bool(avis.get('en')) == bool(raisons), f'P4f : {nom} : liste {avis}')

        def adopter(corps, attendu, code=None):
            avant = ad.etat(base_url)
            s, js = requete(port, 'POST', f'/api/v1/surveys/{ident}/adopt', {'point': 'arp', **corps}, jeton=jeton)
            apres = ad.etat(base_url)
            if attendu == 200:
                ok = s == 200 and proche(apres['ref'], ad.R1)
            else:
                ok = s == attendu and apres == avant
            if code:
                ok = ok and (js.get('code') == code and js.get('reasons') == raisons and avis.get('fr', '-') in js.get('error', '')
                             and avis.get('en', '-') in js.get('error_en', ''))
            verifier(ok, f'P4f : {nom}, {corps or "sans confirmation"} : {s} (attendu {attendu} {code or ""}) {js if s != 200 else ""}')

        adopter({'confirm': 'oui'}, 400)
        if verdict == 'refused':
            for corps in ({}, {'confirm': False}, {'confirm': True}):
                adopter(corps, 409, 'survey_unreliable')
        elif verdict == 'confirm':
            for corps in ({}, {'confirm': False}, {'confirm': None}):
                adopter(corps, 409, 'survey_confirm_required')
            adopter({'confirm': True}, 200)
        else:
            adopter({}, 200)

    r = resultat_leve
    cas('levé bon', r(), 'ok', [])
    cas('écart de 1 cm en plan', r(ecart=(0.01, 0, 0.001)), 'ok', [])
    cas('écart de 1,01 cm en plan', r(ecart=(0, -0.0101, 0.001)), 'confirm', ['solutions_differ'])
    cas('écart de 2 cm en hauteur', r(ecart=(0.001, 0, -0.02)), 'ok', [])
    cas('écart de 2,01 cm en hauteur', r(ecart=(0.001, 0, -0.0201)), 'confirm', ['solutions_differ'])
    cas('écart de 5 cm', r(ecart=(0.05, 0, 0.05)), 'confirm', ['solutions_differ'])
    cas('écart de 5,01 cm en plan', r(ecart=(-0.0501, 0, 0)), 'refused', ['solutions_disagree'])
    cas('écart de 5,01 cm en hauteur', r(ecart=(0, 0, 0.0501)), 'refused', ['solutions_disagree'])
    cas('écart de 40 m, 1589 époques fixées sur 2881, précision inconnue',
        r(ecart=(-3.902, -0.338, -40.273), epoques=(1589.0, 2881.0), sigma=(None, None, None)), 'refused',
        ['solutions_disagree', 'sigma_missing'])
    # La part d'époques fixées se montre, elle ne décide plus rien.
    cas('4 % d\'époques fixées', r(epoques=(107, 2880)), 'ok', [])
    cas('nombre d\'époques fixées inconnu', r(epoques=None), 'ok', [])
    cas('second calcul absent', r(ecart=None), 'confirm', ['no_second_opinion'])
    cas('un seul système suivi : deux fois le même calcul', r(ecart=(0.0, 0.0, 0.0)), 'confirm', ['no_second_opinion'])
    cas('Galileo suivi une époque sur deux', r(part_4gal=0.5), 'confirm', ['no_second_opinion'])
    cas('Galileo suivi à 80 % des époques', r(part_4gal=0.8), 'ok', [])
    cas('précision absente', r(sigma=(None, None, None)), 'confirm', ['sigma_missing'])
    cas('précision de 3 cm', r(sigma=(0.001, 0.001, 0.03)), 'confirm', ['sigma_high'])
    cas('précision de 6 cm', r(sigma=(0.001, 0.001, 0.06)), 'refused', ['sigma_too_high'])
    # Les dernières solutions s'accordent (check_ge_minus_g_enu), pas la position retenue.
    accord = {'check_ge_minus_g_enu': (0.001, 0.001, 0.001)}
    cas('position retenue à 99 cm de la dernière solution', r(derniere=(0.7, 0, 0.7), **accord), 'refused', ['mean_disagrees'])
    cas('position retenue à 3 cm de la dernière solution', r(derniere=(0, 0, 0.03), **accord), 'confirm', ['mean_differs'])
    cas('positions retenues des deux calculs à 30 cm', r(ecart=(0.3, 0, 0), **accord), 'refused', ['solutions_disagree'])
    cas('base déplacée de 10 cm à midi', r(moities_plan_m=0.1), 'refused', ['halves_disagree'])
    cas('deux moitiés à 3 cm', r(moities_haut_m=0.03), 'confirm', ['halves_differ'])
    cas('une moitié sans position', r(moities_plan_m=None), 'confirm', ['half_missing'])
    cas('levé de 6 h', r(duree_h=6), 'refused', ['too_short'])
    cas('levé de 22 h avec un trou de 3 h', r(duree_h=22, trou_h=3), 'confirm', ['short_session', 'long_gap'])
    cas('récepteur à une fréquence', r(part_5gps=0), 'refused', ['too_few_dual_gps'])
    cas('antenne changée pendant les mesures', r(changement=True), 'refused', ['equipment_changed'])
    cas('orbites de la veille', r(jour_orbites='2026-347'), 'refused', ['products_other_day'])
    cas('sans antenne', r(antenne=False), 'refused', ['antenna_missing'])
    cas('ADVNULLANTENNA', r(antenne='ADVNULLANTENNA'), 'refused', ['antenna_missing'])
    cas('antenne absente de la table', r(antenne_dans_table=False), 'refused', ['antenna_not_in_table'])
    cas('table d\'antennes sans satellite', r(satellites_dans_table=False), 'refused', ['satellite_antennas_missing'])
    cas('étalonnage sans L2', r(etalonnage_l2=False), 'confirm', ['calibration_incomplete'])
    cas('étalonnage sans le radôme', r(radome_exact=False), 'confirm', ['radome_not_calibrated'])
    # Levés d'avant « mesures_n » : jugés sur ce qu'ils portent, jamais acceptés sans accord.
    ancien = {'mesures_n': None}
    cas('levé d\'avant la mise à jour', r(**ancien), 'confirm', ['no_second_opinion', 'older_version'])
    cas('levé d\'avant, sans aucune valeur', r(ecart=None, epoques=None, sigma=None, derniere=None, antenne=False, **ancien), 'confirm',
        ['no_second_opinion', 'sigma_missing', 'older_version'])
    cas('levé d\'avant, sans modèle d\'antenne', r(antenna=None, **ancien), 'refused', ['antenna_missing', 'no_second_opinion', 'older_version'])
    q(base_url, 'DELETE FROM abs_surveys')
    ad.preparer_base(base_url)
    q(base_url, f"UPDATE bases SET ref_point = 'marker', arp_height_m = 2.0 WHERE mountpoint = '{MP}'")


def leve_change(base_url, port, jeton, journal):
    """L'accord vaut pour le levé montré : recalculé ou jugé autrement entre-temps, il est montré de nouveau."""
    print('== P4g : levé changé entre l\'affichage et l\'accord')

    def montrer():
        s, js = requete(port, 'GET', f'/api/v1/bases/{MP}/surveys', jeton=jeton)
        return js['surveys'][0]['computed_at'], js['adoption_checks'][ident]['reasons']

    def adopter(nom, corps, attendu, code=None, contient=''):
        poser(base_url, ad.R0, 'arp', None)
        avant = ad.etat(base_url)
        s, js = requete(port, 'POST', f'/api/v1/surveys/{ident}/adopt', {'point': 'arp', **corps}, jeton=jeton)
        apres = ad.etat(base_url)
        ok = s == attendu and (proche(apres['ref'], ad.R1) if attendu == 200 else apres == avant)
        ok = ok and (code is None or (js.get('code') == code and contient in js.get('error', '') and bool(js.get('error_en'))))
        verifier(ok, f'P4g : {nom} : {s} (attendu {attendu} {code or ""}) {js if s != 200 else ""}')
        return js

    def poser_leve(resultat, quand):
        q(base_url, f"UPDATE abs_surveys SET result = '{resultat}', computed_at = '{quand}' WHERE id = {ident}")

    r = resultat_leve
    ident = q(base_url, "INSERT INTO abs_surveys (mountpoint, ends_at, status, result, computed_at) VALUES "
                        f"('{MP}', now(), 'done', '{r(ecart=(0.012, 0, 0.001))}', '2026-12-01 10:00:00.123456+00') RETURNING id").split()[0]
    quand, raisons = montrer()
    vu = {'expected_computed_at': quand, 'expected_reasons': raisons}
    verifier(raisons == ['solutions_differ'], f'P4g : raisons montrées ({raisons}, calculé le {quand})')
    adopter('sans accord', vu, 409, 'survey_confirm_required')
    adopter('accord donné à ce qui a été montré', {'confirm': True, **vu}, 200)
    lignes = [x for x in journal() if f'levé {ident} ' in x]
    verifier(any('adopté' in x and 'par le compte ' in x for x in lignes) and any('non faite' in x and 'par le compte ' in x for x in lignes),
             f'P4g : le journal du hub nomme le compte ({lignes[-2:]})')
    poser_leve(r(ecart=(0.049, 0, 0.049), part_4gal=0.0, sigma=None), '2026-12-15 10:00:00.123456+00')
    js = adopter('recalculé depuis l\'affichage', {'confirm': True, **vu}, 409, 'survey_changed', "aucun second calcul n'a pu contrôler")
    verifier(js.get('reasons') == ['solutions_differ', 'no_second_opinion', 'sigma_missing'], f'P4g : les nouvelles raisons sont rendues ({js})')
    quand, raisons = montrer()
    adopter('accord donné aux nouvelles raisons', {'confirm': True, 'expected_computed_at': quand, 'expected_reasons': raisons[::-1]}, 200)
    adopter('même calcul, raison jamais montrée', {'confirm': True, 'expected_computed_at': quand, 'expected_reasons': raisons[:2]}, 409,
            'survey_changed')
    adopter('raison en double', {'confirm': True, 'expected_reasons': raisons[:2] + raisons[:1]}, 409, 'survey_changed')
    adopter('client qui n\'envoie que « confirm »', {'confirm': True}, 200)
    adopter('champs nuls', {'confirm': True, 'expected_computed_at': None, 'expected_reasons': None}, 200)
    adopter('date illisible', {'confirm': True, 'expected_computed_at': 'hier'}, 400)
    adopter('raisons d\'une autre forme', {'confirm': True, 'expected_reasons': 'no_second_opinion'}, 400)
    # Levé sans reproche : une autre position que celle montrée n'est pas adoptée non plus.
    poser_leve(r(), '2026-12-16 10:00:00+00')
    adopter('levé bon, recalculé depuis l\'affichage', {'expected_computed_at': quand, 'expected_reasons': []}, 409, 'survey_changed')
    adopter('levé bon, tel que montré', {'expected_computed_at': montrer()[0], 'expected_reasons': []}, 200)
    poser_leve(r(ecart=(0.3, 0, 0)), '2026-12-17 10:00:00+00')
    adopter('devenu contradictoire', {'confirm': True, **vu}, 409, 'survey_unreliable')
    q(base_url, 'DELETE FROM abs_surveys')
    ad.preparer_base(base_url)
    q(base_url, f"UPDATE bases SET ref_point = 'marker', arp_height_m = 2.0 WHERE mountpoint = '{MP}'")


def migration_des_bases_en_place(base_url):
    """Avant la migration 0191, une 1005 prise comme référence gardait le point « repère au sol »."""
    print('== C11 : migration 0191 sur des bases existantes')
    depot = ICI.parents[2]
    f = next(iter((depot / 'crates' / 'hub' / 'migrations').glob('0191_*.sql')), None)
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, ref_x, ref_y, ref_z, ref_source, ref_point) VALUES "
                "('ANC1', 'local', 'active', 1, 2, 3, 'rtcm1005', 'marker'), ('ANC2', 'local', 'active', 1, 2, 3, 'levé', 'marker')")
    if verifier(f is not None, 'C11 : migration présente'):
        q(base_url, f.read_text(encoding='utf-8'))
        r = q(base_url, "SELECT to_regclass('base_ppp_mean_settings') IS NOT NULL AND ppp_mean_settings('ANC1') IS NOT NULL")
        verifier(r == 't', f'C11 : réglages de la moyenne PPP prêts ({r})')
        r = q(base_url, "SELECT string_agg(mountpoint || '=' || COALESCE(ref_point, 'NULL'), ' ' ORDER BY mountpoint) FROM bases "
                        "WHERE mountpoint LIKE 'ANC_'")
        verifier(r == 'ANC1=NULL ANC2=marker', f'C11 : point effacé pour une 1005, gardé pour un levé ({r})')


def main():
    ap = argparse.ArgumentParser()
    for o in ('--c', '--poller', '--transform', '--faux-caster', '--gnss'):
        ap.add_argument(o, required=True)
    a = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(tempfile.mkdtemp(prefix='essai-point-ref-'))
    print(f'dossier de l\'essai : {racine}')
    socle.psql(base_url, 'postgres', 'CREATE DATABASE adopt')
    fc, mapi_port = ad.demarrer_faux_mapi(Path(a.faux_caster).resolve(), racine / 'mapi', racine / 'mapi.log')
    source = Source1006()
    ntrip = ad.FauxNtrip(ad.R0)
    (racine / 'caster').mkdir()
    extra = {'ADMIN_PASSWORD': ad.ADMIN, 'CASTER_ADM_PORT': str(mapi_port), 'CASTER_PORT': str(ntrip.port),
             'CASTER_CONFIG_DIR': str(racine / 'caster'), 'MAPI_PASSWORD': 'mapi-factice', 'MH_LOG': 'info',
             'HUB_ARCHIVE_DAYS': '30', 'PPP_ANTEX': str(racine / 'essai.atx')}
    (racine / 'essai.atx').write_text(table(satellites=False))
    pile = ad.Pile(a, base_url, socle.url_pour(base_url, 'adopt'), racine, extra, 'hub')
    verifier(pile.demarrer(), 'le hub démarre')
    port = pile.h.port
    jeton = ad.connexion(port)
    statut, _ = requete(port, 'PUT', '/api/v1/ppp/adoption/settings', {'min_n': 60}, jeton=jeton)
    verifier(statut == 200, 'minimum explicite de 60 pour ces scénarios')
    verifier(bool(jeton), 'connexion de l\'administrateur')

    # --- P1 : repère au sol sans hauteur : le relais refuse, le dit, et ne publie rien.
    print('== P1 : référence au repère au sol, hauteur d\'antenne inconnue')
    ad.preparer_base(base_url)
    q(base_url, f"UPDATE bases SET ref_point = 'marker', arp_height_m = NULL WHERE mountpoint = '{MP}'")
    q(base_url, "INSERT INTO transform_rules (id, name, source_mount, target_mount, rules, enabled, target_password) "
                f"VALUES (1, 'essai', '{MP}', '{CIBLE}', '{{\"position_from_reference\": true}}', true, 'mdp-cible')")
    pile.lancer_transform()
    st = attendre(lambda: 'repère au sol' in statut_relais(base_url) and statut_relais(base_url), 40)
    verifier(bool(st) and st.startswith('en attente') and "hauteur d'antenne inconnue" in st,
             f'P1 : le statut du relais dit le refus ({st or statut_relais(base_url)})')
    time.sleep(5)
    d = ntrip.derniere_1005()
    verifier(d is None and not ntrip.publications(), f'P1 : aucune 1005 publiée (dernière : {d and d[1]})')
    verifier('repère au sol' in alerte_ouverte(base_url), 'P1 : alerte ouverte sur le relais')

    # --- P2 : hauteur donnée par l'API : 1005 à l'ARP, alerte close.
    print('== P2 : hauteur de l\'ARP renseignée (1,50 m)')
    s, _ = requete(port, 'PATCH', f'/api/v1/bases/{MP}', {'arp_height_m': 1.5}, jeton=jeton)
    arp = monter(ad.R0, 1.5)
    t = ad.attendre_relais_a(ntrip, arp, 60)
    verifier(s == 200 and t is not None, f'P2 : 1005 publiée = ARP, 1,50 m au-dessus du repère ({t} s, '
             f'{(ntrip.derniere_1005() or [0, None])[1]})')
    verifier(attendre(lambda: not alerte_ouverte(base_url), 15) is True, 'P2 : alerte close')

    # --- P3 : hauteur retirée pendant que le relais tourne : la dernière position valable reste.
    print('== P3 : hauteur retirée, puis changée, relais en marche')
    pubs = len(ntrip.publications())
    q(base_url, f"UPDATE bases SET arp_height_m = NULL WHERE mountpoint = '{MP}'")
    st = attendre(lambda: 'dernière position valable' in statut_relais(base_url) and statut_relais(base_url), 20)
    verifier(bool(st) and "hauteur d'antenne inconnue" in st, f'P3 : statut honnête ({st or statut_relais(base_url)})')
    t0 = time.time()
    time.sleep(8)
    d = ntrip.derniere_1005(apres=t0)
    verifier(d and proche(d[1], arp), f'P3 : l\'ARP déjà diffusé reste diffusé ({d and d[1]})')
    verifier('repère au sol' in alerte_ouverte(base_url), 'P3 : alerte ouverte')
    q(base_url, f"UPDATE bases SET arp_height_m = 2.0 WHERE mountpoint = '{MP}'")
    t = ad.attendre_relais_a(ntrip, monter(ad.R0, 2.0), 30)
    verifier(t is not None and len(ntrip.publications()) == pubs, f'P3 : hauteur 2,00 m prise sans coupure ({t} s)')
    verifier(attendre(lambda: not alerte_ouverte(base_url), 15) is True, 'P3 : alerte close')

    # --- P4 : adoption PPP. Moyenne à l'antenne, référence au repère au sol : refusée.
    print('== P4 : adoption de la moyenne PPP, référence au repère au sol')
    sans = ("antenne sans modèle ANTEX : solutions au centre de phase, référence au repère au sol (écart vertical de "
            "quelques cm possible)")
    q(base_url, f"UPDATE base_ppp_state SET feed = jsonb_build_object('point', '{sans}') WHERE mountpoint = '{MP}'")
    ad.noter_reglages(base_url)
    e0 = ad.etat(base_url)
    r = ad.adopter(port, jeton, cle='point-p4')
    msg = str((r.get('corps') or {}).get('error'))
    verifier(r['statut'] == 409 and "hauteur d'antenne" in msg, f'P4 : refusée ({r["statut"]} : {msg})')
    verifier(ad.etat(base_url) == e0, 'P4 : rien de changé')
    q(base_url, "UPDATE base_ppp_state SET feed = jsonb_build_object('point', "
                f"'solutions exprimées au repère au sol de la référence') WHERE mountpoint = '{MP}'")
    r = ad.adopter(port, jeton, cle='point-p4b')
    f = (r.get('corps') or {}).get('adoption') or {}
    verifier(r['statut'] == 200 and f.get('point') == 'marker', f'P4 : moyenne au repère au sol adoptée ({r["statut"]})')
    dt, fv = ad.attendre_etat(port, jeton, f.get('id'), 'diffusee_verifiee', 90)
    lu = ((fv or {}).get('relais') or [{}])[0].get('lu')
    verifier(dt is not None and proche(lu, monter(ad.R1, 2.0)),
             f'P4 : diffusée et vérifiée à l\'ARP, 2,00 m au-dessus du repère adopté ({dt} s, {lu})')
    q(base_url, f"UPDATE bases SET arp_height_m = NULL, ref_x = ref_x + 0.01 WHERE mountpoint = '{MP}'")
    ad.noter_reglages(base_url)
    r = ad.adopter(port, jeton, cle='point-p4c')
    f = (r.get('corps') or {}).get('adoption') or {}
    fa = attendre(lambda: (ad.fiche_par_id(port, jeton, f.get('id')) or {}).get('detail'), 60)
    verifier(r['statut'] == 200 and fa and "hauteur d'antenne inconnue" in fa,
             f'P4 : sans hauteur, l\'adoption reste en attente avec sa cause ({fa})')
    reglages_changes(base_url, port, jeton)
    leves(base_url, port, jeton)
    leves_base_changee(base_url, port, jeton)
    leves_avant(base_url, port, jeton)
    leves_douteux(base_url, port, jeton)
    leve_change(base_url, port, jeton, lambda: pile.h.texte().splitlines())

    # --- P4b : correction automatique de la surveillance : même règle.
    print('== P4b : correction automatique d\'une base déplacée, référence au repère au sol')
    q(base_url, 'UPDATE watch_config SET enabled = true, auto_correct = true, correct_after_h = 1 WHERE id = 1')
    # Des bases saines autour : deux bases déplacées sur trois seraient un mode commun, jamais corrigé.
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon) SELECT 'SAINE' || g, 'local', 'active', 43.6, 1.48 "
                "FROM generate_series(1, 40) g")
    au_repere = 'solutions exprimées au repère au sol de la référence'
    for mp, point in (('SURV1', sans), ('SURV2', au_repere), ('SURV3', au_repere), ('SURV4', au_repere),
                      ('SURV5', au_repere), ('SURV6', au_repere)):
        q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_x, ref_y, ref_z, ref_source, ref_frame, ref_point) "
                    f"VALUES ('{mp}', 'local', 'active', 43.6, 1.48, {ad.R0[0]}, {ad.R0[1]}, {ad.R0[2]}, 'levé', 'ETRF2000', 'marker')")
        q(base_url, f"UPDATE bases SET state = 'degraded' WHERE mountpoint = '{mp}'")
        q(base_url, "INSERT INTO base_ppp_state (mountpoint, status, at, mean_x, mean_y, mean_z, mean_n, feed) VALUES "
                    f"('{mp}', 'fixed', now(), {ad.R1[0]}, {ad.R1[1]}, {ad.R1[2]}, 100, jsonb_build_object('point', '{point}'))")
        q(base_url, "INSERT INTO base_ppp (mountpoint, at, x, y, z, fixed, de, dn, du, sigma_u, n_sat) SELECT "
                    f"'{mp}', now() - make_interval(secs => g), {ad.R1[0]}, {ad.R1[1]}, {ad.R1[2]}, true, 0.3, 0, 0, 0.01, 20 "
                    "FROM generate_series(1, 20) g")
        if mp != 'SURV6':
            ad.noter_reglages(base_url, mp)
        q(base_url, "INSERT INTO base_watch (mountpoint, verdict, confidence, summary, evidence, since, last_action, action_at, prior_state) "
                    f"VALUES ('{mp}', 'moved', 0.95, '', '{{}}', now() - interval '10 hours', 'degraded', now() - interval '10 hours', "
                    "'active') ON CONFLICT (mountpoint) DO UPDATE SET verdict = 'moved', since = now() - interval '10 hours', "
                    "last_action = 'degraded', prior_state = 'active'")
    # SURV5 : hauteur changée depuis le calcul de la moyenne ; SURV6 : réglages du calcul non notés.
    q(base_url, "UPDATE bases SET arp_height_m = 1.5 WHERE mountpoint = 'SURV5'")
    # SURV3 et SURV4 : même moyenne PPP, mais le déplacement est vu par le RTK et par le réseau, qui ne
    # disent pas à quel point est leur solution.
    q(base_url, "INSERT INTO base_rtk_state (mountpoint, reference, status, at, mean_x, mean_y, mean_z, mean_n) VALUES "
                f"('SURV3', 'SAINE1', 'fixed', now(), {ad.R1[0]}, {ad.R1[1]}, {ad.R1[2]}, 100)")
    q(base_url, "INSERT INTO base_rtk (mountpoint, at, reference, fixed, de, dn, du, sigma_u, n_sat) SELECT "
                "'SURV3', now() - make_interval(secs => g), 'SAINE1', true, 0.3, 0, 0, 0.01, 20 FROM generate_series(1, 20) g")
    q(base_url, "INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs, "
                f"component_size, identifiable) VALUES ('SURV4', now(), 'moved', 0.3, 0, 0, {ad.R1[0]}, {ad.R1[1]}, {ad.R1[2]}, "
                "0.1, 3, 30, 4, true)")
    src = lambda mp: q(base_url, f"SELECT ref_source FROM bases WHERE mountpoint = '{mp}'")  # noqa: E731
    ok = attendre(lambda: src('SURV2') == 'auto-PPP', 150)
    verifier(ok, f'P4b : témoin corrigé, moyenne et référence au repère au sol ({src("SURV2")})')
    verifier(src('SURV1') == 'levé', f'P4b : position de l\'antenne non enregistrée comme repère au sol ({src("SURV1")})')
    for mp, qui in (('SURV3', 'RTK'), ('SURV4', 'réseau')):
        dit = f'position de {mp} non corrigée, la solution {qui}'
        ok = attendre(lambda: dit in pile.chemin_poller.read_text(errors='replace'), 150)  # noqa: B023
        verifier(ok and src(mp) == 'levé', f'P4b : solution {qui} refusée pour un repère au sol, et dite au journal ({src(mp)})')

    for mp, dit in (('SURV5', 'ont changé depuis le calcul de la moyenne PPP'), ('SURV6', 'rien ne dit avec quels réglages')):
        ok = attendre(lambda: any(f'position de {mp} non corrigée' in l and dit in l  # noqa: B023
                                  for l in pile.chemin_poller.read_text(errors='replace').splitlines()), 150)
        verifier(ok and src(mp) == 'levé', f'P4b : {mp}, moyenne d\'autres réglages non enregistrée, et dite au journal ({src(mp)})')

    # --- P5 : retour à la position de la 1005 : ce n'est plus le repère au sol.
    print('== P5 : référence remise à la 1005 de la base')
    q(base_url, f"DELETE FROM base_positions WHERE mountpoint = '{MP}' AND source = 'rtcm1005'")
    q(base_url, "INSERT INTO base_positions (mountpoint, source, x, y, z, lat, lon, h) VALUES "
                f"('{MP}', 'rtcm1005', {ad.R0[0]}, {ad.R0[1]}, {ad.R0[2]}, 43.6, 1.48, 100)")
    q(base_url, f"UPDATE bases SET arp_height_m = 2.0 WHERE mountpoint = '{MP}'")
    s, _ = requete(port, 'PATCH', f'/api/v1/bases/{MP}', {'reset_reference': True}, jeton=jeton)
    p = q(base_url, f"SELECT COALESCE(ref_point, 'NULL') FROM bases WHERE mountpoint = '{MP}'")
    t = ad.attendre_relais_a(ntrip, ad.R0, 30)
    verifier(s == 200 and p == 'NULL' and t is not None, f'P5 : 1005 = position de la base, hauteur non ajoutée ({p}, {t} s)')
    autres_chemins(base_url, port, jeton, ntrip, racine, source)
    rc = pile.arreter_transform()
    verifier(rc == 0, f'relais arrêté proprement ({rc})')

    # --- P6 : RINEX et PPK.
    print('== P6 : RINEX et PPK (observations simulées)')
    vrai = (4511611.51887119, 236443.54069182766, 4487560.540900275)
    repere = monter(vrai, -1.5)
    q(base_url, "INSERT INTO bases (mountpoint, origin, state, lat, lon, ref_x, ref_y, ref_z, ref_source, ref_frame, ref_point, "
                f"arp_height_m) VALUES ('CT01', 'local', 'active', 45.0, 3.0, {repere[0]!r}, {repere[1]!r}, {repere[2]!r}, "
                "'levé', 'ITRF2020', 'marker', 1.5)")
    t0 = (int(time.time()) // 3600 - 3) * 3600
    ref_sim = str((int(time.time()) // 86400 - 1) * 86400)
    gnss = str(Path(a.gnss).resolve())
    env = {'ASAN_OPTIONS': 'detect_leaks=1'}
    subprocess.run([gnss, 'archive', str(racine / 'hub' / 'archive'), 'CT01', str(t0), '1800', '1', '7', '1', '45.0', '3.0',
                    '300.0', '0', ref_sim], check=True, timeout=600, env=env)
    subprocess.run([gnss, 'rover', str(racine / 'rover.rtcm3'), str(t0 + 600), '60', '1', '7', '9', '45.0005', '3.0', '302.0',
                    '0', '0', ref_sim], check=True, timeout=600, env=env)
    iso = lambda s: datetime.datetime.fromtimestamp(s, datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')  # noqa: E731
    periode = 60

    def rinex(quoi):
        nonlocal periode
        periode += 60  # autre période : le produit précédent est gardé en mémoire par le hub
        ch = f'/api/v1/bases/CT01/rinex?from_utc={iso(t0 + 60)}&to_utc={iso(t0 + 60 + periode)}&interval_s=30'
        _, recu = http(port, ch, jeton)
        _, obs = http(port, ch + '&kind=obs', jeton)
        ref = (json.loads(recu) or {}).get('reference') or {}
        texte = gzip.decompress(obs).decode() if obs[:2] == b'\x1f\x8b' else obs.decode(errors='replace')
        approx = [l for l in texte.splitlines()[:60] if 'APPROX POSITION' in l]
        print(f'  {quoi} : {json.dumps(ref, ensure_ascii=False)} | {approx}')
        return ref, ([float(v) for v in approx[0][:42].split()] if approx else None)

    ref, approx = rinex('repère au sol, 1,50 m')
    ref_initiale = ref
    xyz = [ref.get(k) for k in ('x_m', 'y_m', 'z_m')]
    verifier(ref.get('point') == 'ARP' and None not in xyz and proche(xyz, vrai, 1e-4),
             'P6 : RINEX, repère au sol ramené à l\'ARP dans le reçu')
    verifier(approx and proche(approx, vrai, 1e-3), 'P6 : RINEX, APPROX POSITION à l\'ARP')
    s, js = requete(port, 'POST', '/api/v1/rover/devices', {'name': 'essai'}, jeton=jeton)
    rv = (js or {}).get('token', '')
    verifier(s == 201 and bool(rv), 'P6 : appareil d\'essai')

    def ppk():
        _, b = http(port, '/api/v1/rover/ppk?mountpoint=CT01', rv, (racine / 'rover.rtcm3').read_bytes(),
                    {'Content-Type': 'application/octet-stream', 'Idempotency-Key': str(uuid.uuid4())})
        ident = (json.loads(b) or {}).get('job_id')
        return attendre(lambda: (lambda l: l if l and l.split('|', 1)[0] in ('done', 'partial', 'failed') else None)(
            q(base_url, "SELECT state || '|' || COALESCE(error, '') || '|' || COALESCE(summary->>'reference', '{}') "
                        f"FROM ppk_jobs WHERE id = '{ident}'")), 120) or '||{}'

    etat_, err, rj = ppk().split('|', 2)
    ref = json.loads(rj)
    verifier(etat_ in ('done', 'partial') and ref.get('point') == 'ARP'
             and proche([ref.get(k, 0) for k in ('x_m', 'y_m', 'z_m')], vrai, 1e-4),
             f'P6 : PPK calculé avec la base à l\'ARP ({etat_} {err} {rj})')
    # Même archive et même journal, de part et d'autre d'une nouvelle référence.
    # Les deux produits sont antérieurs au changement, y compris la fin de l'archive.
    def verifier_recu(produit, reference, date=None):
        note = reference.get('note', '')
        if date is None:
            ok = ('changed_since' not in reference and 'changed_at' not in reference
                  and 'La référence a changé' not in note and 'référence actuelle' not in note)
        else:
            ok = (reference.get('changed_since') is True and reference.get('changed_at') == date
                  and f'La référence a changé le {date}.' in note
                  and 'Les coordonnées sont celles de la référence actuelle.' in note)
        verifier(bool(note) and ok, f'P6 : {produit}, changement de référence {date or "absent"} · {reference}')

    verifier_recu('RINEX', ref_initiale)
    verifier_recu('PPK', ref)
    changement = iso(t0 + 2400)
    q(base_url, "UPDATE bases SET ref_x = ref_x + 0.01 WHERE mountpoint = 'CT01'")
    # Dater la génération créée par le déclencheur à la seconde exacte.
    q(base_url, f"UPDATE station_generations SET started_at = '{changement}' "
                "WHERE mountpoint = 'CT01' AND kind = 'reference' AND generation = "
                "(SELECT reference_generation FROM station_state WHERE mountpoint = 'CT01')")
    apres, _ = rinex('référence modifiée après la période')
    verifier_recu('RINEX', apres, changement)
    etat_, err, rj = ppk().split('|', 2)
    verifier(etat_ in ('done', 'partial'), 'P6 : PPK recalculé après changement · ' + err)
    verifier_recu('PPK', json.loads(rj), changement)
    q(base_url, f"UPDATE bases SET ref_x = {repere[0]!r} WHERE mountpoint = 'CT01'")
    q(base_url, "UPDATE bases SET arp_height_m = NULL WHERE mountpoint = 'CT01'")
    ref, approx = rinex('repère au sol, hauteur inconnue')
    verifier(ref.get('point') == 'marker' and ref.get('x_m', 0) is None and "hauteur d'antenne inconnue" in str(ref.get('note'))
             and (not approx or approx == [0.0, 0.0, 0.0]),
             'P6 : RINEX, sans hauteur : aucune coordonnée, raison dans la note')
    etat_, err, _ = ppk().split('|', 2)
    verifier(etat_ == 'failed' and "hauteur d'antenne inconnue" in err, f'P6 : PPK refusé sans hauteur ({etat_} {err})')
    q(base_url, f"UPDATE bases SET ref_x = {vrai[0]!r}, ref_y = {vrai[1]!r}, ref_z = {vrai[2]!r}, ref_point = 'apc_l1' "
                "WHERE mountpoint = 'CT01'")
    ref, _ = rinex('centre de phase L1')
    verifier(ref.get('point') == 'apc_l1' and 'centre de phase L1' in str(ref.get('note')), 'P6 : RINEX annonce le centre de phase')
    # le contrat publié permet ce que le hub vient d'annoncer
    contrat = (Path(__file__).resolve().parents[3] / 'docs/contrat-api-rover/openapi-rover-v1.yaml').read_text(encoding='utf-8')
    bloc = contrat[contrat.index('    ReferenceRecu:'):]
    permis = re.search(r'point: \{ enum: \[([^\]]*)\]', bloc[:bloc.index('    Recu:')])
    verifier(permis and {x.strip() for x in permis.group(1).split(',')} == {'ARP', 'apc_l1', 'marker'},
             'P6 : le contrat OpenAPI permet ARP, apc_l1 et marker')
    etat_, err, rj = ppk().split('|', 2)
    verifier(etat_ in ('done', 'partial') and json.loads(rj).get('point') == 'apc_l1', f'P6 : PPK annonce le centre de phase ({etat_} {err})')

    migration_des_bases_en_place(base_url)

    rcs = pile.arreter()
    fc.terminate()
    fc.wait(timeout=10)
    ntrip.fermer()
    verifier(rcs.get('hub') == 0 and rcs.get('poller') == 0, f'arrêt propre ({rcs})')
    tout = ''.join(p.read_text(errors='replace') for p in sorted(racine.glob('**/*.log')) if p.name != 'mapi.log')
    for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
        verifier(m not in tout, f'aucun rapport « {m} » dans les journaux')
    print(f'{len(ad.ECHECS)} échec(s)')
    if not ad.ECHECS:
        shutil.rmtree(racine, ignore_errors=True)  # gardé en cas d'échec, pour les journaux
    return 1 if ad.ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
