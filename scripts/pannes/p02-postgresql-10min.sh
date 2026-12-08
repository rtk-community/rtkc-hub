#!/usr/bin/env bash
# P2 : PostgreSQL arrêté 10 minutes (même scénario que P1, plus long, avec l'attendu d'alerte).
DUREE=600 NUM=P2 exec "$(dirname "${BASH_SOURCE[0]}")/p01-postgresql-30s.sh"
