# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
M = YAML_MIN
for nom, y in [("proxy sans host", M + "proxy:\n  - port: 9\n    table_refresh_delay: 30\n"),
               ("vbs sans host", M + "vbs:\n  - port: 9\n    vbs_mountpoint: VBS\n"),
               ("graylog minimal host/port/uri", M + "graylog:\n  - host: 127.0.0.1\n    port: 9\n    uri: /gelf\n"),
               ("rtcm_filter apply seul", M + "rtcm_filter:\n  - apply: X\n"),
               ("convert sans types", M + "rtcm_filter:\n  - apply: X\n    convert:\n      - conversion: msm7_4\n"),
               ("listen tls sans clés", M.replace("    ip: 127.0.0.1\n", "    ip: 127.0.0.1\n    tls: true\n", 1)),
               ("ip invalide", M.replace("ip: 127.0.0.1", "ip: pas-une-ip", 1)),
               ("ip ::0", M.replace("ip: 127.0.0.1", "ip: ::0", 1)),
               ("deux vbs même mountpoint", M + "vbs:\n  - host: a\n    port: 1\n    vbs_mountpoint: V\n  - host: b\n    port: 2\n    vbs_mountpoint: V\n"),
               ("table_refresh_delay 0", M + "proxy:\n  - host: 127.0.0.1\n    port: 9\n    table_refresh_delay: 0\n"),
               ("admin_user avec deux-points", M.replace("admin_user: admin", "admin_user: 'a:b'")),
               ]:
    c = Caster("p14g", fichiers_banc(**{"caster.yaml": y}), port=25990); c.start(attendre=False); time.sleep(1.0)
    viv = c.proc.poll() is None
    c.stop()
    print("=== %s : %s" % (nom, "démarré" if viv else "arrêté code %s" % c.proc.returncode), "|", " | ".join(l for l in c.sortie().splitlines() if "Backtrace" not in l and "SIGTERM" not in l)[:200], "|", " | ".join(l[24:] for l in c.log().splitlines() if "isten" in l or "rror" in l or "ould" in l)[:200])
