"""Graines piégées de rl_gpkg (écart voulu : sécurité, défaut 17 du Rust).

Pour chaque projet tiré de rl_couches (projet-*.gpkg du dossier donné), écrit des copies où la
première couche est renommée partout sous un nom dangereux (../, ..\\, guillemet, point-virgule,
caractère de contrôle, absente de gpkg_contents) et des copies à géométrie tronquée ou sans point.
"""
import pathlib
import shutil
import sqlite3
import sys

PIEGES = ["../{n}", "../../{n}", 'a"b', "{n};x", '{n}";DROP TABLE releve_couches;--', "..\\{n}", "{n}\x01"]
GEOMS = [
    bytes.fromhex("47500003" "8e260000"),
    bytes.fromhex("47500005" "8e260000") + bytes(20),
    bytes.fromhex("47500009" "8e260000") + bytes(40),
    bytes.fromhex("47500001" "8e260000" "01" "03000000" "01000000" "00000000"),
    bytes.fromhex("47500001" "8e260000" "01" "03000000" "01000000" "01000000") + bytes(16),
]


def renommer(c, n, t):
    c.execute("PRAGMA foreign_keys = OFF")
    c.execute('ALTER TABLE "%s" RENAME TO "%s"' % (n.replace('"', '""'), t.replace('"', '""')))
    import json
    c.execute(
        "UPDATE releve_couches SET nom = ?, definition = replace(definition, ?, ?) WHERE nom = ?",
        (t, '"nom":%s' % json.dumps(n), '"nom":%s' % json.dumps(t, ensure_ascii=False), n),
    )
    c.execute("UPDATE gpkg_contents SET table_name = ?, identifier = ? WHERE table_name = ?", (t, t, n))
    c.execute("UPDATE gpkg_geometry_columns SET table_name = ? WHERE table_name = ?", (t, n))


def main():
    d = pathlib.Path(sys.argv[1])
    projets = sorted(d.glob("projet-*.gpkg"))[:12]
    k = 0
    for p in projets:
        try:
            noms = [r[0] for r in sqlite3.connect(p).execute("SELECT nom FROM releve_couches")]
        except sqlite3.Error:
            continue
        if not noms:
            continue
        n = noms[0]
        variantes = [("nom", t.format(n=n)) for t in PIEGES] + [("fantome", None)] + [("geom", g) for g in GEOMS]
        for genre, v in variantes:
            q = d / ("piege-%03d.gpkg" % k)
            k += 1
            shutil.copyfile(p, q)
            c = sqlite3.connect(q)
            try:
                if genre == "nom":
                    renommer(c, n, v)
                elif genre == "fantome":
                    c.execute("INSERT INTO releve_couches VALUES ('fantome', '{\"nom\":\"fantome\",\"geometrie\":\"point\"}', 'x')")
                else:
                    c.execute('UPDATE "%s" SET geom = ? WHERE fid = (SELECT max(fid) FROM "%s")' % (n, n), (v,))
                c.commit()
            except sqlite3.Error:
                pass
            c.close()
    print("graines piégées : %d" % k)


main()
