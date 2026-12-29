# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Jetons des Stations vérifiés par une empreinte rapide. Inclus à la fin du Makefile : source ajoutée au hub, essai de
# bout en bout à check, sur une base jetable (127.0.0.1).
HUB_SRC += src/jeton_rapide.c
$(B)/mh-backoffice: $(B)/jeton_rapide.o
$(B)/mh-backoffice-san: src/jeton_rapide.c src/jeton_rapide.h

.PHONY: essai-jeton-station
check: essai-jeton-station
essai-jeton-station: $(B)/mh-backoffice-san $(B)/mh-auth-cli-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_jeton_station.py --c $(B)/mh-backoffice-san --auth $(B)/mh-auth-cli-san
