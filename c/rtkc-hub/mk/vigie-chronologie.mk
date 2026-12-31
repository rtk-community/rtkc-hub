# SPDX-License-Identifier: AGPL-3.0-or-later
.PHONY: vigie-chronologie-check
check: vigie-chronologie-check
vigie-chronologie-check:
	node ../../scripts/test-hub-vigie-chronologie.cjs
