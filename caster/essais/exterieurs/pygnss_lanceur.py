#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Lance le client NTRIP de pygnssutils 1.3.x malgré le défaut de sa commande.

La commande `gnssntripclient` des versions 1.3.1 et 1.3.2 s'arrête avant toute connexion
(`TypeError: GNSSNTRIPClient.__init__() got an unexpected keyword argument 'server'`) : elle
passe tous ses réglages au constructeur, qui n'en accepte plus qu'une partie. Ce lanceur garde
la commande telle quelle et ne corrige que ce partage : les réglages du constructeur vont au
constructeur, les autres à `run()`. À lancer avec le Python de l'environnement de pygnssutils.
"""
import inspect
import sys
from time import sleep

import pygnssutils.gnssntripclient_cli as cli
from pygnssutils.gnssntripclient import GNSSNTRIPClient


def runclient(**kwargs):
    admis = inspect.signature(GNSSNTRIPClient.__init__).parameters
    constructeur = {k: kwargs.pop(k) for k in list(kwargs) if k in admis}
    with GNSSNTRIPClient(cli.CLIAPP, **constructeur) as client:
        client.run(**kwargs)
        while not client.stopevent.is_set():
            sleep(cli.WAITTIME)
        sleep(0.5)


cli.runclient = runclient
sys.exit(cli.main())
