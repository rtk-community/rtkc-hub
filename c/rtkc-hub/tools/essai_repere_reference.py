#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Repère, date et vitesse de la position de référence d'une base (docs/hub-c/point-reference.md).

Hub sur 127.0.0.1, base PostgreSQL jetable, positions inventées. Vérifie :
  A. mise à niveau d'une base remplie : le repère en vigueur est écrit là où il manquait, les repères
     explicites sont gardés ; ni updated_at, ni génération, ni alerte, ni événement ne bougent, et une
     moyenne PPP prête à être adoptée le reste ;
  B. redémarrage : rien n'est réécrit ; REF_FRAME changé : les positions enregistrées gardent leur repère,
     les nouvelles prennent le nouveau ; REF_FRAME mal écrit : même repère que le calcul (ETRF2000) ;
  C. chaque chemin qui écrit une première position écrit aussi son repère ;
  D. date et vitesse : valides, invalides, effacées par un changement de position ou de repère, datées par
     un levé, inconnues après une moyenne PPP ;
  E. contrôle de position rendu à la Station : le repère y est ;
  F. restauration d'une sauvegarde faite avant la mise à niveau.

  tools/base_jetable.sh python3 -I tools/essai_repere_reference.py --c build/mh-backoffice-san \\
      --hubctl build/mh-hubctl-san
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import donnees_hub  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402
from essai_point_reference import resultat_leve  # noqa: E402

verifier = socle.verifier
ADMIN = 'MotDePasseAdminFactice-0002'
MIGRATION = '_reference_repere_date.sql'
LYON = (4427000.0, 377000.0, 4562000.0)
SYDNEY = (-4646000.0, 2553000.0, -3534000.0)


def psql(url, db, sql):
    """Résultat, ou « ERREUR » : contre un hub d'avant, un contrôle échoue sans arrêter l'essai."""
    try:
        return socle.psql(url, db, sql)
    except RuntimeError as e:
        return 'ERREUR ' + str(e).splitlines()[0][:120]


def migrer(hubctl, url, db, dossier, racine):
    ferme = str(socle.port_libre())
    env = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HOME': str(racine), 'DATABASE_URL': socle.url_pour(url, db),
           'JWT_SECRET': 'secret-jwt-factice-pour-essai-0123456789abcdef', 'ADMIN_PASSWORD': ADMIN,
           'MAPI_PASSWORD': 'mapi-factice', 'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': ferme, 'CASTER_ADM_PORT': ferme,
           'HUB_BIND': f'127.0.0.1:{socle.port_libre()}', 'MH_MIGRATIONS_DIR': str(dossier)}
    r = subprocess.run([str(hubctl), 'migrate'], env=env, capture_output=True, text=True, timeout=300)
    if r.returncode:
        sys.exit('migrations : ' + (r.stdout + r.stderr)[-500:])


def restaurer(url, db, texte):
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')
    u = urllib.parse.urlsplit(url)
    r = subprocess.run([str(socle.pg_bin() / 'psql'), '-X', '-h', u.hostname, '-p', str(u.port), '-U', u.username, '-d', db,
                        '-v', 'ON_ERROR_STOP=1', '-q'], input=texte.encode(), capture_output=True, timeout=300)
    if r.returncode:
        sys.exit('restauration : ' + r.stderr.decode(errors='replace')[-500:])


def base(mp, xyz=None, repere=None):
    xyz = xyz or ('NULL',) * 3
    r = 'NULL' if repere is None else f"'{repere}'"
    src = "'declared'" if xyz[0] != 'NULL' else 'NULL'
    return ("INSERT INTO bases (mountpoint, origin, state, updated_at, ref_x, ref_y, ref_z, ref_source, ref_frame, ref_point)"
            f" VALUES ('{mp}', 'local', 'active', '2026-01-02T03:04:05Z', {xyz[0]}, {xyz[1]}, {xyz[2]}, {src}, {r}, 'arp');")


def moyenne(mp, xyz):
    return (f"INSERT INTO base_ppp_state (mountpoint, status, fixed, at, mean_x, mean_y, mean_z, mean_n) VALUES ('{mp}', 'fixed',"
            f" true, now() - interval '2 seconds', {xyz[0]}, {xyz[1]}, {xyz[2]}, 900) ON CONFLICT (mountpoint) DO UPDATE SET"
            f" fixed = true, at = now() - interval '2 seconds', mean_x = {xyz[0]}, mean_y = {xyz[1]}, mean_z = {xyz[2]};"
            f" INSERT INTO base_ppp_mean_settings SELECT '{mp}', ppp_mean_settings('{mp}')"
            " ON CONFLICT (mountpoint) DO UPDATE SET settings = EXCLUDED.settings;")


class Essai:
    def __init__(self, a, url, racine):
        self.a, self.url, self.racine, self.n = a, url, racine, 0
        self.h = self.jeton = self.db = None

    def q(self, sql):
        return psql(self.url, self.db, sql)

    def demarrer(self, db, repere):
        """Hub neuf sur la base `db`, REF_FRAME = `repere` (None : absent) ; son journal."""
        self.arreter()
        self.db, self.n = db, self.n + 1
        extra = {'ADMIN_PASSWORD': ADMIN, 'MH_LOG': 'info'}
        if repere is not None:
            extra['REF_FRAME'] = repere
        self.h = socle.Hub(Path(self.a.c).resolve(), self.url, db, self.racine / f'hub{self.n}', extra)
        verifier(self.h.attendre(), f'le hub démarre (REF_FRAME={repere})')
        s, js = requete(self.h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        self.jeton = js['token'] if s == 200 else ''

    def arreter(self):
        if self.h:
            code = self.h.arreter()
            verifier(code == 0, f'arrêt propre ({code})')
            socle.sans_rapport_assainisseur(self.h.texte(), f'hub {self.n}')
            self.h = None

    def api(self, methode, chemin, corps=None, jeton=None):
        return requete(self.h.port, methode, '/api/v1' + chemin, corps, jeton=jeton or self.jeton)

    def patch(self, mp, **corps):
        return self.api('PATCH', f'/bases/{mp}', corps)

    def repere(self, mp):
        return self.q(f"SELECT COALESCE(ref_frame, 'NULL') FROM bases WHERE mountpoint = '{mp}'")

    def date(self, mp):
        """(date, vx, vy, vz) de la fiche ; None : inconnu ; '?' : champ absent."""
        _, b = self.api('GET', f'/bases/{mp}')
        return tuple((b or {}).get(k, '?') for k in ('ref_epoch', 'ref_vx', 'ref_vy', 'ref_vz'))

    def traces(self):
        """Tout ce qu'une écriture trompeuse changerait."""
        return self.q("SELECT (SELECT string_agg(mountpoint || updated_at::text, ',' ORDER BY mountpoint) FROM bases)"
                      " || (SELECT COALESCE(string_agg(mountpoint || reference_generation, ',' ORDER BY mountpoint), '') FROM"
                      " station_state) || ' alertes ' || (SELECT count(*) FROM alerts WHERE source <> 'hub') || ' evenements ' ||"
                      " (SELECT count(*) FROM station_events) || ' generations ' || (SELECT count(*) FROM station_generations)")


def mise_a_niveau(e, ancien, url):
    print('== A : mise à niveau d\'une base remplie')
    socle.psql(url, 'postgres', 'CREATE DATABASE remplie')
    migrer(e.a.hubctl, url, 'remplie', ancien, e.racine)
    socle.psql(url, 'remplie', base('NUL', LYON) + base('EXPE', LYON, 'ETRF2000') + base('EXPI', SYDNEY, 'ITRF2020')
               + base('BLANC', LYON, ' ') + base('SANS') + moyenne('NUL', LYON) + moyenne('EXPE', LYON))
    copie = socle.copie_base(url, 'remplie')
    e.db = 'remplie'
    avant = e.traces()
    e.demarrer('remplie', 'ITRF2020')
    vus = {mp: e.repere(mp) for mp in ('NUL', 'BLANC', 'EXPE', 'EXPI', 'SANS')}
    verifier(vus == {'NUL': 'ITRF2020', 'BLANC': 'ITRF2020', 'EXPE': 'ETRF2000', 'EXPI': 'ITRF2020', 'SANS': 'NULL'},
             f'repère écrit là où il manquait, gardé ailleurs, aucun sans position : {vus}')
    verifier(e.traces() == avant, 'ni updated_at, ni génération, ni alerte, ni événement ne changent')
    s, js = e.api('POST', '/ppp/bases/NUL/adopt')
    verifier(s == 200, f'moyenne PPP prête avant la mise à niveau : toujours adoptable ({s} {js if s != 200 else ""})')
    verifier(e.q("SELECT value->>'frame' FROM settings WHERE key = 'bases:repere_defaut'") == 'ITRF2020', 'repère en vigueur noté')
    return copie


def changement(e):
    print('== B : redémarrage, puis REF_FRAME changé ou mal écrit')
    avant = e.traces()
    e.demarrer('remplie', 'ITRF2020')
    verifier(e.traces() == avant, 'redémarrage : rien n\'est réécrit')
    e.demarrer('remplie', 'ETRF2000')
    vus = [e.repere(mp) for mp in ('NUL', 'BLANC', 'EXPI', 'EXPE')]
    verifier(vus == ['ITRF2020', 'ITRF2020', 'ITRF2020', 'ETRF2000'], f'REF_FRAME changé : positions enregistrées inchangées {vus}')
    verifier(e.traces() == avant, 'REF_FRAME changé : aucune trace')
    verifier('gardent leur position dans un autre repère' in e.h.texte(), 'REF_FRAME changé : dit au journal du hub')
    s, _ = e.patch('NUL', ref_x=LYON[0] + 1, ref_y=LYON[1], ref_z=LYON[2])
    verifier(s == 200 and e.repere('NUL') == 'ITRF2020', 'nouvelle position d\'une base déjà réglée : son repère reste')
    s, _ = e.patch('NUL', ref_frame='')
    verifier(s == 200 and e.repere('NUL') == 'ETRF2000', f'« repère du hub » choisi : celui d\'aujourd\'hui est écrit ({e.repere("NUL")})')
    e.demarrer('remplie', 'ITRF-2O2O')
    e.patch('SANS', ref_x=LYON[0], ref_y=LYON[1], ref_z=LYON[2])
    verifier(e.repere('SANS') == 'ETRF2000', f'REF_FRAME illisible : ETRF2000, comme le calcul ({e.repere("SANS")})')
    verifier('repère inconnu' in e.h.texte(), 'REF_FRAME illisible : dit au journal du hub')


def chemins(e):
    print('== C : premières positions, par chaque chemin')
    e.demarrer('remplie', 'ITRF2020')
    s, js = e.api('POST', '/bases', {'mountpoint': 'CREE', 'ref_x': LYON[0], 'ref_y': LYON[1], 'ref_z': LYON[2]})
    verifier(s == 200 and e.repere('CREE') == 'ITRF2020', f'création avec une position ({s} {e.repere("CREE")})')
    x = f'{LYON[0]}, {LYON[1]}, {LYON[2]}'
    pos = lambda mp: e.q(f"INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES ('{mp}', 'rtcm1005', {x})")  # noqa: E731
    e.q(''.join(base(mp) for mp in ('SAISIE', 'REPRISE', 'DECLAREE', 'RECUE', 'RESEAU', 'MOYENNE', 'LEVE')))
    e.patch('SAISIE', ref_x=LYON[0], ref_y=LYON[1], ref_z=LYON[2])
    pos('REPRISE')
    e.patch('REPRISE', reset_reference=True)
    e.q("INSERT INTO station_reference_declarations (mountpoint, effective_at, reason, source_generation,"
        " reference_generation_at_declaration, idem_key) VALUES ('DECLAREE', now(), 'new_survey', 0, 0, gen_random_uuid())")
    pos('DECLAREE')
    # même requête que mh-poller (poller.c)
    e.q("UPDATE bases SET ref_x = 4427000, ref_y = 377000, ref_z = 4562000, ref_source = 'rtcm1005', ref_point ="
        " NULLIF(ref_point, 'marker') WHERE mountpoint = 'RECUE' AND ref_x IS NULL")
    e.q("INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, prior_weight, n_links, n_obs,"
        f" component_size, identifiable) VALUES ('RESEAU', now(), 'stable', 0, 0, 0, {x}, 1, 3, 30, 4, true)")
    e.api('POST', '/network/adopt', {'mountpoints': ['RESEAU']})
    e.q(moyenne('MOYENNE', LYON))
    e.api('POST', '/ppp/bases/MOYENNE/adopt')
    leve(e, 'LEVE', 2026.25)
    for mp in ('SAISIE', 'REPRISE', 'DECLAREE', 'RECUE', 'RESEAU', 'MOYENNE', 'LEVE'):
        vu = e.q(f"SELECT COALESCE(ref_source, 'aucune position') || ', ' || COALESCE(ref_frame, 'sans repère') FROM bases"
                 f" WHERE mountpoint = '{mp}'")
        verifier(vu.endswith(', ITRF2020') and 'aucune' not in vu, f'première position de {mp} : {vu}')
    _, js = e.api('GET', '/ppp/bases/MOYENNE/adoption')
    f = ((js or {}).get('adoptions') or [{}])[0]
    verifier(f.get('repere') == 'ITRF2020', f'la fiche de l\'adoption dit le même repère ({f.get("repere")})')


def leve(e, mp, annee):
    res = json.loads(resultat_leve())  # un bon levé pour la règle N, à la position de l'essai
    ici = e.q(f"SELECT ref_x, ref_y, ref_z FROM bases WHERE mountpoint = '{mp}' AND ref_x IS NOT NULL").split('|')
    # La règle N refuse un levé loin de la base : à 50 cm d'elle, ou à LYON si elle n'a pas encore de position.
    pos = [float(ici[0]) + 0.5, float(ici[1]), float(ici[2])] if len(ici) == 3 else LYON
    res.update({r: {'arp': pos, 'l1_pc': pos} for r in ('etrf2000', 'itrf2020')})
    if annee is not None:
        res['epoch_year'] = annee
    ident = e.q("INSERT INTO abs_surveys (mountpoint, ends_at, status, result) VALUES"
                f" ('{mp}', now(), 'done', '{json.dumps(res)}') RETURNING id").split()[0]
    return e.api('POST', f'/surveys/{ident}/adopt', {'point': 'arp'})


def dates(e):
    print('== D : date et vitesse')
    inconnue = (None,) * 4
    v = {'ref_vx': -0.0351, 'ref_vy': 0.0012, 'ref_vz': 0.0531}
    complet = (2019.5, -0.0351, 0.0012, 0.0531)
    verifier(e.date('EXPI') == inconnue, f'mise à niveau : date et vitesse inconnues ({e.date("EXPI")})')
    gen = lambda: e.q("SELECT count(*) FROM station_generations WHERE mountpoint = 'EXPI'")  # noqa: E731
    g = gen()
    s, b = e.patch('EXPI', ref_epoch=2019.5, **v)
    verifier(s == 200 and e.date('EXPI') == complet, f'date et vitesse enregistrées ({s} {e.date("EXPI")})')
    verifier(gen() == g, 'dater une position n\'ouvre pas une nouvelle référence')
    _, js = e.api('GET', '/bases?q=EXPI')
    verifier((js or {}).get('items', [{}])[0].get('ref_epoch') == 2019.5, 'la liste des bases les donne aussi')
    demain = time.gmtime().tm_year + 1.5
    for nom, corps in (('date à venir', {'ref_epoch': demain}), ('date avant 1980', {'ref_epoch': 1979.9}),
                       ('date de calendrier', {'ref_epoch': 20190101}), ('date négative', {'ref_epoch': -1}),
                       ('vitesse sans date', v), ('vitesse incomplète', {'ref_epoch': 2019.5, 'ref_vx': 0.01}),
                       ('vitesse en millimètres', {'ref_epoch': 2019.5, **v, 'ref_vx': -35.1}),
                       ('vitesse et date effacée', {'ref_epoch': 0, **v})):
        s, _ = e.patch('EXPI', **corps)
        verifier(s == 400 and e.date('EXPI') == complet, f'refusée : {nom} ({s})')
    s, _ = e.api('PATCH', '/bases/EXPI', {'ref_epoch': '2019'})
    verifier(s in (400, 422) and e.date('EXPI') == complet, f'refusée : date en texte ({s})')
    e.q(base('VIDE'))
    s, _ = e.patch('VIDE', ref_epoch=2019.5)
    verifier(s == 400, f'refusée : date d\'une base sans position ({s})')
    e.patch('EXPI', ref_x=SYDNEY[0], ref_y=SYDNEY[1], ref_z=SYDNEY[2], identifier='Sydney')
    verifier(e.date('EXPI') == complet, 'même position enregistrée de nouveau : date gardée')
    e.patch('EXPI', ref_frame='IGS20')
    verifier(e.date('EXPI') == complet, 'même repère enregistré de nouveau : date gardée')
    e.patch('EXPI', ref_x=SYDNEY[0] + 0.02, ref_y=SYDNEY[1], ref_z=SYDNEY[2])
    verifier(e.date('EXPI') == inconnue, f'position changée sans date : date et vitesse effacées ({e.date("EXPI")})')
    e.patch('EXPI', ref_epoch=2019.5, **v)
    s, _ = e.patch('EXPI', ref_x=SYDNEY[0], ref_y=SYDNEY[1], ref_z=SYDNEY[2], ref_epoch=2019.5, **v)
    verifier(s == 200 and e.date('EXPI') == complet, 'position et même date dans une demande : la date reste')
    e.patch('EXPI', ref_epoch=2021)
    verifier(e.date('EXPI') == (2021, None, None, None), 'date donnée seule : la vitesse devient inconnue')
    e.patch('EXPI', ref_epoch=2019.5, **v)
    e.patch('EXPI', ref_frame='ETRF2000')
    verifier(e.date('EXPI') == inconnue, 'repère changé : date et vitesse effacées')
    e.patch('EXPI', ref_frame='ITRF2020', ref_epoch=2019.5, **v)
    verifier(e.date('EXPI') == complet, 'repère et date dans une demande : enregistrés')
    e.patch('EXPI', ref_epoch=0)
    verifier(e.date('EXPI') == inconnue, 'date 0 : date et vitesse effacées')
    for nom, sql in (('date', "ref_epoch = 'NaN'"), ('date seule absente', 'ref_vx = 0.1, ref_vy = 0.1, ref_vz = 0.1'),
                     ('vitesse', "ref_epoch = 2020, ref_vx = 'NaN', ref_vy = 0, ref_vz = 0")):
        r = e.q(f"UPDATE bases SET {sql} WHERE mountpoint = 'EXPI'")
        verifier(r.startswith('ERREUR') and 'vraisemblable' in r, f'la base refuse aussi une valeur invraisemblable ({nom} : {r[:110]})')
    e.patch('EXPI', ref_epoch=2019.5, **v)
    s, _ = leve(e, 'EXPI', 2026.25)
    verifier(s == 200 and e.date('EXPI') == (2026.25, None, None, None), f'levé adopté : sa date, vitesse inconnue ({s} {e.date("EXPI")})')
    e.q("UPDATE bases SET ref_x = ref_x + 1 WHERE mountpoint = 'EXPI'")
    for nom, an in (('sans date', None), ('date illisible', 'hier')):
        s, _ = leve(e, 'EXPI', an)
        verifier(s == 200 and e.date('EXPI') == inconnue, f'levé {nom} : adopté, date inconnue ({s} {e.date("EXPI")})')
    e.patch('EXPI', ref_epoch=2019.5, **v)
    e.q("UPDATE bases SET ref_x = ref_x + 1 WHERE mountpoint = 'EXPI'")
    verifier(e.date('EXPI') == inconnue, 'position écrite par une autre voie que l\'API : date effacée')
    e.patch('EXPI', ref_epoch=2019.5, **v)
    e.q(moyenne('EXPI', LYON))
    s, _ = e.api('POST', '/ppp/bases/EXPI/adopt')
    verifier(s == 200 and e.date('EXPI') == inconnue, f'moyenne PPP adoptée : date et vitesse inconnues ({s})')


def station(e):
    print('== E : contrôle de position rendu à la Station')
    for mp, attendu in (('EXPE', 'ETRF2000'), ('CREE', 'ITRF2020'), ('VIDE', None)):
        s, js = e.api('POST', f'/bases/{mp}/station-tokens', {'scopes': ['status:read']})
        jeton = (js or {}).get('token', '')
        s, js = e.api('GET', '/station/position-check', jeton=jeton)
        r = (js or {}).get('reference', {})
        verifier(s == 200 and r.get('ref_frame', '?') == attendu, f'{mp} : reference.ref_frame = {r.get("ref_frame", "absent")} ({s})')
        verifier({'source', 'generation', 'reference_generation', 'source_generation'} <= set(r), f'{mp} : les autres champs restent')


def restauration(e, copie, url):
    print('== F : ancienne sauvegarde restaurée')
    e.arreter()
    restaurer(url, 'restauree', copie)
    e.db = 'restauree'
    avant = e.traces()
    e.demarrer('restauree', 'ITRF2020')
    vus = [e.repere(mp) for mp in ('NUL', 'BLANC', 'EXPE', 'EXPI', 'SANS')]
    verifier(vus == ['ITRF2020', 'ITRF2020', 'ETRF2000', 'ITRF2020', 'NULL'], f'repères écrits au premier démarrage : {vus}')
    verifier(e.traces() == avant, 'aucune trace')
    e.arreter()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--hubctl', required=True)
    a = ap.parse_args()
    url = os.environ['MH_PUB_DB_URL']
    with tempfile.TemporaryDirectory(prefix='essai-repere-') as t:
        racine = Path(t)
        # Migrations d'avant celle du repère : une installation à mettre à niveau.
        ancien = racine / 'migrations-avant'
        ancien.mkdir()
        toutes = sorted(donnees_hub.migrations().glob('*.sql'))
        rang = next((i for i, f in enumerate(toutes) if f.name.endswith(MIGRATION)), len(toutes))
        for f in toutes[:rang]:
            shutil.copy(f, ancien)
        e = Essai(a, url, racine)
        try:
            copie = mise_a_niveau(e, ancien, url)
            changement(e)
            chemins(e)
            dates(e)
            station(e)
            restauration(e, copie, url)
        finally:
            if e.h:
                e.h.arreter()
    print(f'essai_repere_reference : {len(socle.ECHECS)} échec(s)')
    return 1 if socle.ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
