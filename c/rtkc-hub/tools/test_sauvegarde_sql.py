#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrôle du filtre de données sur des flux fabriqués en mémoire, sans base ni psql."""
import subprocess
import sys


def main():
    programme = sys.argv[1] if len(sys.argv) > 1 else 'build/mh-sauvegarde-sql'
    nombre = 0

    def verifier(nom, entree, attendu=None, mode='--donnees'):
        nonlocal nombre
        r = subprocess.run([programme, mode], input=entree, capture_output=True, timeout=15)
        if attendu is None:
            # Un arrêt par signal ou une alerte des vérificateurs de mémoire n'est pas un refus.
            if r.returncode not in (1, 2):
                raise AssertionError(nom + ' : refus attendu')
        elif r.returncode or r.stdout != attendu:
            raise AssertionError(nom + ' : résultat inattendu')
        if r.stderr:
            raise AssertionError(nom + ' : diagnostic inattendu')
        nombre += 1

    def inventaire(nom, entree, attendu=None):
        verifier(nom, entree, attendu, '--inventaire')

    bases = b'COPY public.bases (id, name) FROM stdin;\n'
    comptes = b'COPY public.users (id, username) FROM stdin;\n'
    migrations = b'COPY public._sqlx_migrations (version, description) FROM stdin;\n'
    ordre = b'SEQUENCE public.users_id_seq\n'
    sequence = b"SELECT pg_catalog.setval('public.users_id_seq', 42, true);\n"
    fin = b'\\.\n'
    a = bases + b'1\tnord\n2\tsud\n' + fin
    b = comptes + b'42\talice\n' + fin
    m = migrations + b'2\tdebut\n196\tfin\n103\tmilieu\n' + fin
    dump = a + b + m
    debut = b'COPY public.mesures_jours (jour, historique) FROM stdin;\n'
    pivot = b'2026-12-30\tt\n'
    jour = b'2026-12-31\tf\n'
    verifier('calendrier', dump + debut + pivot + jour + fin, pivot + jour, '--jours')
    for texte in (b'', debut + jour + fin, debut + pivot + pivot + fin,
                  debut + pivot + b'2026-1-2\tf\n' + fin,
                  debut + pivot + b'2026-12-01\tb\n' + fin,
                  debut + pivot + jour * 512 + fin, (debut + pivot + fin) * 2):
        verifier('calendrier absent ou incohérent', dump + texte, None, '--jours')
    catalogue = ordre + comptes + bases + migrations + b'\n'
    complet = catalogue + dump + sequence

    inventaire('inventaire et version maximale', dump + sequence, b'2 1 196\n')
    inventaire('tables sans ligne', m + comptes + fin + bases + fin, b'0 0 196\n')
    inventaire('version dans une autre colonne', a + b +
               b'COPY public._sqlx_migrations (description, version) FROM stdin;\nx\t99\n' + fin,
               b'2 1 99\n')
    for table, lignes in [('bases', a), ('users', b), ('migrations', m)]:
        inventaire('absence de ' + table, dump.replace(lignes, b''))
        inventaire('doublon de ' + table, dump + lignes)
        verifier('données absentes ' + table, complet.replace(lignes, b''))
        verifier('données en double ' + table, complet + lignes)
    inventaire('nom de version absent', dump.replace(b'(version,', b'(numero,'))
    for valeur in [b'-1', b'1.2', b'1e2', b'\\N', b'', b'9223372036854775808']:
        inventaire('version non entière ou hors bornes', dump.replace(b'196\t', valeur + b'\t'))

    verifier('couple de flux complet', complet, dump + sequence)
    verifier('aucun texte de structure repris', catalogue + b'-- archive\n\\restrict Essai123\n'
             b'SET statement_timeout = 0;\nCREATE TABLE public.exemple (id integer);\n'
             b"SELECT pg_catalog.set_config('search_path', '', false);\n" +
             dump + b'-- suite\n' + sequence + b'\\unrestrict Essai123\n', dump + sequence)
    simple = bases + b'\n' + bases
    for ligne in [b'1\t\\N', b'2\t', b'\ttexte', b'3\tbleu\\tvert\\nrouge\\r',
                  b'4\t\\\\.', b'5\t\\\\N', b'6\t\\\\xdeadbeef', b'7\t\\b\\f\\v',
                  b'1\t\x7f', b'1\t\x0b', b'1\t\x08', b'1\t\x1b\x7f', '8\tÉquipe de l’île'.encode(), b'9\t' + b'z' * 180000]:
        verifier('valeur COPY conforme', simple + ligne + b'\n' + fin, bases + ligne + b'\n' + fin)
    cite = b'COPY public."order" (id, "offset") FROM stdin;\n'
    verifier('mot réservé', cite + b'\n' + cite + fin, cite + fin)
    for ligne in [b'1', b'1\t2\t3', b'\\.\t1', b'1\t\\.', b'1\t\\Ntexte', b'1\ttexte\\N',
                  b'1\ttexte\\', b'1\t\\x00', b'1\t\\123', b'1\t\\echo', b'1\t\x00',
                  b'1\t\r']:
        verifier('ligne COPY invalide', simple + ligne + b'\n' + fin)
    for fragment in [b'\0', b'\r', b'\\echo exemple', b'\\.', b'COPY public.inconnue (id) FROM stdin;']:
        verifier('contenu structurel refusé', complet + fragment + b'\n')
    verifier('flux tronqué', complet[:-1])
    verifier('COPY sans fin', simple + b'1\tfin\n')
    verifier('aucun en-tête autorisé', b'\n' + dump)
    verifier('séparateur absent', bases + comptes)
    verifier('doublon dans le catalogue', bases + simple + fin)
    verifier('en-tête différent du catalogue', bases + b'\n' + a.replace(b'id, name', b'name, id'))
    verifier('nom de schéma inconnu', simple.replace(b'public.', b'autre.') + fin)
    verifier('en-tête sans liste de champs', simple.replace(b' (id, name)', b'') + fin)
    verifier('texte après le point-virgule', simple.replace(b'stdin;', b'stdin; extra') + fin)
    verifier('séquence absente', catalogue + dump)
    verifier('séquence en double', complet + sequence)
    verifier('séquence inconnue', complet.replace(sequence, sequence.replace(b'users_id_seq', b'autre')))
    for valeur in [b'1, false', b'9223372036854775807, true']:
        seq = sequence.replace(b'42, true', valeur)
        verifier('valeur de séquence', catalogue + dump + seq, dump + seq)
    for valeur in [b'-1, true', b'0, false', b'+1, true', b'042, true', b'1, TRUE', b'1, null',
                   b'9223372036854775808, true', b'42, true); SELECT (1', b'0.1, false']:
        verifier('syntaxe de séquence invalide', complet.replace(b'42, true', valeur))
    verifier('suffixe après séquence', complet[:-1] + b' autre\n')
    verifier('nom de table trop long', simple.replace(b'bases', b'x' * 64) + fin)
    verifier('longueur de liste excessive', b''.join(
        b'SEQUENCE public.s%d\n' % i for i in range(4097)) + b'\n')
    verifier('CR en limite de bloc', b'x' * 65535 + b'\r\n' + dump, mode='--inventaire')
    verifier('NUL en début de bloc', b'x' * 65536 + b'\0\n' + dump, mode='--inventaire')
    verifier('mode inconnu', b'', mode='--autre')
    print(f'OK — {nombre} contrôles du filtre SQL')


if __name__ == '__main__':
    main()
