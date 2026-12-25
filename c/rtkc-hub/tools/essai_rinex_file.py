# SPDX-License-Identifier: AGPL-3.0-or-later
"""File RINEX sur archive fabriquée et base jetable, sans service extérieur."""
import argparse
import os
from pathlib import Path
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_ppk_file as banc  # noqa: E402


def jouer(args, url, dossier):
    base = 'essai_file_rinex'
    banc.socle.psql(url, 'postgres', f'CREATE DATABASE {base}')

    def sql(texte):
        return banc.socle.psql(url, base, texte)

    def etats():
        lignes = sql('SELECT state, count(*) FROM rinex_jobs GROUP BY state')
        return {k: int(v) for k, v in (s.split('|') for s in lignes.splitlines())}

    arc = banc.Archive(Path(args.gnss).resolve(), dossier, (int(time.time()) // 3600 - 3) * 3600)
    env = {'ADMIN_PASSWORD': banc.ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
           'HUB_ARCHIVE_DAYS': '30', 'MH_DB_POOL': '12'}
    hub = banc.socle.Hub(Path(args.c).resolve(), url, base, dossier / 'hub', env)
    try:
        assert hub.attendre()
        sql(banc.BASE)
        admin = banc.login(hub.port, 'admin', banc.ADMIN, '192.0.2.10')[1]['token']
        rover, _ = banc.appareil(hub, banc.compte(hub, admin, 'rinex.essai'), 'appareil de test')
        arc.boucher()
        try:
            ids = set()
            for i in range(12):
                st, ident = banc.demander_rinex(hub.port, rover, arc.t0)
                assert st == 202 and ident and ident not in ids, (i, st)
                ids.add(ident)
                if i == 0:
                    assert banc.attendre(lambda: etats().get('running') == 1, 20)
            # Un état persistant en base, avec un lecteur réellement retenu sur le tube.
            attendu = {'running': 1, 'queued': 11}
            assert etats() == attendu, etats()
            st, _, duree = banc.rapide(hub.port, 'GET', '/api/v1/users', jeton=admin)
            assert st == 200 and duree < 10, (st, duree)
            assert etats() == attendu, etats()
            print(f'Un travail en cours, onze en attente, administration {st} en {duree:.3f} s')
        finally:
            assert arc.deboucher(), 'archive non ouverte'
        assert banc.attendre(lambda: etats() == {'done': 12}, 240), etats()
        print('Douze résultats terminés')
    finally:
        rc = hub.arreter()
    assert rc == 0 and not banc.ECHECS and not banc.socle.ECHECS
    banc.socle.sans_rapport_assainisseur(hub.chemin_journal.read_text(errors='replace'), 'RINEX')
    assert not banc.socle.ECHECS


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--gnss', required=True)
    with tempfile.TemporaryDirectory(prefix='rinex-file-') as tmp:
        jouer(ap.parse_args(), os.environ['MH_PUB_DB_URL'], Path(tmp))
