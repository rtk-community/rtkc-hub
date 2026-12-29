# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Port des Stations (8443) sur un serveur loué : ce que le pare-feu ouvre à internet, et ce que le hub
# y sert (rien des comptes hors du tunnel, HUB_TLS_ADMIN=vpn). Les deux essais vont ensemble : le
# premier ouvre le port parce que le second tient.
.PHONY: essai-port-stations essai-pare-feu-hub
check: essai-port-stations essai-pare-feu-hub
essai-port-stations: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_port_stations.py --c $(B)/mh-backoffice-san
essai-pare-feu-hub:
	cd ../.. && $(PYTHON) -m unittest tests.securite.test_pare_feu.Generation
