# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#   make essai-leve-duree   durée utile d'un levé à 1, 15, 30 et 60 s, avec et sans lacune
.PHONY: essai-leve-duree
check: essai-leve-duree
essai-leve-duree: $(B)/mh-gnss-sim $(B)/mh-ppp
	$(PYTHON) -I tools/essai_leve_duree.py --sim $(B)/mh-gnss-sim --ppp $(B)/mh-ppp
