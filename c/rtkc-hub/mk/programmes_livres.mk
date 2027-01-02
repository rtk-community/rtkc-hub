# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Les essais construisent surtout les variantes d'essai (assainisseurs). Ce contrôle construit tous
# les programmes livrés, comme deploy/docker/hub.Dockerfile (« make all ») : une source oubliée
# dans la liste d'un programme (mh-poller, mh-hubctl…) se voit avant l'image.
.PHONY: programmes-livres-check
check: programmes-livres-check
programmes-livres-check:
	$(MAKE) all
