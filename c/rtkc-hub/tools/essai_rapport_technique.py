#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rapport technique. HTTP local, instantanés synthétiques et base temporaire."""
import concurrent.futures
import http.client
import json
import os
from pathlib import Path
import re
import secrets
import sys
import tempfile
import time

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent/'banc')]
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402

TOTAL = 0
INTERDIT = ['ZXQHV', 'ZPRYK', 'XZBMJ', 'KRQWJ', 'MNVXY', 'VDXKQ', 'QJZWT', 'PZRKL', 'WRJQK',
            '198.51.100.91', '2001:db8:0:1', '48.234567', '2.345678', '91:AF:9D:AC:13:EF']
MOTS = set("""RAPPORT TECHNIQUE RTKC format produit hub version établi le UTC période lue relevés sur attendus
Ce fichier ne contient ni nom position adresse mot de passe Il n a été envoyé à personne
Signes NON MESURÉ PAS ASSEZ DE DONNÉES RIEN VU À SURVEILLER GRAVE mémoire retards reconnexions redémarrages
essais internes machine disque horloge files tâches Machine Mémoire des programmes Retards Reconnexions
Redémarrages Essais Files et Disque sauvegardes Horloge Erreurs comptées que ce dit pas FIN DU
inconnu illisible autre service modèle architecture Raspberry Pi Orange Zero PC x aarch armv l système Debian
Ubuntu OS noyau Docker processeurs Mo dernier relevé il y mesure minimum moyenne maximum processeur échange
température C avec bridage programme début fin limite observée non jugé cache compris ou reconnu
hausse par jour jours avant la médianes en ms h précédents corrections bases connexion tranches
connexions plus au moins relances automatiques manuelles mises aucun essai actif numéro résultats réussis
détail limité aux premiers RINEX PPK attente cours échec messages perdus back office depuis son démarrage
contrôle qualité résultat effacement anciennes mesures retard âge synchronisés connus SMART vérifier défaut
copie hors absente trop ancienne taille base évolution suivie alertes ouvertes aucune notifications journal du
avertissements erreurs Les sont échantillonnées seuils repères sans diagnostic cause entre deux peuvent manquer
Le compte dans Ni fichiers ouverts fils durées requêtes boucle coupures Seule file est comptée Deux rapports
être rapprochés rythme réussies s rc beta alpha dev arch v caster backoffice db qc ppp ssr transform vbsd ginan mongo frontal certbot host
backup open meteo sync nettoyage down agent temp disk mem throttled offsite storage fill smart placement container
stalled silent state cert probe near vbs poller auth accounts rinex ppk bases server metrics stream sessions
alerts alert deliveries results error reports jobs moderation log settings users rules probes encore
Attente Base Calcul Certificat Comparaison Contrôle Corrections Diffusion Emplacement Espace Essai Fraîcheur Frontal GNSS Mémoire Météo Nombre Occupation PPP Part Pression Processeur Relances Relevés SSR Santé Sauvegarde Synchronisation Température Transformation automatiques avec base bases bridage bridé connexions contrôle de depuis dernière dernières des disque disques données du délais en essais et frontal heures hors indisponible internes interrompu interrompue journal jours la les leur machine messages mesure mesures mémoire par pertes plus processeur proche programmes précédentes précédents purge qualité redémarrages relance remplissage récents sauvegarde serveur service silencieuse silencieux six stockage sur température traitements utilisé virtuelle État Évolution échec état évolution""".split())


def valider(texte):
    assert len(texte.encode()) <= 65536 and '\r' not in texte
    assert max(map(len, texte.splitlines())) <= 110
    assert texte.startswith('RAPPORT TECHNIQUE RTKC\nformat : 1\nproduit : hub\n')
    assert texte.endswith('\nFIN DU RAPPORT\n')
    assert len(re.findall(r'^== ', texte, re.M)) == 12
    assert len(re.findall(r'^\[', texte, re.M)) == 10
    for v in INTERDIT:
        assert all(v[i:i+5] not in texte for i in range(len(v)-4)), 'marqueur'
    inconnu = set(re.findall(r'[^\W\d_]+', texte)) - MOTS
    assert not inconnu, sorted(inconnu)


def cas(ok, label):
    global TOTAL
    if not ok:
        raise AssertionError(label)
    print("ok   ", label)
    TOTAL += 1


def dite(texte):
    return re.search(r'^version : (.*)$', texte, re.M)[1]


def semer(q):
    trace = ' '.join(INTERDIT) + ' ZXQHV@ZPRYK.invalid /XZBMJ/VDXKQ'
    inv = {'hostname':trace, 'model':'Raspberry Pi 5 '+trace, 'os':'Debian GNU/Linux 13 '+trace,
           'kernel':'6.12.34-'+trace, 'docker':'28.3.1-'+trace, 'arch':'aarch64', 'cpus':4,
           'backup':{'error':trace,'file':trace}, 'mem_total_bytes':8053063680}
    q(f"""UPDATE host_state SET inventory='{json.dumps(inv)}';
      INSERT INTO bases(mountpoint,origin,state) VALUES ('ZXQHV','local','active');
      INSERT INTO host_metrics(at,cpu_pct,mem_used_pct,swap_used_pct,temp_c,disk_used_pct,throttled,data)
      SELECT now()-interval '10 seconds'-k*interval '2 hours',21,43,0,66,21,false,
      jsonb_build_object('uptime_s',2000000-7200*k,'clock',jsonb_build_object('synchronized',true),
      'storage',jsonb_build_object('disks',jsonb_build_array(jsonb_build_object('device','{trace}','smart','passed'))),
      'containers',jsonb_build_array(
       jsonb_build_object('service','backoffice','name','{trace}','image','{trace}','mem_bytes',(400-k)*1048576,
        'mem_limit_bytes',700*1048576,'started_at','stable','restarts',0),
       jsonb_build_object('service','db','mem_bytes',(600-k*2)*1048576,'started_at','cache','restarts',0),
       jsonb_build_object('service','ppp','mem_bytes',(300-k)*1048576,'started_at',floor(k/6)::text,'restarts',0),
       jsonb_build_object('service','{trace}','mem_bytes',1000,'started_at','stable','restarts',0)))
      FROM generate_series(0,167) k;
      INSERT INTO stream_qc(mountpoint,at,window_s,bytes,frames,crc_errors,epochs,msg_counts,sats,bands,
        has_1005,has_1033,has_1230,has_eph,score,latency_ms_avg)
      SELECT 'ZXQHV',date_trunc('hour',now())-interval '5 seconds'-k*interval '3 hours',
        10,100,10,0,10,'{{}}','{{}}','{{}}',false,false,false,false,80,400 FROM generate_series(0,55) k;
      INSERT INTO sessions(caster_id,kind,mountpoint,ip,user_agent,started_at,last_seen_at,ended_at)
      SELECT 999,'source','ZXQHV','198.51.100.91','{trace}',now()-interval '1 hour',now(),now()
        FROM generate_series(1,11);
      INSERT INTO service_probes(name,mountpoint,enabled) VALUES ('QJZWT','ZXQHV',true);
      INSERT INTO service_probe_results(probe_id,ok,state,public_path,endpoint,error,served_by,connect_ms)
      SELECT id,true,'ok',false,'{trace}','{trace}','ZXQHV',50 FROM service_probes CROSS JOIN generate_series(1,20);
      INSERT INTO alerts(key,level,source,message,data) VALUES ('near:ZXQHV','warning','QJZWT','{trace}','{{}}');
      INSERT INTO alerts(key,level,source,message,data,opened_at,resolved_at) VALUES
        ('caster:down','warning','QJZWT','{trace}','{{}}',now()-interval '8 days',NULL),
        ('caster:taille_fichiers','warning','QJZWT','{trace}','{{}}',now()-interval '2 days',now()),
        ('caster:lot_incomplet','critical','QJZWT','{trace}','{{}}',now(),NULL),
        ('host:disk','warning','QJZWT','{trace}','{{}}',now()-interval '8 days',now());
      INSERT INTO alert_deliveries(alert_id,channel,ok) SELECT id,'email',true FROM alerts WHERE key='near:ZXQHV';
      INSERT INTO error_reports(origin,reporter,level,code,message,fingerprint,hour)
        VALUES ('hub','VDXKQ','warning','rtkc_hub::api::MNVXY','{trace}','KRQWJ',now());""")


def historique_factice(q, lire, admin):
    # Une seule lecture, aucun simulateur ou trafic. Les 56 dernières fins d'heure
    # utiles sont gardées, puis un point par jour pour la partie plus ancienne.
    q("""INSERT INTO bases(mountpoint,origin,state)
           SELECT 'F'||k,'local','active' FROM generate_series(1,999) k;
         INSERT INTO host_metrics(at,cpu_pct,mem_used_pct,disk_used_pct,data)
           SELECT now()-k*interval '30 seconds',10,20,30,'{}' FROM generate_series(1,86400) k;
         INSERT INTO stream_qc(mountpoint,at,window_s,bytes,frames,crc_errors,epochs,msg_counts,sats,bands,
           has_1005,has_1033,has_1230,has_eph,score,latency_ms_avg)
           SELECT b.mountpoint,date_trunc('hour',now())-interval '5 seconds'-k*interval '1 hour',
           10,100,10,0,10,'{}','{}','{}',false,false,false,false,80,400
           FROM bases b CROSS JOIN (SELECT generate_series(0,165,3) k UNION ALL SELECT generate_series(168,720,24)) d;
         ANALYZE host_metrics; ANALYZE stream_qc; ANALYZE bases;""")
    cas(q("SELECT count(*) FROM bases")=="1000", "1000 bases de synthèse")
    debut = time.monotonic()
    texte = lire(admin)
    print(f"Instantané synthétique de 30 jours et 1000 bases, une lecture en {time.monotonic()-debut:.3f} s")
    cas("illisible" not in texte and "400 / 400 (8 et 48 tranches)" in texte, "historique lisible")
    for nom,sql in [
        ("host_metrics", """SELECT m.at,m.data FROM generate_series(0,167) k CROSS JOIN LATERAL
          (SELECT * FROM host_metrics WHERE at<=now()-k*interval '2 hours'
            AND at>now()-(k+1)*interval '2 hours' ORDER BY at DESC LIMIT 1) m"""),
        ("stream_qc", """WITH temps AS (SELECT k,date_trunc('hour',now(),'UTC')-k*interval '3h' t
          FROM generate_series(0,55) k) SELECT q.ms FROM bases b CROSS JOIN temps CROSS JOIN LATERAL
          (SELECT latency_ms_avg ms FROM stream_qc WHERE mountpoint=b.mountpoint AND at>=t-interval '2 minutes'
          AND at<t ORDER BY at DESC LIMIT 1) q WHERE b.state<>'archived' AND q.ms BETWEEN 0 AND 86400000""")]:
        plan = q("EXPLAIN (COSTS OFF) "+sql)
        print(plan)
        cas("Seq Scan on "+nom not in plan and "Index" in plan, nom+" par index")


def jouer(racine):
    url = os.environ['MH_PUB_DB_URL']
    db = 'essai_rt'
    socle.psql(url,'postgres','CREATE DATABASE '+db)

    def q(sql):
        return socle.psql(url,db,sql)

    secret = secrets.token_hex(18)
    h = socle.Hub(Path(sys.argv[1]).resolve(),url,db,racine,{'ADMIN_PASSWORD':secret})

    def lire(jeton, attendu=200):
        c = http.client.HTTPConnection('127.0.0.1', h.port, timeout=30)
        try:
            entetes = {'Authorization':'Bearer '+jeton} if jeton else {}
            c.request('GET','/api/v1/host/technical-report',headers=entetes)
            r = c.getresponse()
            texte = r.read().decode()
            cas(r.status==attendu, f'HTTP {r.status} attendu {attendu}')
            if attendu == 200:
                cas(r.getheader('cache-control')=='no-store', 'sans cache')
                cas(r.getheader('content-type')=='text/plain; charset=utf-8','UTF-8')
                cas(re.fullmatch(r'attachment; filename="rapport-technique-hub-\d{8}-\d{4}\.txt"',
                                 r.getheader('content-disposition','')), 'nom UTC')
                valider(texte)
            return texte
        finally:
            c.close()

    try:
        cas(h.attendre(), 'démarrage')
        admin = login(h.port,'admin',secret,'127.0.0.1')[1]['token']
        lire(None,401)
        vide = lire(admin)
        cas('[NON MESURÉ] machine' in vide and 'illisible' not in vide, 'sans agent')
        programme = dite(vide)
        cas(re.fullmatch(r'\d+\.\d+\.\d+', programme), 'version du programme sans relevé de la machine')
        for etiquette, releve, machine, attendue, quoi in [
                (f'v{programme}-rc.1', 300, 0, programme+'-rc.1', 'une version candidate installée est dite'),
                (f'v{programme}-rc.1', 4000, 0, programme, "un relevé de plus d'une heure ne compte pas"),
                (f'v{programme}-rc.1', 300, 700, programme, 'sans nouvelles de la machine, le numéro du programme'),
                (f'v{programme}', 300, 0, programme, 'une version définitive ne change rien'),
                ('v99.0.0-rc.1', 300, 0, programme, "l'étiquette d'une autre version ne compte pas"),
                (None, 300, 0, programme, 'sans étiquette, rien ne change')]:
            lu = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time()-releve))
            q("UPDATE host_state SET updates='"
              + json.dumps({'hub_releases': {'v': 1, 'tried_at': lu, 'installed_tag': etiquette}})+"';"
              f"DELETE FROM host_metrics; INSERT INTO host_metrics(at,data) VALUES (now()-interval '{machine} seconds','{{}}')")
            cas(dite(lire(admin)) == attendue, quoi)
        q("UPDATE host_state SET updates='{}'; DELETE FROM host_metrics")
        for role in ['viewer','operator','owner']:
            nom = 'rt-'+role
            mdp = secrets.token_hex(18)
            rep = requete(h.port,'POST','/api/v1/users',{'username':nom,'password':mdp,'role':role},jeton=admin)
            cas(rep[0]==200,'compte '+role)
            jeton = login(h.port,nom,mdp,'127.0.0.1')[1]['token']
            lire(jeton,403)
        etat,agent=requete(h.port,'POST','/api/v1/agents',{'name':'essai-rapport'},jeton=admin)
        cas(etat==200,'compte agent')
        lire(agent['token'],403)
        semer(q)
        tables = ['host_metrics','host_state','stream_qc','bases','sessions','service_probes',
                  'service_probe_results','alerts','error_reports','alert_deliveries','moderation_log',
                  'rinex_jobs','ppk_jobs','settings']
        compte = "SELECT "+','.join('(SELECT count(*) FROM '+x+')' for x in tables)
        avant = q(compte)
        t = time.monotonic()
        rapport = lire(admin)
        print(f'Relevés fabriqués, durée {time.monotonic()-t:.3f} s')
        cas(avant==q(compte), 'mêmes nombres de lignes')
        cas('illisible' not in rapport, 'toutes les lectures ont réussi')
        cas('[À SURVEILLER] mémoire' in rapport and rapport.count('hausse Mo')==1,'pente et cache')
        # Un changement de démarrage toutes les 12 h, sans incrément du compteur.
        cas('[RIEN VU] redémarrages' in rapport and
            'automatiques : au moins 0 / manuelles ou mises à jour : au moins 14\n' in rapport,
            'quatorze relances voulues en sept jours')
        cas('[RIEN VU] reconnexions' in rapport and ' / 1 / 0\n' in rapport,'déduplication')
        cas('400 / 400 (8 et 48 tranches)' in rapport,'heures résumées')
        for marque in ['ZXQHV','introuvable']:
            try:
                valider(rapport.replace('FIN DU RAPPORT',marque+'\nFIN DU RAPPORT'))
            except AssertionError:
                cas(True,'contre-épreuve '+marque)
            else:
                raise AssertionError('contre-épreuve ignorée')
        avant7, encours = rapport.split("alertes encore ouvertes\n")
        cas("Diffusion interrompue / 1" in encours and "Diffusion interrompue" not in avant7 and
            "Occupation du disque" not in encours and "caster:down" not in rapport, "alerte ouverte depuis huit jours")
        seuil = "Occupation des fichiers du caster à 80 % ou plus / 1"
        refus = "Synchronisation des fichiers du caster en échec / 1"
        cas(seuil in avant7 and seuil not in encours and refus in avant7 and refus in encours and
            "caster:taille_fichiers" not in rapport and "caster:lot_incomplet" not in rapport,
            "taille des fichiers et publication refusée distinguées sans afficher les clés")
        q("UPDATE sessions SET started_at=now()-interval '8 days' WHERE kind='source'")
        stable = lire(admin)
        cas("[RIEN VU] reconnexions" in stable and "== Reconnexions ==\naucune\n" in stable,
            "aucune reconnexion sur sept jours")
        # Mesures saines pour isoler l'effet des lectures incomplètes.
        q("UPDATE host_state SET inventory=inventory-'backup'")
        for table,signe,detail in [('rinex_jobs','files','RINEX : illisible'), ('alerts','tâches','contrôle qualité, dernier résultat il y a : illisible')]:
            with concurrent.futures.ThreadPoolExecutor(1) as pool:
                bloc = pool.submit(q, 'BEGIN; LOCK TABLE '+table+' IN ACCESS EXCLUSIVE MODE; SELECT pg_sleep(4.5); ROLLBACK')
                for _ in range(120):
                    if q("SELECT count(*) FROM pg_locks WHERE relation='"+table+"'::regclass AND granted AND mode='AccessExclusiveLock'")!='0':
                        break
                    time.sleep(.02)
                else:
                    raise AssertionError('verrou non obtenu')
                partiel = lire(admin)
                bloc.result()
                cas(detail in partiel and '[NON MESURÉ] '+signe in partiel, table+' illisible sans faux bilan rassurant')
        q("UPDATE host_metrics SET at=at-interval '25 hours'")
        muet=lire(admin)
        cas('[NON MESURÉ] mémoire' in muet and '[GRAVE] tâches' in muet, 'agent muet')
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            verrou=pool.submit(q,'BEGIN; LOCK TABLE host_metrics IN ACCESS EXCLUSIVE MODE; SELECT pg_sleep(4.5); ROLLBACK')
            def attendre(mode):
                for _ in range(100):
                    if q("SELECT count(*) FROM pg_locks WHERE relation='host_metrics'::regclass AND "+mode)!='0':
                        return
                    time.sleep(.02)
                raise AssertionError('verrou non observé')
            attendre("granted AND mode='AccessExclusiveLock'")
            en_cours=pool.submit(lire,admin)
            attendre("NOT granted")
            lire(admin,409)
            partiel=en_cours.result()
            verrou.result()
            cas('illisible' in partiel and '400 / 400' in partiel, 'lecture indépendante après expiration')
        if "--historique-factice" in sys.argv:
            historique_factice(q, lire, admin)
    finally:
        cas(h.arreter()==0,'arrêt propre')
        cas(not re.search('AddressSanitizer|LeakSanitizer|runtime error:',h.texte()),'assainisseurs')
    print(TOTAL,'contrôles HTTP et SQL, 0 écart')


if __name__=='__main__':
    with tempfile.TemporaryDirectory(prefix='essai-rt-') as d:
        jouer(Path(d))
