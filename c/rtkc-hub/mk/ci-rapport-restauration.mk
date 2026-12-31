# SPDX-License-Identifier: AGPL-3.0-or-later
check: rapport-restauration-check
.PHONY: rapport-restauration-check
rapport-restauration-check:
	$(PYTHON) -IB ../../scripts/test-rapport-restauration.py
