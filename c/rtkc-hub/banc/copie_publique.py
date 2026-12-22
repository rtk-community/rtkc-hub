# SPDX-License-Identifier: AGPL-3.0-or-later
"""Copie publique de la référence figée du banc (banc/copie_publique.json).

La référence figée du hub Rust (tests/reference-rust/banc) a été relevée dans le dépôt de travail,
sous l'ancien nom du hub, puis publiée : la publication a remplacé l'ancien nom (et quelques mots)
dans les textes en clair des relevés, mais pas ce qui en dérive sans le contenir en clair. Le hub
C de la copie publique porte le nouveau nom. Ce module rend comparables ces relevés-là, chacun par
une règle déclarée dans copie_publique.json, appliquée seulement au rejeu contre la référence figée
(banc.py rejouer), dite à chaque fois, jamais en silence :

  - courriels : en-têtes From et Subject codés en RFC 2047 (base64) avec l'ancien nom, et longueurs
    des lignes du corps codé (quoted-printable) calculées sur le texte à l'ancien nom. La règle
    recode la référence avec le nouveau nom, par un codage refait ici à l'identique de lettre
    (email-encoding 0.4.4, quoted_printable 0.5.2, comme src/mail.c) ; avant de s'en servir, elle
    vérifie qu'il redonne octet pour octet les en-têtes et les longueurs de la référence sous
    l'ancien nom. Sinon, rien n'est changé (l'écart reste) ;
  - source.auth : sel des empreintes SHA-512 crypt dérivé d'un préfixe qui porte le nom technique
    (src/castercfg.c) ; la règle vérifie chaque sel, de chaque côté, avec le préfixe de son côté,
    puis le remplace par « <sel dérivé> ». Un sel faux d'un côté reste un écart ;
  - manuel (/aide, /help, /manuel) : le texte du manuel a changé à la publication (docs/manuel) ;
    sommaire et texte (contenu de <nav> et de <main>) mis de côté des deux côtés, le reste de la
    page comparé octet pour octet ;
  - context_chars des demandes à l'IA : longueur du contexte avant la publication, dont le texte
    figé a été réécrit (le texte lui-même reste comparé dans les appels au fournisseur d'IA).

L'ancien nom n'est écrit qu'en base64, comme dans la référence elle-même.
"""
import base64
import hashlib
import json
import re
from pathlib import Path

ICI = Path(__file__).resolve().parent
FICHIER = ICI / 'copie_publique.json'
MAX_LIGNE = 76


def charger(f=FICHIER):
    return json.loads(Path(f).read_text(encoding='utf-8')) if Path(f).exists() else {}


def b64(s):
    return base64.b64decode(s).decode('utf-8')


# ----------------------------------------------------------------------------- quoted-printable

def _qp_needs(c):
    return c == 0x3d or not (c == 0x09 or 0x20 <= c <= 0x7e)


def qp_encode(data):
    """quoted_printable::encode (mode texte, lignes de 76), comme qp_encode de src/mail.c."""
    r = bytearray()
    st = {'on': 0, 'backup': 0}

    def append(t):
        if st['on'] + len(t) > MAX_LIGNE:
            if st['on'] == MAX_LIGNE:
                st['on'] = len(r) - st['backup']
                r[st['backup']:st['backup']] = b'=\r\n'
            else:
                r.extend(b'=\r\n')
                st['on'] = 0
        r.extend(t)
        st['on'] += len(t)
        st['backup'] = len(r) - len(t)

    def trailing():
        if r and r[-1] in (0x20, 0x09):
            last = r[-1]
            st['on'] -= 1
            del r[-1]
            append(b'=20' if last == 0x20 else b'=09')

    was_cr = False
    i, n = 0, len(data)
    while i < n:
        byte = data[i]
        if was_cr:
            if byte == 0x0a:
                trailing()
                r.extend(b'\r\n')
                st['on'] = 0
                was_cr = False
                i += 1
                continue
            append(b'=0D')
        if byte == 0x0d:
            was_cr = True
            i += 1
            continue
        was_cr = False
        if MAX_LIGNE - st['on'] >= 3 and not _qp_needs(byte):
            run, max_run = 1, MAX_LIGNE - st['on'] - 2
            r.append(byte)
            while i + 1 < n and run < max_run and not _qp_needs(data[i + 1]):
                i += 1
                r.append(data[i])
                run += 1
            st['on'] += run
            st['backup'] = len(r)
            i += 1
            continue
        if byte == 0x3d:
            append(b'=3D')
        elif byte == 0x09 or 0x20 <= byte <= 0x7e:
            append(bytes([byte]))
        else:
            append(b'=%02X' % byte)
        i += 1
    if was_cr:
        append(b'=0D')
    else:
        trailing()
    return bytes(r)


def longueurs_corps(texte):
    """Longueurs des lignes du corps codé en quoted-printable (« lignes » du banc) pour `texte`
    (corps décodé, fins de ligne CRLF, tel que le banc le relève)."""
    return [len(x) for x in qp_encode(texte.encode('utf-8')).split(b'\r\n')]


# ----------------------------------------------------------------------------- en-têtes (lettre)

class _Ecrivain:
    """EmailWriter d'email-encoding 0.4.4 (src/mail.c, ew_*)."""

    def __init__(self, line_len):
        self.out = bytearray()
        self.line_len, self.spaces = line_len, 0
        self.can_nl, self.lws = False, line_len == 0

    @staticmethod
    def _ws(s):
        return all(c in b' \t' for c in s)

    def _wrote(self, ws):
        if not ws:
            self.lws = False
        if not self.lws:
            self.can_nl = True

    def write_spaces(self):
        while self.spaces > 0:
            self.out += b' '
            self.line_len += 1
            self.spaces -= 1

    def new_line(self):
        self.out += b'\r\n'
        self.line_len = 0
        self.can_nl = False
        self.lws = True

    def write_str(self, s):
        self.write_spaces()
        k = len(s.rstrip(b' '))
        self.spaces += len(s) - k
        if k:
            self.out += s[:k]
            self.line_len += k
            self._wrote(self._ws(s[:k]))

    def write_char(self, c):
        if c == b' ':
            self.spaces += 1
        else:
            self.write_spaces()
            self._wrote(c == b'\t')
            self.out += c
            self.line_len += len(c)

    def fold_str(self, s):
        while s:
            if s[:1] == b' ':
                self.spaces += 1
                s = s[1:]
                continue
            p = s.find(b' ')
            start = len(s) if p < 0 else p
            if self.can_nl and self.spaces >= 1 and self.line_len + self.spaces + start > MAX_LIGNE \
                    and not self._ws(s[:start]):
                self.new_line()
            self.write_str(s[:start])
            s = s[start:]

    def fold_char(self, c):
        if c == b' ':
            self.spaces += 1
        else:
            self.fold_str(c)


def _limite_car(s, i):
    return i == 0 or i >= len(s) or (s[i] & 0xc0) != 0x80


def _u8len(c):
    return 1 if c < 0x80 else 2 if c < 0xe0 else 3 if c < 0xf0 else 4


def _rfc2047(s, w):
    wrote = False
    while s:
        used = 10 + 2 + w.line_len + 2
        remaining = 0 if used >= MAX_LIGNE else MAX_LIGNE - used
        mx = min(remaining // 4 * 3, len(s))
        while not _limite_car(s, mx):
            mx -= 1
        word = mx
        if word == 0:
            if wrote or w.spaces >= 1:
                w.new_line()
                if w.spaces < 1:
                    w.spaces += 1
                continue
            word = _u8len(s[0])
        w.write_str(b'=?utf-8?b?')
        w.write_str(base64.b64encode(s[:word]))
        w.write_str(b'?=')
        s = s[word:]
        wrote = True


def _alnum(b):
    return 0x30 <= b <= 0x39 or 0x41 <= b <= 0x5a or 0x61 <= b <= 0x7a


def _quoted_string(v, w):
    st, i, n = 'plain', 0, len(v)
    while i < n:
        if not _alnum(v[i]) and v[i] not in b'-_.':
            st = 'quoted'
            break
        i += 1
    while i < n:
        if not _alnum(v[i]) and v[i] not in b' -_.':
            st = 'escaped'
            break
        i += 1
    while i < n:
        if not _alnum(v[i]) and v[i] not in b'\\" -_.':
            st = 'rfc2047'
            break
        i += 1
    if st == 'plain':
        w.write_str(v)
    elif st == 'quoted':
        w.write_char(b'"')
        w.fold_str(v)
        w.write_char(b'"')
    elif st == 'escaped':
        w.write_char(b'"')
        for k in range(n):
            c = v[k:k + 1]
            if c == b'\\':
                w.fold_str(b'\\\\')
            elif c == b'"':
                w.fold_str(b'\\"')
            else:
                w.fold_char(c)
        w.write_char(b'"')
    else:
        _rfc2047(v, w)


def _permis(c):
    return c == 0x09 or 0x20 <= c <= 0x7e


def entete_texte(nom, valeur):
    """En-tête texte (Subject) codé comme lettre : lignes sans CRLF."""
    v = valeur.encode('utf-8')
    w = _Ecrivain(len(nom) + 2)
    enc_a, enc_n, i, n = 0, 0, 0, len(v)

    def coder():
        p = enc_n
        while p > 0 and v[enc_a + p - 1] == 0x20:
            p -= 1
        _rfc2047(v[enc_a:enc_a + p], w)
        w.spaces += enc_n - p

    while i < n:
        sp = v.find(b' ', i)
        end = n if sp < 0 else sp + 1
        if all(_permis(c) for c in v[i:end]):
            if enc_n:
                coder()
                enc_n = 0
            w.fold_str(v[i:end])
        else:
            if not enc_n:
                enc_a = i
            enc_n = end - enc_a
        i = end
    if enc_n:
        coder()
    w.write_spaces()
    return (nom + ': ' + w.out.decode('utf-8')).split('\r\n')


def entete_adresse(nom, nom_affiche, adresse):
    """En-tête d'adresse (From, To) codé comme lettre : lignes sans CRLF."""
    w = _Ecrivain(len(nom) + 2)
    if nom_affiche is not None:
        _quoted_string(nom_affiche.encode('utf-8'), w)
        w.spaces += 1
        w.write_char(b'<')
    w.write_str(adresse.encode('utf-8'))
    if nom_affiche is not None:
        w.write_char(b'>')
    w.write_spaces()
    return (nom + ': ' + w.out.decode('utf-8')).split('\r\n')


# ----------------------------------------------------------------------------- lecture des en-têtes

MOT_CODE = re.compile(r'=\?utf-8\?b\?([A-Za-z0-9+/=]*)\?=')


def _decoder(t):
    """Texte d'un en-tête déplié : mots codés RFC 2047 décodés, blancs entre deux mots codés retirés."""
    morceaux = re.split(r'(=\?utf-8\?b\?[A-Za-z0-9+/=]*\?=)', t)
    out, prec_code = [], False
    for k, m in enumerate(morceaux):
        g = MOT_CODE.fullmatch(m)
        if g:
            if prec_code and out and out[-1].strip() == '':
                out.pop()
            out.append(base64.b64decode(g.group(1)).decode('utf-8'))
            prec_code = True
        elif m:
            out.append(m)
            if m.strip():
                prec_code = False
    return ''.join(out)


def entetes_groupes(lignes):
    """[(nom, [lignes])] : chaque en-tête avec ses lignes de suite."""
    out = []
    for l in lignes:
        if l[:1] in (' ', '\t') and out:
            out[-1][1].append(l)
        else:
            out.append((l.split(':', 1)[0], [l]))
    return out


def lire_adresse(lignes):
    """(nom affiché ou None, adresse) d'un en-tête d'adresse à une seule boîte."""
    t = ''.join(lignes).split(':', 1)[1].strip()
    m = re.fullmatch(r'(.*?)\s*<([^<>]*)>', t)
    if not m:
        return None, t
    n = m.group(1)
    if n.startswith('"') and n.endswith('"'):
        n = re.sub(r'\\(.)', r'\1', n[1:-1])
    else:
        n = _decoder(n)
    return n, m.group(2)


def lire_texte(lignes):
    return _decoder(''.join(lignes).split(':', 1)[1][1:])


# ----------------------------------------------------------------------------- règles

def lignes_recodees(corps, lignes, ancien, nouveau, masques):
    """Longueurs des lignes du corps codé de la référence, recalculées avec le nouveau nom, ou
    (None, raison). Le quoted-printable repart de zéro à chaque fin de ligne : chaque ligne du texte
    donne ses propres lignes codées. Une ligne qui porte une valeur masquée par le banc (`masques` :
    textes de remplacement des courriel_masques du scénario) ne peut pas être recodée ; il en faut
    au plus une, elle garde les longueurs de la référence. Chaque autre ligne doit redonner, sous
    l'ancien nom, exactement les longueurs de la référence ; celles qui portent le nouveau nom sont
    alors recalculées avec lui."""
    src = corps.split('\r\n')
    nb, inconnues = [], []
    for i, s in enumerate(src):
        if any(x and x in s for x in masques):
            nb.append(None)
            inconnues.append(i)
        else:
            nb.append(len(longueurs_corps(s.replace(nouveau, ancien))))
    if len(inconnues) > 1:
        return None, 'plusieurs lignes masquées'
    if inconnues:
        reste = len(lignes) - sum(x for x in nb if x is not None)
        if reste < 1:
            return None, 'longueurs incompatibles avec le texte'
        nb[inconnues[0]] = reste
    if sum(nb) != len(lignes):
        return None, 'nombre de lignes codées différent de la référence sous l\'ancien nom'
    out, k = [], 0
    for i, s in enumerate(src):
        groupe = lignes[k:k + nb[i]]
        k += nb[i]
        if i in inconnues:
            if nouveau in s:
                return None, 'nom sur une ligne masquée'
            out += groupe
            continue
        if longueurs_corps(s.replace(nouveau, ancien)) != groupe:
            return None, 'longueurs des lignes différentes de la référence sous l\'ancien nom'
        out += longueurs_corps(s) if nouveau in s else groupe
    return out, None


def courriel_reference(m, regle, masques=()):
    """Message de la référence (forme du banc) recodé avec le nouveau nom, ou (None, raison).
    Le recodage ne sert que s'il redonne d'abord la référence telle quelle sous l'ancien nom."""
    ancien, nouveau = b64(regle['ancien_b64']), regle['nouveau']
    if not isinstance(m, dict) or not isinstance(m.get('entetes'), list):
        return None, 'message illisible'
    neuf = []
    touche = False
    for nom, ls in entetes_groupes(m['entetes']):
        if nom in ('From', 'Subject'):
            if nom == 'From':
                aff, adr = lire_adresse(ls)
                if entete_adresse(nom, aff, adr) != ls:
                    return None, f'{nom} : recodage différent de la référence'
                if aff is not None and ancien in aff:
                    ls = entete_adresse(nom, aff.replace(ancien, nouveau), adr)
                    touche = True
            else:
                t = lire_texte(ls)
                if entete_texte(nom, t) != ls:
                    return None, f'{nom} : recodage différent de la référence'
                if ancien in t:
                    ls = entete_texte(nom, t.replace(ancien, nouveau))
                    touche = True
        neuf += ls
    lignes = m.get('lignes')
    corps = m.get('corps')
    qp = any(h == 'Content-Transfer-Encoding: quoted-printable' for h in m['entetes'])
    if qp and isinstance(corps, str) and isinstance(lignes, list) and nouveau in corps:
        lignes, raison = lignes_recodees(corps, lignes, ancien, nouveau, masques)
        if lignes is None:
            return None, f'corps : {raison}'
        touche = True
    if not touche:
        return m, None
    return dict(m, entetes=neuf, lignes=lignes), None


def courriels(ref, regles_, masques=()):
    """Référence des courriels recodée (liste) et lignes à dire."""
    regle = (regles_ or {}).get('courriels')
    if not regle or not isinstance(ref, list):
        return ref, []
    out, dits = [], []
    for k, m in enumerate(ref):
        n, raison = courriel_reference(m, regle, masques)
        if n is None:
            dits.append(f'courriel {k + 1} de la référence laissé tel quel ({raison}) : l\'écart reste')
            out.append(m)
        else:
            if n is not m:
                dits.append(f'courriel {k + 1} de la référence : nouveau nom à la place de l\'ancien '
                            '(From, Subject recodés, lignes du corps recalculées ; aller-retour vérifié)')
            out.append(n)
    return out, dits


def sel(prefixe, cle, utilisateur):
    """Sel des empreintes de source.auth (src/castercfg.c) : SHA-256(préfixe ‖ 0 ‖ clé ‖ 0 ‖ utilisateur)."""
    alpha = './0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz'
    d = hashlib.sha256(prefixe.encode() + b'\0' + cle.encode() + b'\0' + utilisateur.encode()).digest()
    return ''.join(alpha[b & 63] for b in d[:16])


_B64 = './0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz'


def crypt_sha512(mdp, sel_, tours=5000):
    """SHA-512 crypt (« $6$sel$… », algorithme de U. Drepper, comme mh_sha512_crypt de src/castercfg.c)."""
    p, s = mdp.encode(), sel_.encode()[:16]
    h = hashlib.sha512
    b = h(p + s + p).digest()
    a = h()
    a.update(p + s)
    a.update((b * (len(p) // 64 + 1))[:len(p)])
    i = len(p)
    while i:
        a.update(b if i & 1 else p)
        i >>= 1
    a = a.digest()
    dp = h(p * len(p)).digest()
    pp = (dp * (len(p) // 64 + 1))[:len(p)]
    ds = h(s * (16 + a[0])).digest()
    ss = (ds * (len(s) // 64 + 1))[:len(s)]
    c = a
    for r in range(tours):
        x = h()
        x.update(pp if r & 1 else c)
        if r % 3:
            x.update(ss)
        if r % 7:
            x.update(pp)
        x.update(c if r & 1 else pp)
        c = x.digest()
    ordre = [(0, 21, 42), (22, 43, 1), (44, 2, 23), (3, 24, 45), (25, 46, 4), (47, 5, 26), (6, 27, 48),
             (28, 49, 7), (50, 8, 29), (9, 30, 51), (31, 52, 10), (53, 11, 32), (12, 33, 54), (34, 55, 13),
             (56, 14, 35), (15, 36, 57), (37, 58, 16), (59, 17, 38), (18, 39, 60), (40, 61, 19), (62, 20, 41)]
    out = []
    for x, y, z in ordre:
        v = (c[x] << 16) | (c[y] << 8) | c[z]
        for _ in range(4):
            out.append(_B64[v & 63])
            v >>= 6
    v = c[63]
    for _ in range(2):
        out.append(_B64[v & 63])
        v >>= 6
    return f'$6${sel_}$' + ''.join(out)


def candidats(scen):
    """Mots de passe possibles d'un scénario : chaque texte de son fichier, et chaque texte entre
    apostrophes dans ces textes (SQL), et chaque texte d'un corps JSON."""
    vus = []

    def ajouter(t):
        if isinstance(t, str) and t and t not in vus:
            vus.append(t)

    def parcourir(v):
        if isinstance(v, dict):
            for x in v.values():
                parcourir(x)
        elif isinstance(v, list):
            for x in v:
                parcourir(x)
        elif isinstance(v, str):
            ajouter(v)
            for m in re.findall(r"'((?:[^']|'')*)'", v):
                ajouter(m.replace("''", "'"))
            if v[:1] in '{[':
                try:
                    parcourir(json.loads(v))
                except ValueError:
                    pass
    parcourir(scen)
    return vus


def nettoyer(t):
    """castercfg::clean (src/castercfg.c, clean) : « ; », CR, LF et « : » remplacés par une espace."""
    return re.sub(r'[;\r\n:]', ' ', t)


LIGNE_AUTH = re.compile(r'([^:\n]*):([^:\n]*):\$6\$([./0-9A-Za-z]{16})\$(\S+)')


def source_auth_reference(texte, ancien, nouveau, mdps):
    """source.auth de la référence refait avec le préfixe du hub rejoué. Chaque ligne dont le sel vient
    de l'ancien préfixe prend le sel du nouveau ; son empreinte est recalculée avec le mot de passe
    retrouvé parmi `mdps` (celui qui redonne exactement l'empreinte de la référence), ou reste
    « <secret:…> » si le banc l'a déjà vérifiée et masquée. Rend (texte, lignes refaites, numéros
    des lignes laissées telles quelles : rien du fichier ne passe dans le journal)."""
    if not isinstance(texte, str):
        return texte, 0, []
    n, laissees, out = 0, [], []
    for num, l in enumerate(texte.split('\n'), 1):
        m = LIGNE_AUTH.fullmatch(l)
        if m and sel(ancien, m.group(1), m.group(2)) == m.group(3):
            sel_n = sel(nouveau, m.group(1), m.group(2))
            if m.group(4).startswith('<secret:'):
                l = f'{m.group(1)}:{m.group(2)}:$6${sel_n}${m.group(4)}'
                n += 1
            else:
                mdp = next((x for x in map(nettoyer, mdps)
                            if crypt_sha512(x, m.group(3)) == f'$6${m.group(3)}${m.group(4)}'), None)
                if mdp is None:
                    laissees.append(num)
                else:
                    l = f'{m.group(1)}:{m.group(2)}:' + crypt_sha512(mdp, sel_n)
                    n += 1
        out.append(l)
    return '\n'.join(out), n, laissees


def fichiers_caster(ref, regles_, scen, tires=()):
    """Fichiers du caster de la référence, source.auth refait avec le préfixe du hub rejoué ; lignes
    à dire. Le relevé du hub rejoué n'est pas touché. `tires` : mots de passe tirés par le hub rejoué
    (colonnes masquées du scénario) : essayés aussi ; s'ils redonnent l'empreinte de la référence, le
    hub rejoué a tiré le même mot de passe que le Rust."""
    regle = (regles_ or {}).get('source_auth')
    if not regle or not isinstance(ref, dict) or not isinstance(ref.get('source.auth'), str):
        return ref, []
    txt, n, laissees = source_auth_reference(ref['source.auth'], b64(regle['prefixe_reference_b64']),
                                             regle['prefixe_c'], candidats(scen) + list(tires))
    dits = []
    if n:
        dits.append(f'source.auth de la référence : {n} ligne(s) refaite(s) avec le sel du préfixe du hub rejoué '
                    '(sel de la référence et mot de passe vérifiés)')
    for x in laissees:
        dits.append(f'source.auth de la référence : mot de passe de la ligne {x} introuvable, ligne laissée telle quelle')
    return dict(ref, **{'source.auth': txt}), dits


MANUEL_CACHE = '<contenu du manuel : texte changé à la publication, non comparé dans la copie publique>'


def manuel(corps):
    """Page du manuel : contenus de <nav> et de <main> remplacés par MANUEL_CACHE ; None si la page
    n'a pas exactement un <nav>…</nav> suivi d'un <main>…</main>."""
    if not isinstance(corps, str):
        return None
    m = re.fullmatch(r'(?s)(.*?<nav>)(.*?)(</nav>.*?<main>)(.*)(</main>.*)', corps)
    if not m or corps.count('<main>') != 1 or corps.count('<nav>') != 1:
        return None
    return m.group(1) + MANUEL_CACHE + m.group(3) + MANUEL_CACHE + m.group(5)


def requete_manuel(regles_, scenario, nom_req):
    regle = (regles_ or {}).get('manuel')
    return bool(regle) and nom_req in regle.get('scenarios', {}).get(scenario, ())


def champs_non_compares(regles_, scenario):
    """[(table ou None, champ)] des nombres dérivés d'un texte réécrit à la publication."""
    regle = (regles_ or {}).get('longueurs_texte')
    if not regle or scenario not in regle.get('scenarios', ()):
        return []
    return [(x.get('table'), x['champ']) for x in regle['champs']]


NON_COMPARE = '<non comparé dans la copie publique : longueur d\'un texte réécrit à la publication>'


def masquer_champ(v, champ):
    """Toutes les valeurs de la clé `champ` (à toute profondeur) remplacées par NON_COMPARE ;
    rend (valeur, nombre)."""
    n = 0

    def m(x):
        nonlocal n
        if isinstance(x, dict):
            out = {}
            for k, y in x.items():
                if k == champ and isinstance(y, (int, float)) and not isinstance(y, bool):
                    out[k] = NON_COMPARE
                    n += 1
                else:
                    out[k] = m(y)
            return out
        if isinstance(x, list):
            return [m(y) for y in x]
        return x
    return m(v), n


def ordonner_egalites(texte, cle, compte):
    """Dans `texte` (JSON compact écrit comme serde_json), chaque tableau `cle` dont les objets sont
    rangés par `compte` décroissant est remis, à `compte` égal, dans l'ordre de leur texte. Chaque
    tableau doit se réécrire à l'identique dans son ordre d'origine avant d'être réordonné, sinon il
    reste tel quel. Rend (texte, nombre de tableaux réordonnés)."""
    if not isinstance(texte, str):
        return texte, 0
    motif = json.dumps(cle) + ':['
    dec = json.JSONDecoder()
    n, i = 0, 0
    while True:
        i = texte.find(motif, i)
        if i < 0:
            return texte, n
        debut = i + len(motif) - 1
        try:
            tab, fin = dec.raw_decode(texte, debut)
        except ValueError:
            i = debut
            continue

        def ecrire(t):
            return json.dumps(t, ensure_ascii=False, separators=(',', ':'))
        if not isinstance(tab, list) or ecrire(tab) != texte[debut:fin] or \
                not all(isinstance(o, dict) and isinstance(o.get(compte), int) for o in tab):
            i = fin
            continue
        comptes = [o[compte] for o in tab]
        if comptes != sorted(comptes, reverse=True):
            i = fin
            continue
        neuf = ecrire(sorted(tab, key=lambda o: (-o[compte], ecrire(o))))
        if neuf != texte[debut:fin]:
            n += 1
        texte = texte[:debut] + neuf + texte[fin:]
        i = debut + len(neuf)


def appels_ia(appels, regles_, scenario):
    """Appels au fournisseur d'IA (relevé du banc) : tableaux à égalité réordonnés dans le contenu
    des messages (rubrique « ordre_egalites ») ; rend (appels, nombre de tableaux réordonnés)."""
    regle = (regles_ or {}).get('ordre_egalites')
    if not regle or scenario not in regle.get('scenarios', ()) or not isinstance(appels, list):
        return appels, 0
    n = 0
    for a in appels:
        try:
            msgs = a['corps']['messages']
        except (KeyError, TypeError):
            continue
        for m in msgs if isinstance(msgs, list) else ():
            if isinstance(m, dict) and isinstance(m.get('content'), str):
                m['content'], k = ordonner_egalites(m['content'], regle['cle'], regle['compte'])
                n += k
    return appels, n


def _renommer(t, paires):
    for a, n in paires:
        t = t.replace(a, n)
    return t


def ligne_rinex(l, regle):
    """Ligne d'en-tête RINEX de la référence refaite en colonnes, ou None. La publication a remplacé
    les noms dans la ligne sans garder les colonnes (largeurs fixes, étiquette en colonne 61).
    La ligne d'avant la publication (noms remis) doit avoir exactement ses 60 colonnes de données ;
    chaque champ déclaré (largeurs) reçoit alors le nouveau nom et retrouve sa largeur."""
    ren = [(b64(x['ancien_b64']), x['nouveau']) for x in regle['renommages']]
    for etiquette, largeurs in regle['etiquettes'].items():
        if not l.endswith(etiquette) or len(l) == 60 + len(etiquette):
            continue
        avant = _renommer(l[:-len(etiquette)], [(n, a) for a, n in ren])
        if len(avant) != 60 or sum(largeurs) != 60:
            return None
        champs, k = [], 0
        for w in largeurs:
            c = _renommer(avant[k:k + w], ren).rstrip(' ')
            if len(c) > w:
                return None
            champs.append(c.ljust(w))
            k += w
        return ''.join(champs) + etiquette
    return None


def corps_rinex(corps, regle):
    """(corps, lignes refaites, lignes laissées) d'un fichier RINEX de la référence."""
    if not isinstance(corps, str) or not regle or not any(m in corps for m in regle['marques']):
        return corps, 0, 0
    out, n, laissees = [], 0, 0
    for l in corps.split('\n'):
        if any(l.endswith(e) for e in regle['etiquettes']) and \
                any(x['nouveau'] in l for x in regle['renommages']):
            neuf = ligne_rinex(l, regle)
            if neuf is None:
                laissees += 1 if not any(l.endswith(e) and len(l) == 60 + len(e) for e in regle['etiquettes']) else 0
            elif neuf != l:
                l = neuf
                n += 1
        out.append(l)
    return '\n'.join(out), n, laissees


def reponse_rinex(rep, regles_):
    """Réponse de la référence : en-têtes RINEX du corps refaits en colonnes ; rend (réponse, dits)."""
    regle = (regles_ or {}).get('rinex')
    if not regle or not isinstance(rep, dict):
        return rep, []
    corps, n, laissees = corps_rinex(rep.get('corps'), regle)
    dits = []
    if n:
        rep = dict(rep, corps=corps)
        rep.pop('texte', None)
        dits.append(f'{n} ligne(s) d\'en-tête RINEX de la référence remise(s) en colonnes avec le nouveau nom')
    if laissees:
        dits.append(f'{laissees} ligne(s) d\'en-tête RINEX de la référence laissée(s) telle(s) quelle(s) '
                    '(colonnes d\'avant la publication non retrouvées)')
    return rep, dits


def octets_fichiers(rep, fichiers_ref, regles_, methode, chemin):
    """Réponse de la référence : tailles des fichiers déclarés (rubrique « octets_fichiers ») ramenées
    à celles des mêmes fichiers sous le nouveau nom. La publication a réécrit le nom dans le contenu
    des fichiers relevés (« fichiers_hubs », comparé à part octet pour octet), pas leur taille. Le
    nombre d'occurrences du nouveau nom est lu dans le contenu relevé de la référence ; sans ce
    contenu, rien n'est changé. Rend (réponse, dits)."""
    regle = (regles_ or {}).get('octets_fichiers')
    if not regle or not isinstance(rep, dict) or methode != regle['methode'] or \
            not re.search(regle['chemin'], chemin or ''):
        return rep, []
    corps = rep.get('corps')
    files = corps.get('files') if isinstance(corps, dict) else None
    if not isinstance(files, dict) or not isinstance(fichiers_ref, dict):
        return rep, []
    ren = [(b64(x['ancien_b64']), x['nouveau']) for x in regle['renommages']]
    neuf, dits = json.loads(json.dumps(corps)), []
    for cle, fichier in regle['fichiers'].items():
        f = neuf['files'].get(cle)
        contenu = fichiers_ref.get(fichier)
        if not isinstance(f, dict) or not isinstance(f.get('bytes'), int) or not isinstance(contenu, str):
            continue
        delta = sum(contenu.count(n) * (len(a.encode()) - len(n.encode())) for a, n in ren)
        if delta:
            f['bytes'] -= delta
            dits.append(f'taille de {fichier} dans la référence : {delta:+d} octet(s) d\'avant la publication retirés')
    if not dits:
        return rep, []
    rep = dict(rep, corps=neuf)
    rep.pop('texte', None)
    return rep, dits
