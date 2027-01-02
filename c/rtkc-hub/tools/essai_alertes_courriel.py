#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Courriel seul, sans webhook ni Telegram. Vrais hub C et PostgreSQL jetable, faux SMTP sur la boucle locale.
Chaque tour de distribution part dans un nouveau processus. Ni minuterie ni réseau extérieur.
"""
import argparse
import email
import email.policy
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
from banc import FauxSmtp  # noqa: E402
from essai_alertes_envois import ADMIN, MDP, ECHECS, login, requete, socle, tour_veille, verifier  # noqa: E402

NOM = 'essai_courriel'
CHEMIN = '/api/v1/alert-deliveries/test-email'
BOITE = 'admin@reseau.invalid'


def jouer(url, racine, hub, distribution, serveur):
    def sql(texte):
        return socle.psql(url, NOM, texte)

    def distribuer():
        env = dict(os.environ, MH_PUB_DB_URL=socle.url_pour(url, NOM))
        subprocess.run([distribution, '--courriel', str(serveur.port)], env=env, check=True, timeout=30)

    def lettres():
        with serveur.verrou:
            return [(m['a'], email.message_from_bytes(m['data'], policy=email.policy.default).get_content())
                    for m in serveur.messages]

    def lancer(avec_smtp=True):
        env = {'ADMIN_PASSWORD': ADMIN, 'HUB_PUBLIC_URL': 'https://vigie.reseau.invalid/'}
        if avec_smtp:
            env.update(SMTP_FROM='hub@reseau.invalid', SMTP_URL=f'smtp://essai:factice@127.0.0.1:{serveur.port}?tls=none')
        h = socle.Hub(hub, url, NOM, racine / 'hub', env)
        if not h.attendre():
            h.arreter()
            raise RuntimeError('hub indisponible')
        return h

    def arreter(h):
        verifier(h.arreter() == 0, 'arrêt propre')
        socle.ECHECS.clear()
        socle.sans_rapport_assainisseur(h.texte(), 'journal')
        ECHECS.extend(socle.ECHECS)

    def canaux(h, jeton):
        st, js = requete(h.port, 'GET', '/api/v1/me/channels?watch=true', jeton=jeton)
        return st == 200 and js.get('network')

    socle.psql(url, 'postgres', f'CREATE DATABASE {NOM}')
    h = lancer(False)
    try:
        adm = login(h.port, 'admin', ADMIN, None)[1]['token']
        verifier(canaux(h, adm) == {'email': False, 'other': False}, 'absence de canal signalée')
        verifier(requete(h.port, 'POST', CHEMIN, {}, jeton=adm)[0] == 400, 'aucun faux succès sans SMTP')
        sql(f"UPDATE users SET email='{BOITE}' WHERE username='admin'")
        sql("INSERT INTO users (username,password_hash,email,role,disabled)"
            " VALUES ('ancien','x','ancien@reseau.invalid','admin',true)")
        # Un hub sans webhook ni Telegram, avant le courriel : les alertes sont marquées « annoncées »
        # sans avoir été envoyées à personne.
        sql("INSERT INTO alerts (key,level,source,message,notified_at,opened_at,resolved_at) VALUES"
            " ('essai:hier','warning','host','vieille panne',now()-interval '3 days',now()-interval '3 days',"
            " now()-interval '2 days')")
        sql("INSERT INTO alerts (key,level,source,message,notified_at,opened_at) VALUES"
            " ('essai:encours','warning','host','panne jamais envoyée',now()-interval '1 day',now()-interval '1 day')")
    finally:
        arreter(h)
    h = lancer()
    try:
        adm = login(h.port, 'admin', ADMIN, None)[1]['token']
        verifier(canaux(h, adm) == {'email': True, 'other': False}, 'seul le courriel est réglé')
        requete(h.port, 'POST', '/api/v1/users', {'username': 'operateur.courriel', 'password': MDP,
                                                 'role': 'operator'}, jeton=adm)
        op = login(h.port, 'operateur.courriel', MDP, None)[1]['token']
        verifier(requete(h.port, 'POST', CHEMIN, {})[0] == 401, 'compte nécessaire')
        verifier(requete(h.port, 'POST', CHEMIN, {}, jeton=op)[0] == 403, 'essai réservé à l’administrateur')
        verifier(requete(h.port, 'POST', CHEMIN, {'to': 'autre@reseau.invalid'}, jeton=adm)[0] == 400,
                 'pas de destinataire libre')
        avant = len(lettres())
        serveur.options['auth_refus'] = True
        st, rep = requete(h.port, 'POST', CHEMIN, {}, jeton=adm)
        verifier(st == 502 and rep == {'code': 'smtp_auth'} and len(lettres()) == avant,
                 'refus du serveur de courriel expliqué sans afficher le dialogue')
        serveur.options['auth_refus'] = False
        st, rep = requete(h.port, 'POST', CHEMIN, {}, jeton=adm)
        verifier(st == 429 and rep.get('code') == 'rate_limited' and 0 < rep.get('retry_after_s', 0) <= 60 and
                 len(lettres()) == avant, f'un seul essai par minute ({st} {rep})')
        arreter(h)  # la limite est tenue en mémoire
        h = lancer()
        adm = login(h.port, 'admin', ADMIN, None)[1]['token']
        st, rep = requete(h.port, 'POST', CHEMIN, {}, jeton=adm)
        verifier(st == 200 and rep == {'ok': True} and len(lettres()) == avant + 1 and
                 lettres()[-1][0] == [f'<{BOITE}>'], 'message d’essai reçu par le compte connecté')
        requete(h.port, 'POST', '/api/v1/auth/forgot', {'login': 'admin'})
        verifier(any('https://vigie.reseau.invalid/#reinitialiser=' in corps for _, corps in lettres()),
                 'lien reçu à l’adresse de Vigie')
    finally:
        arreter(h)

    # Arrivée du courriel sur un hub déjà en service : aucun « résolu » pour une panne jamais envoyée.
    avant = len(lettres())
    distribuer()
    sql("UPDATE alerts SET resolved_at=now() WHERE key='essai:encours'")
    distribuer()
    distribuer()
    verifier(len(lettres()) == avant and
             sql("SELECT count(*) FROM alerts WHERE key IN ('essai:hier','essai:encours')"
                 " AND resolve_notified_at IS NULL") == '0',
             'aucun « résolu » pour des pannes jamais envoyées par courriel, et elles sont closes')

    # La mesure porte uniquement sur les trois notifications produites ci-dessous.
    avant = len(lettres())
    sql("INSERT INTO alerts (key,level,source,message) VALUES ('caster:down','critical','caster','diffusion interrompue')")
    distribuer()
    distribuer()
    recues = lettres()[avant:]
    verifier(len(recues) == 1 and 'diffusion interrompue' in recues[0][1] and recues[0][0] == [f'<{BOITE}>'],
             'caster arrêté, une alerte, aucun doublon au redémarrage')
    sql("UPDATE alerts SET resolved_at=now() WHERE key='caster:down'")
    distribuer()
    distribuer()
    recues = lettres()[avant:]
    verifier(len(recues) == 2 and 'résolu' in recues[-1][1] and 'diffusion interrompue' in recues[-1][1],
             'une seule résolution')
    verifier(sql("SELECT count(*) FROM alert_deliveries d JOIN alerts a ON a.id=d.alert_id"
                 " WHERE a.key='caster:down' AND d.channel='email' AND NOT d.owner AND d.ok") == '2',
             'ouverture et résolution notées dans l’historique du réseau')
    sql("UPDATE alerts SET opened_at=now()-interval '2 hours', resolved_at=now()-interval '1 hour' WHERE key='caster:down'")
    sql("INSERT INTO bases (mountpoint,origin,state,country) SELECT 'E'||i,'local','active','FRA'"
        " FROM generate_series(1,50) i")
    sql("INSERT INTO alerts (key,level,source,mountpoint,message,opened_at)"
        " SELECT 'base:silent:'||mountpoint,'warning','base',mountpoint,'aucune source',now()-interval '45 seconds'"
        " FROM bases WHERE mountpoint LIKE 'E%'")
    distribuer()
    distribuer()
    recues = lettres()[avant:]
    verifier(len(recues) == 3 and '50 bases sur 50' in recues[-1][1], 'cinquante bases muettes, un résumé unique')


    # Les tâches de fond et les événements de compte ont déjà leur envoi à l’ouverture.
    avant = len(lettres())
    sql("INSERT INTO alerts (key,level,source,message) VALUES "
        "('hub:poller','critical','hub','envoi immédiat'),"
        "('securite:compte','warning','securite','envoi immédiat'),"
        "('securite:demarrage:essai','warning','securite','contrôle au démarrage')")
    distribuer()
    distribuer()
    verifier(len(lettres()) == avant + 1 and 'contrôle au démarrage' in lettres()[-1][1] and
             sql("SELECT count(*) FROM alerts WHERE message='envoi immédiat' AND notified_at IS NULL") == '0',
             'pas de doublon après un envoi immédiat, les alertes du démarrage sont envoyées')

    avant = len(lettres())
    sql("UPDATE alerts SET resolved_at=now() WHERE key='hub:poller'")
    distribuer()
    distribuer()
    verifier(len(lettres()) == avant and
             sql("SELECT resolve_notified_at IS NOT NULL FROM alerts WHERE key='hub:poller'") == 't',
             'fin du redémarrage du collecteur traitée sans envoyer de courriel')

    # Un administrateur peut aussi être le propriétaire de la base concernée.
    sql("INSERT INTO bases (mountpoint,origin,state,country,owner_id)"
        " SELECT 'PERSO','local','active','FRA',id FROM users WHERE username='admin'")
    sql("INSERT INTO alerts (key,level,source,mountpoint,message)"
        " VALUES ('base:essai:PERSO','warning','base','PERSO','notification commune')")
    avant = len(lettres())
    distribuer()
    distribuer()
    verifier(len(lettres()) == avant + 1 and 'notification commune' in lettres()[-1][1] and
             sql("SELECT owner_notified_at IS NOT NULL AND notified_at IS NOT NULL"
                 " FROM alerts WHERE key='base:essai:PERSO'") == 't',
             'un seul courriel quand un même compte est administrateur et propriétaire')

    # Le second compte est servi au tour suivant. Le premier ne reçoit pas une deuxième copie.
    sql("UPDATE users SET disabled=false WHERE username='ancien'")
    sql("INSERT INTO alerts (key,level,source,message) VALUES ('host:essai','warning','host','second compte')")
    avant = len(lettres())
    class Reponses:
        def __init__(self):
            self.essais = 0

        def get(self, cle):
            if cle == 'RCPT':
                self.essais += 1
                if self.essais == 2:
                    return '450 indisponible\r\n'
            return None

    serveur.options['reponses'] = Reponses()
    distribuer()
    verifier(len(lettres()) == avant + 1 and
             sql("SELECT notified_at IS NULL FROM alerts WHERE key='host:essai'") == 't',
             'un destinataire indisponible, alerte en attente')
    del serveur.options['reponses']
    distribuer()
    distribuer()
    verifier([a for a, _ in lettres()[avant:]] == [[f'<{BOITE}>'], ['<ancien@reseau.invalid>']] and
             sql("SELECT notified_at IS NOT NULL FROM alerts WHERE key='host:essai'") == 't',
             'seul le destinataire manquant est repris après redémarrage')


    def vers(adresse, depuis):
        return [corps for a, corps in lettres()[depuis:] if a == [f'<{adresse}>']]

    def attente(motif):
        return sql(f"SELECT count(*) FROM alerts WHERE message LIKE '{motif}%' AND notified_at IS NULL")

    # Une adresse que le serveur de courriel refuse pour de bon ne bloque pas les autres alertes.
    avant = len(lettres())
    serveur.options['rcpt_refus'] = {'<ancien@reseau.invalid>': '550 boite inconnue\r\n'}
    sql("INSERT INTO alerts (key,level,source,message) VALUES ('essai:r1','warning','host','refus un'),"
        " ('essai:r2','warning','host','refus deux')")
    for _ in range(3):
        distribuer()
    recus = vers(BOITE, avant)
    verifier(len(recus) == 2 and attente('refus') == '0',
             f'adresse refusée : les deux alertes partent aux autres, une fois ({len(recus)}, {attente("refus")})')
    # Un destinataire indisponible pour un moment : les autres reçoivent tout, lui plus tard.
    avant = len(lettres())
    serveur.options['rcpt_refus'] = {'<ancien@reseau.invalid>': '450 plus tard\r\n'}
    sql("INSERT INTO alerts (key,level,source,message) VALUES ('essai:t1','warning','host','tard un'),"
        " ('essai:t2','warning','host','tard deux')")
    for _ in range(4):
        distribuer()
    verifier(len(vers(BOITE, avant)) == 2 and attente('tard') == '2',
             f'destinataire indisponible : les autres alertes ne l’attendent pas ({len(vers(BOITE, avant))})')
    del serveur.options['rcpt_refus']
    for _ in range(3):
        distribuer()
    verifier(len(vers('ancien@reseau.invalid', avant)) == 2 and len(vers(BOITE, avant)) == 2 and attente('tard') == '0',
             'le destinataire revenu reçoit ses deux alertes, sans doublon chez les autres')

    # Le propriétaire d'une base dont le compte est désactivé ne reçoit plus rien.
    sql("INSERT INTO users (username,password_hash,email,role,disabled)"
        " VALUES ('parti','x','parti@reseau.invalid','owner',true)")
    sql("INSERT INTO bases (mountpoint,origin,state,country,owner_id)"
        " SELECT 'PARTI','local','active','FRA',id FROM users WHERE username='parti'")
    sql("INSERT INTO alerts (key,level,source,mountpoint,message)"
        " VALUES ('base:essai:PARTI','warning','base','PARTI','compte fermé')")
    avant = len(lettres())
    distribuer()
    distribuer()
    verifier(vers('parti@reseau.invalid', avant) == [], 'aucun courriel à un compte désactivé')

    # Une reprise après une longue panne reste limitée à trois courriels par tour.
    avant = len(lettres())
    sql("INSERT INTO alerts (key,level,source,message,opened_at) SELECT"
        " 'essai:ancien:'||i,'warning','host','ancien '||i,now()-interval '10 minutes' FROM generate_series(1,3) i")
    distribuer()
    verifier(len(lettres()) == avant + 3, 'trois messages au plus au premier tour de reprise')
    distribuer()
    distribuer()
    verifier(len(lettres()) == avant + 6 and
             len({(tuple(a), corps) for a, corps in lettres()[avant:]}) == 6 and
             sql("SELECT count(*) FROM alert_deliveries d JOIN alerts a ON a.id=d.alert_id"
                 " WHERE a.key LIKE 'essai:ancien:%' AND NOT d.ok") == '0',
             'six courriels distincts pour trois alertes anciennes, aucun faux échec de livraison')

    # Seule la grappe que base_jetable.sh vient de créer peut être arrêtée.
    dossier = Path(os.environ['MH_PUB_DB_DOSSIER']).resolve()
    donnees = Path(sql('SHOW data_directory')).resolve()
    if not dossier.name.startswith('base-jetable.') or donnees != dossier / 'donnees':
        raise RuntimeError('grappe jetable du test requise')
    version = (donnees / 'PG_VERSION').read_text().strip()
    pg = Path(os.environ.get('PG_BIN') or f'/usr/lib/postgresql/{version}/bin') / 'pg_ctl'
    prefixe = ['runuser', '-u', 'postgres', '--'] if os.getuid() == 0 else []
    commande = [*prefixe, pg, '-D', donnees, '-w', '-t', '60']
    options = f"-h 127.0.0.1 -p {int(sql('SHOW port'))} -k {dossier} -c fsync=off"
    machine = racine / 'veille'
    shutil.copytree(ICI.parents[2] / 'deploy' / 'host', machine / 'deploy' / 'host')
    h = lancer()
    try:
        (machine / '.env').write_text(f'HUB_HTTP_BIND=127.0.0.1:{h.port}\n'
                                      f'SMTP_URL=smtp://essai:factice@127.0.0.1:{serveur.port}\n'
                                      'SMTP_FROM=hub@reseau.invalid\nALERT_WATCH_EMAIL=veille@reseau.invalid\n')
        verifier(tour_veille(machine), 'première sonde de la veille')
        avant = len(lettres())
        subprocess.run(commande + ['-m', 'fast', 'stop'], check=True)
        try:
            verifier(all(tour_veille(machine) for _ in range(4)), 'quatre sondes, PostgreSQL arrêté')
            recues = lettres()[avant:]
            verifier(len(recues) == 1 and recues[0][0] == ['<veille@reseau.invalid>'] and
                     'la base de données ne répond plus' in recues[0][1], 'un seul courriel hors base')
        finally:
            subprocess.run(commande + ['-l', dossier / 'journal.log', '-o', options, 'start'], check=True)
        verifier(all(tour_veille(machine) for _ in range(4)), 'quatre sondes, PostgreSQL relancé')
        recues = lettres()[avant:]
        verifier(len(recues) == 2 and recues[1][0] == ['<veille@reseau.invalid>'] and
                 'résolu' in recues[1][1], 'un seul retour à la normale par la veille')
    finally:
        arreter(h)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--c', required=True, type=Path)
    parser.add_argument('--distribution', required=True, type=Path)
    a = parser.parse_args()
    serveur = FauxSmtp({'auth': 'PLAIN'}, ('essai', 'factice'))
    try:
        with tempfile.TemporaryDirectory() as d:
            jouer(os.environ['MH_PUB_DB_URL'], Path(d), a.c.resolve(), a.distribution.resolve(), serveur)
    finally:
        serveur.arreter()
    print(f'Courriel des alertes, {len(ECHECS)} échec(s)')
    return int(bool(ECHECS))


if __name__ == '__main__':
    sys.exit(main())
