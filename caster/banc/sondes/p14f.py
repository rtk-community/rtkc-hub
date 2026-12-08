# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
for val in ["no", "NO", "false", "y", "n", "off", "0", "Yes", "YES", "ON", "Off", "nope", "2", "TRUE", "tRue", "\"yes\"", "~", "\"\""]:
    y = YAML_MIN.replace("  - port: @ADMPORT@\n    ip: 127.0.0.1\n", "  - port: @ADMPORT@\n    ip: 127.0.0.1\n    no_adm: %s\n" % val)
    c = Caster("p14f", fichiers_banc(**{"caster.yaml": y}), port=25990); c.start(attendre=False); time.sleep(0.8)
    if c.proc.poll() is None:
        d, e = requete(c.port + 1, "GET /adm/api/v1/rtcm?user=admin&password=adminpw-banc HTTP/1.1\r\n\r\n")
        print("no_adm: %s ->" % val, d.split(b"\r\n")[0])
    else:
        print("no_adm: %s -> arrêt code %s" % (val, c.proc.returncode), c.sortie().splitlines()[:1])
    c.stop()
