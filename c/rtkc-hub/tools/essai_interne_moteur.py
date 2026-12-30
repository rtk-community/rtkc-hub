#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Moteur de l'IA interne (dossiers, étape 2 ; causes, étape 3), sur les cas de réglage : `make essai-interne-moteur`.

    ************************************************************************
    RÉGLAGE, PAS UNE PREUVE : ces cas ont servi à écrire le moteur. Le même
    résultat sur des cas jamais vus reste à mesurer (épreuve, protocole § 8).
    ************************************************************************

Le programme C (tools/mh_interne_essai.c) reçoit les cas SANS leur réponse : « attendu », « recit » et
« genre » sont retirés avant de les lui donner. Ses dossiers sont jugés par `juger` (tools/interne_cas.py,
définitions du § 7) :
- alertes rangées : pannes fondues, pannes coupées, alertes mal rangées, pannes ouvertes non montrées, faux
  dossiers ; nombre de dossiers, nombre montré, bases de chaque dossier, « cause commune possible » ;
- faits : chaque indice du § 5, tel que le moteur l'a calculé, est celui du cas ;
- cause, certitude et précision de chaque dossier ; ce que le moteur dit sans aucune alerte (cas `sans_alerte`) ;
- les mesures du § 7 pour les causes, avec leurs seuils : ils valent pour l'épreuve, ici ce n'est qu'un repère ;
- une seule cause : pour chaque base, la première cause dite sur sa fiche et à l'Accueil (`--base`) est celle de
  son dossier.

Trois autres graines sont jugées aussi : elles sortent du même programme, donc c'est encore du réglage.
Pour finir, le jugement est mis à l'épreuve : une réponse abîmée doit être refusée.
"""
import argparse
import copy
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(ICI))
import interne_cas  # noqa: E402

REGLAGE = ICI.parent / 'tests' / 'donnees' / 'interne_cas_reglage.json'
FAUTES = ('fondues', 'coupees', 'mal_rangees', 'non_montrees', 'faux_dossiers')
AVERTISSEMENT = 'RÉGLAGE, PAS UNE PREUVE (cas vus en écrivant le moteur)'


def moteur(programme, doc, tmp, *options):
    """Réponses du moteur, qui ne voit que ce que le hub saurait."""
    f = Path(tmp) / 'cas.json'
    f.write_text(json.dumps({'cas': [{k: v for k, v in c.items() if k not in ('attendu', 'recit', 'genre')}
                                     for c in doc['cas']]}, ensure_ascii=False), encoding='utf-8')
    r = subprocess.run([programme, *options, str(f)], capture_output=True, timeout=120)
    if r.returncode:
        sys.exit(f'essai_interne_moteur : ÉCHEC : {r.stderr.decode()[-2000:]}')
    return json.loads(r.stdout)


def defauts(cas, rep):
    """Tout ce qui sépare la réponse de ce qui est attendu."""
    a = cas['attendu']
    j = juger(cas, rep)
    l = [f'{k} : {j[k]}' for k in FAUTES + ('tres_probables_faux',) if j[k]]
    places = sorted([i for d in rep['dossiers'] for i in d['alertes']] + rep['rien_a_faire'])
    if places != sorted(x['id'] for x in cas['alertes']):
        l.append('une alerte sans place, ou à deux places')
    if sorted(rep['rien_a_faire']) != sorted(a['rien_a_faire']):
        l.append(f'rien à faire : {rep["rien_a_faire"]}, attendu {a["rien_a_faire"]}')
    for k in ('nombre_dossiers', 'nombre_affiches'):
        if rep[k] != a[k]:
            l.append(f'{k} : {rep[k]}, attendu {a[k]}')
    if (rep['proches'] > 0) != (a['mention'] == 'cause_commune_possible'):
        l.append(f'bases tombées ensemble : {rep["proches"]}, attendu {a["mention"]}')
    dit = lambda d: (d['etat'], sorted(d['bases']), d['cause'], d['certitude'], d['precision'])  # noqa: E731
    attendus = {tuple(sorted(d['alertes'])): dit(d) for d in a['dossiers']}
    for d in rep['dossiers']:
        x = attendus.get(tuple(sorted(d['alertes'])))
        if x and x != dit(d):
            l.append(f'dossier {d["alertes"]} : {dit(d)}, attendu {x}')
    constats = [(len(k['bases']), k['cause'], k['certitude']) for k in a['constats']]
    if [(k['n_bases'], k['cause'], k['certitude']) for k in rep['constats']] != constats:
        l.append(f'sans alerte : {rep["constats"]}, attendu {constats}')
    ecarts = [f'{k} {v}, attendu {a["indices_hub"][k]}' for k, v in rep['indices_hub'].items() if v != a['indices_hub'][k]]
    for g in cas['bases']:
        for b in g['noms']:
            ecarts += [f'{b} {k} {v}, attendu {a["indices_bases"][g["groupe"]][k]}'
                       for k, v in rep['indices_bases'][b].items() if v != a['indices_bases'][g['groupe']][k]]
    if ecarts or len(rep['indices_hub']) != len(interne_cas.INDICES_HUB):
        l.append('faits : ' + ', '.join(ecarts[:5]))
    return l


def juger(cas, rep):
    """`juger` du protocole ; ce que le moteur dit sans alerte est un dossier sans alerte."""
    return interne_cas.juger(cas, dict(rep, dossiers=rep['dossiers'] + [dict(k, etat='ouvert', alertes=[]) for k in rep['constats']]))


def une_seule_cause(doc, reps, bases):
    """La fiche et l'Accueil lisent `--base`, la page « À faire » les dossiers : la même cause pour la même panne."""
    faux, comparees = [], 0
    for c in doc['cas']:
        par_base, alerte = {b['mountpoint']: b['causes'] for b in bases[c['nom']]}, {x['id']: x for x in c['alertes']}
        for d in reps[c['nom']]['dossiers']:
            ouvertes = [alerte[i] for i in d['alertes'] if alerte[i]['fermee_s'] is None]
            if d['etat'] != 'ouvert' or d['cause'] in ('aucune', 'hors_table'):
                continue
            for b in {x['base'] for x in ouvertes if x['base']}:
                comparees += 1
                meme = [{k: d[k] for k in x} for x in par_base[b] if all(x[k] == d[k] for k in x)]
                if not meme or (d['famille'] == 'muette' and par_base[b][0] != meme[0]):
                    faux.append(f'{c["nom"]} {b} : {d["cause"]} à faire, {[x["cause"] for x in par_base[b]]} sur la fiche')
    return faux, comparees


def compter_causes(doc, reps):
    """Les mesures du § 7 qui parlent de la cause : (bonnes causes, causes attendues), « très probable »…"""
    n = dict.fromkeys(('bonnes', 'attendues', 'tp_dits', 'tp_faux', 'tp_attendus', 'tp_justes'), 0)
    for c in doc['cas']:
        j = juger(c, reps[c['nom']])
        n['tp_dits'] += j['tres_probables']
        n['tp_faux'] += j['tres_probables_faux']
        for _, certitude, bonne, dite in j['causes']:
            n['attendues'] += 1
            n['bonnes'] += bonne
            n['tp_attendus'] += certitude == 'tres_probable'
            n['tp_justes'] += certitude == 'tres_probable' and bonne and dite == 'tres_probable'
    return n


def mesurer(programme, doc, tmp, titre):
    reps, fautes = moteur(programme, doc, tmp), 0
    if set(reps) != {c['nom'] for c in doc['cas']}:
        sys.exit('essai_interne_moteur : ÉCHEC : des cas sans réponse')
    alertes = dossiers = 0
    for c in doc['cas']:
        l = defauts(c, reps[c['nom']])
        fautes += bool(l)
        alertes += len(c['alertes'])
        dossiers += len(reps[c['nom']]['dossiers'])
        if l:
            print(f'  {c["nom"]} : {" ; ".join(l)[:600]}')
    faux, comparees = une_seule_cause(doc, reps, moteur(programme, doc, tmp, '--base'))
    fautes += len(faux)
    for x in faux[:20]:
        print('  deux causes : ' + x)
    n = compter_causes(doc, reps)
    print(f'{titre} : {len(doc["cas"])} cas, {alertes} alertes, {dossiers} dossiers, {fautes} en faute ; bonne cause '
          f'{n["bonnes"]} sur {n["attendues"]}, « très probable » dit {n["tp_justes"]} fois sur {n["tp_attendus"]} attendues, faux '
          f'{n["tp_faux"]} fois sur {n["tp_dits"]} ; même cause sur la fiche : {comparees} fois. {AVERTISSEMENT}')
    return reps, fautes


def le_jugement_voit(doc, reps):
    """Une réponse juste qu'on abîme doit être refusée, sinon « 0 faute » ne voudrait rien dire."""
    par_nom = {c['nom']: c for c in doc['cas']}
    vus = dict.fromkeys(('coupee', 'fondue', 'oubliee', 'cachee', 'montres', 'cause', 'certitude', 'fait', 'constat'), 0)
    for nom, rep in reps.items():
        cas = par_nom[nom]
        if len(cas['alertes']) > 60:
            continue

        def refuse(quoi, geste):
            r = copy.deepcopy(rep)
            geste(r)
            if not defauts(cas, r):
                sys.exit(f'essai_interne_moteur : ÉCHEC : {nom} : réponse abîmée acceptée ({quoi})')
            vus[quoi] += 1
        d = [i for i, x in enumerate(rep['dossiers']) if x['etat'] == 'ouvert']
        for i in d[:2]:
            if len(rep['dossiers'][i]['alertes']) > 1:
                refuse('coupee', lambda r: r['dossiers'].append(dict(r['dossiers'][i], alertes=[r['dossiers'][i]['alertes'].pop()])))
            refuse('oubliee', lambda r: r['dossiers'][i]['alertes'].pop())
            refuse('cachee', lambda r: r['rien_a_faire'].extend(r['dossiers'].pop(i)['alertes']))
        if len(d) > 1:
            refuse('fondue', lambda r: r['dossiers'][d[0]]['alertes'].extend(r['dossiers'].pop(d[1])['alertes']))
        for i in d[:2]:
            refuse('cause', lambda r: r['dossiers'][i].update(cause='horloge' if r['dossiers'][i]['cause'] != 'horloge' else 'position'))
            refuse('certitude', lambda r: r['dossiers'][i].update(
                certitude='possible' if r['dossiers'][i]['certitude'] != 'possible' else 'tres_probable'))
        refuse('fait', lambda r: r['indices_hub'].update(surveillance_allumee='inconnu'))
        refuse('constat', lambda r: r['constats'].append({'cause': 'service_hub', 'certitude': 'possible', 'n_bases': 9999}))
        refuse('montres', lambda r: r.update(nombre_affiches=r['nombre_affiches'] + 1))
    if min(vus.values()) < 10:
        sys.exit(f'essai_interne_moteur : ÉCHEC : jugement trop peu éprouvé : {vus}')
    return sum(vus.values())


def main():
    p = argparse.ArgumentParser()
    p.add_argument('programme')
    p.add_argument('--graines', type=int, nargs='*', default=[1, 2, 20261228])
    o = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        doc = json.loads(REGLAGE.read_text(encoding='utf-8'))
        reps, fautes = mesurer(o.programme, doc, tmp, 'cas du dépôt')
        for g in o.graines:
            f = Path(tmp) / 'graine.json'
            subprocess.run([sys.executable, '-B', str(ICI / 'interne_cas.py'), '--graine', str(g), '--sortie', str(f)],
                           check=True, capture_output=True, timeout=60)
            fautes += mesurer(o.programme, json.loads(f.read_text(encoding='utf-8')), tmp, f'graine {g}')[1]
        if fautes:
            sys.exit(f'essai_interne_moteur : ÉCHEC : {fautes} cas en faute')
        n = le_jugement_voit(doc, reps)
    print(f'essai_interne_moteur : aucune faute ; {n} réponses abîmées refusées. {AVERTISSEMENT}')


if __name__ == '__main__':
    main()
