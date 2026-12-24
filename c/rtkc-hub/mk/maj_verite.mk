# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Mise à jour du hub demandée depuis Vigie : résultat vrai, dépôt cloné par un compte ordinaire, scripts
# montés rechargés (vrais scripts de deploy/ dans un dossier jetable, docker et apt-get remplacés par
# des doublures), et « non vérifiable » au lieu de « à jour » dans les pages (Node). Aucun réseau.
.PHONY: maj-verite-check
check: maj-verite-check
maj-verite-check:
	../../deploy/test-maj-verite.sh
	node tests/test_maj_verite.cjs
