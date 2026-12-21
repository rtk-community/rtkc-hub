# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Demande d'action de l'hôte (propre au C, incident du 20/12/2026 : demande annulée puis exécutée) :
# création, annulation transmise à l'agent, échéance de 10 min, refus par le script de l'hôte d'une
# demande d'avant son installation ou déjà exécutée ; le hub C seul sur une base jetable (127.0.0.1).
.PHONY: essai-demande-hote
check: essai-demande-hote
essai-demande-hote: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_demande_hote.py --c $(B)/mh-backoffice-san
