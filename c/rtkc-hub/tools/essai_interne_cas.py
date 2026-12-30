#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de tools/interne_cas.py, cas de réglage de l'IA interne : `make essai-interne-cas`.

1. même graine : même fichier à l'octet près, celui du dépôt, avec ce Python et avec chaque autre
   Python 3 du système ; l'outil ne lit ni horloge, ni réseau, ni hasard du système ;
2. autre graine : autre fichier, tout aussi valable ;
3. nombres du protocole, recomptés ici sans l'outil : 14 cas par cause au moins, 42 sans panne dont 14
   avec une alerte encore ouverte, 14 mélanges, 10 indécidables, 10 hors de la table ; réseaux de 1, 2,
   4, 5, 10, 100 et 300 bases ; chaque cas nomme l'état de chaque indice, le nombre de dossiers et la cause ;
4. le contrôle refuse : un cas sans cause attendue, chaque indice faussé un par un, une alerte
   oubliée ou rangée deux fois, un mauvais nombre de dossiers, un cas de moins, une donnée qui
   ressemble à une vraie, un nombre à virgule, une alerte que le hub n'écrit pas ainsi, un fichier
   retouché à la main ;
5. un fichier d'épreuve se contrôle sans ouvrir l'outil ; le réglage rebaptisé, ou le même cas recopié,
   n'en est pas une ;
6. les alertes : l'annexe du protocole, la table de l'outil et les appels lus dans src/ disent la même
   chose (clé, niveau, source, vie), et rien de ce que src/ ouvre n'y manque ;
7. chaque cas est possible : une alerte ouverte a une mesure qui l'explique, la note de qualité est
   recalculée avec le barème de src/qc.c, les délais entre alertes sont ceux du code ;
8. chaque indice change d'état à la borne exacte écrite dans le protocole (§ 5) ;
9. les comptes du § 7 : la bonne réponse n'a aucune faute, et des moteurs naïfs (un dossier par alerte,
   un seul dossier, rien, toujours « possible »…) en ont ;
10. le protocole : son exemple passe le contrôle, ses nombres de cas sont ceux du fichier, et chaque
   borne statistique du § 8 est recalculée (lois binomiale et de Poisson, sans approximation).
"""
import ast
import copy
import glob
import json
import math
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
OUTIL = ICI / 'interne_cas.py'
REGLAGE = ICI.parent / 'tests' / 'donnees' / 'interne_cas_reglage.json'
SRC = ICI.parent / 'src'
PROTOCOLE = ICI.parents[2] / 'docs' / 'hub-c' / 'ia-interne-protocole.md'
sys.dont_write_bytecode = True
sys.path.insert(0, str(ICI))
import interne_cas  # noqa: E402

CAUSES = {'hub_redemarre', 'caster_non_joint', 'service_hub', 'panne_groupe', 'station_coupee', 'sortie_ntrip',
          'recepteur_cable', 'liaison_instable', 'antenne_signal', 'position', 'horloge', 'corrections_calculees'}
N_HUB, N_BASE = 8, 15
# Clés que le protocole laisse inventer : une sorte d'alerte que l'IA ne connaît pas.
INVENTEE = 'nouveaute:'
faits = 0


def verifier(cond, quoi):
    global faits
    faits += 1
    if not cond:
        sys.exit(f'essai_interne_cas : ÉCHEC : {quoi}')


def lancer(*args, python=sys.executable, graine_hash='0'):
    env = {'PATH': os.environ.get('PATH', ''), 'PYTHONHASHSEED': graine_hash, 'LC_ALL': 'C'}
    # -B, sans -I : -I ferait ignorer PYTHONHASHSEED, qui fait varier l'ordre des ensembles.
    return subprocess.run([python, '-B', str(OUTIL), *args], env=env, capture_output=True, timeout=50)


def refuse(doc, quoi, attendu):
    d = interne_cas.controler(doc)
    verifier(d, f'accepté : {quoi}')
    verifier(any(attendu in x for x in d), f'{quoi} : refusé pour une autre raison : {d[:2]}')


def un(doc, nom):
    """Fichier d'un seul cas, à abîmer. S'il passait quand même, le contrôle se plaindrait du nombre de
    cas, pas du défaut cherché : refuse() le verrait."""
    c = copy.deepcopy(next(c for c in doc['cas'] if c['nom'] == nom))
    return dict(doc, cas=[c]), c


def reproductible(tmp, octets):
    pythons = [sys.executable] + sorted(p for p in glob.glob('/usr/bin/python3.*') if re.fullmatch(r'.*3\.\d+', p))
    versions = []
    for i, py in enumerate(pythons):
        f = tmp / f'meme-{i}.json'
        r = lancer('--sortie', str(f), python=py, graine_hash=str(i + 1))
        verifier(r.returncode == 0, f'{py} : {r.stderr.decode()[-300:]}')
        verifier(f.read_bytes() == octets, f'{py} : fichier différent de celui du dépôt')
        versions.append(os.path.basename(py))
    imports = set()
    for n in ast.walk(ast.parse(OUTIL.read_text(encoding='utf-8'))):
        if isinstance(n, ast.Import):
            imports |= {x.name for x in n.names}
        elif isinstance(n, ast.ImportFrom):
            imports.add(n.module)
    verifier(imports == {'argparse', 'json', 're', 'sys', 'pathlib'}, f'modules importés : {sorted(imports)}')
    autres = []
    for g in (1, 2, 20261228):
        f = tmp / f'graine-{g}.json'
        r = lancer('--sortie', str(f), '--graine', str(g))
        verifier(r.returncode == 0, f'graine {g} : {r.stderr.decode()[-300:]}')
        autres.append(f.read_bytes())
    verifier(len({octets, *autres}) == 4, 'deux graines différentes donnent le même fichier')
    sans = [re.sub(rb'"graine": \d+', b'', x) for x in (octets, *autres)]
    verifier(len(set(sans)) == 4, 'deux graines ne changent que la ligne « graine »')
    return versions


def nombres(doc):
    n, tailles, noms = {}, set(), set()
    for c in doc['cas']:
        a = c['attendu']
        k = a['cause'] if c['genre'] == 'cause' else c['genre']
        n[k] = n.get(k, 0) + 1
        tailles.add(c['reseau']['bases_suivies'])
        noms.add(c['nom'])
        verifier(a['cause'] and isinstance(a['nombre_dossiers'], int), f'{c["nom"]} : cause ou nombre de dossiers')
        for e, combien in [(a['indices_hub'], N_HUB)] + [(x, N_BASE) for x in a['indices_bases'].values()]:
            verifier(len(e) == combien and set(e.values()) <= {'oui', 'non', 'inconnu'}, f'{c["nom"]} : indices')
        rangees = sorted(x for d in a['dossiers'] for x in d['alertes']) + a['rien_a_faire']
        verifier(sorted(rangees) == [x['id'] for x in c['alertes']], f'{c["nom"]} : une alerte, une seule place')
    verifier(len(noms) == len(doc['cas']), 'noms de cas en double')
    for c in CAUSES:
        verifier(n.get(c, 0) >= 14, f'{c} : {n.get(c, 0)} cas')
    verifier(n['sans_panne'] >= 42 and n['hors_table'] >= 10 and n['melange'] >= 14 and n['indecidable'] >= 10,
             f'trop peu de cas d\'un genre : {n}')
    ouverte = [c for c in doc['cas'] if c['genre'] == 'sans_panne' and any(x['fermee_s'] is None for x in c['alertes'])]
    verifier(len(ouverte) >= 14, f'{len(ouverte)} cas sans panne avec une alerte ouverte')
    # Plus de 20 dossiers d'une même famille, de deux causes : la limite se compte par famille, pas par cause.
    verifier(any(len({d['cause'] for d in c['attendu']['dossiers']}) == 2 and c['attendu']['nombre_dossiers'] > 20
                 and c['attendu']['nombre_affiches'] == 20 for c in doc['cas']), 'aucun cas ne montre la limite de 20')
    verifier(tailles >= {1, 2, 4, 5, 10, 100, 300}, f'tailles de réseau : {sorted(tailles)}')
    vus = {}
    for c in doc['cas']:
        for e in (c['attendu']['indices_hub'], *c['attendu']['indices_bases'].values()):
            for k, v in e.items():
                vus.setdefault(k, set()).add(v)
    # « Allumée ou éteinte » et « le caster répond ou pas » se savent toujours ; les autres prennent les trois états.
    toujours = {'surveillance_allumee', 'caster_injoignable', 'hub_demarre_recemment', 'reconnexions_nombreuses',
                'qc_recoit_encore', 'changee_par_une_personne'}
    for k, v in vus.items():
        verifier(v >= ({'oui', 'non'} if k in toujours else {'oui', 'non', 'inconnu'}), f'{k} : seulement {sorted(v)}')


def refus(doc):
    for quoi, geste in (('cause absente', lambda a: a.pop('cause')), ('cause vide', lambda a: a.update(cause=None)),
                        ('cause d\'un dossier vide', lambda a: a['dossiers'][0].update(cause=None))):
        d, c = un(doc, 'station-coupee-01')
        geste(c['attendu'])
        refuse(d, quoi, 'aucune cause attendue')
    d, c = un(doc, 'station-coupee-01')
    c['attendu']['cause'] = c['attendu']['dossiers'][0]['cause'] = 'sorcellerie'
    refuse(d, 'cause inventée', 'sorcellerie')
    # Chaque indice, faussé seul, dans un cas où il vaut autre chose.
    fausses = 0
    for famille in ('indices_hub', 'indices_bases'):
        for k in (interne_cas.INDICES_HUB if famille == 'indices_hub' else interne_cas.INDICES_BASE):
            for vrai, faux in (('oui', 'non'), ('non', 'oui'), ('inconnu', 'oui')):
                for cas in doc['cas']:
                    e = cas['attendu'][famille]
                    g = None if famille == 'indices_hub' else next((g for g in e if e[g][k] == vrai), None)
                    if g is None and (famille == 'indices_bases' or e[k] != vrai):
                        continue
                    d, c = un(doc, cas['nom'])
                    (c['attendu'][famille] if g is None else c['attendu'][famille][g])[k] = faux
                    refuse(d, f'{cas["nom"]} : {k} faussé', k)
                    fausses += 1
                    break
    verifier(fausses >= 2 * (N_HUB + N_BASE), f'{fausses} indices faussés seulement')
    d, c = un(doc, 'station-coupee-01')
    del c['attendu']['indices_hub']['caster_injoignable']
    refuse(d, 'indice oublié', 'il manque caster_injoignable')
    d, c = un(doc, 'melange-01')
    x = c['attendu']['dossiers'][0]['alertes'].pop()
    refuse(d, 'alerte oubliée', 'alertes sans place')
    c['attendu']['dossiers'][0]['alertes'] += [x, c['attendu']['dossiers'][1]['alertes'][0]]
    refuse(d, 'alerte dans deux dossiers', 'déjà dans un dossier')
    d, c = un(doc, 'melange-01')
    c['attendu']['nombre_dossiers'] = 1
    refuse(d, 'mauvais nombre de dossiers', 'nombre_dossiers')
    d, c = un(doc, 'melange-09')
    c['attendu']['nombre_affiches'] = 25
    refuse(d, 'plus de 20 dossiers montrés', 'nombre_affiches')
    d, c = un(doc, 'station-coupee-01')
    c['bases'][0]['mesures']['latence_ms'] = 1.5
    refuse(d, 'nombre à virgule', 'virgule')
    c['bases'][0]['mesures']['latence_ms'] = '250'
    refuse(d, 'mesure en texte', 'latence_ms')
    d = dict(doc, cas=[c for c in doc['cas'] if c['nom'] != 'horloge-14'])
    refuse(d, 'treize cas pour une cause', '14 au moins')
    d = dict(doc, cas=[c for c in doc['cas'] if c['nom'] != 'sans-panne-42'])
    refuse(d, '41 cas sans panne', '42 au moins')
    for genre, mini in (('melange', 14), ('indecidable', 10), ('hors_table', 10)):
        du_genre = [c for c in doc['cas'] if c['genre'] == genre]
        d = dict(doc, cas=[c for c in doc['cas'] if c['genre'] != genre] + du_genre[:mini - 1])
        refuse(d, f'{mini - 1} cas « {genre} »', f'{genre} : {mini - 1} cas, {mini} au moins')
    d = copy.deepcopy(doc)
    for c in d['cas']:
        if c['genre'] == 'sans_panne':
            c['alertes'], c['attendu']['rien_a_faire'] = [], []
    refuse(d, 'sans panne, aucune alerte ouverte', 'avec une alerte encore ouverte, 14 au moins')
    # Quatorze fois le même cas, d'abord à l'identique, puis à quelques secondes près.
    d = copy.deepcopy(doc)
    modele = next(c for c in d['cas'] if c['nom'] == 'sortie-ntrip-01')
    for c in d['cas']:
        if c['genre'] == 'cause' and c['attendu']['cause'] == 'sortie_ntrip' and c is not modele:
            c.update(copy.deepcopy(dict(modele, nom=c['nom'])))
    refuse(d, 'quatorze copies du même cas', 'mêmes mesures et mêmes alertes que sortie-ntrip-01')
    for i, c in enumerate(c for c in d['cas'] if c['attendu']['cause'] == 'sortie_ntrip'):
        c['hub']['demarre_s'] += i
    refuse(d, 'quatorze cas qui ne changent que d\'une seconde', 'sortie_ntrip : 1 situations différentes, 4 au moins')
    refuse(dict(doc, graine=None), 'réglage sans graine', 'graine')
    refuse(dict(doc, nature='epreuve'), 'épreuve fabriquée avec une graine', 'graine')
    alertes_refusees(doc)
    # Rien qui ressemble à une vraie donnée. L'adresse d'essai est publique, mais hors des plages réservées.
    for quoi, texte, mot in (('courriel', 'Panne signalée par x@example.invalid.', 'courriel'),
                             ('adresse IPv4', 'La Station est en ' + '.'.join(('8', '8', '8', '8')) + ' chez elle.', 'hors des'),
                             ('adresse IPv6', 'La Station est en 2a00:1::5 chez elle.', '2001:db8'),
                             ('coordonnées', 'La Station est à 12.34567 N, 3.45678 E.', 'des coordonnées'),
                             ('degrés et minutes', 'La Station est à 12° 34 nord.', 'des coordonnées'),
                             ('téléphone', 'Le propriétaire répond au 06 39 98 00 00.', 'un téléphone'),
                             ('téléphone international', 'Le propriétaire répond au +33 639980000.', 'un téléphone'),
                             ('adresse postale', 'La Station est 12 rue des Essais.', 'une adresse postale'),
                             ('serveur', 'La Station vise ntrip.example.org.', 'hors de .invalid')):
        d, c = un(doc, 'station-coupee-01')
        c['recit'] = texte
        refuse(d, quoi, mot)
    d, c = un(doc, 'station-coupee-01')
    c['bases'][0]['noms'][0] = 'VRAIEBASE'
    refuse(d, 'nom de base hors ESSAI', 'VRAIEBASE')
    d, c = un(doc, 'station-coupee-01')
    c['recit'] = 'À 80 °C, la Station vise encore caster.example.invalid et s\'arrête à 192.0.2.7.'
    verifier(not any(x.startswith('station-coupee-01') for x in interne_cas.controler(d)), 'une phrase permise est refusée')


def alertes_refusees(doc):
    """Une alerte que le hub n'écrirait pas ainsi, une valeur à virgule, un champ interdit."""
    def abimer(nom, cle, geste, quoi, mot):
        d, c = un(doc, nom)
        geste(next(x for x in c['alertes'] if x['cle'].startswith(cle)))
        refuse(d, quoi, mot)

    abimer('position-06', 'watch:action:', lambda x: x.update(fermee_s=x['ouverte_s']), 'watch:action fermée', 'ne ferme jamais')
    abimer('position-06', 'watch:action:', lambda x: x.update(niveau='critical'), 'watch:action critique', 'le hub écrit')
    abimer('position-06', 'base:state:', lambda x: x.update(fermee_s=None), 'base:state ouverte', 'se ferme aussitôt')
    abimer('station-coupee-01', 'base:silent:', lambda x: x.update(source='qc'), 'mauvaise source', 'source')
    abimer('station-coupee-01', 'base:silent:', lambda x: x.update(donnees={'detail': 1}), 'données inventées', 'donnees')
    abimer('indecidable-04', 'qc:score:', lambda x: x['donnees'].pop('bandes_pm'), 'donnée oubliée', 'donnees')
    abimer('indecidable-04', 'qc:score:', lambda x: x['donnees'].update(bandes_pm=0.0), 'virgule dans donnees', 'virgule')
    abimer('hors-table-11', INVENTEE, lambda x: x.update(donnees={'detail': [{'latitude': 1}]}), 'latitude', 'coordonnée')
    abimer('hors-table-11', INVENTEE, lambda x: x.update(donnees={'detail': [{'mesure': 1.5}]}), 'virgule au fond', 'virgule')


def en_ligne_de_commande(tmp, doc, octets):
    r = lancer('--verifier')
    verifier(r.returncode == 0, f'--verifier : {r.stderr.decode()[-300:]}')
    copie = tmp / 'copie' / 'c' / 'rtkc-hub'
    (copie / 'tools').mkdir(parents=True)
    (copie / 'tests' / 'donnees').mkdir(parents=True)
    (copie / 'tools' / 'interne_cas.py').write_bytes(OUTIL.read_bytes())
    fichier = copie / 'tests' / 'donnees' / REGLAGE.name
    fichier.write_bytes(octets.replace('La Station n\'a plus de courant.'.encode(), b'La Station est morte.', 1))
    verifier(fichier.read_bytes() != octets, 'retouche sans effet')
    r = subprocess.run([sys.executable, '-I', '-B', str(copie / 'tools' / 'interne_cas.py'), '--verifier'],
                       capture_output=True, timeout=50)
    verifier(r.returncode == 1 and 'retouché' in r.stderr.decode(), 'fichier de réglage retouché à la main accepté')

    def epreuve(quoi, contenu, mot=None):
        f = tmp / 'epreuve.json'
        f.write_text(json.dumps(contenu), encoding='utf-8')
        r = lancer('--verifier', str(f), '--epreuve')
        lu = r.stderr.decode()
        verifier(r.returncode == (1 if mot else 0) and (not mot or mot in lu), f'{quoi} : {lu[:300] or "accepté"}')

    epreuve('réglage donné comme épreuve', doc, '« epreuve » attendu')
    epreuve('réglage rebaptisé, graine gardée', dict(doc, nature='epreuve'), 'graine')
    epreuve('réglage rebaptisé, sans graine', dict(doc, nature='epreuve', graine=None), 'mêmes mesures et mêmes alertes que le réglage')
    bases = {f'ESSAI{i:03d}': f'ESSAI{(i + 500) % 1000:03d}' for i in range(1000)}
    noms = json.loads(re.sub(r'ESSAI\d{3}(?!\d)', lambda m: bases[m.group()], json.dumps(doc, ensure_ascii=False)))
    epreuve('réglage aux bases renommées', dict(noms, nature='epreuve', graine=None), 'mêmes mesures et mêmes alertes que le réglage')
    # La forme seule : une vraie épreuve est écrite à la main, par quelqu'un d'autre (§ 2). Rien ne peut le contrôler ici.
    autre = interne_cas.fabriquer(7)
    epreuve('fichier qui a la forme d\'une épreuve', dict(autre, nature='epreuve', graine=None))


# ------------------------------------------------------------------ les alertes : protocole, outil, code du hub

# Fonction qui ouvre une alerte : place de la clé, du niveau et de la source (ou leur valeur). Celles d'un seul
# fichier sont écrites « fichier:fonction ».
OUVRE = {'mh_alert_raise': (1, 2, 3), 'mh_alert_raise_mp': (1, 2, 3), 'mh_alert_raise_data': (1, 2, 3),
         'poller.c:alert_set': (2, 3, 4), 'qc_main.c:alert_set': (1, 2, 3), 'routes_host.c:alert_set': (2, 3, 'serveur'),
         'watch_db.c:raise_k': (1, 2, 'surveillance'), 'frontal_fond.c:raise_alert': (1, 2, 'frontal'),
         'ppp_live.c:alert': (2, 'warning', 3), 'ssr_service.c:alert': (2, 'warning', 'ssr'),
         'routes_dns_repartition.c:alerte_tenir': (2, 3, 'dns_repartition'),
         'mh_securite_alerte': (2, 3, 'securite'), 'mh_securite_alerte_cfg': (2, 3, 'securite'),
         'mh_securite_evenement': (2, 'warning', 'securite')}
FERME = {'mh_alert_resolve': 1, 'watch_db.c:resolve_k': 1, 'frontal_fond.c:resolve_alert': 1, 'qc_main.c:alert_resolve': 0}
# Ce que ces fonctions ajoutent devant ou derrière le texte qu'on leur donne.
AUTOUR = {'mh_securite_alerte': 'securite:{}', 'mh_securite_alerte_cfg': 'securite:{}', 'mh_securite_evenement': 'securite:{}:*',
          'routes_dns_repartition.c:alerte_tenir': 'dns-repartition:*:{}'}
# Appels dont la clé est faite ailleurs : (fichier, texte passé) -> clé, et la chaîne qui le prouve dans src/.
AILLEURS = {('main.c', 'cle'): ('securite:demarrage:*', '"demarrage:publication:"'),
            ('main.c', 'A[i].cle'): ('securite:demarrage:courriel-*', '"securite:demarrage:courriel-clair"'),
            ('qc_main.c', 'key.data'): ('service:probe:*', '"service:probe:%s"'),
            ('qc_main.c', 'seuils[i].cle'): ('host:archive_days:*', '"host:archive_days:14"'),
            ('poller.c', 'cle'): ('host:reserve:*', 'MH_RESERVE_CLE "%u:%u"'),
            ('routes_host.c', 'cle'): ('host:reserve:*', 'MH_RESERVE_CLE "%u:%u"'),
            ('routes_dns_repartition.c', 'nom'): ('dns-repartition:*:*', '"dns-repartition:"')}


def arguments(t, i):
    """Arguments d'un appel C qui commence en t[i]."""
    args, fond, debut = [], 0, i
    while True:
        c = t[i]
        if c == '"':
            i += 1
            while t[i] != '"':
                i += 2 if t[i] == '\\' else 1
        elif c in '([{':
            fond += 1
        elif c in ')]}' and fond:
            fond -= 1
        elif c == ')' or (c == ',' and not fond):
            args.append(t[debut:i].strip())
            debut = i + 1
            if c == ')':
                return args
        i += 1


def lire_les_appels():
    """Chaque appel de src/ qui ouvre ou ferme une alerte : (fichier:ligne, ouvre ?, clé, niveaux, source)."""
    textes = {p.name: p.read_text(encoding='utf-8', errors='replace') for p in sorted(SRC.glob('*.[ch]'))}
    noms = dict(re.findall(r'#define (\w+)\s+"([^"\n]+)"', '\n'.join(textes.values())))
    lus, appel = [], re.compile(r'(?<![\w.>])(%s)\(' % '|'.join(sorted({k.split(':')[-1] for k in (*OUVRE, *FERME)})))
    for fichier, t in textes.items():
        if not fichier.endswith('.c'):
            continue
        for m in appel.finditer(t):
            f = m.group(1) if m.group(1) in OUVRE or m.group(1) in FERME else f'{fichier}:{m.group(1)}'
            ligne = t[t.rfind('\n', 0, m.start()) + 1:m.start()]
            if (f not in OUVRE and f not in FERME) or not ligne.startswith('\t') or '/*' in ligne or ligne.lstrip().startswith('*'):
                continue    # définition, déclaration ou commentaire
            dans = list(re.finditer(r'(?m)^[a-z_][^\n;]*?\b(\w+)\(', t[:m.start()]))[-1]
            args = arguments(t, m.end())
            place = OUVRE[f] if f in OUVRE else (FERME[f],)
            brut, cle = args[place[0]], None
            litteral, var = re.search(r'"([^"]+)"', brut), re.match(r'(?:\([\w ]+\*?\))?\s*&?(\w+)', brut)
            if litteral:
                cle = litteral.group(1)
            elif var and var.group(1) in noms:
                cle = noms[var.group(1)]
            elif var:
                v = var.group(1)
                faits = re.findall(r'(?:snprintf\(%s, *sizeof %s, *|mh_buf_put[fs]\(&%s, *|\b%s *= *keyf\( *)([A-Z_]*)\s*"([^"]*)"'
                                   % (v, v, v, v), t[dans.start():m.start()])
                cle = noms.get(faits[-1][0], '') + faits[-1][1] if faits else None
            ou = f'{fichier}:{t.count(chr(10), 0, m.start()) + 1}'
            if cle is None:
                if dans.group(1) in {k.split(':')[-1] for k in (*OUVRE, *FERME)}:
                    continue    # une de ces fonctions en appelle une autre : ce sont ses appels à elle qui comptent
                if f in FERME:
                    continue    # fermeture en boucle de ce qui est ouvert
                if (fichier, brut) not in AILLEURS:
                    verifier(False, f'src/{ou} ouvre une alerte dont l\'essai ne sait pas lire la clé ({brut}) : l\'ajouter à '
                                    'AILLEURS, à ALERTES (interne_cas.py) et à l\'annexe du protocole')
                cle, preuve = AILLEURS[(fichier, brut)]
                verifier(any(preuve in x for x in textes.values()), f'{preuve} a disparu de src/')
            else:
                cle = re.sub(r'%(?:\.\*)?(?:l*[a-z])?', '*', AUTOUR.get(f, '{}').format(cle))
                cle += '*' if cle.endswith(':') else ''
            niveaux, source = [], None
            if f in OUVRE:
                if cle in ('securite:*', 'securite:*:*'):
                    continue    # les trois fonctions de comptes.c, déjà comptées chez ceux qui les appellent
                n, s = place[1:]
                niveaux = [n] if isinstance(n, str) else re.findall(r'"(info|warning|critical)"', args[n])
                source = s if isinstance(s, str) else (re.findall(r'"([^"]+)"', args[s]) or [None])[0]
            lus.append((ou, f in OUVRE, cle, niveaux, source))
            if f.endswith((':alert_set', ':alert')):    # la même fonction ferme l'alerte quand le fait cesse
                lus.append((ou, False, cle, [], None))
    verdicts = re.findall(r'return "(\w+)"', textes['watch.c'])
    familles = re.findall(r'\{"([a-z0-9_.]+)", (?:"[^"]*"|nullptr), "[^"]*", "(info|warning|critical)"\}', textes['fleet.c'])
    verifier({'silent', 'moved', 'network', 'equipment'} <= set(verdicts) and len(familles) >= 10, 'watch.c ou fleet.c illisible')
    final = []
    for ou, ouvre, cle, niveaux, source in lus:
        if cle == 'watch:*:*':
            final += [(ou, ouvre, f'watch:{v}:*', niveaux, source) for v in ('silent', 'moved', 'network', 'equipment')]
        elif cle == 'fleet:*':
            final += [(ou, ouvre, 'fleet:' + x, [n], source) for x, n in familles]
        else:
            final.append((ou, ouvre, cle, niveaux, source))
    return final


def annexe():
    """Les lignes du tableau de l'annexe : clé (« * » pour ce qui change) -> famille, niveaux, source, vie."""
    t = PROTOCOLE.read_text(encoding='utf-8')
    t = t[t.index('## Annexe'):]
    lignes = {}
    for m in re.finditer(r'(?m)^\| `([^`]+)` \| (\w+) \| ([^|]+) \| ([^|]+) \| ([^|]*) \| ([^|]+) \|$', t):
        cle = re.sub(r'(?:<[^>]+>[:.]?)+', '*', m.group(1))
        verifier(cle not in lignes, f'annexe : {cle} deux fois')
        lignes[cle] = {'famille': m.group(2), 'niveaux': tuple(m.group(3).replace(' ou ', ' ').split()),
                       'source': m.group(4).strip(), 'vie': m.group(5).strip()}
    return lignes


def alertes_du_hub(doc):
    a = annexe()
    verifier(set(a) == set(interne_cas.ALERTES), 'annexe et table de l\'outil : '
             f'{sorted(set(a) ^ set(interne_cas.ALERTES))} d\'un seul côté')
    for cle, x in interne_cas.ALERTES.items():
        verifier(a[cle] == x, f'annexe, {cle} : {a[cle]}, l\'outil dit {x}')
    # Fermée en boucle, par une clé lue dans la base : l'appel ne la nomme pas (watch_db.c, mh_receivers_check_stalled).
    appels, ouvertes, fermees, niveaux = lire_les_appels(), {}, {'receiver:update-stalled:*'}, {}
    # De même pour les deux alertes du courriel en clair (main.c, controle_courriel).
    verifier('mh_alert_resolve(db, A[i].cle)' in (SRC / 'main.c').read_text(encoding='utf-8'), 'main.c ne ferme plus les alertes du courriel')
    fermees.add('securite:demarrage:courriel-*')
    # Fermée par une seule requête, pour toutes les bases à la fois (notify.c, finir_instabilites).
    verifier("UPDATE alerts u SET resolved_at = now() WHERE u.key LIKE 'base:unstable:%'" in (SRC / 'notify.c').read_text(encoding='utf-8'),
             'notify.c ne ferme plus les alertes de base instable')
    fermees.add('base:unstable:*')
    for ou, ouvre, cle, niv, source in appels:
        f = interne_cas.forme(cle.replace('*', 'X'))
        if not ouvre:
            fermees.add(f)
            continue
        verifier(f, f'src/{ou} ouvre {cle}, absente de l\'annexe du protocole et de ALERTES (interne_cas.py)')
        x = interne_cas.ALERTES[f]
        verifier(set(niv) <= set(x['niveaux']), f'src/{ou}, {cle} : niveau {niv}, l\'annexe dit {x["niveaux"]}')
        verifier(source in (None, x['source']), f'src/{ou}, {cle} : source {source}, l\'annexe dit {x["source"]}')
        ouvertes.setdefault(f, ou)
        niveaux.setdefault(f, set()).update(niv or x['niveaux'])
    for cle, x in interne_cas.ALERTES.items():
        verifier(cle in ouvertes, f'annexe : rien dans src/ n\'ouvre {cle}')
        verifier(niveaux[cle] >= {n for n in x['niveaux'] if n != 'info' or len(x['niveaux']) == 1}, f'{cle} : {x["niveaux"]} dans '
                 f'l\'annexe, {sorted(niveaux[cle])} dans src/')
        verifier((x['vie'] == 'reste') == (cle not in fermees), f'annexe, {cle} : « {x["vie"]} », et src/ '
                 f'{"la ferme" if cle in fermees else "ne la ferme jamais"}')
    vues = {interne_cas.forme(x['cle']) or x['cle'] for c in doc['cas'] for x in c['alertes']}
    inconnues = {x for x in vues if x not in interne_cas.ALERTES}
    verifier(len(inconnues) == 1 and min(inconnues).startswith(INVENTEE), f'clés absentes de l\'annexe : {sorted(inconnues)}')
    verifier(len(vues) >= 40, f'{len(vues)} sortes de clés seulement')
    return len(vues) - 1, len(appels)


# ------------------------------------------------------------------ des cas possibles

def note_qualite(m, detail):
    """Note de la base avec le barème de src/qc.c (mh_qc_close_window), en millièmes de point. Bandes et messages
    1005, 1033, éphémérides et 1230 ne sont pas dans les mesures : ils viennent du détail."""
    lat, ecart = m['latence_ms'], m['ecart_1005_mm']
    attendu = {'disponibilite_pm': 30000,
               'latence_pm': 0 if lat is None or lat >= 5000 else 15000 if lat < 1000 else 10000 if lat < 2000 else 5000,
               'position_pm': 5000 if ecart is None else 10000 if ecart < 20 else 5000 if ecart < 50 else 0,
               'satellites_pm': 15000 * min(m['sats'], 24) // 24}
    permis = {0, 4000, 8000, 12000, 16000, 20000}
    juste = all(detail[k] == v for k, v in attendu.items()) and detail['bandes_pm'] in (0, 7000, 10000) \
        and detail['completude_pm'] in permis and (ecart is None or detail['completude_pm'] >= 8000)
    return sum(detail.values()) if juste else None


def possibles(doc):
    """Aucune alerte sans la mesure qui l'explique, aucun état que la Station ou le hub ne laisserait durer."""
    notes = 0
    for c in doc['cas']:
        nom, h = c['nom'], c['attendu']['indices_hub']
        base = {n: (g['mesures'], c['attendu']['indices_bases'][g['groupe']]) for g in c['bases'] for n in g['noms']}
        vives = {x['cle']: x for x in c['alertes'] if x['fermee_s'] is None}
        demarrage = h['hub_demarre_recemment'] == 'oui'
        for n, (m, e) in base.items():
            # Une source sans données est coupée à 30 s par la Station, à 60 s par le caster.
            verifier(not (m['source_ouverte'] and m['reception'] == 'silence' and (m['octet_s'] or 0) > 60),
                     f'{nom} : {n} se tait depuis longtemps et reste branchée')
        for x in vives.values():
            if x['base'] is None:
                continue
            m, e = base[x['base']]
            for debut, vrai in (
                    ('qc:latency:', m['latence_ms'] is None or m['latence_ms'] > 2000), ('qc:crc:', (m['crc_pm'] or 99) > 10),
                    ('qc:position:', (m['ecart_1005_mm'] or 99) > 50),
                    ('watch:network:', 'oui' in (e['reconnexions_nombreuses'], e['latence_haute'])),
                    ('watch:equipment:', 'oui' in (e['trames_abimees'], e['epoques_manquantes'], e['satellites_en_baisse'])),
                    ('watch:moved:', 'oui' in (e['position_ecartee'], e['position_declaree_ecartee'])),
                    ('watch:declared:', e['position_ecartee'] == 'oui'), ('ppp:offset:', e['position_ecartee'] == 'oui'),
                    ('base:silent:', demarrage or not m['source_ouverte']), ('qc:unreachable:', not m['source_ouverte']),
                    ('watch:silent:', not m['source_ouverte'])):
                verifier(vrai or not x['cle'].startswith(debut), f'{nom} : {x["cle"]} ouverte, les mesures disent le contraire')
            d = x['donnees']
            if x['cle'].startswith('qc:score:'):
                note = note_qualite(m, d)
                verifier(note is not None and (note + 500) // 1000 < 50, f'{nom} : note de {note} millièmes, {d}')
                notes += 1
            if x['cle'].startswith('ppp:offset:'):
                verifier(d['de_pm'] ** 2 + d['dn_pm'] ** 2 == m['ecart_h_mm'] ** 2 and d['du_pm'] == m['ecart_v_mm'],
                         f'{nom} : ppp:offset ne dit pas l\'écart mesuré')
            if x['cle'].startswith('rtk:motion:'):
                verifier((d['culprit'] == 'either') == (x['niveau'] == 'warning'), f'{nom} : niveau de rtk:motion')
            if x['cle'].startswith('watch:') and not x['cle'].startswith(('watch:action:', 'watch:declared:')):
                commune = any(y.startswith('fleet:') for y in vives)
                sur, sorte = d['confidence_pm'], x['cle'].split(':')[1]
                niveau = ('warning' if sorte == 'moved' else 'info') if commune else \
                    'critical' if sorte == 'silent' or (sorte == 'moved' and sur >= 900) else 'warning'
                verifier(x['niveau'] == niveau, f'{nom} : {x["cle"]} en {x["niveau"]}, le hub écrirait {niveau}')
        # La règle qui dégrade une base déplacée laisse toujours une alerte watch:action ouverte.
        for x in c['alertes']:
            if x['cle'].startswith('base:state:') and ':degraded:' in x['cle'] and f'watch:moved:{x["base"]}' in vives:
                verifier(x['cle'].replace('base:state', 'watch:action').replace(':degraded', '') in vives,
                         f'{nom} : base dégradée sans watch:action')
        # Panne commune : le hub lit les verdicts de la minute d'avant ; NEAR se tait dès qu'elle est dite.
        for f in vives.values():
            if f['cle'].startswith('fleet:') and 'hub' in f['donnees']['sources']:
                for n in f['donnees']['mountpoints']:
                    w = [x for x in vives.values() if x['base'] == n and x['cle'].startswith('watch:')]
                    verifier(w, f'{nom} : {f["cle"]} sans alerte watch: sur {n}')
                    avant = max(f['ouverte_s'] - x['ouverte_s'] for x in w)
                    verifier(f['cle'] == 'fleet:hub.silent' or 55 <= avant <= 65, f'{nom} : {f["cle"]} {avant} s après watch:')
        verifier(not {'near:antennes', 'fleet:position'} <= set(vives), f'{nom} : near:antennes reste ouverte')
        # Sans télémétrie, une base muette seule n'a pas de cause (§ 4).
        for d in c['attendu']['dossiers']:
            if d['etat'] == 'ouvert' and len(d['bases']) == 1 and f'base:silent:{d["bases"][0]}' in vives:
                m, e = base[d['bases'][0]]
                if m['source_ouverte'] is False and m['vue_s'] is not None and not demarrage and h['caster_injoignable'] == 'non':
                    verifier((e['telemetrie_fraiche'] == 'inconnu') == (d['cause'] == 'indecidable'),
                             f'{nom} : base muette, télémétrie {e["telemetrie_fraiche"]}, cause {d["cause"]}')
    verifier(notes >= 2, 'aucune note de qualité à recalculer')


# ------------------------------------------------------------------ les comptes du § 7

def moteurs(doc):
    """Des réponses toutes faites : la bonne, puis des moteurs naïfs. Chacun doit rater au moins un compte."""
    def vives(c):
        return [x['id'] for x in c['alertes'] if x['fermee_s'] is None]

    def dossier(ids, cause='station_coupee', certitude='possible'):
        return {'etat': 'ouvert', 'alertes': ids, 'cause': cause, 'certitude': certitude}

    def bonne(c, certitude=None):
        a = c['attendu']
        d = a['dossiers'] + [dict(k, etat='ouvert', alertes=[]) for k in a['constats']]
        return {'dossiers': [dict(x, certitude=certitude or x['certitude']) for x in d], 'rien_a_faire': a['rien_a_faire']}

    def total(moteur):
        t = {'causes_fausses': 0, 'osees': 0, 'permises': 0}
        for c in doc['cas']:
            r = interne_cas.juger(c, moteur(c))
            t['causes_fausses'] += sum(1 for x in r['causes'] if not x[2])
            t['permises'] += sum(1 for x in r['causes'] if x[1] == 'tres_probable')
            t['osees'] += sum(1 for x in r['causes'] if x[1] == 'tres_probable' and x[2] and x[3] == 'tres_probable')
            for k in ('fondues', 'coupees', 'mal_rangees', 'non_montrees', 'faux_dossiers', 'tres_probables', 'tres_probables_faux'):
                t[k] = t.get(k, 0) + r[k]
        return t

    fautes = ('causes_fausses', 'fondues', 'coupees', 'mal_rangees', 'non_montrees', 'faux_dossiers', 'tres_probables_faux')
    t = total(bonne)
    verifier(not any(t[k] for k in fautes) and t['osees'] == t['permises'] > 100, f'bonne réponse : {t}')
    ouverts = sum(len(vives(c)) for c in doc['cas'])
    attendus = sum(c['attendu']['nombre_dossiers'] for c in doc['cas'])
    t = total(lambda c: {'dossiers': [dossier([i]) for i in vives(c)], 'rien_a_faire': []})
    verifier(t['fondues'] == t['mal_rangees'] == t['non_montrees'] == 0, f'un dossier par alerte : {t}')
    verifier(t['coupees'] > 100 and t['faux_dossiers'] >= 14, f'un dossier par alerte : rien ne le voit, {t}')
    coupees = t['coupees']
    t = total(lambda c: {'dossiers': [dossier(vives(c))] if vives(c) else [], 'rien_a_faire': []})
    verifier(t['coupees'] == 0 and t['fondues'] >= 14 and t['faux_dossiers'] >= 14, f'un seul dossier : {t}')
    t = total(lambda c: {'dossiers': [], 'rien_a_faire': vives(c)})
    verifier(t['non_montrees'] == attendus and t['mal_rangees'] > 0 and t['faux_dossiers'] == 0, f'tout est « rien à faire » : {t}')
    t = total(lambda c: {'dossiers': [], 'rien_a_faire': []})
    verifier(t['non_montrees'] == attendus and t['mal_rangees'] == ouverts, f'aucune réponse : {t}')
    t = total(lambda c: {**bonne(c), 'dossiers': [dict(d, etat='revenu') for d in bonne(c)['dossiers']]})
    verifier(t['non_montrees'] == attendus, f'tout est dit « revenu » : {t}')
    t = total(lambda c: bonne(c, 'possible'))
    verifier(t['tres_probables'] == t['osees'] == t['causes_fausses'] == 0, f'toujours « possible » : {t}')
    t = total(lambda c: bonne(c, 'tres_probable'))
    verifier(t['tres_probables_faux'] >= 30, f'toujours « très probable » : {t}')
    return ouverts, attendus, coupees


def bornes():
    """Valeurs recopiées à la main du § 5 du protocole : juste avant et juste après chaque seuil."""
    saine = {'etat': 'active', 'vue_s': 5, 'source_ouverte': True, 'connexions_1h': 0, 'reception': 'ok',
             'reception_s': 5, 'decalage_ms': 300, 'telemetrie_s': 20, 'octet_s': 1, 'sortie': True, 'marche_s': 900000,
             'latence_ms': 250, 'latence_24h_ms': 240, 'crc_pm': 0, 'trous_pm': 0, 'sats': 30, 'sats_24h': 30,
             'solutions': 8, 'ecart_h_mm': 10, 'ecart_v_mm': 10, 'part_pm': 0, 'ecart_1005_mm': 5, 'changee_s': None,
             'coupure_debut_s': None, 'coupure_fin_s': None}
    coupee = {'source_ouverte': False, 'vue_s': 100}
    for indice, change, etat in (
            ('source_branchee', {}, 'oui'), ('source_branchee', coupee, 'non'),
            ('source_branchee', {'source_ouverte': None}, 'inconnu'),
            ('reception_saine', {'reception_s': 24}, 'oui'), ('reception_saine', {'reception_s': 25}, 'inconnu'),
            ('reception_saine', {'reception': 'irregulier'}, 'oui'), ('reception_saine', {'reception': 'pertes'}, 'non'),
            ('reception_saine', {'reception': 'mesure'}, 'inconnu'), ('reception_saine', {'reception': 'horloge'}, 'inconnu'),
            ('telemetrie_fraiche', {'telemetrie_s': 179}, 'oui'), ('telemetrie_fraiche', {'telemetrie_s': 180}, 'non'),
            ('telemetrie_fraiche', {'telemetrie_s': None}, 'inconnu'),
            ('telemetrie_fraiche', dict(coupee, telemetrie_s=99), 'oui'),
            ('telemetrie_fraiche', dict(coupee, telemetrie_s=100), 'inconnu'),
            ('telemetrie_fraiche', dict(coupee, telemetrie_s=180), 'non'),
            ('recepteur_parle', {'octet_s': 29}, 'oui'), ('recepteur_parle', {'octet_s': 30}, 'non'),
            ('recepteur_parle', {'telemetrie_s': 180}, 'inconnu'), ('recepteur_parle', {'octet_s': None}, 'inconnu'),
            ('sortie_branchee', {'sortie': False}, 'non'), ('sortie_branchee', {'telemetrie_s': 180}, 'inconnu'),
            ('reconnexions_nombreuses', {'connexions_1h': 3}, 'non'), ('reconnexions_nombreuses', {'connexions_1h': 4}, 'oui'),
            ('latence_haute', {'latence_ms': 2000, 'latence_24h_ms': 1900}, 'non'),
            ('latence_haute', {'latence_ms': 2001, 'latence_24h_ms': 1900}, 'oui'),
            ('latence_haute', {'latence_ms': 2001, 'latence_24h_ms': None}, 'oui'),
            ('latence_haute', {'latence_ms': 500, 'latence_24h_ms': 100}, 'non'),
            ('latence_haute', {'latence_ms': 501, 'latence_24h_ms': 100}, 'oui'),
            ('latence_haute', {'latence_ms': 600, 'latence_24h_ms': 200}, 'non'),
            ('latence_haute', {'latence_ms': 601, 'latence_24h_ms': 200}, 'oui'),
            ('latence_haute', {'latence_ms': None}, 'inconnu'),
            ('trames_abimees', {'crc_pm': 9}, 'non'), ('trames_abimees', {'crc_pm': 10}, 'oui'),
            ('epoques_manquantes', {'trous_pm': 199}, 'non'), ('epoques_manquantes', {'trous_pm': 200}, 'oui'),
            ('satellites_en_baisse', {'sats': 24, 'sats_24h': 40}, 'non'),
            ('satellites_en_baisse', {'sats': 23, 'sats_24h': 40}, 'oui'),
            ('satellites_en_baisse', {'sats': 4, 'sats_24h': 8}, 'oui'),
            ('satellites_en_baisse', {'sats': 1, 'sats_24h': 7}, 'inconnu'),
            ('position_ecartee', {'ecart_h_mm': 50, 'ecart_v_mm': -50, 'part_pm': 799}, 'non'),
            ('position_ecartee', {'ecart_h_mm': 51, 'part_pm': 800}, 'oui'),
            ('position_ecartee', {'ecart_v_mm': -51, 'part_pm': 800}, 'oui'),
            ('position_ecartee', {'ecart_h_mm': 51, 'part_pm': 799}, 'inconnu'),
            ('position_ecartee', {'ecart_h_mm': 50, 'part_pm': 800}, 'inconnu'),
            ('position_ecartee', {'ecart_h_mm': 51, 'part_pm': 1000, 'solutions': 3}, 'oui'),
            ('position_ecartee', {'ecart_h_mm': 51, 'part_pm': 1000, 'solutions': 2}, 'inconnu'),
            ('position_declaree_ecartee', {'ecart_1005_mm': 500}, 'non'),
            ('position_declaree_ecartee', {'ecart_1005_mm': 501}, 'oui'),
            ('date_hors_tolerance', {'decalage_ms': -1500}, 'non'), ('date_hors_tolerance', {'decalage_ms': -1501}, 'oui'),
            ('date_hors_tolerance', {'decalage_ms': 3000}, 'non'), ('date_hors_tolerance', {'decalage_ms': 3001}, 'oui'),
            ('date_hors_tolerance', {'decalage_ms': 3001, 'reception_s': 25}, 'inconnu'),
            ('changee_par_une_personne', {'changee_s': 86399}, 'oui'),
            ('changee_par_une_personne', {'changee_s': 86400}, 'non'), ('changee_par_une_personne', {}, 'non'),
            ('station_redemarree', {'marche_s': 999, 'coupure_debut_s': 1000, 'coupure_fin_s': 10}, 'oui'),
            ('station_redemarree', {'marche_s': 1000, 'coupure_debut_s': 1000, 'coupure_fin_s': 10}, 'non'),
            ('station_redemarree', {}, 'inconnu')):
        lu = interne_cas.etats_base(dict(saine, **change))[indice]
        verifier(lu == etat, f'{indice} avec {change} : « {lu} », « {etat} » attendu')

    def hub(change=None, ages=(), n=10, cles=(), etat='active'):
        h = {'demarre_s': 900000, 'qc_s': 3, 'agent_s': 20, 'horloge_ok': True, 'decalage_commun': False,
             'surveillance': True, 'ssr_suivi': True}
        return interne_cas.etats_hub({
            'reseau': {'bases_suivies': n}, 'hub': dict(h, **(change or {})),
            'bases': [{'noms': ['x'], 'mesures': dict(saine, etat=etat, source_ouverte=False, vue_s=x)} for x in ages],
            'alertes': [{'cle': c, 'fermee_s': None} for c in cles]})

    for indice, lu, etat in (
            ('hub_demarre_recemment', hub({'demarre_s': 599}), 'oui'), ('hub_demarre_recemment', hub({'demarre_s': 600}), 'non'),
            ('caster_injoignable', hub(), 'non'), ('caster_injoignable', hub(cles=['caster:down']), 'oui'),
            ('qc_recoit_encore', hub({'qc_s': 24}), 'oui'), ('qc_recoit_encore', hub({'qc_s': 25}), 'non'),
            ('machine_en_alerte', hub({'agent_s': 599}), 'non'), ('machine_en_alerte', hub({'agent_s': 600}), 'inconnu'),
            ('machine_en_alerte', hub({'agent_s': None}, cles=['frontal:down']), 'oui'),
            ('machine_en_alerte', hub(cles=['host:agent', 'host:backup:offsite']), 'non'),
            *(('horloge_hub_fausse', hub({'horloge_ok': synchro, 'decalage_commun': commun}), etat)
              for synchro, commun, etat in (
                  (True, False, 'non'), (True, None, 'non'), (None, False, 'non'), (False, True, 'oui'), (None, True, 'oui'),
                  (True, True, 'inconnu'), (False, False, 'inconnu'), (False, None, 'inconnu'), (None, None, 'inconnu'))),
            ('panne_de_groupe', hub(ages=(100, 200, 700)), 'oui'), ('panne_de_groupe', hub(ages=(100, 200, 701)), 'non'),
            ('panne_de_groupe', hub(ages=(100, 200)), 'non'), ('panne_de_groupe', hub(ages=(100, 200), n=6), 'oui'),
            ('panne_de_groupe', hub(ages=(100, 200), n=7), 'non'), ('panne_de_groupe', hub(ages=(100,), n=1), 'non'),
            ('panne_de_groupe', hub(ages=(100,), n=2), 'non'), ('panne_de_groupe', hub(ages=(100, 200), n=2), 'oui'),
            ('panne_de_groupe', hub(ages=(100, 200), n=2, etat='archived'), 'non'),
            ('panne_de_groupe', hub(ages=(100, 200), n=2, cles=['caster:down']), 'inconnu'),
            ('corrections_en_alerte', hub(), 'non'), ('corrections_en_alerte', hub({'ssr_suivi': False}), 'inconnu'),
            ('corrections_en_alerte', hub({'ssr_suivi': False}, cles=['ppp:silent:ESSAI001']), 'oui'),
            ('surveillance_allumee', hub({'surveillance': False}), 'non')):
        verifier(lu[indice] == etat, f'{indice} : « {lu[indice]} », « {etat} » attendu')


def borne(oui, haut):
    """Plus grande valeur de [0 ; haut] où `oui` est encore vrai (dichotomie)."""
    bas = 0.0
    for _ in range(80):
        m = (bas + haut) / 2
        bas, haut = (m, haut) if oui(m) else (bas, m)
    return bas


def au_plus(k, n, p):
    """Probabilité d'au plus k sur n quand chacun a la probabilité p."""
    return sum(math.comb(n, i) * p ** i * (1 - p) ** (n - i) for i in range(k + 1))


def part_basse(k, n, a=0.05):
    return borne(lambda p: 1 - au_plus(k - 1, n, p) < a, 1.0)


def part_haute(k, n, a=0.05):
    return 1.0 if k == n else borne(lambda p: au_plus(k, n, p) > a, 1.0)


def compte_haut(k):
    """Borne haute à 95 % d'un nombre moyen (Poisson) quand on en a compté k."""
    def oui(m):
        terme = somme = math.exp(-m)
        for i in range(1, k + 1):
            terme *= m / i
            somme += terme
        return somme > 0.05
    return borne(oui, 300.0)


def fr(x, chiffres, sens):
    """Écriture française, arrondie vers le bas (-1), vers le haut (1) ou au plus près (0)."""
    e = 10 ** chiffres
    n = (math.floor, round, math.ceil)[sens + 1](x * e)
    return f'{n // e},{n % e:0{chiffres}d}'


def protocole(doc):
    t = PROTOCOLE.read_text(encoding='utf-8')
    plat = ' '.join(t.replace('*', '').split())

    def dit(phrase):
        verifier(phrase in plat, f'le protocole devrait dire : {phrase}')

    m = re.search(r'<!-- exemple -->\n```json\n(.*?)\n```', t, re.S)
    verifier(m, 'exemple introuvable dans le protocole')
    exemple = json.loads(m.group(1))
    try:
        interne_cas.controler_cas(exemple)
    except interne_cas.Refus as e:
        verifier(False, f'exemple du protocole refusé : {e}')
    verifier(set(exemple) == set(doc['cas'][0]), 'exemple : pas les mêmes champs que les cas')
    for mots, titre in ((interne_cas.CAUSES, 'cause'), (interne_cas.GENRES, 'genre'), (interne_cas.MESURES_HUB, 'mesure'),
                        (interne_cas.MESURES_BASE, 'mesure'), (interne_cas.INDICES_HUB, 'indice'),
                        (interne_cas.INDICES_BASE, 'indice'), (interne_cas.RECEPTIONS, 'état de réception')):
        for x in mots:
            verifier(f'`{x}`' in t, f'{titre} {x} absent du protocole')
    n = interne_cas.compter(doc)
    dit(f'les nôtres : 14 par cause, {n["sans_panne"]} sans panne, {n["hors_table"]} hors de la table, '
        f'{n["melange"]} mélanges, {n["indecidable"]} indécidables, {n["sans_alerte"]} sans alerte')
    dit(f'{len(doc["cas"])} cas pour des réseaux de 1, 2, 4, 5, 10, 100 et 300 bases')
    dit(f'avec la graine {doc["graine"]}.')
    for k, sur in ((7, 7), (13, 13), (14, 14), (21, 22), (28, 30), (48, 60), (54, 60), (12, 15)):
        haut = '100' if k == sur else fr(100 * part_haute(k, sur, 0.025), 1, 1)
        dit(f'| {k} sur {sur} | plus de {fr(100 * part_basse(k, sur), 1, -1)} % | '
            f'{fr(100 * part_basse(k, sur, 0.025), 1, -1)} % à {haut} % |')
    mini = [next(x for x in range(f + 1, 99) if part_basse(x - f, x) > 0.8) for f in range(3)]
    dit(f'« Plus de 80 % » se prouve avec {mini[0]} cas sans faute, {mini[1]} avec une faute, {mini[2]} avec deux. '
        f'{mini[0] - 1} ne suffisent pas. Avec exactement {mini[0]} cas, une seule faute donne « observé, non prouvé ».')
    mini = next(k for k in range(61) if part_basse(k, 60) > 0.8)
    dit(f'48 sur 60 tient le seuil sans le prouver ; il faudrait {mini} sur 60. '
        f'12 sur 15 ne prouve que {math.floor(100 * part_basse(12, 15))} %.')
    # Le minimum de A1, celui que le contrôle exige.
    m = interne_cas
    d_une_cause = m.MIN_CAUSE * len(m.CAUSES)
    dit(f'{m.MIN_CAUSE} par cause au moins, {m.MIN_SANS_PANNE} sans panne, {m.MIN_HORS_TABLE} hors de la table, '
        f'{m.MIN_MELANGE} mélanges, {m.MIN_INDECIDABLE} indécidables, écrits par un autre')
    dit(f'au moins {m.MIN_SITUATIONS} situations différentes par cause')
    dit(f'au moins {m.MIN_OUVERTE_SANS_PANNE} cas sans panne sur {m.MIN_SANS_PANNE} avec une alerte encore ouverte')
    avec = d_une_cause + m.MIN_MELANGE + m.MIN_INDECIDABLE + m.MIN_HORS_TABLE
    dit(f'dans les {avec} cas qui ont au moins un dossier ({d_une_cause} d\'une cause, {m.MIN_MELANGE} mélanges, '
        f'{m.MIN_INDECIDABLE} indécidables, {m.MIN_HORS_TABLE} hors de la table)')
    dit(f'dans les {m.MIN_MELANGE} mélanges : zéro faute n\'y prouve que « moins de {fr(100 * part_haute(0, m.MIN_MELANGE), 2, 1)} % »')
    dit(f'dans les {m.MIN_SANS_PANNE} cas sans panne : « moins de {fr(100 * part_haute(0, m.MIN_SANS_PANNE), 2, 1)} % »')
    dit(f'Zéro faute sur {d_une_cause + m.MIN_SANS_PANNE} prouverait « moins de '
        f'{fr(100 * part_haute(0, d_une_cause + m.MIN_SANS_PANNE), 2, 1)} % »')
    for k, sur in ((0, 59), (0, 60), (0, 168), (3, 168), (4, 168), (0, m.MIN_MELANGE), (0, m.MIN_SANS_PANNE), (0, avec)):
        dit(f'| {k} sur {sur} | moins de {fr(100 * part_haute(k, sur), 2, 1)} % |')
    mini = next(x for x in range(1, 99) if part_haute(0, x) <= 0.05)
    fautes = max(k for k in range(20) if part_haute(k, 168) <= 0.05)
    dit(f'5 % se prouve avec {mini} réponses sans faute, ou 168 avec {fautes} fautes au plus. '
        f'Avec moins de {mini} réponses, rien n\'est prouvé')
    dit(f'avec moins de {mini}, au mieux « observé, non prouvé »')
    verifier(compte_haut(0) <= 4 < compte_haut(1), '28 jours : un seul faux et ce n\'est plus prouvé')
    dit('De 1 à 4, « observé, non prouvé ». À partir de 5, manqué.')
    verifier(compte_haut(0) <= 91 / 30 < compte_haut(1), '91 jours : un seul faux et ce n\'est plus prouvé')
    for k, duree, unites, quoi in ((0, '28 jours', 4, 'semaine'), (1, '28 jours', 4, 'semaine'),
                                   (39, '52 semaines', 52, 'semaine'), (40, '52 semaines', 52, 'semaine'),
                                   (0, '91 jours', 91 / 30, 'mois de 30 jours'), (1, '91 jours', 91 / 30, 'mois de 30 jours')):
        dit(f'| {k} en {duree} | moins de {fr(compte_haut(k) / unites, 2, 1)} par {quoi} |')
    moyen = compte_haut(0) * 30.4375
    verifier(moyen / 91 > 1 > moyen / 92, 'mois moyen : 92 jours')
    dit(f'Avec un mois moyen de 30,44 jours, 91 jours sans faute donneraient {fr(moyen / 91, 2, 1)}, il en faudrait 92')
    chance = 0.8 ** 14
    dit(f'juste 95 fois sur 100 ne réussit 14 sur 14 que {fr(95 ** 14 / 100 ** 13, 1, 0)} % du temps ; '
        f'juste 99 fois sur 100, {fr(99 ** 14 / 100 ** 13, 1, 0)} %, et les douze causes ensemble '
        f'{fr(100 * 0.99 ** 168, 1, 0)} %.')
    dit(f'{fr(100 * chance, 1, 0)} % du temps ; sur douze causes de ce genre, au moins une passerait '
        f'{fr(100 * (1 - (1 - chance) ** 12), 1, 0)} % du temps')


def main():
    octets = REGLAGE.read_bytes()
    doc = json.loads(octets)
    with tempfile.TemporaryDirectory(prefix='interne-cas-') as t:
        tmp = Path(t)
        versions = reproductible(tmp, octets)
        nombres(doc)
        verifier(interne_cas.controler(doc) == [], 'le fichier du dépôt ne tient pas son format')
        refus(doc)
        en_ligne_de_commande(tmp, doc, octets)
    possibles(doc)
    ouvertes, dossiers, coupees = moteurs(doc)
    bornes()
    protocole(doc)
    k, appels = alertes_du_hub(doc)
    print(f'essai_interne_cas : {len(doc["cas"])} cas, {ouvertes} alertes ouvertes pour {dossiers} dossiers, {faits} contrôles. '
          f'{k} sortes d\'alertes du hub dans les cas, {len(interne_cas.ALERTES)} dans l\'annexe, {appels} appels lus dans src/. '
          f'Un dossier par alerte : {coupees} pannes coupées, vues. Même fichier avec {", ".join(versions)}')


if __name__ == '__main__':
    main()
