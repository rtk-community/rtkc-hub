# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-premier-rover-check essai-premier-rover
check: vigie-premier-rover-check essai-premier-rover

vigie-premier-rover-check: $(B)/gen/vigie/pages.js
	node ../../scripts/test-vigie-premier-rover.cjs vigie $(B)/gen/vigie

essai-premier-rover: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_premier_rover.py --c $(B)/mh-backoffice-san
