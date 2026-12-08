# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
for nom, auth, user in [("clé = admin_user", "boss:autre:pwb\n", "boss"), ("utilisateur = admin_user", "X:boss:pwb\n", "boss"),
                        ("clé admin_user, user=champ 2", "boss:autre:pwb\n", "autre"), ("sans admin_user dans la conf", "admin:admin:pwb\n", "admin")]:
    y = YAML_MIN.replace("admin_user: admin", "admin_user: boss") if "sans" not in nom else YAML_MIN.replace("admin_user: admin\n", "")
    c = Caster("p18", fichiers_banc(**{"caster.yaml": y, "source.auth": auth}), port=26300)
    c.start()
    d, e = requete(c.port + 1, "GET /adm/api/v1/rtcm?user=%s&password=pwb HTTP/1.1\r\n\r\n" % user)
    print("%-32s user=%-6s -> %s" % (nom, user, d.split(b"\r\n")[0]))
    c.stop()
