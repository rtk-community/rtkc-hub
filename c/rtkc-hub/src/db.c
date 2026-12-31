/*
 * Groupe de connexions libpq borné, requêtes préparées en cache par connexion.
 */
#include "db.h"

#include <errno.h>
#include <pthread.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "log.h"

#include "mh_common.h"

#define STMT_SLOTS 2048 /* le hub Rust compte ≈ 790 requêtes */

struct mh_db {
	PGconn *conn;
	/* Cache des requêtes préparées : adresse du littéral → numéro « s<n> ». */
	const char *sql[STMT_SLOTS];
	unsigned id[STMT_SLOTS];
	unsigned next_id;
	bool in_use, pretee;
	uint64_t pret_us;
	int borne_ms; /* > 0 : délai de chaque requête (mh_db_connect_borne) */
	bool perdue;  /* une requête n'a pas eu sa réponse dans ce délai */
};

struct mh_db_pool {
	char *url;
	unsigned size;
	mh_db **conns; /* size cases ; NULL = pas encore ouverte */
	pthread_mutex_t mu;
	pthread_cond_t cv;
	bool closing;
	mh_attentes_sql attentes;
};

static void notice_quiet(void *arg, const PGresult *res)
{
	(void)arg;
	(void)res; /* avis du serveur (NOTICE) : ignorés, comme sqlx au niveau warn */
}

static int64_t mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Résultat d'une requête envoyée par PQsend… (`envoyee` : sa valeur), attendu `ms` au plus : le
 * dernier résultat, comme PQexec, ou nullptr (base muette ou connexion perdue : à fermer, une
 * réponse tardive serait prise pour celle de la requête suivante). */
static PGresult *attendre_resultat(PGconn *c, int envoyee, int ms)
{
	if (!envoyee)
		return nullptr;
	const int64_t fin = mono_ms() + ms;
	PGresult *dernier = nullptr;
	for (;;) {
		int reste_a_envoyer = PQflush(c);
		if (reste_a_envoyer < 0)
			break;
		if (!reste_a_envoyer && !PQisBusy(c)) {
			PGresult *r = PQgetResult(c);
			if (!r)
				return dernier;
			PQclear(dernier);
			dernier = r;
			continue;
		}
		int64_t reste = fin - mono_ms();
		struct pollfd p = {.fd = PQsocket(c), .events = POLLIN};
		if (reste_a_envoyer)
			p.events |= POLLOUT;
		if (reste <= 0 || p.fd < 0)
			break;
		int n = poll(&p, 1, (int)reste);
		if ((n < 0 && errno != EINTR) || (n > 0 && (p.revents & ~POLLOUT) && !PQconsumeInput(c)))
			break;
	}
	PQclear(dernier);
	return nullptr;
}

/* `delai` : connect_timeout de libpq, en secondes par adresse essayée ; nul : pas de délai. Un délai
 * écrit dans l'adresse l'emporte (développée après). `borne_ms` > 0 : délai de chaque requête. */
static mh_db *open_database(const char *url, const char *delai, int borne_ms, bool restore)
{
	/* libpq développe la première adresse, puis applique la dernière valeur de dbname.
	 * Ne jamais reconstruire l'URL à la main ni accepter un nom de base de l'archive. */
	const char *const cles[] = {"connect_timeout", "dbname", restore ? "dbname" : nullptr, nullptr};
	const char *const valeurs[] = {delai, url, "hub_restauration", nullptr};
	PGconn *c = PQconnectdbParams(cles, valeurs, 1);
	if (!c)
		return nullptr;
	if (PQstatus(c) != CONNECTION_OK) {
		/* Message de libpq sans l'URL (qui contient le mot de passe). */
		char msg[256];
		snprintf(msg, sizeof msg, "%s", PQerrorMessage(c));
		for (char *p = msg; *p; p++)
			if (*p == '\n')
				*p = ' ';
		mh_warn("base injoignable : %s", msg);
		PQfinish(c);
		return nullptr;
	}
	PQsetNoticeReceiver(c, notice_quiet, nullptr);
	/* Mêmes réglages de session que sqlx (sqlx-postgres, connection/establish.rs) : les dates,
	 * les réels et les fonctions sensibles au fuseau rendent la même chose qu'avec le Rust. */
	static const char SET[] = "SET DateStyle TO 'ISO, MDY'; SET TimeZone TO 'UTC'; "
				  "SET extra_float_digits TO 2; SET client_encoding TO 'UTF8'";
	PGresult *set = nullptr;
	if (borne_ms <= 0)
		set = PQexec(c, SET);
	else if (PQsetnonblocking(c, 1) == 0)
		set = attendre_resultat(c, PQsendQuery(c, SET), borne_ms);
	bool set_ok = PQresultStatus(set) == PGRES_COMMAND_OK;
	PQclear(set);
	if (!set_ok) {
		mh_warn("réglages de session PostgreSQL refusés");
		PQfinish(c);
		return nullptr;
	}
	mh_db *db = calloc(1, sizeof *db);
	if (!db) {
		PQfinish(c);
		return nullptr;
	}
	db->conn = c;
	db->borne_ms = borne_ms;
	return db;
}

static mh_db *open_conn(const char *url, const char *delai, int borne_ms)
{
	return open_database(url, delai, borne_ms, false);
}

mh_db *mh_db_connect_restore(const char *url)
{
	return open_database(url, nullptr, 0, true);
}

static void close_conn(mh_db *db)
{
	if (!db)
		return;
	PQfinish(db->conn);
	free(db);
}

mh_db *mh_db_connect_single(const char *url)
{
	return open_conn(url, nullptr, 0);
}

mh_db *mh_db_connect_single_delai(const char *url, unsigned secondes)
{
	char delai[16];
	snprintf(delai, sizeof delai, "%u", secondes);
	return open_conn(url, delai, 0);
}

mh_db *mh_db_connect_borne(const char *url, unsigned secondes)
{
	char delai[16];
	snprintf(delai, sizeof delai, "%u", secondes);
	return open_conn(url, delai, (int)secondes * 1000);
}

bool mh_db_perdue(const mh_db *db)
{
	return db->perdue || PQstatus(db->conn) != CONNECTION_OK;
}

void mh_db_close_single(mh_db *db)
{
	close_conn(db);
}

mh_db_pool *mh_db_pool_open(const char *url, unsigned size)
{
	mh_db_pool *p = calloc(1, sizeof *p);
	if (!p)
		return nullptr;
	p->url = strdup(url);
	p->size = size;
	p->conns = calloc(size, sizeof *p->conns);
	if (!p->url || !p->conns) {
		free(p->url);
		free(p->conns);
		free(p);
		return nullptr;
	}
	pthread_mutex_init(&p->mu, nullptr);
	pthread_cond_init(&p->cv, nullptr);
	unsigned delay = 1;
	for (int attempt = 1; attempt <= 30; attempt++) {
		p->conns[0] = open_conn(url, nullptr, 0);
		if (p->conns[0])
			return p;
		mh_warn("base injoignable (tentative %d/30)", attempt);
		sleep(delay);
		delay = delay * 2 > 10 ? 10 : delay * 2;
	}
	mh_error("base de données injoignable après 30 tentatives");
	mh_db_pool_close(p);
	return nullptr;
}

void mh_db_pool_close(mh_db_pool *p)
{
	if (!p)
		return;
	pthread_mutex_lock(&p->mu);
	p->closing = true;
	pthread_cond_broadcast(&p->cv);
	pthread_mutex_unlock(&p->mu);
	for (unsigned i = 0; i < p->size; i++) {
		if (p->conns[i] && !p->conns[i]->in_use) {
			close_conn(p->conns[i]);
			p->conns[i] = nullptr;
		}
	}
	pthread_mutex_destroy(&p->mu);
	pthread_cond_destroy(&p->cv);
	mh_wipe(p->url, strlen(p->url));
	free(p->url);
	free(p->conns);
	free(p);
}

static mh_db *prendre(mh_db_pool *p, int timeout_ms)
{
	struct timespec dl;
	clock_gettime(CLOCK_REALTIME, &dl);
	dl.tv_sec += timeout_ms / 1000;
	dl.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
	if (dl.tv_nsec >= 1000000000L) {
		dl.tv_sec++;
		dl.tv_nsec -= 1000000000L;
	}
	pthread_mutex_lock(&p->mu);
	for (;;) {
		if (p->closing)
			break;
		/* Une connexion ouverte et libre d'abord, sinon une case vide à ouvrir. */
		int empty = -1;
		for (unsigned i = 0; i < p->size; i++) {
			mh_db *db = p->conns[i];
			if (db && !db->in_use) {
				db->in_use = true;
				pthread_mutex_unlock(&p->mu);
				if (PQstatus(db->conn) != CONNECTION_OK) {
					PQreset(db->conn);
					memset(db->sql, 0, sizeof db->sql);
					PGresult *set = PQexec(db->conn,
							       "SET DateStyle TO 'ISO, MDY'; SET TimeZone TO 'UTC'; "
							       "SET extra_float_digits TO 2; SET client_encoding TO 'UTF8'");
					PQclear(set);
					if (PQstatus(db->conn) != CONNECTION_OK) {
						mh_db_release(p, db);
						return nullptr;
					}
				}
				return db;
			}
			if (!db && empty < 0)
				empty = (int)i;
		}
		if (empty >= 0) {
			/* Case réservée pendant l'ouverture (hors verrou). */
			mh_db placeholder = {0};
			placeholder.in_use = true;
			p->conns[empty] = &placeholder;
			pthread_mutex_unlock(&p->mu);
			mh_db *db = open_conn(p->url, nullptr, 0);
			pthread_mutex_lock(&p->mu);
			p->conns[empty] = db;
			if (db) {
				db->in_use = true;
				pthread_mutex_unlock(&p->mu);
				return db;
			}
			pthread_cond_broadcast(&p->cv);
			break;
		}
		if (pthread_cond_timedwait(&p->cv, &p->mu, &dl) == ETIMEDOUT)
			break;
	}
	pthread_mutex_unlock(&p->mu);
	return nullptr;
}

const mh_attentes_sql *mh_db_attentes(const mh_db_pool *p)
{
	return &p->attentes;
}

/* Inclut la reconnexion éventuelle. Un échec ne démarre aucun prêt. */
mh_db *mh_db_acquire(mh_db_pool *p, int timeout_ms)
{
	uint64_t debut = mh_attentes_us();
	mh_entree(&p->attentes.acquisition);
	mh_db *db = prendre(p, timeout_ms);
	uint64_t fin = mh_attentes_us();
	mh_sortie(&p->attentes.acquisition, debut, fin);
	if (db) {
		db->pretee = true;
		db->pret_us = fin;
		mh_entree(&p->attentes.possession);
	} else
		atomic_fetch_add(&p->attentes.refus, 1);
	return db;
}

void mh_db_release(mh_db_pool *p, mh_db *db)
{
	if (!db)
		return;
	/* Transaction oubliée : annulée avant de rendre la connexion. */
	PGTransactionStatusType ts = PQtransactionStatus(db->conn);
	if (ts == PQTRANS_INTRANS || ts == PQTRANS_INERROR) {
		PGresult *r = PQexec(db->conn, "ROLLBACK");
		PQclear(r);
	}
	pthread_mutex_lock(&p->mu);
	if (db->pretee) {
		db->pretee = false;
		mh_sortie(&p->attentes.possession, db->pret_us, mh_attentes_us());
	}
	db->in_use = false;
	pthread_cond_signal(&p->cv);
	pthread_mutex_unlock(&p->mu);
}

PGconn *mh_db_conn(mh_db *db)
{
	return db->conn;
}

static size_t slot_of(const char *sql)
{
	uintptr_t h = (uintptr_t)sql;
	h ^= h >> 17;
	h *= 0x9e3779b97f4a7c15ULL;
	return (size_t)(h >> 7) % STMT_SLOTS;
}

PGresult *mh_db_exec_(mh_db *db, const char *sql, int n, const char *const *vals, const int *lens,
		      const unsigned *types)
{
	if (db->borne_ms > 0) {
		if (db->perdue)
			return nullptr;
		PGresult *r = attendre_resultat(
			db->conn, PQsendQueryParams(db->conn, sql, n, (const Oid *)types, vals, lens, nullptr, 0),
			db->borne_ms);
		db->perdue = r == nullptr;
		return r;
	}
	size_t s = slot_of(sql), probes = 0;
	while (db->sql[s] && db->sql[s] != sql && probes < STMT_SLOTS) {
		s = (s + 1) % STMT_SLOTS;
		probes++;
	}
	char name[32];
	if (probes >= STMT_SLOTS) {
		/* Cache plein (n'arrive pas avec ≈ 790 requêtes) : requête non nommée. */
		return PQexecParams(db->conn, sql, n, (const Oid *)types, vals, lens, nullptr, 0);
	}
	if (db->sql[s] != sql) {
		snprintf(name, sizeof name, "mh%u", db->next_id);
		PGresult *pr = PQprepare(db->conn, name, sql, n, (const Oid *)types);
		if (PQresultStatus(pr) != PGRES_COMMAND_OK)
			return pr; /* erreur de préparation rendue à l'appelant */
		PQclear(pr);
		db->sql[s] = sql;
		db->id[s] = db->next_id++;
	} else {
		snprintf(name, sizeof name, "mh%u", db->id[s]);
	}
	(void)lens; /* paramètres texte : longueurs inutiles (format texte, zéro final) */
	return PQexecPrepared(db->conn, name, n, vals, nullptr, nullptr, 0);
}

static _Atomic int64_t place_refusee_s; /* horloge monotone ; 0 : jamais */

static int64_t mono_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec + 1;
}

bool mh_db_ok(const PGresult *r)
{
	ExecStatusType s = PQresultStatus(r);
	bool ok = r && (s == PGRES_TUPLES_OK || s == PGRES_COMMAND_OK);
	if (!ok && !strcmp(mh_db_state(r), "53100")) /* disk_full */
		place_refusee_s = mono_s();
	return ok;
}

bool mh_db_place_refusee(void)
{
	int64_t t = place_refusee_s;
	return t && mono_s() - t < 300;
}

const char *mh_db_state(const PGresult *r)
{
	const char *s = r ? PQresultErrorField(r, PG_DIAG_SQLSTATE) : nullptr;
	return s ? s : "";
}

static int simple(mh_db *db, const char *cmd)
{
	PGresult *r = PQexec(db->conn, cmd);
	int ok = mh_db_ok(r) ? 0 : -1;
	PQclear(r);
	return ok;
}

int mh_db_begin(mh_db *db)
{
	return simple(db, "BEGIN");
}

int mh_db_commit(mh_db *db)
{
	return simple(db, "COMMIT");
}

void mh_db_rollback(mh_db *db)
{
	simple(db, "ROLLBACK");
}

PGresult *mh_db_exec_script(mh_db *db, const char *script)
{
	return PQexec(db->conn, script);
}

int64_t mh_db_i64(const PGresult *r, int row, int col)
{
	if (PQgetisnull(r, row, col))
		return 0;
	return strtoll(PQgetvalue(r, row, col), nullptr, 10);
}

bool mh_db_bool(const PGresult *r, int row, int col)
{
	return !PQgetisnull(r, row, col) && PQgetvalue(r, row, col)[0] == 't';
}

void mh_pg_text_array(char *const *v, const size_t *len, size_t n, mh_buf *out)
{
	mh_buf_putc(out, '{');
	for (size_t i = 0; i < n; i++) {
		if (i)
			mh_buf_putc(out, ',');
		mh_buf_putc(out, '"');
		for (size_t k = 0; k < len[i]; k++) {
			char ch = v[i][k];
			if (ch == '"' || ch == '\\')
				mh_buf_putc(out, '\\');
			mh_buf_putc(out, ch);
		}
		mh_buf_putc(out, '"');
	}
	mh_buf_putc(out, '}');
}

void mh_pg_i64_array(const int64_t *v, size_t n, mh_buf *out)
{
	mh_buf_putc(out, '{');
	for (size_t i = 0; i < n; i++)
		mh_buf_putf(out, "%s%" PRId64, i ? "," : "", v[i]);
	mh_buf_putc(out, '}');
}

/* ---- écoute des événements (LISTEN / NOTIFY) ---- */

int mh_db_listen(mh_db *db)
{
	PGresult *r = mh_q(db, "LISTEN hub_events", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok ? 0 : -1;
}

int mh_db_socket(mh_db *db)
{
	return PQsocket(db->conn);
}

int mh_db_notifications(mh_db *db, void (*cb)(const char *payload, void *arg), void *arg)
{
	if (!PQconsumeInput(db->conn))
		return -1;
	PGnotify *n;
	while ((n = PQnotifies(db->conn))) {
		cb(n->extra ? n->extra : "", arg);
		PQfreemem(n);
	}
	return PQstatus(db->conn) == CONNECTION_OK ? 0 : -1;
}
