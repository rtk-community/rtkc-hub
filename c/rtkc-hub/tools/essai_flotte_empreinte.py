#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Le Makefile crée le réseau jetable. N'autoriser que la boucle locale."""
from pathlib import Path
import socket
import subprocess
import sys
import tempfile


def main():
    if [nom for _, nom in socket.if_nameindex()] != ['lo']:
        raise SystemExit('Réseau isolé requis pour le simulateur')
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
    binaire = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix='flotte-empreinte-') as d:
        return subprocess.run([binaire], cwd=d, timeout=90).returncode


if __name__ == '__main__':
    sys.exit(main())
