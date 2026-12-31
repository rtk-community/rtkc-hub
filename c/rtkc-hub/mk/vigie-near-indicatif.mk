# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-near-indicatif-check
check: vigie-near-indicatif-check
vigie-near-indicatif-check:
	node ../../scripts/test-vigie-near-indicatif.cjs
