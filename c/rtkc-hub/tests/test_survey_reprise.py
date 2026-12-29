# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exécute les requêtes des levés sur la base temporaire du banc."""
import ast
import os
from pathlib import Path
import re
import subprocess


def requete(debut):
    source = (Path(__file__).resolve().parents[1] / "src/ppp_live.c").read_text()
    groupes = re.findall(r'(?:"(?:[^"\\]|\\.)*"\s*)+', source)
    textes = ["".join(ast.literal_eval(s) for s in re.findall(r'"(?:[^"\\]|\\.)*"', g))
              for g in groupes if g.startswith('"' + debut)]
    seule, = textes
    return seule


def parcours(service, ppp, simulation, hubctl):
    """Un vrai tour de mh_live_survey_step sur les fichiers du simulateur."""
    import json
    import random
    import sys
    import tempfile
    import time

    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
    import compare_ginan as cg
    import compare_gnss_ppp_live as cl
    import compare_ssr as css

    os.environ.update(cl.ENV_FIXE, DATABASE_URL=os.environ['MH_PUB_DB_URL'])
    url = css.preparer_bases(None, ['', 'reprise'], True, hubctl)[1]

    def sql(instructions):
        return subprocess.check_output(['psql', '-XAtq', '-v', 'ON_ERROR_STOP=1', url],
                                       input=instructions, text=True).splitlines()

    with tempfile.TemporaryDirectory(prefix='reprise-') as tmp:
        racine = Path(tmp)
        sim = racine / 'gnss-sim'
        sim.symlink_to(Path(simulation).resolve())
        bases = cl.simuler(sim, racine, random.Random(20261224), 1, 600)
        cl.depot(racine, bases)
        present = str(bases[0]['rep'] / 'sim.rtcm').replace("'", "''")
        absent = str(racine / 'absent.rtcm').replace("'", "''")
        # L'annulation intervient après la sélection du travail, au passage en
        # calcul. Le déclencheur ne masque aucune écriture du résultat final.
        sql(f"""
        INSERT INTO abs_surveys(id,mountpoint,starts_at,ends_at,status,file,result,next_try_at,products)
        SELECT n, 'B0', to_timestamp({cl.T0}), to_timestamp({cl.T0 + 599}), etat, fichier, res, now(), type_produit
        FROM (VALUES (1,'computing','{present}',NULL::jsonb,NULL),
                     (2,'computing','{absent}',NULL,NULL),
                     (3,'done','{absent}','{{"conserve":true}}'::jsonb,'rapid'),
                     (4,'waiting_products','{present}',NULL,NULL))
             AS jobs(n,etat,fichier,res,type_produit);
        CREATE FUNCTION annuler_leve() RETURNS trigger LANGUAGE plpgsql AS $$
        BEGIN
            UPDATE abs_surveys SET status='cancelled', detail='arrêt demandé' WHERE id=NEW.id;
            RETURN NULL;
        END $$;
        CREATE TRIGGER arret AFTER UPDATE OF status ON abs_surveys FOR EACH ROW
        WHEN (NEW.id=4 AND NEW.status='computing') EXECUTE FUNCTION annuler_leve();
        """)

        def tour(programme=ppp):
            prog = cg.Prog([str(Path(service).resolve()), 'oracle'])
            try:
                env = {'DATABASE_URL': url, 'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': '1',
                       'SURVEY_DIR': tmp, 'SURVEY_DOWNLOAD': '0'}
                debut = {'env': env, 'exe': str(Path(programme).resolve())}
                assert prog.ask('live_debut ' + cg.hx(json.dumps(debut))) == 'ok'
                ops = {'ops': [{'op': 'leve'}]}
                assert prog.ask('live_phase ' + cg.hx(json.dumps(ops))) == 'ok ' + cg.hx('ok')
                assert prog.ask('live_fin -') == 'ok'
            finally:
                assert prog.close() == 0

        tour()
        etats = sql("""SELECT status, coalesce(detail,''), result IS NOT NULL, next_try_at IS NULL,
                       computed_at IS NOT NULL FROM abs_surveys ORDER BY id""")
        print(etats)
        assert etats == ['done||t|t|t', 'failed|enregistrement introuvable|f|t|f',
                         'done|enregistrement introuvable|t|t|f', 'cancelled|arrêt demandé|f|f|f']
        assert sql("SELECT result = '{\"conserve\":true}'::jsonb FROM abs_surveys WHERE id=3") == ['t']
        # Le levé calculé porte le pas de ses mesures : Vigie affiche alors la durée du hub telle quelle.
        assert sql("SELECT (result->>'step_s')::float = 30 AND result ? 'hours' FROM abs_surveys WHERE id=1") == ['t']
        # Champs qui jugent la position retenue, enregistrés avec le levé (docs/hub-c/adoption-leve.md).
        controles = sql("SELECT jsonb_array_length(result->'check_retained_enu'), jsonb_array_length(result->'check_retained_minus_last_enu'),"
                        " result->'mesures_n' FROM abs_surveys WHERE id=1")
        print(controles)
        deux, n = controles[0].rsplit('|', 1)
        n = json.loads(n)
        assert deux == '3|3'
        # Ce que juge la règle N : dix minutes de flux RTCM, sans antenne déclarée ni annoncée, moitiés comprises.
        assert n['part_4gal'] == 1 and n['part_5gps'] == 1 and abs(n['duree_h'] - 1 / 6) < 0.02 and n['trou_h'] == 0
        assert n['antenne'] == '' and n['antenne_dans_table'] is False and n['changement'] is False and n['antenne_confirmee'] is True
        assert n['voisine'] == n['autonome_plan_m'] == 'sans_objet' and n['moities_haut_m'] is not None
        # Même contrôle d'occupation et même insertion que la route de création.
        source = (Path(__file__).resolve().parents[1] / "src/sql_rust.h").read_text()
        def macro(nom):
            bloc = source.split("#define SQL_SURVEY_" + nom + " ", 1)[1].split("\n\n", 1)[0]
            return "".join(ast.literal_eval(s) for s in re.findall(r'"(?:[^"\\]|\\.)*"', bloc))
        assert sql(f"""
        BEGIN;
        SELECT setval(pg_get_serial_sequence('abs_surveys','id'), (SELECT max(id) FROM abs_surveys));
        PREPARE occupe AS {macro('BUSY')};
        PREPARE nouveau(text,text,double precision,text,double precision) AS {macro('INSERT')};
        EXECUTE occupe('B0');
        EXECUTE nouveau('B0','simulation',600,NULL,NULL);
        EXECUTE occupe('B0');
        SELECT status FROM abs_surveys WHERE id IN (2,5) ORDER BY id;
        ROLLBACK;
        """) == ['4', 'f', '5', 't', 'failed', 'recording']
        # Produits qui ne vont pas jusqu'au levé : il attend des produits entiers et le dit ; un mois après, il échoue.
        horloges = racine / 'products/manuel/COD0OPSFIN_20263040000_01D_30S_CLK.CLK'
        entieres = horloges.read_text()
        horloges.write_text(re.sub(r'(?m)^AS \S+ +2026 10 31 (?!09 00).*\n', '', entieres))
        sql(f"""INSERT INTO abs_surveys(id,mountpoint,starts_at,ends_at,status,file,next_try_at)
                VALUES (10,'B0',to_timestamp({cl.T0}),to_timestamp({cl.T0 + 599}),'waiting_products','{present}',now())""")
        tour()
        # Horloge de la machine d'essai : plus ou moins d'un mois après le jour simulé.
        vieux = time.time() - cl.T0 > 30 * 86400
        etat = sql("SELECT status, detail, coalesce(next_try_at > now(), false) FROM abs_surveys WHERE id=10")
        print(etat)
        quoi = 'horloges du jour 2026-304 absentes au début du levé'
        assert etat == ([f'failed|produits incomplets : {quoi}|f'] if vieux
                        else [f'waiting_products|produits incomplets, attente de produits entiers : {quoi}|t'])
        horloges.write_text(entieres)
        # Panne passagère de l'étape « mesures » : reprise plus tard, trois fois, sans perdre le compte ; puis échec. Panne finie
        # à la deuxième reprise : le levé est calculé.
        panne = racine / 'panne.sh'
        panne.write_text('#!/bin/sh\nif [ "$1" = mesures ]; then echo "Error: No space left on device" >&2; exit 1; fi\n'
                         f'exec "{Path(ppp).resolve()}" "$@"\n')
        panne.chmod(0o755)
        for n, tours in ((20, 'ppppp'), (21, 'ppb')):
            sql(f"""INSERT INTO abs_surveys(id,mountpoint,starts_at,ends_at,status,file,next_try_at)
                    VALUES ({n},'B0',to_timestamp({cl.T0}),to_timestamp({cl.T0 + 599}),'waiting_products','{present}',now())""")
            vus = []
            for x in tours:
                tour(panne if x == 'p' else ppp)
                vus += sql(f"SELECT status, coalesce(round(extract(epoch FROM next_try_at - now()) / 60)::text, ''), coalesce(detail, '') FROM abs_surveys WHERE id={n}")
                sql(f"UPDATE abs_surveys SET next_try_at = now() WHERE id={n} AND next_try_at IS NOT NULL")
            print(vus)
            fin = ' : calcul des mesures en échec : Error: No space left on device'
            attendu = [f'waiting_products|{m}|calcul en échec, essai n° {k} dans {m} min{fin}' for k, m in ((2, 5), (3, 30), (4, 120))]
            if n == 20:
                assert vus == attendu + ['failed||' + fin[3:]] * 2, vus
            else:
                assert vus == attendu[:2] + ['done||'], vus
        print('Reprise vérifiée avec le service, le calcul PPP et les produits simulés.')


def main():
    selection = requete("SELECT id, mountpoint, starts_at, ends_at, status, file")
    echec = requete("UPDATE abs_surveys SET status = CASE")
    changement = requete("UPDATE abs_surveys SET status = $2")
    succes = requete("UPDATE abs_surveys SET status = 'done'")
    sql = f"""
    BEGIN;
    CREATE TEMP TABLE abs_surveys (id bigint, mountpoint text, starts_at timestamptz, ends_at timestamptz,
      status text, file text, antenna text, arp_height_m float, products text, next_try_at timestamptz,
      detail text, result text, updated_at timestamptz, product_files text, computed_at timestamptz, epochs int);
    INSERT INTO abs_surveys (id,status,result) VALUES (1,'computing',NULL),(2,'done','rapide'),(3,'cancelled',NULL),(4,'done','gardé');
    SELECT id FROM ({selection}) AS jobs;
    PREPARE erreur AS {echec};
    EXECUTE erreur(1,'fichier absent');
    EXECUTE erreur(2,'recalcul impossible');
    EXECUTE erreur(3,'annulation');
    EXECUTE erreur(4,'enregistrement introuvable');
    PREPARE etat AS {changement};
    EXECUTE etat(3,'computing','en cours');
    PREPARE fin AS {succes};
    EXECUTE fin(3,'final','produits','position',NULL,100);
    SELECT status,detail,result,next_try_at>now() FROM abs_surveys ORDER BY id;
    ROLLBACK;
    """
    sortie = subprocess.check_output(["psql", "-XAtq", "-v", "ON_ERROR_STOP=1", os.environ["MH_PUB_DB_URL"]],
                                     input=sql, text=True).splitlines()
    print(sortie)
    assert sortie == ["1", "failed|fichier absent||", "done|recalcul impossible|rapide|t", "cancelled|||",
                      "done|enregistrement introuvable|gardé|"]


if __name__ == "__main__":
    import sys
    main()
    parcours(*sys.argv[1:])
