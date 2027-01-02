#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Les textes du dépôt ne citent plus des fichiers absents ni des étapes qui ne tournent pas.

Six contrôles, sans réseau et sans rien construire :

  1. les chemins de RETIRES n'existent pas dans le dépôt et ne sont plus cités dans les textes
     que lit un installateur : les pages .md, deploy/, scripts/, .github/ et docker-compose*.yml
     (hors CHANGELOG.md, qui raconte le passé). Les commentaires du code (c/, c_port/, crates/,
     espace-rover/) ne sont pas contrôlés ici ;
  2. tout fichier du projet cité dans une page .md (chemin complet, ou nom seul d'une page .md)
     existe, sauf la liste ABSENTS_DITS, qui donne la raison de chaque exception. Les journaux de
     portage (JOURNAUX) et les commentaires de deploy/, scripts/ et .github/ ne sont pas
     contrôlés ainsi : le contrôle 1 seul les couvre ;
  3. l'en-tête de .github/workflows/c23-preuves.yml nomme les cibles « make » que la tâche
     « rapides » ou « suite » lance vraiment, ne présente pas comme lancée une cible qui ne l'est pas, et dit
     combien de tâches partent à la main ;
  4. quelques textes corrigés ne reviennent pas à leur ancienne forme ;
  5. le flux « Liens internes » part bien quand un des fichiers contrôlés ici change ;
  6. docs/compatibilite.md et sa version anglaise listent les mêmes couples Station et hub (mêmes
     versions, mêmes dates, mêmes essais), chaque couple essayé donne une date et un lien vers
     l'essai, et les pages d'accueil y mènent.

    python3 scripts/essai-textes-accord.py [racine]    # code 1 au premier écart
    python3 scripts/essai-textes-accord.py --essai     # le contrôle 6 voit-il une langue oubliée ?
"""
import posixpath
import re
import subprocess
import sys
import tempfile
from pathlib import Path

# Fichiers ou dossiers cités autrefois, absents de ce dépôt.
RETIRES = (
    ".github/workflows/securite-station.yml",
    "fuzz/fuzz_targets",
    "fuzz/regressions",
    "docs/vbs.md",
    "patches/caster",
    "docs/audit-casters-concurrents.md",
    "docs/conception/anti-minage.md",
    "docs/conception/meteo-sources.md",
    "docs/ginan-ppp-ssr-regional.md",
    "docs/hub-c/PASSATION-page-etat-langues.md",
    "docs/hub-c/suivi.md",
    "docs/maquettes/station-accueil",
    "docs/migration-c/bascule",
    "docs/validation/endurance.md",
    "docs/base-ssr/modeles-multi-recepteurs.md",
    "docs/station/PLAN.md",
    "docs/api-developpeurs/PLAN.md",
)
# Jamais ouverts (salle blanche, relevés figés) ; CHANGELOG.md raconte le passé ; ce fichier cite
# lui-même les chemins qu'il cherche.
EXCLUS = ("caster/", "c_port/caster/", "patches/", "c/rtkc-hub/tests/reference-rust/")
PASSES = ("CHANGELOG.md", "scripts/essai-textes-accord.py")
# Textes contrôlés : les pages .md partout, et tout fichier de ces dossiers.
DOSSIERS = ("deploy/", "scripts/", ".github/", "tiers/vbsd/", "tiers/ginan/")
# Règles de salle blanche et règles du port : elles nomment exprès des chemins absents d'ici.
INTERDITS = {
    "c_port/REGLES.md": ("docs/vbs.md", "patches/caster"),
    "c/rtkc-net/SALLE-BLANCHE.md": ("docs/vbs.md",),
    "scripts/liens.py": ("docs/vbs.md",),
    "scripts/audit-liens.py": ("docs/vbs.md",),
    "scripts/tiers_compiles.py": ("docs/vbs.md",),
}
# Chemin écrit sans le dossier c/rtkc-hub devant lui : il ne mène nulle part depuis la racine.
COURTS = (("docs/guides/meteo-altitude-ign.md",
           re.compile(r"(?<![\w/])(tests/test_meteo_alt\.c|fuzz/fuzz_meteo_alt\.c|mk/meteo_alt\.mk)")),)
# (fichier, texte qui ne doit plus s'y trouver, pourquoi)
ANCIENS = (
    ("deploy/install.sh", "serveur serveur", "mot doublé"),
    ("deploy/install.ps1", "Raspberry Pi serveur", "phrase cassée"),
    ("docker-compose.yml", "rapport d'audit", "renvoi à un rapport qui n'est pas dans le dépôt"),
    ("docs/architecture.md", "caster d'origine (+patch)", "le caster livré est celui du projet"),
    ("docs/architecture.md", "proxy à la demande", "le caster n'ouvre aucun flux à la demande"),
    ("docs/architecture.md", "Rust** pour tout le code nouveau", "le code nouveau est en C23"),
    ("docs/manuel/fr/manuel.md", "Station (en préparation)", "le calcul est raccordé"),
    ("docs/manuel/fr/manuel.md", "S2 est maintenant raccordé", "nom d'étape interne"),
    ("docs/manuel/fr/manuel.md", "contrôle documentaire S4", "nom d'étape interne"),
    ("docs/manuel/fr/manuel.md", "aucun constat n'est encore branché", "le constat est émis"),
    ("docs/manuel/en/manual.md", "(S2 preparation)", "nom d'étape interne"),
    ("docs/manuel/en/manual.md", "S2 is now connected", "nom d'étape interne"),
    ("docs/manuel/en/manual.md", "S4 documentation check", "nom d'étape interne"),
    ("docs/manuel/en/manual.md", "findings are not yet wired", "le constat est émis"),
    ("docs/manuel/en/manual.md", "wner's decision", "note de travail"),
    ("docs/manuel/en/manual.md", "(decision of ", "note de travail"),
    ("docs/manuel/en/manual.md", "competitive audit", "note de travail"),
    ("docs/compatibilite.md", "Aucun message ne dit", "la Station peut dire que le hub est trop ancien"),
    ("docs/compatibilite.en.md", "no message says", "la Station peut dire que le hub est trop ancien"),
    ("docs/compatibilite.md", "n'a pas\nà être reliée de nouveau", "jamais essayé"),
    ("docs/compatibilite.en.md", "does not\nneed to be linked again", "jamais essayé"),
)

# Pages non contrôlées par pages_citees : journaux de portage et rapports datés, qui citent des
# centaines d'anciens chemins, et la fiche d'une machine d'essai.
JOURNAUX = ("c_port/", "tiers/", "c/rtkc-net/")
STATION = "dépôt rtkc-station, dit dans la page"
PRODUIT = "fichier ou dossier créé par l'utilisateur ou par un outil, jamais versionné"
# (page, chemin cité) : pourquoi un chemin absent peut y rester. Une exception devenue inutile est
# un écart : la liste ne peut que rétrécir sans bruit.
ABSENTS_DITS = {
    ("THIRD_PARTY.md", "c_port/station-antennes"): STATION,
    ("THIRD_PARTY.md", "c_port/station-reseau/gen_ui.py"): STATION,
    ("THIRD_PARTY.md", "c_port/station-majour/tests/g_mz_deflate.c"): STATION,
    ("crates/charte/polices/README.md", "c_port/station-reseau/gen_ui.py"): STATION,
    ("THIRD_PARTY.md", "deploy/rtkbase-54/antenne/AS-ANT3BCAL01_NONE.atx"): "la page dit qu'il est retiré",
    ("THIRD_PARTY.md", "tiers/sources"): PRODUIT,
    ("THIRD_PARTY.md", "c/rtkc-hub/static/vendor/echarts/echarts.min.js"): PRODUIT,
    ("THIRD_PARTY.md", "c/rtkc-hub/static/vendor/maplibre"): PRODUIT,
    ("THIRD_PARTY.md", "c/rtkc-hub/static/vendor/leaflet"): PRODUIT,
    ("THIRD_PARTY.md", "LICENSE.md"): "fichier du dépôt Natural Earth",
    ("android/README.md", "android/app/src/main/jniLibs"): PRODUIT,
    ("deploy/failover/README.md", "caster/serveur"): "deux mots, pas un chemin",
    ("docs/exploitation.md", "deploy/caster/tls"): PRODUIT,
    ("docs/manuel/fr/manuel.md", "deploy/caster/tls"): PRODUIT,
    ("docs/manuel/en/manual.md", "deploy/caster/tls"): PRODUIT,
    ("docs/images-epinglees.md", "notes.md"): "nom d'exemple dans une commande",
    ("docs/rover/flotte-simulee.md", "rapport-flotte.md"): PRODUIT,
}
# Règles de travail du projet, citées par une vingtaine de pages et gardées hors du dépôt public.
HORS_DEPOT = ("AGENTS.md",)


def suivis(racine):
    r = subprocess.run(["git", "-C", str(racine), "ls-files", "-z"], capture_output=True, check=True)
    return [f for f in r.stdout.decode("utf-8").split("\0") if f]


def chemins_retires(racine, fichiers):
    ecarts = []
    for c in RETIRES:
        if (racine / c).exists():
            ecarts.append(f"{c} existe : à retirer de RETIRES")
    for f in fichiers:
        if f in PASSES or f.startswith(EXCLUS):
            continue
        if not (f.endswith(".md") or f.startswith(DOSSIERS) or re.fullmatch(r"docker-compose[\w.-]*\.yml", f)):
            continue
        try:
            texte = (racine / f).read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        for n, ligne in enumerate(texte.split("\n"), 1):
            for c in RETIRES:
                if c in ligne and c not in INTERDITS.get(f, ()):
                    ecarts.append(f"{f}:{n} cite {c}, absent du dépôt")
    for f, motif in COURTS:
        for n, ligne in enumerate((racine / f).read_text(encoding="utf-8").split("\n"), 1):
            for m in motif.finditer(ligne):
                ecarts.append(f"{f}:{n} cite {m.group(1)} sans c/rtkc-hub/ : chemin introuvable")
    return ecarts


def pages_citees(racine, fichiers):
    """Chaque fichier du projet cité dans une page existe : depuis la racine, la page, docs/ ou c/rtkc-hub."""
    connus = set(fichiers)
    for f in fichiers:
        while "/" in f:
            f = f.rsplit("/", 1)[0]
            connus.add(f)
    noms = {f.rsplit("/", 1)[-1] for f in fichiers}
    sommets = sorted((c for c in connus if "/" not in c and c not in fichiers), key=len, reverse=True)
    # Un nom suivi de *, {, <, $ ou … est un modèle de nom, pas un fichier.
    chemin = re.compile(r"(?<![\w/.:~$}<>-])(?:\./)?((?:" + "|".join(map(re.escape, sommets))
                        + r")/[\w./-]*)([*{<$…]?)")
    nom = re.compile(r"(?<![\w/.…-])([\w-]+\.md)\b")
    ecarts, servies = [], set()
    for f in fichiers:
        if not f.endswith(".md") or f in PASSES or f.startswith(EXCLUS + JOURNAUX):
            continue
        ici = posixpath.dirname(f)
        for n, ligne in enumerate((racine / f).read_text(encoding="utf-8").split("\n"), 1):
            cites = [c.rstrip("./-") for c, modele in chemin.findall(ligne) if not modele]
            absents = [c for c in cites if "/build/" not in c + "/"
                       and not any(posixpath.normpath(posixpath.join(d, c)) in connus
                                   for d in ("", ici, "docs", "c/rtkc-hub"))]
            absents += [c for c in nom.findall(ligne) if c not in noms and c not in HORS_DEPOT]
            for c in absents:
                # La notice géographique décrit la fabrication historique du fond.
                # Déplacée octet pour octet, elle cite encore le chemin de cette version.
                if (f == "c/rtkc-hub/static/geo/SOURCES.md" and c == "crates/hub/static/index.html"
                        and "c/rtkc-hub/static/index.html" in fichiers):
                    continue
                if (f, c) in ABSENTS_DITS:
                    servies.add((f, c))
                else:
                    ecarts.append(f"{f}:{n} cite {c}, absent du dépôt")
    ecarts += [f"{f} : l'exception {c} ne sert plus, à retirer de ABSENTS_DITS"
               for f, c in ABSENTS_DITS if (f, c) not in servies]
    return ecarts


def preuves_c23(racine):
    """L'en-tête du flux et les étapes des tâches « rapides » et « suite » disent la même chose."""
    texte = (racine / ".github/workflows/c23-preuves.yml").read_text(encoding="utf-8")
    entete = texte.split("\non:\n", 1)[0]
    ecarts = []
    for tache in ("rapides", "suite"):
        m = re.search(rf"(?ms)^  {tache}:\n(.*?)^  [a-z]+:\n", texte.split("\njobs:\n", 1)[1])
        if not m:
            return [f"c23-preuves.yml : tâche « {tache} » introuvable"]
        lancees = set(re.findall(r"run: make -C c/rtkc-hub (?:-j\S+ )?([a-z-]+)", m.group(1)))
        # La partie de l'en-tête qui parle de la tâche : jusqu'à la puce suivante.
        bloc = re.search(rf"(?s)#   - « {tache} ».*?(?=\n#   - «|\n#\n)", entete)
        if not bloc:
            return [f"c23-preuves.yml : l'en-tête ne décrit pas la tâche « {tache} »"]
        dit = " ".join(l.lstrip("# ") for l in bloc.group(0).split("\n"))
        nommees = re.findall(r"make ([a-z-]+)", dit)
        for cible in sorted(lancees):
            if cible not in nommees and cible != "normes":
                ecarts.append(f"c23-preuves.yml : l'en-tête ne nomme pas « make {cible} », que la tâche « {tache} » lance")
        for cible in nommees:
            if cible in lancees:
                continue
            phrase = re.search(r"[^.;:]*make " + re.escape(cible) + r"(?![a-z-])[^.;:]*", dit).group(0)
            if "n'est pas lancé" not in phrase:
                ecarts.append(f"c23-preuves.yml : l'en-tête annonce « make {cible} », que la tâche « {tache} » ne lance pas")
    # Le commentaire de workflow_dispatch compte les tâches qui partent à la main.
    taches = re.split(r"(?m)^  (?=[a-z-]+:$)", texte.split("\njobs:\n", 1)[1])[1:]
    a_la_main = sum(1 for t in taches if "workflow_dispatch" in t or "github.event_name != 'schedule'" in t)
    mot = {1: "la tâche", 2: "les deux tâches", 3: "les trois tâches", 4: "les quatre tâches",
           5: "les cinq tâches", 6: "les six tâches"}.get(a_la_main)
    if mot is None or not re.search(r"(?m)^  # À la main .*: " + mot, texte):
        ecarts.append(f"c23-preuves.yml : {a_la_main} tâches partent à la main, le commentaire ne le dit pas")
    return ecarts


def declencheurs(racine, fichiers):
    """Le flux « Liens internes » part pour chaque fichier contrôlé ici (PR et main)."""
    texte = (racine / ".github/workflows/liens.yml").read_text(encoding="utf-8").split("\njobs:\n", 1)[0]
    listes = [re.findall(r'- "([^"]+)"', b) for b in re.findall(r'(?m)^    paths:\n((?:      - .*\n)+)', texte)]
    if len(listes) != 2:
        return ["liens.yml : deux listes paths attendues (pull_request et push)"]
    lus = [f for f in fichiers if not f.startswith(EXCLUS)
           and (f.endswith(".md") or f.startswith(DOSSIERS) or re.fullmatch(r"docker-compose[\w.-]*\.yml", f))]
    ecarts = []
    for quand, liste in zip(("pull_request", "push"), listes):
        # Motifs de GitHub : ** traverse les dossiers, * non.
        motif = re.compile("|".join(
            "".join({"**": ".*", "*": "[^/]*"}.get(m, re.escape(m)) for m in re.split(r"(\*\*|\*)", p))
            for p in liste))
        rates = [f for f in lus if not motif.fullmatch(f)]
        if rates:
            ecarts.append(f"liens.yml ({quand}) ne part pas pour {len(rates)} fichiers contrôlés, dont {rates[0]}")
    return ecarts


def anciens_textes(racine):
    ecarts = []
    for f, texte, pourquoi in ANCIENS:
        if texte in (racine / f).read_text(encoding="utf-8"):
            ecarts.append(f"{f} : « {texte} » est revenu ({pourquoi})")
    # Le socket Docker est monté tel quel : le commentaire ne promet pas de filtre.
    compose = (racine / "docker-compose.yml").read_text(encoding="utf-8")
    dit = " ".join(l.strip().lstrip("# ") for l in compose.split("\n") if l.strip().startswith("#"))
    if "- /var/run/docker.sock:" in compose and (
            "Le socket n'est pas filtré" not in dit or re.search(r"filtre du socket[^.]*prévu", dit)):
        ecarts.append("docker-compose.yml : le socket Docker est monté sans filtre, le commentaire doit le dire")
    # Le commentaire de l'essai d'installation ne parle d'un proxy réel du caster que s'il y en a un.
    caster = (racine / "deploy/caster/caster.yaml").read_text(encoding="utf-8")
    proxy_actif = any(l.startswith("proxy:") for l in caster.split("\n"))
    ci = (racine / "scripts/ci-installation.sh").read_text(encoding="utf-8")
    if not proxy_actif and re.search(r"(?m)^#.*(Le proxy crtk\.net du caster est|a un proxy vers un flux réel)", ci):
        ecarts.append("scripts/ci-installation.sh : le commentaire annonce un proxy réel que caster.yaml n'a pas")
    return ecarts


# Pages qui mènent au tableau des couples Station et hub.
VERS_COMPATIBILITE = {"README.md": "docs/compatibilite.md", "README.en.md": "docs/compatibilite.en.md",
                      "docs/contrat-api/README.md": "../compatibilite.md"}
# Ce qui ne se traduit pas dans une ligne du tableau : version, date, texte entre accents graves, lien.
COMMUN = re.compile(r"\b\d+\.\d+\.\d+(?:-rc\.\d+)?\b|\b\d\d/\d\d/20\d\d\b|`[^`]+`|\]\([^)]+\)")


def couples(racine):
    """Le tableau des couples : une date et un essai par couple essayé, les mêmes en deux langues."""
    ecarts, vus = [], []
    for page, non, oui in (("docs/compatibilite.md", "Non essayé", "Essayé "),
                           ("docs/compatibilite.en.md", "Not tested", "Tested ")):
        chemin = racine / page
        lignes = re.findall(r"(?m)^\| (?!---|Station \|)(.+) \|$",
                            chemin.read_text(encoding="utf-8") if chemin.is_file() else "")
        if not lignes:
            ecarts.append(f"{page} : aucun couple Station et hub")
        for ligne in lignes:
            cases = ligne.split(" | ")
            essai = cases[2] if len(cases) == 4 else ""
            date = re.search(r"\b\d\d/\d\d/20\d\d\b", essai)
            if essai != non and not (essai.startswith(oui) and date and re.search(r"\]\([^)]+\)", essai)):
                ecarts.append(f"{page} : « {cases[0]} » sans date ou sans lien vers l'essai, ni « {non} »")
        vus.append([" ".join(COMMUN.findall(" | ".join(ligne.split(" | ")[:3]))) for ligne in lignes])
    if len(vus[0]) != len(vus[1]):
        ecarts.append("docs/compatibilite.md et sa version anglaise n'ont pas le même nombre de couples")
    ecarts += [f"docs/compatibilite.md, couple {n} : « {fr} », mais « {en} » en anglais"
               for n, (fr, en) in enumerate(zip(*vus), 1) if fr != en]
    for page, lien in VERS_COMPATIBILITE.items():
        if f"]({lien})" not in (racine / page).read_text(encoding="utf-8"):
            ecarts.append(f"{page} ne mène pas à {lien}")
    return ecarts


def essai():
    """Le contrôle 6, sur une copie des pages : d'accord telles quelles, refusées dès qu'une langue change seule."""
    depot = Path(__file__).resolve().parent.parent
    pages = {f: (depot / f).read_text(encoding="utf-8")
             for f in ("docs/compatibilite.md", "docs/compatibilite.en.md", *VERS_COMPATIBILITE)}
    en = "docs/compatibilite.en.md"
    lignes = [l for l in pages[en].split("\n") if l.startswith("| ") and not l.startswith(("| ---", "| Station |"))]
    # Un chiffre changé dans chaque version, commit et date des colonnes Station et hub ; puis un couple en moins.
    cas = [(l, l[:m.start()] + str((int(m.group(0)) + 1) % 10) + l[m.end():])
           for l in lignes for m in re.finditer(r"\d(?=[^\d\s]*\s)", l[:l.index(" | ", l.index(" | ") + 3) + 1])]
    cas.append((lignes[-1] + "\n", ""))
    with tempfile.TemporaryDirectory() as tmp:
        for avant, apres in [("", ""), *cas]:
            for f, texte in pages.items():
                (Path(tmp) / f).parent.mkdir(parents=True, exist_ok=True)
                texte = texte.replace(avant, apres, 1) if f == en else texte
                (Path(tmp) / f).write_text(texte, encoding="utf-8")
            if bool(couples(Path(tmp))) != (avant != apres):
                print(f"essai : non vu dans la seule page anglaise : « {apres.strip() or 'couple retiré'} »"
                      if avant else "essai : les deux pages du dépôt ne sont pas d'accord")
                return 1
    print(f"essai : ok, {len(cas)} différences vues")
    return 0


def main():
    if "--essai" in sys.argv:
        return essai()
    racine = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent).resolve()
    fichiers = suivis(racine)
    ecarts = (chemins_retires(racine, fichiers) + pages_citees(racine, fichiers) + preuves_c23(racine)
              + anciens_textes(racine) + declencheurs(racine, fichiers) + couples(racine))
    for e in ecarts:
        print(e)
    print(f"textes d'accord : {len(RETIRES)} chemins retirés, {len(ANCIENS) + 3} textes contrôlés, "
          f"{len(ABSENTS_DITS)} exceptions dites, {len(ecarts)} écart(s)")
    return 1 if ecarts else 0


if __name__ == "__main__":
    sys.exit(main())
