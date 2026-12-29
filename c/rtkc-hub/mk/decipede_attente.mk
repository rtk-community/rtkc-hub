# SPDX-License-Identifier: AGPL-3.0-or-later
# Configuration des Decipede par le hub, éteinte d'origine (HUB_DECIPEDE) : hub neuf, interrupteur allumé,
# hub qui a déjà un jeton, retrait du jeton ; API et page dans Chromium, sur 127.0.0.1.
.PHONY: essai-decipede-attente
check: essai-decipede-attente
essai-decipede-attente: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_decipede_attente.py --c $(B)/mh-backoffice-san
