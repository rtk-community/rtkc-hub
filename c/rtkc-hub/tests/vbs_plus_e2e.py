#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Vigie et Hub C réels, PostgreSQL jetable, observations VBS+ factices locales.

Depuis c/rtkc-hub, avec PostgreSQL, Node 20+, Playwright et Chromium déjà installés,
au moins 1 300 Mio et 2 cœurs disponibles pour tester les deux seuils :
  bash tools/base_jetable.sh python3 -IB tests/vbs_plus_e2e.py \
    --main /chemin/ancien/mh-backoffice --c build/mh-backoffice \
    --conflit build/vbs-plus-conflit --captures /tmp/captures
Un dossier neuf par essai. Aucun service existant, aucun téléchargement.
L’option --valgrind contrôle les deux phases du candidat sous Memcheck.
"""
import argparse
import json
import os
from pathlib import Path
import secrets
import shlex
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / "tools"))
import essai_premier_mdp as socle  # noqa: E402


def verifier_audit(chemin, url, db):
    """Le fichier à partager est en 0640, les archives du Hub en 0600."""
    usagers = {role: int(socle.psql(url, db, f"SELECT id FROM users WHERE username='{role}'"))
               for role in ("admin", "operator")}
    precedent = None
    for i, role in enumerate(("admin", "admin", "operator", "admin"), 1):
        trace = chemin if i == 4 else chemin.with_name(f"{chemin.name}.audit.{i}")
        if trace.is_symlink() or trace.stat().st_mode & 0o777 != (0o640 if i == 4 else 0o600):
            raise AssertionError("droits incorrects pour les traces ou le réglage courant")
        doc = json.loads(trace.read_text())
        if (doc["schema"] != "rtkc.vbsplus.desired/1" or doc["actor_id"] != usagers[role]
                or doc["epoch"] <= 0 or doc["confirmed"] != (i == 2)
                or doc["budget_override"] != (i == 2)
                or doc["before"]["revision"] != i - 1 or doc["after"]["revision"] != i
                or (precedent and doc["before"] != precedent)):
            raise AssertionError(f"journal incorrect, révision {i}")
        if i == 2:
            budget = doc["control"]["budget"]
            if not budget["overridden"] or budget["memory_percent"] <= 90:
                raise AssertionError("dépassement du budget non journalisé")
        precedent = doc["after"]
    conseil = chemin.with_name(chemin.name + ".recommendations")
    if conseil.is_symlink() or conseil.stat().st_mode & 0o777 != 0o640:
        raise AssertionError("droits incorrects pour le journal des recommandations")
    premier = conseil.with_name(conseil.name + ".audit.1")
    if premier.is_symlink() or premier.stat().st_mode & 0o777 != 0o600:
        raise AssertionError("droits incorrects pour le premier conseil archivé")
    doc = json.loads(premier.read_text())
    if (doc["schema"] != "rtkc.engines.recommendations/1" or doc["actor_id"] != usagers["admin"]
            or doc["epoch"] <= 0 or doc["before"]["recommendations"]["rtk_network"] is not None
            or doc["after"]["recommendations"]["rtk_network"] != "vbs-plus"
            or doc["after"]["recommendation_revision"] != 1):
        raise AssertionError("audit de changement de conseil incomplet")
    retrait = json.loads(conseil.read_text())
    if (retrait["schema"] != "rtkc.engines.recommendations/1" or retrait["actor_id"] != usagers["admin"]
            or retrait["epoch"] < doc["epoch"] or retrait["before"] != doc["after"]
            or retrait["after"]["recommendations"] != doc["before"]["recommendations"]
            or retrait["after"]["recommendation_revision"] != 2):
        raise AssertionError("audit de retrait du conseil incomplet")
    print("OK    audit continu, acteurs, dates, avant/après, confirmation, dérogation, "
          "recommandation et droits 0640/0600", flush=True)


def jouer(binaire, nom, captures, conflit, valgrind=False):
    """Chaque phase dispose de sa base et de son espace de travail isolés."""
    url = os.environ.get("MH_PUB_DB_URL", "")
    if urlsplit(url).hostname != "127.0.0.1" or not urlsplit(url).port:
        raise RuntimeError("lancer dans la base locale de tools/base_jetable.sh")
    repertoire = Path(socle.psql(url, "postgres", "SHOW data_directory"))
    if not repertoire.match("base-jetable.??????/donnees"):
        raise RuntimeError("l’instance PostgreSQL attendue doit être jetable")
    db = "banc_vbsp_" + secrets.token_hex(8)
    socle.psql(url, "postgres", "CREATE DATABASE " + db)
    with tempfile.TemporaryDirectory(prefix="vigie-vbsp-") as tmp:
        racine = Path(tmp)
        observation, config = racine / "observation", racine / "configuration"
        observation.mkdir(mode=0o750)
        config.mkdir(mode=0o700)
        chemin = config / "desired.json"
        if valgrind:
            controle = racine / "memcheck"
            controle.write_text("#!/bin/sh\nexec valgrind --leak-check=full --show-leak-kinds=definite,indirect "
                                "--errors-for-leak-kinds=definite,indirect --error-exitcode=97 "
                                + shlex.quote(str(binaire)) + "\n")
            controle.chmod(0o700)
            binaire = controle
        secret = "Banc-" + secrets.token_hex(14)
        # Coût estimé NEAR + VBS+ = 1 040 Mio. Les limites ne relèvent jamais
        # la capacité machine. Pour tester les deux seuils, disposer d’au moins
        # 1 300 Mio et de 2 cœurs dans l’environnement de cette recette.
        plafonds = {} if nom == "avant" else {
            "MH_ENGINE_MEMORY_MIB": "1300" if nom == "avertissement" else "1100",
            "MH_ENGINE_CPU_MILLI": "2000",
        }
        hub = socle.Hub(binaire, url, db, racine / "hub", {
            **plafonds,
            "ADMIN_PASSWORD": secret,
            "MH_VBS_PLUS_STATE": str(observation / "state.json"),
            "MH_VBS_PLUS_CONFIG": str(chemin),
        })
        try:
            if not hub.attendre():
                raise RuntimeError("le hub local ne démarre pas")
            commande = ["node", str(ICI / "vbs_plus_e2e.cjs"), nom, str(hub.port),
                        str(observation), str(captures), str(socle.pg_bin() / "psql"),
                        str(urlsplit(url).port), db, str(conflit)]
            subprocess.run(commande, check=True, timeout=600 if valgrind else 240, cwd=racine,
                           env={**os.environ, "TZ": "UTC", "BANC_VBSP_MDP": secret})
            if nom == "apres":
                verifier_audit(chemin, url, db)
        finally:
            code = hub.arreter()
            journal = hub.texte()
            if valgrind:
                if "ERROR SUMMARY: 0 errors" not in journal:
                    raise RuntimeError("Valgrind ne confirme pas l’absence d’erreur")
                print("OK    Valgrind, aucune erreur sur le Hub candidat", flush=True)
            if code or any(x in journal for x in ("AddressSanitizer", "runtime error:", secret)):
                raise RuntimeError("arrêt, assainisseur ou confidentialité du journal à vérifier")
        print(f"OK    {nom} — arrêt du Hub et journal vérifiés", flush=True)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--main", type=Path, help="comparaison supplémentaire avec le programme de référence")
    cli.add_argument("--conflit", type=Path, required=True, help="contrôle C de la déclaration fictive")
    cli.add_argument("--c", required=True, type=Path, help="programme candidat")
    cli.add_argument("--captures", required=True, type=Path, help="nouveau dossier de sortie")
    cli.add_argument("--valgrind", action="store_true", help="contrôler le Hub candidat avec Memcheck")
    args = cli.parse_args()
    captures = args.captures.resolve()
    captures.mkdir(parents=True, exist_ok=False)
    conflit = args.conflit.resolve(strict=True)
    if args.main:
        jouer(args.main.resolve(strict=True), "avant", captures, conflit)
    for nom in ("avertissement", "apres"):
        jouer(args.c.resolve(strict=True), nom, captures, conflit, args.valgrind)


if __name__ == "__main__":
    main()
