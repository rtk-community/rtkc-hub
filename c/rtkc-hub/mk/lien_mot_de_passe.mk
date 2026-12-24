# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
#
# Lien « mot de passe oublié » (propre au hub C) : adresse reconstruite quand HUB_PUBLIC_URL n'est
# pas réglé (mh_host_autorite, essais unitaires dans tests/test_socle.c), liens annulés quand le mot
# de passe ou l'adresse de courriel change, ou quand le compte est désactivé. De bout en bout : hub C seul, base jetable, faux serveur
# de courriel, 127.0.0.1.
.PHONY: essai-lien-mot-de-passe
check: essai-lien-mot-de-passe
essai-lien-mot-de-passe: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_lien_mot_de_passe.py --c $(B)/mh-backoffice-san
