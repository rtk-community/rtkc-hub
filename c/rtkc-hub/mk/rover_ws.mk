# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Limites de la passerelle WebSocket des rovers (propre au hub C) : file de sortie bornée, réponses
# aux PING comprises, place rendue par un rover qui ne lit plus, base muette sans effet sur le fil
# réseau ; le hub C seul, un faux caster et une base jetable (127.0.0.1). Environ deux minutes.
.PHONY: essai-rover-ws-limites
check: essai-rover-ws-limites
essai-rover-ws-limites: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_rover_ws_limites.py --c $(B)/mh-backoffice-san
