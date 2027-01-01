#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Un seul enregistrement utile par fichier. Les commentaires fixent la taille en octets."""
from pathlib import Path
import subprocess
import sys
import tempfile

racine = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(racine / "tests"))
import service as s

MIO = 1024 * 1024
MAXIMUM = 16 * MIO
PROGRAMME = str(racine / "build/test/caster")
CONFIG = s.config_filtre("rover_auth_file: rover.auth\nhost_auth_file: host.auth\nblocklist_file: blocklist\n")
CONTENU = {"source.auth": s.AUTH.splitlines()[0] + "\n", "host.auth": "# essai\n",
           "rover.auth": "public:*\n", "blocklist": "127.0.0.1/32 -1\n"}


def regler(fichier, nombre):
    # Des commentaires courts, puis un enregistrement à la toute fin. Sa prise en compte
    # au redémarrage exclut une lecture limitée aux premiers octets.
    fin = CONTENU[fichier.name].encode("ascii")
    blocs, reste = divmod(nombre - len(fin), 512)
    with fichier.open("wb") as sortie:
        for _ in range(blocs):
            sortie.write(b"#" + b"." * 510 + b"\n")
        if reste:
            sortie.write(b"#" * (reste - 1) + b"\n")
        sortie.write(fin)
    assert fichier.stat().st_size == nombre


def verifier(dossier, nom, taille):
    p = subprocess.run([PROGRAMME, "-c", "caster.yaml", "--check"], cwd=dossier,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15)
    attendu = int(taille > MAXIMUM)
    if p.returncode != attendu:
        raise AssertionError(f"{nom}, {taille} octets, code {p.returncode}, attendu {attendu}")
    print(nom, taille, "refusé" if attendu else "admis", flush=True)


def redemarrer(dossier):
    proc = s.lancer(PROGRAMME, [], str(dossier), [], s.PORT + 3)
    try:
        assert proc.poll() is None
        with s.cnx(s.PORT + 3) as base:
            base.sendall(b"SOURCE mdp-essai-un /BASE1\r\n\r\n")
            assert s.lire(base, jusqua=b"\r\n\r\n")[0].startswith(b"ICY 200 OK")
    finally:
        if proc.poll() is None:
            proc.terminate()
        try:
            proc.wait(5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise
        finally:
            proc.sortie.close()
    assert proc.returncode == 0
    print("Démarrage et source de fin de fichier vérifiés.")


def main():
    with tempfile.TemporaryDirectory() as d:
        dossier = Path(d)
        (dossier / "caster.yaml").write_text(CONFIG, encoding="utf-8")
        (dossier / "sourcetable.dat").write_text(s.SOURCETABLE, encoding="utf-8")
        for nom, texte in CONTENU.items():
            (dossier / nom).write_text(texte, encoding="ascii")
        verifier(dossier, "témoin", 0)
        for nom, texte in CONTENU.items():
            for taille in (4 * MIO + 1, MAXIMUM - 1, MAXIMUM, MAXIMUM + 1):
                regler(dossier / nom, taille)
                verifier(dossier, nom, taille)
            (dossier / nom).write_text(texte, encoding="ascii")
        regler(dossier / "source.auth", MAXIMUM)
        redemarrer(dossier)
        redemarrer(dossier)


if __name__ == "__main__":
    main()
