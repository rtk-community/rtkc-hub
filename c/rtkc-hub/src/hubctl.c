/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-hubctl : outil d'exploitation en ligne de commande du hub C, équivalent de
 * crates/hub/src/bin/hubctl.rs (dans le conteneur du back-office) :
 *
 *   hubctl migrate                         applique les migrations
 *   hubctl user add <nom> <rôle> [mdp]     crée un compte (rôle : admin, operator, owner, viewer)
 *   hubctl user passwd <nom> <mdp>         change un mot de passe
 *   hubctl user totp-off <nom>             retire la double authentification (téléphone perdu)
 *   hubctl reset-password <nom> [--generer] mot de passe oublié : nouveau mot de passe demandé
 *                                          sans écho (ou généré et affiché une fois), sessions
 *                                          du compte déconnectées
 *   hubctl import-bases [--apply]          vérifie un TSV sur stdin puis, sur demande, crée les bases
 *   hubctl caster-sync                     régénère sourcetable.dat / source.auth et recharge le caster
 *   hubctl purge                           purge les séries au-delà de la rétention
 *   hubctl check                           vérifie base de données et caster (code 1 si l'un des
 *                                          deux ne répond pas ; le Rust rendait 0 pour le caster)
 *   hubctl failover-status                 lit le rapport local, sans base de données
 *   hubctl failover status | promote <génération> | rejoin <génération>
 *
 * Même ordre que le Rust : baux de stockage, commandes de bascule (sans base), configuration,
 * base (2 connexions, 30 tentatives), puis la commande. Sorties identiques : stdout, stderr
 * (« Error: » suivi de l'erreur comme anyhow l'écrit en {:?}, code 1 ; usage, code 2). Aucun
 * journal : le Rust n'installe pas de tracing dans hubctl.
 *
 * Secrets : les mots de passe saisis ou tirés et leur empreinte sont effacés après usage
 * (mh_wipe) ; un mot de passe généré n'est écrit qu'une fois, sur stdout, comme le Rust.
 */
#include <errno.h>
#include <inttypes.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "castercfg.h"
#include "comptes.h"
#include "config.h"
#include "db.h"
#include "http.h"
#include "json.h"
#include "local_ctl.h"
#include "log.h"
#include "mapi.h"
#include "mh_auth.h"
#include "migrate.h"
#include "rapport_qualite_db.h"
#include "reprise_bases.h"
#include "sql_rust.h"
#include "storage_lease.h"
#include "text.h"
#include "watch.h"

#include "mh_common.h"

static const char USAGE[] =
	"usage : hubctl migrate | user add <nom> <rôle> [mdp] | user passwd <nom> <mdp> | user totp-off "
	"<nom> | reset-password <nom> [--generer] | caster-sync | purge | check | failover-status";

/* Sortie d'erreur de main() -> anyhow::Result : « Error: {:?} » puis code 1. `cause` : la source
 * (anyhow l'écrit sous « Caused by: »), ou nullptr. */
static int fail2(const char *msg, const char *cause)
{
	if (cause)
		fprintf(stderr, "Error: %s\n\nCaused by:\n    %s\n", msg, cause);
	else
		fprintf(stderr, "Error: %s\n", msg);
	return 1;
}

static int fail(const char *msg)
{
	return fail2(msg, nullptr);
}

__attribute__((format(printf, 1, 2))) static int failf(const char *fmt, ...)
{
	char m[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m, sizeof m, fmt, ap);
	va_end(ap);
	return fail(m);
}

/* Erreur sqlx d'une requête : Database (« error returned from database: <message> at line <L> »,
 * source PgDatabaseError) ; sans réponse du serveur, Io (« error communicating with database »). */
static int fail_db(const PGresult *r, mh_db *db)
{
	const char *m = r ? PQresultErrorField(r, PG_DIAG_MESSAGE_PRIMARY) : nullptr;
	if (!m) {
		char io[512];
		snprintf(io, sizeof io, "%s", PQerrorMessage(mh_db_conn(db)));
		size_t n = strlen(io);
		while (n && (io[n - 1] == '\n' || io[n - 1] == ' '))
			io[--n] = 0;
		char top[700];
		snprintf(top, sizeof top, "error communicating with database: %s", io);
		return fail2(top, io);
	}
	const char *line = PQresultErrorField(r, PG_DIAG_SOURCE_LINE);
	char cause[2048], top[2200];
	snprintf(cause, sizeof cause, "%s%s%s", m, line ? " at line " : "", line ? line : "");
	snprintf(top, sizeof top, "error returned from database: %s", cause);
	return fail2(top, cause);
}

/* u64::from_str : 0, ou le texte de ParseIntError. */
static const char *parse_u64(const char *s, uint64_t *out)
{
	size_t n = strlen(s);
	if (n == 0)
		return "cannot parse integer from empty string";
	if ((s[0] == '+' || s[0] == '-') && n == 1)
		return "invalid digit found in string";
	if (s[0] == '+') {
		s++;
		n--;
	}
	uint64_t v = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < '0' || c > '9')
			return "invalid digit found in string";
		uint64_t m;
		if (ckd_mul(&m, v, 10u) || ckd_add(&v, m, (uint64_t)(c - '0')))
			return "number too large to fit in target type";
	}
	*out = v;
	return nullptr;
}

/* serde_json::to_string_pretty d'une valeur, écrite sur stdout suivie d'un saut de ligne. */
static int print_pretty_value(const json_t *v)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = mh_json_dump_pretty(v, &b);
	if (rc == 0)
		printf("%.*s\n", (int)b.len, b.data ? b.data : "");
	mh_buf_free(&b);
	return rc;
}

/* failover_control::request : commande validée, envoyée au contrôleur local. */
static int failover(const char *command, const char *generation)
{
	char body[128];
	if (generation) {
		uint64_t g = 0;
		const char *e = parse_u64(generation, &g);
		if (e)
			return fail(e);
		snprintf(body, sizeof body, "{\"command\":\"%s\",\"expected_generation\":%" PRIu64 "}", command, g);
	} else {
		snprintf(body, sizeof body, "{\"command\":\"%s\"}", command);
	}
	char err[1024];
	json_t *reply = nullptr;
	if (mh_local_request_text("FAILOVER_CONTROL_SOCKET", body, strlen(body), &reply, err, sizeof err) != 0)
		return fail(err);
	int rc = print_pretty_value(reply);
	json_decref(reply);
	return rc == 0 ? 0 : fail("serialization failed");
}

/* redundancy::configured_status, écrit comme to_string_pretty (ordre des champs de Status). */
static int failover_status_file(void)
{
	mh_buf c, p;
	mh_buf_init(&c, 0);
	mh_buf_init(&p, 0);
	mh_redundancy_status(&c);
	int rc = mh_buf_failed(&c) ? -1 : mh_json_text_pretty(c.data ? c.data : "", c.len, &p);
	if (rc == 0)
		printf("%.*s\n", (int)p.len, p.data ? p.data : "");
	mh_buf_free(&c);
	mh_buf_free(&p);
	return rc == 0 ? 0 : fail("serialization failed");
}

/* read_masked : saisie sans écho sur le terminal. 1 et la ligne (sans les \r et \n de la fin,
 * non vide) dans `out` ; 0 sans terminal ou pour une ligne vide (None) ; -1 et le message de
 * std::io (« stream did not contain valid UTF-8 ») dans `err`. */
static int read_masked(const char *prompt, mh_buf *out, char *err, size_t el)
{
	if (!isatty(STDIN_FILENO))
		return 0;
	fputs(prompt, stderr);
	fflush(stderr);
	struct termios old, quiet;
	bool saved = tcgetattr(STDIN_FILENO, &old) == 0;
	if (saved) {
		quiet = old;
		quiet.c_lflag &= ~(tcflag_t)ECHO;
		if (tcsetattr(STDIN_FILENO, TCSANOW, &quiet) != 0) {
			/* comme le Rust, dont le résultat de tcsetattr n'est pas lu */
		}
	}
	/* read_line : jusqu'au saut de ligne compris ou la fin ; une ligne de terminal tient en
	 * 4 096 octets (discipline de ligne), le plafond n'est jamais atteint par une saisie. */
	mh_buf line;
	mh_buf_init(&line, 1u << 20);
	int c, e = 0;
	while ((c = getchar()) != EOF) {
		mh_buf_putc(&line, (char)c);
		if (c == '\n')
			break;
	}
	if (ferror(stdin))
		e = errno ? errno : EIO;
	if (saved && tcsetattr(STDIN_FILENO, TCSANOW, &old) != 0) {
		/* idem */
	}
	fputc('\n', stderr);
	int rc;
	if (e) {
		snprintf(err, el, "%s (os error %d)", strerror(e), e);
		rc = -1;
	} else if (mh_buf_failed(&line)) {
		snprintf(err, el, "%s (os error %d)", strerror(ENOMEM), ENOMEM);
		rc = -1;
	} else if (!mh_utf8_valid(line.data ? line.data : "", line.len)) {
		snprintf(err, el, "stream did not contain valid UTF-8");
		rc = -1;
	} else {
		size_t n = line.len;
		while (n && (line.data[n - 1] == '\r' || line.data[n - 1] == '\n'))
			n--;
		rc = n > 0;
		if (rc)
			mh_buf_put(out, line.data, n);
	}
	if (line.data)
		mh_wipe(line.data, line.len);
	mh_buf_free(&line);
	if (rc == 1 && mh_buf_failed(out)) {
		snprintf(err, el, "%s (os error %d)", strerror(ENOMEM), ENOMEM);
		rc = -1;
	}
	return rc;
}

static void wipe_buf(mh_buf *b)
{
	if (b->data)
		mh_wipe(b->data, b->len);
	mh_buf_free(b);
}

/* securite::reset_password_local : nouveau mot de passe, compte réactivé, toutes ses sessions
 * déconnectées, liens de courriel encore ouverts annulés, alerte. 0, ou le code de sortie. */
static int reset_password_local(mh_db *db, const mh_config *cfg, const char *name, const char *pw)
{
	if (mh_utf8_chars(pw, strlen(pw)) < 10)
		return fail("10 caractères minimum");
	char hash[MH_PHC_MAX];
	if (mh_password_hash(pw, strlen(pw), hash) != 0)
		return fail("argon2 : hachage impossible");
	const char *v[2] = {name, hash};
	PGresult *r = mh_q(db, SQL_RESET_PASSWORD_LOCAL, 2, v, nullptr);
	mh_wipe(hash, sizeof hash);
	if (!mh_db_ok(r)) {
		int x = fail_db(r, db);
		PQclear(r);
		return x;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		return failf("compte %s introuvable", name);
	}
	char id[32];
	snprintf(id, sizeof id, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	const char *vi[1] = {id};
	r = mh_q(db, SQL_SESSIONS_REVOKE_ALL, 1, vi, nullptr);
	if (!mh_db_ok(r)) {
		int x = fail_db(r, db);
		PQclear(r);
		return x;
	}
	PQclear(r);
	r = mh_q(db, SQL_RESET_PASSWORD_LOCAL_LINKS, 1, vi, nullptr);
	if (!mh_db_ok(r)) {
		int x = fail_db(r, db);
		PQclear(r);
		return x;
	}
	PQclear(r);
	/* logins().success(…) : le limiteur de connexions est en mémoire, neuf dans ce programme ;
	 * tracing::warn! : muet (aucun journal installé). */
	mh_buf key, msg;
	mh_buf_init(&key, 0);
	mh_buf_init(&msg, 0);
	mh_buf_putf(&key, "reinitialisation-locale:%s:%lld", id, (long long)time(nullptr));
	mh_buf_putf(&msg,
		    "Mot de passe du compte n° %s réinitialisé sur la machine du hub ; toutes ses sessions sont "
		    "déconnectées. Cause probable : mot de passe oublié. Que faire : si personne ne l'a fait, "
		    "quelqu'un a la main sur la machine elle-même (SSH, console) : changez les accès SSH.",
		    id);
	if (!mh_buf_failed(&key) && !mh_buf_failed(&msg))
		mh_securite_alerte_cfg(cfg, db, key.data, "warning", msg.data);
	mh_buf_free(&key);
	mh_buf_free(&msg);
	return 0;
}

static bool eq(const char *a, const char *b)
{
	return !strcmp(a, b);
}

/* Les commandes qui demandent la base (après Config::from_env et db::connect). */
static int with_db(int n, char **a, mh_db *db, const mh_config *cfg)
{
	char err[2048] = "";
	if (n == 1 && eq(a[0], "migrate")) {
		if (mh_migrate(cfg->database_url, cfg->migrations_dir, true, err, sizeof err) != 0)
			return fail(err);
		puts("migrations appliquées");
		return 0;
	}
	if (n >= 4 && eq(a[0], "user") && eq(a[1], "add")) {
		mh_role role = mh_role_parse(a[3], strlen(a[3]));
		if (role == MH_ROLE_NONE)
			return fail("rôle inconnu");
		char gen[17];
		const char *pw = a[4 < n ? 4 : 3];
		if (n == 4) {
			if (mh_random_token(gen, 16) != 0)
				return fail("aléa du système indisponible");
			pw = gen;
		}
		char hash[MH_PHC_MAX];
		if (mh_password_hash(pw, strlen(pw), hash) != 0)
			return fail("argon2 : hachage impossible");
		const char *v[3] = {a[2], hash, mh_role_str(role)};
		PGresult *r = mh_q(db, SQL_HUBCTL_USER_ADD, 3, v, nullptr);
		mh_wipe(hash, sizeof hash);
		int rc = 0;
		if (!mh_db_ok(r))
			rc = fail_db(r, db);
		else
			printf("compte %s (%s) créé, mot de passe : %s\n", a[2], mh_role_str(role), pw);
		PQclear(r);
		mh_wipe(gen, sizeof gen);
		return rc;
	}
	if (n == 4 && eq(a[0], "user") && eq(a[1], "passwd")) {
		int rc = reset_password_local(db, cfg, a[2], a[3]);
		if (rc == 0)
			printf("mot de passe de %s changé ; ses sessions sont déconnectées\n", a[2]);
		return rc;
	}
	if (n >= 2 && eq(a[0], "reset-password")) {
		const char *name = a[1];
		bool generate = false;
		for (int i = 2; i < n; i++)
			generate |= eq(a[i], "--generer");
		mh_buf p, again;
		mh_buf_init(&p, 0);
		mh_buf_init(&again, 0);
		char pw[21] = "";
		bool shown;
		int rc = 0;
		/* match (generate, read_masked(…)?) : la saisie est demandée même avec --generer */
		int m = read_masked("Nouveau mot de passe (10 caractères au moins) : ", &p, err, sizeof err);
		if (m < 0) {
			rc = fail(err);
			goto rp_out;
		}
		if (!generate && m == 1) {
			int m2 = read_masked("Encore une fois : ", &again, err, sizeof err);
			if (m2 < 0) {
				rc = fail(err);
				goto rp_out;
			}
			if (p.len != again.len || memcmp(p.data, again.data ? again.data : "", p.len) != 0) {
				rc = fail("les deux saisies diffèrent : rien n'a changé");
				goto rp_out;
			}
			mh_buf_putc(&p, 0); /* chaîne terminée (sans compter dans la longueur) */
			if (mh_buf_failed(&p)) {
				rc = fail("mémoire épuisée");
				goto rp_out;
			}
			p.len--;
			shown = false;
		} else {
			if (mh_random_token(pw, 20) != 0) {
				rc = fail("aléa du système indisponible");
				goto rp_out;
			}
			shown = true;
		}
		rc = reset_password_local(db, cfg, name, shown ? pw : p.data);
		if (rc == 0) {
			if (shown) {
				printf("mot de passe de %s remplacé : %s\n", name, pw);
				puts("(affiché une seule fois : notez-le, puis changez-le dans « Mon compte »)");
			} else {
				printf("mot de passe de %s remplacé\n", name);
			}
			printf("toutes les sessions de %s sont déconnectées ; l'action est journalisée\n", name);
		}
	rp_out:
		mh_wipe(pw, sizeof pw);
		wipe_buf(&p);
		wipe_buf(&again);
		return rc;
	}
	if (n == 3 && eq(a[0], "user") && eq(a[1], "totp-off")) {
		/* Accès à la machine = dernier recours quand le téléphone et les codes de secours sont
		 * perdus. */
		const char *v[1] = {a[2]};
		PGresult *r = mh_q(db, SQL_HUBCTL_TOTP_OFF, 1, v, nullptr);
		if (!mh_db_ok(r)) {
			int x = fail_db(r, db);
			PQclear(r);
			return x;
		}
		if (PQntuples(r) == 0) {
			PQclear(r);
			return failf("compte %s introuvable", a[2]);
		}
		char id[32];
		snprintf(id, sizeof id, "%s", PQgetvalue(r, 0, 0));
		PQclear(r);
		const char *vi[1] = {id};
		r = mh_q(db, SQL_HUBCTL_TOTP_OFF_CODES, 1, vi, nullptr);
		if (!mh_db_ok(r)) {
			int x = fail_db(r, db);
			PQclear(r);
			return x;
		}
		PQclear(r);
		r = mh_q(db, SQL_HUBCTL_TOTP_OFF_LOG, 1, vi, nullptr);
		if (!mh_db_ok(r)) {
			int x = fail_db(r, db);
			PQclear(r);
			return x;
		}
		PQclear(r);
		printf("double authentification retirée pour %s\n", a[2]);
		return 0;
	}
	if (n > 0 && eq(a[0], "import-bases")) {
		if (n == 1 || (n == 2 && eq(a[1], "--apply")))
			return mh_reprise_bases(db, cfg, n == 2);
		return fail("usage : hubctl import-bases [--apply] < bases.tsv");
	}
	if (n == 1 && eq(a[0], "caster-sync")) {
		int changed = mh_caster_sync_forced(db, cfg, err, sizeof err);
		if (changed < 0)
			return fail(err);
		if (!changed && mh_caster_reload(cfg, err, sizeof err) != 0)
			return fail(err);
		printf("configuration du caster synchronisée (fichiers modifiés : %s)\n", changed ? "true" : "false");
		return 0;
	}
	if (n == 1 && eq(a[0], "purge")) {
		uint64_t k = 0;
		/* Comme mh-poller : rapports de qualité des bases (éteints d'origine) avant la purge. */
		if (mh_db_rq_passage(db, cfg, nullptr, &k, err, sizeof err) != 0)
			fprintf(stderr, "rapports de qualité : %s\n", err);
		k = 0;
		if (mh_db_purge(db, cfg->retention_days, &k, err, sizeof err) != 0)
			return fail(err);
		printf("%" PRIu64 " lignes supprimées\n", k);
		return 0;
	}
	if (n == 1 && eq(a[0], "check")) {
		PGresult *r = mh_q(db, SQL_HUBCTL_CHECK_USERS, 0, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			int x = fail_db(r, db);
			PQclear(r);
			return x;
		}
		printf("base de données : OK (%" PRId64 " comptes)\n", mh_db_i64(r, 0, 0));
		PQclear(r);
		mh_cnet net;
		int rc = 0;
		if (mh_mapi_net(cfg, &net, err, sizeof err) == 0) {
			printf("caster : OK (%zu sessions)\n", net.n);
			mh_cnet_free(&net);
		} else {
			/* Écart voulu avec le Rust (0) : un script doit voir la panne par le code de sortie. */
			printf("caster : ERREUR %s\n", err);
			rc = 1;
		}
		return rc;
	}
	fprintf(stderr, "%s\n", USAGE);
	return 2;
}

int main(int argc, char **argv)
{
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	mh_log_off();
	char err[2048] = "";
	mh_leases leases = {0};
	if (mh_leases_from_env(&leases, err, sizeof err) < 0)
		return fail(err);
	int rc;
	/* std::env::args() panique sur un argument qui n'est pas de l'UTF-8 (code 101). */
	for (int i = 1; i < argc; i++)
		if (!mh_utf8_valid(argv[i], strlen(argv[i]))) {
			fprintf(stderr, "thread 'main' panicked: argument is not valid Unicode\n");
			rc = 101;
			goto out;
		}
	int n = argc - 1;
	char **a = argv + 1;
	if (n >= 1 && eq(a[0], "failover")) {
		if (n == 2 && eq(a[1], "status") && getenv("FAILOVER_CONTROL_SOCKET")) {
			rc = failover("status", nullptr);
			goto out;
		}
		if (n == 3 && (eq(a[1], "promote") || eq(a[1], "rejoin"))) {
			rc = failover(a[1], a[2]);
			goto out;
		}
		if (!(n == 2 && eq(a[1], "status"))) {
			rc = fail("usage: hubctl failover status | promote <generation> | rejoin <generation>");
			goto out;
		}
	}
	if ((n == 1 && eq(a[0], "failover-status")) || (n == 2 && eq(a[0], "failover") && eq(a[1], "status"))) {
		rc = failover_status_file();
		goto out;
	}
	static mh_config cfg;
	if (mh_config_from_env(&cfg, err, sizeof err) != 0) {
		rc = fail(err);
		goto out;
	}
	/* Appel interne de l'hôte. Aucune connexion à la base en service ni option
	 * pour choisir une base, un fichier SQL ou un dossier de migrations. */
	if (n > 0 && eq(a[0], "migrate-restore")) {
		if (n != 3 || (!eq(a[1], "prepare") && !eq(a[1], "finish")) || !*a[2] ||
		    strspn(a[2], "0123456789") != strlen(a[2])) {
			rc = fail("étape ou numéro de migration invalide");
		} else {
			errno = 0;
			uintmax_t version = strtoumax(a[2], nullptr, 10);
			if (errno == ERANGE || !version || version > INT64_MAX)
				rc = fail("numéro de migration invalide");
			else
				rc = mh_migrate_restore(cfg.database_url, cfg.migrations_dir, (int64_t)version,
							eq(a[1], "prepare"), err, sizeof err) ? fail(err) : 0;
		}
		mh_config_free(&cfg);
		goto out;
	}
	mh_db_pool *pool = mh_db_pool_open(cfg.database_url, 2);
	if (!pool) {
		rc = fail("base de données injoignable après 30 tentatives");
		mh_config_free(&cfg);
		goto out;
	}
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db) {
		rc = fail("pool timed out while waiting for an open connection");
	} else {
		rc = with_db(n, a, db, &cfg);
		mh_db_release(pool, db);
	}
	mh_db_pool_close(pool);
	mh_config_free(&cfg);
out:
	fflush(stdout);
	mh_leases_release(&leases);
	return rc;
}
