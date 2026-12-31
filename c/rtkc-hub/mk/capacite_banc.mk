# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: check-banc-capacite
check: check-banc-capacite
check-banc-capacite:
	$(PYTHON) -B ../../scripts/capacite/essai_capacite.py
