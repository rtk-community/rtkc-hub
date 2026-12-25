#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle de la règle de comparaison de l'écart voulu D4 (banc/d4.py).

Sans hub ni base de données : des alertes écrites à la main, telles que le hub Rust et le hub C
les écrivent. Vérifie les deux sens :
  - ce que le Rust écrit, réécrit par la règle, est EXACTEMENT ce que le C écrit ;
  - une faute du C (adresse entière, mauvais numéro, nom gardé, mauvaise abréviation) fait
    TOUJOURS un écart ; un texte qui ne suit aucune forme connue n'est pas touché.

    python3 -I banc/essai_d4.py        (aussi : make banc-controle)
"""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import d4  # noqa: E402

R = d4.Regle({'admin': 1, 'jean.essai': 2, 'marie.essai': 3})

FIN_RAFALE = (' : connexion suspendue 30 s, puis attente doublée à chaque nouvel échec. Cause probable : …')

# (ce que le Rust écrit, ce que le C écrit)
CLES = [
    ('securite:connexion:ip:198.51.100.21', 'securite:connexion:ip:198.51.100.x'),
    ('securite:connexion:ip:2001:db8:1234:5678::9', 'securite:connexion:ip:2001:db8:1234::x'),
    ('securite:connexion:compte:jean.essai', 'securite:connexion:compte:2'),
    ('securite:connexion:compte:MDP-TAPE-FACTICE', 'securite:connexion:compte:inconnu'),
    ('securite:connexion:compte:Jean.Essai', 'securite:connexion:compte:inconnu'),
    ('securite:leurre:198.51.100.22', 'securite:leurre:198.51.100.x'),
    ('securite:admin-nouvelle-adresse:1:198.51.100.25', 'securite:admin-nouvelle-adresse:1:198.51.100.x:0'),
    ('securite:pare-feu:piege:192.168.77.45:2026120810', 'securite:pare-feu:piege:192.168.77.x:2026120810'),
    ('securite:pare-feu:balayage:2001:db8::1:2026120810', 'securite:pare-feu:balayage:2001:db8:0::x:2026120810'),
    ('securite:pare-feu:balayage:::ffff:10.0.0.9:2026120810', 'securite:pare-feu:balayage:10.0.0.x:2026120810'),
    ('connexion:ip:198.51.100.21', 'connexion:ip:198.51.100.x'),
    # non touchées
    ('securite:admin:1796731799787', 'securite:admin:1796731799787'),
    ('securite:reinitialisation:2:1796731910', 'securite:reinitialisation:2:1796731910'),
    ('vpn:outside:LYON1', 'vpn:outside:LYON1'),
    ('pairing:pr1.abcdefghijkl', 'pairing:pr1.abcdefghijkl'),
]

MESSAGES = [
    ('Rafale d\'échecs de connexion (adresse 198.51.100.21)' + FIN_RAFALE,
     'Rafale d\'échecs de connexion (adresse 198.51.100.x)' + FIN_RAFALE),
    ('Rafale d\'échecs de connexion (compte « jean.essai », dernière adresse 198.51.100.21)' + FIN_RAFALE,
     'Rafale d\'échecs de connexion (compte n° 2, dernière adresse 198.51.100.x)' + FIN_RAFALE),
    ('Rafale d\'échecs de connexion (compte « MDP-TAPE-FACTICE », dernière adresse 2001:db8:1234:5678::9)' + FIN_RAFALE,
     'Rafale d\'échecs de connexion (compte inconnu, dernière adresse 2001:db8:1234::x)' + FIN_RAFALE),
    ('Identifiant piège « root » essayé depuis 198.51.100.22. Aucun compte ne porte ce nom : …',
     'Identifiant piège « root » essayé depuis 198.51.100.x. Aucun compte ne porte ce nom : …'),
    ('Connexion de l\'administrateur « admin » depuis une adresse jamais vue : 198.51.100.25. Cause probable : …',
     'Connexion de l\'administrateur n° 1 depuis une adresse jamais vue : 198.51.100.x. Cause probable : …'),
    ('Nouveau compte administrateur « marie.essai », créé par « admin ».',
     'Nouveau compte administrateur n° 3, créé par le compte n° 1.'),
    ('Le compte n° 2 reçoit le rôle administrateur, par « admin ».',
     'Le compte n° 2 reçoit le rôle administrateur, par le compte n° 1.'),
    ('Nouveau compte administrateur « marie.essai », créé par « admin ». Cause probable : une action d\'un administrateur. Que faire : …',
     'Nouveau compte administrateur n° 3, créé par le compte n° 1. Cause probable : une action d\'un administrateur. Que faire : …'),
    ('Le compte n° 1 reçoit le rôle administrateur, par « admin ». Cause probable : une action d\'un administrateur. Que faire : …',
     'Le compte n° 1 reçoit le rôle administrateur, par le compte n° 1. Cause probable : une action d\'un administrateur. Que faire : …'),
    # HUB_AUTH=off : l'auteur est le compte fictif « développement », numéro 0
    ('Nouveau compte administrateur « jean.essai », créé par « développement ». Cause probable : …',
     'Nouveau compte administrateur n° 2, créé par le compte n° 0. Cause probable : …'),
    ('Mot de passe du compte « jean.essai » réinitialisé par le lien envoyé par courriel, depuis 198.51.100.21 ; toutes ses sessions sont déconnectées. …',
     'Mot de passe du compte n° 2 réinitialisé par le lien envoyé par courriel, depuis 198.51.100.x ; toutes ses sessions sont déconnectées. …'),
    ('Mot de passe du compte « jean.essai » réinitialisé sur la machine du hub ; toutes ses sessions sont déconnectées. …',
     'Mot de passe du compte n° 2 réinitialisé sur la machine du hub ; toutes ses sessions sont déconnectées. …'),
    ('Appareil suspect sur le réseau local : 192.168.77.45 a tenté le(s) port(s) piège 23 (10:00). … Que faire : identifiez l\'appareil 192.168.77.45 (liste des appareils de la box), isolez-le',
     'Appareil suspect sur le réseau local : 192.168.77.x a tenté le(s) port(s) piège 23 (10:00). … Que faire : identifiez l\'appareil 192.168.77.x (liste des appareils de la box), isolez-le'),
    ('Balayage de ports depuis 2001:db8::1 : ports 22,80 essayés en peu de temps (10:01) ; adresse bloquée une heure. …',
     'Balayage de ports depuis 2001:db8:0::x : ports 22,80 essayés en peu de temps (10:01) ; adresse bloquée une heure. …'),
    ('demande d\'appairage : Station « Atelier » (10.88.0.7) : à accepter ou refuser dans Bases › Appairages, avec le code affiché sur la Station',
     'demande d\'appairage : Station « Atelier » (10.88.0.x) : à accepter ou refuser dans Bases › Appairages, avec le code affiché sur la Station'),
    ('validée automatiquement : Station « sans nom » (::ffff:10.88.0.9) reliée à la nouvelle base LYON1, en validation ; annulable dans Bases › Appairages',
     'validée automatiquement : Station « sans nom » (10.88.0.x) reliée à la nouvelle base LYON1, en validation ; annulable dans Bases › Appairages'),
    ('source refusée hors tunnel depuis 203.0.113.9', 'source refusée hors tunnel depuis 203.0.113.x'),
    ('alerte close : source refusée hors tunnel depuis 203.0.113.9', 'alerte close : source refusée hors tunnel depuis 203.0.113.x'),
    ('alerte close : validée automatiquement : Station « Lussas » (127.0.0.1) reliée à la nouvelle base AUTO1, en validation ; annulable dans Bases › Appairages',
     'alerte close : validée automatiquement : Station « Lussas » (127.0.0.x) reliée à la nouvelle base AUTO1, en validation ; annulable dans Bases › Appairages'),
    ('référence alignée sur le réseau par jean.essai : E +0.010 N +0.020 U +0.030 m',
     'référence alignée sur le réseau par le compte n° 2 : E +0.010 N +0.020 U +0.030 m'),
    ('alerte close : référence alignée sur le réseau par admin : E -0.010 N +0.020 U +0.030 m',
     'alerte close : référence alignée sur le réseau par le compte n° 1 : E -0.010 N +0.020 U +0.030 m'),
    # non touchés : aucune forme connue
    ('base LYON1 silencieuse depuis 300 s (dernière adresse 198.51.100.21)', 'base LYON1 silencieuse depuis 300 s (dernière adresse 198.51.100.21)'),
    ('Le compte « jean.essai » a écrit 198.51.100.21 dans un motif', 'Le compte « jean.essai » a écrit 198.51.100.21 dans un motif'),
]

ABREGEES = [('198.51.100.21', '198.51.100.x'), ('0.0.0.0', '0.0.0.x'), ('255.255.255.255', '255.255.255.x'),
            ('2001:db8:1234:5678::9', '2001:db8:1234::x'), ('2001:DB8:1234:5678:9abc:def0:1234:5678', '2001:db8:1234::x'),
            ('::1', '0:0:0::x'), ('::ffff:198.51.100.21', '198.51.100.x'), (' 10.88.0.5 ', '10.88.0.x'),
            ('', 'adresse illisible'), ('jean.essai', 'adresse illisible'), ('198.51.100', 'adresse illisible'),
            ('198.51.100.21.7', 'adresse illisible')]


class RegleD4(unittest.TestCase):
    def test_adresses_abregees(self):
        # Mêmes cas que tests/test_socle.c (adresse_abregee) : les deux calculs doivent s'accorder.
        for entree, attendu in ABREGEES:
            self.assertEqual(d4.abreger(entree), attendu, entree)

    def test_cles(self):
        for rust, c in CLES:
            self.assertEqual(R.cle(rust), c, rust)

    def test_messages(self):
        for rust, c in MESSAGES:
            self.assertEqual(R.message(rust), c, rust)

    def test_une_faute_du_c_fait_un_ecart(self):
        fautes = [
            ('securite:connexion:ip:198.51.100.21', 'securite:connexion:ip:198.51.100.21'),          # adresse entière
            ('securite:connexion:ip:198.51.100.21', 'securite:connexion:ip:198.51.x.x'),            # trop abrégée
            ('securite:connexion:ip:2001:db8:1234:5678::9', 'securite:connexion:ip:2001:db8:1234:5678::x'),  # /64
            ('securite:connexion:compte:jean.essai', 'securite:connexion:compte:jean.essai'),       # nom gardé
            ('securite:connexion:compte:jean.essai', 'securite:connexion:compte:3'),                # mauvais numéro
            ('securite:connexion:compte:MDP-TAPE-FACTICE', 'securite:connexion:compte:MDP-TAPE-FACTICE'),
            ('securite:admin-nouvelle-adresse:1:198.51.100.25', 'securite:admin-nouvelle-adresse:2:198.51.100.x:0'),
        ]
        for rust, c_fautif in fautes:
            self.assertNotEqual(R.cle(rust), c_fautif, c_fautif)
        m_rust = MESSAGES[1][0]
        for c_fautif in (m_rust, MESSAGES[1][1].replace('n° 2', 'n° 3'), MESSAGES[1][1].replace('198.51.100.x', '198.51.100.21'),
                         MESSAGES[1][1].replace('compte n° 2', 'compte « jean.essai »')):
            self.assertNotEqual(R.message(m_rust), c_fautif, c_fautif)

    def test_compte_inconnu_du_hub(self):
        # Un nom que la base ne connaît plus (compte supprimé) : pas de numéro inventé, l'écart se voit.
        self.assertEqual(R.message('Nouveau compte administrateur « parti », créé par « admin ».'),
                         'Nouveau compte administrateur « ? », créé par le compte n° 1.')

    def test_json(self):
        v = {'alerts': [{'key': CLES[0][0], 'message': MESSAGES[0][0], 'level': 'warning'}],
             'message': 'texte libre 198.51.100.21', 'autre': {'key': CLES[0][0]}}
        w = R.json(v)
        self.assertEqual(w['alerts'][0], {'key': CLES[0][1], 'message': MESSAGES[0][1], 'level': 'warning'})
        self.assertEqual(w['message'], 'texte libre 198.51.100.21')
        self.assertEqual(w['autre'], {'key': CLES[0][0]})  # une clé seule, sans message : pas une alerte


if __name__ == '__main__':
    unittest.main()
