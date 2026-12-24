#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le DNS dynamique dit ce qu'il fait vraiment (hub C seul, base jetable, FAUX fournisseur sur 127.0.0.1 : jamais un
vrai fournisseur ni un vrai DNS). Vérifie :
  - rien n'est automatique et l'API le dit ; un serveur en panne encore présent dans le DNS lève une alerte sans qu'un
    cycle soit lancé, sans aucune requête au fournisseur, et l'alerte se ferme au retour du serveur ;
  - écriture faite mais réponse perdue, puis retour à l'état d'avant : le fournisseur est relu et le DNS réparé ;
  - un serveur sans mesure valable (sonde neuve, périmée, coupée) n'est jamais retiré du DNS ;
  - la dernière adresse IPv4 publiée n'est jamais retirée, même s'il reste une IPv6 saine ;
  - les alertes décrivent l'action réelle (à blanc, retiré, gardé, suspendu) et se ferment à l'extinction, au retrait
    du serveur ou du groupe, et quand les alertes du groupe sont coupées.

  tools/base_jetable.sh python3 -I tools/essai_dns_verite.py --c build/mh-backoffice-san
"""
import sys
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_dns_repartition as socle  # noqa: E402
from essai_dns_repartition import appel, banc, connexion, message, psql, verifier  # noqa: E402

R = '/api/v1/dns/repartition/settings'
S = '/api/v1/dns/repartition/status'
C = '/api/v1/dns/repartition/cycle'
ACTIF = 'ecrire chez le fournisseur'
ORIGINE = "revenir a l'enregistrement d'origine"
NOM = 'verite.exemple.org'
A, B, V6 = '192.0.2.1', '192.0.2.2', '2001:db8::3'


def essais(args, st, racine):
    faux = socle.Faux()
    faux.demarrer()
    st['env_extra'] = {'MH_DNS_ESSAI_BASE': f'http://127.0.0.1:{faux.port}', 'MH_DNS_ESSAI_VEILLE_S': '1'}
    port = banc.port_libre()
    hub = banc.Hub('c-dns-verite', Path(args.c).resolve(), banc.env_hub(st, 'essai', port, racine), port, racine)
    pg = st['pg_port']
    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        s, v = appel(port, 'POST', '/api/v1/dns-credentials', admin,
                     {'provider': 'cloudflare', 'zone': 'exemple.org', 'credentials': {'api_token': socle.FAUX_JETON}})
        acces = v['id'] if s == 200 else ''
        psql(pg, "UPDATE dns_credentials SET check_result = 'read_access_verified', checked_at = now()")
        for nom in ('a', 'b', 'c'):
            psql(pg, f"INSERT INTO service_probes (name, mountpoint, interval_s) VALUES ('sonde-{nom}', 'MP', 60)")

        def sonde(nom, etat, age=0):
            psql(pg, f"UPDATE service_probes SET state = '{etat}', last_at = now() - interval '{age} seconds',"
                     f" failures = {0 if etat == 'ok' else 3} WHERE name = 'sonde-{nom}'")

        def srv(nom, adresse, **kw):
            return dict({'nom': nom, 'adresse': adresse, 'sonde': f'sonde-{nom}'}, **kw)

        def groupe(*serveurs, **kw):
            return dict({'id': 'g', 'acces': acces, 'nom': NOM, 'serveurs': list(serveurs), 'intervalle_s': 30,
                         'cycles_retrait': 3, 'cycles_retour': 2}, **kw)

        def regler(**corps):
            s, v = appel(port, 'PUT', R, admin, corps)
            if s != 200:
                raise RuntimeError(f'réglage refusé : {s} {message(v)}')
            return v

        def cycle(n=1):
            """n cycles, l'intervalle minimal étant tenu pour écoulé (essai seulement)."""
            for _ in range(n):
                psql(pg, "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{dernier_changement}', '1')")
                g = appel(port, 'POST', C, admin, {})[1]['groupes'][0]
            return g

        def dns():
            return sorted(r['content'] for r in faux.cf['recs'].values() if r['name'] == NOM)

        def neuf(*adresses):
            """Départ à neuf : fonction éteinte, état oublié, alertes closes, contenu du faux DNS donné."""
            psql(pg, 'DELETE FROM dns_repartition_etat')
            regler(allume=False, mode='blanc', groupes=[])
            psql(pg, 'DELETE FROM dns_repartition_journal')
            psql(pg, "DELETE FROM alerts WHERE key LIKE 'dns-repartition:%'")
            faux.cf['recs'].clear()
            for a in adresses:
                faux.cf_ajouter(a, 300, nom=NOM)
                if ':' in a:
                    list(faux.cf['recs'].values())[-1]['type'] = 'AAAA'

        def alerte(cle):
            """Niveau et message de l'alerte ouverte, ou une chaîne vide."""
            return psql(pg, "SELECT level || ' ' || message FROM alerts WHERE resolved_at IS NULL"
                            f" AND key = 'dns-repartition:g:{cle}'")

        def attendre(cle, voulu, delai=20):
            """Attend la veille du hub (aucun cycle lancé) : `voulu` reçoit le texte de l'alerte."""
            fin = time.monotonic() + delai
            while True:
                t = alerte(cle)
                if voulu(t) or time.monotonic() >= fin:
                    return t
                time.sleep(0.3)

        print("L'API dit que rien n'est automatique")
        v = appel(port, 'GET', R, admin)[1]
        verifier('note et aide : aucune bascule automatique, lancer le cycle', 'aucune bascule automatique' in v['note'].lower()
                 and 'lance le cycle' in v['help']['mode'] and 'à la main' in v['help']['cycles_retrait'], message(v['note']))

        print('Serveur sans mesure valable : jamais retiré')
        neuf(A, B)
        sonde('a', 'ok')
        regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('b', B))])
        g = cycle()
        verifier('premier cycle, sonde de b neuve : b reste dans le DNS', dns() == [A, B] and 'erreur' not in g, f'{dns()} {message(g)}')
        verifier('… et le compte rendu le dit', g.get('sans_mesure') == ['b'], message(g))
        sonde('b', 'ok', age=3600)
        cycle(4)
        verifier('mesure périmée : b reste dans le DNS', dns() == [A, B], str(dns()))
        psql(pg, "UPDATE service_probes SET enabled = false WHERE name = 'sonde-b'")
        sonde('b', 'down')
        cycle(4)
        verifier('sonde coupée : b reste dans le DNS', dns() == [A, B], str(dns()))
        psql(pg, "UPDATE service_probes SET enabled = true WHERE name = 'sonde-b'")

        print('En panne dès la première mesure : alerte')
        cycle()
        t = attendre('b', bool)
        verifier('serveur écarté dès sa première mesure : alerte critique ouverte', dns() == [A] and t.startswith('critical '), f'{dns()} {t}')
        verifier("… qui dit qu'il n'est pas dans le DNS", "n'est pas dans la réponse DNS" in t, t)

        print('Serveur en panne encore présent dans le DNS, aucun cycle lancé')
        neuf(A, B)
        sonde('b', 'ok')
        regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('b', B))])
        cycle()
        n = len(faux.requetes)
        sonde('b', 'down')
        t = attendre('b', bool)
        verifier('alerte critique levée par la veille du hub', t.startswith('critical ') and 'encore présent dans le DNS' in t
                 and 'lancer le cycle' in t, t)
        v = appel(port, 'GET', S, admin)[1]['groupes'][0]
        verifier("l'état montre b publié et en panne", [(x['publie'], x.get('mesure')) for x in v['serveurs']] == [(True, 'ok'), (True, 'panne')],
                 message(v))
        verifier('AUCUNE bascule automatique : zéro requête au fournisseur, DNS inchangé', len(faux.requetes) == n and dns() == [A, B],
                 str(faux.requetes[n:]))
        sonde('b', 'ok')
        verifier('retour du serveur : alerte fermée sans cycle', attendre('b', lambda x: not x) == '')
        sonde('b', 'down')
        attendre('b', bool)
        cycle(3)
        t = alerte('b')
        verifier("retiré par les cycles : l'alerte suit l'action réelle", dns() == [A] and "n'est pas dans la réponse DNS" in t, f'{dns()} {t}')
        sonde('b', 'ok')
        t = attendre('b', lambda x: 'répond de nouveau' in x)
        verifier("b répond mais n'est pas revenu dans le DNS : l'alerte le dit", 'pas revenu dans le DNS' in t, t)
        cycle(2)
        verifier('b revenu dans le DNS : alerte fermée', dns() == [A, B] and alerte('b') == '', f'{dns()} {alerte("b")}')

        print("Écriture faite, réponse perdue, puis retour à l'état d'avant")
        sonde('b', 'down')
        cycle(2)
        faux.perdre_reponses = 1
        g = cycle()
        faux.perdre_reponses = 0
        verifier('réponse perdue : erreur rendue, alerte ouverte, le fournisseur a pourtant supprimé b',
                 'erreur' in g and alerte('ecriture') != '' and dns() == [A], f'{message(g)} {dns()}')
        verifier("l'état du groupe est annoncé « à relire »", appel(port, 'GET', S, admin)[1]['groupes'][0].get('a_relire') is True)
        sonde('b', 'ok')
        n = len(faux.requetes)
        for _ in range(2):      # b revient avant la fin de l'intervalle : aucune écriture réussie entre-temps
            appel(port, 'POST', C, admin, {})
        verifier("pendant l'intervalle : aucune requête", len(faux.requetes) == n, str(faux.requetes[n:]))
        g = cycle()
        verifier('le fournisseur est relu et b revient dans le DNS', dns() == [A, B] and len(faux.requetes) > n, f'{message(g)} {dns()}')
        verifier("alerte d'écriture fermée", alerte('ecriture') == '', alerte('ecriture'))
        n = len(faux.requetes)
        g = cycle()
        verifier('puis plus rien à relire : zéro requête', g['decision'] == 'rien' and len(faux.requetes) == n, message(g))
        # retour arrière coupé, puis reprise : même relecture (l'origine a, b est remise à la main dans l'essai)
        sonde('b', 'down')
        cycle(3)
        faux.perdre_reponses = 1
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/g/revert', admin, {'confirmation': ORIGINE})
        faux.perdre_reponses = 0
        e = appel(port, 'GET', S, admin)[1]['groupes'][0]
        verifier('retour arrière coupé : à relire aussi', s == 502 and e.get('a_relire') is True, f'{s} {message(v)} {message(e)}')
        s, v = appel(port, 'POST', '/api/v1/dns/repartition/groups/g/revert', admin, {'confirmation': ORIGINE})
        t = attendre('b', lambda x: 'suspendu' in x)
        verifier("retour arrière fait : b, en panne, est de retour dans le DNS ; l'alerte dit le groupe suspendu",
                 s == 200 and dns() == [A, B] and 'suspendu' in t and 'présent dans le DNS' in t, f'{s} {dns()} {t}')

        print("Jamais une famille d'adresses vidée")
        neuf()
        for nom in ('a', 'b', 'c'):
            sonde(nom, 'ok')
        regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('b', B), srv('c', V6))])
        cycle()
        sonde('a', 'down')
        cycle(4)
        verifier('une IPv4 en panne, une autre saine : retirée', dns() == [B, V6], str(dns()))
        sonde('b', 'down')
        g = cycle(4)
        verifier('dernière IPv4 en panne, IPv6 saine : elle reste dans le DNS', dns() == [B, V6], f'{dns()} {message(g)}')
        t = attendre('b', bool)
        verifier("… et l'alerte dit qu'elle est gardée", 'gardé dans le DNS' in t, t)

        print("Alertes : à blanc, extinction, retrait")
        neuf()
        sonde('a', 'ok')
        sonde('b', 'ok')
        regler(allume=True, groupes=[groupe(srv('a', A), srv('b', B))])
        cycle()
        sonde('b', 'down')
        cycle(3)
        t = attendre('b', bool)
        verifier("à blanc : l'alerte dit que rien n'est écrit, jamais « retiré »", "rien n'est écrit" in t and 'retiré' not in t, t)
        j = psql(pg, "SELECT string_agg(detail, '|') FROM dns_repartition_journal WHERE genre = 'alerte'")
        verifier('… le journal aussi', "rien n'est écrit" in j and 'retiré' not in j, j)
        regler(allume=False)
        verifier("extinction pendant la panne : alerte fermée", attendre('b', lambda x: not x, 5) == '', alerte('b'))
        regler(allume=True)
        attendre('b', bool)
        cycle(3)
        regler(groupes=[groupe(srv('a', A), srv('b', B), alertes=False)])
        verifier('alertes du groupe coupées : alerte fermée', attendre('b', lambda x: not x, 5) == '', alerte('b'))
        regler(groupes=[groupe(srv('a', A), srv('b', B))])
        cycle(3)
        attendre('b', bool)
        regler(groupes=[groupe(srv('a', A))])
        verifier('serveur retiré du groupe : alerte fermée', attendre('b', lambda x: not x, 5) == '', alerte('b'))
        sonde('a', 'down')
        cycle(3)
        t = attendre('tous-en-panne', bool)
        verifier('tous en panne : alerte ouverte', t.startswith('critical '), t)
        regler(groupes=[])
        verifier('groupe retiré : toutes ses alertes fermées', attendre('tous-en-panne', lambda x: not x, 5) == '' and alerte('a') == '',
                 alerte('tous-en-panne') + alerte('a'))
    finally:
        rc = hub.arreter()
        faux.arreter()
    verifier('arrêt propre du hub', rc == 0, f'code {rc}')
    journal_hub = (racine / 'c-dns-verite.log').read_text(errors='replace')
    verifier("journal du hub sans rapport d'assainisseur", 'Sanitizer' not in journal_hub and 'runtime error' not in journal_hub,
             journal_hub[-2000:])


if __name__ == '__main__':
    socle.main(essais, 'essai_dns_verite')
