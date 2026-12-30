# SPDX-License-Identifier: AGPL-3.0-or-later
"""Commande explicite du banc isolé. Le mode de relecture n'importe pas le pilote."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import fcntl
import json
import math
import os
import re
import signal
import shutil
import tempfile
import subprocess
import time

import grand_reseau as g
from garde_reseau import Garde, budget, compteurs, disque, limites, ressources
from mesure_reseau import individualiser
from pile_reseau import CLIENTS, DOCKER, MEM, PILE, RACINE, Pile, copie, lancer

S = 10**9
G = 1024**3


def tour(journal,debut,fin):
    mesures = dict(suivi=[],surveillance=[])
    for genre,a,b in re.findall(r'BANC_TOUR (suivi|surveillance) (\d+) (\d+)',journal):
        a,b = int(a),int(b)
        if debut <= b*10**6 < fin:
            if b<a:
                raise ValueError('durée de tour')
            mesures[genre].append(b-a)
    return mesures


def routes(d):
    r = {}
    for nom in ('stations','usagers'):
        x = json.loads((d/(nom+'.json')).read_text())
        for cle,v in x['temps'].items():
            codes = x['codes'][cle]
            if sum(codes.values())!=len(v) or cle in r:
                raise ValueError('nombre de réponses')
            if v:
                valeurs = g.centiles(x*1000 for x in v)
                r[cle] = dict(appels=len(v),erreurs=sum(n for k,n in codes.items()
                    if not k.startswith('2')),p95_ms=valeurs['p95'],max_ms=valeurs['maximum'],codes=codes)
    return r


def rapport_cpu(actifs, stock):
    """Nombre de cœurs occupés par les autres tâches, avec compteur initial."""
    a = [int(x) for x in Path('/proc/stat').read_text().splitlines()[0].split()[1:9]]
    if len(a)!=8:
        raise ValueError('compteurs processeur')
    t = time.monotonic()
    t0,b,propre = stock.pop() if stock else (0,[],0)
    stock.append((t,a,actifs))
    if not b:
        return None
    if t<=t0 or actifs<propre:
        raise ValueError('compteur remis à zéro')
    marche = sum(a[i]-b[i] for i in (0,1,2,5,6,7))
    return max(0,(marche/os.sysconf('SC_CLK_TCK')-(actifs-propre)/1e6)/(t-t0))


def chemin(pid):
    lignes = Path(f'/proc/{pid}/cgroup').read_text().splitlines()
    chemin = next(l[3:] for l in lignes if l.startswith('0::'))
    return Path('/sys/fs/cgroup')/chemin.lstrip('/')


def disponibles():
    for l in Path('/proc/meminfo').read_text().splitlines():
        if l.startswith('MemAvailable:'):
            return int(l.split()[1])*1024
    raise ValueError('mémoire indisponible')


def fichiers(t, nom, delai, garde):
    fin = time.monotonic()+delai
    while time.monotonic()<fin:
        garde.verifier()
        if (t/nom).is_file():
            return json.loads((t/nom).read_text())
        time.sleep(.2)
    raise RuntimeError('délai de collecte : '+nom)


def publier(p, v):
    tmp = p.with_suffix('.tmp')
    g.ecrire(tmp,v)
    tmp.replace(p)


class Surveillance:
    def __init__(self,pile,fin,chemin_disque):
        self.pile,self.fin,self.disque = pile,fin,chemin_disque
        self.groupes = {}
        self.initial = {}
        self.stock = []
        self.precedent = 0
        self.noms = ()
        self.memoire = sum(MEM.values())*G + 32*1024**2

    def relever(self):
        return {nom:compteurs(cg) for nom,cg in self.groupes.items()}

    def identifier(self,noms,redemarrage=False):
        ids = self.pile.commande('ps','-q',*noms).split()
        if len(ids)!=len(noms):
            raise ValueError('services manquants')
        infos = json.loads(self.pile.docker('inspect',*ids))
        par_nom = {o['Config']['Labels']['com.docker.compose.service']:o for o in infos}
        groupes = {}
        for n in noms:
            o = par_nom[n]
            pid = o['State']['Pid']
            if (not pid or o['RestartCount'] or o['State']['OOMKilled'] or
                o['HostConfig']['PortBindings'] or
                o['Config']['Labels']['com.docker.compose.project']!=self.pile.projet):
                raise ValueError('redémarrage ou service inattendu')
            cg = chemin(pid)
            groupe = self.pile.gen if n in CLIENTS else self.pile.cpu
            masque, quota, mem, _ = limites(cg)
            maximum = MEM[n]*G - (8*1024**2 if n in PILE else 0)
            if masque!=set(groupe) or quota!=len(groupe) or mem!=maximum:
                raise ValueError('plafond non confirmé : '+n)
            if set(l.split(':')[0].strip() for l in Path(f'/proc/{pid}/net/dev').read_text().splitlines()[2:])!={'lo'}:
                raise ValueError('réseau non isolé')
            if n in PILE:
                if cg.parent.name != self.pile.projet+n+'.slice':
                    raise ValueError('tranche de mesure non confirmée')
                cg = cg.parent
            groupes[n] = cg
            depuis = o['State']['StartedAt']
            if n in self.initial and (depuis != self.initial[n]) != (redemarrage and n in PILE):
                raise ValueError('redémarrage inattendu ou absent : '+n)
        self.groupes = groupes
        self.noms = noms
        self.initial = {k:v['State']['StartedAt'] for k,v in par_nom.items()}

    def lire(self):
        masque,n,_,reste = limites(chemin('self'))
        cpus = set(self.pile.cpu+self.pile.gen)
        if not cpus<=masque:
            raise ValueError('affinité modifiée')
        activite = self.precedent
        mem = self.memoire
        if self.groupes:
            c = self.relever()
            activite = sum(v['cpu'] for v in c.values())
            mem -= sum(v['memoire'] for v in c.values())
            if any(v['oom'] for v in c.values()):
                raise ValueError('arrêt mémoire')
            if activite < self.precedent:
                raise ValueError('compteurs de groupe réinitialisés')
            self.precedent = activite
        autre = rapport_cpu(activite,self.stock)
        # Réserver également le solde de l'allocation tant qu'il n'est pas consommé.
        hors = 0 if autre is None else autre
        return dict(coeurs_libres=n-len(cpus)-hors,
                    memoire_libre=min(disponibles(),reste)-max(0,mem),
                    disque_libre=min(disque(self.disque),shutil.disk_usage(self.pile.dossier).free),
                    isole=True,limites=True,collecte=autre is not None,creneau=time.time()<self.fin,
                    seul=hors<2)


def historique(pile, bases):
    values = ','.join("('"+b['mp']+"')" for b in bases)
    sql = 'CREATE TEMP TABLE grand_reseau(mp text primary key);\nINSERT INTO grand_reseau VALUES '+values+';\n'
    sql += (g.ICI/'historique_grand_reseau.sql').read_text()
    sql += '\nSELECT count(*) FROM stream_qc;'
    nombre = int(pile.sql(sql,7200))
    if nombre != len(bases)*8640:
        raise ValueError('historique')
    return nombre


def top(pile,ns):
    marque = pile.dossier/'top/reprise'
    tmp = marque.with_suffix('.tmp')
    tmp.write_text(str(math.ceil(ns/10**6)))
    tmp.chmod(0o644)
    tmp.replace(marque)


def retours(journal, n, reprise, fin):
    premiers = {}
    for mp,date in re.findall(r'BANC_RECU C([0-9]{5}) ([0-9]+)',journal):
        t = int(date)*10**6
        if not 1<=int(mp)<=n or t<reprise:
            raise ValueError('top de réception')
        if t<fin:
            i = int(mp)
            premiers[i] = min(premiers.get(i,t),t)
    return [(premiers[i]-reprise)/10**6 for i in range(1,n+1) if i in premiers]


def action(pile, cas, sonde, t):
    nom = cas['situation']
    if nom=='sauvegarde':
        # Le travail et les écritures restent dans le groupe de la grappe.
        pile.commande('exec','-T','db','sh','-ec',
            'p="$PGDATA/copie-banc.dump"; pg_dump -U hub -d banc_grand_reseau -Fc -f "$p"; '
            'test -s "$p"; pg_restore --exit-on-error -f /dev/null "$p"',delai=240)
    elif nom=='redemarrage':
        pile.commande('stop','-t','15',*PILE,delai=80)
        reprise = time.monotonic_ns()
        top(pile,reprise)
        publier(t/'reprise.json',dict(ns=reprise))
        pile.commande('start',*PILE,delai=100)
        sonde.identifier(PILE+CLIENTS,redemarrage=True)
    return time.monotonic_ns()


def deconnexions(liaisons,journal):
    # La flotte ferme elle-même certaines connexions. Les pauses restent dans les
    # deux distributions. Seule leur attribution tient compte de la fermeture.
    attentes = {}
    for i,t in re.findall(r'BANC_FLOTTE (\d+) (\d+)',journal):
        attentes.setdefault(int(i),[]).append(int(t))
    non_prevues = []
    for i,ns in liaisons:
        liste = attentes.get(i,[])
        cause = next((v for v in liste if 0<=ns-v<=S),None)
        if cause is None:
            non_prevues.append((i,ns))
        else:
            liste.remove(cause)
    return non_prevues


def bilan_final(pile,cas,mesure,t,debut,fin,origine):
    brut = json.loads((t/'flux.json').read_text())
    brut['non_prevues'] = deconnexions(brut['liaisons'],pile.commande('logs','--no-color','flotte'))
    a,b = origine,origine+300
    qc = int(pile.sql(f"SELECT count(*) FROM stream_qc WHERE at>=to_timestamp({a}) AND at<to_timestamp({b}) AND frames>0;"))
    alertes = pile.sql("SELECT mountpoint,extract(epoch from opened_at) FROM alerts "
        f"WHERE opened_at>=to_timestamp({a}) AND opened_at<to_timestamp({b}) "
        "AND (key LIKE 'watch:silent:%' OR key LIKE 'base:silent:%');")
    fausses = 0
    for ligne in alertes.splitlines():
        mp, date = ligne.split('|')
        if not re.fullmatch('C[0-9]{5}',mp):
            raise ValueError('alerte sans référence')
        t_ns = debut + int((float(date)-a)*S)
        if not any(x<=t_ns<=y for x,y in brut['coupures'].get(str(int(mp[1:])),[])):
            fausses += 1
    reprise = int((pile.dossier/'top/reprise').read_text())*10**6
    confirmations = pile.commande('logs','--no-color','qc')
    mesure['retours_ms'] = retours(confirmations,cas['bases'],reprise,fin)
    journal = pile.commande('logs','--no-color','backoffice')
    tours = tour(journal,debut,fin)
    mesure['tours_avant_ms'] = tour(journal,0,debut)
    mesure.update(brut,qc=qc,fausses_alertes=fausses, routes=routes(t),
        tours_suivi_ms=tours['suivi'],tours_surveillance_ms=tours['surveillance'])
    return mesure


def allocation(noms, cpus):
    return dict(noms=noms, coeurs=len(cpus), octets=sum(MEM[k] for k in noms)*G)


def chronometrer(pile,sonde,garde,cas,t,resultat):
    debut = time.monotonic_ns()+122*S
    fin = debut+300*S
    origine = time.time()+(debut-time.monotonic_ns())/S
    if cas['situation']!='redemarrage':
        top(pile,debut+(60+cas['duree_coupure_s'])*S)
    publier(t/'debut.json',dict(ns=debut))
    mesures, lacunes = [], []
    resultat.update(ressources=mesures,absences= lacunes,origine_utc=origine)
    p,ge = allocation(PILE,pile.cpu),allocation(CLIENTS,pile.gen)
    with ThreadPoolExecutor(max_workers=1) as pool:
        avant = None
        for i in range(301):
            garde.fin.wait(max(0,(debut+i*S-time.monotonic_ns())/S))
            garde.verifier()
            maintenant = time.monotonic_ns()
            if i==60:
                intervention = pool.submit(action,pile,cas,sonde,t)
            try:
                apres = sonde.relever()
            except FileNotFoundError:
                apres = None
            if i:
                if avant and apres:
                    mesures.append(ressources(i-1,avant,apres,p,ge,(maintenant-precedent)/S))
                else:
                    lacunes.append(i-1)
            avant,precedent = apres,maintenant
        resultat['action_verifiee'] = intervention.result()<=fin
    fichiers(t,'termine.json',65,garde)
    sonde.identifier(PILE+CLIENTS)
    resultat['redemarrages_imprevus'] = 0
    return bilan_final(pile,cas,resultat,t,debut,fin,origine)


def pret(pile,noms,garde):
    limite = time.monotonic()+180
    while time.monotonic()<limite:
        garde.verifier()
        if pile.attentes(noms):
            return
        garde.fin.wait(1)
    raise RuntimeError('délai de démarrage')


def etapes(pile,sonde,garde,cas,resultat):
    pile.preparer()
    resultat.update(images=pile.images, processeurs=pile.cpu, generateurs=pile.gen)
    d = pile.dossier
    t = d/'travail'
    n,m = cas['bases'],cas['rovers']
    bases = list(g.sources(n,cas['zone']))
    g.ecrire(t/'cas.json',cas)
    g.ecrire(t/'bases.json',bases)
    modele = g.flotte(m,cas['zone'])
    (t/'modele.toml').write_text(modele)
    (t/'flotte.toml').write_text(individualiser(modele)[0])
    auxiliaires = ('boucle',)+tuple('temoin'+n for n in PILE)
    pile.demarrer(*auxiliaires)
    pret(pile,auxiliaires,garde)
    pile.demarrer('db')
    pret(pile,('db',),garde)
    pile.demarrer('caster','backoffice','frontal')
    services = ('db','caster','backoffice','frontal')
    pret(pile,services,garde)
    sonde.identifier(services)
    ca = pile.commande('exec','-T','backoffice','cat','/var/lib/hub/tls/ca.pem')
    if not ca.startswith('-----BEGIN CERTIFICATE-----') or 'PRIVATE' in ca:
        raise ValueError('certificat du banc')
    (t/'ca.pem').write_text(ca)
    pile.demarrer('collecteur')
    sonde.identifier(services+('collecteur',))
    semis = fichiers(t,'seme.json',7200,garde)
    if semis != dict(bases=n,stations=n//10):
        raise ValueError('semis incomplet')
    depart = time.monotonic()
    resultat['historique'] = historique(pile,bases)
    resultat['remplissage_s'] = time.monotonic()-depart
    resultat['schema'] = pile.sql('SELECT version FROM _sqlx_migrations WHERE success ORDER BY version;')
    pile.demarrer('qc')
    sonde.identifier(PILE+('collecteur',))
    publier(t/'historique.json',True)
    if fichiers(t,'actives.json',360,garde)!=dict(bases=n):
        raise ValueError('sources manquantes')
    pile.demarrer('flotte')
    sonde.identifier(PILE+CLIENTS)
    if fichiers(t,'pretes.json',180+math.ceil(m/200),garde)!=dict(rovers=m):
        raise ValueError('flotte incomplète')
    return chronometrer(pile,sonde,garde,cas,t,resultat)


def situation(cas,sortie,revision,generateur,fin,chemin_disque):
    nom = g.nom(cas)
    budget_cas = budget(cas['bases'],cas['rovers'])
    if fin-time.time() < (budget_cas['mesure_s']+budget_cas['rampe_s'])/12:
        raise RuntimeError('créneau trop court')
    resultat = dict(cas)
    fichier = sortie/(nom+'.json')
    fichier.touch(exist_ok=False)
    with tempfile.TemporaryDirectory(prefix='reseau-',dir=sortie) as temp:
        pile = Pile(Path(temp),revision,generateur,list(range(5)),list(range(5,8)))
        sonde = Surveillance(pile,fin,chemin_disque)
        with (sortie/(nom+'.jsonl')).open('x') as journal:
            def relever():
                etat = sonde.lire()
                print(json.dumps(dict(utc=time.time(),**etat),allow_nan=False),file=journal,flush=True)
                return etat
            garde = Garde(relever,pile.interrompre)
            try:
                sonde.lire()
                time.sleep(1)
                garde.passage(minimum=budget_cas['libre_requis'])
                garde.verifier()
                garde.fil.start()
                etapes(pile,sonde,garde,cas,resultat)
            finally:
                try:
                    garde.fermer()
                finally:
                    try:
                        pile.fermer()
                    finally:
                        if garde.erreur:
                            resultat['garde'] = garde.erreur
                        g.ecrire(fichier,resultat)
    return resultat


REFERENCE = 'a3dc31ad41dcc028120218c89d93e12f7489d8f3'
SUIVI = '881cfd09cb1f7271d881b43a0351ad9c6dda1070'
SERIES = ('etalonnage','reference','suivi','candidate')


def git(*args):
    return lancer(['git',*args],RACINE).strip()


def programme(nom):
    if nom=='etalonnage':
        yield from ((500,10000),(1000,10000))
    elif nom=='candidate':
        yield (1500,10000)
    elif nom in ('reference','suivi'):
        yield from g.paliers()
    else:
        raise ValueError('série inconnue')


def autorisation(a,maintenant):
    if (not a.accord or not a.debut_utc or not a.fin_utc or
        not a.debut_utc<=maintenant<a.fin_utc or not a.campagne):
        raise ValueError('accord et créneau actif obligatoires')
    if a.serie=='candidate':
        if not re.fullmatch('[a-f0-9]{40}',a.candidate or ''):
            raise ValueError('révision candidate complète requise')
        return a.candidate
    if a.candidate:
        raise ValueError('révision imposée pour cette série')
    return SUIVI if a.serie=='suivi' else REFERENCE


def anterieur(campagne,nom,gel):
    if nom=='etalonnage':
        return
    precedent = SERIES[SERIES.index(nom)-1]
    resultat = json.loads((campagne/(precedent+'.json')).read_text())
    if precedent=='etalonnage':
        if resultat['code']!=0:
            raise ValueError('étalonnage incomplet')
    elif resultat['banc']!=gel or resultat['code'] not in (0,1,3):
        raise ValueError('série précédente non concluante ou banc différent')


def epreuve(a):
    revision = autorisation(a,time.time())
    if os.getuid()==0 or os.sched_getaffinity(0)!=set(range(8)):
        raise ValueError('compte non privilégié et processeurs 0 à 7 requis')
    if git('status','--porcelain') or git('rev-parse',revision+'^{commit}')!=revision:
        raise ValueError('révision absente ou outils modifiés')
    banc = git('rev-parse','HEAD')
    if a.serie!='etalonnage' and not git('log','-1','--format=%s').startswith('gel :'):
        raise ValueError('gel requis')
    dossier = a.sortie.resolve()
    campagne = a.campagne.resolve()
    campagne.mkdir(exist_ok=True,mode=0o700)
    def arret(*_):
        raise InterruptedError('interruption')
    signal.signal(signal.SIGTERM,arret)
    with (campagne/'verrou').open('a') as verrou, (Path.home()/'.rtkc-grand-reseau.lock').open('a') as unique:
        fcntl.flock(unique,fcntl.LOCK_EX|fcntl.LOCK_NB)
        fcntl.flock(verrou,fcntl.LOCK_EX|fcntl.LOCK_NB)
        anterieur(campagne,a.serie,banc)
        info = json.loads(lancer(DOCKER+['info','--format','{{json .}}'],dossier))
        if info['CgroupDriver']!='systemd' or str(info['CgroupVersion'])!='2':
            raise ValueError('tranches systemd et groupes de contrôle v2 requis')
        chemin_disque = Path(info['DockerRootDir'])
        fiche = dict(hub=revision,banc=banc,generateur=REFERENCE,profil=MEM,
                     debut=a.debut_utc,fin=a.fin_utc,serie=a.serie,
                     docker=info['ServerVersion'],compose=lancer(DOCKER+['compose','version'],dossier).strip())
        g.ecrire(dossier/'serie.json',fiche)
        def lire(cas):
            n,m = cas['bases'],cas['rovers']
            if m>100000:
                raise g.Limite('plafond de la flotte (100 000 rovers)')
            if cas['zone']==g.ZONES[0] and cas['situation']=='calme':
                b = budget(n,m)
                if time.time()+b['mesure_s']+b['rampe_s']>a.fin_utc:
                    raise RuntimeError('durée insuffisante pour un palier')
                if min(disque(chemin_disque),shutil.disk_usage(dossier).free)<b['libre_requis']:
                    raise RuntimeError('place insuffisante pour un palier')
                with (campagne/f'{a.serie}-{n}-{m}.json').open('x') as f:
                    json.dump(fiche,f)
            cas = cas | dict(utilisateurs=max(5,math.ceil(n/100)),duree_coupure_s=g.ACTIONS[cas['situation']])
            return situation(cas,dossier,revision,REFERENCE,a.fin_utc,chemin_disque)
        try:
            code = g.campagne(lire,dossier,programme(a.serie))
        except subprocess.TimeoutExpired as exc:
            raise RuntimeError('délai de commande dépassé') from exc
        if code==4:
            return code
        with (campagne/(a.serie+'.json')).open('x') as f:
            json.dump(fiche | dict(code=code),f)
        return code
