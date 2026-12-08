#!/usr/bin/env python3
"""Recopie du gabarit de help.rs dans l'oracle (oracle-markdown/src/main.rs) : les pages /aide et
/help du VRAI hub Rust, lancé au banc, doivent être identiques à celles de l'oracle (`pages`) ; le
hub C est interrogé de même. Le banc doit être préparé (banc.py preparer, même BANC_DIR).

    hub-markdown-oracle pages ../../docs/manuel SORTIE
    BANC_DIR=… python3 -I tools/verif_aide_banc.py --rust …/backoffice --c build/mh-backoffice-san \\
        --pages SORTIE
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'banc'))
import banc  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--pages', required=True, help='dossier des pages de l\'oracle')
    a = ap.parse_args()
    st = banc.etat()
    ecarts = 0
    for cote, binaire in (('rust', a.rust), ('c', a.c)):
        db = f'verif_aide_{cote}'
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
        banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
        rc = banc.BANC_DIR / 'verif-aide' / cote
        rc.mkdir(parents=True, exist_ok=True)
        port = banc.port_libre()
        h = banc.Hub(cote, Path(binaire).resolve(), banc.env_hub(st, db, port, rc), port, rc)
        try:
            h.attendre()
            for chemin, f in (('/aide', 'aide.html'), ('/help', 'help.html')):
                r = banc.requete_brute(port, f'GET {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\n'
                                             f'Connection: close\r\n\r\n'.encode())
                ok = r['statut'] == 200 and r['corps'] == (Path(a.pages) / f).read_bytes()
                ecarts += not ok
                print(f'{cote} {chemin} : {r["statut"]}, {len(r["corps"])} octets, '
                      f'{"identique à l oracle" if ok else "DIFFÉRENT de l oracle"}')
        finally:
            h.arreter()
            banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
    sys.exit(1 if ecarts else 0)


if __name__ == '__main__':
    main()
