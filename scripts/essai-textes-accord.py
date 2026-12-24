#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Les textes du dépôt ne citent plus des fichiers absents ni des étapes qui ne tournent pas.

Trois contrôles, sans réseau et sans rien construire :

  1. les chemins de RETIRES n'existent pas dans le dépôt et ne sont plus cités dans les textes
     que lit un installateur : les pages .md, deploy/, scripts/, .github/ et docker-compose*.yml
     (hors CHANGELOG.md, qui raconte le passé). Les commentaires du code (c/, c_port/, crates/,
     espace-rover/) ne sont pas contrôlés ici ;
  2. l'en-tête de .github/workflows/c23-preuves.yml nomme les cibles « make » que la tâche
     « rapides » lance vraiment, et ne présente pas comme lancée une cible qui ne l'est pas ;
  3. quelques commentaires corrigés ne reviennent pas à leur ancienne forme.

    python3 scripts/essai-textes-accord.py [racine]    # code 1 au premier écart
"""
import re
import subprocess
import sys
from pathlib import Path

# Fichiers ou dossiers cités autrefois, absents de ce dépôt.
RETIRES = (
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
DOSSIERS = ("deploy/", "scripts/", ".github/")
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
)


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


def preuves_c23(racine):
    """L'en-tête du flux et les étapes de la tâche « rapides » disent la même chose."""
    texte = (racine / ".github/workflows/c23-preuves.yml").read_text(encoding="utf-8")
    entete = texte.split("\non:\n", 1)[0]
    m = re.search(r"(?ms)^  rapides:\n(.*?)^  [a-z]+:\n", texte.split("\njobs:\n", 1)[1])
    if not m:
        return ["c23-preuves.yml : tâche « rapides » introuvable"]
    lancees = set(re.findall(r"run: make -C c/rtkc-hub (?:-j\S+ )?([a-z-]+)", m.group(1)))
    # La partie de l'en-tête qui parle de « rapides » : jusqu'à la puce suivante.
    bloc = re.search(r"(?s)« rapides ».*?(?=\n#   - «|\n#\n)", entete)
    if not bloc:
        return ["c23-preuves.yml : l'en-tête ne décrit pas la tâche « rapides »"]
    dit = " ".join(l.lstrip("# ") for l in bloc.group(0).split("\n"))
    ecarts = []
    for cible in sorted(lancees):
        if f"make {cible}" not in dit and cible != "normes":
            ecarts.append(f"c23-preuves.yml : l'en-tête ne nomme pas « make {cible} », que la tâche lance")
    for cible in re.findall(r"make ([a-z-]+)", dit):
        if cible in lancees:
            continue
        phrase = re.search(r"[^.;:]*make " + re.escape(cible) + r"[^.;:]*", dit).group(0)
        if "n'est pas lancé" not in phrase:
            ecarts.append(f"c23-preuves.yml : l'en-tête annonce « make {cible} », que la tâche ne lance pas")
    return ecarts


def anciens_textes(racine):
    ecarts = []
    for f, texte, pourquoi in ANCIENS:
        if texte in (racine / f).read_text(encoding="utf-8"):
            ecarts.append(f"{f} : « {texte} » est revenu ({pourquoi})")
    # Le commentaire de l'essai d'installation ne parle d'un proxy réel du caster que s'il y en a un.
    caster = (racine / "deploy/caster/caster.yaml").read_text(encoding="utf-8")
    proxy_actif = any(l.startswith("proxy:") for l in caster.split("\n"))
    ci = (racine / "scripts/ci-installation.sh").read_text(encoding="utf-8")
    if not proxy_actif and re.search(r"(?m)^#.*(Le proxy crtk\.net du caster est|a un proxy vers un flux réel)", ci):
        ecarts.append("scripts/ci-installation.sh : le commentaire annonce un proxy réel que caster.yaml n'a pas")
    return ecarts


def main():
    racine = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent).resolve()
    ecarts = chemins_retires(racine, suivis(racine)) + preuves_c23(racine) + anciens_textes(racine)
    for e in ecarts:
        print(e)
    print(f"textes d'accord : {len(RETIRES)} chemins retirés, {len(ANCIENS) + 2} textes contrôlés, {len(ecarts)} écart(s)")
    return 1 if ecarts else 0


if __name__ == "__main__":
    sys.exit(main())
