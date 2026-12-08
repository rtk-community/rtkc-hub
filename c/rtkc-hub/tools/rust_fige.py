#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Côté Rust d'une comparaison, figé cas par cas (sortie du Rust, étape 6 :
docs/hub-c/sortie-du-rust.md).

Les pilotes `compare_*.py` des cibles `valgrind-*` qui lançaient l'oracle GNSS Rust (ou un exemple
Rust) relèvent, pour chaque cas, ce que le Rust a rendu ET ce qu'il a écrit ou publié (fichiers,
lignes en base, trames envoyées au faux caster) sous une forme comparable. Ce module garde ces
relevés :

  - enregistrement (Rust présent, RUST_FIGE_ENREGISTRER=1) : chaque relevé du Rust est calculé
    puis écrit sous sa clé dans  <jeu>/<cible>.json.gz  (gzip sans date) ;
  - rejeu (sans le Rust) : le relevé est relu sous la même clé ; le C est comparé à lui.

La clé d'un cas porte tout ce qui le définit (rang, arguments, empreinte des entrées) : un cas
changé depuis le gel ne retrouve pas son relevé et la comparaison échoue (« absent du gel »), jamais
de réussite muette. En fin de rejeu, une clé du gel jamais rejouée est aussi un défaut. Le jeu porte
un LISEZ-MOI signé (tools/reference_rust.py), revérifié au chargement : abîmé, le rejeu s'arrête.

Forme comparée (`forme()`, la même des deux côtés) : listes au lieu de tuples ; octets gardés tels
quels jusqu'à 4 Kio, au-delà remplacés par « <sha256 SOMME, N octets> » (toujours des octets) :
la comparaison reste au bit près, et les pilotes comparent et affichent comme avant. Dans le
fichier du gel, les octets sont écrits en base64.
"""
import base64
import gzip
import hashlib
import json
import os
import re
import sys
import threading
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import reference_rust  # noqa: E402

JEU = ICI.parent / 'tests' / 'reference-rust' / 'oracle-effets'
CLAIR_MAX = 4096


def forme(v):
    """Forme comparable (voir plus haut) : octets longs remplacés par leur somme, tuples en listes."""
    if isinstance(v, (bytes, bytearray)):
        b = bytes(v)
        if len(b) <= CLAIR_MAX:
            return b
        return b'<sha256 %s, %d octets>' % (hashlib.sha256(b).hexdigest().encode(), len(b))
    if isinstance(v, dict):
        return {str(k): forme(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [forme(x) for x in v]
    return v


def taille(b):
    """Taille des octets d'origine d'une forme (octets, ou somme qui la porte)."""
    m = re.fullmatch(rb'<sha256 [0-9a-f]{64}, (\d+) octets>', b)
    return int(m.group(1)) if m else len(b)


def _ecrire(v):
    if isinstance(v, bytes):
        return {'b64': base64.b64encode(v).decode()}
    if isinstance(v, dict):
        return {'d': {k: _ecrire(x) for k, x in v.items()}}
    if isinstance(v, list):
        return [_ecrire(x) for x in v]
    return v


def _lire(v):
    if isinstance(v, dict):
        if 'b64' in v:
            return base64.b64decode(v['b64'])
        return {k: _lire(x) for k, x in v['d'].items()}
    if isinstance(v, list):
        return [_lire(x) for x in v]
    return v


def cle_de(*parts):
    """Clé stable d'un cas : rang lisible, puis somme de tout ce qui le définit."""
    brut = json.dumps(_ecrire(forme(list(parts))), sort_keys=True, ensure_ascii=False)
    return hashlib.sha256(brut.encode('utf-8')).hexdigest()[:24]


def empreinte_dossier(d):
    """Somme d'un dossier d'entrée (noms et octets), pour la clé d'un cas."""
    h = hashlib.sha256()
    d = Path(d)
    for p in sorted(d.rglob('*')):
        h.update(str(p.relative_to(d)).encode('utf-8', 'surrogateescape') + b'\0')
        if p.is_file() and not p.is_symlink():
            h.update(hashlib.sha256(p.read_bytes()).digest())
    return h.hexdigest()


def sans_racine(v, racine):
    """Dossier temporaire du passage remplacé par « <racine> » (textes et octets, récursif)."""
    r = str(racine)
    if isinstance(v, str):
        return v.replace(r, '<racine>')
    if isinstance(v, (bytes, bytearray)):
        return bytes(v).replace(r.encode(), b'<racine>')
    if isinstance(v, dict):
        return {sans_racine(k, racine): sans_racine(x, racine) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [sans_racine(x, racine) for x in v]
    return v


def cle_cas(n, args, env, racine, *autres):
    """Clé d'un lancement : rang, arguments et environnement propres au cas (écarts à celui du
    pilote) sans le dossier du passage, contenu des fichiers cités, puis `autres`."""
    env_cas = {k: v for k, v in sorted((env or {}).items()) if os.environ.get(k) != v}
    entrees = []
    for a in args:
        try:
            f = Path(a)
            entrees.append(f.read_bytes() if f.is_absolute() and f.is_file() else None)
        except (OSError, ValueError):
            entrees.append(None)
    return cle_de(n, sans_racine(list(args), racine), sans_racine(env_cas, racine), entrees,
                  sans_racine(list(autres), racine))


def migrer_c(url, hubctl=None):
    """Schéma du hub posé sur une base par le C (`mh-hubctl migrate`, migrations du dépôt) : au rejeu
    sans le Rust, la base du programme C ne peut plus être migrée par l'oracle (`ginan_migrer`,
    db::migrate du Rust). Même schéma que le Rust : la base modèle du banc est migrée ainsi depuis
    l'étape 4 (docs/hub-c/sortie-du-rust.md)."""
    import subprocess
    import donnees_hub
    hubctl = Path(hubctl or ICI.parent / 'build' / 'mh-hubctl-san')
    if not hubctl.exists():
        raise SystemExit(f'{hubctl} absent (make {hubctl.relative_to(ICI.parent)}) : base du C non migrée')
    env = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'DATABASE_URL': url, 'JWT_SECRET': 'x' * 40,
           'MAPI_PASSWORD': 'essai', 'MH_MIGRATIONS_DIR': str(donnees_hub.migrations()), 'MH_LOG': 'error',
           'ASAN_OPTIONS': 'detect_leaks=1'}
    r = subprocess.run([str(hubctl), 'migrate'], env=env, capture_output=True, timeout=600)
    if r.returncode != 0:
        raise SystemExit(f'mh-hubctl migrate en échec ({r.returncode}) : {r.stderr.decode(errors="replace")[-1500:]}')


def sans_valeurs(v, remplacements):
    """`remplacements` {valeur: nom} : chaque valeur propre au passage (adresse de la base jetable,
    port d'un faux serveur) remplacée par « <nom> », dans les textes et les octets (récursif)."""
    if isinstance(v, str):
        for x, n in remplacements.items():
            v = v.replace(x, f'<{n}>')
        return v
    if isinstance(v, (bytes, bytearray)):
        v = bytes(v)
        for x, n in remplacements.items():
            v = v.replace(x.encode(), f'<{n}>'.encode())
        return v
    if isinstance(v, dict):
        return {sans_valeurs(k, remplacements): sans_valeurs(x, remplacements) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [sans_valeurs(x, remplacements) for x in v]
    return v


class AbsentDuGel(Exception):
    pass


class ProgFige:
    """Programme Rust à lignes (une commande, une réponse : `compare_ginan.Prog`) vu à travers le
    gel. `ask(ligne, effets, contexte)` : réponse du Rust et, si `effets` est donné, ce qu'il a
    écrit (`effets()`, calculé juste après la réponse), relevés à l'enregistrement, relus au
    rejeu (prog None : le Rust n'est pas lancé). La ligne « commande hex(JSON) » entre dans la clé
    décodée, sans le dossier du passage ; `contexte` (ce que servent les faux serveurs) aussi. Le
    dossier du passage est remis à sa place dans la réponse rendue."""

    def __init__(self, gel, prog, racine):
        self.gel, self.prog, self.racine, self.n = gel, prog, str(racine), 0

    def ask(self, ligne, effets=None, contexte=None):
        self.n += 1
        cmd, _, hx = ligne.partition(' ')
        try:
            corps = bytes.fromhex(hx)
        except ValueError:
            corps = hx.encode('utf-8', 'surrogateescape')

        def rust():
            r = self.prog.ask(ligne)
            return sans_racine([r, effets() if effets else None], self.racine)
        if self.gel is None:
            r, e = forme(rust())
        else:
            cle = cle_de('ask', self.n, cmd, sans_racine(corps, self.racine), sans_racine(contexte, self.racine))
            r, e = self.gel.rust(cle, rust)
        r = r.replace('<racine>', self.racine)
        return (r, e) if effets else r

    def close(self):
        return self.prog.close() if self.prog else 0


class Gel:
    """Relevés du Rust d'une cible. `rust(cle, calcul)` : à l'enregistrement, calcule (côté Rust)
    et garde ; au rejeu, relit (sans rien lancer). `fin()` : écrit le gel ou contrôle que tout a
    été rejoué ; rend la liste des défauts."""

    def __init__(self, cible, jeu=None):
        self.cible = cible
        self.jeu = Path(jeu or os.environ.get('RUST_FIGE_JEU') or JEU)
        self.enregistrer = os.environ.get('RUST_FIGE_ENREGISTRER') == '1'
        self.fichier = self.jeu / f'{cible}.json.gz'
        self.vus = set()
        self.verrou = threading.Lock()
        self.obs = {}
        self.ref = {}
        if not self.enregistrer:
            if not self.fichier.exists():
                raise SystemExit(f'{self.fichier} absent : relevés du Rust non figés '
                                 f'(make oracle-effets-figer, Rust présent)')
            defauts = reference_rust.verifier_jeu(self.jeu)
            if defauts:
                raise SystemExit('référence Rust figée abîmée : ' + ' ; '.join(defauts[:5]))
            self.ref = json.loads(gzip.decompress(self.fichier.read_bytes()).decode('utf-8'))['releves']
            # Le gel doit avoir été fait sur le même jeu de cas (graine, nombres de cas).

    @property
    def mode(self):
        return 'enregistrement' if self.enregistrer else 'rejeu'

    def rust(self, cle, calcul):
        """Relevé du Rust sous la forme comparée : calculé et gardé (enregistrement), ou relu."""
        with self.verrou:
            if cle in self.vus:
                raise SystemExit(f'{self.cible} : clé {cle} relevée deux fois (cas en double)')
            self.vus.add(cle)
        if self.enregistrer:
            v = forme(calcul())
            with self.verrou:
                self.obs[cle] = _ecrire(v)
            return v
        if cle not in self.ref:
            raise AbsentDuGel(f'{self.cible} : cas {cle} absent du gel (cas changé depuis le gel ?)')
        return _lire(self.ref[cle])

    def fin(self):
        if self.enregistrer:
            self.jeu.mkdir(parents=True, exist_ok=True)
            corps = json.dumps({'cible': self.cible, 'releves': self.obs}, ensure_ascii=False, sort_keys=True,
                               indent=0) + '\n'
            self.fichier.write_bytes(gzip.compress(corps.encode('utf-8'), compresslevel=9, mtime=0))
            print(f'{self.cible} : {len(self.obs)} relevés du Rust figés dans {self.fichier}')
            return []
        reste = sorted(set(self.ref) - self.vus)
        print(f'{self.cible} : {len(self.vus)} relevés du Rust rejoués depuis le gel ({self.fichier.name})')
        return [f'{self.cible} : {len(reste)} cas du gel jamais rejoués (premier : {reste[0]})'] if reste else []
