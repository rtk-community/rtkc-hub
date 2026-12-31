#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle hors ligne des commandes du Hub dans Vigie et les guides."""
import argparse
import json
import collections
import functools
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
CLI = {"hubctl": "backoffice", "gnss-ppp": "ppp", "gnss-sim": "backoffice"}
SUPPORT = {"psql", "pg_dump"}
SCRIPT = r"(?:c/rtkc-hub/tools|tools|scripts|deploy)/[\w./-]+(?:\.sh|\.py|/rtkc-pare-feu)"
START = re.compile(
    r"(?<![\w/-])(?:docker(?= (?:compose|inspect|image|system|stats|ps)\b)|"
    r"rtkc-station(?:-master)?(?= --)|rtkc-pare-feu(?= (?:[a-z]+|--))|"
    r"installer-debian\.sh|hubctl|gnss-[\w-]+|vbsd(?= --)|systemctl|journalctl|"
    r"(?:\./)?" + SCRIPT + r")\b")
def programmes(dockerfile):
    """Résoudre les copies individuelles et les copies groupées vers /out/."""
    noms = []
    for ligne in lignes(dockerfile):
        if not ligne.lstrip().startswith("RUN "):
            continue
        for commande in ligne.strip()[4:].split("&&"):
            args = shlex.split(commande)
            if not args or args[0] != "cp" or not args[-1].startswith("/out/"):
                continue
            sources = [Path(f).name for f in args[1:-1] if not f.startswith("-")]
            require(sources and (len(sources) == 1 or args[-1] == "/out/"),
                    "copie de programmes ambiguë dans le Dockerfile")
            noms.extend(sources if args[-1] == "/out/" else [Path(args[-1]).name])
    require(noms and len(noms) == len(set(noms)), "liste vide ou doublon dans le Dockerfile")
    return frozenset(noms)


FLAGS = re.compile(r"(?<![\w-])--?[A-Za-z0-9][A-Za-z0-9-]*\b")
ENV = dict(os.environ, LC_ALL="C", LANG="C", NO_COLOR="1",
           DB_PASSWORD="local", MAPI_PASSWORD="local", JWT_SECRET="0" * 32)
HOST = {"curl", "git", "grep", "df", "du", "ls", "cat", "cp", "mkdir", "tar", "date",
        "sha256sum", "make", "ssh", "scp", "file", "dmesg", "timedatectl", "nft",
        "apt-get", "hostname", "stat", "head", "tail", "sed", "ip",
        "valgrind", "age", "age-keygen", "rsync"}


def require(ok, message):
    if not ok:
        raise ValueError(message)


@functools.lru_cache(maxsize=None)
def run(*args, codes=(0,)):
    # Aucun shell. Les exemples eux-mêmes ne sont jamais exécutés.
    p = subprocess.run(args, cwd=ROOT, env=ENV, stdin=subprocess.DEVNULL,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
    text = (p.stdout + b"\n" + p.stderr).decode("utf-8", "replace")
    require(p.returncode in codes, f"{args[0]} {args[-1]} indisponible (code {p.returncode})")
    return text


def image(tag, programme, *args, codes=(0,)):
    return run("docker", "run", "--rm", "--pull=never", "--network=none", "--read-only",
               "--cap-drop=ALL", "--entrypoint", programme, tag, *args, codes=codes)


def litteral(option, aide):
    return re.search(r"(?<![\w-])" + re.escape(option) + r"(?![\w-])", aide) is not None


def options(args, aide):
    for mot in args:
        if re.fullmatch(r"--?[A-Za-z][\w-]*(?:=.*)?", mot):
            opt = mot.split("=", 1)[0]
            if re.fullmatch(r"-[A-Za-z]{2,}", opt) and not litteral(opt, aide):
                options(["-" + x for x in opt[1:]], aide)
            else:
                require(litteral(opt, aide), f"option absente {opt}")


def fichiers():
    yield ROOT / "README.md"
    for nom in ("guides", "manuel", "exploitation", "contrat-api"):
        for p in sorted((ROOT / "docs" / nom).rglob("*.md")):
            yield p
    yield ROOT / "docs/exploitation.md"
    yield ROOT / "docs/deploiement-vps.md"
    for suffix in ("*.js", "*.html"):
        yield from sorted((ROOT / "c/rtkc-hub/vigie").rglob(suffix))
    yield from sorted((ROOT / "c/rtkc-hub/src").glob("*.c"))


def extraits(texte, vigie=False, binaires=()):
    """Sépare exemples dans du texte, commandes enchaînées et blocs de shell."""
    bloc = False
    for numero, ligne in enumerate(texte.splitlines(), 1):
        if ligne.startswith(chr(96) * 3):
            bloc = not bloc
            continue
        if ligne.lstrip().startswith(("//", "* ", "#", "/*")):
            continue
        if not bloc and not vigie:
            for fragment in re.findall(r"\x60([^\x60\n]+)\x60", ligne):
                if not fragment.split() or fragment.split()[0] not in HOST:
                    continue
                args = shlex.split(fragment)
                if "|" in args:
                    args = args[:args.index("|")]
                if args and len(args) > 1:
                    if args[0] == "ssh":
                        # S'arrêter à l'hôte. La commande distante n'est jamais exécutée.
                        args = args[:2]
                    yield numero, "hôte", args
            ligne = re.sub(r"(?<![/\w])install\.sh (?=--vps)", "deploy/install.sh ", ligne)
        if bloc and not vigie:
            simple = re.sub(r"\$\([^()]*\)|<[^>]+>", "VALEUR", ligne)
            try:
                lex = shlex.shlex(simple, posix=True, punctuation_chars="|&;")
                lex.whitespace_split = True
                suite = []
                for item in [*lex, ";"]:
                    if item not in (";", "&&", "||", "|"):
                        suite.append(item)
                        continue
                    while suite and suite[0] in ("sudo", "$"):
                        suite.pop(0)
                    if suite and suite[0] in HOST:
                        yield numero, "hôte", suite
                    suite = []
            except ValueError:
                if simple.strip().split()[:1] and simple.strip().split()[0] in HOST:
                    raise
        ligne = re.sub(r"(?:/usr/local/bin/|\./rtkc-station-c-\*/)(rtkc-station(?:-master)? --version)",
                       r"\1", ligne)
        fin = -1
        for match in START.finditer(ligne):
            if match.start() < fin:
                continue
            nom = match.group()
            if nom == "rtkc-pare-feu" and ligne[:match.start()].endswith("ARRÊT : "):
                continue
            suite = ligne[match.start():].replace("vps|dedie|maison", "CAS")
            suite = re.split(r"[\x60;|#\n]|&&|\$\(|\s+>|\s+2>|\s+»|</\w+>|[),](?:\s|$)", suite)[0]
            if ligne[:match.start()].endswith("$("):
                suite = suite.split(")")[0]
            if vigie:
                suite = re.split(r'["”]|(?:\.\s)|\s*\+\s*esc\(', suite)[0]
            fin = match.start() + len(suite)
            suite = re.sub(r"<[^>]*>", "VALEUR", suite).strip().rstrip(".,)'")
            if nom.startswith("gnss-") and (" · " in suite or
                    (vigie and nom in binaires and not FLAGS.search(suite))):
                yield numero, "installé", [nom]
                continue
            if nom.startswith("gnss-") and not bloc and not re.match(
                    r"gnss-\S+ [\w-]+(?:\s+--|$)", suite):
                continue
            if nom in ("systemctl", "journalctl") and (suite.endswith("status (\\S+")
                                                        or not re.match(r"\w+ [a-z-]", suite)):
                continue
            if nom == "docker":
                if "(.*" in suite:
                    continue
                # Une phrase peut suivre la commande : « … : la cause », « … (voir la page) ».
                suite = re.split(r"\s+[:(]|:\s", suite)[0]
            if nom == "installer-debian.sh":
                nom = "deploy/installer-debian.sh"
            if "/" in nom:
                # Après « python3 », les options sont celles de l'interpréteur ou d'un autre script.
                propres = re.split(r"\s(?:\S*/)?python3\s", suite)[0]
                yield numero, "script", [nom.removeprefix("./"), *FLAGS.findall(propres)]
            else:
                mots = re.findall(r"[^\s]+", suite)
                if mots:
                    yield numero, nom, mots


def lignes(source):
    # Une commande prolongée est attribuée à sa dernière ligne physique.
    courant = ""
    for ligne in source.splitlines():
        if ligne.endswith("\\"):
            courant += ligne[:-1] + " "
            yield ""
        else:
            yield courant + ligne
            courant = ""
    if courant:
        yield courant


def compose_sans_docker():
    import yaml
    with (ROOT / "docker-compose.yml").open(encoding="utf-8") as f:
        return yaml.safe_load(f)["services"]


def compose_installe():
    # Lire uniquement la sortie JSON. Ne pas mélanger les avertissements au modèle,
    # ne jamais journaliser la configuration résolue.
    args = ("docker", "compose", "--env-file", ".env.example", "-f",
            "docker-compose.yml", "--profile", "*", "config", "--format", "json")
    p = subprocess.run(args, cwd=ROOT, env=ENV, capture_output=True, timeout=30)
    require(p.returncode == 0, "docker compose config indisponible")
    return json.loads(p.stdout)["services"]


def unites():
    racines = (ROOT / "deploy/host", ROOT / "deploy/station", ROOT / "deploy/pare-feu")
    noms = {p.name for dossier in racines for p in dossier.glob("rtkc-*")
            if p.is_file() and p.suffix in (".service", ".path", ".timer", ".socket")}
    install = (ROOT / "deploy/install.sh").read_text(encoding="utf-8")
    noms.update(re.findall(r"(?m)^\s*rtkc_poser_unite\s+(rtkc-[\w-]+\.\w+)", install))
    pare_feu = (ROOT / "deploy/pare-feu/rtkc-pare-feu").read_text(encoding="utf-8")
    noms.update(re.findall(r'(?m)^\s*"(rtkc-[\w-]+\.(?:service|path|timer|socket))":', pare_feu))
    return noms


def aide_hubctl():
    source = (ROOT / "c/rtkc-hub/src/hubctl.c").read_text(encoding="utf-8")
    m = re.search(r"static const char USAGE\[\]\s*=\s*(.*?);", source, re.S)
    require(m, "usage de hubctl absent du source")
    aide = "".join(re.findall(r'"([^"]*)"', m[1]))
    for cle in commandes_hubctl(aide):
        test = r"\s*&&\s*".join(r'eq\(a\[' + str(i) + r'\],\s*"' + re.escape(mot) + r'"\)'
                                for i, mot in enumerate(cle))
        require(re.search(test, source), "verbe de hubctl sans traitement " + " ".join(cle))
    return aide


def commandes_hubctl(usage):
    m = re.search(r"usage : hubctl ([^\0\n]+)", usage)
    require(m, "usage de hubctl absent")
    verbes = {}
    for choix in m[1].split(" | "):
        cle = tuple(choix.split()[:2 if choix.startswith("user ") else 1])
        verbes[cle] = choix
    return verbes


class Controle:
    def __init__(self, hub, vbsd, station):
        self.statique = hub is None
        self.station = station
        self.hub, self.vbsd = hub, vbsd
        self.stats = collections.Counter()
        self.externes = set()
        self.binaires = programmes((ROOT / "deploy/docker/hub.Dockerfile").read_text(encoding="utf-8"))
        self.unites = unites()
        services = compose_sans_docker() if self.statique else compose_installe()
        self.services = set(services)
        # Scripts du dépôt montés dans un service, lancés par « exec … sh /chemin ».
        self.montes = {(nom, str(v).split(":")[1]) for nom, cfg in services.items()
                       for v in (cfg.get("volumes") or []) if self.statique and str(v).count(":") >= 1}
        self.montes |= {(nom, v["target"]) for nom, cfg in services.items()
                        for v in (cfg.get("volumes") or []) if isinstance(v, dict) and "target" in v}
        self.profils = {p for cfg in services.values() for p in cfg.get("profiles", [])}
        self.verbes = commandes_hubctl(aide_hubctl())
        if self.statique:
            return
        self.pg = services["db"]["image"]
        image(hub, "/bin/sh", "-ec",
              'for x do test -x "/usr/local/bin/$x" || exit 1; done', "test", *sorted(self.binaires))
        # Afficher l'usage par la CLI ouvrirait une connexion à la base.
        usage = image(hub, "/bin/cat", "/usr/local/bin/hubctl")
        require(commandes_hubctl(usage) == self.verbes, "usage du hubctl installé différent du source")
        self.sim = image(hub, "/usr/local/bin/gnss-sim", "--help", codes=(0, 1, 2))
        self.ppp = image(hub, "/usr/local/bin/gnss-ppp", "--help", codes=(0, 1, 2))
        self.vbs = image(vbsd, "/usr/local/bin/vbsd", "--help", codes=(0, 1, 2))
        require("gnss-sim" in self.sim and "gnss-ppp" in self.ppp and "vbsd" in self.vbs,
                "aide d'un programme absente")

    def programme(self, mots, service=None):
        nom, *args = mots
        if nom in SUPPORT:
            require(service == "db", "programme PostgreSQL hors du service db")
            if not self.statique:
                options(args, image(self.pg, nom, "--help"))
            return
        require(nom in CLI or nom == "vbsd", f"programme non reconnu {nom}")
        if service:
            require(nom in CLI and service in {"backoffice", CLI[nom]},
                    f"{nom} hors du service attendu")
        require(nom == "vbsd" or nom in self.binaires, f"{nom} absent du Dockerfile")
        if self.statique and nom != "hubctl":
            return
        if nom == "vbsd":
            options(args, self.vbs)
        elif nom == "hubctl":
            if not args:
                return
            cle = tuple(args[:2 if args[0] == "user" else 1])
            require(cle in self.verbes, "sous-commande hubctl absente")
            options(args, self.verbes[cle])
        elif nom == "gnss-sim":
            if args:
                require(any(re.search(r"^(?:gnss-sim )?" + re.escape(args[0]) + r"\b", choix.strip())
                            for choix in self.sim.replace("usage : ", "").split("|")),
                        f"commande du simulateur absente {args[0]}")
                options(args[1:], self.sim if args[0] == "flotte" else "")
        else:
            require(args and args[0] in ("record", "survey", "post", "ppk", "convert"),
                    "sous-commande de gnss-ppp non reconnue")
            verbe = args[0]
            if verbe == "record":
                require(litteral(verbe, self.ppp), f"gnss-ppp {verbe} absent")
            # Les options acceptées dépassent parfois l'aide abrégée. Chaque
            # analyse doit atteindre la sentinelle sans ouvrir de fichier.
            flags = []
            for i, mot in enumerate(args[1:], 1):
                if mot.startswith("-"):
                    require(i + 1 < len(args) and not args[i+1].startswith("--"),
                            f"valeur manquante pour {mot}")
                    flags.append(mot)
            require(verbe != "record" or not flags, "record attend des arguments positionnels")
            if verbe != "record":
                sortie = image(self.hub, "/usr/local/bin/gnss-ppp", verbe,
                               "--fin-essai", "1", codes=(1,))
                require("option inconnue" in sortie and "--fin-essai" in sortie,
                        f"gnss-ppp {verbe} absent")
            for flag in flags:
                require(re.fullmatch(r"--[a-z][a-z0-9-]*", flag) and flag != "--fin-essai",
                        "option PPP mal formée")
                sortie = image(self.hub, "/usr/local/bin/gnss-ppp", verbe, flag,
                               "1", "--fin-essai", "1", codes=(1,))
                require(re.search(r"option inconnue\s*:?\s*--fin-essai\b", sortie),
                        f"gnss-ppp {verbe} refuse {flag}")

    def docker(self, mots):
        args = mots[1:]
        require(args, "commande Docker incomplète")
        if args[0] != "compose":
            if self.statique:
                return
            n = 2 if args[0] in ("image", "system") else 1
            require(len(args) >= n and all(re.fullmatch("[a-z-]+", x) for x in args[:n]),
                    "sous-commande Docker absente")
            aide = run("docker", *args[:n], "--help")
            require("docker " + " ".join(args[:n]) in aide, "commande Docker inconnue")
            options(args[n:], aide)
            return
        args = args[1:]
        if not args:
            if not self.statique:
                run("docker", "compose", "--help")
            return
        while args and args[0].startswith("-"):
            require(len(args) > 1 and args[0] == "--profile" and args[1] in self.profils,
                    "option globale ou profil Compose inconnu")
            if not self.statique:
                options(args[:1], run("docker", "compose", "--help"))
            args = args[2:]
        require(args and re.fullmatch("[a-z]+", args[0]), "verbe Compose manquant")
        verbe, *args = args
        if not self.statique:
            aide = run("docker", "compose", verbe, "--help")
            require(litteral("docker compose " + verbe, aide), f"verbe Compose inconnu {verbe}")
        while args and args[0].startswith("-"):
            flag = args.pop(0)
            if not self.statique:
                options([flag], aide)
            if flag in ("--tail", "--since", "--until"):
                require(args and not args[0].startswith("-"), f"valeur manquante {flag}")
                args.pop(0)
        if verbe == "exec":
            require(len(args) >= 2 and args[0] in self.services, "service ou commande exec absent")
            if args[1] == "sh" and args[2:3] == ["-c"]:
                pass  # commande écrite pour le shell du conteneur : service contrôlé, contenu non lu
            elif args[1] == "sh" and len(args) > 2:
                require((args[0], args[2]) in self.montes, f"script absent du service {args[2]}")
            else:
                self.programme(args[1:], args[0])
        else:
            for service in args:
                if verbe == "cp" and ":" not in service:
                    continue
                require(service.split(":")[0] in self.services, f"service Compose inconnu {service}")

    def verifier(self, nature, mots):
        nom, *args = mots
        if self.statique and (nature in ("rtkc-station", "rtkc-station-master", "rtkc-pare-feu")
                              or (nature == "hôte" and (nom != "make" or args[:2] != ["-C", "c/rtkc-hub"]))):
            return
        if nature in ("rtkc-station", "rtkc-station-master"):
            exe = str(self.station / nature)
            if args == ["--version"]:
                require(re.search(r"\d+\.\d+", run(exe, "--version")), "version absente")
            else:
                options(args, run(exe, "--help", codes=(0, 2)))
        elif nature == "rtkc-pare-feu":
            aide = run(sys.executable, "-B", "deploy/pare-feu/rtkc-pare-feu", "--help")
            options(args, aide)
            if args and not args[0].startswith("-"):
                choix = re.search(r"\{([\w,-]+)\}", aide)
                require(choix and args[0] in choix[1].split(","), "commande pare-feu inconnue")
        elif nature == "installé":
            require(nom in self.binaires, "programme absent " + nom)
        elif nature == "docker":
            self.docker(mots)
        elif nature == "script":
            p = ROOT / nom
            if nom.startswith("tools/") and not p.is_file():
                p = ROOT / "c/rtkc-hub" / nom
            require(p.resolve().is_relative_to(ROOT) and p.is_file(), f"script absent {nom}")
            contenu = p.read_text(encoding="utf-8")
            code = "\n".join(l for l in contenu.splitlines() if not l.lstrip().startswith("#"))
            if nom == "deploy/install.sh":
                code = "\n".join(l for l in code.splitlines() if l.strip().startswith("--") and ")" in l)
            if nom.endswith(".py") and ".add_argument(" in code:
                code = "\n".join(l for l in code.splitlines() if ".add_argument(" in l)
            options(args, code)
        elif nature in ("systemctl", "journalctl"):
            for mot in args:
                unite = mot.removeprefix("--unit=").removeprefix("-u=")
                if unite.startswith("rtkc-"):
                    fichier = unite if "." in unite else unite + ".service"
                    require(fichier in self.unites, f"unité absente {unite}")
            if not self.statique:
                aide = run(nom, "--help")
                if nom == "systemctl":
                    require(args and re.search(r"(?m)^\s+" + re.escape(args[0]) + r"(?:\s|$)", aide),
                            "verbe systemctl inconnu")
                options(args, aide)
        elif nature == "hôte":
            require(nom in HOST, "utilitaire non reconnu")
            if nom == "make" and args[:2] == ["-C", "c/rtkc-hub"]:
                dossier = ROOT / "c/rtkc-hub"
                cibles = [dossier / "Makefile", *dossier.glob("*.mk"), *dossier.glob("mk/*.mk")]
                require(len(args) == 3 and any(
                    re.search(r"(?m)^" + re.escape(args[2]) + ":",
                              f.read_text(encoding="utf-8").replace("$(B)", "build"))
                    for f in cibles), "cible de construction du Hub absente")
            if self.statique:
                self.stats["make"] += 1
                return
            if nom in ("ssh", "scp"):
                aide = run(nom, "-?", codes=(1, 255))
                aide += " " + " ".join("-" + x for g in re.findall(r"\[-([a-zA-Z0-9]+)\]", aide) for x in g)
            elif nom == "apt-get":
                aide = run(nom, "--help")
                if "-y" in args:
                    run(nom, "-y", "--help")
                    aide += " -y"
            elif nom == "ip":
                aide = run(nom, "-help", codes=(0, 255))
                if "-4" in args:
                    run(nom, "-4", "-help", codes=(0, 255))
                    aide += " -4"
            elif nom == "hostname":
                aide = run(nom, "--help", codes=(0, 255))
            elif nom == "curl":
                aide = run(nom, "--help", "all")
            else:
                aide = run(nom, "--help", codes=(0, 1))
            options(args, aide)
        else:
            self.programme(mots)
        self.stats[nature] += 1

    def contre_exemples(self):
        # Vérifier aussi l'extraction. Un exemple non lu ne doit pas compter comme rejeté.
        erreurs = (
            "docker compose exec backoffice hubctl user absent",
            "docker compose exec backoffice hubctl purge --generer",
            "docker compose exec db hubctl purge",
            "docker compose exec backoffice programme-inconnu",
            "docker compose logs --tail",
            "docker compose up -d service-inconnu",
            "docker compose --profile profil-absent build vbsd",
            chr(96) + "make -C c/rtkc-hub cible-absente" + chr(96),
            "sudo ./deploy/install.sh --nom-ntri",
            "scripts/aucun-outil-rtkc.sh",
            "sudo systemctl status rtkc-hub-inconnu.timer",
            "journalctl -u rtkc-station-absente",
            "systemctl start rtkc-pare-feu-inconnu.service",
        )
        if not self.statique:
            erreurs += (
                "docker compose exec ppp gnss-ppp survey --option-absente 1",
                "docker compose exec ppp gnss-ppp post --antenna",
                "docker compose exec ppp gnss-ppp survey --base 1",
                "docker compose exec db pg_dump --option-absente",
                "docker compose logs --option-absente db",
                "gnss-sim commande-absente",
                "vbsd --option-absente",
                "rtkc-station --option-absente",
                "rtkc-pare-feu absent",
            )
        exemple_dockerfile = "RUN cp mh-test /out/test && cp mh-sauvegarde mh-sauvegarde-sql /out/"
        require(programmes(exemple_dockerfile) == {"test", "mh-sauvegarde", "mh-sauvegarde-sql"},
                "copie groupée ou alias du Dockerfile mal lu")
        for exemple in erreurs:
            trouves = list(extraits(exemple))
            require(len(trouves) == 1, "exemple non détecté " + exemple)
            _, nature, mots = trouves[0]
            try:
                self.verifier(nature, mots)
            except ValueError:
                continue
            raise ValueError("exemple erroné accepté " + exemple)
        print(f"{len(erreurs)} contre-exemples rejetés")

    def examiner(self):
        erreurs = 0
        for p in fichiers():
            t = p.read_text(encoding="utf-8")
            for unite in re.findall(r"(?<![\w-])rtkc-[\w-]+\.(?:service|path|timer|socket)\b", t):
                if unite not in self.unites:
                    print(f"{p.relative_to(ROOT)} — unité absente {unite}", file=sys.stderr)
                    erreurs += 1
            if p.name == "serveur.js":
                liste = re.search(r"var NOMS = \{(.*?)\};", t, re.S)
                require(liste, "liste des services Vigie introuvable")
                noms = re.findall(r'([\w-]+)"?:\s*\[', liste[1])
                require(noms and set(noms) <= self.services, "service Vigie absent de Compose")
            if p.suffix == ".c":
                t = "\n".join(l if "docker compose " in l or "sudo systemctl " in l else ""
                              for l in t.splitlines())
            for n, nature, mots in extraits("\n".join(lignes(t)), p.suffix != ".md", self.binaires):
                if (p.name == "RACCORDEMENT-RTKBASE.md" and mots[0] == "scripts/station-raccordement.sh"
                        and "il n'est pas dans ce dépôt" in t):
                    self.externes.add(mots[0])
                    continue
                if p.name == "22-etat-moteur-reseau.md" and nature == "gnss-vrs":
                    self.externes.add(nature)
                    continue
                try:
                    self.verifier(nature, mots)
                except (ValueError, OSError, subprocess.TimeoutExpired) as e:
                    print(f"{p.relative_to(ROOT)}:{n} {nature} — {e}", file=sys.stderr)
                    erreurs += 1
        if self.externes:
            print("Programmes externes non vérifiés", ", ".join(sorted(self.externes)))
        for nom in ("hubctl", "docker", "gnss-sim", "gnss-ppp", "vbsd", "script", "systemctl"):
            require(self.stats[nom], f"aucune occurrence vérifiée pour {nom}")
        print(f"{sum(self.stats.values())} contrôles réussis, erreurs = {erreurs}", dict(self.stats))
        if not erreurs:
            self.contre_exemples()
        return int(erreurs != 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sans-docker", action="store_true", help="contrôles statiques de la CI")
    parser.add_argument("--hub", help="image Hub déjà construite localement")
    parser.add_argument("--vbsd", help="image du VBS déjà disponible localement")
    parser.add_argument("--station", type=Path,
                        help="dossier local des deux programmes Station de confiance")
    opts = parser.parse_args()
    fournis = (opts.hub, opts.vbsd, opts.station)
    if opts.sans_docker and any(fournis):
        parser.error("--sans-docker est incompatible avec les images et les programmes installés")
    if not opts.sans_docker and not all(fournis):
        parser.error("--hub, --vbsd et --station sont requis pour la vérification complète")
    try:
        sys.exit(Controle(opts.hub, opts.vbsd, opts.station.resolve() if opts.station else None).examiner())
    except (ValueError, OSError, subprocess.TimeoutExpired) as erreur:
        sys.exit(str(erreur))
