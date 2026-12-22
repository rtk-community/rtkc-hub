/*
 * Premier démarrage (db.rs : bootstrap) : compte « admin », banc par défaut, configuration SSR.
 * Idempotent, comme le Rust ; même SQL, mot pour mot, mêmes valeurs.
 * Écart voulu avec le Rust (audit de conservation, G3, décision D5 du 08/12/2026) : le mot de
 * passe généré n'est plus affiché sur la sortie d'erreur (qui EST le journal du conteneur) ; il
 * va dans un fichier privé (premier_mdp.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bootstrap.h"
#include "log.h"
#include "mh_auth.h"
#include "premier_mdp.h"

#include "mh_common.h"

/* Exécute une requête ; 0 si elle réussit, sinon -1 et le message de la base dans err. */
static int step(PGresult *r, const char *what, char *err, size_t errlen)
{
	int rc = 0;
	if (!mh_db_ok(r)) {
		snprintf(err, errlen, "premier démarrage (%s) : %s", what,
			 r ? PQresultErrorMessage(r) : "base injoignable");
		rc = -1;
	}
	PQclear(r);
	return rc;
}

int mh_bootstrap(mh_db *db, const mh_config *cfg, char *err, size_t errlen)
{
	PGresult *r = mh_q(db, "SELECT count(*) FROM users WHERE role = 'admin'", 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		if (step(r, "comptes administrateurs", err, errlen) == 0)
			snprintf(err, errlen, "premier démarrage : comptes administrateurs illisibles");
		return -1;
	}
	int64_t admins = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (admins == 0) {
		char generated[21] = "";
		const char *pw = cfg->admin_password;
		if (!pw) {
			if (mh_random_token(generated, 20) != 0) {
				snprintf(err, errlen, "premier démarrage : aléa indisponible");
				return -1;
			}
			pw = generated;
		}
		char hash[MH_PHC_MAX];
		if (mh_password_hash(pw, strlen(pw), hash) != 0) {
			mh_wipe(generated, sizeof generated);
			snprintf(err, errlen, "premier démarrage : argon2");
			return -1;
		}
		/* Mot de passe généré : dans un fichier privé, AVANT la création du compte (jamais de
		 * compte « admin » dont personne ne peut lire le mot de passe), et nulle part
		 * ailleurs : ni sortie d'erreur ni journal (audit de conservation, G3, décision D5). */
		if (!cfg->admin_password &&
		    mh_premier_mdp_ecrire(cfg->admin_password_file, generated, strlen(generated), err,
					  errlen) != 0) {
			mh_wipe(generated, sizeof generated);
			return -1;
		}
		mh_wipe(generated, sizeof generated);
		const char *v[1] = {hash};
		if (step(mh_q(db, "INSERT INTO users (username, password_hash, role) VALUES ('admin', $1, 'admin')",
			      1, v, nullptr),
			 "compte admin", err, errlen)) {
			if (!cfg->admin_password && mh_premier_mdp_effacer(cfg->admin_password_file) < 0)
				mh_warn("fichier du mot de passe du premier démarrage non effacé : %s",
					cfg->admin_password_file);
			return -1;
		}
		if (!cfg->admin_password)
			mh_warn("compte « admin » créé ; son mot de passe généré est dans le fichier %s "
				"(lisible par le compte du service et par root seulement, effacé à la "
				"première connexion de « admin » ; à changer dans « Mon compte » ; oublié : "
				"hubctl reset-password admin)",
				cfg->admin_password_file);
		else
			mh_info("compte « admin » créé avec ADMIN_PASSWORD");
	}

	if (cfg->bench_name) {
		const char *bv[2] = {cfg->bench_name, "Récepteurs sur une même antenne (base de référence nulle)"};
		PGresult *rb = mh_q(db, "INSERT INTO benches (name, description) VALUES ($1, $2) ON CONFLICT (name) DO NOTHING",
				    2, bv, nullptr);
		/* Écart voulu avec le hub Rust : BENCH_* ne sert qu'à créer. Banc déjà là = les choix faits depuis
		 * dans Vigie (contrôle qualité coupé, base sortie du banc) restent ; le Rust les annulait à chaque
		 * démarrage et relisait une base que l'administrateur avait coupée. Une base encore inconnue est
		 * toujours créée. */
		bool nouveau = mh_db_ok(rb) && !strcmp(PQcmdTuples(rb), "1");
		if (step(rb, "banc", err, errlen))
			return -1;
		for (size_t i = 0; i < cfg->bench_mounts_declared.n; i++) {
			const char *mv[3] = {cfg->bench_mounts_declared.v[i], cfg->bench_name, nouveau ? "true" : "false"};
			if (step(mh_q(db,
				      "INSERT INTO bases (mountpoint, origin, bench, qc_enabled) VALUES ($1, 'proxy', $2, true)\n"
				      "                 ON CONFLICT (mountpoint) DO UPDATE SET bench = EXCLUDED.bench, qc_enabled = true\n"
				      "                 WHERE $3::bool",
				      3, mv, nullptr),
				 "banc", err, errlen))
				return -1;
		}
		char port[16];
		snprintf(port, sizeof port, "%u", (unsigned)cfg->upstream_port);
		for (size_t i = 0; i < cfg->bench_mounts_hidden.n; i++) {
			const char *mv[5] = {cfg->bench_mounts_hidden.v[i], cfg->bench_name, cfg->upstream_host, port,
					     nouveau ? "true" : "false"};
			if (step(mh_q(db,
				      "INSERT INTO bases (mountpoint, origin, bench, qc_enabled, remote_host, remote_port)\n"
				      "                 VALUES ($1, 'remote', $2, true, $3, $4)\n"
				      "                 ON CONFLICT (mountpoint) DO UPDATE SET bench = EXCLUDED.bench, qc_enabled = true\n"
				      "                 WHERE $5::bool",
				      5, mv, nullptr),
				 "banc", err, errlen))
				return -1;
		}
	}

	char a[17], b[17], c[17], d[17];
	if (mh_random_token(a, 16) || mh_random_token(b, 16) || mh_random_token(c, 16) ||
	    mh_random_token(d, 16)) {
		snprintf(err, errlen, "premier démarrage : aléa indisponible");
		return -1;
	}
	const char *sv[2] = {a, b};
	const char *ev[1] = {c};
	const char *gv[1] = {d};
	int rc = -1;
	if (step(mh_q(db, "INSERT INTO ssr_config (id, output_password, eph_password) VALUES (1, $1, $2) ON CONFLICT (id) DO NOTHING",
		      2, sv, nullptr),
		 "ssr_config", err, errlen) ||
	    step(mh_q(db, "UPDATE ssr_config SET eph_password = $1 WHERE id = 1 AND eph_password IS NULL",
		      1, ev, nullptr),
		 "ssr_config", err, errlen) ||
	    step(mh_q(db, "UPDATE ssr_config SET ginan_password = $1 WHERE id = 1 AND ginan_password IS NULL",
		      1, gv, nullptr),
		 "ssr_config", err, errlen) ||
	    step(mh_q(db, "INSERT INTO ssr_state (id, status) VALUES (1, 'disabled') ON CONFLICT (id) DO NOTHING",
		      0, nullptr, nullptr),
		 "ssr_state", err, errlen))
		goto out;
	rc = 0;
out:
	mh_wipe(a, sizeof a);
	mh_wipe(b, sizeof b);
	mh_wipe(c, sizeof c);
	mh_wipe(d, sizeof d);
	return rc;
}
