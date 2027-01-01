/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* L'agent et le caster sont simulés. Le cycle de la minute et les alertes
 * emploient le schéma du hub dans la base jetable créée pour cet essai. */
#include "poller.h"
#include "castercfg.h"
#include <sys/stat.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int __wrap_mh_caster_sync(mh_db *db, const mh_config *cfg, char *err, size_t taille);
const char *__wrap_mh_caster_refuses(void);

static int synchro;
static const char *refuses = "";

int __wrap_mh_caster_sync(mh_db *db, const mh_config *cfg, char *err, size_t taille)
{
	(void)db;
	(void)cfg;
	snprintf(err, taille, "essai");
	return synchro;
}

const char *__wrap_mh_caster_refuses(void)
{
	return refuses;
}

/* Fichier refusé par le caster : une seule alerte tant qu'il ne l'a pas relu ; un caster injoignable
 * ne l'ouvre ni ne la ferme. */
static void refus(mh_poller *p, int rc, const char *nom, const char *attendu)
{
	synchro = rc;
	refuses = nom;
	mh_poll_minute(p);
	mh_db *db = mh_db_acquire(p->pool, 1000);
	assert(db);
	PGresult *r = mh_q(db, "SELECT count(*) FILTER (WHERE resolved_at IS NULL) || '/' || count(*) || ' ' ||"
			   " coalesce(max(level || ' ' || (message LIKE '%sourcetable.dat%')), '')"
			   " FROM alerts WHERE key='caster:fichier_refuse'", 0, nullptr, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	fprintf(stderr, "Fichier du caster (%d, « %s ») : %s\n", rc, nom, PQgetvalue(r, 0, 0));
	assert(!strcmp(PQgetvalue(r, 0, 0), attendu));
	PQclear(r);
	mh_db_release(p->pool, db);
}

static void passage(mh_poller *p, const char *nom, int ouvertes, int total)
{
	mh_poll_minute(p);
	mh_db *db = mh_db_acquire(p->pool, 1000);
	assert(db);
	PGresult *r = mh_q(db, "SELECT count(*) FILTER (WHERE resolved_at IS NULL),count(*) "
			   "FROM alerts WHERE key='host:agent'", 0, nullptr, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	fprintf(stderr, "%s : %s ouverte(s), %s au total\n", nom, PQgetvalue(r, 0, 0), PQgetvalue(r, 0, 1));
	assert(mh_db_i64(r, 0, 0) == ouvertes && mh_db_i64(r, 0, 1) == total);
	PQclear(r);
	mh_db_release(p->pool, db);
}

static void releve(mh_poller *p, bool inventaire, bool ancien)
{
	mh_db *db = mh_db_acquire(p->pool, 1000);
	assert(db);
	const char *v[] = {inventaire ? "{\"cpus\":4}" : "{}", ancien ? "601" : "0"};
	PGresult *r = mh_q(db, "UPDATE host_state SET inventory=$1::jsonb,"
			   "updated_at=now()-make_interval(secs=>$2::float8) WHERE id=1 RETURNING id",
			   2, v, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	PQclear(r);
	mh_db_release(p->pool, db);
}

/* La minute utilise le contrôle de production sur un lot réellement écrit dans le dossier
 * temporaire. Pas de gonflement de la base ni de création de milliers de comptes. */
static void verifier_alarme(mh_poller *p, const char *attendue)
{
	mh_poll_minute(p);
	mh_db *db = mh_db_acquire(p->pool, 1000);
	assert(db);
	PGresult *r = mh_q(db, "SELECT coalesce(string_agg(key || ' ' || level, ',' ORDER BY key), '')"
			   " FROM alerts WHERE key IN ('caster:taille_fichiers','caster:lot_incomplet')"
			   " AND resolved_at IS NULL", 0, nullptr, nullptr);
	assert(mh_db_ok(r) && PQntuples(r) == 1);
	fprintf(stderr, "Volume des fichiers du caster, alerte ouverte « %s »\n", PQgetvalue(r, 0, 0));
	assert(!strcmp(PQgetvalue(r, 0, 0), attendue));
	PQclear(r);
	mh_db_release(p->pool, db);
}

static void volumes(mh_poller *p)
{
	const size_t max = 16 * 1024 * 1024, seuil = max - max / 5;
	mh_config cfg = {.caster_config_dir = "essai-volume"};
	assert(mkdir(cfg.caster_config_dir, 0700) == 0);
	mh_buf petit = {.data = "abc", .len = 3}, autre = {.data = "xyz", .len = 3};
	mh_buf b;
	mh_buf_init(&b, max + 1);
	assert(mh_buf_reserve(&b, max + 1) == 0);
	memset(b.data, '.', max + 1);
	char err[600];
	b.len = seuil - 1;
	assert(mh_caster_publier_lot(&cfg, &petit, &b, &petit, &petit, err, sizeof err) == 1);
	assert(mh_caster_dernier_volume()->mesure && !*mh_caster_dernier_volume()->texte);
	verifier_alarme(p, "");
	b.len = seuil;
	assert(mh_caster_publier_lot(&cfg, &petit, &b, &petit, &petit, err, sizeof err) == 1);
	assert(strstr(mh_caster_dernier_volume()->texte, "source.auth"));
	verifier_alarme(p, "caster:taille_fichiers warning");
	b.len = max;
	assert(mh_caster_publier_lot(&cfg, &petit, &b, &petit, &petit, err, sizeof err) == 1);
	assert(!mh_caster_dernier_volume()->refus);
	struct stat avant, apres;
	assert(stat("essai-volume/source.auth", &avant) == 0 && (size_t)avant.st_size == max);
	for (size_t k = 0; k < 4; k++) {
		const mh_buf *fichiers[] = {&autre, &autre, &autre, &autre};
		const char *noms[] = {"sourcetable.dat", "source.auth", "blocklist", "rover.auth"};
		fichiers[k] = &b;
		b.len = (k == 0 ? max / 2 : max) + 1;
		assert(mh_caster_publier_lot(&cfg, fichiers[0], fichiers[1], fichiers[2], fichiers[3],
					     err, sizeof err) < 0);
		assert(mh_caster_dernier_volume()->refus && strstr(err, noms[k]));
		assert(stat("essai-volume/source.auth", &apres) == 0 && avant.st_ino == apres.st_ino);
		for (size_t i = 0; i < 4; i++) {
			if (i == 1)
				continue;
			char chemin[80], lu[4] = {};
			snprintf(chemin, sizeof chemin, "essai-volume/%s", noms[i]);
			FILE *f = fopen(chemin, "rb");
			assert(f && fread(lu, 1, sizeof lu, f) == 3 && !strcmp(lu, "abc"));
			assert(fclose(f) == 0);
		}
	}
	mh_buf coupe = {.failed = true};
	assert(mh_caster_publier_lot(&cfg, &autre, &autre, &coupe, &autre, err, sizeof err) < 0);
	assert(strstr(err, "blocklist") && strstr(err, "incomplet"));
	assert(stat("essai-volume/source.auth", &apres) == 0 && avant.st_ino == apres.st_ino);
	synchro = -1;
	verifier_alarme(p, "caster:lot_incomplet critical");
	verifier_alarme(p, "caster:lot_incomplet critical");
	b.len = seuil;
	assert(mh_caster_publier_lot(&cfg, &autre, &b, &petit, &petit, err, sizeof err) == 1);
	synchro = 1;
	verifier_alarme(p, "caster:taille_fichiers warning");
	assert(mh_caster_publier_lot(&cfg, &autre, &petit, &petit, &petit, err, sizeof err) == 1);
	verifier_alarme(p, "");
	mh_buf_free(&b);
}

int main(void)
{
	char *url = getenv("MH_ESSAI_MINUTE_URL");
	assert(url && *url);
	mh_db_pool *pool = mh_db_pool_open(url, 1);
	assert(pool);
	/* Le passage de surveillance ouvre sa propre connexion. Le diriger lui aussi
	 * exclusivement vers la grappe jetable de cet essai. */
	mh_config cfg = {.silent_after_s = 60, .database_url = url};
	mh_poller p;
	mh_poller_init(&p, &cfg, pool);
	releve(&p, true, true);
	p.horloge_hote = true;
	p.debut_hote_ms = -601000;
	passage(&p, "Agent absent", 0, 0);
	cfg.host_agent_token = "essai";
	p.horloge_hote = false;
	releve(&p, false, true);
	passage(&p, "Inventaire vide au démarrage", 0, 0);
	p.horloge_hote = false;
	releve(&p, true, true);
	passage(&p, "Démarrage", 0, 0);
	p.debut_hote_ms -= 601000;
	for (int i = 0; i < 3; ++i)
		passage(&p, "Silence", 1, 1);
	releve(&p, true, false);
	passage(&p, "Retour", 0, 1);
	releve(&p, true, true);
	passage(&p, "Nouveau silence", 1, 2);
	releve(&p, true, false);
	passage(&p, "Nouveau retour", 0, 2);
	releve(&p, false, true);
	passage(&p, "Rien reçu depuis plus de 10 min", 1, 3);
	refus(&p, -1, "", "0/0 ");
	refus(&p, -1, "table des bases (sourcetable.dat)", "1/1 critical true");
	refus(&p, -1, "table des bases (sourcetable.dat)", "1/1 critical true");
	refus(&p, -1, "", "1/1 critical true");
	refus(&p, 1, "", "0/1 critical true");
	refus(&p, 0, "", "0/1 critical true");
	volumes(&p);
	mh_poller_free(&p);
	mh_db_pool_close(pool);
	return 0;
}
