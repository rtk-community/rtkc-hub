#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""python3 ports_libres.py PREMIER NOMBRE : code 0 si personne n'écoute sur ces ports, 1 sinon."""

import socket
import sys

premier, nombre = map(int, sys.argv[1:])
for port in range(premier, premier + nombre):
    with socket.socket() as s:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            s.bind(("", port))
        except OSError:
            sys.exit(1)
