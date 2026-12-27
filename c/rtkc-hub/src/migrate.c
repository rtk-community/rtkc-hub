/*
 * Migrations SQL compatibles sqlx 0.9 (sqlx-core/src/migrate, sqlx-postgres/src/migrate.rs).
 *
 * Les fichiers de crates/hub/migrations sont lus TELS QUELS (jamais réécrits) et suivis dans la
 * même table que sqlx (_sqlx_migrations : version, description, installed_on, success, checksum
 * SHA-384 du fichier, execution_time en nanosecondes). Hub Rust et hub C peuvent donc alterner
 * sur la même base : chacun reconnaît ce que l'autre a appliqué, et refuse de démarrer devant une
 * migration inconnue, modifiée (empreinte différente) ou restée en échec, comme sqlx.
 */
#include "migrate.h"

#include <dirent.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "buf.h"
#include "log.h"

#include "mh_common.h"

typedef struct {
	int64_t version;
	char *description;
	char *sql;
	size_t sql_len;
	unsigned char checksum[48];
	bool no_tx;
	bool down;
} migration;

static void free_migrations(migration *m, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		free(m[i].description);
		free(m[i].sql);
	}
	free(m);
}

static int cmp_mig(const void *a, const void *b)
{
	const migration *x = a, *y = b;
	if (x->version != y->version)
		return x->version < y->version ? -1 : 1;
	/* À version égale, sqlx trie aussi par type ; « simple » avant « down ». */
	return (int)x->down - (int)y->down;
}

static bool ends_with(const char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);
	return a >= b && !strcmp(s + a - b, suf);
}

static int read_file(const char *path, char **out, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	mh_buf b;
	mh_buf_init(&b, 64 * 1024 * 1024);
	char tmp[65536];
	size_t r;
	int rc = 0;
	while ((r = fread(tmp, 1, sizeof tmp, f)) > 0)
	{
		mh_buf_put(&b, tmp, r);
		if (mh_buf_failed(&b)) {
			rc = -1;
			break;
		}
	}
	if (ferror(f))
		rc = -1;
	fclose(f);
	if (rc != 0 || !b.data) {
		mh_buf_free(&b);
		if (rc == 0) {
			*out = strdup("");
			*len = 0;
			return *out ? 0 : -1;
		}
		return -1;
	}
	*out = mh_buf_steal(&b, len);
	return 0;
}

/* sqlx : resolve_blocking. Rend le nombre de migrations, -1 en cas d'erreur. */
static long load(const char *dir, migration **out, char *err, size_t errlen)
{
	DIR *d = opendir(dir);
	if (!d) {
		snprintf(err, errlen, "dossier des migrations illisible : %s", dir);
		return -1;
	}
	migration *v = nullptr;
	size_t n = 0;
	struct dirent *e;
	long rc = 0;
	while ((e = readdir(d))) {
		char path[4096];
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
			continue;
		const char *us = strchr(e->d_name, '_');
		if (!us || !ends_with(us + 1, ".sql"))
			continue;
		/* version : entier i64 (Rust str::parse, « + » permis) */
		char vs[32];
		size_t vl = (size_t)(us - e->d_name);
		if (vl == 0 || vl >= sizeof vs) {
			snprintf(err, errlen, "nom de migration illisible : %s", e->d_name);
			rc = -1;
			break;
		}
		memcpy(vs, e->d_name, vl);
		vs[vl] = '\0';
		char *endp;
		long long ver = strtoll(vs[0] == '+' ? vs + 1 : vs, &endp, 10);
		if (*endp || vs[0] == '-' || vs[0] == ' ' || (vs[0] == '+' && vs[1] == '-')) {
			snprintf(err, errlen, "nom de migration illisible : %s", e->d_name);
			rc = -1;
			break;
		}
		migration m = {0};
		m.version = ver;
		const char *rest = us + 1;
		size_t dl;
		if (ends_with(rest, ".down.sql")) {
			m.down = true;
			dl = strlen(rest) - strlen(".down.sql");
		} else if (ends_with(rest, ".up.sql")) {
			dl = strlen(rest) - strlen(".up.sql");
		} else {
			dl = strlen(rest) - strlen(".sql");
		}
		m.description = malloc(dl + 1);
		if (!m.description) {
			rc = -1;
			break;
		}
		for (size_t i = 0; i < dl; i++)
			m.description[i] = rest[i] == '_' ? ' ' : rest[i];
		m.description[dl] = '\0';
		if (read_file(path, &m.sql, &m.sql_len) != 0) {
			snprintf(err, errlen, "migration illisible : %s", e->d_name);
			free(m.description);
			rc = -1;
			break;
		}
		m.no_tx = !strncmp(m.sql, "-- no-transaction", 17);
		unsigned int hl = 0;
		if (EVP_Digest(m.sql, m.sql_len, m.checksum, &hl, EVP_sha384(), nullptr) != 1 || hl != 48) {
			free(m.description);
			free(m.sql);
			rc = -1;
			break;
		}
		migration *nv = realloc(v, (n + 1) * sizeof *nv);
		if (!nv) {
			free(m.description);
			free(m.sql);
			rc = -1;
			break;
		}
		v = nv;
		v[n++] = m;
	}
	closedir(d);
	if (rc != 0) {
		free_migrations(v, n);
		return -1;
	}
	qsort(v, n, sizeof *v, cmp_mig);
	*out = v;
	return (long)n;
}

static uint32_t crc32_iso_hdlc(const unsigned char *p, size_t n)
{
	uint32_t c = 0xffffffffu;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
	}
	return ~c;
}

static void hex(const unsigned char *d, size_t n, char *out)
{
	static const char h[] = "0123456789abcdef";
	out[0] = '\\';
	out[1] = 'x';
	for (size_t i = 0; i < n; i++) {
		out[2 + 2 * i] = h[d[i] >> 4];
		out[3 + 2 * i] = h[d[i] & 15];
	}
	out[2 + 2 * n] = '\0';
}

static int unhex(const char *s, unsigned char *out, size_t cap, size_t *len)
{
	if (strncmp(s, "\\x", 2) != 0)
		return -1;
	s += 2;
	size_t n = strlen(s);
	if (n % 2 || n / 2 > cap)
		return -1;
	for (size_t i = 0; i < n / 2; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1)
			return -1;
		out[i] = (unsigned char)v;
	}
	*len = n / 2;
	return 0;
}

static int64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

#define FAIL(...)                                                                                  \
	do {                                                                                       \
		snprintf(err, errlen, __VA_ARGS__);                                                \
		goto out;                                                                          \
	} while (0)

enum mode_migration { NORMAL, PREPARER, COMPLETER };

static int migrer(const char *url, const char *dir, bool apply, enum mode_migration mode, int64_t version,
		  char *err, size_t errlen)
{
	migration *m = nullptr;
	long n = load(dir, &m, err, errlen);
	if (n < 0)
		return -1;
	int rc = -1;
	bool locked = false;
	char lock_s[32] = "";
	PGresult *r = nullptr;
	mh_db *db = mode == NORMAL ? mh_db_connect_single(url) : mh_db_connect_restore(url);
	if (!db)
		FAIL("base injoignable pour les migrations");

	/* Verrou consultatif de sqlx : 0x3d32ad9e × CRC-32 du nom de la base. */
	r = mh_q(db, "SELECT current_database()", 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		FAIL("migrations : nom de la base illisible");
	const char *dbname = PQgetvalue(r, 0, 0);
	if (mode != NORMAL && strcmp(dbname, "hub_restauration"))
		FAIL("migrations : base provisoire attendue");
	int64_t lock_id = (int64_t)0x3d32ad9e * (int64_t)crc32_iso_hdlc((const unsigned char *)dbname,
								      strlen(dbname));
	PQclear(r);
	snprintf(lock_s, sizeof lock_s, "%lld", (long long)lock_id);
	const char *lv[1] = {lock_s};
	r = mh_q(db, "SELECT pg_advisory_lock($1)", 1, lv, nullptr);
	if (!mh_db_ok(r))
		FAIL("migrations : verrou refusé (%s)", mh_db_state(r));
	PQclear(r);
	locked = true;

	r = mh_db_exec_script(db, "\nCREATE TABLE IF NOT EXISTS _sqlx_migrations (\n"
				  "    version BIGINT PRIMARY KEY,\n"
				  "    description TEXT NOT NULL,\n"
				  "    installed_on TIMESTAMPTZ NOT NULL DEFAULT now(),\n"
				  "    success BOOLEAN NOT NULL,\n"
				  "    checksum BYTEA NOT NULL,\n"
				  "    execution_time BIGINT NOT NULL\n"
				  ");\n                ");
	if (!mh_db_ok(r))
		FAIL("migrations : table de suivi (%s)", mh_db_state(r));
	PQclear(r);

	r = mh_q(db,
		 "SELECT version FROM _sqlx_migrations WHERE success = false ORDER BY version LIMIT 1",
		 0, nullptr, nullptr);
	if (!mh_db_ok(r))
		FAIL("migrations : lecture de la table de suivi");
	if (PQntuples(r) > 0)
		FAIL("migration %s restée en échec (base « sale ») : à réparer à la main",
		     PQgetvalue(r, 0, 0));
	PQclear(r);

	r = mh_q(db, "SELECT version, checksum FROM _sqlx_migrations ORDER BY version", 0, nullptr, nullptr);
	if (!mh_db_ok(r))
		FAIL("migrations : lecture de la table de suivi");
	int applied = PQntuples(r);
	if (mode != NORMAL) {
		/* Une version peut être absente de la numérotation locale. Comparer les
		 * lignes dans l'ordre, et non leur seul maximum ou leur seul nombre. */
		int prefixe = 0;
		bool connue = false;
		for (long k = 0; k < n; k++) {
			if (m[k].down || m[k].version > version)
				continue;
			if (mode == COMPLETER) {
				if (prefixe >= applied || mh_db_i64(r, prefixe, 0) != m[k].version)
					FAIL("migrations : historique de la copie incomplet ou incompatible");
				prefixe++;
			}
			connue = m[k].version == version;
		}
		if (!connue || prefixe != applied)
			FAIL("migrations : version ou historique de la copie incompatible");
	}
	for (int i = 0; i < applied; i++) {
		int64_t v = mh_db_i64(r, i, 0);
		const migration *found = nullptr;
		for (long k = 0; k < n; k++)
			if (m[k].version == v && !m[k].down)
				found = &m[k];
		if (!found)
			FAIL("migration %lld appliquée à la base mais absente de %s (hub plus ancien "
			     "que la base ?)",
			     (long long)v, dir);
		unsigned char ck[64];
		size_t ckl;
		if (unhex(PQgetvalue(r, i, 1), ck, sizeof ck, &ckl) != 0 || ckl != 48 ||
		    memcmp(ck, found->checksum, 48) != 0)
			FAIL("migration %lld : empreinte différente de celle appliquée (fichier "
			     "modifié ?)",
			     (long long)v);
	}
	/* Versions déjà appliquées, pour la suite. */
	int64_t *done = calloc((size_t)applied + 1, sizeof *done);
	if (!done)
		FAIL("mémoire");
	for (int i = 0; i < applied; i++)
		done[i] = mh_db_i64(r, i, 0);
	PQclear(r);
	r = nullptr;

	int todo = 0;
	for (long k = 0; k < n; k++) {
		if (m[k].down || (mode == PREPARER && m[k].version > version))
			continue;
		bool is_done = false;
		for (int i = 0; i < applied; i++)
			is_done = is_done || done[i] == m[k].version;
		if (is_done)
			continue;
		todo++;
		if (!apply) {
			free(done);
			FAIL("migration %lld (%s) non appliquée", (long long)m[k].version,
			     m[k].description);
		}
		int64_t t0 = now_ns();
		if (!m[k].no_tx && mh_db_begin(db) != 0) {
			free(done);
			FAIL("migration %lld : BEGIN refusé", (long long)m[k].version);
		}
		r = mh_db_exec_script(db, m[k].sql);
		if (!mh_db_ok(r)) {
			char msg[300];
			snprintf(msg, sizeof msg, "%s", PQresultErrorMessage(r));
			for (char *p = msg; *p; p++)
				if (*p == '\n')
					*p = ' ';
			if (!m[k].no_tx)
				mh_db_rollback(db);
			free(done);
			FAIL("migration %lld échouée : %s", (long long)m[k].version, msg);
		}
		PQclear(r);
		char vs[32], ck[2 + 96 + 1];
		snprintf(vs, sizeof vs, "%lld", (long long)m[k].version);
		hex(m[k].checksum, 48, ck);
		const char *iv[3] = {vs, m[k].description, ck};
		r = mh_q(db,
			 "\n    INSERT INTO _sqlx_migrations ( version, description, success, checksum, "
			 "execution_time )\n    VALUES ( $1, $2, TRUE, $3, -1 )\n                ",
			 3, iv, nullptr);
		if (!mh_db_ok(r)) {
			if (!m[k].no_tx)
				mh_db_rollback(db);
			free(done);
			FAIL("migration %lld : suivi non écrit (%s)", (long long)m[k].version,
			     mh_db_state(r));
		}
		PQclear(r);
		r = nullptr;
		if (!m[k].no_tx && mh_db_commit(db) != 0) {
			free(done);
			FAIL("migration %lld : COMMIT refusé", (long long)m[k].version);
		}
		char es[32];
		snprintf(es, sizeof es, "%lld", (long long)(now_ns() - t0));
		const char *uv[2] = {es, vs};
		r = mh_q(db, "\n    UPDATE _sqlx_migrations\n    SET execution_time = $1\n    WHERE version = $2\n                ",
			 2, uv, nullptr);
		PQclear(r);
		r = nullptr;
		mh_info("migration %lld appliquée (%s)", (long long)m[k].version, m[k].description);
	}
	free(done);
	mh_info("migrations à jour : %ld connues, %d appliquées maintenant", n, todo);
	rc = 0;
out:
	PQclear(r);
	if (locked && db) {
		const char *lv2[1] = {lock_s};
		PGresult *u = mh_q(db, "SELECT pg_advisory_unlock($1)", 1, lv2, nullptr);
		PQclear(u);
	}
	mh_db_close_single(db);
	free_migrations(m, n > 0 ? (size_t)n : 0);
	return rc;
}

int mh_migrate(const char *url, const char *dir, bool apply, char *err, size_t errlen)
{
	return migrer(url, dir, apply, NORMAL, 0, err, errlen);
}

int mh_migrate_restore(const char *url, const char *dir, int64_t version, bool prepare, char *err, size_t errlen)
{
	return migrer(url, dir, true, prepare ? PREPARER : COMPLETER, version, err, errlen);
}
