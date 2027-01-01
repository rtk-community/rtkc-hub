#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Vérifie la publication des fichiers du caster, sur base jetable et boucle locale."""
import argparse
import os
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402
from essai_moderation_caster import ADMIN, connexion, faux_caster  # noqa: E402
from essai_vigie_ui import brut  # noqa: E402  (requête brute : statut, en-têtes, corps)

NOMS = ('sourcetable.dat', 'source.auth', 'blocklist', 'rover.auth')


def verifier(ok, quoi):
    if not ok:
        raise RuntimeError(quoi)
    print('ok  ', quoi)


def essai(h, racine, url, fc):
    gen = racine / 'hub' / 'caster'
    prive = racine / 'prive'
    marqueur = prive / 'reload-pending'
    incomplet = prive / 'publication-incomplete'
    retour = racine / 'faux' / 'reload.post'
    verifier(h.attendre(), 'le hub démarre')
    jeton = connexion(h)
    verifier(jeton, 'connexion administrateur')

    def sql(texte):
        return socle.psql(url, 'publication', texte)

    def recharger():
        return requete(h.port, 'POST', '/api/v1/caster/reload', jeton=jeton)

    def sans_regenerer():
        return requete(h.port, 'POST', '/api/v1/caster/hot-reload', jeton=jeton)

    def appels():
        return (racine / 'faux-caster.journal').read_text().splitlines().count('POST reload')

    def heure():
        return sql("SELECT updated_at FROM settings WHERE key='caster:dernier_rechargement'")

    def fichiers():
        return {nom: ((gen / nom).stat().st_ino, (gen / nom).read_bytes()) for nom in NOMS}

    def ligne_b1(etat):
        return next(li for li in etat['sourcetable.dat'][1].splitlines() if li.startswith(b'STR;B1;'))

    def propre():
        return {p.name for p in gen.iterdir()} == set(NOMS)

    st, _ = requete(h.port, 'POST', '/api/v1/bases',
                    {'mountpoint': 'B1', 'identifier': 'Base 1', 'country': 'FRA',
                     'lat': 45.0, 'lon': 3.0, 'state': 'active'}, jeton=jeton)
    verifier(st in (200, 201), 'création de B1')
    # Chaque champ d'une fiche va dans la table des bases : une valeur que le caster ne lirait pas est refusée.
    fiche = "SELECT identifier, country, network, lat, lon FROM bases WHERE mountpoint='B1'"
    saine, nb = sql(fiche), appels()
    for corps in ({'identifier': 'Ferme\x01'}, {'identifier': 'Ferme\x7f'}, {'country': 'F\bA'}, {'network': 'a\nb'},
                  {'identifier': 'n' * 101}, {'lat': 90.1}, {'lat': 1e300}, {'lon': -180.5}, {'identifier': 'Bon', 'lon': 1e70}):
        st, _ = requete(h.port, 'PATCH', '/api/v1/bases/B1', corps, jeton=jeton)
        st2, _ = requete(h.port, 'POST', '/api/v1/bases', {'mountpoint': 'B2', **corps}, jeton=jeton)
        verifier((st, st2) == (400, 400), f'fiche refusée à la modification et à la création : {ascii(corps)[:40]}')
    verifier(sql(fiche) == saine and sql('SELECT count(*) FROM bases') == '1' and appels() == nb,
             'aucune valeur refusée enregistrée')
    st, _ = requete(h.port, 'PATCH', '/api/v1/bases/B1', {'identifier': 'Été « 1 »', 'lat': -90, 'lon': 180}, jeton=jeton)
    verifier(st == 200, 'accents et bornes exactes acceptés')
    # Valeurs déjà enregistrées avant ce contrôle : neutralisées dans le fichier.
    sql("UPDATE bases SET identifier = 'Base' || chr(1) || '1', lat = 1e300, lon = 3 WHERE mountpoint = 'B1'")
    st, _ = recharger()
    verifier(st == 200 and ligne_b1(fichiers()).startswith(b'STR;B1;Base 1;')
             and b';0.0000;3.0000;' in ligne_b1(fichiers()), 'ancienne fiche fautive : ligne lisible par le caster')
    sql("UPDATE bases SET identifier = 'Base 1', lat = 45 WHERE mountpoint = 'B1'")
    st, doc = requete(h.port, 'PUT', '/api/v1/rover-access', {'reserved': ['B1']}, jeton=jeton)
    avant = fichiers()
    verifier(st == 200 and doc['caster_reloaded'] and b'no-near' in ligne_b1(avant)
             and b'group:reservees:B1' in avant['rover.auth'][1], 'B1 réservée et exclue de NEAR')
    verifier(propre() and not marqueur.exists() and not incomplet.exists()
             and all((gen / n).stat().st_mode & 0o137 == 0 for n in NOMS),
             'quatre fichiers seuls, droits au plus 0640, aucun rechargement en attente')
    nb = appels()
    date = heure()
    verifier(nb > 0 and date, 'premier rechargement accepté et daté')

    # Un fichier au-delà du plafond de la table et un changement concomitant.
    entete = racine / 'hub' / 'header'
    entete.write_bytes((b'#' + b'.' * 8190 + b'\n') * 1024)
    (racine / 'hub' / 'blocklist').write_text('# nouvelle liste\n')
    st, _ = recharger()
    verifier(st == 502 and fichiers() == avant and appels() == nb and propre()
             and not marqueur.exists() and not incomplet.exists(),
             'table de plus de 8 Mio, lot précédent intact sans publication ni rechargement')

    # Plusieurs contenus doivent changer. Une lecture tardive en erreur ne doit en publier aucun.
    (racine / 'hub' / 'header').write_text('# nouvelle table\n')
    (racine / 'hub' / 'blocklist').write_text('# nouvelle liste\n')
    sql("UPDATE bases SET source_password = source_password || 'x' WHERE mountpoint = 'B1'")
    for table in ('rover_reserved_mounts', 'ip_blocks'):
        sql(f'ALTER TABLE {table} RENAME TO indisponible')
        try:
            st, _ = recharger()
            verifier(st == 502 and fichiers() == avant and appels() == nb and propre(),
                     f'{table} inaccessible, aucun remplacement ni rechargement')
        finally:
            sql(f'ALTER TABLE indisponible RENAME TO {table}')

    # Le quatrième nom ne peut pas recevoir un fichier. Ne pas suivre un lien ni effacer sa cible.
    droits = gen / 'rover.auth'
    secours = racine / 'droits'
    droits.rename(secours)
    droits.symlink_to(secours)
    try:
        st, doc = requete(h.port, 'PUT', '/api/v1/rover-access', {'reserved': []}, jeton=jeton)
        verifier(st == 200 and doc['caster_reloaded'] is False and doc['caster_error']
                 and droits.is_symlink() and fichiers() == avant and appels() == nb and propre(),
                 'droits enregistrés en base, quatrième fichier refusé et lot précédent intact')
    finally:
        droits.unlink()
        secours.rename(droits)

    for nom in ('sync.lock', 'reload-pending', 'publication-incomplete'):
        obstacle = prive / nom
        if obstacle.is_file():
            obstacle.unlink()
        obstacle.mkdir()
        try:
            st, _ = recharger()
            verifier(st == 502 and fichiers() == avant and appels() == nb and propre(),
                     f'{nom} impossible, aucun remplacement ni rechargement')
            if obstacle == incomplet:
                st, _ = sans_regenerer()
                verifier(st == 502 and appels() == nb and heure() == date and obstacle.is_dir(),
                         'marqueur de publication anormal, rechargement direct refusé')
        finally:
            obstacle.rmdir()

    retour.write_text('{"result":-1}')
    st, _ = recharger()
    apres = fichiers()
    verifier(st == 502 and appels() == nb + 1 and marqueur.is_file() and not incomplet.exists() and heure() == date,
             'refus du caster malgré HTTP 200, date inchangée et rechargement toujours dû')
    verifier(all(apres[n][1] != avant[n][1] for n in NOMS) and propre()
             and b'no-near' not in ligne_b1(apres) and b'public:*\n' in apres['rover.auth'][1],
             'quatre nouveaux contenus cohérents en attente de reprise')
    retour.write_text('{"result":1,"kept":["sourcetable","rover_auth"]}')
    for demande in (sans_regenerer, recharger):
        st, doc = demande()
        verifier(st == 502 and '(sourcetable.dat), comptes des rovers (rover.auth)' in str(doc) and marqueur.is_file()
                 and doc['code'] == 'caster_refused' and 'injoignable' not in doc['error']
                 and heure() == date and fichiers() == apres, 'fichiers gardés par le caster : nommés, rechargement toujours dû')
    st, doc = requete(h.port, 'PUT', '/api/v1/rover-access', {'reserved': []}, jeton=jeton)
    verifier(st == 200 and doc['caster_reloaded'] is False and 'rover.auth' in doc['caster_error'],
             'réglage enregistré, mais jamais annoncé comme pris en compte')
    # Refus d'un autre fichier : ce réglage-là est bien en service.
    retour.write_text('{"result":1,"kept":["blocklist"]}')
    st, doc = requete(h.port, 'PUT', '/api/v1/rover-access', {'reserved': []}, jeton=jeton)
    verifier(st == 200 and doc['caster_reloaded'] is True and 'caster_error' not in doc and marqueur.is_file(),
             'autre fichier refusé : comptes des rovers annoncés en service, rechargement toujours dû')
    nb += 4
    retour.write_text('{"result":"inconnu"}')
    st, _ = recharger()
    verifier(st == 502 and marqueur.is_file() and heure() == date and fichiers() == apres,
             'accusé invalide, rechargement toujours dû, fichiers inchangés')
    retour.write_text('{"result":0}')
    st, doc = recharger()
    verifier(st == 200 and doc['regenerated'] and not marqueur.exists() and heure() != date
             and fichiers() == apres and appels() == nb + 3 and propre(),
             'reprise sans réécriture après acceptation')
    retour.write_text('{}')
    st, doc = recharger()
    verifier(st == 200 and not doc['regenerated'] and appels() == nb + 4 and fichiers() == apres,
             'compatibilité du rechargement manuel sans modification et du retour sans champ result')

    # État laissé par une interruption juste avant le quatrième renommage. La demande
    # directe ne doit charger ni les anciens droits ni un lot dont la relecture échoue.
    nb = appels()
    date = heure()
    marqueur.touch(mode=0o600)
    incomplet.touch(mode=0o600)
    droits.write_bytes(avant['rover.auth'][1])
    mixte = fichiers()
    st, _ = sans_regenerer()
    verifier(st == 502 and appels() == nb and heure() == date and fichiers() == mixte
             and marqueur.is_file() and incomplet.is_file(), 'rechargement direct du lot incomplet refusé')
    sql('ALTER TABLE ip_blocks RENAME TO indisponible')
    try:
        st, _ = recharger()
        verifier(st == 502 and appels() == nb and heure() == date and fichiers() == mixte
                 and marqueur.is_file() and incomplet.is_file(), 'relecture en erreur, interdiction maintenue')
    finally:
        sql('ALTER TABLE indisponible RENAME TO ip_blocks')
    retour.write_text('{"result":-1}')
    st, _ = recharger()
    corrige = fichiers()
    verifier(st == 502 and appels() == nb + 1 and heure() == date and marqueur.is_file() and not incomplet.exists()
             and all(corrige[n] == apres[n] for n in NOMS[:-1]) and corrige['rover.auth'][1] == apres['rover.auth'][1]
             and corrige['rover.auth'][0] != mixte['rover.auth'][0] and propre(),
             'seul rover.auth réparé, le refus du caster laisse un rechargement simple en attente')
    retour.write_text('{"result":0}')
    st, _ = sans_regenerer()
    verifier(st == 200 and appels() == nb + 2 and heure() != date and fichiers() == corrige and not marqueur.exists(),
             'après vérification complète, reprise directe permise sans réécriture')

    # Arrêt après le dernier remplacement, sans autre changement en base.
    incomplet.touch(mode=0o600)
    st, doc = recharger()
    verifier(st == 200 and doc['regenerated'] and appels() == nb + 3 and fichiers() == corrige
             and not incomplet.exists() and not marqueur.exists() and propre(),
             'lot déjà cohérent, vérification et rechargement sans réécriture même sans reload-pending')

    # Restes d'un arrêt brutal, posés avant une publication. Le compteur des noms repart de
    # zéro au démarrage et le numéro de processus se répète dans un conteneur : les secours
    # portent donc exprès les noms que le Hub va prendre.
    pid = h.p.pid
    ancien = b'ancien:secret\n'
    temporaires = [gen / '.tmp-1-0', gen / f'.tmp-{pid}-0', gen / f'.tmp-{pid}-999']
    for reste in temporaires:
        reste.write_bytes(b'jamais:publie\n')
    orphelins = [gen / f'.avant-{pid}-{n}' for n in range(200)] + [gen / '.avant-1-0']
    for reste in orphelins:
        reste.write_bytes(ancien)
    jumeau = gen / '.avant-2-7'
    os.link(gen / 'source.auth', jumeau)
    # Tout ce qui suit ressemble à un reste sans en être un : jamais touché.
    cible = racine / 'cible-du-lien'
    cible.write_bytes(ancien)
    lien = gen / '.avant-3-0'
    lien.symlink_to(cible)
    sous_dossier = gen / '.tmp-4-0'
    sous_dossier.mkdir()
    (sous_dossier / 'dedans').write_bytes(ancien)
    etrangers = [gen / n for n in ('.tmp-5-0x', '.avant-5', '.avant-5-', '.avant--5', '.avant-a-1', 'x.tmp-5-0',
                                   '.tmp-5-0-1', '.avant-5-0.bak', '.tmp-', '.avant-+5-0', '.tmp-5 -0')]
    for f in etrangers:
        f.write_bytes(ancien)
    intacts = set(NOMS) | {lien.name, sous_dossier.name} | {f.name for f in etrangers}

    def presents():
        return {q.name for q in gen.iterdir()}

    def secours_presents():
        return {q.name for q in orphelins + [jumeau] if q.exists()}

    # Publication qui échoue à la préparation : les temporaires partent, les secours restent
    # (la génération précédente n'est retirée qu'après une publication complète réussie).
    nb = appels()
    droits.rename(secours)
    droits.symlink_to(secours)
    try:
        st, _ = recharger()
        verifier(st == 502 and appels() == nb and not any(t.exists() for t in temporaires)
                 and len(secours_presents()) == len(orphelins) + 1,
                 'publication refusée : temporaires retirés, secours conservés')
    finally:
        droits.unlink()
        secours.rename(droits)
    for reste in temporaires:
        reste.write_bytes(b'jamais:publie\n')

    (racine / 'hub' / 'header').write_text('# table après arrêt brutal\n')
    st, doc = recharger()
    apres_restes = fichiers()
    verifier(st == 200 and doc['regenerated'] and appels() == nb + 1,
             'publication réussie malgré les restes aux noms attendus')
    verifier(apres_restes['sourcetable.dat'][1] != corrige['sourcetable.dat'][1]
             and b'apr\xc3\xa8s arr\xc3\xaat brutal' in apres_restes['sourcetable.dat'][1]
             and all(apres_restes[n] == corrige[n] for n in NOMS[1:]),
             'seule la table change, les trois autres fichiers gardent contenu et inode')
    verifier(presents() == intacts, 'restes .tmp-<n>-<n> et .avant-<n>-<n> retirés, rien d\'autre')
    verifier(lien.is_symlink() and cible.read_bytes() == ancien and (sous_dossier / 'dedans').read_bytes() == ancien
             and all(f.read_bytes() == ancien for f in etrangers),
             'lien, dossier et noms voisins intacts, cible du lien intacte')
    verifier(not incomplet.exists() and not marqueur.exists(), 'aucun marqueur après le ménage')

    # caster.yaml manquant : un secours qui en porte la balise en est peut-être le seul
    # exemplaire. Il reste, sans gêner la publication, jusqu'au retour de caster.yaml.
    balises = '# début : bloc VBS géré par le hub\n# fin : bloc VBS géré par le hub\n'.encode()
    yaml_secours = gen / f'.avant-{pid}-1000'
    yaml_secours.write_bytes(b'ports: 2101\n' + balises)
    autre = gen / '.avant-9-9'
    autre.write_bytes(ancien)
    (racine / 'hub' / 'header').write_text('# table sans caster.yaml\n')
    st, doc = recharger()
    verifier(st == 200 and doc['regenerated'] and presents() == intacts | {yaml_secours.name}
             and yaml_secours.read_bytes() == b'ports: 2101\n' + balises,
             'caster.yaml absent : son secours possible est conservé, l\'autre reste est retiré')
    verifier('caster.yaml absent : le secours ' + yaml_secours.name in h.texte(),
             'le journal nomme le secours conservé')
    (gen / 'caster.yaml').write_bytes(b'ports: 2102\n' + balises)
    st, doc = recharger()
    verifier(st == 200 and presents() == intacts | {'caster.yaml'}
             and (gen / 'caster.yaml').read_bytes() == b'ports: 2102\n' + balises,
             'caster.yaml revenu : le secours devenu inutile est retiré, caster.yaml intact')

    # Journal détaillé du caster : demandé jusqu'à une date ; passée, le bloc est vidé et le caster, rechargé,
    # efface ce journal.
    livre = (Path(__file__).resolve().parents[3] / 'deploy/caster/caster.yaml').read_bytes()
    fin = '# fin : bloc du journal détaillé géré par le hub\n'.encode()
    allume = livre.replace(fin, b'log_detail_file:  journal-detaille.log\n' + fin)
    verifier(livre.count(fin) == 1, 'caster.yaml livré : la place du journal détaillé y est, vide')

    def servi(delai):
        sql("INSERT INTO settings (key, value) VALUES ('caster:reglages', jsonb_build_object('log_detail_until', to_char("
            f"now() AT TIME ZONE 'UTC' + interval '{delai}', 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"')))"
            " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value")
        nb = appels()
        st, _ = recharger()
        return st == 200 and appels() == nb + 1 and (gen / 'caster.yaml').read_bytes()

    st, _ = requete(h.port, 'PUT', '/api/v1/public-pages/settings', {'pages_publiques.vie_privee': True, 'pages_publiques.rover': True}, jeton=jeton)
    verifier(st == 200, 'pages « Vie privée » et « Rover » allumées')

    def annonce():
        st, _, corps = brut(h.port, 'GET', '/vie-privee')
        st2, _, corps2 = brut(h.port, 'GET', '/rover')
        dit = {st == 200 and 'Journal de dépannage' in corps.decode(), st2 == 200 and 'Dépannage en cours' in corps2.decode()}
        verifier((st, st2) == (200, 200) and len(dit) == 1, 'les deux pages disent la même chose')
        return dit.pop()

    def choisir(valeur):
        st, _ = requete(h.port, 'PUT', '/api/v1/caster/settings', {'log_detail': valeur}, jeton=jeton)
        return st == 200

    (gen / 'caster.yaml').write_bytes(livre)
    verifier(not annonce(), 'éteint : la page publique n\'annonce aucun journal de dépannage')
    verifier(choisir('24h') and annonce(), 'choisi dans Vigie : la page publique le dit aussitôt')
    st, _ = recharger()
    verifier(st == 200 and (gen / 'caster.yaml').read_bytes() == allume, 'choisi dans Vigie : écrit pour le caster')
    verifier(choisir('off') and not annonce(), 'éteint dans Vigie : la page publique ne l\'annonce plus')
    verifier(servi('1 hour') == allume, 'journal détaillé demandé : écrit pour le caster, le reste à l\'octet près')
    verifier(servi('-1 second') == livre, 'fin passée : retiré')
    verifier(servi('30 days') == livre, 'plus de 24 h : jamais allumé')
    verifier(servi('24 hours') == allume, 'encore demandé : écrit')
    verifier(servi('24 hours 10 minutes') == livre, 'à plus de 24 h 05 : jamais allumé')
    verifier(servi('24 hours 4 minutes') == allume, 'horloge du hub en avance de moins de 5 minutes : écrit')
    sql("UPDATE settings SET value = '{\"log_detail_until\": 5}' WHERE key = 'caster:reglages'")
    st, _ = recharger()
    verifier(st == 200 and (gen / 'caster.yaml').read_bytes() == livre, 'réglage illisible : éteint')

    # En permanence : reste jusqu'au choix suivant. Le hub efface lui-même les fichiers que le réglage ne
    # permet pas, aussitôt et sans attendre le caster (ici un faux : il n'efface rien).
    permanent = livre.replace(fin, b'log_detail_file:  journal-detaille.log\nlog_detail_keep:  true\n' + fin)

    def date(jours):
        return time.strftime('journal-detaille.log.%Y%m%dT%H%M%SZ', time.gmtime(time.time() + 86400 * jours))

    def poser(*noms):
        for nom in noms:
            (gen / nom).write_text('position exacte\n')

    def restes():
        return sorted(p.name for p in gen.glob('journal-detaille.log*'))

    def en_service():
        return (gen / 'caster.yaml').read_bytes()

    def dit(page):
        return brut(h.port, 'GET', page)[2].decode()

    recent, vieux = [date(-1), date(-27)], [date(-28.1), date(-31), date(-400)]
    poser('journal-detaille.log', *recent, *vieux)
    nb = appels()
    verifier(choisir('always') and en_service() == permanent and appels() == nb + 1,
             'en permanence : écrit et rechargé aussitôt')
    verifier(restes() == sorted(recent), f'en permanence : ne restent que les fichiers ouverts il y a moins de 28 jours : {restes()}')
    verifier('30 jours au plus, puis effacées' in dit('/vie-privee') and '30 jours au plus, puis les efface' in dit('/rover'),
             'en permanence : les deux pages publiques donnent la durée')
    verifier('30 days at most, then erased' in dit('/vie-privee?lang=en') and '30 days at most, then erases' in dit('/rover?lang=en'),
             'et en anglais')
    nb = appels()
    verifier(choisir('always') and appels() == nb and restes() == sorted(recent), 'même choix : rien ne bouge')
    poser(date(5))
    verifier(recharger()[0] == 200 and en_service() == permanent and restes() == [],
             "un fichier daté du futur (l'horloge a reculé) : tous les âges sont faux, tout est effacé")
    poser(*recent)
    verifier(choisir('24h') and en_service() == allume and restes() == [], 'de la permanence aux 24 h : tout est effacé')
    poser('journal-detaille.log')
    verifier(choisir('always') and en_service() == permanent and restes() == [], 'des 24 h à la permanence : de même')
    poser(*recent)
    sql("UPDATE settings SET value = '{\"log_detail\": \"7d\"}' WHERE key = 'caster:reglages'")
    st, _ = recharger()
    verifier(st == 200 and en_service() == livre and restes() == [], 'valeur inconnue en base : « Réduites »')
    a_la_main = livre.replace(fin, b'log_level: DEBUG\n' + fin)
    (gen / 'caster.yaml').write_bytes(a_la_main)
    verifier(servi('1 hour') == a_la_main and 'bloc du journal détaillé absent ou modifié à la main' in h.texte(),
             'bloc modifié à la main : laissé, et dit')
    (gen / 'caster.yaml').write_bytes(livre)
    verifier(choisir('always') and en_service() == permanent, 'en permanence, avant l\'arrêt du caster')
    poser(*recent)
    fc.terminate()
    fc.wait(timeout=10)
    verifier(choisir('off') and en_service() == livre and restes() == [], 'éteint, caster arrêté : tout est effacé aussitôt')
    verifier('30 jours au plus' not in dit('/vie-privee') and '30 jours au plus' not in dit('/rover'),
             'éteint : plus rien d\'annoncé')
    (gen / 'caster.yaml').unlink()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    args = ap.parse_args()
    url = os.environ['MH_PUB_DB_URL']
    binaire = Path(args.c).resolve()
    socle.psql(url, 'postgres', 'CREATE DATABASE publication')
    with tempfile.TemporaryDirectory(prefix='publication-caster-') as dossier:
        racine = Path(dossier)
        fc, port, log = faux_caster(binaire.parent / 'faux-caster', racine / 'faux')
        try:
            h = socle.Hub(binaire, url, 'publication', racine / 'hub',
                          {'ADMIN_PASSWORD': ADMIN, 'CASTER_ADM_PORT': str(port), 'MH_RUN_DIR': str(racine / 'prive')})
            try:
                essai(h, racine, url, fc)
            finally:
                code = h.arreter()
            verifier(code == 0, 'arrêt propre du hub')
            socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
            verifier(not socle.ECHECS, 'aucune erreur des assainisseurs')
        finally:
            fc.terminate()
            fc.wait(timeout=10)
            log.close()


if __name__ == '__main__':
    main()
