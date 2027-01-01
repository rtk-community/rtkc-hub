#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Le témoin HTTP complet et sa forme condensée doivent décrire la même table."""
import hashlib
from pathlib import Path
import sys

sys.path.insert(0, str(Path("banc").resolve()))
import banc

gel = Path("banc/gel")
source = (gel / "01-sourcetable.txt").read_text(encoding="utf-8")
charge = (gel / "09-charge.txt").read_text(encoding="utf-8")
regles = banc.charger_normalisation(Path("banc/normalisation.txt"))
ecarts = banc.charger_normalisation(gel / "regles.txt")
table = source.split("recv c3 : [EOF]\n", 1)[1].split("\n\n", 1)[0] + "\n"
assert table.startswith(r"HTTP/1.1 200 OK\r\n") and table.count("Date: <date>") == 1
assert table.endswith(r"ENDSOURCETABLE\r\n" + "\n")
entete, corps = table.split((r"\r\n" + "\n") * 2, 1)
taille = len(corps.replace("\n", "").replace(r"\r\n", "\r\n").encode())
assert fr"Content-Length: {taille}\r\n" in entete
# Seule la longueur est calculée avant de remplacer la date HTTP de largeur fixe.
brut = table.replace("<date>", "Wed, 01 Jan 2025 00:00:00 GMT")
assert banc.normaliser(brut, regles + ecarts) == table
n = len(banc.normaliser(brut, ecarts))
empreinte = hashlib.sha256(table.encode()).hexdigest()[:16]
print(f"Table HTTP de {taille} octets utiles, {n} caractères échappés, empreinte {empreinte}")
lignes = [s for s in charge.splitlines() if s.startswith("recv t")]
assert len(lignes) == 100
for numero, ligne in enumerate(lignes, 1):
    assert ligne == (f"recv t{numero} : {n} caractères (écarts voulus remplacés), "
                     f"sha256 {empreinte} [EOF]"), ligne
print("Cent empreintes vérifiées hors ligne, aucune connexion.")
