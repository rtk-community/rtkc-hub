/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Alertes que la base de données n'a pas pu inscrire : voir alertes_directes.h. */
#include "alertes_directes.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "log.h"
#include "notify.h"
#include "sql_rust.h"

#include "mh_common.h"

enum { LIBRE, EN_COURS, ENVOYEE, ECHEC, GROUPEE };
enum { CASES = 8192, PLEIN = CASES * 3 / 4, DESTINATAIRES = 16, REESSAI_S = 60, PERDU_S = 300, PERIMEE_S = 26 * 3600 };

typedef struct {
	unsigned char cle[16]; /* empreinte de la clé */
	int64_t quand, vue; /* dernier envoi ; dernier refus */
	unsigned char etat, rang;
	char source[30], mp[66], message[256];
} entree;

/* Table à adressage ouvert. Tout à zéro : vide. */
typedef struct {
	_Atomic uint32_t n;
	int64_t bases[MH_DIRECTES_BASES_H], machine[MH_DIRECTES_MACHINE_H]; /* instants des derniers envois */
	int64_t groupe, dernier_refus;					    /* message groupé parti ou en attente ; 0 : aucun */
	bool groupe_dit;						    /* parti */
	entree t[CASES];
} registre;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t fini = PTHREAD_COND_INITIALIZER;
static registre *reg;
static int reg_fd = -1;
static mh_config canaux;
static char *destinataires[DESTINATAIRES];
static size_t envois; /* fils d'envoi en cours */
static int groupe_ms = MH_DIRECTES_GROUPE_MS;
static char nom[80]; /* du registre ; vide : module non réglé */

/* Horloge du noyau, la même pour tous les programmes ; jamais 0. */
static int64_t maintenant(void)
{
	struct timespec t;
	clock_gettime(CLOCK_BOOTTIME, &t);
	return (int64_t)t.tv_sec + 1;
}

/* Verrou entre fils, puis entre programmes. */
static void prendre(void)
{
	pthread_mutex_lock(&mu);
	while (reg_fd >= 0 && flock(reg_fd, LOCK_EX) != 0 && errno == EINTR) {
	}
}

static void rendre(void)
{
	if (reg_fd >= 0)
		(void)flock(reg_fd, LOCK_UN);
	pthread_mutex_unlock(&mu);
}

static bool empreinte(const char *s, unsigned char out[16])
{
	unsigned char h[32];
	unsigned n = sizeof h;
	bool ok = EVP_Digest(s, strlen(s), h, &n, EVP_sha256(), nullptr) == 1;
	memcpy(out, h, 16);
	return ok;
}

static size_t place(const unsigned char c[16])
{
	uint64_t v;
	memcpy(&v, c, sizeof v);
	return (size_t)(v % CASES);
}

/* Case de la clé, ou la case libre où la mettre. */
static entree *chercher(const unsigned char c[16])
{
	size_t i = place(c);
	while (reg->t[i].etat != LIBRE && memcmp(reg->t[i].cle, c, 16) != 0)
		i = (i + 1) % CASES;
	return &reg->t[i];
}

static void retirer(entree *e)
{
	size_t trou = (size_t)(e - reg->t);
	for (size_t i = (trou + 1) % CASES; reg->t[i].etat != LIBRE; i = (i + 1) % CASES) {
		size_t d = place(reg->t[i].cle);
		/* L'entrée i peut-elle reculer jusqu'au trou sans passer avant sa place ? */
		if ((i + CASES - d) % CASES >= (i + CASES - trou) % CASES) {
			reg->t[trou] = reg->t[i];
			trou = i;
		}
	}
	reg->t[trou].etat = LIBRE;
	reg->n--;
}

static unsigned char rang(const char *level)
{
	return !strcmp(level, "critical") ? 3 : !strcmp(level, "warning") ? 2 : 1;
}

/* Un registre par base de données : sans identifiant ni mot de passe dans le nom. Créé au premier refus ; avant,
 * regardé seulement (un autre programme a pu le créer). Verrou des fils tenu. */
static registre *ouvrir_ici(bool creer)
{
	if (!*nom)
		return nullptr;
	int fd = open(nom, O_RDWR | (creer ? O_CREAT : 0) | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0 && !creer)
		return nullptr;
	struct stat st;
	void *m = MAP_FAILED;
	/* Place prise d'un coup : une mémoire partagée pleine se voit ici, pas à l'écriture. */
	if (fd >= 0 && flock(fd, LOCK_EX) == 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
	    (st.st_mode & 077) == 0 && (st.st_size == 0 || st.st_size == (off_t)sizeof(registre)) &&
	    posix_fallocate(fd, 0, (off_t)sizeof(registre)) == 0)
		m = mmap(nullptr, sizeof(registre), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m != MAP_FAILED) {
		(void)flock(fd, LOCK_UN);
		reg_fd = fd;
		return m;
	}
	if (fd >= 0)
		close(fd);
	if (!creer)
		return nullptr;
	/* Sans mémoire partagée : la limite vaut pour ce programme seul. */
	m = mmap(nullptr, sizeof(registre), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return m == MAP_FAILED ? nullptr : m;
}

static bool ouvrir(bool creer)
{
	pthread_mutex_lock(&mu);
	if (!reg)
		reg = ouvrir_ici(creer);
	bool ok = reg != nullptr;
	pthread_mutex_unlock(&mu);
	return ok;
}

/* ------------------------------------------------------------------ envoi */

typedef struct {
	char cle[200]; /* « » : message groupé ou de retour */
	char *niveau, *source, *mp, *message;
	bool resolue;
	int attente_ms; /* message groupé : les autres alertes arrivent pendant ce temps */
	char *a[DESTINATAIRES];
} envoi;

static size_t groupees(void)
{
	size_t n = 0;
	prendre();
	for (size_t i = 0; i < CASES; i++)
		n += reg->t[i].etat == GROUPEE;
	rendre();
	return n;
}

static void *envoyer(void *arg)
{
	envoi *e = arg;
	bool vide = false;
	if (e->attente_ms) {
		struct timespec t = {e->attente_ms / 1000, (long)(e->attente_ms % 1000) * 1000000};
		nanosleep(&t, nullptr);
		char m[300];
		size_t n = groupees();
		snprintf(m, sizeof m,
			 n == 1 ? "%zu autre alerte en même temps, non détaillée ici : la base de données n'a plus de place pour "
				  "l'inscrire. Elle sera dans Vigie dès qu'elle en aura"
				: "%zu autres alertes en même temps, non détaillées ici : la base de données n'a plus de place pour "
				  "les inscrire. Elles seront dans Vigie dès qu'elle en aura",
			 n);
		vide = n == 0; /* toutes finies entre-temps : rien à dire */
		free(e->message);
		e->message = strdup(m);
	}
	bool ok = !vide && e->niveau && e->source && e->message &&
		  mh_notifier_administrateurs(&canaux, e->niveau, e->source, e->mp, e->message, e->resolue,
					      !*e->cle && e->resolue ? "fin du message groupé"
								     : "envoyée sans être inscrite : la base de données n'a pas pu l'enregistrer",
					      e->a, DESTINATAIRES);
	if (!ok && !vide)
		mh_warn("alerte non inscrite et non envoyée (aucun canal réglé, ou en panne) : %s", e->message ? e->message : "");
	unsigned char c[16];
	prendre();
	if (*e->cle && !e->resolue && empreinte(e->cle, c)) {
		entree *x = chercher(c);
		if (x->etat == EN_COURS)
			x->etat = ok ? ENVOYEE : ECHEC;
	} else if (!*e->cle && !e->resolue && ok) {
		reg->groupe_dit = true;
	} else if (!*e->cle && !e->resolue) {
		reg->groupe = 0; /* rien n'est parti : à refaire au prochain refus */
		for (size_t i = 0; i < CASES; i++)
			if (reg->t[i].etat == GROUPEE)
				reg->t[i].etat = ECHEC;
	}
	rendre();
	for (int i = 0; i < DESTINATAIRES; i++)
		free(e->a[i]);
	free(e->niveau);
	free(e->source);
	free(e->mp);
	free(e->message);
	free(e);
	pthread_mutex_lock(&mu);
	envois--;
	pthread_cond_broadcast(&fini);
	pthread_mutex_unlock(&mu);
	return nullptr;
}

/* Verrou tenu. L'envoi se fait dans son fil : un canal lent ne retient ni un suivi de base ni une requête. */
static void lancer(const char *cle, const char *level, const char *source, const char *mp, const char *message, bool resolue,
		   int attente_ms)
{
	envoi *e = calloc(1, sizeof *e);
	if (!e)
		return;
	snprintf(e->cle, sizeof e->cle, "%s", cle);
	e->niveau = strdup(level);
	e->source = strdup(source);
	e->mp = mp && *mp ? strdup(mp) : nullptr;
	e->message = strdup(message);
	e->resolue = resolue;
	e->attente_ms = attente_ms;
	for (int i = 0; i < DESTINATAIRES; i++)
		e->a[i] = destinataires[i] ? strdup(destinataires[i]) : nullptr;
	pthread_t fil;
	pthread_attr_t a;
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	envois++;
	if (pthread_create(&fil, &a, envoyer, e) != 0) {
		envois--;
		for (int i = 0; i < DESTINATAIRES; i++)
			free(e->a[i]);
		free(e->niveau);
		free(e->source);
		free(e->mp);
		free(e->message);
		free(e);
	}
	pthread_attr_destroy(&a);
}

/* Un envoi de plus dans l'heure ? Le compte s'il est permis. */
static bool permis(int64_t *t, size_t n, int64_t now)
{
	size_t k = 0;
	for (size_t i = 1; i < n; i++)
		if (t[i] < t[k])
			k = i;
	if (t[k] && now - t[k] < 3600)
		return false;
	t[k] = now;
	return true;
}

/* Verrou tenu : un message pour toutes les alertes qui ne partent pas seules. */
static void grouper(int64_t now)
{
	reg->groupe = now;
	reg->groupe_dit = false;
	lancer("", "critical", "serveur", nullptr, "", false, groupe_ms);
}

void mh_alerte_directe(const char *cle, const char *level, const char *source, const char *mp, const char *message)
{
	unsigned char c[16];
	if (!strcmp(level, "info") || !ouvrir(true) || !empreinte(cle, c))
		return;
	int64_t now = maintenant();
	prendre();
	entree *e = chercher(c);
	bool neuve = e->etat == LIBRE;
	reg->dernier_refus = now;
	/* Programme arrêté pendant un envoi : à refaire. */
	if (e->etat == EN_COURS && now - e->quand >= PERDU_S)
		e->etat = ECHEC;
	if (e->etat == GROUPEE && reg->groupe && !reg->groupe_dit && now - reg->groupe >= PERDU_S)
		grouper(now);
	/* Déjà dite dans cet épisode, à ce niveau ou plus grave. Un envoi que tous les canaux ont raté se refait. */
	if (neuve && reg->n >= PLEIN) {
		/* Alertes d'un instant (sécurité) : personne ne les résout. */
		for (size_t i = 0; i < CASES; i++)
			while (reg->t[i].etat != LIBRE && now - reg->t[i].vue > PERIMEE_S)
				retirer(&reg->t[i]);
		e = chercher(c);
	}
	if (!neuve)
		e->vue = now;
	if (neuve ? reg->n >= PLEIN : e->rang >= rang(level) && !(e->etat == ECHEC && now - e->quand >= REESSAI_S))
		goto fin;
	bool machine = !strncmp(cle, "host:", 5) || !strncmp(cle, "hub:", 4) || !strncmp(cle, "caster:", 7);
	bool seule = machine ? permis(reg->machine, MH_DIRECTES_MACHINE_H, now) : permis(reg->bases, MH_DIRECTES_BASES_H, now);
	if (neuve) {
		memset(e, 0, sizeof *e);
		memcpy(e->cle, c, 16);
		reg->n++;
	}
	e->quand = e->vue = now;
	e->rang = rang(level);
	snprintf(e->source, sizeof e->source, "%s", source);
	snprintf(e->mp, sizeof e->mp, "%s", mp ? mp : "");
	snprintf(e->message, sizeof e->message, "%s", message);
	size_t n = strlen(e->message);
	while (n && message[n] && ((unsigned char)message[n] & 0xc0) == 0x80) /* pas au milieu d'un caractère */
		n--;
	e->message[n] = '\0';
	/* Déjà annoncée seule, ou place dans l'heure : elle part. Sinon elle est dans le message groupé. */
	if (seule) {
		e->etat = EN_COURS;
		lancer(cle, level, source, mp, message, false, 0);
	} else {
		if (e->etat != ENVOYEE)
			e->etat = GROUPEE;
		if (!reg->groupe || now - reg->groupe >= 3600) {
			grouper(now);
		}
	}
fin:
	rendre();
}

/* Registre à regarder pour cette clé ? */
static bool concerne(const char *cle, unsigned char c[16])
{
	return ouvrir(false) && (reg->n || reg->groupe) && empreinte(cle, c);
}

/* Verrou tenu. La base inscrit de nouveau, et plus rien n'est refusé depuis un moment : fin du groupe, dite une fois. */
static void retour(int64_t now)
{
	if (!reg->groupe || (now - reg->dernier_refus) * 1000 < 2 * (int64_t)groupe_ms)
		return;
	reg->groupe = 0;
	lancer("", "critical", "serveur", nullptr, "la base de données inscrit de nouveau les alertes : le détail est dans Vigie", true, 0);
}

int64_t mh_alerte_directe_age(const char *cle)
{
	unsigned char c[16];
	if (!concerne(cle, c))
		return -1;
	prendre();
	const entree *e = chercher(c);
	int64_t age = e->etat == LIBRE ? -1 : maintenant() - e->vue;
	rendre();
	return age;
}

void mh_alerte_directe_finie(const char *cle)
{
	unsigned char c[16];
	if (!concerne(cle, c))
		return;
	prendre();
	entree *e = chercher(c);
	if (e->etat != LIBRE) {
		if (e->etat == ENVOYEE || e->etat == EN_COURS)
			lancer(cle, e->rang == 3 ? "critical" : "warning", e->source, e->mp, e->message, true, 0);
		retirer(e);
	}
	retour(maintenant());
	rendre();
}

/* ------------------------------------------------------------------ crochets de comptes.c */

static void refusee(mh_db *db, const char *cle, const char *level, const char *source, const char *mp, const char *message)
{
	static _Atomic int64_t lues;
	int64_t now = maintenant();
	if (db && (!lues || now - lues >= REESSAI_S)) {
		lues = now;
		mh_alertes_directes_destinataires(db);
	}
	mh_alerte_directe(cle, level, source, mp, message);
}

static char deja_dite(const char *cle, const char *level)
{
	unsigned char c[16];
	if (!concerne(cle, c))
		return 'n';
	prendre();
	const entree *e = chercher(c);
	char d = e->etat == LIBRE || maintenant() - e->vue > PERIMEE_S ? 'n'
		 : e->etat == ECHEC					? 'e'
		 : e->rang < rang(level)				? 'n'
		 : e->etat == GROUPEE					? 'g'
									: 's';
	rendre();
	return d;
}

/* La suite passe par le chemin ordinaire. Envoi encore en cours : gardée, pour le refaire s'il échoue. */
static void inscrite(const char *cle)
{
	unsigned char c[16];
	if (!concerne(cle, c))
		return;
	prendre();
	entree *e = chercher(c);
	if (e->etat != LIBRE && e->etat != EN_COURS)
		retirer(e);
	retour(maintenant());
	rendre();
}

/* ------------------------------------------------------------------ réglage */

const char *mh_alertes_directes_registre(const char *url)
{
	static thread_local char n[80];
	const char *a = url ? strrchr(url, '@') : nullptr;
	unsigned char h[16];
	*n = '\0';
	if (!empreinte(a ? a : url ? url : "", h))
		return n;
	int k = snprintf(n, sizeof n, "/dev/shm/rtkc-alertes-");
	for (size_t i = 0; i < 8; i++, k += 2)
		snprintf(n + k, sizeof n - (size_t)k, "%02x", h[i]);
	return n;
}

void mh_alertes_directes_regler(const mh_config *cfg)
{
	static const mh_alertes_refusees crochets = {refusee, deja_dite, inscrite, mh_alerte_directe_finie};
	char *const *de[] = {&cfg->webhook_url, &cfg->telegram_token, &cfg->telegram_chat_id, &cfg->smtp_url, &cfg->smtp_from};
	char **vers[] = {&canaux.webhook_url, &canaux.telegram_token, &canaux.telegram_chat_id, &canaux.smtp_url, &canaux.smtp_from};
	pthread_mutex_lock(&mu);
	if (!*nom) {
		snprintf(nom, sizeof nom, "%s", mh_alertes_directes_registre(cfg->database_url));
		for (size_t i = 0; i < sizeof de / sizeof *de; i++)
			*vers[i] = *de[i] ? strdup(*de[i]) : nullptr;
		mh_alertes_refus = &crochets;
	}
	pthread_mutex_unlock(&mu);
}

void mh_alertes_directes_destinataires(mh_db *db)
{
	PGresult *r = mh_q(db, SQL_SECURITE_ADMIN_EMAILS, 0, nullptr, nullptr);
	if (mh_db_ok(r)) {
		pthread_mutex_lock(&mu);
		for (int i = 0; i < DESTINATAIRES; i++) {
			free(destinataires[i]);
			destinataires[i] = i < PQntuples(r) ? strdup(PQgetvalue(r, i, 0)) : nullptr;
		}
		pthread_mutex_unlock(&mu);
	}
	PQclear(r);
}

void mh_alertes_directes_attendre(void)
{
	pthread_mutex_lock(&mu);
	while (envois)
		pthread_cond_wait(&fini, &mu);
	pthread_mutex_unlock(&mu);
}

void mh_alertes_directes_delai(int ms)
{
	groupe_ms = ms ? ms : MH_DIRECTES_GROUPE_MS;
}
