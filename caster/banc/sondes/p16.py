# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time, subprocess, os
c = Caster("p16", fichiers_banc(**{"caster.yaml": YAML_MIN}), port=26100)
out = open(c.dir / "sortie.txt", "wb")
p = subprocess.Popen([REF, "-c", str(c.dir / "caster.yaml")], cwd="/tmp", stdout=out, stderr=subprocess.STDOUT)
time.sleep(1); print("cwd=/tmp : vivant", p.poll() is None, "code", p.returncode); p.terminate(); p.wait()
print(open(c.dir / "sortie.txt").read()[:300]); print((c.dir/"caster.log").exists(), os.path.exists("/tmp/caster.log"))
# relatif au fichier yaml : dossier yaml différent de cwd, mais cwd contient les fichiers
