/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* mh-poller gardé en marche par mh-backoffice : voir poller_relance.h. */
/* posix_spawn_file_actions_addclosefrom_np (glibc ≥ 2.34) : P-11. */
#define _DEFAULT_SOURCE 1
#include "poller_relance.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "arret.h"
#include "comptes.h"
#include "db.h"
#include "log.h"
#include "notify.h"
#include "poller_vie.h"
#include "prive.h"

#include "mh_common.h"

extern char **environ;

#define CLE_ALERTE "hub:poller"
#define CLE_ARCHIVES "hub:archives" /* signe de vie impossible à écrire */
#define RELANCE_MAX_S 300
#define BASE_S 10		/* délai de connexion et de chaque requête (mh_db_connect_borne) */
#define REDIRE_S 15		/* alerte à inscrire ou à refermer, base injoignable : nouvel essai */

_Atomic pid_t mh_poller_vif;

static struct {
	const mh_config *cfg;
	const char *programme;
	char vie[4200]; /* vide : dossier privé refusé, pas de signe de vie à lire */
	pthread_t fil;
	bool lance; /* fil lancé */
	int rc;	    /* de mh_poller_arreter ; écrit par le fil avant sa fin */
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool arret;	     /* sous mu */
	mh_poller_etat etat; /* sous mu */
} g = {.mu = PTHREAD_MUTEX_INITIALIZER};

/* Arrêt de mh-poller en cours de traitement, d'une relance à l'autre. */
struct panne {
	unsigned echecs; /* arrêts de suite, sans MH_POLLER_STABLE_S de marche entre deux */
	bool a_dire;	 /* pas encore dans les alertes */
	char cause[120];
};

/* Attend `ms`, ou l'arrêt du hub ; vrai si l'arrêt est demandé. */
static bool attendre(int64_t ms)
{
	ms += mh_poller_mono_ms();
	const struct timespec fin = {.tv_sec = (time_t)(ms / 1000), .tv_nsec = (long)(ms % 1000) * 1000000};
	pthread_mutex_lock(&g.mu);
	while (!g.arret && pthread_cond_timedwait(&g.cv, &g.mu, &fin) != ETIMEDOUT)
		;
	bool arret = g.arret;
	pthread_mutex_unlock(&g.mu);
	return arret;
}

static void noter(bool ok, int64_t vie_s, unsigned arrets)
{
	pthread_mutex_lock(&g.mu);
	g.etat.ok = ok;
	if (vie_s)
		g.etat.vie_s = vie_s;
	g.etat.arrets += arrets;
	pthread_mutex_unlock(&g.mu);
}

mh_poller_etat mh_poller_etat_lire(void)
{
	pthread_mutex_lock(&g.mu);
	mh_poller_etat e = g.etat;
	pthread_mutex_unlock(&g.mu);
	return e;
}

/* Lance mh-poller, qui n'hérite que de l'entrée et des sorties standard (P-11) ; il reçoit le numéro
 * du back-office, avec lequel il doit finir. -1 si le lancement échoue. */
static pid_t lancer(void)
{
	char parent[24];
	snprintf(parent, sizeof parent, "%ld", (long)getpid());
	char *argv[] = {(char *)g.programme, parent, nullptr};
	posix_spawn_file_actions_t fa;
	pid_t pid = -1;
	int e = posix_spawn_file_actions_init(&fa);
	if (e == 0) {
		e = posix_spawn_file_actions_addclosefrom_np(&fa, 3);
		if (e == 0)
			e = posix_spawn(&pid, g.programme, &fa, nullptr, argv, environ);
		if (posix_spawn_file_actions_destroy(&fa) != 0)
			mh_warn("posix_spawn_file_actions_destroy");
	}
	if (e != 0) {
		mh_error("mh-poller non lancé (%s) : %s", g.programme, strerror(e));
		return -1;
	}
	return pid;
}

/* Vrai si mh-poller est fini (état dans st) ; il n'y a alors plus de processus à tuer. */
static bool fini(pid_t pid, int *st)
{
	pid_t r = waitpid(pid, st, WNOHANG);
	if (r == 0 || (r < 0 && errno == EINTR))
		return false;
	mh_poller_vif = 0;
	return true;
}

/* Arrêt du hub : mh-poller se borne lui-même (MH_ARRET_POLLER_S), sinon il est tué. */
static int terminer(pid_t pid)
{
	int st = 0;
	(void)kill(pid, SIGTERM);
	bool f = fini(pid, &st);
	for (unsigned i = 0; !f && i < MH_ARRET_ATTENTE_POLLER_S * 20; i++) {
		(void)nanosleep(&(struct timespec){.tv_nsec = 50000000L}, nullptr);
		f = fini(pid, &st);
	}
	if (!f) {
		mh_error("mh-poller ne s'arrêtait pas : tué");
		(void)kill(pid, SIGKILL);
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
			;
		mh_poller_vif = 0;
	}
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
		return 0;
	mh_error("mh-poller arrêté anormalement (état %d)", st);
	return -1;
}

/* Connexion à part, une seule à la fois, délai borné : une base muette ne retient pas ce fil. */
static mh_db *base_ouvrir(void)
{
	return mh_db_connect_borne(g.cfg->database_url, BASE_S);
}

/* Inscrit l'alerte ; nouvelle, elle part aussitôt par courriel aux administrateurs. `servir` : aucun
 * mh-poller ne tourne, le back-office sert aussi les autres canaux. Vrai si la base a répondu. */
static bool signaler(const struct panne *p, bool servir)
{
	mh_db *db = base_ouvrir();
	if (!db)
		return false;
	char m[600];
	snprintf(m, sizeof m,
		 "tâches de fond du hub arrêtées (%s) : surveillance des bases, collecte et alertes interrompues. "
		 "Le hub les relance seul ; l'alerte se referme après %d min sans nouvel arrêt. Si elle reste : "
		 "docker compose logs backoffice, et la mémoire de la machine.",
		 p->cause, MH_POLLER_STABLE_S / 60);
	if (mh_alert_raise(db, CLE_ALERTE, "critical", "hub", m))
		mh_courriel_admins(g.cfg, db, "Hub de RTK Community : tâches de fond arrêtées", m);
	char err[512];
	if (servir && !mh_db_perdue(db) && mh_alerts_dispatch(db, g.cfg, err, sizeof err) != 0)
		mh_warn("notifications sans mh-poller : %s", err);
	bool ok = !mh_db_perdue(db);
	mh_db_close_single(db);
	return ok;
}

/* Le signe de vie ne s'écrit plus : alerte à part, mh-poller tourne et l'envoie comme les autres. Vrai
 * si la base a répondu. */
static bool signaler_archives(void)
{
	mh_db *db = base_ouvrir();
	if (!db)
		return false;
	(void)mh_alert_raise(db, CLE_ARCHIVES, "critical", "hub",
			     "le dossier des archives du hub ne s'écrit plus : des enregistrements peuvent manquer, et un "
			     "blocage des tâches de fond ne se verrait pas (elles tournent toujours). Cause probable : "
			     "disque en panne ou passé en lecture seule, ou droits du dossier changés. Que faire : docker "
			     "compose logs backoffice, puis l'état du disque des archives. L'alerte se referme quand il "
			     "s'écrit de nouveau.");
	bool ok = !mh_db_perdue(db);
	mh_db_close_single(db);
	return ok;
}

/* La panne est finie : alertes refermées (celles d'avant un redémarrage du hub aussi). `archives` : le
 * signe de vie s'écrit. */
static bool refermer(bool archives)
{
	mh_db *db = base_ouvrir();
	if (!db)
		return false;
	(void)mh_alert_resolve(db, CLE_ALERTE);
	if (archives)
		(void)mh_alert_resolve(db, CLE_ARCHIVES);
	bool ok = !mh_db_perdue(db);
	mh_db_close_single(db);
	return ok;
}

static bool base_repond(void)
{
	mh_db *db = base_ouvrir();
	if (!db)
		return false;
	PGresult *r = mh_q(db, "SELECT 1", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	mh_db_close_single(db);
	return ok;
}

/* Date du signe de vie ; inchangée s'il n'y en a pas. */
static void vie_lire(struct timespec *t)
{
	struct stat f;
	if (g.vie[0] && stat(g.vie, &f) == 0)
		*t = f.st_mtim;
}

/* Vrai si mh-poller pourrait écrire son signe de vie : la même date y est écrite de nouveau. Faux
 * (errno) si le fichier manque ou si le disque ou ses droits le refusent. */
static bool vie_ecrivable(void)
{
	struct stat f;
	errno = ENOENT;
	int fd = g.vie[0] ? open(g.vie, O_WRONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC) : -1;
	if (fd < 0)
		return false;
	bool ok = fstat(fd, &f) == 0 &&
		  futimens(fd, (struct timespec[2]){{.tv_nsec = UTIME_OMIT}, f.st_mtim}) == 0;
	int e = errno;
	(void)close(fd);
	errno = e;
	return ok;
}

/* Regarde mh-poller jusqu'à sa fin (0, cause écrite) ou à l'arrêt du hub (1, mh-poller encore là).
 * `vie` : signe de vie d'avant le lancement. */
static int suivre(pid_t pid, struct timespec vie, struct panne *p)
{
	const int64_t muet_s = mh_poller_duree_("MH_POLLER_ESSAI_MUET_S", MH_POLLER_MUET_S),
		      stable_ms = mh_poller_duree_("MH_POLLER_ESSAI_STABLE_S", MH_POLLER_STABLE_S) * 1000,
		      debut = mh_poller_mono_ms();
	/* Silence compté en secondes ET à l'horloge : ni une horloge qui saute ni un hub lui-même figé ne
	 * font tuer un mh-poller bien portant. */
	int64_t vu = debut, silence = 0;
	bool tue = false, stable = false;
	/* Signe de vie qui ne s'écrit pas : son silence ne dit rien, mh-poller n'est pas jugé dessus. */
	bool illisible = false, illisible_dit = false;
	int st = 0;
	for (int64_t s = 1;; s++) {
		if (attendre(1000))
			return 1;
		int64_t t = mh_poller_mono_ms();
		if (fini(pid, &st))
			break;
		if (tue)
			continue;
		/* Base injoignable : 10 s d'attente à chaque essai, qui retardent le compte du silence. */
		const bool essayer = s % REDIRE_S == 0;
		if (p->a_dire && essayer)
			p->a_dire = !signaler(p, false);
		if (illisible && !illisible_dit && essayer)
			illisible_dit = signaler_archives();
		struct timespec v = vie;
		vie_lire(&v);
		if (v.tv_sec != vie.tv_sec || v.tv_nsec != vie.tv_nsec) {
			vie = v;
			vu = t;
			silence = 0;
			stable = stable && !illisible; /* de nouveau écrit : l'alerte des archives est à refermer */
			illisible = illisible_dit = false;
			noter(true, vie.tv_sec, 0);
		} else {
			silence++;
		}
		if (!stable && essayer && t - debut >= stable_ms && (illisible || silence < muet_s)) {
			stable = refermer(!illisible);
			if (stable)
				p->echecs = 0;
			p->a_dire = p->a_dire && !stable;
		}
		if (silence < muet_s || t - vu < muet_s * 1000)
			continue;
		if (!vie_ecrivable()) {
			if (!illisible)
				mh_error("signe de vie de mh-poller impossible à écrire (%s) : un blocage ne se verrait pas, "
					 "laissé en marche",
					 strerror(errno));
			illisible = true;
			noter(true, 0, 0);
			vu = t;
			silence = 0;
			continue;
		}
		noter(false, 0, 0);
		if (base_repond()) {
			mh_error("mh-poller sans signe de vie depuis %lld s : tué", (long long)muet_s);
			(void)kill(pid, SIGKILL);
			tue = true;
		} else {
			mh_warn("mh-poller sans signe de vie depuis %lld s, la base de données ne répond pas non plus : "
				"laissé en marche",
				(long long)muet_s);
			vu = t;
			silence = 0;
		}
	}
	if (tue)
		snprintf(p->cause, sizeof p->cause, "bloquées, sans signe de vie depuis %lld s", (long long)muet_s);
	else if (WIFSIGNALED(st))
		snprintf(p->cause, sizeof p->cause, "tuées par le signal %d%s", WTERMSIG(st),
			 WTERMSIG(st) == SIGKILL ? ", souvent le manque de mémoire" : "");
	else
		snprintf(p->cause, sizeof p->cause, "code de sortie %d", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
	return 0;
}

static void *garder(void *arg)
{
	(void)arg;
	struct panne p = {0};
	for (;;) {
		struct timespec vie = {0};
		vie_lire(&vie);
		pid_t pid = lancer();
		if (pid > 0) {
			mh_poller_vif = pid;
			/* Relancé après un arrêt : en marche au premier signe de vie, pas avant. */
			noter(p.echecs == 0 || !g.vie[0], 0, 0);
			if (p.a_dire)
				p.a_dire = !signaler(&p, false);
			if (suivre(pid, vie, &p) != 0) {
				g.rc = terminer(pid);
				break;
			}
		} else {
			snprintf(p.cause, sizeof p.cause, "programme non lancé");
		}
		noter(false, 0, 1);
		p.a_dire = true;
		p.echecs++;
		int64_t delai = p.echecs > 8 ? RELANCE_MAX_S : (int64_t)1 << (p.echecs - 1);
		mh_error("mh-poller arrêté (%s) : relance dans %lld s (arrêt n° %u de suite)", p.cause,
			 (long long)delai, p.echecs);
		/* Premier arrêt : relance tout de suite, le nouveau mh-poller envoie l'alerte. */
		if (pid < 0 || p.echecs > 1)
			p.a_dire = !signaler(&p, true);
		if (attendre(delai * 1000))
			break;
	}
	mh_deliv_reset();
	return nullptr;
}

void mh_poller_garder(const mh_config *cfg)
{
	const char *pp = getenv("MH_POLLER");
	if (!pp || !*pp) {
		mh_warn("MH_POLLER absent : tâches de fond (collecte des sessions, sourcetables) non lancées");
		return;
	}
	g.cfg = cfg;
	g.programme = pp;
	if (mh_prive_chemin(cfg, MH_POLLER_VIE, g.vie, sizeof g.vie) != 0)
		g.vie[0] = '\0';
	g.etat = (mh_poller_etat){.voulu = true};
	pthread_condattr_t ca;
	bool attr = pthread_condattr_init(&ca) == 0;
	g.lance = attr && pthread_condattr_setclock(&ca, CLOCK_MONOTONIC) == 0 && pthread_cond_init(&g.cv, &ca) == 0 &&
		  pthread_create(&g.fil, nullptr, garder, nullptr) == 0;
	if (attr)
		pthread_condattr_destroy(&ca);
	if (!g.lance)
		mh_error("mh-poller non lancé (%s) : fil refusé", pp);
}

int mh_poller_arreter(void)
{
	if (!g.lance)
		return 0;
	pthread_mutex_lock(&g.mu);
	g.arret = true;
	pthread_cond_broadcast(&g.cv);
	pthread_mutex_unlock(&g.mu);
	pthread_join(g.fil, nullptr);
	g.lance = false;
	return g.rc;
}
