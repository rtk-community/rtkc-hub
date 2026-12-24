# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Limites de la passerelle WebSocket des rovers (propre au hub C) : file de sortie bornée, réponses
# aux PING comprises, place rendue par un rover qui ne lit plus, base muette sans effet sur le fil
# réseau ; le hub C seul, un faux caster et une base jetable (127.0.0.1). Environ deux minutes.
.PHONY: essai-rover-ws-limites
check: essai-rover-ws-limites
essai-rover-ws-limites: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rover_ws_limites.py --c $(B)/mh-backoffice-san

# Arrêt du hub quand PostgreSQL ne répond plus (src/arret.h) : le hub et mh-poller sont finis avant
# stop_grace_period (docker-compose.yml), et le disent. Environ trois minutes.
.PHONY: essai-arret-base-muette
check: essai-arret-base-muette
essai-arret-base-muette: $(B)/mh-backoffice-san $(B)/mh-poller-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_arret_base_muette.py --c $(B)/mh-backoffice-san --poller $(B)/mh-poller-san

# Connexions à PostgreSQL : max_connections (docker-compose.yml) couvre ce que les programmes ouvrent.
.PHONY: budget-base-check
check: budget-base-check
budget-base-check:
	$(PYTHON) -I tools/verif_budget_base.py
