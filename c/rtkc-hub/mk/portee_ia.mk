# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Portée des comptes IA (jeton ai1) : toutes les routes GET du hub appelées avec un compte IA, sur une
# base jetable remplie de données personnelles inventées ; seules les lectures permises (LECTURES_IA
# de src/garde.c) répondent, et rien de personnel n'en sort.
.PHONY: essai-portee-ia
check: essai-portee-ia
essai-portee-ia: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_portee_ia.py --c $(B)/mh-backoffice-san
