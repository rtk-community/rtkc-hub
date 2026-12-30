#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essais de logique exclusivement. Ni socket, ni service, ni palier."""
from pathlib import Path
from types import SimpleNamespace
import json
import sys
import tempfile
import tomllib
import unittest
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parent))
import grand_reseau as g
import garde_reseau as garde
import pilote_reseau as pilote
import pile_reseau as pile
import mesure_reseau as mesure
import trames_reseau as trames
from essai_grand_reseau import releve


def temoin():
    return dict(coeurs_libres=2,memoire_libre=4*g.GIO,disque_libre=20*g.GIO,
                isole=True,limites=True,collecte=True,creneau=True,seul=True)


class Gardes(unittest.TestCase):
    def test_chaque_arret(self):
        for k,v in temoin().items():
            for e in (False if v is True else v-1,None):
                with self.subTest(k=k,e=e):
                    appels = []
                    r = temoin()
                    a = garde.Garde(lambda:r,lambda:appels.append('arrêt'))
                    self.assertIsNone(a.passage())
                    r[k] = e
                    self.assertEqual(a.passage(),k)
                    self.assertEqual(appels,['arrêt'])
                    self.assertTrue(a.fin.is_set())
                    with self.assertRaises(RuntimeError):
                        a.verifier()

    def test_perte_compteur(self):
        arrets = []
        a = garde.Garde(lambda:1/0,lambda:arrets.append(True))
        self.assertIn('indisponible',a.passage())
        self.assertEqual(arrets,[True])

    def test_retard(self):
        a = garde.Garde(temoin,lambda:None)
        with patch.object(a.fin,'wait',return_value=False), patch.object(garde.time,'monotonic',side_effect=[0,1,1.26]):
            a.boucle()
        self.assertEqual(a.erreur,'retard de la garde')

    def test_marge(self):
        self.assertIsNone(garde.controle(temoin()))
        self.assertEqual(garde.controle(temoin(),20*g.GIO+1),'disque_libre')
        for n in (500,1500,10000):
            b = garde.budget(n,10000)
            self.assertEqual(b['historique'],18_000_000*n)
            self.assertGreater(b['libre_requis'],36_000_000*n+20*g.GIO)
            self.assertEqual(b['mesure_s']+b['rampe_s'],94*60)
        self.assertIn('insuffisant',garde.prevision(30*g.GIO))

    def test_parent(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            p = base/'p'
            enfant = p/'a'
            enfant.mkdir(parents=True)
            (enfant/'cpuset.cpus.effective').write_text('0,2-4')
            (enfant/'cpu.max').write_text('max 100000')
            (enfant/'memory.max').write_text('max')
            (p/'cpu.max').write_text('150000 100000')
            (p/'memory.max').write_text('1000')
            (p/'memory.current').write_text('400')
            self.assertEqual(garde.limites(enfant,base),({0,2,3,4},1.5,1000,600))
            (p/'cpu.max').unlink()
            with self.assertRaises(OSError):
                garde.limites(enfant,base)

    def test_tick(self):
        p = dict(noms=['a'],coeurs=1,octets=100)
        ge = p | dict(noms=['b'])
        v = dict(cpu=100,memoire=60,ecritures=1000,oom=0)
        a = dict(a=v,b=v)
        b = dict(a=v | dict(cpu=700100),b=v | dict(cpu=850100,ecritures=1700))
        r = garde.ressources(1,a,b,p,ge,1)
        self.assertEqual((r['cpu'],r['generateur'],r['ecritures_generateur']),(70,85,700))
        for x,t in ((a,1.5),(dict(a=v),1),(b|dict(a=v|dict(oom=1)),1)):
            with self.assertRaises(ValueError):
                garde.ressources(0,a,x,p,ge,t)


class Reception(unittest.TestCase):
    def test_decodeur(self):
        for b in list(g.sources(6,'monde')):
            lot = trames.seconde(b,1798600000)
            octets = b''.join(lot)
            self.assertEqual(len(octets),b['octets_s'])
            self.assertEqual(int.from_bytes(lot[1][3:5],'big')>>4,1070+b['msm'])
            lecteur = trames.Lecteur()
            self.assertEqual([f for c in octets for f in lecteur.lire(bytes([c]))],lot)
            with self.assertRaises(ValueError):
                list(lecteur.lire(octets[:-1]+bytes([octets[-1]^1])))

    def test_comparaison(self):
        b = next(g.sources(3,'france'))
        lots = [(j,trames.seconde(b,1798000000+j),j) for j in range(3)]
        ref = {lots[0][1][0]:1}
        def lire(suite):
            o = mesure.Suivi('statique')
            for j in suite:
                for f in lots[j][1]:
                    o.recevoir(f,10+j,ref,{1:lots},{})
            o.fermer_lot()
            return o
        o = lire([0,1,2])
        self.assertEqual((o.manquants,o.differents),(0,0))
        self.assertEqual(lire([0,2]).manquants,500)
        self.assertGreater(lire([0,0]).differents,0)

    def test_pause(self):
        self.assertEqual(trames.pause(100,300,[(50,120),(110,130),(290,330)]),160)
        s = mesure.Suivi('train')
        s.dernier = 5_000_000_000
        s.delai(30_001_000_000,[(6_000_000_000,21_000_000_000)])
        self.assertEqual((s.global_ms,s.pause_ms),(25001,10001))

    def test_fermetures(self):
        journal = 'BANC_FLOTTE 27 1000\n'
        r = pilote.deconnexions([(27,1050),(27,1500),(18,1001)],journal)
        self.assertEqual(r,[(27,1500),(18,1001)])
        self.assertEqual(g.bilan(releve()|dict(non_prevues=r))['code'],1)

    def test_arrivee(self):
        journal = 'BANC_RECU C00002 50\nBANC_RECU C00001 28\nBANC_RECU C00002 55\n'
        self.assertEqual(pilote.retours(journal,3,25*10**6,60*10**6),[3,25])
        with self.assertRaises(ValueError):
            pilote.retours(journal,2,30*10**6,60*10**6)
        t = pilote.tour('BANC_TOUR suivi 2 6\nBANC_TOUR surveillance 4 9',0,9*10**6)
        self.assertEqual(t,dict(suivi=[4],surveillance=[]))

    def test_manque(self):
        r = releve() | dict(manques_collecte=['temps'])
        self.assertEqual(g.bilan(r)['code'],4)
        self.assertEqual(g.bilan(r|dict(pertes_octets=1))['code'],1)
        self.assertEqual(g.bilan(releve()|dict(absences=[42]))['code'],4)


class Pilotage(unittest.TestCase):
    def test_serie(self):
        a = SimpleNamespace(accord=True,debut_utc=11,fin_utc=20,campagne=Path('registre'),
                            serie='reference',candidate=None)
        for t in (10,20):
            with self.assertRaises(ValueError):
                pilote.autorisation(a,t)
        self.assertEqual(pilote.autorisation(a,11),pilote.REFERENCE)
        a.accord = False
        with self.assertRaises(ValueError):
            pilote.autorisation(a,12)
        self.assertEqual(list(pilote.programme('etalonnage')),[(500,10000),(1000,10000)])
        self.assertEqual(list(pilote.programme('candidate')),[(1500,10000)])
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            with self.assertRaises(OSError):
                pilote.anterieur(p,'suivi','x')
            for code,banc in ((4,'x'),(0,'y')):
                (p/'reference.json').write_text(json.dumps(dict(code=code,banc=banc)))
                with self.assertRaises(ValueError):
                    pilote.anterieur(p,'suivi','x')

    def test_preparation(self):
        t,metiers = mesure.individualiser(g.flotte(10000,'monde'))
        self.assertEqual(len(metiers),10000)
        self.assertEqual(set(metiers),g.metiers())
        self.assertEqual(tomllib.loads(t)['caster']['hote'],'127.0.0.1')
        with self.assertRaises(ValueError):
            mesure.individualiser(t.replace('127.0.0.1','example.invalid'))

    def test_fermeture(self):
        with tempfile.TemporaryDirectory() as d, patch.object(pilote,'Pile') as sim, \
                patch.object(pilote.Surveillance,'lire',return_value=temoin()), \
                patch.object(pilote.time,'sleep'):
            cas = next(g.situations(1000,10000))
            with self.assertRaisesRegex(RuntimeError,'disque_libre'):
                pilote.situation(cas,Path(d),'','',10**11,Path(d))
            sim.return_value.interrompre.assert_called_once()
            sim.return_value.fermer.assert_called_once()
            sim.return_value.demarrer.assert_not_called()

    def test_isolation(self):
        src = dict(services={n:dict(environment=dict(DATABASE_URL='x@db:5432/hub',POSTGRES_PASSWORD='x'),
            volumes=[],healthcheck={},ports=[123],network_mode='host') for n in pile.PILE})
        images = {n:'essai' for n in pile.MEM}
        with tempfile.TemporaryDirectory() as d:
            def config(cp):
                return pile.configuration(src,Path(d),'banc'+'a'*16,images,[0],cp)
            with self.assertRaises(ValueError):
                config([0])
            r = config([1])
            for nom,s in r['services'].items():
                self.assertIn(s['network_mode'],('none','service:boucle'))
                self.assertEqual(s['pull_policy'],'never')
                self.assertNotIn('ports',s)
                self.assertEqual(s['cpuset'],'1' if nom in pile.CLIENTS or nom=='boucle' else '0')


if __name__=='__main__':
    unittest.main()
