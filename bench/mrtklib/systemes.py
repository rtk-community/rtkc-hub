#!/usr/bin/env python3
"""Réécrit les deux lignes `systems` d'une configuration MRTKLIB.

La liste (GPS, Galileo) et le masque (GPS = 1, Galileo = 8) doivent dire la même chose,
pour que MRTKLIB traite les mêmes constellations que gnss-ppp.
"""
import sys


def appliquer(texte, liste, masque):
    out = []
    for line in texte.splitlines():
        bare = line.split("#", 1)[0].strip()
        comment = ("  " + line[line.find("#"):]) if "#" in line else ""
        if bare.startswith("systems = ["):
            out.append("systems = " + liste)
        elif bare.startswith("systems = ") and bare[10:11].isdigit():
            out.append("systems = " + str(masque) + comment)
        else:
            out.append(line)
    return "\n".join(out) + "\n"


def main(argv):
    if len(argv) != 4:
        print("usage : systemes.py FICHIER.toml LISTE MASQUE", file=sys.stderr)
        return 2
    path, liste, masque = argv[1], argv[2], argv[3]
    text = open(path, encoding="utf-8").read()
    open(path, "w", encoding="utf-8", newline="\n").write(appliquer(text, liste, masque))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
