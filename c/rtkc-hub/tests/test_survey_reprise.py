# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exécute les requêtes des levés sur la base temporaire du banc."""
import ast
import os
from pathlib import Path
import re
import subprocess


def requete(debut):
    source = (Path(__file__).resolve().parents[1] / "src/ppp_live.c").read_text()
    groupes = re.findall(r'(?:"(?:[^"\\]|\\.)*"\s*)+', source)
    textes = ["".join(ast.literal_eval(s) for s in re.findall(r'"(?:[^"\\]|\\.)*"', g))
              for g in groupes if g.startswith('"' + debut)]
    seule, = textes
    return seule


def main():
    selection = requete("SELECT id, mountpoint, starts_at, ends_at, status, file")
    echec = requete("UPDATE abs_surveys SET status = CASE")
    changement = requete("UPDATE abs_surveys SET status = $2")
    succes = requete("UPDATE abs_surveys SET status = 'done'")
    sql = f"""
    BEGIN;
    CREATE TEMP TABLE abs_surveys (id bigint, mountpoint text, starts_at timestamptz, ends_at timestamptz,
      status text, file text, antenna text, arp_height_m float, products text, next_try_at timestamptz,
      detail text, result text, updated_at timestamptz, product_files text, computed_at timestamptz, epochs int);
    INSERT INTO abs_surveys (id,status,result) VALUES (1,'computing',NULL),(2,'done','rapide'),(3,'cancelled',NULL),(4,'done','gardé');
    SELECT id FROM ({selection}) AS jobs;
    PREPARE erreur AS {echec};
    EXECUTE erreur(1,'fichier absent');
    EXECUTE erreur(2,'recalcul impossible');
    EXECUTE erreur(3,'annulation');
    EXECUTE erreur(4,'enregistrement introuvable');
    PREPARE etat AS {changement};
    EXECUTE etat(3,'computing','en cours');
    PREPARE fin AS {succes};
    EXECUTE fin(3,'final','produits','position',NULL,100);
    SELECT status,detail,result,next_try_at>now() FROM abs_surveys ORDER BY id;
    ROLLBACK;
    """
    sortie = subprocess.check_output(["psql", "-XAtq", "-v", "ON_ERROR_STOP=1", os.environ["MH_PUB_DB_URL"]],
                                     input=sql, text=True).splitlines()
    print(sortie)
    assert sortie == ["1", "failed|fichier absent||", "done|recalcul impossible|rapide|t", "cancelled|||",
                      "done|enregistrement introuvable|gardé|"]


if __name__ == "__main__":
    main()
