# SPDX-License-Identifier: AGPL-3.0-or-later
"""Adaptateur entre gnss-sim flotte et le seul caster du banc, sans route extérieure."""
import asyncio
import base64
from collections import defaultdict, deque
import contextlib
import json
import math
from pathlib import Path
import random
import socket
import ssl
import sys
import time
import tomllib

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
from charge import appel, corps_json, jouer_stations, jouer_usagers
from trames_reseau import Lecteur, pause, reference, seconde

HOTE = '127.0.0.1'
TRAVAIL = Path('/mesures')
HORLOGE = time.monotonic_ns
S = 10**9


def isolation():
    if {x[1] for x in socket.if_nameindex()} != {'lo'} or not Path('/.dockerenv').exists():
        raise RuntimeError('boucle locale seule dans le conteneur du banc requise')


def ecrire(nom, donnees):
    cible = TRAVAIL/nom
    tmp = cible.with_suffix('.partiel')
    tmp.write_text(json.dumps(donnees, allow_nan=False), encoding='utf8')
    tmp.replace(cible)


def individualiser(modele):
    """Le relais remplace le préfixe local par NEAR avant tout envoi au Hub."""
    t = tomllib.loads(modele)
    if t['caster']['hote'] != HOTE or t['caster']['port'] != 12101:
        raise ValueError('destination de flotte')
    metiers, lignes = [], []

    def section(titre, valeurs):
        lignes.append(titre)
        lignes.extend(f'{k} = {json.dumps(v, ensure_ascii=False)}' for k,v in valeurs.items())

    section('[caster]', t['caster'])
    section('[flotte]', t['flotte'] | {'rapport':'/mesures/flotte'})
    section('[garde]', t['garde'])
    for g in t['groupe']:
        if g['montage'] != 'NEAR':
            raise ValueError('montage autre que NEAR')
        metiers.extend([g['scenario']]*g['nombre'])
        section('[[groupe]]',g)
    return '\n'.join(lignes)+'\n', metiers


async def attendre(ns):
    await asyncio.sleep(max(0,(ns-HORLOGE())/S))


async def fichier(nom, delai):
    async with asyncio.timeout(delai):
        while not (TRAVAIL/nom).is_file():
            await asyncio.sleep(.1)
    return json.loads((TRAVAIL/nom).read_text())


async def requete(route, jeton, corps, methode='POST'):
    code, _, brut = await appel(HOTE,8080,'/api/v1/'+route,jeton,None,120,methode,corps)
    if not 200 <= code < 300:
        raise RuntimeError(f'API de préparation refusée ({code})')
    return corps_json(brut)


async def semer(bases, total):
    secret = (TRAVAIL/'admin').read_text().strip()
    jeton = (await requete('auth/login',None,dict(username='admin',password=secret)))['token']
    mode = asyncio.Semaphore(8)

    async def une(b):
        async with mode:
            mp = b['mp']
            reponse = await requete('bases',jeton,{ 'mountpoint':mp, 'lat':b['lat'], 'lon':b['lon'] })
            b['source'] = reponse['source_credentials']['password']
            await requete('bases/'+mp, jeton, dict(qc_enabled=True,near_excluded=False), 'PATCH')
            if b['station']:
                detail = await requete('bases/'+mp+'/station-tokens', jeton, dict(
                    scopes=['status:read','telemetry:write','operations:read'],expires_days=2))
                b['jeton'] = detail['token']

    await asyncio.gather(*(une(b) for b in bases))
    stats = [b for b in bases if b['station']]
    if len(stats) != total//10:
        raise ValueError('effectif Station')
    # Les identifiants de ce seul essai restent en mémoire volatile du conteneur.
    Path('/tmp/usager').write_text(jeton)
    Path('/tmp/stations').write_text(json.dumps(stats))
    Path('/tmp/noms').write_text(json.dumps([{'mp':b['mp']} for b in bases]))
    ecrire('seme.json',dict(bases=len(bases),stations=len(stats)))


async def corps(r, morceaux):
    if not morceaux:
        while t := await r.read(16384):
            yield t
        return
    while True:
        ligne = await r.readline()
        n = int(ligne.split(b';')[0],16)
        if not n:
            return
        if n < 0 or n > 2**20:
            raise ValueError('taille de bloc')
        yield await r.readexactly(n)
        if await r.readexactly(2) != b'\r\n':
            raise ValueError('fin de bloc')


class Suivi:
    """Compare effectivement les trames, y compris les occurrences identiques."""
    def __init__(self, scenario):
        self.metier = scenario
        self.source = self.dernier = self.en_cours = None
        self.rang = self.manquants = self.differents = self.trames = 0
        self.global_ms = self.pause_ms = self.ruptures = 0
        self.age = []
        self.actif = False
        self.premier = None
        self.connexion = False

    def delai(self, t, interruptions):
        if self.dernier is not None:
            self.global_ms = max(self.global_ms, (t-self.dernier)/10**6)
            self.pause_ms = max(self.pause_ms,pause(self.dernier,t,interruptions)/10**6)

    def fermer_lot(self):
        if self.en_cours:
            self.manquants += sum(map(len,self.en_cours[self.rang:]))
            self.en_cours = None

    def recevoir(self, f, t, refs, lots, coupures):
        if f in refs:
            self.fermer_lot()
            base = refs[f]
            self.source = base
            self.rang = 0
            self.en_cours = lots[base][-1][1] if lots[base] else [f]
        if self.source is None:
            return
        if self.rang == 1:
            # La première observation désigne la seconde même si deux lots attendent.
            recu = next((x for x in reversed(lots[self.source]) if x[1][1] == f),None)
            if recu is None:
                self.differents += 1
                return
            emission, self.en_cours, instant = recu
            if self.dernier is not None:
                if self.source == self.precedente and emission <= self.emission:
                    self.differents += 1
                    return
                self.delai(t,coupures.get(self.precedente,()))
                if self.source == self.precedente:
                    for date,trames,_ in lots[self.source]:
                        if self.emission < date < emission:
                            self.manquants += sum(map(len,trames))
            if self.premier is None:
                self.premier = t
            self.dernier,self.precedente,self.emission = t,self.source,emission
            self.age.append(max(0,(t-instant)/10**6))
        if not self.en_cours or self.rang >= len(self.en_cours) or f != self.en_cours[self.rang]:
            self.differents += 1
            return
        self.trames += 1
        self.rang += 1


class Mesure:
    def __init__(self, cas, bases, metiers):
        self.cas, self.bases = cas, bases
        self.suivis = [Suivi(m) for m in metiers]
        self.refs = {reference(i,x['lat'],x['lon']):i for i,x in enumerate(bases,1)}
        self.lots = defaultdict(lambda:deque(maxlen=65))
        self.coupures = defaultdict(list)
        self.sources = set()
        self.ruptures = []
        self.derniers = {}
        self.emis, self.incidents = defaultdict(int), []
        self.temps = defaultdict(list)
        self.debut = self.fin = self.action = self.reprise = None
        self.tls = cas['situation']=='tls'
        self.ctx = ssl.create_default_context(cafile='/mesures/frontal.pem') if self.tls else None

    def concerne(self, i):
        a = self.cas['situation']
        return a in ('retour','redemarrage') or (a=='tiers' and i%3==0)

    def mesure(self,t):
        return self.debut is not None and self.debut <= t < self.fin

    def imprevu(self,i,t):
        return self.mesure(t) and not (self.concerne(i) and t>=self.action and
                                        (self.reprise is None or t<self.reprise))

    async def ouvrir(self,i,src):
        ip = '127.0.1.' if src else '127.0.2.'
        opts = dict(ssl=self.ctx,server_hostname='ntrip.test') if self.tls else {}
        return await asyncio.wait_for(asyncio.open_connection(
            HOTE,443 if self.tls else 2101,local_addr=(ip+str((i-1)%200+1),0),**opts),10)

    async def source(self, i, b):
        w = None
        mp = b['mp']
        auth = base64.b64encode((mp+':'+b['source']).encode()).decode('ascii')
        req = (f'POST /{mp} HTTP/1.1\r\nHost: {HOTE}\r\nNtrip-Version: Ntrip/2.0\r\n'
               f'User-Agent: NTRIP banc\r\nAuthorization: Basic {auth}\r\n'
               'Connection: close\r\nTransfer-Encoding: chunked\r\n\r\n').encode('ascii')
        try:
            while True:
                t = HORLOGE()
                if self.fin and t >= self.fin:
                    return
                if self.action and self.concerne(i) and t >= self.action and (not self.reprise or t<self.reprise):
                    if w:
                        w.close()
                        w = None
                        self.sources.discard(i)
                    await asyncio.sleep(.1)
                    continue
                try:
                    if w is None:
                        r,w = await self.ouvrir(i,True)
                        w.write(req)
                        tete = await asyncio.wait_for(r.readuntil(b'\r\n\r\n'),10)
                        if tete.split()[1] != b'200':
                            raise ConnectionError
                    if r.at_eof():
                        raise ConnectionError
                    if i not in self.derniers:
                        await attendre(HORLOGE()+((i*S//(len(self.bases)+1)-time.time_ns())%S))
                    horloge = time.time_ns()
                    utc = horloge//S
                    trames = seconde(b,utc)
                    if sum(map(len,trames)) != b['octets_s']:
                        raise ValueError('débit')
                    debut = HORLOGE()
                    instant = debut-(time.time_ns()-utc*S)
                    self.lots[i].append((debut,trames,instant))
                    for f in trames:
                        w.write(f'{len(f):x}\r\n'.encode()+f+b'\r\n')
                        await asyncio.wait_for(w.drain(),2)
                    self.derniers[i] = HORLOGE()
                    self.sources.add(i)
                    if self.mesure(debut):
                        self.emis[i] += 1
                        self.temps[i].append(debut)
                    await attendre(instant+S+i*S//(len(self.bases)+1))
                except (OSError,asyncio.IncompleteReadError):
                    if self.imprevu(i,HORLOGE()):
                        self.incidents.append(('source',i))
                    if w:
                        w.close()
                        w = None
                    self.sources.discard(i)
                    await asyncio.sleep(1)
        finally:
            if w:
                w.close()

    async def client(self,r,w):
        o = distant = retour = None
        try:
            tete = await asyncio.wait_for(r.readuntil(b'\r\n\r\n'),10)
            nom = tete.split()[1]
            if len(nom)!=8 or not nom.startswith(b'/R') or not nom[2:].isdigit():
                raise ValueError('identité de la flotte')
            i = int(nom[2:])
            if not 1<=i<=len(self.suivis) or self.suivis[i-1].connexion:
                raise ValueError('identité absente ou double')
            o = self.suivis[i-1]
            o.connexion = True
            entree,distant = await self.ouvrir(i,False)
            distant.write(tete.replace(nom,b'/NEAR',1))

            async def transmettre():
                while suite := await r.read(4096):
                    distant.write(suite)
                    await distant.drain()
                distant.close()

            retour = asyncio.create_task(transmettre())
            reponse = await asyncio.wait_for(entree.readuntil(b'\r\n\r\n'),10)
            w.write(reponse)
            if reponse.split()[1] != b'200':
                return
            o.actif = True
            lecteur = Lecteur()
            morceaux = b'transfer-encoding: chunked' in reponse.lower()
            async for data in corps(entree,morceaux):
                if morceaux:
                    w.write(f'{len(data):x}\r\n'.encode()+data+b'\r\n')
                else:
                    w.write(data)
                await w.drain()
                t = HORLOGE()
                for trame in lecteur.lire(data):
                    if self.mesure(t):
                        o.recevoir(trame,t,self.refs,self.lots,self.coupures)
        except (OSError,asyncio.IncompleteReadError):
            pass
        except (ValueError,IndexError):
            self.incidents.append(('trame',0))
        finally:
            if retour:
                retour.cancel()
                with contextlib.suppress(asyncio.CancelledError,OSError):
                    await retour
            if o:
                o.actif = o.connexion = False
                if self.mesure(HORLOGE()):
                    o.ruptures += 1
                    if o.source is None or self.imprevu(o.source,HORLOGE()):
                        self.ruptures.append((i,HORLOGE()))
            if distant:
                distant.close()
            w.close()

    def bilan(self):
        pauses, brutes, ages = [], [], defaultdict(list)
        manques = []
        ruptures = 0
        for o in self.suivis:
            if o.dernier is None:
                manques.append('rover sans observation')
                continue
            o.global_ms = max(o.global_ms,(o.premier-self.debut)/10**6)
            o.pause_ms = max(o.pause_ms,(o.premier-self.debut)/10**6)
            o.delai(self.fin,self.coupures.get(o.precedente,()))
            o.fermer_lot()
            for date,trames,_ in self.lots[o.precedente]:
                if o.emission < date < self.fin:
                    o.manquants += sum(map(len,trames))
            pauses.append(o.pause_ms)
            brutes.append(o.global_ms)
            ages[o.metier].extend(o.age)
            ruptures += o.ruptures
        if not self.reprise:
            manques.append('fin de l’action')
        if any(not self.emis[i] for i in range(1,len(self.bases)+1)):
            manques.append('base sans trame')
        for i in range(1,len(self.bases)+1):
            temps = [self.debut,*self.temps[i],self.fin]
            if any(pause(a,b,self.coupures.get(i,()))>2*S for a,b in zip(temps,temps[1:])):
                manques.append('cadence source ou reprise à vérifier')
        return dict(pauses_ms=pauses, pauses_brutes_ms=brutes, age_ms=ages, deconnexions=ruptures,
                    pertes_octets=sum(x.manquants for x in self.suivis),
                    contenus_differents=sum(x.differents for x in self.suivis)+len(self.incidents),
                    trames=sum(x.trames for x in self.suivis), emissions_ns=self.temps,
                    liaisons=self.ruptures,secondes_emises=dict(self.emis), coupures=self.coupures, incidents=self.incidents,
                    manques_collecte=sorted(set(manques)))

    async def jouer(self):
        from types import SimpleNamespace
        import os
        os.umask(0o077)
        random.seed(42)
        await semer(self.bases,len(self.bases))
        await fichier('historique.json',7350)
        serveur = await asyncio.start_server(self.client,HOTE,12101,backlog=4096)
        async with serveur, asyncio.TaskGroup() as groupe:
            sources = []
            for i,b in enumerate(self.bases,1):
                sources.append(groupe.create_task(self.source(i,b)))
                if i%100==0:
                    await asyncio.sleep(.5)
            async with asyncio.timeout(240):
                while len(self.sources)!=len(self.bases):
                    await asyncio.sleep(.2)
            ecrire('actives.json',dict(bases=len(self.sources)))
            async with asyncio.timeout(180+math.ceil(len(self.suivis)/200)):
                while not all(o.actif for o in self.suivis):
                    await asyncio.sleep(.2)
            ecrire('pretes.json',dict(rovers=len(self.suivis)))
            self.debut = (await fichier('debut.json',90))['ns']
            self.fin = self.debut+300*S
            self.action = self.debut+60*S
            self.reprise = self.action+self.cas['duree_coupure_s']*S
            if self.cas['situation']=='redemarrage':
                self.reprise = None
            if self.reprise is not None:
                for i in range(1,len(self.bases)+1):
                    if self.concerne(i):
                        self.coupures[i].append([self.action,self.reprise])
            param = dict(mise_en_route=(self.debut-HORLOGE())/S,mesure=300,debut_ns=self.debut,
                         station='127.0.0.1:8443', ca='/mesures/ca.pem')
            if param['mise_en_route']<120:
                raise RuntimeError('stabilisation trop courte')
            groupe.create_task(jouer_stations(SimpleNamespace(**param,tranche='0/1',bases='/tmp/stations',
                sortie='/mesures/stations.json')))
            groupe.create_task(jouer_usagers(SimpleNamespace(**param,n=self.cas['utilisateurs'],bases='/tmp/noms',
                jeton_admin='/tmp/usager',hub='https://127.0.0.1:8443' if self.tls else 'http://127.0.0.1:8080',
                sortie='/mesures/usagers.json')))
            if self.reprise is None:
                self.reprise = (await fichier('reprise.json',param['mise_en_route']+240))['ns']
                for i in range(1,len(self.bases)+1):
                    self.coupures[i].append([self.action,self.reprise])
            await attendre(self.fin)
            ecrire('flux.json',self.bilan())
            for t in sources:
                t.cancel()
        ecrire('termine.json',True)
        # Conserver les compteurs du groupe jusqu’à leur dernière lecture.
        await asyncio.sleep(300)


async def principal():
    isolation()
    cas = json.loads((TRAVAIL/'cas.json').read_text())
    bases = json.loads((TRAVAIL/'bases.json').read_text())
    _,metiers = individualiser((TRAVAIL/'modele.toml').read_text())
    if len(metiers)!=cas['rovers'] or len(bases)!=cas['bases']:
        raise ValueError('plan incomplet')
    await Mesure(cas,bases,metiers).jouer()


if __name__ == '__main__':
    asyncio.run(principal())
