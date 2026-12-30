#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Préparation et relecture hors ligne du banc décrit dans docs/exploitation/grand-reseau.md."""
import argparse
import itertools
import json
import math
import os
from pathlib import Path
import platform
import resource
import shutil
import sys
import tomllib

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
from bilan import COURTS, USAGERS

GIO = 1024**3
ROUTES = (*USAGERS, *COURTS, 'events (attente 30 s)')
ZONES = ('france', 'monde')
ACTIONS = {'calme': 0, 'retour': 15, 'tiers': 60, 'sauvegarde': 0, 'tls': 0, 'redemarrage': 0}
MODELE = tomllib.loads((ICI.parents[1] / 'deploy/demo/flotte-tous-metiers.toml').read_text(encoding='utf-8'))


def paliers():
    for n in (1000, 1500, 3000, 5000, 10000):
        yield n, 10000
    for m in itertools.count(15000, 5000):
        yield 1500, m


def situations(n, m):
    for zone, action in itertools.product(ZONES, ACTIONS):
        yield dict(bases=n, rovers=m, zone=zone, situation=action)


def metiers():
    return {r['scenario'] for r in MODELE['groupe']}


def sources(n, zone):
    # La suite à angle d'or évite de placer les premières centaines au même endroit.
    for j in range(n):
        u, v = (j + 0.5) / n, (j * 0.618033988749895) % 1
        lat, lon = (43 + 6*u, -1 + 7*v) if zone == 'france' else (140*u - 70, 358*v - 179)
        yield dict(mp=f'C{j+1:05d}', lat=round(lat, 6), lon=round(lon, 6),
                   origine=f'127.0.1.{1+j%200}', station=j%10 == 0,
                   msm=(4, 7)[j%2], octets_s=500*(1+j%3))


def flotte(m, zone):
    groupes = MODELE['groupe']
    total = sum(g['nombre'] for g in groupes)
    if total != 10000 or m < total:
        raise ValueError('répartition de la flotte à vérifier')
    # Les plus grands restes conservent exactement le nombre demandé.
    tailles = [g['nombre']*m // total for g in groupes]
    ordre = sorted(range(len(groupes)), key=lambda j: -(groupes[j]['nombre']*m % total))
    for j in ordre[:m-sum(tailles)]:
        tailles[j] += 1
    t = {k: v for k, v in MODELE['flotte'].items() if k not in ('paliers','palier_duree_s')}
    t.update(graine=42, connexions_par_s=200, duree_max_s=math.ceil(m/200)+120+300+90,
             rapport='rapport-flotte')
    lignes = []

    def section(titre, valeurs):
        lignes.append(titre)
        for k, v in valeurs.items():
            lignes.append(f'{k} = {json.dumps(v, ensure_ascii=False)}')
        lignes.append('')

    section('[caster]', MODELE['caster'] | {'hote':'127.0.0.1', 'port':12101})
    section('[flotte]', t)
    section('[garde]', MODELE['garde'] | {'actif': True})
    for j, (g, taille) in enumerate(zip(groupes, tailles)):
        copie = g | {'nombre': taille}
        if zone == 'monde':
            copie['centre'] = [-55 + 110*(j+0.5)/len(groupes), -170 + (j*137.5)%340]
        section('[[groupe]]', copie)
    return '\n'.join(lignes)


def garde(coeurs, memoire, disque):
    raisons = []
    for nom, v, mini in [('cœurs', coeurs, 10), ('mémoire', memoire, 4*GIO), ('disque', disque, 20*GIO)]:
        if v is None or v < mini:
            raisons.append(f'{nom} sous la réserve ou indisponible')
    return raisons


def machine(dossier):
    mem = Path('/proc/meminfo').read_text().splitlines()
    m = {k: int(v.split()[0])*1024 for k, v in (l.split(':', 1) for l in mem)
         if k in ('MemTotal', 'MemAvailable')}
    disque = shutil.disk_usage(dossier).free
    disponibles = sorted(os.sched_getaffinity(0))
    total = os.cpu_count()
    racine = Path('/sys/fs/cgroup')
    chemin = next((l[3:] for l in Path('/proc/self/cgroup').read_text().splitlines() if l.startswith('0::')), None)
    groupe = racine / chemin.lstrip('/') if chemin is not None else None
    plafond = min(total or 0, len((Path('/proc/stat').read_text().split('\ncpu')))-1)
    limites = []
    raisons = []
    dispo = m.get('MemAvailable')
    if groupe is None or not groupe.resolve().is_relative_to(racine):
        raisons.append('hiérarchie de contrôle v2 indisponible')
    else:
        courant = groupe
        while True:
            try:
                cpu, periode = (courant/'cpu.max').read_text().split()
                maximum = (courant/'memory.max').read_text().strip()
                utilise = int((courant/'memory.current').read_text())
                if cpu != 'max':
                    plafond = min(plafond, int(cpu)//int(periode))
                if maximum != 'max' and dispo is not None:
                    dispo = min(dispo, max(0, int(maximum)-utilise))
                limites.append(dict(cpu=cpu, periode=periode, memoire=maximum))
            except (OSError, ValueError, ZeroDivisionError):
                if courant != racine:
                    raisons.append('limite parente indisponible')
            if courant == racine:
                break
            courant = courant.parent
        if not os.access(groupe/'cgroup.subtree_control', os.W_OK) or not os.access(groupe, os.W_OK):
            raisons.append('aucun groupe délégué pour plafonner la pile et le générateur séparément')
    raisons.extend(garde(plafond, dispo, disque))
    if len(disponibles) < 8:
        raisons.append('moins de huit processeurs accessibles au banc')
    return dict(systeme=platform.system(), noyau=platform.release(), cpu_machine=total, affinite=disponibles,
                memoire=m.get('MemTotal'), disponible=dispo, disque_libre=disque, limites=limites,
                descripteurs=resource.getrlimit(resource.RLIMIT_NOFILE)[1], obstacles=raisons)


def centiles(valeurs):
    v = sorted(valeurs)
    return dict(p50=v[math.ceil(0.5*len(v))-1], p95=v[math.ceil(0.95*len(v))-1],
                p99=v[math.ceil(0.99*len(v))-1], maximum=v[-1])


def bilan(r):
    manques, echecs, limites, mesures = [], [], [], {}
    def nombre(x):
        return type(x) in (float, int) and 0 <= x < math.inf

    def serie(v, n=1):
        return isinstance(v, list) and len(v) >= n and all(nombre(x) for x in v)

    def entier(x):
        return type(x) is int and x >= 0

    if r.get('non_prevues'):
        echecs.append('déconnexion imprévue')
    if r.get('manques_collecte'):
        manques.append('collecte incomplète')
    if r.get('garde') or r.get('absences'):
        manques.append('arrêt de précaution ou relevé manquant')
    n, m = r.get('bases'), r.get('rovers')
    if not entier(n) or not entier(m) or not n or not m:
        manques.append('effectifs')
        n = m = 0
    if r.get('zone') not in ZONES or r.get('situation') not in tuple(ACTIONS) or r.get('action_verifiee') is not True:
        manques.append('situation')
    for cle in ('pertes_octets', 'contenus_differents', 'fausses_alertes', 'redemarrages_imprevus'):
        if not entier(r.get(cle)):
            manques.append(cle)
        elif r[cle]:
            echecs.append(cle)
    if not entier(r.get('trames')) or not r['trames']:
        manques.append('trames')
    if not entier(r.get('historique')) or r['historique'] != 8640*n:
        manques.append('historique')
    if not n or not entier(r.get('qc')) or r['qc'] > n*30:
        manques.append('qc')
    elif 100*r['qc'] < 95*n*30:
        echecs.append('couverture QC')
    for cle, taille in [('retours_ms', n), ('pauses_ms', m)]:
        if not serie(r.get(cle)) or len(r[cle]) != taille:
            manques.append(cle)
        else:
            mesures[cle] = centiles(r[cle])
    if 'pauses_brutes_ms' in r:
        v = r['pauses_brutes_ms']
        if not serie(v) or len(v)!=m:
            manques.append('pauses brutes')
        else:
            mesures['pauses_brutes_ms'] = centiles(v)
            mesures['coupes_brutes'] = sum(x>10000 for x in v)
    if 'retours_ms' in mesures and mesures['retours_ms']['maximum'] > 60000:
        echecs.append('retour')
    if 'pauses_ms' in mesures:
        mesures['coupes'] = sum(x > 10000 for x in r['pauses_ms'])
        if m and mesures['coupes']*100 >= m:
            echecs.append('coupures')
    for cle in ('tours_suivi_ms','tours_surveillance_ms'):
        if not serie(r.get(cle)):
            manques.append(cle)
        else:
            mesures[cle] = r[cle]
    ages = r.get('age_ms')
    if not isinstance(ages, dict) or set(ages) != metiers() or not all(serie(v) for v in ages.values()):
        manques.append('âge par métier')
    else:
        mesures['ages'] = {k: centiles(v) for k,v in ages.items()}
        mesures['ages']['flotte'] = centiles(itertools.chain.from_iterable(ages.values()))
        if any(v['p99'] > 2000 for v in mesures['ages'].values()):
            echecs.append('âge')
    ressources = r.get('ressources')
    if not isinstance(ressources, list) or len(ressources) != 300:
        manques.append('300 secondes')
    else:
        for i, t in enumerate(ressources):
            if (not isinstance(t, dict) or t.get('seconde') != i or
                    not all(nombre(t.get(x)) for x in ('memoire','cpu','generateur','ecritures'))):
                manques.append('ressources')
                break
        else:
            for k in ('cpu', 'memoire', 'generateur'):
                mesures[k] = max(t[k] for t in ressources)
            mesures['ecritures'] = sum(t['ecritures'] for t in ressources)
            if any('services' in t for t in ressources):
                try:
                    services = set(ressources[0]['services'])
                    if not services or any(set(t['services'])!=services for t in ressources):
                        raise ValueError('services absents')
                    mesures['pics'] = {s:{k:max(t['services'][s][k] for t in ressources)
                                          for k in ('coeurs','octets','ecritures')} for s in services}
                    mesures['ecritures_generateur'] = sum(t['ecritures_generateur'] for t in ressources)
                    mesures['memoire_generateur'] = max(t['memoire_generateur'] for t in ressources)
                except (KeyError,ValueError,TypeError):
                    manques.append('services incomplets')
            if mesures['generateur'] >= 85:
                limites.append('générateur saturé')
            for k in ('cpu','memoire'):
                if mesures[k] > 70:
                    echecs.append(k)
    routes = r.get('routes')
    mesures['routes'] = {}
    for route in ROUTES:
        t = routes.get(route) if isinstance(routes, dict) else None
        if (not isinstance(t, dict) or not entier(t.get('appels')) or not t['appels']
                or not entier(t.get('erreurs')) or t['erreurs'] > t['appels']
                or not nombre(t.get('p95_ms')) or not nombre(t.get('max_ms')) or t['p95_ms'] > t['max_ms']):
            manques.append(route)
            continue
        mesures['routes'][route] = {k: t[k] for k in ('appels','erreurs','p95_ms','max_ms')}
        if (1000*t['erreurs'] >= t['appels'] or route in USAGERS and t['max_ms'] > 1000
              or route in COURTS and t['p95_ms'] > 1000):
            echecs.append(route)
    for k in ('qc', 'historique', 'pertes_octets', 'trames', 'contenus_differents',
              'fausses_alertes', 'redemarrages_imprevus'):
        if entier(r.get(k)):
            mesures[k] = r[k]
    return dict(code=1 if echecs else 3 if limites else 4 if manques else 0,
                echecs=echecs, limites=limites, manques=manques, mesures=mesures)


def nom(cas):
    return '{bases}-{rovers}-{zone}-{situation}'.format(**cas)


def ecrire(f, valeur):
    f.write_text(json.dumps(valeur, ensure_ascii=False, indent=2, allow_nan=False)+'\n', encoding='utf-8')


def preparer(sortie, n, m):
    for zone in ZONES:
        origine = sortie / f'bases-{n}-{zone}.json'
        if not origine.exists():
            ecrire(origine, list(sources(n, zone)))
        fichier = sortie / f'flotte-{m}-{zone}.toml'
        if not fichier.exists():
            fichier.write_text(flotte(m, zone), encoding='utf-8')
    ecrire(sortie / f'plan-{n}-{m}.json', [
        cas | dict(debut_action_s=60, duree_coupure_s=ACTIONS[cas['situation']],
                   stabilisation_s=120, mesure_s=300, historique_par_base=8640,
                   stations=n//10, utilisateurs=max(5, math.ceil(n/100)),
                   fichier=nom(cas)+'.json') for cas in situations(n, m)])


class Limite(Exception):
    pass


def campagne(lire, sortie, programme=None):
    """S'arrêter au premier défaut, y compris si un fichier ultérieur est présent."""
    titres = {0: 'réussi sur relevés', 1: 'manqué', 3: 'limite du banc', 4: 'non concluant'}
    lignes = ['# Relecture hors ligne', '', 'Aucune charge lancée par cette commande.', '',
              '| Bases | Rovers | Situations validées | Résultat |', '|---:|---:|---:|---|']
    if programme is not None:
        lignes[:3] = ['# Résultat de série', '', 'Arrêt au premier obstacle.']
        titres[0] = 'réussi'
    for n,m in (paliers() if programme is None else programme):
        preparer(sortie, n, m)
        valides = 0
        for cas in situations(n, m):
            try:
                r = lire(cas)
                if not isinstance(r, dict) or any(r.get(k) != v for k, v in cas.items()):
                    raise ValueError('identité du relevé')
                resultat = bilan(r)
            except Limite as exc:
                resultat = dict(code=3, limites=[str(exc)])
            except RuntimeError as exc:
                resultat = dict(code=4, manques=[str(exc)])
            except (OSError, ValueError, TypeError, OverflowError) as exc:
                resultat = dict(code=4, manques=['relevé absent ou invalide ('+type(exc).__name__+')'])
            ecrire(sortie / ('bilan-'+nom(cas)+'.json'), cas | resultat)
            code = resultat['code']
            if code:
                break
            valides += 1
        lignes.append(f'| {n} | {m} | {valides}/12 | {titres[code]} |')
        if code:
            raisons = [x for k in ('echecs','limites','manques') for x in resultat.get(k, [])]
            lignes.extend(['', 'Arrêt sur '+nom(cas)+'.', '', *['- '+x for x in raisons],
                           '', 'Les paliers suivants ne sont pas évalués.'])
            (sortie / 'rapport.md').write_text('\n'.join(lignes)+'\n', encoding='utf-8')
            return code


    (sortie / 'rapport.md').write_text('\n'.join(lignes)+'\n', encoding='utf-8')
    return 0


def main():
    p = argparse.ArgumentParser(description=__doc__,
        epilog='0 succès, 1 manqué, 2 utilisation, 3 limite du banc, 4 non concluant. '
               'Sans relevés, seule la préparation est faite et la sortie vaut 4.')
    p.add_argument('sortie', type=Path, help='nouveau dossier de rapport')
    mode = p.add_mutually_exclusive_group()
    mode.add_argument('--prevision', action='store_true',help='budget seul, aucune charge')
    mode.add_argument('--contexte', metavar='COMMIT', help='extraire et instrumenter, sans construire')
    mode.add_argument('--serie',choices=('etalonnage','reference','suivi','candidate'))
    p.add_argument('--campagne',type=Path,help='même registre pour toutes les séries')
    p.add_argument('--accord',action='store_true',help='réservé au créneau expressément autorisé')
    p.add_argument('--debut-utc',type=int,help='début autorisé en secondes Unix')
    p.add_argument('--fin-utc',type=int,help='fin autorisée en secondes Unix')
    p.add_argument('--candidate',help='révision complète de la candidate')
    mode.add_argument('--releves', type=Path, help='dossier de fichiers JSON déjà produits')
    args = p.parse_args()
    if not args.serie and any((args.accord,args.debut_utc,args.fin_utc,args.campagne,args.candidate)):
        p.error('options de série hors série')
    if args.serie and not args.accord:
        p.error('série sans accord')
    os.umask(0o077)
    try:
        args.sortie.mkdir()
    except OSError as exc:
        p.error(str(exc))
    if args.prevision:
        from garde_reseau import disque, prevision
        try:
            libre = disque(args.sortie)
        except (OSError,ValueError):
            libre = None
        contenu = prevision(libre)
        (args.sortie/'budget.md').write_text(contenu,encoding='utf-8')
        print(contenu)
        return 0 if libre is not None else 4
    if args.contexte:
        from pile_reseau import copie
        copie(args.contexte,args.sortie.resolve()/'hub',image=True)
        return 0
    ecrire(args.sortie/'machine.json', machine(args.sortie))
    if args.serie:
        from pilote_reseau import epreuve
        try:
            return epreuve(args)
        except (OSError,ValueError,RuntimeError) as exc:
            print('Série interrompue ou refusée.',str(exc),file=sys.stderr)
            return 4
    for n in (500, 1000, 1500, 3000, 5000, 10000):
        preparer(args.sortie, n, 10000)

    def lire(cas):
        if not args.releves:
            raise FileNotFoundError
        return json.loads((args.releves / (nom(cas)+'.json')).read_text(encoding='utf-8'))

    code = campagne(lire, args.sortie)
    print((args.sortie/'rapport.md').read_text(encoding='utf-8'))
    return code


if __name__ == '__main__':
    sys.exit(main())
