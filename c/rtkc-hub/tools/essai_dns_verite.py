#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Le DNS dynamique dit ce qu'il fait vraiment (hub C seul, base jetable, FAUX fournisseur sur 127.0.0.1 : jamais un
vrai fournisseur ni un vrai DNS). Vérifie :
  - rien n'est automatique et l'API le dit ; un serveur en panne encore présent dans le DNS lève une alerte sans qu'un
    cycle soit lancé, sans aucune requête au fournisseur, et l'alerte se ferme au retour du serveur ;
  - écriture faite mais réponse perdue, puis retour à l'état d'avant : le fournisseur est relu et le DNS réparé ;
  - un serveur sans mesure valable (sonde neuve, périmée, coupée) n'est jamais retiré du DNS ;
  - la dernière adresse IPv4 publiée n'est jamais retirée sans remplaçante, même s'il reste une IPv6 saine, même si elle
    n'est celle d'aucun serveur du groupe ; un secours IPv4 sain la remplace ;
  - hub tué pendant une écriture : au redémarrage, le fournisseur est relu avant de conclure ;
  - les alertes décrivent l'action réelle (à blanc, retiré, gardé, suspendu) et se ferment à l'extinction, au retrait
    du serveur ou du groupe, et quand les alertes du groupe sont coupées.

  tools/base_jetable.sh python3 -I tools/essai_dns_verite.py --c build/mh-backoffice-san
"""
import sys
import threading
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
ANCIENNE = '203.0.113.99'     # adresse d'aucun serveur du groupe


def essais(args, st, racine):
    faux = socle.Faux()
    faux.demarrer()
    st['env_extra'] = {'MH_DNS_ESSAI_BASE': f'http://127.0.0.1:{faux.port}', 'MH_DNS_ESSAI_VEILLE_S': '1'}
    port = banc.port_libre()

    def lancer(nom):
        return banc.Hub(nom, Path(args.c).resolve(), banc.env_hub(st, 'essai', port, racine), port, racine)

    hub = lancer('c-dns-verite')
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

        print('Mode actif, aucun cycle encore lancé, un serveur tombe')
        neuf(A, B)
        sonde('b', 'ok')
        regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('b', B))])
        n = len(faux.requetes)
        sonde('b', 'down')
        t = attendre('b', bool)
        verifier('alerte critique : le hub ne sait pas, lancer le cycle', t.startswith('critical ') and 'ne sait pas' in t
                 and 'lancer le cycle' in t, t)
        v = appel(port, 'GET', S, admin)[1]['groupes'][0]['serveurs']
        verifier("l'état le dit à la page (message rouge)", [x.get('presence') for x in v] == [None, 'inconnu'], message(v))
        verifier('… sans requête au fournisseur', len(faux.requetes) == n, str(faux.requetes[n:]))
        cycle()
        v = appel(port, 'GET', S, admin)[1]['groupes'][0]['serveurs']
        verifier("première mesure : un seul cycle retire b, puis l'état dit « absent »", dns() == [A] and v[1].get('presence') == 'absent',
                 f'{dns()} {message(v)}')

        print('En panne dès la première mesure : alerte')
        neuf(A, B)
        regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('b', B))])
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
        verifier("l'état dit « à retirer »", v['serveurs'][1].get('presence') == 'a_retirer', message(v))
        sonde('b', 'degraded')
        t = attendre('b', lambda x: 'dégradé' in x)
        verifier("en panne puis dégradé, aucun cycle : l'alerte suit la mesure", t.startswith('warning ') and 'dégradé' in t
                 and 'en panne' not in t, t)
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
        faux.mode = 'http500'
        g = cycle()
        faux.mode = None
        t = alerte('b')
        verifier("lecture du fournisseur ratée, rien d'envoyé : b est toujours dit présent", 'erreur' in g and dns() == [A, B]
                 and 'encore présent dans le DNS' in t, f'{message(g)} {t}')
        sonde('b', 'ok')
        cycle(2)
        verifier("… et rien n'est à relire", appel(port, 'GET', S, admin)[1]['groupes'][0].get('a_relire') is False)
        sonde('b', 'down')
        cycle(2)
        faux.perdre_reponses = 1
        g = cycle()
        faux.perdre_reponses = 0
        verifier('réponse perdue : erreur rendue, alerte ouverte, le fournisseur a pourtant supprimé b',
                 'erreur' in g and alerte('ecriture') != '' and dns() == [A], f'{message(g)} {dns()}')
        verifier("l'état du groupe est annoncé « à relire »", appel(port, 'GET', S, admin)[1]['groupes'][0].get('a_relire') is True)
        t = alerte('b')
        verifier("… l'alerte de b n'affirme pas qu'il est encore dans le DNS", 'ne sait pas' in t and 'encore présent' not in t, t)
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

        for quoi, extra, reglage in (('secours seulement', {'role': 'secours'}, {'secours_seul': True}), ('poids 0', {'poids': 0}, {})):
            neuf()
            for nom in ('a', 'b', 'c'):
                sonde(nom, 'ok')
            regler(allume=True, mode='actif', confirmation=ACTIF,
                   groupes=[groupe(srv('a', A), srv('b', B, **extra), srv('c', V6), **reglage)])
            cycle()
            avant = dns()
            sonde('a', 'down')
            cycle(4)
            verifier(f'IPv4 en panne, secours IPv4 sain ({quoi}) : il la remplace', avant == [A, V6] and dns() == [B, V6], f'{avant} {dns()}')
        for rep, attendu in (('liste_simple', [V6, ANCIENNE]), ('pondere', [ANCIENNE])):
            neuf(ANCIENNE)
            for nom, etat in (('a', 'down'), ('c', 'ok')):
                sonde(nom, etat)
            regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('c', V6), mode_repartition=rep)])
            g = cycle()
            verifier(f"ancienne IPv4 d'aucun serveur, IPv4 du groupe en panne ({rep}) : elle reste", dns() == sorted(attendu), f'{dns()} {message(g)}')
            if rep == 'pondere':
                verifier('… rien écrit, et la raison est donnée', g.get('erreur') == 'last_address_family' and not faux.cf['lbs']
                         and not faux.cf['pools'], message(g))
            else:
                verifier('… le compte rendu et le journal le disent', g.get('autres_adresses_gardees') == [ANCIENNE] and ANCIENNE in
                         psql(pg, "SELECT nouveau::text FROM dns_repartition_journal WHERE genre = 'ecriture'"), message(g))
                verifier('… sa durée de mémorisation est inchangée', [r['ttl'] for r in faux.cf['recs'].values() if r['content'] == ANCIENNE] == [300])
                sonde('a', 'ok')
                cycle(2)
                verifier('… puis elle laisse la place au serveur IPv4 revenu', dns() == [A, V6], str(dns()))
        neuf(A)
        sonde('a', 'ok')
        regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('c', V6))])
        cycle()
        sonde('a', 'down')
        cycle(3)
        sonde('a', 'down', age=3600)
        regler(groupes=[groupe(srv('a', ANCIENNE), srv('c', V6))])      # nouvelle adresse, sonde périmée
        cycle(2)
        verifier("adresse d'un serveur changée, sonde périmée : l'IPv4 publiée reste", dns() == [A, V6], str(dns()))

        print("Hub tué pendant une écriture")
        neuf(A, B)
        sonde('a', 'ok')
        sonde('b', 'ok')
        regler(allume=True, mode='actif', confirmation=ACTIF, groupes=[groupe(srv('a', A), srv('b', B))])
        cycle()
        sonde('b', 'down')
        cycle(2)
        psql(pg, "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{dernier_changement}', '1')")
        faux.tenir = threading.Event()

        def cycle_coupe():
            try:
                appel(port, 'POST', C, admin, {})
            except OSError:
                pass        # hub tué : la réponse ne vient jamais

        fil = threading.Thread(target=cycle_coupe)
        fil.start()
        vu = faux.ecrit.wait(30)
        hub.p.kill()
        hub.arreter()
        faux.tenir.set()
        faux.tenir = None
        fil.join(60)
        verifier('hub tué, le fournisseur a déjà supprimé b', vu and dns() == [A], str(dns()))
        sonde('b', 'ok')
        hub = lancer('c-dns-verite-2')
        hub.attendre(120)
        verifier("au redémarrage, l'état est annoncé « à relire »", appel(port, 'GET', S, admin)[1]['groupes'][0].get('a_relire') is True)
        # b revenu pendant l'intervalle minimal : la liste voulue redevient celle que le hub avait notée publiée
        psql(pg, "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{dernier_changement}', to_jsonb(extract(epoch FROM now())::bigint))")
        for _ in range(2):
            appel(port, 'POST', C, admin, {})
        g = cycle()
        verifier('le fournisseur est relu et b revient dans le DNS', dns() == [A, B], f'{message(g)} {dns()}')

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
    journal_hub = ''.join(f.read_text(errors='replace') for f in sorted(racine.glob('c-dns-verite*.log')))
    verifier("journal du hub sans rapport d'assainisseur", 'Sanitizer' not in journal_hub and 'runtime error' not in journal_hub,
             journal_hub[-2000:])


if __name__ == '__main__':
    socle.main(essais, 'essai_dns_verite')
