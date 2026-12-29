#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Contrats HTTP sur le hub local et une base jetable, avec les seuls appareils simulés du banc."""
import json
import os
import subprocess
import time
import secrets
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI), str(ICI.parent / 'banc')]
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402


def verifier(ok, libelle):
    if not ok:
        raise AssertionError(libelle)
    print('ok   ', libelle)


def parcours(sql, appel, racine, port):
    from concurrent.futures import ThreadPoolExecutor
    fichier = racine / "caster/caster.yaml"
    ligne = "hysteresis_m: 500.0\n"
    fichier.write_text(ligne)
    def lire():
        return appel("GET", "near", 200)
    def put(v, code=200):
        return appel("PUT", "near", code, v)
    assert lire()["state"] == "unknown" and lire()["bases"] is None
    put({"hysteresis_m": 1000}, 409)
    fichier.write_text("# début : bloc NEAR géré par le hub\n" + ligne + "# fin : bloc NEAR géré par le hub\n")
    assert lire()["hysteresis_adjustable"]
    appel("GET", "near", 401, jeton=None)
    for role in ["viewer", "operator", "owner"]:
        mdp = secrets.token_hex(18)
        nom = "essai-" + role
        appel("POST", "users", 200, {"username": nom, "password": mdp, "role": role})
        code, compte = login(port, nom, mdp, "127.0.0.1")
        assert code == 200
        token = compte["token"]
        rep = appel("GET", "near", 403 if role == "owner" else 200, jeton=token)
        if role != "owner":
            assert not rep["editable"]
        appel("PUT", "near", 403, {"enabled": False}, jeton=token)
        appel("POST", "near/settings/preview", 403, {"hysteresis_m": 1000}, jeton=token)
    for v in [0, -1, 750, 1e9]:
        put({"alert_km": v}, 400)
        put({"hysteresis_m": v}, 400)
    put({}, 400)
    appel("PUT","near",400)
    put({"enabled": None}, 400)
    for v in [{"enabled": "true"}, {"autre": 1}]:
        put(v, 400)
    journal = "SELECT count(*) FROM moderation_log WHERE action='near_settings' AND target='NEAR'"
    put({"enabled": True, "alert_km": 50, "hysteresis_m": 500})
    assert sql(journal) == "0"
    sql("INSERT INTO bases(mountpoint,origin,state) VALUES ('TEST1','local','validation'),('TEST2','local','active'),('TEST3','local','active');"
        "INSERT INTO base_near(mountpoint,excluded,excluded_at,reason) VALUES ('TEST2',true,now(),NULL),"
        "('TEST3',true,now(),'mise en service automatique, position à contrôler')")
    for distances, attendu in [([],None), ([3],3), ([3,4],3.5), ([5,3,4],4)]:
        releve = {"state":"ok", "mountpoints":[{"type":"near","name":"NEAR","in_sourcetable":True}],
                  "bases":[{"mountpoint":"TEST1","near_candidate":True},{"mountpoint":"TEST2","near_candidate":False},
                            {"mountpoint":"TEST3","near_candidate":False},
                            {"mountpoint":"INVISIBLE","exclusion":"ssr"}],
                  "rovers":[{"mountpoint":"NEAR","served_by":"base","distance_km":n,"user":"invisible","lat":45}
                            for n in distances] + [{"mountpoint":"NEAR4","served_by":"base","distance_km":9}]}
        sql("INSERT INTO settings (key,value,updated_at) VALUES ('caster:virtual','" + json.dumps(releve) +
            "',now()) ON CONFLICT(key) DO UPDATE SET value=excluded.value,updated_at=now()")
        v = lire()
        assert 'invisible' not in json.dumps(v) and '"lat"' not in json.dumps(v)
        assert v["rovers"] == {"connected":len(distances),"served":len(distances),"median_km":attendu}, v
        b = v["bases"]
        assert b["total"] == 3 == b["offered"] + sum(b["outside"].values())
        assert b["offered_to_validate"] == b["outside"]["removed"] == b["outside"]["pending"] == 1
    sql("UPDATE settings SET updated_at=now()-interval '31 seconds' WHERE key='caster:virtual'")
    assert lire()["cause"] == "stale" and lire()["rovers"] is None
    sql("UPDATE bases SET lat=45,lon=3,last_seen_at=now(),country='FRA' WHERE mountpoint='TEST1'")
    def conseil():
        return appel("GET","rover/advice?lat=45.27&lon=3",200)
    initial = conseil()
    verifier(initial["recommended"]["mountpoint"] == "NEAR" and
             initial["recommended"]["resolves_to"] == "TEST1", "conseil initial par NEAR")
    verifier("out_of_coverage" not in initial["warnings"], "dans le rayon de 50 km")
    with ThreadPoolExecutor(2) as pool:
        a, b = pool.map(put, [{"alert_km": 20}, {"hysteresis_m": 2000}])
    assert a["caster_reloaded"] and b["pending"] and not b["caster_reloaded"]
    assert lire()["alert_km"] == 20 and lire()["hysteresis_m"] == 2000 and sql(journal) == "2"
    assert fichier.read_text().count("hysteresis_m:") == 1 and "2000" in fichier.read_text()
    put({"hysteresis_m":2000})
    assert sql(journal) == "2"
    verifier("out_of_coverage" in conseil()["warnings"], "seuil de 20 km relu sans redémarrage")
    put({"enabled":False})
    verifier(conseil()["recommended"]["mountpoint"] == "TEST1", "point de montage direct sans NEAR")
    assert not lire()["enabled"]
    assert appel("GET", "meta", 200)["rover"]["ntrip"]["near_mountpoint"] is None
    sql("UPDATE settings SET value=value || '{\"alert_km\":30}'::jsonb WHERE key='near:reglages'")
    v = lire()
    verifier(not v["enabled"] and not v["alert_km_saved"] and v["alert_km"] == 50 and v["hysteresis_m"] == 2000,
             "ancienne distance ignorée sans perdre les deux autres réglages")
    verifier(conseil()["recommended"]["mountpoint"] == "TEST1", "même état dans le conseil")
    put({"alert_km":50})
    verifier(lire()['alert_km_saved'] and float(sql("SELECT value->>'alert_km' FROM settings WHERE key='near:reglages'")) == 50,
             "distance affichée enregistrée après correction")
    sql("UPDATE settings SET value=value-'alert_km' WHERE key='near:reglages'")
    put({"alert_km":50})
    verifier(lire()['alert_km_saved'] and float(sql("SELECT value->>'alert_km' FROM settings WHERE key='near:reglages'")) == 50,
             "distance affichée enregistrée si absente")
    put({"enabled":True})
    verifier(conseil()["recommended"]["mountpoint"] == "NEAR", "conseil rétabli")
    assert appel("GET", "meta", 200)["rover"]["ntrip"]["near_mountpoint"] == "NEAR"
    avant = fichier.read_bytes()
    fichier.chmod(0o444)
    fichier.parent.chmod(0o555)
    try:
        reponse = put({"hysteresis_m":5000})
        verifier(reponse["pending"] and not reponse["caster_reloaded"], "fichier non inscriptible")
        verifier(lire()["hysteresis_m"] == 5000 and fichier.read_bytes() == avant, "avance voulue conservée")
        # Même décalage entre la base et le fichier que pendant les deux PUT,
        # cette fois déterministe. Seule l'avance dépend du fichier du caster.
        distance = put({"alert_km":20})
        verifier(distance["alert_km"] == 20 and distance["pending"] and distance["caster_reloaded"]
                 and not distance.get("caster_error"), "distance appliquée malgré l'avance en attente")
        avance = put({"hysteresis_m":5000})
        verifier(avance["pending"] and not avance["caster_reloaded"] and avance.get("caster_error")
                 and fichier.read_bytes() == avant, "avance toujours en attente et fichier intact")
    finally:
        fichier.parent.chmod(0o700)
        fichier.chmod(0o600)
    sql("""UPDATE settings SET value=jsonb_set(value,'{mountpoints,1}',
           '{"type":"near","name":"NEAR4","in_sourcetable":true}'::jsonb),updated_at=now()
           WHERE key='caster:virtual'""")
    autre = secrets.token_hex(18)
    appel("POST", "users", 200, {"username":"essai-apercu","password":autre,"role":"admin"})
    code, compte = login(port, "essai-apercu", autre, "127.0.0.1")
    assert code == 200
    actif = appel("POST","near/settings/preview",200,{"hysteresis_m":500},jeton=compte["token"])
    verifier(actif.get("near4") is True and actif["rovers"]["total"] == 4 and
             actif["rovers"]["unknown"] == 4, "aperçu commun à NEAR et NEAR4, quatre positions inconnues")
    sql("UPDATE settings SET updated_at=now()-interval '31 seconds' WHERE key='caster:virtual'")
    for _ in range(20):
        assert appel("POST","near/settings/preview",200,{"hysteresis_m":500})["rovers"] is None
    appel("POST","near/preview",429,{"mountpoints":["TEST1"],"near_excluded":True})


def collecte(racine):
    """Le même processus de collecte réévalue un unique client fictif, sans l'interrompre."""
    url = os.environ["MH_PUB_DB_URL"]
    db = "essai_near_collecte"
    socle.psql(url, "postgres", "CREATE DATABASE " + db)
    binaire = Path(sys.argv[1]).resolve()
    faux = binaire.parent / "faux-caster"
    dossier = racine / "simulation"
    dossier.mkdir()
    port, ntrip = socle.port_libre(), socle.port_libre()
    net = {"41": {"id":41, "type":"client", "mountpoint":"PROCHE", "distance_km":30,
                  "ip":"192.0.2.10", "user_agent":"NTRIP essai-rover/2.0", "received_bytes":900,
                  "sent_bytes":4100000, "start":time.strftime("%Y-%m-%dT%H:%M:%SZ",time.gmtime())}}
    for nom, donnees in {"net":net, "mem":{"heap":1}, "nodes":{}, "reload.post":{"result":1},
                         "livesources":{"LOCAL":{"livesources":{}}},
                         "virtual":{"mountpoints":[],"rovers":[],"bases":[],"truncated":False}}.items():
        (dossier / nom).write_text(json.dumps(donnees))
    secret = secrets.token_hex(18)
    fc = subprocess.Popen([str(faux),str(port),str(dossier),str(racine/"journal"),str(ntrip)],
                          env={"MAPI_PASSWORD":"mapi-factice","MAPI_USER":"admin"},
                          stdout=subprocess.DEVNULL)
    try:
        h = socle.Hub(binaire,url,db,racine/"hub",{
            "ADMIN_PASSWORD":secret,"MH_POLLER":str(binaire.parent/"mh-poller-san"),
            "CASTER_ADM_PORT":str(port),"CASTER_PORT":str(ntrip)})
        try:
            verifier(h.attendre(), "démarrage avec collecte")
            admin = login(h.port,"admin",secret,"127.0.0.1")[1]["token"]
            session = None
            for km, attendu in [(50, "f"), (20, "t"), (50, "f")]:
                if session is not None:
                    code, _ = requete(h.port,"PUT","/api/v1/near",{"alert_km":km},jeton=admin)
                    verifier(code==200, "seuil écrit sans redémarrage")
                fin = time.monotonic()+25
                while True:
                    ligne = socle.psql(url,db,"SELECT s.id, EXISTS (SELECT 1 FROM rover_flags "
                        "WHERE session_id=s.id AND code='hors_couverture' AND closed_at IS NULL) "
                        "FROM sessions s WHERE caster_id=41 AND ended_at IS NULL AND distance_km=30")
                    if ligne and ligne.split("|")[-1]==attendu:
                        break
                    if time.monotonic()>fin:
                        raise AssertionError(f"session à 30 km, seuil {km}, résultat {ligne!r}")
                    time.sleep(.25)
                identifiant = ligne.split("|")[0]
                verifier(session in (None,identifiant),f"même session à 30 km, seuil {km}, signalement {attendu}")
                session = identifiant
            verifier(socle.psql(url,db,"SELECT count(*) FROM sessions WHERE caster_id=41")=="1",
                     "une seule connexion pendant les changements de distance")
        finally:
            verifier(h.arreter()==0, "arrêt de la collecte")
    finally:
        fc.terminate()
        fc.wait(timeout=10)


def jouer(racine):
    url = os.environ['MH_PUB_DB_URL']
    db = 'essai_near_general'
    socle.psql(url, 'postgres', f'CREATE DATABASE {db}')

    def sql(texte):
        return socle.psql(url, db, texte)

    secret = secrets.token_hex(18)
    h = socle.Hub(Path(sys.argv[1]).resolve(), url, db, racine, {'ADMIN_PASSWORD': secret})
    try:
        verifier(h.attendre(), 'démarrage')
        s, reponse = login(h.port, 'admin', secret, '127.0.0.1')
        verifier(s == 200, 'administration')
        admin = reponse['token']

        def appel(methode, chemin, statut, corps=None, jeton=admin, entetes=None):
            code, rep = requete(h.port, methode, '/api/v1/' + chemin, corps, jeton=jeton, entetes=entetes)
            verifier(code == statut, f'{methode} {chemin} : {code}, attendu {statut}')
            return rep

        parcours(sql, appel, racine, h.port)
        verifier(h.chemin_journal.read_text(errors="replace").count("NEAR : distance non reconnue") == 1,
                 "un seul avertissement pour la distance non reconnue")
    finally:
        code = h.arreter()
        verifier(code == 0, 'arrêt propre')


if __name__ == '__main__':
    # L'essai de fichier en lecture seule doit avoir le même sens sous root.
    if os.geteuid() == 0 and '--droits-ordinaires' not in sys.argv:
        os.execvp('setpriv', ['setpriv', '--bounding-set=-dac_override,-dac_read_search',
                             sys.executable, '-I', *sys.argv, '--droits-ordinaires'])
    with tempfile.TemporaryDirectory(prefix='near_general-') as dossier:
        jouer(Path(dossier))
        collecte(Path(dossier))
