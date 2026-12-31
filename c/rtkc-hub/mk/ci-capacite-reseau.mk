# SPDX-License-Identifier: AGPL-3.0-or-later
check: capacite-reseau-check
.PHONY: capacite-reseau-check
capacite-reseau-check: $(B)/mh-hubctl-san
	$(PYTHON) -IB ../../scripts/capacite/essai_grand_reseau.py
	$(PYTHON) -IB ../../scripts/capacite/essai_pilote_reseau.py
	bash ../../scripts/capacite/essai_historique.sh
