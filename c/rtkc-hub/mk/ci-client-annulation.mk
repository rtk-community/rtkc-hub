# SPDX-License-Identifier: AGPL-3.0-or-later
check: client-annulation-check
.PHONY: client-annulation-check
client-annulation-check:
	node ../../clients/js/test-annulation.mjs
