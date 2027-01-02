/*
 * mh-poller : tâches de fond du hub C (poller::spawn_all du Rust), programme à part lancé par
 * mh-backoffice (MH_POLLER) après la première génération des fichiers du caster. Entre autres :
 * collecte des sessions toutes les 5 s, sourcetables et surveillance toutes les 60 s ; chacun
 * fait son premier tour tout de suite (tokio::time::interval). Les deux programmes ne se parlent
 * que par la base, par le dossier du caster (castercfg.c) et par le signe de vie (poller_vie.h).
 * Arrêt propre sur SIGTERM/SIGINT.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <event2/thread.h>
#include <locale.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "adoption_diffusion.h"
#include "arret.h"
#include "ginan_observe.h"
#include "config.h"
#include "db.h"
#include "journal.h"
#include "log.h"
#include "near.h"
#include "alertes_escalade_db.h"
#include "alertes_directes.h"
#include "notify.h"
#include "poller.h"
#include "poller_vie.h"
#include "position_calculee_db.h"
#include "prive.h"
#include "rapport_qualite_db.h"
#include "rover_fond.h"
#include "vbs.h"
#include "virtuels.h"

#include "mh_common.h"

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv;
static bool stop;
/* Arrêt vu par les traitements longs : lectures de flux du contrôle des adoptions et de Ginan observé
 * (attentes de 200 ms au plus), rapports de qualité (entre deux bases). */
static _Atomic bool arret_long;

/* Attend l'échéance (horloge monotone, ms) ; faux si l'arrêt est demandé. */
static bool wait_until(int64_t ms)
{
	struct timespec ts = {.tv_sec = (time_t)(ms / 1000), .tv_nsec = (long)(ms % 1000) * 1000000};
	pthread_mutex_lock(&mu);
	while (!stop) {
		int r = pthread_cond_timedwait(&cv, &mu, &ts);
		if (r == ETIMEDOUT)
			break;
	}
	bool go = !stop;
	pthread_mutex_unlock(&mu);
	return go;
}

#define mono_ms mh_poller_mono_ms

/* Boucles courtes, dont dépend le signe de vie (poller_vie.h) : début du tour en cours, 0 entre deux. */
enum { B_SESSIONS, B_MINUTE, B_APPAIRAGES, B_ENVOIS, B_ROVERS, B_SURVEILLANCE, N_BOUCLES };
static _Atomic int64_t tour_debut[N_BOUCLES];

/* Fin d'un tour : attend le suivant ; faux si l'arrêt est demandé. */
static bool tour_fini(size_t boucle, int64_t next)
{
	tour_debut[boucle] = 0;
	return wait_until(next);
}

static void *loop_sessions(void *arg)
{
	mh_poller *p = arg;
	int64_t next = mono_ms();
	do {
		tour_debut[B_SESSIONS] = mono_ms();
		char err[512];
		if (mh_poll_sessions(p, err, sizeof err) != 0)
			mh_error("collecte des sessions : %s", err);
		/* Points de montage virtuels (NEAR, NEAR4, VBS), même cadence : propre au hub C. */
		mh_virt_collect(p->cfg, p->pool, &p->virt_last);
		/* Base devenue réservée, encore servie par NEAR : propre au hub C (near.h). */
		(void)mh_near_couper_reservees(p->cfg, p->pool);
		next += 5000;
	} while (tour_fini(B_SESSIONS, next));
	return nullptr;
}

/* Le fil de la minute cède les chaînes allouées par l'agent réseau.
 * Au plus un tour en attente, toujours avec le mode commun le plus récent.
 * Ni requête ni appel au caster sous le verrou. */
static bool demande;
static mh_common_mode prochain;

static bool interrompre_heures(void)
{
	pthread_mutex_lock(&mu);
	bool fini = stop || demande;
	pthread_mutex_unlock(&mu);
	return fini;
}

static void *loop_surveillance(void *arg)
{
	mh_poller *p = arg;
	for (;;) {
		pthread_mutex_lock(&mu);
		while (!stop && !demande)
			pthread_cond_wait(&cv, &mu);
		if (stop) {
			pthread_mutex_unlock(&mu);
			break;
		}
		mh_common_mode mode = prochain;
		prochain = (mh_common_mode){0};
		demande = false;
		pthread_mutex_unlock(&mu);
		tour_debut[B_SURVEILLANCE] = mono_ms();
		mh_poll_surveillance(p, &mode, interrompre_heures);
		tour_debut[B_SURVEILLANCE] = 0;
		mh_common_mode_free(&mode);
	}
	return nullptr;
}

/* Positions calculées par les Stations : purge et contrôle par les voisines (propre au hub C). */
static void positions_calculees(mh_poller *p)
{
	mh_db *db = mh_db_acquire(p->pool, 10000);
	if (!db) {
		mh_warn("positions calculées : base injoignable");
		return;
	}
	char err[256];
	if (mh_pc_tour(db, p->cfg, err, sizeof err) != 0)
		mh_warn("%s", err);
	mh_db_release(p->pool, db);
}

static void *loop_minute(void *arg)
{
	mh_poller *p = arg;
	int64_t next = mono_ms();
	do {
		tour_debut[B_MINUTE] = mono_ms();
		char err[512];
		if (mh_poll_tables(p, err, sizeof err) != 0)
			mh_warn("synchronisation des sourcetables : %s", err);
		mh_common_mode mode = {0};
		if (mh_poll_minute_mode(p, &mode)) {
			pthread_mutex_lock(&mu);
			mh_common_mode_free(&prochain);
			prochain = mode;
			demande = true;
			pthread_cond_broadcast(&cv);
			pthread_mutex_unlock(&mu);
		}
		positions_calculees(p);
		next += 60000;
	} while (tour_fini(B_MINUTE, next));
	return nullptr;
}

/* Rapports de qualité journaliers des bases (rapport_qualite_db.h) : propre au hub C, éteint d'origine. */
static void rapports_qualite(mh_poller *p)
{
	mh_db *db = mh_db_acquire(p->pool, 10000);
	if (!db) {
		mh_warn("rapports de qualité : base injoignable");
		return;
	}
	char err[512];
	uint64_t n;
	if (mh_db_rq_passage(db, p->cfg, &arret_long, &n, err, sizeof err) != 0)
		mh_warn("rapports de qualité : %s", err);
	if (n > 0)
		mh_info("rapports de qualité : %" PRIu64 " écrit(s)", n);
	mh_db_release(p->pool, db);
}

static void *loop_hour(void *arg)
{
	mh_poller *p = arg;
	int64_t next = mono_ms();
	do {
		rapports_qualite(p); /* avant la purge : le résumé horaire efface le détail des mesures */
		if (!arret_long) /* passage interrompu : le détail doit rester pour les rapports qui manquent */
			mh_poll_hour(p);
		next += 3600000;
	} while (wait_until(next));
	return nullptr;
}

/* alerts::dispatch : un tour commence au plus toutes les 10 s, ce qui borne aussi l'arriéré rendu à un
 * canal qui revient (notify.h). Connexion à part : un envoi lent ne retient pas les autres boucles. */
static void *loop_notify(void *arg)
{
	mh_poller *p = arg;
	int64_t next = mono_ms();
	do {
		tour_debut[B_ENVOIS] = mono_ms();
		mh_db *db = mh_db_acquire(p->pool, 10000);
		if (db) {
			char err[512];
			if (mh_alerts_dispatch(db, p->cfg, err, sizeof err) != 0)
				mh_warn("notifications : %s", err);
			/* Escalade vers une deuxième personne (propre au hub C, éteinte d'origine). */
			if (mh_alerts_escalader(db, p->cfg, err, sizeof err) != 0)
				mh_warn("escalade des alertes : %s", err);
			mh_db_release(p->pool, db);
		}
		next += 10000;
		if (next < mono_ms()) /* tour long (canal muet) : les tours manqués ne se rattrapent pas */
			next = mono_ms();
	} while (tour_fini(B_ENVOIS, next));
	return nullptr;
}

/* api::rover_events::spawn : boucle de 10 s (rover_fond.c). */
static void *loop_rovers(void *arg)
{
	mh_poller *p = arg;
	mh_db *db0 = mh_db_acquire(p->pool, 10000);
	if (db0) {
		mh_rover_start(db0);
		mh_db_release(p->pool, db0);
	}
	int64_t next = mono_ms();
	uint64_t n = 0;
	do {
		tour_debut[B_ROVERS] = mono_ms();
		mh_db *db = mh_db_acquire(p->pool, 10000);
		if (db) {
			char err[512];
			size_t em;
			if (mh_rover_watch_once(db, p->cfg, &em, err, sizeof err) != 0)
				mh_warn("événements des rovers : %s", err);
			n++;
			if (n % 6 == 3 && mh_advice_watch(db, err, sizeof err) != 0)
				mh_warn("constats du flux des stations : %s", err);
			if (n % 360 == 1)
				mh_rover_hourly(db, p->cfg);
			mh_db_release(p->pool, db);
		}
		next += 10000;
	} while (tour_fini(B_ROVERS, next));
	return nullptr;
}

/* vbs::spawn_coverage : toutes les 30 s (premier tour tout de suite), seulement si le VBS est
 * allumé ; couverture recalculée quand les fichiers de vbsd changent (à la date près), sur demande
 * (drapeau vbs_refresh) et au plus tard toutes les 6 h, si VBSD_BIN est présent.
 * Propre au hub C : l'interrupteur de Vigie est relu à chaque tour (cache de 10 s), la boucle tourne
 * donc toujours ; éteint, elle ne fait rien ; rallumé, la couverture repart de zéro (premier tour). */
static void *loop_vbs(void *arg)
{
	mh_poller *p = arg;
	mh_vbs_loop l = {0};
	bool avant = false;
	int64_t next = mono_ms();
	do {
		bool actif = mh_vbs_actif_pool(p->pool, p->cfg);
		if (actif && !avant) {
			mh_vbs_loop_free(&l);
			l = (mh_vbs_loop){0};
		}
		avant = actif;
		if (actif)
			(void)mh_vbs_coverage_tick(&l, p->pool, p->cfg, mono_ms());
		next += 30000;
		/* tokio::time::interval (MissedTickBehavior::Burst) : un tour plus long que 30 s
		 * rattrape les tours manqués sans attendre */
	} while (wait_until(next));
	mh_vbs_loop_free(&l);
	return nullptr;
}

/* Contrôle de la diffusion des positions de référence adoptées (propre au hub C,
 * adoption_diffusion.h) : toutes les 5 s, fil à part (une lecture de relais dure jusqu'à 15 s). */
static void *loop_adoption(void *arg)
{
	mh_poller *p = arg;
	char agent[96];
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	int64_t next = mono_ms();
	do {
		mh_adoption_controler(p->pool, p->cfg, agent, &arret_long);
		next += 5000;
		if (next < mono_ms())
			next = mono_ms();
	} while (wait_until(next));
	return nullptr;
}

/* Ginan observé (propre au hub C, ginan_observe.h) : toutes les 30 s, fil à part (une lecture du
 * flux dure jusqu'à 15 s) ; réglage éteint par défaut, aucune connexion tant qu'il l'est. */
static void *loop_ginan(void *arg)
{
	mh_poller *p = arg;
	char agent[96];
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	int64_t next = mono_ms();
	do {
		mh_ginan_observer(p->pool, p->cfg, agent, &arret_long);
		next += MH_GINAN_OBS_PERIODE_MS;
		if (next < mono_ms())
			next = mono_ms();
	} while (wait_until(next));
	return nullptr;
}

static void *loop_second(void *arg)
{
	mh_poller *p = arg;
	int64_t next = mono_ms();
	do {
		tour_debut[B_APPAIRAGES] = mono_ms();
		mh_pairing_expire(p);
		next += 1000;
	} while (tour_fini(B_APPAIRAGES, next));
	return nullptr;
}

/* Prend le verrou du signe de vie, essayé `essais` fois de plus toutes les 0,1 s (un mh-poller qui
 * finit). Rend le descripteur, gardé jusqu'à la fin ; -1 si un autre mh-poller tourne ; -2 (errno) si le
 * fichier ne s'ouvre pas : ni verrou ni signe de vie. */
static int vie_prendre(const mh_config *cfg, int essais)
{
	char ch[4200];
	struct stat st;
	errno = EACCES; /* dossier privé refusé : dit par mh_prive_chemin */
	int fd = mh_prive_chemin(cfg, MH_POLLER_VIE, ch, sizeof ch) == 0
			 ? open(ch, O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600)
			 : -1;
	if (fd < 0)
		return -2;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
		(void)close(fd);
		errno = EPERM;
		return -2;
	}
	struct flock fl = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
	for (int i = 0; fcntl(fd, F_SETLK, &fl) != 0; i++) {
		/* Seuls EACCES et EAGAIN disent « tenu par un autre » (fcntl(2)). */
		if (errno != EACCES && errno != EAGAIN) {
			mh_warn("mh-poller : verrou %s refusé par le système de fichiers (%s), un deuxième mh-poller ne se "
				"verrait pas",
				ch, strerror(errno));
			break;
		}
		if (i >= essais) {
			(void)close(fd);
			return -1;
		}
		(void)nanosleep(&(struct timespec){.tv_nsec = 100000000L}, nullptr);
	}
	return fd;
}

/* Renouvelle le signe de vie, sauf si une boucle courte ne tourne plus : dit une fois au journal. Fichier
 * qui ne s'écrit plus (disque en lecture seule) : dit une fois, et réessayé à chaque appel. */
static void vie_donner(const mh_config *cfg, int *fd)
{
	static const char *const NOMS[N_BOUCLES] = {"sessions", "surveillance", "appairages", "envoi des alertes",
						    "rovers", "diagnostic des bases"};
	static bool dit;
	const int64_t t = mono_ms(), max = mh_poller_duree_("MH_POLLER_ESSAI_BOUCLE_S", MH_POLLER_BOUCLE_S) * 1000;
	for (size_t i = 0; i < N_BOUCLES; i++) {
		const int64_t debut = tour_debut[i];
		if (debut && t - debut > max) {
			if (!dit)
				mh_error("mh-poller : boucle « %s » bloquée depuis %" PRId64 " s, plus de signe de vie", NOMS[i],
					 (t - debut) / 1000);
			dit = true;
			return;
		}
	}
	dit = false;
	static bool refus;
	struct stat st;
	if (*fd >= 0 && fstat(*fd, &st) == 0 && st.st_nlink == 0) { /* fichier effacé : à recréer */
		(void)close(*fd);
		*fd = -2;
	}
	if (*fd < 0)
		*fd = vie_prendre(cfg, 0);
	if (*fd >= 0 && futimens(*fd, nullptr) == 0) {
		if (refus)
			mh_info("mh-poller : signe de vie de nouveau écrit");
		refus = false;
	} else if (!refus) {
		mh_warn("mh-poller : signe de vie impossible à écrire (%s), un blocage ne se verra pas", strerror(errno));
		refus = true;
	}
}

int main(int argc, char **argv)
{
	/* Lancé par mh-backoffice, qui donne son numéro : finir avec lui, même s'il est tué. Sans cela,
	 * mh-poller continuerait seul, à côté de celui du hub relancé. */
	if (argc > 1 && (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || (long)getppid() != strtol(argv[1], nullptr, 10)))
		return 1;
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	mh_log_init();
	static mh_config cfg;
	char err[512] = "";
	if (mh_config_from_env(&cfg, err, sizeof err) != 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	if (evthread_use_pthreads() != 0) {
		mh_config_free(&cfg);
		return 1;
	}
	pthread_condattr_t ca;
	if (pthread_condattr_init(&ca) != 0 || pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) != 0 ||
	    pthread_cond_init(&cv, &ca) != 0) {
		mh_config_free(&cfg);
		return 1;
	}
	pthread_condattr_destroy(&ca);
	/* Signaux bloqués dans tous les fils ; le fil principal les attend. SIGPIPE bloqué : une
	 * écriture vers une connexion fermée rend EPIPE. */
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGTERM);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGPIPE);
	if (pthread_sigmask(SIG_BLOCK, &set, nullptr) != 0) {
		mh_config_free(&cfg);
		return 1;
	}
	int vie = vie_prendre(&cfg, 100);
	if (vie == -1)
		mh_error("mh-poller : un autre mh-poller tourne déjà (verrou " MH_POLLER_VIE ")");
	struct mh_db_pool *pool = vie == -1 ? nullptr : mh_db_pool_open(cfg.database_url, 7); /* + 1 dédiée à la surveillance */
	if (!pool) {
		if (vie >= 0)
			(void)close(vie);
		mh_config_free(&cfg);
		return 1;
	}
	/* reports::spawn_writer : le Rust fait tourner ses tâches de fond dans le back-office, sous le
	 * même nom d'émetteur (« backoffice »). */
	mh_alertes_directes_regler(&cfg);
	if (mh_journal_start(cfg.database_url) != 0)
		mh_warn("journal des avertissements en base non lancé");
	mh_poller p;
	mh_poller_init(&p, &cfg, pool);
	mh_info("mh-poller : collecte des sessions (5 s), sourcetables et surveillance (60 s)");
	pthread_t a, b, e, hh, nn, rr, vv, ad, gi, su;
	bool tsu = pthread_create(&su, nullptr, loop_surveillance, &p) == 0;
	bool ta = pthread_create(&a, nullptr, loop_sessions, &p) == 0;
	bool tb = pthread_create(&b, nullptr, loop_minute, &p) == 0;
	bool te = pthread_create(&e, nullptr, loop_second, &p) == 0;
	bool th = pthread_create(&hh, nullptr, loop_hour, &p) == 0;
	bool tn = pthread_create(&nn, nullptr, loop_notify, &p) == 0;
	bool tr = pthread_create(&rr, nullptr, loop_rovers, &p) == 0;
	bool tv = pthread_create(&vv, nullptr, loop_vbs, &p) == 0;
	bool tad = pthread_create(&ad, nullptr, loop_adoption, &p) == 0;
	bool tgi = pthread_create(&gi, nullptr, loop_ginan, &p) == 0;
	int rc = ta && tb && te && th && tn && tr && tv && tad && tgi && tsu ? 0 : 1;
	if (rc == 0) {
		sigdelset(&set, SIGPIPE);
		const struct timespec pas = {.tv_sec = MH_POLLER_VIE_PAS_S};
		int sig;
		do
			vie_donner(&cfg, &vie);
		while ((sig = sigtimedwait(&set, nullptr, &pas)) < 0);
		mh_info("mh-poller : arrêt demandé (signal %d)", sig);
		if (mh_arret_borner(MH_ARRET_POLLER_S, "mh-poller", nullptr) != 0)
			mh_warn("mh-poller : durée de l'arrêt non bornée");
	}
	mh_vbs_abort();
	arret_long = true;
	pthread_mutex_lock(&mu);
	stop = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	if (ta)
		pthread_join(a, nullptr);
	if (tb)
		pthread_join(b, nullptr);
	if (tsu)
		pthread_join(su, nullptr);
	mh_common_mode_free(&prochain);
	if (te)
		pthread_join(e, nullptr);
	if (th)
		pthread_join(hh, nullptr);
	if (tn)
		pthread_join(nn, nullptr);
	if (tr)
		pthread_join(rr, nullptr);
	if (tv)
		pthread_join(vv, nullptr);
	if (tad)
		pthread_join(ad, nullptr);
	if (tgi)
		pthread_join(gi, nullptr);
	mh_deliv_reset();
	mh_journal_stop();
	mh_poller_free(&p);
	mh_db_pool_close(pool);
	mh_config_free(&cfg);
	if (vie >= 0)
		(void)close(vie);
	pthread_cond_destroy(&cv);
	mh_info("mh-poller : arrêt terminé");
	return rc;
}
