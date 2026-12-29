# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Outils des vérifications avec une vraie Station (verif-station-autonome-c, verif-station-chaine-c) : essais
# sans Station, sans hub et sans réseau. Les vérifications elles-mêmes sont dans le Makefile.
.PHONY: essai-roles-station
check: essai-roles-station
essai-roles-station:
	$(PYTHON) -I tools/essai_roles_station.py
