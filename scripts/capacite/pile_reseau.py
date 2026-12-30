# SPDX-License-Identifier: AGPL-3.0-or-later
"""Adaptation de Compose dans une copie jetable. Aucune publication de port."""
from pathlib import Path
import json
import os
import re
import secrets
import tempfile
import subprocess

ICI = Path(__file__).resolve().parent
RACINE = ICI.parents[1]
DB = 'banc_grand_reseau'
PILE = ('db','caster','backoffice','qc','frontal')
CLIENTS = ('collecteur','flotte')
MEM = dict(db=4, caster=2, backoffice=2, qc=1, frontal=1, collecteur=3, flotte=1)
DOCKER = ['docker','--host','unix:///var/run/docker.sock']


def lancer(args, dossier, *, env=None, texte=None, delai=60):
    # Ne jamais reprendre le contexte, les secrets ou le projet Compose de l'exploitant.
    milieu = dict(PATH=os.environ['PATH'], HOME=str(dossier), LANG='C.UTF-8')
    p = subprocess.run(args,cwd=dossier,capture_output=True,timeout=delai,
                       env=milieu | (env or {}),input=texte,text=True)
    if p.returncode:
        # Les erreurs de Compose peuvent reprendre le contenu des variables.
        raise RuntimeError(f'{Path(args[0]).name} a rendu {p.returncode}')
    return p.stdout


def copie(revision, dest, image=False):
    if not re.fullmatch('[a-f0-9]{40}',revision):
        raise ValueError('révision complète requise')
    dest.mkdir()
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        index = dict(GIT_INDEX_FILE=str(Path(tmp)/'index'))
        lancer(['git','read-tree',revision],RACINE,env=index)
        lancer(['git','checkout-index','--all','--prefix='+str(dest.resolve())+'/'], RACINE,env=index)
    if image:
        # Dans le contexte de construction seulement, même instrument pour les deux séries.
        # B_MINUTE inclut la synchronisation des tables et le passage de surveillance.
        f = dest/'c/rtkc-hub/src/poller_main.c'
        ancre = 'tour_debut[boucle] = 0;'
        s = f.read_text()
        if s.count(ancre)!=1 or not all(k in s for k in ('B_SESSIONS','B_MINUTE','mono_ms()')):
            raise ValueError('instrumentation à revoir')
        trace = ('if (boucle == B_SESSIONS || boucle == B_MINUTE)\n'
                 '\t\t(void)fprintf(stderr, "BANC_TOUR %s %lld %lld\\n",\n'
                 '\t\t              boucle == B_SESSIONS ? "suivi" : "surveillance",\n'
                 '\t\t              (long long)tour_debut[boucle], (long long)mono_ms());\n\t')
        f.write_text(s.replace(ancre,trace+ancre))
        # Le retour est horodaté par le contrôle qualité, après validation RTCM.
        # Une seule lecture du top commun par seconde pour tous les flux.
        f = dest/'c/rtkc-hub/src/qc_main.c'
        s = f.read_text()
        ligne = '(void)mh_qc_push(a, buf, n, now);'
        if s.count(ligne)!=1 or s.count('uint32_t silent = 0;\n\tbool lecture = false;')!=1:
            raise ValueError('réception QC à revoir')
        s = s.replace('uint32_t silent = 0;', 'bool banc_vu = false;\n\tuint32_t silent = 0;',1)
        bloc = """
            static _Atomic int64_t banc_top, banc_lecture;
            if (!banc_top && arrival >= banc_lecture) {
                banc_lecture = arrival + 1000;
                FILE *top = fopen("/banc-top/reprise", "r");
                if (top) {
                    int64_t t0 = 0;
                    if (fscanf(top, "%" SCNd64, &t0) == 1 && t0 > 0)
                        banc_top = t0;
                    (void)fclose(top);
                }
            }
            if (mh_qc_push(a, buf, n, now) && !banc_vu && banc_top && arrival >= banc_top) {
                banc_vu = true;
                (void)fprintf(stderr, "BANC_RECU %s %lld\\n", t->mp, (long long)arrival);
            }"""
        f.write_text(s.replace(ligne,bloc))
        # Le numéro d'origine est stable avant le tri par heure de départ.
        # L'adaptateur rétablit NEAR. Ni la graine ni les groupes ne changent.
        f = dest/'c/rtkc-hub/src/sim_flotte.c'
        s = f.read_text()
        ligne = 'fl_requete(c->hote.p, c->hote.n, g->montage->p, g->montage->n,'
        if s.count(ligne)!=1:
            raise ValueError('numérotation à revoir')
        # La flotte vit pendant la fenêtre entière, même si une trajectoire se termine.
        if s.count('F->illimitees = F->mode_paliers;')!=1:
            raise ValueError('durée de flotte à revoir')
        s = s.replace('F->illimitees = F->mode_paliers;', 'F->illimitees = true;')
        if s.count('fin_connexion(F, R, fin, att);')!=1:
            raise ValueError('événements de la flotte à revoir')
        s = s.replace('fin_connexion(F, R, fin, att);',
                      'if (fin == FIN_RECONNECTER)\n'
                      '\t\t\t\t\t\t(void)fprintf(stderr, "BANC_FLOTTE %u %lld\\n", '
                      '(unsigned)R->plan.id + 1U, (long long)mono());\n'
                      '\t\t\t\t\tfin_connexion(F, R, fin, att);')
        s = s.replace('R->fin_sim = F->illimitees ? INFINITY :', 'R->fin_sim = F->illimitees ? F->duree_max_s :')
        f.write_text(s.replace(ligne,
            'char identifiant[16];\n\t(void)snprintf(identifiant, sizeof identifiant, "R%06u", '
            '(unsigned)R->plan.id + 1U);\n\tfl_requete(c->hote.p, c->hote.n, identifiant, 7,'))


def configuration(modele, dossier, projet, images, cpu, gen):
    if not re.fullmatch('banc[0-9a-f]{16}',projet):
        raise ValueError('identité du projet')
    if not cpu or not gen or set(cpu)&set(gen):
        raise ValueError('processeurs à séparer')
    def montage(source, destination, lecture=True):
        return dict(type='bind',source=str(source),target=destination,read_only=lecture,
                    bind=dict(create_host_path=False))

    services = {}
    volumes = {}
    for nom in PILE:
        original = modele['services'][nom]
        s = {k:v for k,v in original.items() if k in (
            'entrypoint','command','environment','security_opt','healthcheck',
            'read_only','tmpfs','cap_drop','cap_add','init','logging','user')}
        s['image'] = images[nom]
        s['volumes'] = []
        for v in original['volumes']:
            src = v['source']
            if v['type']=='bind':
                p = Path(src).resolve()
                if not p.is_relative_to(dossier/'hub'):
                    raise ValueError('montage extérieur')
                if p.is_relative_to(dossier/'hub/data'):
                    src = 'donnees-'+p.name
                elif v.get('read_only') and p.is_file():
                    s['volumes'].append(montage(p,v['target']))
                    continue
                else:
                    raise ValueError('montage non prévu')
            elif v['type']!='volume':
                raise ValueError('type de montage')
            if nom=='frontal' and v['target']=='/etc/letsencrypt':
                s['volumes'].append(montage(dossier/'certificats',v['target']))
                continue
            volumes[src] = {}
            s['volumes'].append(dict(type='volume',source=src,target=v['target'],
                                     read_only=bool(v.get('read_only'))))
        e = s['environment']
        if nom in ('backoffice','qc'):
            e.update(DATABASE_URL=e['DATABASE_URL'].replace('@db:5432/hub','@127.0.0.1:5432/'+DB),
                     CASTER_HOST='127.0.0.1',UPSTREAM_HOST='',UPSTREAM_PORT='9',
                     HUB_TLS_SANS='127.0.0.1',HUB_TLS_BIND='127.0.0.1:8443')
            if '@127.0.0.1:5432/'+DB not in e['DATABASE_URL']:
                raise ValueError('nom de la base')
        if nom=='qc':
            s['volumes'].append(montage(dossier/'top','/banc-top'))
        if nom=='db':
            e.update(POSTGRES_DB=DB,HUB_DB_MEMORY='4g',PGPASSWORD=e['POSTGRES_PASSWORD'])
            s['healthcheck']['test']=['CMD','pg_isready','-U','hub','-d',DB]
        if nom=='frontal':
            e.update(PUBLIC_NTRIP_NAME='ntrip.test',PUBLIC_API_NAME='api.test',INNER_API_PORT='9443',
                     HUB_FRONTAL_CONNECTIONS='65472',
                     CASTER_UPSTREAM='127.0.0.1:2104',BACKOFFICE_UPSTREAM='http://127.0.0.1:8080')
        services[nom] = s

    compte = f'{os.getuid()}:{os.getgid()}'
    partage = montage(dossier/'travail','/mesures',False)
    services['collecteur'] = dict(user=compte,image=images['collecteur'],entrypoint=['python3','-IB','/banc/mesure_reseau.py'],
        volumes=[partage,montage(ICI,'/banc')],tmpfs=['/tmp'],read_only=True)
    services['flotte'] = dict(user=compte,image=images['flotte'],entrypoint=['/usr/local/bin/gnss-sim'],
        command=['flotte','/mesures/flotte.toml','--detail','/mesures/detail.jsonl'],
        volumes=[partage])
    for n,s in services.items():
        ensemble = gen if n in CLIENTS else cpu
        s.update(cpuset=','.join(map(str,ensemble)),mem_limit=f'{MEM[n]}g',memswap_limit=f'{MEM[n]}g',
                 network_mode='service:boucle',restart='no',pull_policy='never',
                 ulimits={'nofile':dict(soft=262144,hard=262144)})
    # Une tranche par service conserve ses compteurs pendant le redémarrage.
    # Le témoin dort, sans réseau. Sa consommation fait partie de la pile.
    for n in PILE:
        parent = projet+n+'.slice'
        services[n]['cgroup_parent'] = parent
        services['temoin'+n] = dict(image=images['collecteur'],network_mode='none',
            cgroup_parent=parent, restart='no',pull_policy='never',entrypoint=['sleep','infinity'],
            cpuset=services[n]['cpuset'],mem_limit='8m',memswap_limit='8m')
        services[n]['mem_limit'] = services[n]['memswap_limit'] = f'{1024*MEM[n]-8}m'
    # Préparer les seuls dossiers de données créés pour cette situation.
    a_preparer = [v for v in volumes if v.startswith('donnees-') or v=='caster-generated']
    init = 'import os,time; ' + ''.join(
        f'os.chown("/initial/{v}",10001,10001); ' for v in a_preparer) + 'time.sleep(86400)'
    services['boucle'] = dict(image=images['collecteur'],network_mode='none',restart='no',
        volumes=[dict(type='volume',source=v,target='/initial/'+v) for v in a_preparer],
        pull_policy='never',entrypoint=['python3','-c',init],cpuset=str(gen[0]),mem_limit='32m')
    return dict(name=projet,services=services,volumes=volumes)


class Pile:
    def __init__(self, dossier, revision, generateur, cpu, gen):
        self.dossier = dossier
        self.revision, self.generateur = revision, generateur
        self.projet = 'banc'+secrets.token_hex(8)
        self.compose = DOCKER+['compose','--project-name',self.projet,'--env-file','/dev/null',
                               '-f',str(dossier/'banc.json')]
        self.cpu,self.gen = cpu,gen
        self.creee = False
        self.stop = False

    def commande(self,*args,**kw):
        if self.stop:
            raise RuntimeError('arrêt demandé')
        return lancer(self.compose+list(args),self.dossier,**kw)

    def docker(self,*args,**kw):
        return lancer(DOCKER+list(args),self.dossier,**kw)

    def preparer(self):
        d = self.dossier
        copie(self.revision,d/'hub')
        f = d/'hub/deploy/caster/caster.yaml'
        # Le frontal du banc et son seul écouteur interne partagent la boucle.
        original = f.read_text()
        if original.count('  - 172.31.254.2/32')!=1 or re.search('^proxy:',original,re.M):
            raise ValueError('configuration du caster à contrôler')
        f.write_text(original.replace('  - 172.31.254.2/32','  - 127.0.0.1/32')
                     .replace('  - 172.31.254.3/32','  - 127.0.0.1/32'))
        env = {k:secrets.token_hex(32) for k in (
            'DB_PASSWORD','MAPI_PASSWORD','ADMIN_PASSWORD','JWT_SECRET','HOST_AGENT_TOKEN')}
        env.update(HUB_CASTER_MEMORY='2g',HUB_DB_MEMORY='4g',HUB_BACKOFFICE_MEMORY='2g',
                   PUBLIC_NTRIP_NAME='ntrip.test',PUBLIC_API_NAME='api.test')
        src = DOCKER+['compose','--project-name',self.projet,'--env-file','/dev/null','--profile','public',
                      '-f',str(d/'hub/docker-compose.yml'),'config','--format','json']
        modele = json.loads(lancer(src,d,env=env))
        noms = {k:'banc-rtkc/'+('hub' if k in ('backoffice','qc') else k)+':'+self.revision
                for k in ('caster','frontal','backoffice','qc')}
        noms.update(flotte='banc-rtkc/hub:'+self.generateur,db=modele['services']['db']['image'],
                    collecteur='python:3.13-slim')
        self.images = {}
        for service,nom in noms.items():
            obj = json.loads(self.docker('image','inspect',nom))[0]
            if nom.startswith('banc-rtkc/'):
                attendu = nom.split(':')[1]
                if (obj['Config']['Labels'] or {}).get('fr.rtkc.banc.revision')!=attendu:
                    raise RuntimeError('image sans révision vérifiée')
            self.images[service] = obj['Id']
        cert = d/'certificats/live/rtkc'
        cert.mkdir(parents=True)
        lancer(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','2','-subj','/CN=ntrip.test',
                '-addext','subjectAltName=DNS:ntrip.test,DNS:api.test','-keyout',str(cert/'privkey.pem'),
                '-out',str(cert/'fullchain.pem')],d)
        (d/'top').mkdir()
        (d/'top').chmod(0o755)
        t = d/'travail'
        t.mkdir()
        # Le simulateur écrit sous son identité non privilégiée.
        # Le parent de travail est privé et les fichiers sensibles restent en 0600.
        t.chmod(0o700)
        (t/'admin').write_text(env['ADMIN_PASSWORD'])
        (t/'frontal.pem').write_bytes((cert/'fullchain.pem').read_bytes())
        cfg = configuration(modele,d,self.projet,self.images,self.cpu,self.gen)
        # Compose conserve les doubles dollars des contrôles dans son rendu.
        for service in cfg['services'].values():
            for v in service.get('volumes',()):
                if v['type']=='bind' and Path(v['source']).is_relative_to(d/'hub'):
                    Path(v['source']).chmod(0o644)
        (d/'banc.json').write_text(json.dumps(cfg))
        rendu = json.loads(self.commande('config','--format','json'))
        if set(rendu['services'])!=set(cfg['services']):
            raise RuntimeError('services étrangers')
        for nom, service in rendu['services'].items():
            if service.get('network_mode')!=cfg['services'][nom]['network_mode'] or service.get('ports'):
                raise RuntimeError('isolation non confirmée')

    def attentes(self,noms):
        ids = self.commande('ps','-q',*noms).split()
        if len(ids)!=len(noms):
            return False
        for o in json.loads(self.docker('inspect',*ids)):
            etat = o['State']
            if not etat['Running'] or etat.get('Health',{}).get('Status','healthy')!='healthy':
                return False
        return True

    def demarrer(self,*noms):
        if self.stop:
            raise RuntimeError('arrêt demandé')
        self.creee = True
        self.commande('up','--no-recreate','--no-build','--pull','never','-d',*noms,delai=180)

    def sql(self,texte,delai=60):
        return self.commande('exec','-T','db','psql','-X','-qAt','-v','ON_ERROR_STOP=1','-h','127.0.0.1',
                             '-U','hub','-d',DB,texte=texte,delai=delai).strip()

    def interrompre(self):
        self.stop = True
        if self.creee:
            lancer(self.compose+['kill'],self.dossier,delai=35)

    def fermer(self):
        if self.creee:
            lancer(self.compose+['down','--volumes','--timeout','15'],self.dossier,delai=240)
