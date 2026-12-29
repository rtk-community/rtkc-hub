#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Cohérence de la table des routes du hub C (src/routes_table.c), sans le hub Rust.

La table est une source C éditée à la main (sortie du Rust, étape 1 : docs/hub-c/sortie-du-rust.md).
Ce contrôle ne lit que le C ; il vaut avec ou sans crates/hub :

  - chaque entrée est bien formée : {"MÉTHODE", "/motif", mh_h_<nom>, LIMITE, "<nom>"} ;
  - méthode connue, couple (méthode, motif) unique, motif valide (segments littéraux, {nom},
    {*nom} en dernier seulement, noms uniques, MH_MAX_PARAMS au plus) ;
  - aucun conflit de motifs (mêmes segments au nom des paramètres près : axum refuserait de
    démarrer, le routeur C choisirait au hasard de l'ordre) ;
  - gestionnaire mh_h_<nom> dérivé du nom (« :: » → « _ ») et déclaré « faible » une seule fois ;
    aucune déclaration sans route ;
  - limite de corps connue (0 ou MH_LIMIT_*), la même pour toutes les méthodes d'un motif ;
    appairage et enrôlement des Stations à MH_LIMIT_PAIRING (pairing_routes() du Rust) ;
  - en-tête « allow » de chaque motif dans le tampon du routeur (96 octets).

Avec --binaire PROGRAMME : aucun gestionnaire de la table n'est resté indéfini dans le programme
lié (symbole faible non résolu, « w » de nm) : sinon la route répondrait 501 « non convertie ».

  python3 -I tools/routes_coherence.py src/routes_table.c [--binaire build/mh-backoffice-san]
Code 0 : cohérente ; 1 : écarts listés.
"""
import re
import subprocess
import sys
from pathlib import Path

METHODES = ('GET', 'POST', 'PUT', 'PATCH', 'DELETE')
LIMITES = ('0', 'MH_LIMIT_ROVER_PPK', 'MH_LIMIT_RELEASE', 'MH_LIMIT_SAUVEGARDE', 'MH_LIMIT_FIRMWARE', 'MH_LIMIT_PAIRING')
MH_MAX_PARAMS = 4
ALLOW_MAX = 96
LITTERAL = re.compile(r'^[A-Za-z0-9._~-]+$')
PARAM = re.compile(r'^\{(\*?)([A-Za-z_][A-Za-z0-9_]*)\}$')
ENTREE = re.compile(r'^\t\{"([A-Z]+)", "([^"]*)", (\w+), (\w+), "([^"]+)"\},$')
DECL = re.compile(r'^void (\w+)\(mh_ctx \*c\) __attribute__\(\(weak\)\);$')


def lire_max_params(racine):
    """MH_MAX_PARAMS de src/app.h (ou valeur par défaut si introuvable)."""
    for nom in ('src/app.h', 'src/routes.h', 'include/mh_common.h'):
        p = racine / nom
        if p.is_file():
            m = re.search(r'#define\s+MH_MAX_PARAMS\s+(\d+)', p.read_text(encoding='utf-8'))
            if m:
                return int(m.group(1))
    return MH_MAX_PARAMS


def lire_table(texte):
    """Rend (déclarations, entrées, écarts de forme)."""
    decl, entrees, ecarts = [], [], []
    dans_table, fin = False, False
    for n, ligne in enumerate(texte.splitlines(), 1):
        if not dans_table:
            m = DECL.match(ligne)
            if m:
                decl.append((n, m.group(1)))
            elif ligne.startswith('void '):
                ecarts.append(f'ligne {n} : déclaration mal formée : {ligne}')
            if ligne == 'const mh_route mh_routes[] = {':
                dans_table = True
            continue
        if fin:
            if ligne.strip() and not ligne.startswith('/*'):
                ecarts.append(f'ligne {n} : texte après la fin de la table : {ligne}')
            continue
        s = ligne.strip()
        if not s or s.startswith('/*') or s.startswith('*'):
            continue
        if s == '{nullptr, nullptr, nullptr, 0, nullptr},':
            continue
        if s == '};':
            fin = True
            continue
        m = ENTREE.match(ligne)
        if not m:
            ecarts.append(f'ligne {n} : entrée mal formée : {ligne}')
            continue
        entrees.append((n,) + m.groups())
    if not dans_table:
        ecarts.append('table « const mh_route mh_routes[] » absente')
    elif not fin:
        ecarts.append('table sans fin (« }; »)')
    if dans_table and '{nullptr, nullptr, nullptr, 0, nullptr},' not in texte:
        ecarts.append('table sans entrée de fin {nullptr, …}')
    return decl, entrees, ecarts


def forme_motif(motif):
    """Rend (forme sans les noms des paramètres, [écarts], nombre de paramètres)."""
    ecarts = []
    if not motif.startswith('/'):
        return motif, ['ne commence pas par « / »'], 0
    if motif == '/':
        return '/', [], 0
    segs = motif[1:].split('/')
    forme, noms = [], []
    for i, seg in enumerate(segs):
        p = PARAM.match(seg)
        if p:
            if p.group(1) and i != len(segs) - 1:
                ecarts.append(f'« {seg} » attrape tout mais n\'est pas le dernier segment')
            if p.group(2) in noms:
                ecarts.append(f'paramètre « {p.group(2)} » répété')
            noms.append(p.group(2))
            forme.append('{*}' if p.group(1) else '{}')
        elif LITTERAL.match(seg):
            forme.append(seg)
        else:
            ecarts.append(f'segment « {seg} » invalide')
    return '/' + '/'.join(forme), ecarts, len(noms)


def verifier(texte, max_params=MH_MAX_PARAMS):
    decl, entrees, ecarts = lire_table(texte)
    noms_decl = [f for _, f in decl]
    for f in sorted({f for f in noms_decl if noms_decl.count(f) > 1}):
        ecarts.append(f'{f} déclaré plusieurs fois')
    vus, formes, limites, allow = {}, {}, {}, {}
    handlers = set()
    for n, mt, motif, fn, lim, nom in entrees:
        ici = f'ligne {n} ({mt} {motif})'
        if mt not in METHODES:
            ecarts.append(f'{ici} : méthode inconnue')
        if (mt, motif) in vus:
            ecarts.append(f'{ici} : déjà déclarée ligne {vus[(mt, motif)]}')
        vus[(mt, motif)] = n
        forme, e, np = forme_motif(motif)
        ecarts += [f'{ici} : {x}' for x in e]
        if np > max_params:
            ecarts.append(f'{ici} : {np} paramètres, MH_MAX_PARAMS = {max_params}')
        autre = formes.setdefault(forme, motif)
        if autre != motif:
            ecarts.append(f'{ici} : conflit avec le motif « {autre} » (mêmes segments)')
        attendu = 'mh_h_' + nom.replace('::', '_')
        if fn != attendu:
            ecarts.append(f'{ici} : gestionnaire {fn}, attendu {attendu} (d\'après « {nom} »)')
        if not re.match(r'^[a-z_][a-z0-9_]*::[a-z_][a-z0-9_]*$', nom):
            ecarts.append(f'{ici} : nom « {nom} » hors de la forme module::fonction')
        handlers.add(fn)
        if lim not in LIMITES:
            ecarts.append(f'{ici} : limite de corps inconnue {lim}')
        if limites.setdefault(motif, lim) != lim:
            ecarts.append(f'{ici} : limite {lim}, mais {limites[motif]} pour une autre méthode du motif')
        if motif.startswith(('/api/v1/pairing', '/api/v1/station-enrollment/')) and lim != 'MH_LIMIT_PAIRING':
            ecarts.append(f'{ici} : appairage ou enrôlement sans MH_LIMIT_PAIRING')
        allow.setdefault(motif, []).extend([mt, 'HEAD'] if mt == 'GET' else [mt])
    for motif, ms in allow.items():
        if len(','.join(ms)) >= ALLOW_MAX:
            ecarts.append(f'{motif} : en-tête allow trop long pour le routeur ({",".join(ms)})')
    for f in sorted(set(noms_decl) - handlers):
        ecarts.append(f'{f} déclaré sans route')
    for f in sorted(handlers - set(noms_decl)):
        ecarts.append(f'{f} employé sans déclaration faible')
    return entrees, ecarts


def non_definis(binaire, handlers):
    """Gestionnaires restés symboles faibles non résolus dans le programme lié."""
    r = subprocess.run(['nm', binaire], capture_output=True, text=True, check=True)
    faibles = set()
    for ligne in r.stdout.splitlines():
        p = ligne.split()
        if len(p) == 2 and p[0] in ('w', 'v'):
            faibles.add(p[1])
    return sorted(f for f in handlers if f in faibles)


def main():
    args = sys.argv[1:]
    binaire = None
    if '--binaire' in args:
        i = args.index('--binaire')
        binaire = args[i + 1]
        del args[i:i + 2]
    if len(args) != 1:
        sys.exit(__doc__)
    table = Path(args[0])
    entrees, ecarts = verifier(table.read_text(encoding='utf-8'),
                               lire_max_params(table.resolve().parent.parent))
    if binaire:
        for f in non_definis(binaire, {e[3] for e in entrees}):
            ecarts.append(f'{f} : aucun gestionnaire dans {binaire} (la route répondrait 501)')
    for e in ecarts:
        print('ÉCART', e)
    motifs = len({e[2] for e in entrees})
    print(f'routes-coherence : {len(entrees)} routes, {motifs} motifs, '
          f'{"gestionnaires tous définis, " if binaire else ""}{len(ecarts)} écart(s)')
    return 1 if ecarts else 0


if __name__ == '__main__':
    sys.exit(main())
