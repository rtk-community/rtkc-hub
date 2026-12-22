#!/usr/bin/env -S python3 -I
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Oracle GNSS figé : enregistre les échanges avec le vrai oracle Rust, puis les rejoue sans lui.

Sortie du Rust du hub, étape 4 (docs/hub-c/sortie-du-rust.md). Posé à la place de l'oracle par
le Makefile (ORACLE_GNSS=tools/oracle_fige.py), jamais lancé à la main :

    ORACLE_FIGE=DOSSIER ORACLE_FIGE_VRAI=…/hub-gnss-oracle   enregistre (le Rust présent)
    ORACLE_FIGE=DOSSIER                                       rejoue (sans le Rust)
    ORACLE_FIGE_NOM=hub-transform-oracle                      nom de l'oracle (défaut hub-gnss-oracle)
    ORACLE_FIGE_EMPREINTES=1 (avec ORACLE_FIGE_VRAI)          lignes reçues gardées par leur empreinte
                                                              SHA-256 (gros échanges : réponses
                                                              entières, entrées reconnues pareil)

Un appel = une session : arguments, puis lignes reçues sur l'entrée standard, chacune suivie de ce
que l'oracle a écrit avant la ligne suivante, puis la fin (sortie restante, erreurs, code). Les
chemins d'un dossier temporaire (/tmp, /var/tmp, $TMPDIR), en clair ou dans un mot hexadécimal,
sont remplacés par <tmp0>, <tmp1>… dans l'ordre d'apparition, et suivis de l'empreinte SHA-256 du
fichier quand il existe déjà : un fichier d'entrée changé ne retrouve pas son enregistrement. Ce
que l'oracle écrit dans le dossier d'un chemin cité (le dossier parent, récursif) avant de répondre
est enregistré et réécrit au rejeu.

Rejeu : chaque ligne doit être celle de l'enregistrement, au même rang ; sinon l'oracle figé
répond « oracle-fige: absent » sur sa sortie d'erreur et s'arrête (code 97) : la comparaison
échoue, jamais de réussite muette. Le jeu (dossier parent de ORACLE_FIGE) porte un LISEZ-MOI signé
(tools/reference_rust.py), revérifié à chaque appel : abîmé, l'oracle figé s'arrête (code 96).
"""
import base64
import glob
import gzip
import hashlib
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

ABSENT = 97
ABIMEE = 96
RACINES = sorted({os.path.realpath(p) for p in ['/tmp', '/var/tmp', tempfile.gettempdir()]}, key=len, reverse=True)
CHEMIN = re.compile('(?P<racine>(?:' + '|'.join(re.escape(r) for r in RACINES) + r')/[A-Za-z0-9_.+-]+)'
                    r'(?P<reste>[^\s"\',;:]*)')
HEX = re.compile(r'^(?:[0-9a-f]{2})+$')


def b2s(b):
    return b.decode('latin-1')


def s2b(s):
    return s.encode('latin-1')


class Chemins:
    """Racines temporaires d'une session, dans l'ordre d'apparition (<tmpN>)."""

    def __init__(self):
        self.racines = []

    def _tag(self, racine):
        if racine not in self.racines:
            self.racines.append(racine)
        return f'<tmp{self.racines.index(racine)}>'

    def _texte(self, t, cites, empreinte):
        def sub(m):
            p = m.group(0)
            cites.append(p)
            h = ''
            if empreinte and os.path.isfile(p):
                h = '#' + hashlib.sha256(Path(p).read_bytes()).hexdigest()[:16]
            return self._tag(m.group('racine')) + m.group('reste') + h
        return CHEMIN.sub(sub, t)

    def normaliser(self, ligne, empreinte=True):
        """Ligne (str latin-1) → (ligne normalisée, chemins cités)."""
        cites = []
        mots = []
        for mot in ligne.split(' '):
            if len(mot) >= 16 and HEX.match(mot):
                try:
                    d = bytes.fromhex(mot).decode()
                except UnicodeDecodeError:
                    mots.append(mot)
                    continue
                n = self._texte(d, cites, empreinte)
                if n == d:
                    mots.append(mot)
                elif ' ' in n or '%' in n:
                    # Texte décodé avec des espaces (« chemin : message ») : « hxe: », espaces et %
                    # échappés, pour rester un seul mot au rejeu.
                    mots.append('hxe:' + n.replace('%', '%25').replace(' ', '%20'))
                else:
                    mots.append('hx:' + n)
            else:
                mots.append(self._texte(mot, cites, empreinte))
        return ' '.join(mots), cites

    def retablir(self, t):
        """Inverse de normaliser (sans les empreintes, qui ne sont jamais dans une réponse)."""
        def rac(m):
            k = int(m.group(1))
            return self.racines[k] if k < len(self.racines) else m.group(0)
        mots = []
        for mot in t.split(' '):
            if mot.startswith('hxe:'):
                x = re.sub(r'<tmp(\d+)>', rac, mot[4:]).replace('%20', ' ').replace('%25', '%')
                mots.append(x.encode().hex())
            elif mot.startswith('hx:'):
                mots.append(re.sub(r'<tmp(\d+)>', rac, mot[3:]).encode().hex())
            else:
                mots.append(re.sub(r'<tmp(\d+)>', rac, mot))
        return ' '.join(mots)


def etat(dossiers):
    r = {}
    for d in dossiers:
        for racine, ds, fs in os.walk(d):
            for n in ds + fs:
                p = os.path.join(racine, n)
                st = os.lstat(p)
                if stat.S_ISLNK(st.st_mode):
                    r[p] = ('l', os.readlink(p), 0)
                elif stat.S_ISDIR(st.st_mode):
                    r[p] = ('d', '', stat.S_IMODE(st.st_mode))
                else:
                    r[p] = ('f', b2s(Path(p).read_bytes()), stat.S_IMODE(st.st_mode))
    return r


def dossiers_de(cites):
    """Dossier parent de chaque chemin cité (un dossier cité qui est lui-même une racine
    temporaire, /tmp/xyz, est surveillé tel quel : jamais /tmp entier)."""
    out = set()
    for p in cites:
        parent = os.path.dirname(p)
        d = parent if CHEMIN.fullmatch(parent) else p
        if os.path.isdir(d):
            out.add(d)
    return sorted(out)


def difference(avant, apres, ch):
    eff = []
    for p in sorted(set(avant) | set(apres)):
        if avant.get(p) != apres.get(p):
            n, _ = ch.normaliser(p, empreinte=False)
            eff.append([n] + (list(apres[p]) if p in apres else ['-', '', 0]))
    return eff


def retirer(p):
    if os.path.islink(p) or (os.path.lexists(p) and not os.path.isdir(p)):
        os.unlink(p)
    elif os.path.isdir(p):
        shutil.rmtree(p)


def appliquer(eff, ch):
    """Réécrit l'état enregistré : chaque entrée remplacée telle quelle (un lien n'est jamais suivi)."""
    for p, nature, contenu, mode in sorted(eff, key=lambda e: (e[1] == '-', e[0])):
        p = ch.retablir(p)
        if nature == '-':
            retirer(p)
        elif nature == 'd':
            if os.path.lexists(p) and (os.path.islink(p) or not os.path.isdir(p)):
                retirer(p)
            os.makedirs(p, exist_ok=True)
            os.chmod(p, mode)
        elif nature == 'l':
            retirer(p)
            os.symlink(contenu, p)
        else:
            retirer(p)
            Path(p).write_bytes(s2b(contenu))
            os.chmod(p, mode)


def empreinte(n):
    return 'sha256:' + hashlib.sha256(n.encode('utf-8', 'surrogateescape')).hexdigest()


def cle(argv0, args):
    return hashlib.sha256(json.dumps([argv0, args]).encode()).hexdigest()[:20]


def enregistrer(dossier, vrai, argv0, args):
    ch = Chemins()
    nargs = [ch.normaliser(a)[0] for a in args]
    cites_args = [c for a in args for c in ch.normaliser(a, empreinte=False)[1]]
    surveilles = dossiers_de(cites_args)
    avant_args = etat(surveilles)
    p = subprocess.Popen([argv0] + args, executable=vrai, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE)
    segments = [['', '', []]]  # [ligne normalisée, sortie, effets]
    verrou = threading.Lock()
    courant = {'dossiers': [], 'avant': {}}
    erreurs = []

    def lire_sortie():
        for ligne in iter(p.stdout.readline, b''):
            with verrou:
                if courant['dossiers']:
                    apres = etat(courant['dossiers'])
                    segments[-1][2] += difference(courant['avant'], apres, ch)
                    courant['avant'] = apres
                segments[-1][1] += normaliser_ligne(ch, b2s(ligne), False)[0]
                sys.stdout.buffer.write(ligne)
                sys.stdout.buffer.flush()

    def lire_erreurs():
        erreurs.append(p.stderr.read())

    t1 = threading.Thread(target=lire_sortie)
    t2 = threading.Thread(target=lire_erreurs)
    t1.start()
    t2.start()
    for ligne in iter(sys.stdin.buffer.readline, b''):
        with verrou:
            n, cites = normaliser_ligne(ch, b2s(ligne), True)
            segments.append([n, '', []])
            courant['dossiers'] = dossiers_de(cites)
            courant['avant'] = etat(courant['dossiers'])
        try:
            p.stdin.write(ligne)
            p.stdin.flush()
        except BrokenPipeError:
            break
    try:
        p.stdin.close()
    except BrokenPipeError:
        pass
    t1.join()
    t2.join()
    code = p.wait()
    fin = difference(avant_args, etat(surveilles), ch)
    sys.stderr.buffer.write(erreurs[0])
    s = {'argv0': argv0, 'args': nargs, 'segments': segments, 'fin': fin,
         'erreurs': base64.b64encode(erreurs[0]).decode(), 'code': code}
    if os.environ.get('ORACLE_FIGE_EMPREINTES'):
        # Ligne reçue remplacée par son empreinte (la réponse reste entière) : même reconnaissance
        # au rejeu, sans garder les entrées, qu'on régénère à l'identique.
        s['entrees'] = 'sha256'
        for seg in segments[1:]:
            seg[0] = empreinte(seg[0])
    k = cle(argv0, nargs)
    os.makedirs(dossier, exist_ok=True)
    corps = gzip.compress(json.dumps(s, ensure_ascii=False, sort_keys=True).encode(), mtime=0)
    nom = f'{k}-{hashlib.sha256(corps).hexdigest()[:12]}.json.gz'
    Path(dossier, nom).write_bytes(corps)
    return code


def absent(motif):
    sys.stderr.write(f'oracle-fige: absent ({motif}) : enregistrement à refaire avec le Rust\n')
    sys.stderr.flush()
    return ABSENT


def rejouer(dossier, argv0, args):
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import reference_rust
    try:
        defauts = reference_rust.verifier_jeu(Path(dossier).parent)
    except SystemExit as e:
        defauts = [str(e)]
    if defauts:
        sys.stderr.write('oracle-fige: référence Rust figée abîmée : ' + ' ; '.join(defauts)[:600] + '\n')
        return ABIMEE
    ch = Chemins()
    nargs = [ch.normaliser(a)[0] for a in args]
    k = cle(argv0, nargs)
    candidats = []
    for f in sorted(glob.glob(os.path.join(dossier, k + '-*.json.gz'))):
        candidats.append(json.loads(gzip.decompress(Path(f).read_bytes())))
    candidats = [c for c in candidats if c['argv0'] == argv0 and c['args'] == nargs]
    if not candidats:
        return absent('arguments jamais enregistrés : ' + ' '.join(nargs)[:200])

    def ecrire(t):
        sys.stdout.buffer.write(s2b(retablir_lignes(ch, t)))
        sys.stdout.buffer.flush()

    for c in candidats:
        c['_i'] = 0
    appliquer(candidats[0]['segments'][0][2], ch)
    ecrire(candidats[0]['segments'][0][1])
    rang = 0
    for ligne in iter(sys.stdin.buffer.readline, b''):
        rang += 1
        n, _ = normaliser_ligne(ch, b2s(ligne), True)
        candidats = [c for c in candidats if rang < len(c['segments'])
                     and c['segments'][rang][0] == (empreinte(n) if c.get('entrees') == 'sha256' else n)]
        if not candidats:
            return absent(f'ligne {rang} jamais enregistrée : {n[:200]}')
        seg = candidats[0]['segments'][rang]
        appliquer(seg[2], ch)
        ecrire(seg[1])
    candidats = [c for c in candidats if len(c['segments']) == rang + 1]
    if not candidats:
        return absent(f'session plus courte que l\'enregistrement ({rang} lignes)')
    c = candidats[0]
    appliquer(c['fin'], ch)
    sys.stderr.buffer.write(base64.b64decode(c['erreurs']))
    return c['code']


def normaliser_ligne(ch, t, empreinte):
    """Une ligne, fin de ligne à part (un mot hexadécimal en fin de ligne reste reconnu)."""
    corps = t[:-1] if t.endswith('\n') else t
    n, cites = ch.normaliser(corps, empreinte)
    return n + t[len(corps):], cites


def retablir_lignes(ch, t):
    return ''.join(ch.retablir(x) for x in re.split(r'(\n)', t))


def main():
    dossier = os.environ.get('ORACLE_FIGE')
    if not dossier:
        sys.stderr.write('oracle_fige : ORACLE_FIGE (dossier des enregistrements) manquant\n')
        return 2
    argv0 = os.path.basename(sys.argv[0])
    if argv0 == 'oracle_fige.py':
        # ORACLE_FIGE_NOM : nom de l'oracle enregistré (défaut, celui des premiers gels).
        argv0 = os.environ.get('ORACLE_FIGE_NOM') or 'hub-gnss-oracle'
    vrai = os.environ.get('ORACLE_FIGE_VRAI')
    if vrai:
        return enregistrer(dossier, vrai, argv0, sys.argv[1:])
    return rejouer(dossier, argv0, sys.argv[1:])


if __name__ == '__main__':
    sys.exit(main())
