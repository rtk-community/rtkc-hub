# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercice minimal sur fichiers jetables, sans Docker."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as dossier:
    rep = Path(dossier)
    copie, dest = rep / "hub-20261230-1200.sql.gz", rep / "resultat.json"
    programme = Path(__file__).with_name("rapport-restauration.py")
    copie.write_bytes(b"contenu personnel")
    sha = hashlib.sha256(copie.read_bytes()).hexdigest()

    def bilan(*args, valide=True):
        p = subprocess.run([sys.executable, programme, dest, copie, "1.0.0", "100", "160", *args],
                           capture_output=True, check=False)
        assert (p.returncode == 0) == valide, p.stderr
        assert 'personnel' not in dest.read_text() and str(rep) not in dest.read_text()
        return json.loads(dest.read_text())

    original = bilan()
    assert original["sha256"] == sha and not original["integrite"]
    controle = ["--attendu", sha]
    copie.write_bytes(b"autre")
    assert bilan(*controle, valide=False) == original
    assert bilan(*controle, "--sante", "33", "--mobile", "45", valide=False) == original
    copie.write_bytes(b"contenu personnel")
    assert bilan(*controle)["integrite"]
    base = bilan(*controle, "--sante", "33")
    assert base["restauration_s"] == 33 and base["corrections_s"] is None
    assert bilan(*controle, "--mobile", "15", valide=False) == base
    assert bilan(*controle, "--sante", "33", "--mobile", "45")["corrections_s"] == 45
