/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "engine.h"
#include <crypt.h>
#define MH_ESSAI_SOURCES
#include "../src/castercfg.c"

static void rendu(unsigned n, const char *compte, const char *mot, unsigned attendus, bool valider)
{
	table_source t = reserver_sources(n);
	calculs_sources = 0;
	for (unsigned i = 0; i < n; i++) {
		char nom[32];
		snprintf(nom, sizeof nom, "TEST%u", i);
		const char *user = i ? "relais" : compte;
		const char *pw = i ? "exemple" : mot;
		mh_buf b;
		mh_buf_init(&b, 0);
		source_ligne(&t, true, nom, user, pw, &b);
		assert(!mh_buf_failed(&b) && b.len == 106);
		if (!i || i == n - 1) {
			mh_buf ref;
			mh_buf_init(&ref, 0);
			mh_auth_secret(true, nom, user, pw, &ref);
			assert(!strcmp(b.data, ref.data));
			struct crypt_data cd = {0};
			assert(!strcmp(crypt_r(pw, b.data, &cd), b.data));
			mh_buf_free(&ref);
		}
		mh_buf_free(&b);
	}
	assert(t.n == n && calculs_sources == attendus);
	if (valider)
		remplacer_sources(&precedente, &t);
	vider_sources(&t);
}

/* Les réponses fabriquées séparent la lecture préparatoire et le vrai rendu. */
static int effectif;
static char *valeur;
static unsigned lectures;
static bool publier_orbites;
static bool cas_reperes;

int mh_near_lire(mh_db *db, double origine, mh_near_reglage *r)
{
	(void)db;
	*r = (mh_near_reglage){.actif = true, .km = origine};
	return 0;
}

bool mh_db_ok(const PGresult *r)
{
	return r && PQresultStatus(r) == PGRES_TUPLES_OK;
}

bool mh_vbs_actif(mh_db *db, const mh_config *cfg)
{
	(void)db;
	(void)cfg;
	return false;
}

PGresult *mh_db_exec_(mh_db *db, const char *sql, int n, const char *const *vals, const int *lens, const unsigned *types)
{
	(void)db;
	(void)vals;
	(void)lens;
	(void)types;
	assert(!n);
	PGresult *r = PQmakeEmptyPGresult(nullptr, PGRES_TUPLES_OK);
	assert(r);
	if (publier_orbites && strstr(sql, "SELECT eph_mountpoint,")) {
		PGresAttDesc a = {.name = "texte", .typid = 25, .typlen = -1};
		PGresAttDesc cols[] = {a, a};
		assert(PQsetResultAttrs(r, 2, cols));
		assert(PQsetvalue(r, 0, 0, "ORB", 3) && PQsetvalue(r, 0, 1, "essai", 5));
		return r;
	}
	if (!strstr(sql, "source_password"))
		return r;
	lectures++;
	bool preparation = strstr(sql, "COALESCE") != nullptr;
	int cols = preparation ? 3 : strstr(sql, "ref_frame") ? 10 : 9;
	PGresAttDesc a[10];
	for (int k = 0; k < cols; k++)
		a[k] = (PGresAttDesc){.name = "texte", .typid = 25, .typlen = -1};
	assert(PQsetResultAttrs(r, cols, a));
	for (int i = 0; i < effectif; i++) {
		char nom[32];
		snprintf(nom, sizeof nom, "LOCAL%03d", i);
		char *v[] = {nom, "Base", "FRA", "D", "0", "0", "", "compte", i ? "exemple" : valeur, nullptr};
		if (cas_reperes) {
			char *reperes[] = {"ETRF2000", "ITRF2020", nullptr, "inconnu", "ITRF2020", "ETRF2000"};
			v[9] = reperes[i];
			if (i == 1)
				v[6] = "STR;LOCAL001;P;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N;;no-near note;annexe";
			if (i == 4)
				v[6] = "STR;LOCAL004;P;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N;;near-frame=ITRF2020 autre";
			if (i == 5)
				v[6] = "STR;LOCAL005;P;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N";
		}
		for (int k = 0; k < cols; k++) {
			char *champ = v[preparation && k ? k + 6 : k];
			assert(PQsetvalue(r, i, k, champ, champ ? (int)strlen(champ) : -1));
		}
	}
	return r;
}

static void verifier_reperes(bool demander)
{
	char chemin[] = "/tmp/hub-reperes-XXXXXX";
	int fd = mkstemp(chemin);
	assert(fd >= 0);
	FILE *f = fdopen(fd, "w");
	assert(f);
	/* Sans demande, ni nom de base, ni commentaire, ni champ voisin ne déclenche la publication. */
	fputs("# STR;N;X;RTCM 3;;2;GPS;D;FRA;45;3;1;0;R;none;B;N;;near-frame=ITRF2020\n"
	      "STR;A;X;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N;;near-frame=ITRF2020\n"
	      "STR;B;X;RTCM 3;;2;GPS;D;FRA;45;3;1;0;R;none;B;N;;;near-frame=ETRF2000\n"
	      "STR;C;X;RTCM 3;;2;GPS;D;FRA;45;3;1;0;R;none;B;N;;xnear-frame=ETRF2000\n", f);
	if (demander)
		fputs("STR;VIRT;X;RTCM 3;;2;GPS;D;FRA;45;3;1;0;R;none;B;N;;note near-frame=ETRF2000 autre\r\n", f);
	assert(!fclose(f));
	mh_config cfg = {.sourcetable_header = chemin, .mapi_user = "exemple", .mapi_password = "exemple"};
	mh_buf st, auth;
	mh_buf_init(&st, 0);
	mh_buf_init(&auth, 0);
	char err[128];
	cas_reperes = true;
	effectif = 6;
	valeur = "exemple";
	assert(!mh_caster_render(nullptr, &cfg, &st, &auth, err, sizeof err));
	cas_reperes = false;
	assert(!unlink(chemin));
	const char *local = strstr(st.data, "STR;LOCAL000;");
	assert(local && strstr(local, "STR;LOCAL004;P;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N;;near-frame=ITRF2020 autre\n"));
	const char *deux = strstr(local, "STR;LOCAL002;");
	assert(deux && strstr(deux, ";none;B;N;;\nSTR;LOCAL003;") && strstr(deux, ";none;B;N;;\nSTR;LOCAL004;"));
	if (demander) {
		assert(strstr(local, ";RtkcHub;none;B;N;;near-frame=ETRF2000\nSTR;LOCAL001;"));
		assert(strstr(local, ";no-near note near-frame=ITRF2020;annexe\nSTR;LOCAL002;"));
		assert(strstr(local, ";R;none;B;N;;near-frame=ETRF2000\n"));
	} else {
		assert(strstr(local, ";RtkcHub;none;B;N;;\nSTR;LOCAL001;"));
		assert(strstr(local, ";no-near note;annexe\nSTR;LOCAL002;"));
		assert(strstr(local, ";R;none;B;N\n"));
	}
	mh_buf_free(&st);
	mh_buf_free(&auth);
}

static void publication(int n, char *avant, char *apres, unsigned calculs)
{
	mh_config cfg = {.caster_hashed_auth = true, .sourcetable_header = "", .mapi_user = "exemple",
			 .mapi_password = "exemple"};
	table_source nouvelle = {0};
	mh_buf st, auth, st_ref, auth_ref;
	mh_buf_init(&st, 0);
	mh_buf_init(&auth, 0);
	mh_buf_init(&st_ref, 0);
	mh_buf_init(&auth_ref, 0);
	char err[128];
	effectif = n;
	valeur = avant;
	calculs_sources = lectures = 0;
	preparer_sources(nullptr, &cfg);
	valeur = apres;
	mh_near_reglage near;
	assert(!render_sources(nullptr, &cfg, &st, &auth, err, sizeof err, &nouvelle, &near));
	assert(lectures == 2 && calculs_sources == calculs && nouvelle.n == (size_t)n);
	assert(!mh_caster_render(nullptr, &cfg, &st_ref, &auth_ref, err, sizeof err));
	assert(!strcmp(st.data, st_ref.data) && !strcmp(auth.data, auth_ref.data));
	remplacer_sources(&precedente, &nouvelle);
	vider_sources(&avance);
	mh_buf_free(&st);
	mh_buf_free(&auth);
	mh_buf_free(&st_ref);
	mh_buf_free(&auth_ref);
}

/* La publication utilise un dossier jetable. Les lectures SQL, le
 * rechargement et les services optionnels restent entièrement locaux. */
static _Thread_local bool transaction_ouverte;
static unsigned instantanes, recharges;
static bool rechargement_indisponible;
static bool echec_suivant, attendre_suivant;
static _Atomic bool lu;

PGconn *mh_db_conn(mh_db *db)
{
	(void)db;
	return nullptr;
}

PGTransactionStatusType PQtransactionStatus(const PGconn *p)
{
	(void)p;
	return transaction_ouverte ? PQTRANS_INTRANS : PQTRANS_IDLE;
}

static void attendre_numero(uint64_t n)
{
	while (atomic_load(&demandes) < n)
		sched_yield();
}

int mh_db_begin(mh_db *db)
{
	(void)db;
	instantanes++;
	if (attendre_suivant) {
		attendre_suivant = false;
		uint64_t prochain = atomic_load(&demandes) + 1;
		atomic_store(&lu, true);
		attendre_numero(prochain);
	}
	if (echec_suivant) {
		echec_suivant = false;
		return -1;
	}
	return 0;
}

int mh_db_commit(mh_db *db)
{
	(void)db;
	return 0;
}

void mh_db_rollback(mh_db *db)
{
	(void)db;
}

int mh_rc_fichiers(mh_db *db, const char *service, mh_buf *st, mh_buf *rauth, char *err, size_t el)
{
	(void)db; (void)service; (void)st; (void)err; (void)el;
	mh_buf_puts(rauth, "exemple");
	return 0;
}

/* Marques de NEAR : posées dans la même lecture que la table (near.h). */
static const char *marque_near = "";
static bool marque_echec;

int mh_near_marquer(mh_db *db, mh_buf *st, char *err, size_t el)
{
	(void)db;
	if (marque_echec) {
		snprintf(err, el, "marques illisibles");
		return -1;
	}
	mh_buf_puts(st, marque_near);
	return 0;
}

int mh_vbs_sync(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	(void)db; (void)cfg; (void)err; (void)el;
	return 0;
}

int mh_vbs_bloc_caster(const char *yaml, size_t n, const char *frag, size_t fn, const char *mp, mh_buf *out)
{
	(void)yaml; (void)n; (void)frag; (void)fn; (void)mp; (void)out;
	abort();
}

int mh_prive_chemin(const mh_config *cfg, const char *nom, char *out, size_t n)
{
	int r = snprintf(out, n, "%s/%s", cfg->caster_config_dir, nom);
	return r >= 0 && (size_t)r < n ? 0 : -1;
}

bool mh_prive_present(const char *p)
{
	return access(p, F_OK) == 0;
}

int mh_mapi_post_err(const mh_config *cfg, const char *what, const char *extra, mh_buf *b, char *err, size_t el)
{
	(void)cfg; (void)extra; (void)err; (void)el;
	assert(!strcmp(what, "reload"));
	recharges++;
	if (rechargement_indisponible)
		return -1;
	mh_buf_puts(b, "{}");
	return 0;
}

static mh_config conf = {.caster_hashed_auth = true, .sourcetable_header = "", .blocklist_base = "",
			 .mapi_user = "exemple", .mapi_password = "exemple"};

typedef struct {
	bool force, ouverte;
	int rc;
} demande;

static void *appeler(void *arg)
{
	char err[256] = "";
	demande *d = arg;
	transaction_ouverte = d->ouverte;
	d->rc = sync_impl(nullptr, &conf, d->force, err, sizeof err);
	return nullptr;
}

static void groupe(bool echec)
{
	demande appels[8] = {0};
	pthread_t th[8];
	uint64_t debut = atomic_load(&demandes);
	unsigned avant = instantanes;
	echec_suivant = echec;
	pthread_mutex_lock(&sync_lock);
	for (int i = 0; i < 8; i++)
		assert(!pthread_create(&th[i], nullptr, appeler, &appels[i]));
	attendre_numero(debut + 8);
	pthread_mutex_unlock(&sync_lock);
	unsigned erreurs = 0;
	for (int i = 0; i < 8; i++) {
		assert(!pthread_join(th[i], nullptr));
		erreurs += appels[i].rc < 0;
	}
	assert(erreurs == (unsigned)echec && instantanes == avant + 1 + erreurs);
}

/* Premier passage du processus. Les fichiers sont prêts, mais la
 * publication doit être retentée tant que le rechargement échoue. */
static void verifier_reprise(void)
{
	char err[256];
	assert(!precedente.n && !avance.n && !instantanes && !recharges);
	effectif = 500;
	valeur = "exemple";
	rechargement_indisponible = true;
	for (unsigned i = 0; i < 3; i++) {
		calculs_sources = 0;
		assert(mh_caster_sync(nullptr, &conf, err, sizeof err) < 0);
		assert(recharges == i + 1 && instantanes == i + 1);
		assert(calculs_sources == (i ? 0u : 500u));
		assert(!couvert_cfg && mh_caster_pending(&conf));
	}
	rechargement_indisponible = false;
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == 1);
	assert(!calculs_sources && !mh_caster_pending(&conf));
	/* Le calcul préparatoire reste utile si la lecture suivante échoue. */
	valeur = "remplacement";
	echec_suivant = true;
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) < 0 && calculs_sources == 1);
	calculs_sources = 0;
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == 1 && !calculs_sources);
}

static void verifier_publication(void)
{
	char rep[] = "/tmp/hub-sources-XXXXXX";
	conf.caster_config_dir = mkdtemp(rep);
	assert(conf.caster_config_dir);
	verifier_reprise();
	unsigned compteur = recharges;
	effectif = 1;
	valeur = "exemple";
	alarm(30);
	groupe(false);
	assert(recharges == compteur + 1);
	groupe(true);
	assert(recharges == compteur + 1);
	pthread_t th[2];
	demande tardif[2] = {0};
	unsigned avant = instantanes;
	attendre_suivant = true;
	assert(!pthread_create(&th[0], nullptr, appeler, &tardif[0]));
	while (!atomic_load(&lu))
		sched_yield();
	assert(!pthread_create(&th[1], nullptr, appeler, &tardif[1]));
	for (int i = 0; i < 2; i++)
		assert(!pthread_join(th[i], nullptr) && tardif[i].rc == 0);
	assert(instantanes == avant + 2);

	char err[256], chemin[512];
	couvert = atomic_load(&demandes) + 2;
	transaction_ouverte = true;
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) < 0);
	transaction_ouverte = false;
	assert(mh_caster_sync_forced(nullptr, &conf, err, sizeof err) == 1 && recharges == compteur + 2);
	assert(!mh_prive_chemin(&conf, "source.auth", chemin, sizeof chemin));
	struct stat st;
	assert(!stat(chemin, &st) && (st.st_mode & 0777) == 0640);
	size_t n, m;
	char *original = read_text(chemin, &n);
	assert(original && strstr(original, "LOCAL000:compte:$6$"));
	FILE *f = fopen(chemin, "w");
	assert(f && fputs("ancien", f) >= 0 && !fclose(f));
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == 1);
	char *corrige = read_text(chemin, &m);
	assert(corrige && m == n && !memcmp(original, corrige, n));
	free(original);
	free(corrige);
	/* Une base retirée de NEAR est publiée, sources inchangées ; marques illisibles : rien d'écrit. */
	calculs_sources = 0;
	compteur = recharges;
	marque_near = "essai-no-near\r\n";
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == 1 && recharges == compteur + 1 && !calculs_sources);
	marque_near = "";
	marque_echec = true;
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) < 0 && recharges == compteur + 1);
	assert(!mh_prive_chemin(&conf, "sourcetable.dat", chemin, sizeof chemin));
	corrige = read_text(chemin, &m);
	assert(corrige && strstr(corrige, "essai-no-near"));
	free(corrige);
	marque_echec = false;
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == 1 && recharges == compteur + 2);
	effectif = 0;
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == 1);
	corrige = read_text(chemin, &m);
	assert(corrige && !strstr(corrige, "LOCAL000"));
	free(corrige);
	const char *fichiers[] = {"sync.lock", "source.auth", "rover.auth", "blocklist", "sourcetable.dat"};
	for (size_t i = 0; i < sizeof fichiers / sizeof *fichiers; i++) {
		assert(!mh_prive_chemin(&conf, fichiers[i], chemin, sizeof chemin));
		assert(!unlink(chemin));
	}
	assert(!rmdir(rep));
	alarm(0);
}

static void categorie(const char *types, const char *attendu)
{
	char ligne[180];
	int n = snprintf(ligne, sizeof ligne, "STR;M;M;RTCM 3.3;%s;2;GPS;N;FRA;45;2;0;0;G;none;N;N;;", types);
	mh_strline s;
	assert(n > 0 && (size_t)n < sizeof ligne && mh_srctab_parse_str_line(ligne, (size_t)n, &s));
	if (strcmp(mh_str_category(&s), attendu))
		fprintf(stderr, "%s classé %s au lieu de %s\n", types, mh_str_category(&s), attendu);
	assert(!strcmp(mh_str_category(&s), attendu));
}

int main(void)
{
	verifier_reperes(false);
	verifier_reperes(true);
	assert(!corrections_ssr("{\"1005\":1,\"1033\":1}"));
	assert(!corrections_ssr("{\"4072\":2}"));
	assert(corrections_ssr("{\"1006\":1,\"1057\":2,\"1078\":2}"));
	assert(!corrections_ssr("{\"1057\":2,\"1074\":1}"));
	assert(!corrections_ssr("{\"1009\":1,\"4076\":1}"));
	for (unsigned t = 0; t < 4096; t++) {
		bool legacy = (t >= 1001 && t <= 1004) || (t >= 1009 && t <= 1012);
		bool msm = t / 10 >= 107 && t / 10 <= 113 && t % 10 >= 1 && t % 10 <= 7;
		assert(gc_type_observation(t) == (legacy || msm));
	}
	categorie("1005(10),1006,1007,1008,1033,1230", "autre");
	categorie("1005,1019", "eph");
	categorie("1078,1080,1109,1130", "autre");
	categorie("1005,1004(1)", "obs");
	categorie("1008,1012", "obs");
	categorie("1005,1071,1137", "obs");
	categorie("1006,1057", "ssr");
	categorie("", "obs"); /* absence de contenu déclaré, compatibilité */

	mh_config cfg = {.sourcetable_header = "", .mapi_user = "exemple", .mapi_password = "exemple"};
	mh_buf st, auth;
	mh_buf_init(&st, 0);
	mh_buf_init(&auth, 0);
	char err[128];
	publier_orbites = true;
	effectif = 1;
	valeur = "exemple";
	assert(!mh_caster_render(nullptr, &cfg, &st, &auth, err, sizeof err));
	assert(strstr(st.data, "STR;LOCAL000;") && strstr(auth.data, "ORB:hub:"));
	const char *orbites = strstr(st.data, "STR;ORB;");
	assert(orbites && strstr(orbites, ";none;B;N;;no-near\n"));
	assert(strstr(st.data, "no-near") > orbites);
	publier_orbites = false;
	mh_buf_free(&st);
	mh_buf_free(&auth);
	verifier_publication();
	publication(200, "a", "a", 200);
	publication(200, "a", "a", 0);
	publication(201, "a", "a", 1);
	publication(201, "a", "b", 1);
	publication(201, "a", "a", 1);
	publication(0, "a", "a", 0);
	assert(!precedente.n);
	rendu(200, "a", "exemple", 200, true);
	rendu(200, "a", "exemple", 0, true);
	rendu(201, "a", "exemple", 1, true);
	rendu(201, "a", "autre", 1, true);
	rendu(201, "a", "exemple", 1, true);
	rendu(201, "b", "exemple", 1, true);
	rendu(200, "b", "exemple", 0, true);
	rendu(201, "b", "exemple", 1, false);
	assert(precedente.n == 200);
	/* Un échec ne conserve aucune nouvelle entrée. */
	for (int i = 0; i < 1000; i++) {
		char val[24];
		snprintf(val, sizeof val, "essai%d", i);
		table_source t = reserver_sources(1);
		mh_buf b;
		mh_buf_init(&b, 0);
		source_ligne(&t, true, "TEST0", "b", val, &b);
		assert(t.n == 1 && precedente.n == 200);
		vider_sources(&t);
		mh_buf_free(&b);
	}
	rendu(200, "b", "exemple", 0, true);
	table_source t = reserver_sources(2);
	mh_buf b;
	mh_buf_init(&b, 0);
	source_ligne(&t, false, "TEST0", "b", "x:y", &b);
	source_ligne(&t, true, "TEST0", "b", "$6$deja", &b);
	assert(!strcmp(b.data, "x y$6$deja") && t.n == 0);
	mh_buf_free(&b);
	mh_buf_init(&b, 0);
	source_ligne(&t, true, "TEST0", "b", "x:y", &b);
	remplacer_sources(&avance, &t);
	mh_buf_free(&b);
	rendu(1, "b", "x y", 0, true);
	vider_sources(&avance);
	vider_sources(&precedente);
	mh_config ici = {0}, autre = {0};
	couvert_cfg = &ici;
	couvert = 8;
	assert(partage_possible(&ici, 8, false));
	assert(!partage_possible(&ici, 9, false));
	assert(!partage_possible(&autre, 7, false));
	assert(!partage_possible(&ici, 7, true));
	couvert_cfg = nullptr;
	assert(!partage_possible(&ici, 7, false));
	puts("Sources : réutilisation, ordre, changements, échecs et compatibilité vérifiés");
	return 0;
}
