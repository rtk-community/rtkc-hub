#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Images de base épinglées par empreinte (docs/images-epinglees.md).

    python3 -I tools/images_epinglees.py controle [DOCKERFILE…]
    python3 -I tools/images_epinglees.py compose [FICHIER_COMPOSE…]
    python3 -I tools/images_epinglees.py image postgres|mongo
    python3 -I tools/images_epinglees.py --essai

« controle » lit chaque Dockerfile (par défaut : ceux que suit git, sauf la copie épinglée du caster
`caster/`, qui a ses propres règles) et ÉCHOUE si une ligne FROM désigne une image extérieure qui
n'est pas épinglée sous la forme « nom:version@sha256:<64 chiffres hexadécimaux> » : la version
reste lisible, l'empreinte fixe l'image. Les variables d'un FROM sont résolues par les ARG
globaux (valeur par défaut) ; une étape précédente (« FROM construction ») et « scratch » sont
acceptées. Une variable sans valeur, une empreinte mal formée ou une image sans version sont
refusées.

Il vérifie les images externes de docker-compose.yml, y compris les valeurs par défaut.
Les bases de données (postgres, mongo) ont aussi un contrôle de cohérence : version complète et
empreinte, la même partout, y compris pour PostgreSQL dans la CI. Sans cela, un hub installé garderait
l'image de son premier jour. « image » écrit cette référence, pour les essais et les outils.

« compose » liste, pour information (code 0), les images des fichiers docker-compose qui ne sont
pas épinglées (valeur par défaut des « ${VAR:-image} » comprise) et ne change rien.

Aucun accès au réseau : l'empreinte se relève à part (docs/images-epinglees.md) et s'écrit à la
main dans le Dockerfile, avec la date du relevé en commentaire.
"""
import re
import subprocess
import sys
from pathlib import Path

RACINE = Path(__file__).resolve().parents[1]
# Dossiers dont les Dockerfile ne sont pas contrôlés ici : copie épinglée du caster (autre projet).
EXCLUS = ("caster/",)
EMPREINTE = re.compile(r"sha256:[0-9a-f]{64}")
VARIABLE = re.compile(r"\$(?:\{([A-Za-z_][A-Za-z0-9_]*)(?::?[-+]([^}]*))?\}|([A-Za-z_][A-Za-z0-9_]*))")


class Refus(Exception):
    pass


def lignes_logiques(texte):
    """Lignes du Dockerfile, suites « \\ » jointes, commentaires et lignes vides retirés."""
    out, cour, debut = [], "", None
    for n, brute in enumerate(texte.splitlines(), 1):
        l = brute.rstrip()
        if not cour and (not l.strip() or l.lstrip().startswith("#")):
            continue
        if cour and l.lstrip().startswith("#"):
            continue  # commentaire au milieu d'une instruction continuée
        if debut is None:
            debut = n
        if l.endswith("\\"):
            cour += l[:-1] + " "
            continue
        out.append((debut, (cour + l).strip()))
        cour, debut = "", None
    if cour.strip():
        out.append((debut, cour.strip()))
    return out


def args_globaux(arg, valeurs):
    """« ARG A=1 B="2" C » : valeurs par défaut (une variable sans valeur reste inconnue)."""
    for m in re.finditer(r'([A-Za-z_][A-Za-z0-9_]*)(?:=("[^"]*"|\'[^\']*\'|\S*))?', arg):
        nom, v = m.group(1), m.group(2)
        if v is None:
            valeurs.setdefault(nom, None)
        else:
            valeurs[nom] = v[1:-1] if v[:1] in "\"'" and v[-1:] == v[:1] and len(v) >= 2 else v


def resoudre(ref, valeurs):
    def sub(m):
        nom = m.group(1) or m.group(3)
        v = valeurs.get(nom)
        if v is None and m.group(2) is not None and m.group(0).find(":-") > 0:
            v = m.group(2)
        if v is None:
            raise Refus(f"variable « {nom} » sans valeur par défaut (ARG global)")
        return v
    return VARIABLE.sub(sub, ref)


def epinglee(ref):
    """None si « ref » est épinglée avec sa version ; sinon la raison."""
    if "@" not in ref:
        return "image sans empreinte (@sha256:…)"
    nom, emp = ref.rsplit("@", 1)
    if not EMPREINTE.fullmatch(emp):
        return f"empreinte mal formée « {emp} » (sha256: et 64 chiffres hexadécimaux minuscules attendus)"
    dernier = nom.rsplit("/", 1)[-1]
    if ":" not in dernier or not dernier.split(":", 1)[1]:
        return "version lisible absente (nom:version@sha256:… attendu)"
    return None


def controler(texte, nom="Dockerfile"):
    """Liste des refus « nom:ligne : raison » pour un Dockerfile."""
    refus, valeurs, etapes, vu_from = [], {}, set(), False
    for n, l in lignes_logiques(texte):
        mot = l.split(None, 1)
        instr = mot[0].upper()
        reste = mot[1] if len(mot) > 1 else ""
        if instr == "ARG" and not vu_from:
            args_globaux(reste, valeurs)
            continue
        if instr != "FROM":
            continue
        vu_from = True
        jetons = [j for j in reste.split() if not j.startswith("--")]
        if not jetons:
            refus.append(f"{nom}:{n} : FROM sans image")
            continue
        brut = jetons[0]
        if len(jetons) >= 3 and jetons[1].upper() == "AS":
            etapes.add(jetons[2].lower())
        try:
            ref = resoudre(brut, valeurs)
        except Refus as e:
            refus.append(f"{nom}:{n} : {brut} : {e}")
            continue
        if ref.lower() in etapes - ({jetons[2].lower()} if len(jetons) >= 3 and jetons[1].upper() == "AS" else set()) \
                or ref == "scratch":
            continue
        raison = epinglee(ref)
        if raison:
            refus.append(f"{nom}:{n} : {ref} : {raison}")
    return refus


def dockerfiles_suivis(racine):
    try:
        sortie = subprocess.run(["git", "-C", str(racine), "ls-files", "-z"], check=True, capture_output=True).stdout
        fichiers = [f for f in sortie.decode().split("\0") if f]
    except (OSError, subprocess.CalledProcessError):
        fichiers = [str(p.relative_to(racine)) for p in racine.rglob("*") if p.is_file()]
    out = []
    for f in sorted(fichiers):
        base = f.rsplit("/", 1)[-1]
        if (base in ("Dockerfile", "Containerfile") or base.endswith(".Dockerfile")) and not f.startswith(EXCLUS):
            out.append(f)
    return out


def images_compose(texte):
    """(ligne, image, raison) des images non épinglées d'un fichier docker-compose."""
    out = []
    for n, l in enumerate(texte.splitlines(), 1):
        m = re.match(r"\s*image:\s*['\"]?([^'\"#\s]+)", l)
        if not m:
            continue
        img = m.group(1)
        d = re.fullmatch(r"\$\{[A-Za-z_][A-Za-z0-9_]*:?-(.*)\}", img)
        if d:
            img = d.group(1)
        if "$" in img:
            out.append((n, img, "variable sans valeur par défaut"))
            continue
        if img in ("rtkc-hub/hub:local", "rtkc-hub/caster:local", "rtkc-hub/frontal:local", "rtkc-hub/vbsd:local"):
            continue  # image construite sur place (build:)
        raison = epinglee(img)
        if raison:
            out.append((n, img, raison))
    return out


BASES = ("postgres", "mongo")
# Autre fichier où la même image PostgreSQL est écrite.
CI = ".github/workflows/ci.yml"


def images_de(texte, nom):
    """[(ligne, référence)] des images officielles `nom` d'un fichier compose ou d'un flux de la CI."""
    out = []
    for n, l in enumerate(texte.splitlines(), 1):
        m = re.match(r"\s*image:\s*['\"]?(?:\$\{[A-Za-z_][A-Za-z0-9_]*:?-)?((?:docker\.io/)?(?:library/)?" + nom + r"[:@][^'\"#\s}]+)", l)
        if m:
            out.append((n, m.group(1)))
    return out


def controler_bases(compose, ci):
    """Refus : base de données sans version complète ni empreinte, ou pas la même partout."""
    refus = []
    for nom in BASES:
        vues = [("docker-compose.yml", *x) for x in images_de(compose, nom)]
        if not vues:
            refus.append(f"docker-compose.yml : aucune image {nom}")
            continue
        for f, n, ref in vues + ([(CI, *x) for x in images_de(ci, nom)] if nom == "postgres" else []):
            raison = epinglee(ref)
            if not raison and not re.fullmatch(r"[^:@]+:\d+(?:\.\d+)+(?:-[a-z0-9.]+)?@.+", ref):
                raison = "version complète attendue (par exemple 19.0)"
            if not raison and ref != vues[0][2]:
                raison = f"pas la même image qu'à la ligne {vues[0][1]} de docker-compose.yml"
            if raison:
                refus.append(f"{f}:{n} : {ref} : {raison}")
    return refus


def controler_compose(compose, ci):
    """Toutes les images externes du Compose livré, puis la cohérence des bases avec la CI."""
    refus = controler_bases(compose, ci)
    for ligne, image, raison in images_compose(compose):
        message = f"docker-compose.yml:{ligne} : {image} : {raison}"
        if message not in refus:
            refus.append(message)
    return refus


# ---------------------------------------------------------------------------------------- essais

H = "sha256:" + "a" * 64


def _essais():
    ok = 0

    def verifie(cond, quoi):
        nonlocal ok
        if not cond:
            raise AssertionError(quoi)
        ok += 1

    bon = f"# commentaire\nFROM debian:trixie-slim@{H} AS construction\nRUN make\nFROM construction AS essai\nFROM debian:trixie-slim@{H}\n"
    verifie(controler(bon) == [], controler(bon))
    for texte, attendu in (
        ("FROM debian:trixie-slim\n", "sans empreinte"),
        ("FROM debian:trixie-slim AS x\nFROM x\n", "sans empreinte"),
        (f"FROM debian@{H}\n", "version lisible absente"),
        ("FROM debian:trixie-slim@sha256:abc\n", "mal formée"),
        (f"FROM debian:trixie-slim@sha256:{'A' * 64}\n", "mal formée"),
        ("FROM ${BASE}\n", "sans valeur"),
        ("ARG BASE\nFROM ${BASE}\n", "sans valeur"),
        ("ARG BASE=ubuntu:24.04\nFROM ${BASE} AS build\n", "sans empreinte"),
        ("FROM --platform=$BUILDPLATFORM nginx:1.30-alpine\n", "sans empreinte"),
        (f"FROM debian:trixie-slim@{H}\nFROM \\\n  nginx:1.30\n", "sans empreinte"),
        (f"FROM debian:trixie-slim@{H}\nARG LOCALE=x\nFROM ${{LOCALE}}\n", "sans valeur"),
    ):
        r = controler(texte)
        verifie(len(r) == 1 and attendu in r[0], f"{texte!r} : {r}")
    # résolus et acceptés : ARG global avec valeur, ${VAR:-défaut}, --platform, étapes, scratch
    for texte in (f"ARG BASE=ubuntu:24.04@{H}\nFROM ${{BASE}} AS build\nFROM $BASE\n",
                  f"ARG A=\"debian:trixie-slim@{H}\" B=1\nFROM ${{A}}\n",
                  f"FROM ${{X:-debian:trixie-slim@{H}}}\n",
                  f"FROM --platform=linux/arm64 debian:trixie-slim@{H} AS a\nFROM a\nFROM scratch\n",
                  f"FROM registre.exemple:5000/equipe/img:1.2@{H}\n",
                  f"FROM \\\n  debian:trixie-slim@{H} \\\n  AS b\n"):
        verifie(controler(texte) == [], f"{texte!r} : {controler(texte)}")
    # le numéro de ligne désigne le FROM
    verifie(controler("# a\n\nRUN x\nFROM debian:12\n")[0].startswith("Dockerfile:4 :"), "numéro de ligne")
    # une étape ne se désigne pas elle-même
    verifie(len(controler("FROM base AS base\n")) == 1, "FROM base AS base accepté")
    # compose
    c = ("services:\n  a:\n    image: postgres:19\n  b:\n    image: ${X:-mongo:7}\n  c:\n    image: rtkc-hub/hub:local\n"
         f"  d:\n    image: ${{Y:-ghcr.io/o/m:1.9.0@{H}}}\n  e:\n    image: \"certbot/certbot:v5.12.0\"\n  f:\n    image: $Z\n")
    imgs = images_compose(c)
    verifie([i[1] for i in imgs] == ["postgres:19", "mongo:7", "certbot/certbot:v5.12.0", "$Z"], imgs)
    # bases de données : version complète, empreinte, la même partout
    p, q, g = f"postgres:19.0@{H}", f"postgres:19.1@{H}", f"mongo:7.0.50@{H}"

    bon = f"  db:\n    image: {p}\n  doc:\n    image: {g}\n  ici:\n    image: rtkc-hub/caster:local\n"
    for image in ("gnssanalysis/ginan:v4.1.4", "certbot/certbot:v5.12.1"):
        for forme in ("{}", "'{}'", "${{IMAGE:-{}}}"):
            prefixe = bon + "  outil:\n    image: "
            verifie(not controler_compose(prefixe + forme.format(image + "@" + H), ""), forme)
            for valeur in (image, image + "@sha256:abc"):
                erreurs = controler_compose(prefixe + forme.format(valeur), "")
                verifie(len(erreurs) == 1 and valeur in erreurs[0], erreurs)
    for valeur in ("${IMAGE}", "rtkc-hub/hub:latest", "rtkc-hub/inconnu:local"):
        verifie(len(controler_compose(bon + "  outil:\n    image: " + valeur, "")) == 1, valeur)

    def bases(a, b, m, ci):
        return controler_bases(f"  db:\n    image: ${{X:-{a}}}\n  backup:\n    image: {b}\n  m:\n    image: {m}\n", f"        image: {ci}\n")
    verifie(bases(p, p, g, p) == [], bases(p, p, g, p))
    for cas, attendu in (((p, q, g, p), "pas la même"), ((p, p, g, q), "pas la même"), (("postgres:19", p, g, p), "sans empreinte"),
                         ((p, p, "mongo:7", p), "sans empreinte"), ((f"postgres:19@{H}",) * 2 + (g, f"postgres:19@{H}"), "version complète"),
                         ((p, p, g, "postgres:19"), "sans empreinte")):
        r = bases(*cas)
        verifie(any(attendu in x for x in r), f"{cas} : {r}")
    verifie(len(controler_bases("services:\n", "")) == 2, "images absentes acceptées")
    verifie(images_de("    image: rtkc-hub/postgres:1\n    image: postgres-x:1\n    # image: postgres:19\n", "postgres") == [], "image voisine prise")
    # les Dockerfile suivis du dépôt : trouvés, caster/ exclu
    suivis = dockerfiles_suivis(RACINE)
    verifie("deploy/docker/hub.Dockerfile" in suivis and not any(f.startswith("caster/") for f in suivis), suivis)
    print(f"images_epinglees.py : {ok} vérifications, toutes bonnes")


def main(argv):
    if argv[1:] == ["--essai"]:
        _essais()
        return 0
    if len(argv) >= 2 and argv[1] == "controle":
        fichiers = argv[2:] or dockerfiles_suivis(RACINE)
        refus = []
        for f in fichiers:
            p = Path(f) if Path(f).is_absolute() else RACINE / f
            refus += controler(p.read_text(encoding="utf-8"), f)
        if not argv[2:]:
            refus += controler_compose(*((RACINE / f).read_text(encoding="utf-8") for f in ("docker-compose.yml", CI)))
        for r in refus:
            print(f"NON ÉPINGLÉE : {r}", file=sys.stderr)
        plus = "" if argv[2:] else " et les images de docker-compose.yml"
        print(f"images_epinglees : {len(fichiers)} Dockerfile{plus}, {len(refus)} image(s) non épinglée(s)")
        return 1 if refus else 0
    if len(argv) == 3 and argv[1] == "image" and argv[2] in BASES:
        print(images_de((RACINE / "docker-compose.yml").read_text(encoding="utf-8"), argv[2])[0][1])
        return 0
    if len(argv) >= 2 and argv[1] == "compose":
        fichiers = argv[2:] or [f for f in subprocess.run(["git", "-C", str(RACINE), "ls-files"], capture_output=True,
                                                          check=False).stdout.decode().split("\n")
                                if re.search(r"(^|/)docker-compose[^/]*\.ya?ml$", f) and not f.startswith(EXCLUS)]
        for f in fichiers:
            p = Path(f) if Path(f).is_absolute() else RACINE / f
            for n, img, raison in images_compose(p.read_text(encoding="utf-8")):
                print(f"{f}:{n} : {img} : {raison}")
        return 0
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
