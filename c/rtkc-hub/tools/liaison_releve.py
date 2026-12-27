# SPDX-License-Identifier: AGPL-3.0-or-later
"""Relevé du caster après une déliaison : source restée connectée, sans relire le journal des actions.

Inclus dans check-liaison, à la suite de liaison_delier.py : mh-poller seul, sur la même base jetable
et le même faux caster en boucle locale.
"""
import json
import subprocess
import time

from essai_noms_montages_http import verifier

LIGNES = 20000


def releve(d, sql, env, binaire):
    net, journal = d / 'simulation' / 'net', d / 'faux-caster.journal'

    def connecter(*sources):
        net.write_text(json.dumps({str(i): {'id': i, 'type': genre, 'mountpoint': mp, 'ip': f'192.0.2.{i}',
                                            'received_bytes': 120, 'start': '2026-12-16T01:00:00Z'}
                                   for i, genre, mp in sources}))

    def compte(texte):
        return sum(ligne.startswith(texte) for ligne in journal.read_text().splitlines())

    def attendre(tours):
        but, fin = compte('GET net') + tours, time.monotonic() + 120
        while compte('GET net') < but:
            verifier(p.poll() is None and time.monotonic() < fin, 'mh-poller relève le caster')
            time.sleep(0.2)

    def lues():
        return int(sql("SELECT seq_tup_read FROM pg_stat_user_tables WHERE relname='moderation_log'"))

    # DUNE1 garde la clé mémorisée comme déliée. ANCIEN n'a que la ligne du journal. NUE n'a jamais été déliée.
    sql(f"""INSERT INTO bases(mountpoint,origin,state) VALUES ('ANCIEN','local','active'),('NUE','local','active');
            INSERT INTO moderation_log(action,target,details) VALUES ('station_unlinked','ANCIEN','{{}}');
            INSERT INTO moderation_log(action,target,details)
            SELECT 'essai','AUTRE'||n,'{{}}' FROM generate_series(1,{LIGNES}) n""")
    verifier(sql("SELECT count(*) FROM bases WHERE mountpoint IN ('DUNE1','ANCIEN','NUE') AND source_password IS NULL") == '3'
             and sql("SELECT source_password IS NOT NULL FROM bases WHERE mountpoint='DUNE1-2'") == 't',
             'trois bases sans publication, une en service')
    connecter((71, 'source', 'DUNE1-2'), (72, 'client', 'DUNE1'))
    coupures = compte('POST drop')
    with (d / 'mh-poller.log').open('wb') as sortie:
        p = subprocess.Popen([str(binaire.parent / 'mh-poller-san')], env=env, cwd=d, stdout=sortie, stderr=subprocess.STDOUT)
        try:
            attendre(3)  # tâches du démarrage passées
            avant = lues()
            attendre(5)
            verifier(lues() - avant < LIGNES, f'journal des actions non relu à chaque relevé : {lues() - avant} lignes lues')
            verifier(compte('POST drop') == coupures, 'aucune coupure tant que les bases déliées n’ont pas de source')
            connecter((71, 'source', 'DUNE1-2'), (72, 'client', 'DUNE1'), (73, 'source', 'DUNE1'),
                      (74, 'source', 'ANCIEN'), (75, 'source', 'NUE'))
            attendre(3)
            ordres = set(ligne for ligne in journal.read_text().splitlines()[-200:] if ligne.startswith('POST drop'))
            verifier(ordres >= {'POST drop id=73', 'POST drop id=74'} and
                     not ordres & {f'POST drop id={i}' for i in (71, 72, 75)},
                     f'seules les sources des bases déliées sont coupées au relevé suivant : {sorted(ordres)}')
        finally:
            p.terminate()
            code = p.wait(timeout=60)
    texte = (d / 'mh-poller.log').read_text(errors='replace')
    verifier(code == 0 and 'Sanitizer' not in texte and 'runtime error' not in texte, f'mh-poller : arrêt propre, code {code}')
