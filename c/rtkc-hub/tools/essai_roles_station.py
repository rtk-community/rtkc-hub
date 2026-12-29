#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Outils des vérifications avec une vraie Station (verif_station.py, verif_station_chaine.py) : un port
n'est pas confondu avec une valeur mesurée, la façon de se relier de la Station est reconnue, une
demande est suivie jusqu'au bout, le récepteur simulé parle à l'heure et sans trou, et une base qui perd
des époques ou les date mal n'est pas prise pour une base saine. Ce qui ne dépend que de l'instant ou de la
machine d'essai (retard du pilote, branchement du rover, charge) n'est pas pris pour un défaut.

  python3 -I tools/essai_roles_station.py     (make -C c/rtkc-hub essai-roles-station)
"""

import contextlib
import io
from pathlib import Path
import sys
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import verif_station as station
import verif_station_chaine as chaine


class PortsStation(unittest.TestCase):
    def test_octets_et_port_identiques(self):
        etat = {'pipelines': [{'inputs': [{'bytes': 57617}]}], 'port': 57617}
        attendu = {'pipelines': [{'inputs': [{'bytes': 57617}]}], 'port': '<port api>'}
        self.assertEqual(station.roles(etat, {'api': 57617}), attendu)
        self.assertEqual(etat['port'], 57617)

    def test_deux_stations(self):
        def releve(port, octets):
            return station.roles({'api_port': port, 'bytes': octets}, {'api': port})

        self.assertEqual(releve(57617, 57617), releve(49153, 57617))
        self.assertNotEqual(releve(57617, 57617), releve(49153, 49153))

    def test_adresses_et_reglages(self):
        donnees = ['http://127.0.0.1:1234/x', '[::1]:1234', 'port = 1234',
                   'localhost:1234', 'port = 12345', 'volume = 1234', '1234', '1234567']
        self.assertEqual(station.roles(donnees, {'api': 1234}),
                         ['http://127.0.0.1:<port api>/x', '[::1]:<port api>', 'port = <port api>',
                          'localhost:<port api>', 'port = 12345', 'volume = 1234', '1234', '1234567'])

    def test_un_port_ne_sert_qu_une_fois(self):
        ports = [station.port_libre() for _ in range(3000)]
        self.assertEqual(len(set(ports)), len(ports))


class BilanStation(unittest.TestCase):
    def test_distinguer_comparaison_et_defaut_local(self):
        bilan = [('sans hub', 'p1/p2', 'état', False),
                 ('sans hub', 'p1/p2', 'octets', True),
                 ('sans hub', 'p2', 'réponse', False),
                 ('sans hub', 'p1', 'réponse', True)]
        self.assertEqual(station.echecs_comparaison(bilan), 1)
        self.assertEqual(station.echecs_comparaison(bilan[1:]), 0)


class LiaisonStation(unittest.TestCase):
    """Réponses relevées sur la Station 1.0.0-rc.2 (par code) et sur la suivante (par accord)."""
    PAR_CODE = (200, {'state': 'pending', 'code': 'ABCD-EFGH', 'url': 'https://127.0.0.1:8443', 'hub': 'RTKC Hub',
                      'pipelines': ['base']})
    PAR_ACCORD = (200, {'automatic': False, 'legacy': False, 'message': '', 'message_code': '', 'pipelines': ['base'],
                        'poll_s': 3, 'saved': False, 'state': 'pending', 'url': 'https://127.0.0.1:8443', 'verified': False})

    def test_facon_de_se_relier(self):
        self.assertTrue(chaine.par_accord(self.PAR_ACCORD))
        for reponse in (self.PAR_CODE, (502, {'code': 'hub_not_found', 'error': 'aucun RTKC Hub ne répond'}),
                        (0, 'réseau : connexion refusée')):
            self.assertFalse(chaine.par_accord(reponse))

    def test_etat_de_la_demande(self):
        self.assertEqual(chaine.etat_demande(self.PAR_ACCORD), 'pending')
        for reponse in ((404, {'code': 'no_pairing', 'state': 'pending'}), (200, 'texte'), (0, 'réseau : délai')):
            self.assertIsNone(chaine.etat_demande(reponse))

    def test_suivre_jusqu_a_la_reponse(self):
        def lecture(etats):
            suite = iter(etats)
            lues = []

            def lire():
                lues.append(next(suite))
                return lues[-1]
            return lire, lues
        fini = lambda e: e == 'done'
        lire, lues = lecture(['pending', 'confirming', 'done', 'trop loin'])
        self.assertEqual(chaine.suivre(lire, fini, 10, 0), 'done')
        self.assertEqual(len(lues), 3)
        # Sans délai, une seule lecture ; au bout du délai, la dernière réponse, jamais une réussite.
        lire, lues = lecture(['pending', 'done'])
        self.assertEqual(chaine.suivre(lire, fini, 0), 'pending')
        self.assertEqual(len(lues), 1)
        self.assertEqual(chaine.suivre(lambda: 'pending', fini, 0.05, 0.01), 'pending')

    def test_noms_des_fichiers_prives(self):
        tirage, empreinte = '0123456789abcdef' * 2, '0123456789abcdef' * 4
        for avant, apres in ((f'secrets/pairing-{tirage}', 'secrets/pairing-<identifiant>'),
                             (f'secrets/liaison-{tirage}-token', 'secrets/liaison-<identifiant>-token'),
                             (f'liaison-source-base-127_0_0_1-base-{tirage}', 'liaison-source-base-127_0_0_1-base-<identifiant>'),
                             (f'sha256 = "{empreinte}"', f'sha256 = "{empreinte}"')):
            self.assertEqual(chaine.sans_tirage(avant), apres)


class RecepteurSimule(unittest.TestCase):
    def test_une_epoque_par_seconde_a_sa_date(self):
        """Un relevé retient les époques, puis elles partent toutes, dans l'ordre ; aucune avant sa date."""
        parties, debut, pas = [], time.time() + 0.05, 0.02
        emetteur = chaine.Emetteur(list(range(30)), debut, lambda k: parties.append((k, time.time())), pas)
        emetteur.start()
        with emetteur.silence(0.1):
            retenues = len(parties)
            time.sleep(0.05)
            self.assertEqual(len(parties), retenues)
        emetteur.join(10)
        self.assertEqual([k for k, _ in parties], list(range(30)))
        self.assertEqual(len(emetteur.envois), 30)
        self.assertGreaterEqual(min(t - (debut + k * pas) for k, t in parties), -0.001)
        self.assertGreaterEqual(max(retard for _, retard in emetteur.envois), 0.08)

    def test_arrivee_de_chaque_epoque(self):
        morceaux = [(1.0, b'xx[a'), (1.2, b']..'), (2.5, b'[b]..[c]'), (4.0, b'..[e]')]
        self.assertEqual(chaine.arrivees(morceaux, [b'[a]', b'[b]', b'[c]', b'[d]', b'[e]']), {0: 1.2, 1: 2.5, 2: 2.5, 4: 4.0})
        self.assertEqual(chaine.arrivees([], [b'[a]']), {})

    def test_gel_de_la_machine(self):
        machine = chaine.Machine(0.001, -0.0005)   # tout réveil compte
        machine.start()
        time.sleep(0.1)
        machine.fin.set()
        machine.join(5)
        self.assertTrue(machine.gels and machine.charges)
        self.assertTrue(all(d > -0.001 for _, d in machine.gels))
        calme = chaine.Machine(0.001, 60)
        calme.start()
        time.sleep(0.05)
        calme.fin.set()
        calme.join(5)
        self.assertEqual(calme.gels, [])

    def test_flux_entre_deux_trames(self):
        flux = bytearray(b'avant[A]corrections[B]apres')
        self.assertEqual(chaine.entre(flux, b'[A]', b'[B]'), b'[A]corrections')
        for premiere, derniere in ((b'[A]', b'[C]'), (b'[C]', b'[B]'), (b'[B]', b'[A]')):
            self.assertEqual(chaine.entre(flux, premiere, derniere), b'')


class ContinuiteDeLaReception(unittest.TestCase):
    """Le hub ferme une fenêtre toutes les 10 s ; le récepteur simulé envoie une époque par seconde."""
    ENVOIS = [(1000 + k + 0.05, 0.05) for k in range(200)]
    SAIN = {'instant': 1193, 'etat': 'ok', 'premier': 1010.1, 'decalage_ms': 120, 'recues': 180, 'lacunes': 0, 'mesure': 180, 'sain': 180,
            'incidents': None, 'fenetres': [1020 + 10 * k for k in range(18)], 'ecoutes': [900.0],
            'suivi': {1010 + 10 * k: {'etat': 'ok', 'recues': 10, 'lacunes': 0, 'crc': 0, 'repetitions': 0, 'futures': 0, 'pas': 1000}
                      for k in range(18)}}

    def defauts(self, envois=None, **ecarts):
        return ' ; '.join(chaine.defauts_continuite({**self.SAIN, **ecarts}, envois or self.ENVOIS))

    def suivi(self, **bilans):
        """Les bilans de l'essai sain, et ces changements : f9={…} pour la neuvième fenêtre."""
        r = {k: dict(v) for k, v in self.SAIN['suivi'].items()}
        for nom, x in bilans.items():
            r[1000 + 10 * int(nom[1:])].update(x)
        return r

    @classmethod
    def retards(cls, *retards):
        """Envois du pilote, retenus de `delai` secondes pour les époques datées `date` : ((date, delai), …)."""
        d = dict(retards)
        return [(t + d.get(int(t), 0), r + d.get(int(t), 0)) for t, r in cls.ENVOIS]

    def test_base_saine(self):
        self.assertEqual(self.defauts(), '')
        # Une époque tombée de l'autre côté d'un bord.
        self.assertEqual(self.defauts(recues=181), '')

    def test_premiere_fenetre_partielle(self):
        # L'écoute a commencé avant la première époque : cette fenêtre-là peut ne pas être « ok ».
        premiere = {'etat': 'degrade', 'recues': 6, 'lacunes': None}
        partielle = {'suivi': self.suivi(f1=premiere), 'premier': 1014.1}
        self.assertEqual(self.defauts(**partielle, sain=170, recues=178), '')
        self.assertIn("fenêtre 1 : {'etat': 'degrade', 'lacunes': None}", self.defauts(suivi=self.suivi(f1=premiere), sain=170))
        self.assertIn("fenêtre 2 : {'etat': 'degrade'", self.defauts(suivi=self.suivi(f2=premiere), premier=1014.1, sain=170))
        self.assertIn("fenêtre 1 : {'lacunes': 'absentes'}", self.defauts(**{**partielle, 'suivi': {
            d: {c: v for c, v in b.items() if d > 1010 or c != 'lacunes'} for d, b in partielle['suivi'].items()}}, sain=170))
        # Les 10 s de tolérance vont à cette fenêtre, pas au total.
        self.assertIn('170 s saines sur 180 s', self.defauts(sain=170))
        self.assertIn('160 s saines sur 180 s', self.defauts(**partielle, sain=160))
        self.assertEqual(self.defauts(suivi=self.suivi(f1={**premiere, 'etat': 'mesure', 'recues': 3}), premier=1017.1, sain=170, mesure=170), '')

    def test_epoques_perdues_ou_en_trop(self):
        for recues in (144, 172, 188):
            self.assertIn('époques comptées pour 180 envoyées', self.defauts(recues=recues))
        self.assertIn('4 époques manquantes', self.defauts(lacunes=4))

    def test_defaut_passager(self):
        # Un défaut au milieu de l'essai se voit, même quand la dernière fenêtre est saine.
        for cle, valeur in (('crc', 1), ('repetitions', 1), ('futures', 1), ('pas', 2000), ('crc', None), ('lacunes', 1), ('lacunes', None)):
            self.assertEqual(self.defauts(suivi=self.suivi(f9={cle: valeur})), f"fenêtre 9 : {{'{cle}': {valeur}}}")
        self.assertIn('incidents', self.defauts(incidents=[['pertes', 1090]]))
        self.assertEqual(self.defauts(suivi={}), 'aucune mesure')

    def test_etat_de_chaque_fenetre(self):
        for etat in ('degrade', 'pertes', 'retard', 'irregulier', 'mesure', 'horloge', 'fige', None):
            self.assertIn(f"fenêtre 9 : {{'etat': {etat!r}}}", self.defauts(suivi=self.suivi(f9={'etat': etat})))
        self.assertIn("fenêtre 9 : {'etat': 'degrade'}", self.defauts(suivi=self.suivi(f9={'etat': 'degrade'}), sain=170))

    def test_fenetres_qui_se_suivent(self):
        def sans(*rangs, **ecarts):
            garde = [k for k in range(18) if k + 1 not in rangs]
            n = 10 * len(garde)
            return self.defauts(**{'fenetres': [1020 + 10 * k for k in garde], 'suivi': {1010 + 10 * k: self.SAIN['suivi'][1010 + 10 * k] for k in garde},
                                   'recues': n, 'mesure': n, 'sain': n, **ecarts})
        self.assertIn('10 s sans mesure avant la fenêtre 9', sans(9))
        self.assertIn('100 s sans mesure avant la fenêtre 5', sans(*range(5, 15)))
        self.assertIn('aucune fenêtre depuis 33 s', sans(16, 17, 18))
        self.assertIn('écoute commencée 100 s après la première époque', sans(*range(1, 10)))

    def test_fenetres_sans_bilan(self):
        for rangs in ([8], [5, 6], [18], list(range(1, 9))):
            suivi = {d: b for d, b in self.SAIN['suivi'].items() if (d - 1000) // 10 not in rangs}
            self.assertIn(f'fenêtres sans bilan : {rangs}', self.defauts(suivi=suivi))
        self.assertIn('bilans sans fenêtre : [1190]', self.defauts(suivi={**self.SAIN['suivi'], 1190: self.SAIN['suivi'][1180]}))

    def test_duree_mesuree(self):
        for mesure in (60, 170):
            self.assertIn(f'{mesure} s mesurées pour 180 s de fenêtres', self.defauts(mesure=mesure, sain=mesure))
        # Trop peu de fenêtres pour juger, même toutes saines.
        self.assertIn('50 s mesurées pour 50 s', self.defauts(
            fenetres=self.SAIN['fenetres'][13:], suivi={d: b for d, b in self.SAIN['suivi'].items() if d >= 1140}, recues=50, mesure=50, sain=50))

    def test_cles_exigees(self):
        for cle in self.SAIN:
            if cle != 'decalage_ms':
                self.assertEqual(chaine.defauts_continuite({k: v for k, v in self.SAIN.items() if k != cle}, self.ENVOIS), [f'relevé sans {cle}'])
        suivi = self.suivi()
        del suivi[1090]['lacunes']
        self.assertEqual(self.defauts(suivi=suivi), "fenêtre 9 : {'lacunes': 'absentes'}")

    def test_suivi_garde_chaque_bilan(self):
        lus = iter([None, (10, 'a'), (10, 'a'), RuntimeError('base occupée'), (20, 'b'), (30, 'c')])

        def lire():
            x = next(lus, None)
            if isinstance(x, Exception):
                raise x
            return x
        suivi = chaine.Suivi(lire, 0.001)
        with contextlib.redirect_stdout(io.StringIO()) as dit:
            suivi.start()
            time.sleep(0.1)
            suivi.fin.set()
            suivi.join(5)
        self.assertEqual(suivi.bilans, {10: 'a', 20: 'b', 30: 'c'})
        self.assertIn('base occupée', dit.getvalue())

    def test_base_a_la_mauvaise_heure(self):
        # Corrections datées en avance ou en retard : le hub ne montre pas une base saine.
        self.assertIn('état « horloge »', self.defauts(etat='horloge', mesure=0, sain=0, decalage_ms=-168917438))
        self.assertIn('0 s saines sur 180 s', self.defauts(etat='retard', sain=0, decalage_ms=140000000))

    def test_retard_du_pilote_seul(self):
        # Une fenêtre servie en retard par la machine d'essai est excusée, avec l'incident que le hub en
        # tire, pas les autres.
        lent = self.retards((1103, 3.5), (1104, 2.5), (1105, 1.5))
        tard = {'suivi': self.suivi(f10={'etat': 'retard'}), 'sain': 170, 'incidents': [['retard', 1100]]}
        self.assertEqual(self.defauts(lent, **tard), '')
        self.assertIn('160 s saines', self.defauts(lent, **{**tard, 'sain': 160}))
        self.assertIn("incidents : [['retard', 1130]]", self.defauts(lent, **{**tard, 'incidents': [['retard', 1130]]}))
        self.assertIn("incidents : [['pertes', 1100]]", self.defauts(lent, **{**tard, 'incidents': [['pertes', 1100]]}))
        self.assertIn("incidents : [['retard', 1100]]", self.defauts(**tard))
        self.assertIn("fenêtre 13 : {'etat': 'retard'}", self.defauts(lent, suivi=self.suivi(f10={'etat': 'retard'}, f13={'etat': 'retard'}), sain=160))
        # Un retard n'excuse ni une perte ni une erreur, même dans sa fenêtre.
        for cle in ('lacunes', 'crc', 'repetitions', 'futures'):
            self.assertIn(f"fenêtre 10 : {{'{cle}': 1}}", self.defauts(lent, **{**tard, 'suivi': self.suivi(f10={'etat': 'retard', cle: 1})}))

    def test_retard_borne_par_celui_du_pilote(self):
        # Le pilote a pris 2,1 s, la chaîne 4 s de plus : ce n'est plus son retard.
        lent = self.retards((1103, 2.1), (1104, 1.1))
        for bilan, vu in (({'intervalle_ms': 3200, 'decalage_ms': 200}, False), ({'intervalle_ms': 7100, 'decalage_ms': 200}, True),
                          ({'intervalle_ms': 3200, 'decalage_ms': 6100}, True)):
            r = self.defauts(lent, suivi=self.suivi(f10={'etat': 'retard', **bilan}), sain=170, incidents=[['retard', 1100]])
            self.assertEqual("fenêtre 10 : {'etat': 'retard'}" in r and 'incidents' in r, vu, r)
            self.assertEqual(bool(r), vu, r)

    def test_lenteur_en_aval_dite_mais_pas_excusee(self):
        # La Station gelée 3 s, pilote à l'heure : la fenêtre reste rouge, avec ce qui a été mesuré.
        recues = {k: t + 0.01 for k, (t, _) in enumerate(self.ENVOIS)}
        recues[103] += 3.0
        def mesurer(fin):
            return chaine.lenteurs(fin, self.ENVOIS, recues, [(1125.0, 1.5)], [(1100 + k, 5.0 + k) for k in range(30)])
        releve = {**self.SAIN, 'suivi': self.suivi(f10={'etat': 'irregulier', 'intervalle_ms': 4000})}
        self.assertEqual(chaine.defauts_continuite(releve, self.ENVOIS, mesurer), [
            "fenêtre 10 : {'etat': 'irregulier'} (mesuré : pilote en retard de 0.1 s, trajet Station et caster 3.0 s, machine gelée 0.0 s, charge 15.0)"])
        self.assertIn('machine gelée 1.5 s', mesurer(1130))
        del recues[107]
        self.assertIn('1 époques jamais arrivées', mesurer(1110))
        # Client branché en cours de route : ce qui est parti avant lui n'est pas une époque perdue.
        self.assertNotIn('jamais', chaine.lenteurs(1110, self.ENVOIS, {k: t for k, t in recues.items() if k > 107}, [], []))
        self.assertEqual(chaine.lenteurs(1110, self.ENVOIS, {}, [], []), 'mesuré : pilote en retard de 0.1 s, trajet Station et caster inconnu, '
                         '11 époques jamais arrivées, machine gelée 0.0 s, charge inconnue')

    def test_silence_du_pilote(self):
        # Rien envoyé pendant toute une fenêtre : le silence est celui du pilote. Une seule époque : non.
        muet = self.retards(*((1098 + k, 13 - k) for k in range(13)))
        ecarts = {'suivi': self.suivi(f10={'etat': 'silence', 'recues': 0}, f11={'etat': 'retard', 'recues': 22}), 'sain': 160,
                  'incidents': [['silence', 1100], ['retard', 1110]]}
        self.assertEqual(self.defauts(muet, **ecarts), '')
        self.assertIn("incidents : [['silence', 1100]]", self.defauts([*muet, (1104.0, 0.0)], **ecarts))

    def test_petit_retard_du_pilote(self):
        # Le hub compte une irrégularité au-delà de 2,5 s entre deux époques : 1,5 s de retard y suffit.
        irregulier = {'suivi': self.suivi(f10={'etat': 'irregulier', 'intervalle_ms': 2750})}
        for retard in (1.7, 0.9):   # le trajet, sur une machine chargée, prend le reste
            self.assertEqual(self.defauts(self.retards((1103, retard)), **irregulier), '')
        for envois in (self.retards((1123, 1.7)), self.retards((1103, 0.6)), self.retards((1103, 0.4))):
            self.assertIn("{'etat': 'irregulier'}", self.defauts(envois, **irregulier))
        self.assertIn("{'etat': 'retard'}", self.defauts(self.retards((1103, 1.7)), suivi=self.suivi(f10={'etat': 'retard'}), sain=170))

    def test_cadence_et_retard_du_pilote(self):
        # La cadence n'est excusée que dans la fenêtre en retard.
        lent = self.retards((1103, 3.5))
        self.assertEqual(self.defauts(lent, suivi=self.suivi(f10={'pas': 2000})), '')
        self.assertEqual(self.defauts(lent, suivi=self.suivi(f10={'pas': 2000}, f13={'pas': 2000})), "fenêtre 13 : {'pas': 2000}")

    # Réécoute : la base reçoit sa référence, le hub ferme son écoute et en rouvre une aussitôt. Ici à
    # 1064,05, à l'instant même où part une époque ; ses fenêtres sont ensuite décalées de 4,1 s.
    FENETRES = [1020 + 10 * k for k in range(5)] + [1074.1 + 10 * k for k in range(12)]

    def reecoute(self, bilan=None, envois=None, **ecarts):
        bilans = {chaine.math.ceil(f) - 10: dict(self.SAIN['suivi'][1010]) for f in self.FENETRES}
        bilans[1065].update(bilan if bilan is not None else {'etat': 'pertes', 'lacunes': 1})
        return self.defauts(envois, **{'fenetres': self.FENETRES, 'suivi': bilans, 'ecoutes': [900.0, 1064.05], 'recues': 170, 'lacunes': 1,
                                       'mesure': 170, 'sain': 160, 'incidents': [['pertes', 1065]], **ecarts})

    def test_epoque_perdue_a_la_reecoute(self):
        self.assertEqual(self.reecoute(), '')
        # Rien de perdu : la réécoute n'est pas un défaut non plus.
        self.assertEqual(self.reecoute({}, lacunes=0, sain=170, incidents=None), '')

    def test_reecoute_n_excuse_rien_d_autre(self):
        self.assertIn("fenêtre 6 : {'etat': 'pertes', 'lacunes': 2}", self.reecoute({'etat': 'pertes', 'lacunes': 2}, lacunes=2))
        # Une époque perdue pendant la fenêtre, et non à la réécoute : elle manque au compte.
        self.assertIn("'lacunes': 1", self.reecoute({'etat': 'pertes', 'lacunes': 1, 'recues': 9}))
        # Personne n'a rien envoyé pendant la réécoute : la perte vient d'ailleurs.
        self.assertIn("'lacunes': 1", self.reecoute(envois=[e for e in self.ENVOIS if not 1063 < e[0] < 1065]))
        self.assertIn("incidents : [['pertes', 1125]]", self.reecoute(incidents=[['pertes', 1125]]))
        self.assertIn('2 époques manquantes, 1 à la réécoute', self.reecoute(lacunes=2))
        self.assertIn("'crc': 1", self.reecoute({'etat': 'pertes', 'lacunes': 1, 'crc': 1}))
        # Sans réécoute au journal, ni la perte ni le trou des fenêtres ne sont excusés.
        for ecoutes in ([900.0], [900.0, 1010.0], [900.0, 1128.0]):
            r = self.reecoute(ecoutes=ecoutes)
            self.assertIn("fenêtre 6 : {'etat': 'pertes', 'lacunes': 1}", r)
            self.assertIn('4 s sans mesure avant la fenêtre 6', r)

    def test_reecoute_a_toute_fraction_de_seconde(self):
        """Le hub ferme son écoute à `reecoute`, la rouvre 8 ms après ; chaque époque lui arrive 3 ms après son envoi.
        Quel que soit le moment, seule l'époque partie entre les deux est excusée, jamais une autre."""
        excusees = 0
        for centieme in range(100):
            reecoute = 1064 + centieme / 100
            debut = reecoute + 0.008
            fin = debut + 10
            ratee = [t for t, _ in self.ENVOIS if reecoute < t + 0.003 <= debut]
            dedans = [t for t, _ in self.ENVOIS if debut < t + 0.003 <= fin]

            def juger(recues):
                return chaine.perte_a_la_reecoute(reecoute, fin, {'lacunes': 1, 'recues': recues}, self.ENVOIS)
            self.assertEqual(len(dedans), 10)
            if ratee:
                self.assertTrue(juger(10), reecoute)
                excusees += 1
            self.assertFalse(juger(9), reecoute)   # l'une des dix de la fenêtre, n'importe laquelle
        self.assertEqual(excusees, 1)

    def test_secondes_non_jugees(self):
        releve = {'fenetres': self.FENETRES, 'ecoutes': [900.0, 1064.05]}
        self.assertAlmostEqual(chaine.avant_reecoute(releve), 4.1)
        self.assertEqual(chaine.avant_reecoute({**releve, 'ecoutes': [900.0]}), 0)
        # Ni la première écoute, ni un trou où le hub n'a rien rouvert.
        self.assertEqual(chaine.avant_reecoute({**releve, 'ecoutes': [1064.05]}), 0)
        self.assertEqual(chaine.avant_reecoute({**releve, 'ecoutes': [900.0, 1100.0]}), 0)
        self.assertEqual(chaine.avant_reecoute({'fenetres': None, 'ecoutes': []}), 0)

    def test_reecoute_une_seule_fois(self):
        self.assertIn('base réécoutée 2 fois', self.reecoute(ecoutes=[900.0, 1064.05, 1124.05]))
        # Avant la période mesurée, le hub écoute la base sans source : cela ne compte pas.
        self.assertEqual(self.defauts(ecoutes=[900.0, 930.0]), '')
        self.assertEqual(self.reecoute(ecoutes=[900.0, 930.0, 1064.05]), '')
        # La toute première écoute n'est pas une réécoute : elle n'excuse aucune perte.
        self.assertIn("fenêtre 1 : {'etat': 'pertes', 'lacunes': 1}", self.defauts(
            suivi=self.suivi(f1={'etat': 'pertes', 'lacunes': 1}), lacunes=1, sain=170, ecoutes=[1009.95]))

    def test_trou_de_la_reecoute(self):
        # Une fenêtre absente avant la réécoute, ou une écoute trop longue à reprendre : un défaut.
        fenetres, suivi = [f for f in self.FENETRES if f != 1060], {
            chaine.math.ceil(f) - 10: dict(self.SAIN['suivi'][1010]) for f in self.FENETRES if f != 1060}
        sain = {'fenetres': fenetres, 'suivi': suivi, 'recues': 160, 'mesure': 160, 'sain': 160}
        self.assertIn('14 s sans mesure avant la fenêtre 5', self.defauts(**sain, ecoutes=[900.0, 1064.05]))
        self.assertIn('4 s sans mesure avant la fenêtre 6', self.reecoute(ecoutes=[900.0, 1060.5]))

    def test_instants_des_ecoutes(self):
        journal = ('2026-12-28T23:38:49.014717Z  INFO suivi QC de BASE (local)\n'
                   '2026-12-28T23:38:50.000000Z  INFO suivi QC de BASE2 (local)\n'
                   "2026-12-28T23:39:00.000000Z  INFO flux d'éphémérides EPH relié au caster\n"
                   '2026-12-28T23:39:19.022304Z  INFO suivi QC de BASE (local)\n')
        self.assertEqual(chaine.ecoutes(journal), [1798501129.014717, 1798501159.022304])

    def test_rien_de_mesure(self):
        self.assertEqual(self.defauts(fenetres=None), 'aucune mesure')
        self.assertEqual(self.defauts(recues=None), 'aucune mesure')


class SurveillanceDeLaBase(unittest.TestCase):
    """La tâche de fond passe à sa minute : le nombre de fenêtres qu'elle a vues dépend de chaque pile."""
    FENETRES = [[1010.0, 13.0, 8, 10]] + [[1020.0 + 10 * k, 14.0, 10, 10] for k in range(20)]

    def defauts(self, n, instant, **ecarts):
        vues = self.FENETRES[:n]
        return chaine.defauts_surveillance({'sats': sum(f[1] for f in vues) / n, 'epoch_gap_ratio': 1 - sum(f[2] for f in vues) / (10 * n), **ecarts},
                                           instant, self.FENETRES)

    def test_moyennes_a_la_minute(self):
        for n, instant in ((19, 1191.0), (18, 1181.0), (18, 1190.02)):   # la dernière n'est pas encore écrite
            self.assertEqual(self.defauts(n, instant), [])
        # Au-delà de dix minutes, les fenêtres ne comptent plus.
        self.assertEqual(chaine.defauts_surveillance({'sats': 14.0, 'epoch_gap_ratio': 0.0}, 1615.0, self.FENETRES), [])

    def test_moyennes_fausses(self):
        for ecarts in ({'sats': 13.5}, {'sats': None}, {'epoch_gap_ratio': 0.5}, {'epoch_gap_ratio': None}):
            self.assertEqual(len(self.defauts(19, 1191.0, **ecarts)), 1)
        self.assertEqual(len(self.defauts(15, 1191.0)), 1)
        self.assertEqual(len(chaine.defauts_surveillance({'sats': 14.0, 'epoch_gap_ratio': 0.0}, 900.0, self.FENETRES)), 1)


class CorrectionsDuRover(unittest.TestCase):
    """Le rover se branche en cours de flux : il compte tout ce qui part ensuite, ni plus ni moins."""
    @staticmethod
    def trame(genre, n):
        return bytes([0xD3, 0, n, genre >> 4, (genre & 15) << 4]) + bytes(n + 1)

    def setUp(self):
        self.flux = []
        for k in range(50):
            self.flux += [self.trame(1077, 60 + k), self.trame(1097, 40)] + ([self.trame(1005, 19)] if k % 10 == 0 else [])

    def etat(self, lot, **ecarts):
        n, octets = len(lot), sum(map(len, lot))
        types = {}
        for t in lot:
            types[str(chaine.type_rtcm(t))] = types.get(str(chaine.type_rtcm(t)), 0) + 1
        c = {'frames_in': n, 'bytes_in': octets, 'types': types, 'frames_forwarded': n, 'crc_errors': 0}
        r = {'rtcm_frames_written': n, 'rtcm_bytes_written': octets, 'sessions': 1}
        for k, v in ecarts.items():
            (c if k in c else r)[k] = v
        return {'corrections': c, 'receiver': r}

    def test_deux_branchements_deux_etats_egaux(self):
        etats = []
        for debut in (20, 23, 24):
            lot = self.flux[debut:]
            etats.append(self.etat(lot))
            self.assertEqual(chaine.defauts_corrections(etats[-1], self.flux, sum(map(len, lot))), [])
        self.assertEqual(etats[0], etats[1])
        self.assertEqual(etats[0], {'corrections': {'crc_errors': 0, **dict.fromkeys(('frames_in', 'bytes_in', 'types', 'frames_forwarded'), '<vérifié>')},
                                    'receiver': {'sessions': 1, 'rtcm_frames_written': '<vérifié>', 'rtcm_bytes_written': '<vérifié>'}})

    def test_derniere_epoque_en_route(self):
        servis = sum(map(len, self.flux[20:]))
        self.assertEqual(chaine.defauts_corrections(self.etat(self.flux[20:-2]), self.flux, servis), [])
        self.assertIn('pas les dernières trames émises', chaine.defauts_corrections(self.etat(self.flux[20:-4]), self.flux, servis)[0])

    def test_corrections_perdues(self):
        lot = self.flux[20:]
        servis = sum(map(len, lot))
        # Une trame perdue au milieu, une époque comptée deux fois, un type mal compté.
        for faux in (lot[:9] + lot[10:], lot + lot[-2:]):
            self.assertTrue(chaine.defauts_corrections(self.etat(faux), self.flux, servis))
        types = {**self.etat(lot)['corrections']['types'], '1077': 1}
        self.assertTrue(chaine.defauts_corrections(self.etat(lot, types=types), self.flux, servis))
        # Le caster en a servi davantage : le début du flux manque au rover.
        self.assertIn('servis par le caster', ' '.join(chaine.defauts_corrections(self.etat(lot), self.flux, servis + 30)))
        self.assertEqual(chaine.defauts_corrections(self.etat(lot), self.flux, servis + 30, 30), [])
        self.assertTrue(chaine.defauts_corrections(self.etat(lot), self.flux, None))

    def test_corrections_pas_ecrites(self):
        lot = self.flux[20:]
        for cle in ('frames_forwarded', 'rtcm_frames_written', 'rtcm_bytes_written'):
            etat = self.etat(lot, **{cle: 7})
            avant = repr(etat)
            self.assertEqual(len(chaine.defauts_corrections(etat, self.flux, sum(map(len, lot)))), 1)
            self.assertEqual(repr(etat), avant)   # rien n'est masqué

    def test_etat_illisible(self):
        for etat in ('réseau : délai', {}, {'corrections': {}, 'receiver': {}}):
            self.assertIn('incomplet', chaine.defauts_corrections(etat, self.flux, 0)[0])
        self.assertIn('incomplet', chaine.defauts_corrections(self.etat(self.flux), [], 0)[0])


class ChargeDeLaMachine(unittest.TestCase):
    AVIS = 'processeur saturé : charge {} pour 4 cœur(s)'

    @staticmethod
    def etat(charge, *avis):
        return {'capacity': {'level': 'warning' if avis else 'ok', 'title': 'Machine trop juste' if avis else 'La machine suffit',
                             'recommendation': 'conseil' if avis else None, 'reasons': list(avis), 'machine': {'cores': 4, 'load1': charge}}}

    def test_avis_juste_retire(self):
        for charge in (8.64, 8.71):
            etat = self.etat(charge, self.AVIS.format(f'{charge:.1f}'))
            self.assertEqual(chaine.defauts_charge(etat), [])
            self.assertEqual(etat, self.etat(charge))
        etat = self.etat(2.0)
        self.assertEqual(chaine.defauts_charge(etat), [])
        self.assertEqual(etat, self.etat(2.0))

    def test_autre_avis_garde(self):
        etat = self.etat(8.6, self.AVIS.format('8.6'), '12 trame(s) perdue(s) : une sortie ne suit pas')
        self.assertEqual(chaine.defauts_charge(etat), [])
        self.assertEqual(etat, self.etat(8.6, '12 trame(s) perdue(s) : une sortie ne suit pas'))

    def test_avis_faux(self):
        for etat in (self.etat(8.6), self.etat(2.0, self.AVIS.format('2.0')), self.etat(8.6, self.AVIS.format('5.0')),
                     self.etat(8.6, 'processeur saturé : charge 8.6 pour 2 cœur(s)'), 'réseau : délai', {}):
            self.assertEqual(len(chaine.defauts_charge(etat)), 1, etat)
        etat = self.etat(8.6, self.AVIS.format('8.6'))
        etat['capacity']['level'] = 'ok'
        self.assertEqual(len(chaine.defauts_charge(etat)), 1)


if __name__ == '__main__':
    unittest.main()
