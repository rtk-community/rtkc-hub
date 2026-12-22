# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
# Sauvegarde chiffrée du hub (deploy/host/rtkc-hub-backup.sh), sinistre et restauration : une Station
# appairée revient avec ses seuls anciens identifiants (jeton, AC épinglée, clé de publication, port
# du caster) ; aucun secret en clair dans la sortie, l'état ou les journaux. Hub C seul sur une base
# jetable (127.0.0.1), clé age d'essai, rien d'envoyé ailleurs.
.PHONY: essai-sauvegarde-restauration
check: essai-sauvegarde-restauration
essai-sauvegarde-restauration: $(B)/mh-backoffice-san
	tools/base_jetable.sh $(PYTHON) -I tools/essai_sauvegarde_restauration.py --c $(B)/mh-backoffice-san
