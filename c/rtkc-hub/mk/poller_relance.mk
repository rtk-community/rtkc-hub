# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Tâches de fond gardées en marche (src/poller_relance.c, src/poller_vie.h, propre au hub C) : relance,
# signe de vie, alerte sans mh-poller, un seul à la fois, sonde du conteneur ; le hub C, mh-poller et
# une base jetable (127.0.0.1). Environ sept minutes.
.PHONY: essai-poller-relance
check: essai-poller-relance
essai-poller-relance: $(B)/mh-backoffice-san $(B)/mh-poller-san $(B)/verrou-refuse.so
	tools/base_jetable.sh $(PYTHON) -I tools/essai_poller_relance.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san \
		--verrou $(B)/verrou-refuse.so
ALL_C += tools/verrou_refuse.c
# Système de fichiers sans verrous, chargé par LD_PRELOAD dans mh-poller.
$(B)/verrou-refuse.so: tools/verrou_refuse.c | $(B)
	$(CC) $(CPPFLAGS) $(WARN) -shared -fPIC tools/verrou_refuse.c -ldl -o $@
# Durées raccourcies (variables MH_POLLER_ESSAI_*) : dans les seuls binaires d'essai.
$(B)/mh-backoffice-san $(B)/mh-poller-san: CPPFLAGS += -DMH_POLLER_ESSAI
