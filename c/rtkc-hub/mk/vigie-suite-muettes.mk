# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-suite-muettes-check
check: vigie-suite-muettes-check
vigie-suite-muettes-check:
	node ../../scripts/test-vigie-suite-muettes.cjs
