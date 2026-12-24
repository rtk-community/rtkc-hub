# SPDX-License-Identifier: AGPL-3.0-or-later
"""Versions publiées du hub : lecture de deploy/versions-publiees.json et état par rapport à ce hub.

Le fichier est lu sur la branche main du dépôt distant (« git show »), après la récupération que
l'hôte fait déjà ; aucune connexion n'est ouverte ici. Son contenu n'est pas cru sur parole :
tailles, types, étiquette qui existe vraiment dans le dépôt distant et dont le commit est dans main.

  versions_publiees.py strict FICHIER                       contrôle du fichier du dépôt (essais)
  versions_publiees.py releve HUB_DIR DEBUT true|false      clé « hub_releases » d'updates.json
  versions_publiees.py installable HUB_DIR vX.Y.Z[-rc.N]    commit à installer (update.sh)

Deux lectures : stricte pour le fichier du dépôt (toute faute est refusée), tolérante sur l'hôte
(une entrée mal formée est ignorée et comptée, jamais devinée).
"""
import datetime
import json
import os
import pathlib
import re
import subprocess
import sys
import unicodedata

FICHIER = "deploy/versions-publiees.json"
MIROIR = "refs/rtkc/etiquettes/"
MAIN = "refs/remotes/origin/main"
# Commit d'avant une mise à jour qui n'est pas allée au bout (posé et retiré par update.sh).
AVANT = "refs/rtkc/maj-avant"
TAILLE_MAX = 64 * 1024
ENTREES_MAX = 200
TRANSMISES_MAX = 20
RESUME_MAX = 300
GRAVITES = ("normale", "securite", "defaut-grave")
ETALEMENT = [[0, 10], [3, 50], [7, 100]]
CLES = {"version", "etiquette", "publiee_le", "gravite", "resume", "etalement", "suspendue"}
DOUBLON = "\0cle-en-double"
_N = r"(0|[1-9][0-9]{0,4})"
ETIQUETTE = re.compile(r"v%s\.%s\.%s(?:-rc\.([1-9][0-9]{0,4}))?" % (_N, _N, _N), re.ASCII)
DATE = re.compile(r"20[0-9]{2}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z", re.ASCII)


class Illisible(Exception):
    """Fichier absent, trop gros ou qui n'a pas la forme attendue."""


def rang(etiquette):
    """Ordre des versions : rc.2 avant rc.10, une rc avant la version définitive."""
    m = ETIQUETTE.fullmatch(etiquette) if isinstance(etiquette, str) else None
    if not m:
        return None
    a, b, c, rc = m.groups()
    return int(a), int(b), int(c), 1 if rc is None else 0, int(rc or 0)


def date(texte):
    """Secondes UTC d'une date « AAAA-MM-JJTHH:MM:SSZ », ou None."""
    if not isinstance(texte, str) or not DATE.fullmatch(texte):
        return None
    try:
        return datetime.datetime.strptime(texte, "%Y-%m-%dT%H:%M:%SZ").replace(
            tzinfo=datetime.timezone.utc).timestamp()
    except ValueError:
        return None


def nettoyer(texte):
    """Une ligne de texte simple : ni caractère de contrôle, ni sens d'écriture, ni moitié de paire."""
    texte = re.sub(r"[\t\n\v\f\r ]+", " ", texte)
    return "".join(c for c in texte if unicodedata.category(c)[0] != "C"
                   and unicodedata.category(c) not in ("Zl", "Zp"))[:RESUME_MAX].strip()


def _entier(v):
    return isinstance(v, int) and not isinstance(v, bool)


def etalement_valide(v):
    if not isinstance(v, list) or not 1 <= len(v) <= 10:
        return False
    jour, part = -1, -1
    for e in v:
        if not isinstance(e, list) or len(e) != 2 or not all(_entier(x) for x in e):
            return False
        if not jour < e[0] <= 365 or not part < e[1] <= 100:
            return False
        jour, part = e
    return part == 100


def _objet(paires):
    o = dict(paires)
    if len(o) != len(paires):
        o[DOUBLON] = True
    return o


def _charger(brut):
    if len(brut) > TAILLE_MAX:
        raise Illisible("fichier de plus de %d octets" % TAILLE_MAX)
    try:
        doc = json.loads(brut.decode("utf-8"), object_pairs_hook=_objet)
    except (ValueError, RecursionError) as e:
        raise Illisible("JSON illisible") from e
    if not isinstance(doc, dict) or DOUBLON in doc or not _entier(doc.get("format")) or doc["format"] != 1:
        raise Illisible("format inconnu (attendu : 1)")
    if not isinstance(doc.get("versions"), list):
        raise Illisible("liste « versions » absente")
    return doc


def lire_strict(brut):
    """Liste des fautes du fichier du dépôt (vide : bon)."""
    try:
        doc = _charger(brut)
    except Illisible as e:
        return [str(e)]
    fautes = []
    if set(doc) != {"format", "versions"}:
        fautes.append("clé inconnue à la racine")
    if len(doc["versions"]) > ENTREES_MAX:
        fautes.append("plus de %d versions" % ENTREES_MAX)
    vues = set()
    for i, e in enumerate(doc["versions"]):
        ou = "entrée %d : " % (i + 1)
        if not isinstance(e, dict):
            fautes.append(ou + "objet attendu")
            continue
        if DOUBLON in e:
            fautes.append(ou + "clé en double")
        if set(e) - {DOUBLON} != CLES:
            fautes.append(ou + "clés attendues : " + ", ".join(sorted(CLES)))
        et = e.get("etiquette")
        if rang(et) is None:
            fautes.append(ou + "étiquette attendue : vX.Y.Z ou vX.Y.Z-rc.N")
        elif e.get("version") != et[1:]:
            fautes.append(ou + "version différente de l'étiquette")
        elif et in vues:
            fautes.append(ou + "étiquette en double")
        else:
            vues.add(et)
        if date(e.get("publiee_le")) is None:
            fautes.append(ou + "publiee_le attendue : AAAA-MM-JJTHH:MM:SSZ")
        if e.get("gravite") not in GRAVITES:
            fautes.append(ou + "gravite attendue : " + ", ".join(GRAVITES))
        r = e.get("resume")
        if not isinstance(r, dict) or set(r) != {"fr", "en"}:
            fautes.append(ou + "resume attendu : fr et en")
        elif not all(isinstance(t, str) and t and nettoyer(t) == t for t in r.values()):
            fautes.append(ou + "resume : une ligne de 1 à %d caractères par langue" % RESUME_MAX)
        if not etalement_valide(e.get("etalement")):
            fautes.append(ou + "etalement attendu : [[jour, pourcentage], …] croissant, fini par 100")
        if not isinstance(e.get("suspendue"), bool):
            fautes.append(ou + "suspendue attendue : true ou false")
    return fautes


def lire_tolerant(brut):
    """(entrées de la plus récente à la plus ancienne, nombre d'entrées ignorées)."""
    doc = _charger(brut)
    ignorees = max(0, len(doc["versions"]) - ENTREES_MAX)
    vues, doubles, sorties = set(), set(), []
    for e in doc["versions"][:ENTREES_MAX]:
        et = e.get("etiquette") if isinstance(e, dict) else None
        if rang(et) is None:
            ignorees += 1
            continue
        # Une étiquette écrite deux fois : on ne sait pas laquelle croire, aucune n'est gardée.
        if et in vues:
            doubles.add(et)
            ignorees += 1
            continue
        vues.add(et)
        if DOUBLON in e or e.get("version") != et[1:] or date(e.get("publiee_le")) is None:
            ignorees += 1
            continue
        r = e.get("resume")
        r = r if isinstance(r, dict) and DOUBLON not in r else {}
        fr, en = (nettoyer(r[k]) if isinstance(r.get(k), str) else "" for k in ("fr", "en"))
        sorties.append({
            "tag": et, "published_at": e["publiee_le"],
            # Jamais devinée : absente ou inconnue, la gravité est « normale » (jaune).
            "severity": e["gravite"] if e.get("gravite") in GRAVITES else "normale",
            "fr": fr or en or None, "en": en or fr or None,
            "rollout": e["etalement"] if etalement_valide(e.get("etalement")) else ETALEMENT,
            # Côté sûr : seul « false », ou l'absence, laisse annoncer.
            "suspended": e.get("suspendue", False) is not False,
        })
    gardees = [s for s in sorties if s["tag"] not in doubles]
    ignorees += len(sorties) - len(gardees)
    return sorted(gardees, key=lambda s: rang(s["tag"]), reverse=True), ignorees


class Depot:
    """Commandes git du dépôt du hub, sous l'identité de son propriétaire (deploy/git-depot.sh).
    Arguments en liste : rien de ce qui vient du fichier ne passe par un interpréteur de commandes."""

    def __init__(self, dossier):
        self.dossier = str(dossier)
        self.aide = str(pathlib.Path(__file__).resolve().parent.parent / "git-depot.sh")

    def git(self, *args):
        p = subprocess.run(["bash", "-c", '. "$1"; shift; git_depot "$@"', "git-depot", self.aide,
                            self.dossier, *args], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, timeout=120, check=False)
        return p.returncode, p.stdout

    def commit(self, ref):
        code, s = self.git("rev-parse", "--verify", "-q", ref + "^{commit}")
        s = s.decode("ascii", "replace").strip()
        return s if code == 0 and re.fullmatch(r"[0-9a-f]{40}([0-9a-f]{24})?", s) else None

    def contient(self, base, commit):
        """Vrai si `commit` est dans l'historique de `base`, faux sinon, None si git ne sait pas."""
        code, _ = self.git("merge-base", "--is-ancestor", commit, base)
        return {0: True, 1: False}.get(code)

    def fichier(self):
        objet = MAIN + ":" + FICHIER
        code, taille = self.git("cat-file", "-s", objet)
        if code != 0 or not taille.strip().isdigit():
            raise Illisible("%s absent de la branche main" % FICHIER)
        if int(taille) > TAILLE_MAX:
            raise Illisible("fichier de plus de %d octets" % TAILLE_MAX)
        code, brut = self.git("show", objet)
        if code != 0:
            raise Illisible("%s illisible" % FICHIER)
        return brut

    def partiel(self):
        code, s = self.git("rev-parse", "--is-shallow-repository")
        return code != 0 or s.strip() != b"false"


def _etat(depot, base, tete, commit, partiel):
    if base is None or tete is None:
        return "inconnue"
    dedans = depot.contient(base, commit)
    if dedans:
        return "installee"
    apres = depot.contient(commit, base)
    if apres:
        # Mise à jour inachevée partie plus loin que cette version : l'installer reculerait le code.
        if tete != base and depot.contient(commit, tete) is not True:
            return "inconnue"
        return "disponible"
    if dedans is None or apres is None or partiel:
        return "inconnue"
    return "divergente"


def _precedent(dossier, debut):
    """Date de la dernière lecture réussie du relevé d'avant ; ce fichier est aussi à portée du
    conteneur : une date mal formée ou future n'est pas reprise."""
    try:
        f = os.open(os.path.join(dossier, "data", "host", "updates.json"), os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        with os.fdopen(f, "rb") as flux:
            avant = json.loads(flux.read(1 << 20).decode("utf-8"))["hub_releases"]["checked_at"]
    except (OSError, ValueError, KeyError, TypeError, RecursionError):
        return None
    t = date(avant)
    return avant if t is not None and t <= date(debut) else None


def releve(dossier, debut, recupere):
    """Clé « hub_releases » : versions connues et leur état par rapport à ce qui est installé."""
    if date(debut) is None:
        raise ValueError("date de début")
    depot = Depot(dossier)
    rel = {"v": 1, "tried_at": debut, "checked_at": None, "ok": False, "ignored": 0, "unfinished": False,
           "installed_tag": None, "items": []}
    tete = depot.commit("HEAD")
    avant = depot.commit(AVANT)
    rel["unfinished"] = avant is not None
    base = avant or tete
    try:
        entrees, rel["ignored"] = lire_tolerant(depot.fichier())
        rel["ok"] = bool(recupere) and tete is not None
    except Illisible as e:
        print("rtkc-hub-host : versions publiées : %s" % e, file=sys.stderr)
        entrees = []
    partiel = depot.partiel() if entrees else False
    for e in entrees:
        if len(rel["items"]) >= TRANSMISES_MAX:
            break
        commit = depot.commit(MIROIR + e["tag"])
        if commit is None or depot.contient(MAIN, commit) is not True:
            rel["ignored"] += 1
            continue
        rel["items"].append({**e, "state": _etat(depot, base, tete, commit, partiel)})
    if base:
        code, s = depot.git("for-each-ref", "--points-at", base, "--format=%(refname)", MIROIR)
        posees = [r[len(MIROIR):] for r in s.decode("utf-8", "replace").splitlines()] if code == 0 else []
        rel["installed_tag"] = max((t for t in posees if rang(t)), key=rang, default=None)
    rel["checked_at"] = debut if rel["ok"] else _precedent(dossier, debut)
    return rel


def installable(dossier, etiquette):
    """(commit, None), (None, None) si la version est déjà installée, ou (None, raison du refus)."""
    if rang(etiquette) is None:
        return None, "version attendue sous la forme vX.Y.Z ou vX.Y.Z-rc.N"
    depot = Depot(dossier)
    commit = depot.commit(MIROIR + etiquette)
    if commit is None:
        return None, "l'étiquette %s n'existe pas dans le dépôt distant" % etiquette
    if depot.contient(MAIN, commit) is not True:
        return None, "l'étiquette %s n'est pas dans la branche main" % etiquette
    try:
        entrees, _ = lire_tolerant(depot.fichier())
    except Illisible as e:
        return None, "liste des versions publiées : %s" % e
    e = next((x for x in entrees if x["tag"] == etiquette), None)
    if e is None:
        return None, "%s n'est pas dans la liste des versions publiées" % etiquette
    if e["suspended"]:
        return None, "%s est suspendue : elle ne doit plus être installée" % etiquette
    tete, avant = depot.commit("HEAD"), depot.commit(AVANT)
    if tete is None:
        return None, "version installée illisible"
    if depot.contient(tete, commit) and tete != commit:
        if avant and depot.contient(avant, commit) is not True:
            return None, ("une mise à jour inachevée a déjà récupéré un code plus récent que %s ; la "
                          "terminer avec « Mettre à jour le hub » (./deploy/update.sh)" % etiquette)
        return None, None
    if tete == commit:
        return (commit, None) if avant and avant != commit else (None, None)
    if depot.contient(commit, tete) is not True:
        return None, "le code installé a des modifications qui ne sont pas dans %s" % etiquette
    return commit, None


def main(args):
    if len(args) == 2 and args[0] == "strict":
        fautes = lire_strict(pathlib.Path(args[1]).read_bytes())
        for f in fautes:
            print(f, file=sys.stderr)
        return 1 if fautes else 0
    if len(args) == 4 and args[0] == "releve":
        json.dump(releve(args[1], args[2], args[3] == "true"), sys.stdout)
        return 0
    if len(args) == 3 and args[0] == "installable":
        commit, refus = installable(args[1], args[2])
        if refus:
            print("Mise à jour refusée : %s. Rien n'a été changé." % refus, file=sys.stderr)
            return 1
        print(commit or "deja")
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
