#!/usr/bin/env python3
"""Vérification de bout en bout, étape 1 : les essais d'intégration du hub Rust
(crates/hub/tests/{liaison_station,audit_exterieur,securite_comptes,flotte_empreinte}.rs) rejoués
contre le hub Rust (référence) ET contre le hub C, en boîte noire.

    python3 -I tools/verif_integration.py rejouer --c-seul --c BIN [essais…]
        contrôle le hub C sur ses résultats attendus, sans référence externe
    python3 -I tools/verif_integration.py inventaire
        liste des vérifications des quatre essais Rust, une clé « fichier::fonction[~n]#k » chacune
        (k-ième assert!/assert_eq!/assert_ne!/.expect(/.expect_err( de la fonction ; ~n : n-ième
        fonction du même nom dans le fichier).
    python3 -I tools/verif_integration.py rejouer --rust BIN --c BIN [--tableau FICHIER.md] [essais…]
    python3 -I tools/verif_integration.py rejouer --rust BIN --c BIN --figer DOSSIER [--completer essais…]
        rejeu complet ; le côté Rust de chaque essai VERT (aucun écart, aucun échec, aucun défaut
        des deux côtés) et l'inventaire des vérifications Rust sont écrits dans DOSSIER, avec son
        LISEZ-MOI (sortie du Rust, étape 4) ; un essai qui n'est pas vert n'est pas figé et reste
        nommé dans non-figes.json (code 1). --completer : rejoue les essais nommés et ajoute ceux
        qui sont verts au jeu existant.
    python3 -I tools/verif_integration.py rejouer --reference DOSSIER --c BIN [essais…]
        le côté Rust est relu du jeu figé (vérifié par ses sommes) au lieu d'être rejoué
        chaque essai est rejoué des deux côtés (tools/verif_essais.py), chaque hub sur sa copie de
        la base modèle (banc.py preparer, PostgreSQL local sur 127.0.0.1). Sont comparés entre les
        deux hubs : codes, en-têtes utiles, corps (JSON comme donnée), état des bases. Chaque
        vérification de l'essai Rust est refaite sur chaque hub.

Le rejeu se relance lui-même dans un espace de noms privé (`unshare -r -n -m -p`, sans droits) :
réseau jetable où les adresses des pairs des essais sont posées sur `lo`, PostgreSQL démarré
dedans, faux conteneur Docker pour F-01. Rien ne sort de la machine, rien n'y reste.

Code de sortie : 0 si chaque vérification Rust est soit refaite avec succès des deux côtés, soit
classée « sans objet » avec sa raison (tools/verif_essais.py), et si aucun écart Rust / C ne reste.

Variables : VERIF_DIR (défaut /var/tmp/hubc-verif), PG_BIN (comme banc.py).
"""
import argparse
import json
import os
import re
import shutil
import sys
import traceback
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE = ICI.parents[2]
ESSAIS = ['liaison_station', 'audit_exterieur', 'securite_comptes', 'flotte_empreinte']
# Valeurs partagées tirées à nouveau au rejeu d'une référence figée (voir plus bas).
VALEURS_DU_MOMENT = ('instant-telemetrie', 'minuit-deploiement')
FN = re.compile(r'^\s*(?:pub(?:\(crate\))? )?(?:async )?fn (\w+)')
AS = re.compile(r'(\bassert(?:_eq|_ne)?!\(|\.expect(?:_err)?\()')


def inventaire(nom):
    out, fn, k, vus = [], None, 0, {}
    texte = (RACINE / 'crates' / 'hub' / 'tests' / f'{nom}.rs').read_text()
    for i, l in enumerate(texte.split('\n'), 1):
        m = FN.match(l)
        if m:
            vus[m.group(1)] = vus.get(m.group(1), 0) + 1
            fn = m.group(1) + (f'~{vus[m.group(1)]}' if vus[m.group(1)] > 1 else '')
            k = 0
        if fn and AS.search(l) and not l.strip().startswith('//'):
            k += 1
            out.append((f'{nom}::{fn}#{k}', i, l.strip()))
    return out


INVENTAIRE_FIGE = None   # inventaire.json d'un jeu figé (--reference) : crates/hub n'est plus lu


def inventaire_complet():
    if INVENTAIRE_FIGE:
        return [tuple(x) for x in json.loads(Path(INVENTAIRE_FIGE).read_text(encoding='utf-8'))]
    return [x for e in ESSAIS for x in inventaire(e)]


def comparer(rust, c, banc):
    """Écarts entre les deux côtés d'un essai : relevé des échanges, position par position, puis
    bases de chaque hub."""
    out = []
    if len(rust.releve) != len(c.releve):
        out.append(f'{len(rust.releve)} échanges côté Rust, {len(c.releve)} côté C')
    for i, ((na, va), (nb, vb)) in enumerate(zip(rust.releve, c.releve)):
        if na != nb:
            out.append(f'échange {i} : « {na} » côté Rust, « {nb} » côté C')
            continue
        out += [f'échange {i} « {na} » : {x}' for x in banc.ecarts(va, vb)]
    for nom in sorted(set(rust.bases) | set(c.bases)):
        if nom not in rust.bases or nom not in c.bases:
            out.append(f'base de « {nom} » relevée d\'un seul côté')
            continue
        out += [f'base de « {nom} » : {x}' for x in banc.comparer_bases(rust.bases[nom], c.bases[nom])]
    return out


def rejouer(args):
    sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]
    import banc
    import verif_cadre as cadre
    import verif_essais as essais
    cadre.entrer_espace(__file__)

    global INVENTAIRE_FIGE
    if args.reference:
        ref = cadre.charger_reference(Path(args.reference).resolve())
        INVENTAIRE_FIGE = ref / 'inventaire.json'
        args.rust = None
    else:
        args.rust = str(Path(args.rust).resolve())
    args.c = str(Path(args.c).resolve())
    for b in (args.rust, args.c):
        if b and not Path(b).exists():
            sys.exit(f'{b} absent')
    if args.figer and args.reference:
        sys.exit('--figer demande le hub Rust (--rust), pas une référence')
    if args.figer:
        args.figer = str(Path(args.figer).resolve())
    if args.figer and args.essais and not args.completer:
        sys.exit('--figer : rejeu complet, ou --completer avec la liste des essais à ajouter')
    if args.completer and not (args.figer and args.essais):
        sys.exit('--completer : avec --figer DOSSIER (jeu existant) et la liste des essais')
    pil = cadre.ouvrir(args, essais.REGLES_BASES)
    figes = {}
    if args.reference:
        # Le jeu figé dit si les pairs IPv6 ont été rejoués au gel : sinon, ils ne le sont pas ici non
        # plus (une machine sans IPv6 au gel ne peut pas servir de référence à ces échanges-là).
        ctx = json.loads((ref / 'contexte.json').read_text(encoding='utf-8'))
        if pil.ipv6 and not ctx.get('ipv6'):
            print('IPv6 : la référence figée a été faite sans IPv6 : pairs IPv6 non rejoués ici non plus', flush=True)
        pil.ipv6 = pil.ipv6 and bool(ctx.get('ipv6'))
        # Valeurs tirées une fois par passage et partagées par les deux côtés (pil.ports : port du
        # faux serveur de f10, instant de l'échantillon de télémétrie…) : celles du gel, pour que le
        # hub C reçoive exactement ce que le hub Rust a reçu.
        pil.ports.update(ctx.get('communs', {}))
        # Sauf les valeurs qui valent par leur ÂGE et non par leur date : l'échantillon de télémétrie
        # est accepté par les deux hubs s'il date de −2 s à 1 h (telemetry_age) ; au gel, le Rust a
        # reçu un échantillon tout juste daté, le hub C doit recevoir de même un échantillon du moment
        # (sinon l'essai échoue une heure après le gel) ; de même le plan de déploiement de l'essai de la
        # grosse version, ouvert sept jours à partir de minuit. La valeur du gel est gardée (pil.gel) :
        # l'essai déclare l'équivalence exacte (Essai.equivalences), et ce que le hub C a renvoyé ou
        # gardé de la valeur du moment est comparé à ce que le Rust a renvoyé ou gardé de celle du gel.
        for k in VALEURS_DU_MOMENT:
            if k in pil.ports:
                pil.gel[k] = pil.ports.pop(k)
        non_figes = json.loads((ref / 'non-figes.json').read_text(encoding='utf-8'))

    resultats = []
    echec = False
    try:
        for fichier, fonction, f in essais.ESSAIS:
            nom = f'{fichier}::{fonction}'
            if args.essais and not any(m in nom for m in args.essais):
                continue
            cotes = {}
            for cote in ('rust', 'c'):
                pil.n_essai += 1
                if cote == 'rust' and args.reference:
                    cotes[cote] = cadre.lire_fige(ref, nom)
                    if cotes[cote] is None:
                        raison = non_figes.get(nom, 'absent du jeu')
                        cotes[cote] = cadre.CoteFige({'releve': [], 'bases': {}, 'verifs': [],
                                                      'defauts': [f'{nom} : pas de référence figée ({raison[:300]})']})
                    continue
                e = cadre.Essai(pil, cote, fichier, fonction)
                try:
                    f(e)
                except Exception:
                    e.defauts.append('scénario interrompu : ' + traceback.format_exc(limit=6))
                finally:
                    e.terminer()
                cotes[cote] = e
            temoin = cotes['rust']
            if nom == 'complement::version_de_la_station_de_plus_de_16_mio' and hasattr(cotes['c'], 'preuve_publication'):
                try:
                    temoin = essais.avec_preuve_publication(temoin, cotes['c'].preuve_publication)
                except (KeyError, TypeError, ValueError):
                    cotes['c'].defauts.append('témoin de la version de plus de 16 Mio incomplet')
            ecarts = comparer(temoin, cadre.CoteRelu(cotes['c']) if args.reference else cotes['c'], banc)
            vert = not ecarts and not any(not v[1] for e in cotes.values() for v in e.verifs) \
                and not any(e.defauts for e in cotes.values())
            if args.figer:
                figes[nom] = cotes['rust'] if vert else ('; '.join(
                    ecarts[:2] + [d for e in cotes.values() for d in e.defauts][:2]
                    + [f'échec {v[0]}' for e in cotes.values() for v in e.verifs if not v[1]][:2])[:600] or 'pas vert')
            r = {'essai': nom, 'ecarts': ecarts, 'echanges': len(cotes['rust'].releve),
                 'verifs': {c: e.verifs for c, e in cotes.items()},
                 'defauts': {c: e.defauts for c, e in cotes.items()}}
            resultats.append(r)
            ko = {c: [v for v in e.verifs if not v[1]] for c, e in cotes.items()}
            print(f'== {nom}')
            print(f'  vérifications de l\'essai Rust : {len(cotes["rust"].verifs) - len(ko["rust"])}/'
                  f'{len(cotes["rust"].verifs)} sur le hub Rust, {len(cotes["c"].verifs) - len(ko["c"])}/'
                  f'{len(cotes["c"].verifs)} sur le hub C ; {r["echanges"]} échanges comparés, '
                  f'{len(ecarts)} écart(s) Rust / C')
            for c in ('rust', 'c'):
                for cle, _, quoi, detail in ko[c]:
                    print(f'  ÉCHEC ({c}) {cle} : {quoi} — {detail}')
                for d in cotes[c].defauts:
                    print(f'  DÉFAUT ({c}) {d}')
            for x in ecarts[:40]:
                print(f'  ÉCART {x}')
            if len(ecarts) > 40:
                print(f'  … et {len(ecarts) - 40} autres écarts')
            if ecarts or any(ko.values()) or any(e.defauts for e in cotes.values()):
                echec = True
    finally:
        cadre.fermer(pil)

    # Correspondance : chaque vérification Rust est refaite des deux côtés, ou « sans objet ».
    lignes, manques = tableau(resultats, essais, complet=not args.essais)
    sortie = ICI.parent / 'build' / 'verif-integration'
    sortie.mkdir(parents=True, exist_ok=True)
    (sortie / 'resultat.json').write_text(json.dumps(resultats, ensure_ascii=False, indent=1))
    (sortie / 'correspondance.md').write_text(lignes)
    if args.tableau:
        Path(args.tableau).write_text(lignes)
    for m in manques:
        print(f'CORRESPONDANCE : {m}')
    n_v = sum(len(r['verifs']['rust']) for r in resultats)
    n_e = sum(len(r['ecarts']) for r in resultats)
    print(f'TOTAL : {len(resultats)} essais rejoués, {n_v} contrôles par hub, '
          f'{sum(r["echanges"] for r in resultats)} échanges comparés, {n_e} écart(s) Rust / C'
          f'{" (côté Rust : référence figée " + str(args.reference) + ")" if args.reference else ""}, '
          f'{len(manques)} défaut(s) de correspondance')
    code = 1 if (echec or manques) else 0
    if args.figer:
        return figer(args, pil, figes, manques) or code
    return code


def figer(args, pil, figes, manques):
    """Écrit le côté Rust des essais verts (voir l'en-tête) ; rend 1 si un essai n'est pas figé."""
    import verif_cadre as cadre
    if manques:
        print(f'GEL REFUSÉ : défauts de correspondance, rien n\'est écrit dans {args.figer}')
        return 1
    d = Path(args.figer)
    if args.completer:
        cadre.charger_reference(d)
        ctx = json.loads((d / 'contexte.json').read_text(encoding='utf-8'))
        if bool(ctx.get('ipv6')) != bool(pil.ipv6):
            print(f'GEL REFUSÉ : IPv6 {"oui" if pil.ipv6 else "non"} ici, {"oui" if ctx.get("ipv6") else "non"} au gel')
            return 1
        ctx.setdefault('communs', {}).update(cadre.en_json(pil.ports))
        (d / 'contexte.json').write_text(json.dumps(ctx, ensure_ascii=False, sort_keys=True) + '\n', encoding='utf-8')
        non = json.loads((d / 'non-figes.json').read_text(encoding='utf-8'))
    else:
        if d.exists():
            shutil.rmtree(d)
        d.mkdir(parents=True)
        (d / 'contexte.json').write_text(json.dumps({'ipv6': bool(pil.ipv6), 'communs': cadre.en_json(pil.ports)},
                                                    ensure_ascii=False, sort_keys=True) + '\n', encoding='utf-8')
        (d / 'inventaire.json').write_text(json.dumps([list(x) for x in inventaire_complet()], ensure_ascii=False,
                                                      indent=0) + '\n', encoding='utf-8')
        non = {}
    for nom, e in figes.items():
        if isinstance(e, str):
            if not args.completer or nom in non:
                non[nom] = e
            continue
        cadre.ecrire_fige(d, nom, e)
        non.pop(nom, None)
    (d / 'non-figes.json').write_text(json.dumps(non, ensure_ascii=False, indent=1, sort_keys=True) + '\n',
                                      encoding='utf-8')
    n = len(list(d.glob('*__*.json')))
    cadre.signer_fige(d, 'make verif-integration-figer RUST=…/target/debug/backoffice'
                      + (' (puis --completer pour les essais pas verts au premier passage)' if args.completer else ''),
                      note=f'Côté Rust de {n} essais d\'intégration (relevé masqué des échanges, état des bases, '
                           'vérifications), et inventaire des vérifications des essais Rust (crates/hub/tests). '
                           f'Essais pas figés : {len(non)} (non-figes.json, avec la raison). IPv6 au gel : '
                           f'{"oui" if pil.ipv6 else "non (pairs IPv6 non rejoués)"}. Relu par make verif-integration '
                           '(--reference).')
    print(f'GEL : {n} essais figés dans {d} ; {len(non)} pas figé(s) : {", ".join(sorted(non)) or "aucun"}')
    return 1 if non else 0


def tableau(resultats, essais, complet=True):
    """Tableau de correspondance (Markdown) : pour chaque vérification des essais Rust, ce que le
    pilote vérifie à sa place et le résultat sur chaque hub, ou « sans objet » et pourquoi."""
    par_cle = {}
    for r in resultats:
        for cote in ('rust', 'c'):
            for cle, ok, quoi, _ in r['verifs'][cote]:
                d = par_cle.setdefault(cle, {'quoi': [], 'rust': [], 'c': []})
                d[cote].append(ok)
                if quoi not in d['quoi']:
                    d['quoi'].append(quoi)
    inv = inventaire_complet()
    connues = {k for k, _, _ in inv}
    manques = [f'{k} : contrôle du pilote sans vérification Rust de ce nom' for k in par_cle if k not in connues]
    out = ['| Vérification de l\'essai Rust | Ligne | Texte | Contrôle du pilote | Rust | C |',
           '|---|---:|---|---|---|---|']
    bilan = {'refaites': 0, 'sans objet': 0}
    etat = lambda l: ('—' if not l else f'ok ({len(l)})' if all(l) else f'ÉCHEC ({l.count(False)}/{len(l)})')
    for cle, ligne, texte in inv:
        d = par_cle.get(cle)
        raison = essais.sans_objet(cle)
        texte = texte.replace('|', '\\|')[:90]
        if d and raison:
            manques.append(f'{cle} : à la fois refaite et classée sans objet')
        if d:
            bilan['refaites'] += 1
            if not (d['rust'] and d['c']):
                manques.append(f'{cle} : refaite d\'un seul côté')
            quoi = ' ; '.join(d['quoi'][:4]) + (' ; …' if len(d['quoi']) > 4 else '')
            out.append(f'| `{cle}` | {ligne} | `{texte}` | {quoi} | {etat(d["rust"])} | {etat(d["c"])} |')
        elif raison:
            bilan['sans objet'] += 1
            out.append(f'| `{cle}` | {ligne} | `{texte}` | sans objet : {raison} | — | — |')
        else:
            if complet:
                manques.append(f'{cle} (ligne {ligne}) : ni refaite, ni classée sans objet')
            out.append(f'| `{cle}` | {ligne} | `{texte}` | **non rejouée** | — | — |')
    n_essais = len([r for r in resultats if any(r['verifs'].values())])
    tete = (
        '# Vérification de bout en bout, étape 1 : tableau de correspondance\n\n'
        'Produit par `make verif-integration TABLEAU=…` (`c/rtkc-hub/tools/verif_integration.py`) : '
        '**ne pas modifier à la main**. Explications dans [suivi.md](suivi.md), section « Vérification de bout '
        'en bout, étape 1 ».\n\n'
        f'{len(inv)} vérifications dans les quatre essais d\'intégration du hub Rust (`crates/hub/tests/`) : '
        f'**{bilan["refaites"]} refaites sur le hub Rust et sur le hub C**, {bilan["sans objet"]} sans objet '
        '(la raison est dans le tableau).\n\n'
        '- **Vérification de l\'essai Rust** : `fichier::fonction#k`, k-ième `assert!`, `assert_eq!`, `assert_ne!`, '
        '`.expect(` ou `.expect_err(` de la fonction (`~n` : n-ième fonction de ce nom dans le fichier) ; liste '
        'donnée par `verif_integration.py inventaire`.\n'
        '- **Contrôle du pilote** : ce que le pilote vérifie à sa place, sur les vrais programmes (`e.v(…)` dans '
        '`tools/verif_essais.py`).\n'
        '- **Rust**, **C** : résultat sur chaque hub, avec le nombre de fois où le contrôle a été fait (boucles '
        'de l\'essai). En plus de ces contrôles, chaque réponse et l\'état final de chaque base sont comparés '
        f'entre les deux hubs ({n_essais} essais Rust rejoués).\n\n')
    return tete + '\n'.join(out) + '\n', manques


def main(argv=None, *, rapport_c=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = p.add_subparsers(dest='cmd', required=True)
    sp.add_parser('inventaire')
    tb = sp.add_parser('tableau', help='refait le tableau depuis le dernier rejeu (build/verif-integration/resultat.json)')
    tb.add_argument('fichier')
    r = sp.add_parser('rejouer')
    g = r.add_mutually_exclusive_group(required=True)
    g.add_argument('--c-seul', action='store_true', help='contrats du Hub C sans référence')
    g.add_argument('--rust')
    g.add_argument('--reference', help='jeu figé du côté Rust (tests/reference-rust/verif-integration)')
    r.add_argument('--figer', help='écrit le côté Rust des essais verts dans ce dossier')
    r.add_argument('--completer', action='store_true', help='avec --figer : ajoute les essais nommés au jeu existant')
    r.add_argument('--c', required=True)
    r.add_argument('--poller')
    r.add_argument('--sans-poller', action='store_true')
    r.add_argument('--hubctl-rust')
    r.add_argument('--hubctl-c')
    r.add_argument('--tableau')
    r.add_argument('essais', nargs='*')
    args = p.parse_args(argv)
    if args.cmd == 'inventaire':
        inv = inventaire_complet()
        for cle, ligne, texte in inv:
            print(f'{cle}\tL{ligne}\t{texte[:110]}')
        print(f'{len(inv)} assertions', file=sys.stderr)
        return 0
    if args.cmd == 'tableau':
        sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]
        import verif_essais as essais
        resultats = json.loads((ICI.parent / 'build' / 'verif-integration' / 'resultat.json').read_text())
        lignes, manques = tableau(resultats, essais)
        Path(args.fichier).write_text(lignes)
        for m in manques:
            print(f'CORRESPONDANCE : {m}')
        return 1 if manques else 0
    os.environ['BANC_DIR'] = os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif')
    if args.c_seul:
        if args.figer or args.completer or args.sans_poller or args.hubctl_rust or args.tableau:
            p.error('le mode C seul exige le suivi et ne compare ni ne produit de référence')
        import tempfile
        sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]
        import verif_cadre as cadre
        cadre.entrer_espace(__file__)
        import integration_c
        os.environ['BANC_MODELE'] = 'c'
        with tempfile.TemporaryDirectory(prefix='integration-c-', dir='/var/tmp') as d:
            Path(d).chmod(0o711)  # traversée pour le PostgreSQL jetable sous son compte dédié
            cadre.banc.BANC_DIR = Path(d) / 'banc'
            return integration_c.rejouer(args, rapport_c)
    return rejouer(args)


if __name__ == '__main__':
    sys.exit(main())
