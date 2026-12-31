# SPDX-License-Identifier: AGPL-3.0-or-later
# Essais des outils de mesure et de bilan (scripts/), sans service ni réseau.
ESSAIS_OUTILS := capacite/test_scenario_caster endurance/test_continuite qualite/test_avis_near \
	sante_caster/test_bilan temoin_rtcm/test_livraison
.PHONY: check-essais-outils
check: check-essais-outils
check-essais-outils:
	@set -e; for e in $(ESSAIS_OUTILS); do $(PYTHON) -B ../../scripts/$$e.py; done
