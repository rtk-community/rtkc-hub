/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "engine.h"
#include <crypt.h>
#include <math.h>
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
static const char *periode_ssr;
/* Fiche de chaque base fabriquée, et motif du seul blocage quand il y en a un. */
static char *fiche[] = {"Base", "FRA", "D", "0", "0", ""};
static const char *blocage;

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

bool mh_db_bool(const PGresult *r, int row, int col)
{
	assert(col == 9 && PQnfields(r) == 11);
	return !strcmp(PQgetvalue(r, row, col), "t");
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
	if (periode_ssr && strstr(sql, "SELECT output_mountpoint,")) {
		PGresAttDesc a = {.name = "texte", .typid = 25, .typlen = -1};
		PGresAttDesc cols[] = {a, a, a};
		assert(PQsetResultAttrs(r, 3, cols));
		assert(PQsetvalue(r, 0, 0, "SSRTEST", 7) && PQsetvalue(r, 0, 1, "essai", 5));
		assert(PQsetvalue(r, 0, 2, (char *)periode_ssr, (int)strlen(periode_ssr)));
		return r;
	}
	if (publier_orbites && strstr(sql, "SELECT eph_mountpoint,")) {
		PGresAttDesc a = {.name = "texte", .typid = 25, .typlen = -1};
		PGresAttDesc cols[] = {a, a};
		assert(PQsetResultAttrs(r, 2, cols));
		assert(PQsetvalue(r, 0, 0, "ORB", 3) && PQsetvalue(r, 0, 1, "essai", 5));
		return r;
	}
	if (blocage && strstr(sql, "FROM ip_blocks")) {
		PGresAttDesc a = {.name = "texte", .typid = 25, .typlen = -1};
		PGresAttDesc cols[] = {a, a, a, a};
		const char *v[] = {"7", "192.0.2.7", "0", blocage};
		assert(PQsetResultAttrs(r, 4, cols));
		for (int k = 0; k < 4; k++)
			assert(PQsetvalue(r, 0, k, (char *)v[k], (int)strlen(v[k])));
		return r;
	}
	if (!strstr(sql, "source_password"))
		return r;
	lectures++;
	bool preparation = strstr(sql, "COALESCE") != nullptr;
	int cols = preparation ? 3 : 11;
	PGresAttDesc a[11];
	for (int k = 0; k < cols; k++)
		a[k] = (PGresAttDesc){.name = "texte", .typid = 25, .typlen = -1};
	assert(PQsetResultAttrs(r, cols, a));
	for (int i = 0; i < effectif; i++) {
		char nom[32];
		snprintf(nom, sizeof nom, "LOCAL%03d", i);
		char *v[] = {nom, fiche[0], fiche[1], fiche[2], fiche[3], fiche[4], fiche[5], "compte", i ? "exemple" : valeur, i == 1 ? "t" : "f", "ITRF2020"};
		if (cas_reperes) {
			/* La base 1 est en attente : sa ligne de remplacement ne porte pas de repère. */
			char *reperes[] = {"ETRF2000", "ITRF2020", "", "inconnu", "ITRF2020", "ETRF2000"};
			v[10] = reperes[i];
			if (i == 3)
				v[6] = "STR;LOCAL003;P;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N;;no-near note;annexe";
			if (i == 4)
				v[6] = "STR;LOCAL004;P;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N;;near-frame=ITRF2020 autre";
			if (i == 5)
				v[6] = "STR;LOCAL005;P;RTCM 3;;2;GPS;D;FRA;45;3;0;0;R;none;B;N";
		}
		for (int k = 0; k < cols; k++) {
			char *champ = v[preparation && k ? k + 6 : k];
			assert(PQsetvalue(r, i, k, champ, (int)strlen(champ)));
		}
	}
	return r;
}

int64_t mh_db_i64(const PGresult *r, int row, int col)
{
	return strtoll(PQgetvalue(r, row, col), nullptr, 10);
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
	assert(local);
	const char *ligne[6];
	static char copie[6][256];
	for (int i = 0; i < 6; i++) {
		char nom[32];
		snprintf(nom, sizeof nom, "STR;LOCAL%03d;", i);
		const char *a = strstr(local, nom);
		assert(a);
		size_t n = strcspn(a, "\n");
		assert(n < sizeof copie[i]);
		memcpy(copie[i], a, n);
		copie[i][n] = 0;
		ligne[i] = copie[i];
	}
	/* Repère explicite gardé, base en attente, repère absent ou inconnu : rien d'ajouté. */
	assert(strstr(ligne[4], "near-frame=ITRF2020 autre") && !strstr(ligne[4], "ETRF2000"));
	assert(!strstr(ligne[1], "near-frame") && !strstr(ligne[2], "near-frame"));
	if (demander) {
		assert(strstr(ligne[0], "near-frame=ETRF2000"));
		assert(!strstr(ligne[3], "near-frame"));
		assert(strstr(ligne[5], ";R;none;B;N;;near-frame=ETRF2000"));
	} else {
		assert(!strstr(ligne[0], "near-frame") && !strstr(ligne[5], "near-frame"));
	}
	/* Avec un repère connu, les champs suivants restent après le champ 19. */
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
	assert(near.actif);
	if (n > 1) {
		assert(strstr(st.data, "STR;LOCAL001;Observation;"));
		assert(strstr(auth.data, "LOCAL001:compte:"));
	}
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
static const char *reponse_caster = "{}";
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

void mh_vbs_engine_mark(const char *bin, char out[256])
{
	(void)bin;
	out[0] = 0;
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
	mh_buf_puts(b, reponse_caster);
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

/* Le caster a gardé un ancien fichier : le hub ne se dit pas à jour, nomme le fichier et réessaie. */
static void fichier_refuse(const char *reponse, const char *nomme, bool liste_reprise)
{
	char err[512] = "";
	unsigned compteur = recharges;
	reponse_caster = reponse;
	assert(!mh_caster_mark_pending(&conf));
	for (unsigned i = 1; i <= 2; i++) {
		assert(mh_caster_sync(nullptr, &conf, err, sizeof err) < 0 && recharges == compteur + i);
		assert(mh_caster_pending(&conf) && strstr(mh_caster_refuses(), nomme));
		assert(mh_caster_repris(-1, "blocklist") == liste_reprise && !mh_caster_repris(-1, "inconnu"));
	}
	assert(mh_caster_reload(&conf, err, sizeof err) < 0 && strstr(err, "refusé"));
	reponse_caster = "{\"result\": 0}";
	assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == 1 && !mh_caster_pending(&conf));
	assert(!*mh_caster_refuses());
	/* Rien de refusé, mais un échec (caster injoignable) : rien n'est repris. */
	assert(mh_caster_repris(0, "blocklist") && !mh_caster_repris(-1, "blocklist"));
	reponse_caster = "{}";
}

static void verifier_refus(void)
{
	fichier_refuse("{\"result\": 1, \"kept\": [\"sourcetable\"]}", "table des bases (sourcetable.dat)", true);
	fichier_refuse("{\"result\": 1, \"kept\": [\"source.auth\", \"rover_auth\", \"rover_auth\"]}",
		       "mots de passe des bases (source.auth), comptes des rovers (rover.auth), autre réglage", false);
	fichier_refuse("{\"result\": 1, \"kept\": [\"host.auth\", \"blocklist\"]}", "adresses bloquées (blocklist)", false);
	fichier_refuse("{\"result\": 1, \"kept\": [\"<b>\", 3]}", "autre réglage du caster", false);
	fichier_refuse("{\"result\": 1, \"kept\": \"blocklist\"}", "autre réglage du caster", false);
	fichier_refuse("{\"result\": -1}", "caster.yaml", false);
}

static void verifier_rechargement_ssr(const char *sourcetable)
{
	static const struct {
		const char *reglage, *details;
		int modification;
	} cas[] = {
		{"5", ";IGS SSR;4076(5);", 1},
		{"10", ";IGS SSR;4076(10);", 1},
		{"2.5", ";IGS SSR;4076;", 1},
		{"2.75", ";IGS SSR;4076;", 0},
		{"5", ";IGS SSR;4076(5);", 1},
	};
	char err[256];
	for (size_t i = 0; i < sizeof cas / sizeof *cas; i++) {
		periode_ssr = cas[i].reglage;
		unsigned compteur = recharges;
		assert(mh_caster_sync(nullptr, &conf, err, sizeof err) == cas[i].modification);
		assert(recharges == compteur + (unsigned)cas[i].modification);
		size_t n;
		char *contenu = read_text(sourcetable, &n);
		assert(contenu && strstr(contenu, cas[i].details));
		free(contenu);
	}
	periode_ssr = nullptr;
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
	verifier_refus();
	verifier_rechargement_ssr(chemin);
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

/* Une ligne STR que le caster sait lire : 19 champs, aucun caractère de contrôle, position en bornes. */
static void ligne_lisible(const char *l, const char *position)
{
	size_t champs = 1;
	for (const char *p = l; *p; p++) {
		assert((unsigned char)*p >= 0x20 && *p != 0x7F);
		champs += *p == ';';
	}
	assert(champs == 19 && strlen(l) < 2000 && strstr(l, position));
}

static void ligne(const char *nom, double lat, double lon, const char *position)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_str_line("M", nom, nom, nom, lat, lon, &b);
	ligne_lisible(b.data, position);
	mh_buf_free(&b);
}

/* Le mot de passe écrit : tel quel, ou son empreinte vérifiée par crypt(3). */
static void secret(bool empreinte, const char *mot, bool tel_quel)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_auth_secret(empreinte, "M", "u", mot, &b);
	assert(b.data && tel_quel == !strcmp(b.data, mot));
	struct crypt_data cd = {0};
	/* crypt(3) s'arrête à 511 octets. */
	assert(tel_quel || (b.len == 106 && (strlen(mot) > 511 || !strcmp(crypt_r(mot, b.data, &cd), b.data))));
	mh_buf_free(&b);
}

/* Fiche rendue dans les vrais fichiers : la table reste lisible, la ligne contient `attendu`. */
static void fiche_rendue(const char *attendu)
{
	mh_config cfg = {.sourcetable_header = "", .mapi_user = "exemple", .mapi_password = "exemple"};
	mh_buf st, auth;
	mh_buf_init(&st, 0);
	mh_buf_init(&auth, 0);
	char err[128];
	effectif = 1;
	valeur = "exemple";
	assert(!mh_caster_render(nullptr, &cfg, &st, &auth, err, sizeof err));
	char *l = strstr(st.data, "STR;LOCAL000;"), *fin = l ? strchr(l, '\n') : nullptr;
	assert(fin);
	*fin = 0;
	ligne_lisible(l, attendu);
	mh_buf_free(&st);
	mh_buf_free(&auth);
}

/* Aucune valeur enregistrée ne rend un fichier du caster illisible. */
static void champs_lisibles(void)
{
	static char long_nom[20001];
	memset(long_nom, 'n', 20000);
	memcpy(long_nom + 399, "é", 2);
	ligne("Ferme\x01 \x7f du\x1b lac; a:b\r\n", 45.75, 4.85, ";45.7500;4.8500;0;");
	ligne("Base", 1e300, -1e70, ";0.0000;0.0000;0;");
	ligne("Base", NAN, INFINITY, ";0.0000;0.0000;0;");
	ligne("Base", -90.0, 180.0, ";-90.0000;180.0000;0;");
	ligne("Base", 90.001, -180.001, ";0.0000;0.0000;0;");
	ligne(long_nom, 1.0, 2.0, ";1.0000;2.0000;0;");
	secret(false, "mot-de-passe$1", true);
	secret(false, "$a$b", true);
	secret(false, "$a$b$c", false);
	secret(false, "clé\x01secrète", false);
	secret(false, long_nom, false);
	secret(true, "$6$deja$hache", false);
	secret(false, "$6$deja$hache", false);
	mh_buf e;
	mh_buf_init(&e, 0);
	mh_auth_secret(true, "M", "u", "exemple", &e);
	secret(false, e.data, true);
	secret(true, e.data, true);
	e.data[20] = '!';
	secret(true, e.data, false);
	mh_buf_free(&e);
	secret(true, "$6$rounds=1000$sel$........................................................"
		     "..............................", true);
	secret(true, "$6$rounds=999999999$sel$........................................................"
		     "..............................", false);

	static char *const ordinaire[] = {"Base", "FRA", "D", "0", "0", ""};
	fiche_rendue(";Base;RTCM 3.3;");
	fiche[0] = "Ferme\x01haute";
	fiche[3] = "1e+300";
	fiche_rendue(";Ferme haute;RTCM 3.3;");
	fiche[3] = "0";
	/* Ligne enregistrée : gardée si elle est lisible, complétée si la fin manque, sinon refaite. */
	fiche[5] = "STR;LOCAL000;Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;-2.5e1;0;0;X;none;B;N;9600;texte";
	fiche_rendue(";Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;-2.5e1;0;0;X;none;B;N;9600;texte");
	fiche[5] = "STR;LOCAL000;Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;2;0;0;X";
	fiche_rendue(";Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;2;0;0;X;;;;;");
	static char *const refaites[] = {
		"STR;LOCAL000;court", "STR;LOCAL000;Te\nnue;RTCM 3.2;;2;GPS;NET;FRA;1;2;0;0;X;none;B;N;;",
		"STR;LOCAL000;Tenue;RTCM 3.2;;2;GPS;NET;FRA;nan;2;0;0;X;none;B;N;;",
		"STR;LOCAL000;Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;1e999;0;0;X;none;B;N;;",
		"STR;LOCAL000;Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;;0;0;X;none;B;N;;",
		"STR;LOCAL000;Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;2;oui;0;X;none;B;N;;",
		"STR;LOCAL000;Tenue;RTCM 3.2;;2;GPS;NET;FRA;1;2;0;0;X;none;B;N;;;en trop"};
	for (size_t i = 0; i < sizeof refaites / sizeof *refaites; i++) {
		fiche[5] = refaites[i];
		fiche_rendue(";Ferme haute;RTCM 3.3;");
	}
	memcpy(fiche, ordinaire, sizeof fiche);

	mh_config cfg = {.blocklist_base = ""};
	mh_buf b;
	char err[128];
	blocage = long_nom;
	mh_buf_init(&b, 0);
	assert(!mh_caster_render_blocklist(nullptr, &cfg, &b, err, sizeof err));
	assert(b.len < 1024 && strstr(b.data, "\n192.0.2.7 0\n"));
	mh_buf_reset(&b);
	blocage = "abus\x02 # \x7f";
	assert(!mh_caster_render_blocklist(nullptr, &cfg, &b, err, sizeof err));
	assert(strstr(b.data, "\n# 7 : abus     \n192.0.2.7 0\n"));
	mh_buf_free(&b);
	blocage = nullptr;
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

static void choix_ssr(void)
{
	PGresult *r = PQmakeEmptyPGresult(nullptr, PGRES_TUPLES_OK);
	PGresAttDesc a = {.name = "texte", .typid = 25, .typlen = -1};
	PGresAttDesc cols[] = {a, a};
	assert(r && PQsetResultAttrs(r, 2, cols));
	char *types[] = {"{\"1057\":2}", "{\"1057\":1,\"1074\":1}", "{\"1005\":1}"};
	char *noms[] = {"SSR", "MIX", "BASE"};
	for (int i = 0; i < 3; i++) {
		assert(PQsetvalue(r, i, 0, noms[i], (int)strlen(noms[i])));
		assert(PQsetvalue(r, i, 1, types[i], (int)strlen(types[i])));
	}
	index_noms index = {.ssr_seul = true};
	for (int tri = 0; tri < 2; tri++) {
		if (tri) {
			index.noms = indexer_noms(r);
			assert(index.noms);
		}
		assert(chercher_nom(r, index, "SSR") == 0);
		assert(chercher_nom(r, index, "MIX") == -1);
		assert(chercher_nom(r, index, "BASE") == -1);
		assert(chercher_nom(r, index, "INCONNUE") == -1);
		index_noms positions = {.noms = index.noms};
		assert(chercher_nom(r, positions, "MIX") == 1);
	}
	free(index.noms);
	PQclear(r);
}

static int bloc(const char *yaml, mh_detail d, mh_buf *b)
{
	mh_buf_reset(b);
	return mh_caster_bloc_journal(yaml, strlen(yaml), d, b);
}

/* Bloc de la correction GPS L2, dans le caster.yaml livré : vide d'origine, posé puis vidé, le reste à l'octet près. */
static void bloc_l2(void)
{
	size_t n = 0;
	char *yaml = read_text("../../deploy/caster/caster.yaml", &n);
	assert(yaml && n && !strstr(yaml, "\n" MH_L2_CLE) && strstr(yaml, "\ngps_l2py_fixed_build: 0\n"));
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	assert(!mh_caster_bloc_l2(yaml, n, false, &a) && a.len == n && !memcmp(a.data, yaml, n));
	a.len = 0;
	assert(!mh_caster_bloc_l2(yaml, n, true, &a) && a.len == n + sizeof MH_L2_CLE);
	assert(strstr(a.data, MH_L2_DEBUT "\n" MH_L2_CLE "\n" MH_L2_FIN "\n"));
	assert(!mh_caster_bloc_l2(a.data, a.len, false, &b) && b.len == n && !memcmp(b.data, yaml, n));
	assert(!mh_caster_bloc_l2(yaml, n, true, nullptr));
	static const char *const REFUS[] = {"", "\n" MH_L2_DEBUT "\n", "\n" MH_L2_DEBUT "\nautre: 1\n" MH_L2_FIN "\n",
					    "\n" MH_L2_DEBUT "\n" MH_L2_FIN "\n" MH_L2_DEBUT "\n" MH_L2_FIN "\n"};
	for (size_t i = 0; i < sizeof REFUS / sizeof *REFUS; i++)
		assert(mh_caster_bloc_l2(REFUS[i], strlen(REFUS[i]), true, &a) == 1);
	mh_buf_free(&a);
	mh_buf_free(&b);
	free(yaml);
}

/* Bloc du journal détaillé, dans le caster.yaml livré : posé puis vidé, le reste à l'octet près. */
static void bloc_journal(void)
{
	size_t n = 0;
	char *yaml = read_text("../../deploy/caster/caster.yaml", &n);
	assert(yaml && n && !strstr(yaml, "\n" MH_JOURNAL_CLE) && strstr(yaml, "\nlog_private: true\n"));
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	assert(!bloc(yaml, MH_DETAIL_ETEINT, &a) && a.len == n && !memcmp(a.data, yaml, n));
	assert(!bloc(yaml, MH_DETAIL_24H, &a) && a.len == n + sizeof MH_JOURNAL_CLE);
	assert(strstr(a.data, MH_JOURNAL_DEBUT "\n" MH_JOURNAL_CLE "\n" MH_JOURNAL_FIN "\n"));
	assert(!bloc(a.data, MH_DETAIL_24H, &b) && b.len == a.len && !memcmp(a.data, b.data, a.len));
	assert(!bloc(a.data, MH_DETAIL_ETEINT, &b) && b.len == n && !memcmp(b.data, yaml, n));
	assert(!mh_caster_bloc_journal(yaml, n, MH_DETAIL_24H, nullptr));
	/* En permanence : deux lignes ; de chaque forme à chaque autre, sans rien laisser de la précédente. */
	assert(!bloc(yaml, MH_DETAIL_PERMANENT, &a) && a.len == n + sizeof MH_JOURNAL_CLE + sizeof MH_JOURNAL_GARDER);
	assert(strstr(a.data, MH_JOURNAL_DEBUT "\n" MH_JOURNAL_CLE "\n" MH_JOURNAL_GARDER "\n" MH_JOURNAL_FIN "\n"));
	for (int de = MH_DETAIL_ETEINT; de <= MH_DETAIL_PERMANENT; de++)
		for (int vers = MH_DETAIL_ETEINT; vers <= MH_DETAIL_PERMANENT; vers++) {
			mh_buf direct, passe;
			mh_buf_init(&direct, 0);
			mh_buf_init(&passe, 0);
			assert(!bloc(yaml, (mh_detail)de, &a) && !bloc(a.data, (mh_detail)vers, &passe));
			assert(!bloc(yaml, (mh_detail)vers, &direct) && !strcmp(direct.data, passe.data));
			mh_buf_free(&direct);
			mh_buf_free(&passe);
		}
	/* Jamais deviné : balises absentes, en double, coupées ou entourant autre chose. */
	static const char D[] = MH_JOURNAL_DEBUT, F[] = MH_JOURNAL_FIN;
	const char *formes[][5] = {{"a: 1\n", "", "", "", ""}, {"\n", D, "\n", D, "\n"}, {"\n", D, "\nautre: 1\n", F, "\n"},
				   {"\n", F, "\n", D, "\n"}, {"\n", D, "\n", F, ""}, {D, "\n", F, "\n", ""}};
	for (size_t i = 0; i < sizeof formes / sizeof *formes; i++) {
		char t[512];
		snprintf(t, sizeof t, "%s%s%s%s%s", formes[i][0], formes[i][1], formes[i][2], formes[i][3], formes[i][4]);
		assert(bloc(t, MH_DETAIL_24H, &a) == 1 && bloc(t, MH_DETAIL_ETEINT, &a) == 1 && bloc(t, MH_DETAIL_PERMANENT, &a) == 1);
	}
	mh_buf_reset(&b);
	mh_buf_putf(&b, "%s\n%s\n%s\n", yaml, D, F);
	assert(bloc(b.data, MH_DETAIL_24H, &a) == 1);
	assert(mh_caster_bloc_journal("a\0b", 3, MH_DETAIL_24H, &a) == 1);
	mh_buf_free(&a);
	mh_buf_free(&b);
	free(yaml);
}

static const char *dans(const mh_config *cfg, const char *nom, char p[static 4096])
{
	snprintf(p, 4096, "%s/%s", cfg->caster_config_dir, nom);
	return p;
}

/* Le hub efface lui-même ce que le réglage ne permet pas : le caster peut être arrêté. `reste` : lettres des
 * fichiers attendus après le ménage, a pour celui des 24 h, puis dans l'ordre d'AGES (en heures) ; le dernier
 * est daté de `plus_tard` heures dans le futur. */
static void menage(const mh_config *cfg, mh_detail d, int plus_tard, const char *reste)
{
	const int AGES[] = {-365 * 24, -31 * 24, -28 * 24 - 1, -27 * 24, 0, 12, plus_tard};
	enum { DATES = sizeof AGES / sizeof *AGES };
	static const char *const AUTRES[] = {"caster.yaml", "journal-detaille.log.gz", "journal-detaille.logs",
					     "journal-detaille.log.20261301T000000Z.x", "journal-detaille.log.2026"};
	enum { ETRANGERS = sizeof AUTRES / sizeof *AUTRES };
	char noms[1 + DATES][64] = {MH_JOURNAL_FICHIER}, p[4096], cible[4096];
	time_t t = time(nullptr);
	for (int i = 0; i < DATES; i++) {
		char h[17];
		assert(journal_heure(t + AGES[i] * 3600, h));
		snprintf(noms[1 + i], sizeof *noms, "%s.%s", MH_JOURNAL_FICHIER, h);
	}
	for (int i = 0; i < 1 + DATES + ETRANGERS; i++) {
		FILE *f = fopen(dans(cfg, i <= DATES ? noms[i] : AUTRES[i - DATES - 1], p), "w");
		assert(f && fputs("position exacte\n", f) >= 0 && fclose(f) == 0);
	}
	/* Le plus vieux est un lien : effacé, jamais suivi. */
	assert(unlink(dans(cfg, noms[1], p)) == 0 && symlink(dans(cfg, "caster.yaml", cible), p) == 0);
	assert(mh_caster_journal_menage(cfg, d, t) == 0);
	for (int i = 0; i <= DATES; i++)
		assert((unlink(dans(cfg, noms[i], p)) == 0) == (strchr(reste, 'a' + i) != nullptr));
	for (int i = 0; i < ETRANGERS; i++)
		assert(unlink(dans(cfg, AUTRES[i], p)) == 0);
}

/* Caster arrêté après quatre semaines de journal, puis l'horloge recule et reste fausse de `recul` heures : le
 * hub passe toutes les six heures, et aucune ligne n'a plus de 30 vrais jours. Le fichier ouvert l'est depuis
 * `depuis` heures. */
static void menage_recul(const mh_config *cfg, int recul, int depuis)
{
	enum { JOURS = 28 };
	char noms[JOURS][64], p[4096];
	const time_t t = time(nullptr);
	for (int i = 0; i < JOURS; i++) {
		char h[17];
		assert(journal_heure(t - (i * 24 + depuis) * 3600, h));
		snprintf(noms[i], sizeof *noms, "%s.%s", MH_JOURNAL_FICHIER, h);
		FILE *f = fopen(dans(cfg, noms[i], p), "w");
		assert(f && fclose(f) == 0);
	}
	for (int k = 0; k < 40 * 24; k += 6) {
		assert(mh_caster_journal_menage(cfg, MH_DETAIL_PERMANENT, t + (k - recul) * 3600) == 0);
		for (int i = 0; i < JOURS; i++)
			assert(k + i * 24 + depuis <= 30 * 24 || access(dans(cfg, noms[i], p), F_OK) != 0);
	}
	for (int i = 0; i < JOURS; i++)
		assert(access(dans(cfg, noms[i], p), F_OK) != 0);
}

static void menage_journal(void)
{
	char d[] = "/tmp/mh-journal-XXXXXX";
	assert(mkdtemp(d));
	const mh_config cfg = {.caster_config_dir = d};
	menage(&cfg, MH_DETAIL_ETEINT, 23, "");
	menage(&cfg, MH_DETAIL_24H, 23, "a");
	menage(&cfg, MH_DETAIL_PERMANENT, 23, "efgh");
	menage(&cfg, MH_DETAIL_PERMANENT, 25, ""); /* l'horloge a reculé : plus aucun âge n'est sûr */
	menage(&cfg, MH_DETAIL_PERMANENT, 72, "");
	static const int RECULS[] = {0, 24, 36, 48, 72, 10 * 24, 27 * 24};
	for (size_t i = 0; i < sizeof RECULS / sizeof *RECULS; i++)
		for (int depuis = 0; depuis < 24; depuis += 6)
			menage_recul(&cfg, RECULS[i], depuis);
	assert(rmdir(d) == 0);
	assert(mh_caster_journal_menage(&cfg, MH_DETAIL_ETEINT, time(nullptr)) == 0); /* pas de dossier */
}

static void types_annonces(void)
{
	const char table[] = "STR;POINT;Nom;RTCM 3.2;1077(1),1005(10),1077;2;GPS;NET;FRA;45;5;0\r\n"
			     "STR;POINT2;Nom;RTCM 3.2;1097;2;GPS;NET;FRA;45;5;0\r\nENDSOURCETABLE\r\n";
	json_t *annonce = mh_srctab_announcements(table, strlen(table), "POINT", 5);
	json_t *types = json_object_get(annonce, "announced_types"), *periodes = json_object_get(annonce, "announced_period_ms");
	assert(json_array_size(types) == 2);
	assert(json_integer_value(json_array_get(types, 0)) == 1005);
	assert(json_integer_value(json_array_get(types, 1)) == 1077);
	assert(json_object_size(periodes) == 1 && json_integer_value(json_object_get(periodes, "1005")) == 10000);
	json_decref(annonce);
	annonce = mh_srctab_announcements(table, strlen(table), "POINT2", 6);
	types = json_object_get(annonce, "announced_types");
	assert(json_array_size(types) == 1 && json_integer_value(json_array_get(types, 0)) == 1097);
	assert(json_is_object(json_object_get(annonce, "announced_period_ms")) &&
	       json_object_size(json_object_get(annonce, "announced_period_ms")) == 0);
	json_decref(annonce);
	assert(json_is_null(mh_srctab_announcements(table, strlen(table), "point", 5)));
	assert(json_is_null(mh_srctab_announcements(table, strlen(table) - 5, "POINT", 5)));

	const char *const inconnues[] = {"", "1077,autre", "1005,4096", "1077,", "0", "1077(1)autre", "1077(1"};
	for (size_t i = 0; i < sizeof inconnues / sizeof inconnues[0]; i++) {
		char ligne[180];
		int n = snprintf(ligne, sizeof ligne, "STR;POINT;Nom;RTCM 3.3;%s;2;GPS;NET;FRA;45;5;0\nENDSOURCETABLE\n",
				 inconnues[i]);
		assert(n > 0 && (size_t)n < sizeof ligne);
		assert(json_is_null(mh_srctab_announcements(ligne, (size_t)n, "POINT", 5)));
	}
	const char detail[] = "STR;BASE;Nom;RTCM 3.2;1005( 1.2500 ),1005(1.25),1006(0.001),1019(0.0001),"
			      "1020(0),1074(1.+2),1077(-1),1094(2s),1097(4294967296),1127(1),1127(2),1230"
			      ";2;GPS;NET;FRA;45;5;0\nENDSOURCETABLE\n";
	annonce = mh_srctab_announcements(detail, strlen(detail), "BASE", 4);
	types = json_object_get(annonce, "announced_types");
	periodes = json_object_get(annonce, "announced_period_ms");
	assert(json_array_size(types) == 10);
	assert(json_object_size(periodes) == 2);
	assert(json_integer_value(json_object_get(periodes, "1005")) == 1250);
	assert(json_integer_value(json_object_get(periodes, "1006")) == 1);
	json_decref(annonce);

	const char double_point[] = "STR;POINT;Nom;RTCM 3.3;1005;2;GPS;NET;FRA;45;5;0\n"
				    "STR;POINT;Nom;RTCM 3.3;1077;2;GPS;NET;FRA;45;5;0\nENDSOURCETABLE\n";
	assert(json_is_null(mh_srctab_announcements(double_point, strlen(double_point), "POINT", 5)));
	/* Le flux combiné du Hub annonce son enveloppe RTCM 4076 sous le format IGS SSR. */
	const char igs[] = "STR;ORB;Combiné;IGS SSR;4076(10);0;GPS+GAL+BDS;RTKC-HUB;FRA;46;2;0\nENDSOURCETABLE\n";
	annonce = mh_srctab_announcements(igs, strlen(igs), "ORB", 3);
	types = json_object_get(annonce, "announced_types");
	assert(json_array_size(types) == 1 && json_integer_value(json_array_get(types, 0)) == 4076);
	assert(json_integer_value(json_object_get(json_object_get(annonce, "announced_period_ms"), "4076")) == 10000);
	json_decref(annonce);
	const char autre_igs[] = "STR;ORB;Nom;IGS SSR;1077(1);0;GPS;NET;FRA;45;5;0\nENDSOURCETABLE\n";
	assert(json_is_null(mh_srctab_announcements(autre_igs, strlen(autre_igs), "ORB", 3)));
	const char ambigu[] = "STR;ORB;Nom;IGS SSR X;4076(1);0;GPS;NET;FRA;45;5;0\nENDSOURCETABLE\n";
	assert(json_is_null(mh_srctab_announcements(ambigu, strlen(ambigu), "ORB", 3)));
	const char autre_format[] = "STR;POINT;Nom;RTCM 2.3;3;2;GPS;NET;FRA;45;5;0\nENDSOURCETABLE\n";
	assert(json_is_null(mh_srctab_announcements(autre_format, strlen(autre_format), "POINT", 5)));
}

static void verifier_periode_ssr(void)
{
	static const struct {
		const char *reglage, *details;
	} cas[] = {
		{"5", "4076(5)"}, {"10", "4076(10)"}, {"5", "4076(5)"},
		{"1", "4076(1)"}, {"2", "4076(2)"}, {"60", "4076(60)"}, {"240", "4076(240)"},
		{"3", "4076"}, {"2.5", "4076"}, {"5.000001", "4076"},
		{"", "4076"}, {"NaN", "4076"}, {"Infinity", "4076"}, {"-5", "4076"},
	};
	mh_config cfg = {.sourcetable_header = "", .mapi_user = "exemple", .mapi_password = "exemple"};
	for (size_t i = 0; i < sizeof cas / sizeof *cas; i++) {
		mh_buf st, auth;
		mh_buf_init(&st, 0);
		mh_buf_init(&auth, 0);
		char err[128], annonce[40];
		periode_ssr = cas[i].reglage;
		assert(!mh_caster_render(nullptr, &cfg, &st, &auth, err, sizeof err));
		snprintf(annonce, sizeof annonce, ";IGS SSR;%s;0;", cas[i].details);
		assert(strstr(st.data, "STR;SSRTEST;") && strstr(st.data, annonce));
		assert(strstr(auth.data, "SSRTEST:hub:"));
		mh_buf_free(&st);
		mh_buf_free(&auth);
	}
	periode_ssr = nullptr;
}
int main(void)
{
	verifier_reperes(false);
	verifier_reperes(true);
	types_annonces();
	menage_journal();
	choix_ssr();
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
	champs_lisibles();
	bloc_journal();
	bloc_l2();
	verifier_publication();
	verifier_periode_ssr();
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
	mh_buf deja;
	mh_buf_init(&deja, 0);
	mh_auth_secret(true, "AUTRE", "b", "exemple", &deja);
	source_ligne(&t, true, "TEST0", "b", deja.data, &b);
	assert(!memcmp(b.data, "x y$6$", 6) && !strcmp(b.data + 3, deja.data) && t.n == 0);
	mh_buf_free(&deja);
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
