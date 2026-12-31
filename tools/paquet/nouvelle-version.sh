#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Relève le numéro d'un ou deux produits (un « paquet » de mises à jour, décision du propriétaire du
# 19/12/2026) et renomme la rubrique « À venir » de CHANGELOG.md en « ## Hub X.Y.Z · Station X.Y.Z — date ».
#
#   tools/paquet/nouvelle-version.sh hub 1.0.1
#   tools/paquet/nouvelle-version.sh hub 1.0.1 station 1.0.3 [--date AAAA-MM-JJ] [--essai]
#
# Version définitive après des candidates (1.0.0 après 1.0.0-rc.1) : donner le numéro déjà en place,
# en dernier, une fois la dernière candidate validée. Accepté une seule fois, si l'étiquette d'une
# candidate est dans cette copie (git fetch --tags origin) ; seule la rubrique du journal change
# (docs/publication.md, paragraphe 4).
#
# --essai : montre la rubrique qui serait écrite, sans rien changer. Rien n'est commité ni publié :
# relire, commiter, puis tools/paquet/journal-publication.py (notes de version, entrée du canal).
# Le fichier SHA256SUMS d'une version du hub et sa signature sont écrits par le flux de publication
# (docs/publication.md), pas par ces outils.
# Détails et contrôle : tools/paquet/versions.py.
set -euo pipefail
exec python3 -I "$(cd "$(dirname "$0")" && pwd)/versions.py" nouvelle "$@"
