/*
 * Étape 1 : gestion des comptes (api/core.rs : list_users, create_user, update_user,
 * delete_user, my_channels, set_my_channels, set_channels).
 *
 * Extracteurs dans l'ordre de la signature Rust (compte, chemin, corps), puis la logique, SQL
 * mot pour mot. Les mises à jour de update_user ne sont pas dans une transaction, comme le Rust :
 * une erreur au milieu laisse les champs précédents modifiés.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "json.h"
#include "log.h"
#include "notify.h"
#include "query.h"
#include "routes.h"
#include "routes_meteo_commun.h"
#include "text.h"
#include "travaux_fichiers.h"
#include "veille.h"

#include "mh_common.h"

#define INT8OID 20u

/* Une chaîne liée à une requête ne peut pas contenir d'octet nul : PostgreSQL refuse le texte
 * (22021) et sqlx rend une erreur interne. Même réponse ici, au même moment. */
static bool sql_text_ok(mh_ctx *c, const char *s, size_t n)
{
	if (s && memchr(s, 0, n)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul dans un texte", 0);
		return false;
	}
	return true;
}

/* Copie terminée par un zéro de s[a, a+n) (pour un paramètre de requête). */
static char *dup_range(const char *s, size_t a, size_t n)
{
	char *d = malloc(n + 1);
	if (d) {
		memcpy(d, s + a, n);
		d[n] = 0;
	}
	return d;
}

/* GET /api/v1/users */
void mh_h_core_list_users(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (u.role < MH_ROLE_ADMIN) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	PGresult *r = mh_q(db,
			   "SELECT COALESCE(json_agg(t ORDER BY t.id), '[]'::json) FROM (SELECT id, username, role, email, disabled, created_at, telegram_chat_id, webhook_url, totp_secret IS NOT NULL AS totp,\n"
			   "            (SELECT count(*) FROM bases b WHERE b.owner_id = users.id AND b.state <> 'archived') AS bases FROM users\n"
			   "          WHERE kind = 'human') t",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *v = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
	PQclear(r);
	if (!v)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "json_agg illisible", 0);
	else
		mh_resp_json(c, 200, v);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* core::set_channels : 0, ou -1 (erreur écrite). */
static int set_channels(mh_ctx *c, mh_db *db, int64_t id, const mh_field *tg, const mh_field *wh)
{
	char ids[32];
	mh_i64s(id, ids);
	if (tg->present) {
		size_t a, n;
		mh_trim_unicode(tg->s, tg->len, &a, &n);
		if (!sql_text_ok(c, tg->s + a, n))
			return -1;
		char *t = dup_range(tg->s, a, n);
		if (!t) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			return -1;
		}
		const char *v[2] = {ids, t};
		PGresult *r = mh_q(db, "UPDATE users SET telegram_chat_id = NULLIF($2, '') WHERE id = $1", 2, v,
				   nullptr);
		free(t);
		bool ok = mh_db_ok(r);
		if (!ok)
			mh_db_error(c, r);
		PQclear(r);
		if (!ok)
			return -1;
	}
	if (wh->present) {
		size_t a, n;
		mh_trim_unicode(wh->s, wh->len, &a, &n);
		const char *w = wh->s + a;
		if (n > 0 && !(n >= 8 && !memcmp(w, "https://", 8)) && !(n >= 7 && !memcmp(w, "http://", 7))) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "webhook : URL http(s) attendue", 0);
			return -1;
		}
		if (!sql_text_ok(c, w, n))
			return -1;
		char *t = dup_range(wh->s, a, n);
		if (!t) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			return -1;
		}
		const char *v[2] = {ids, t};
		PGresult *r = mh_q(db, "UPDATE users SET webhook_url = NULLIF($2, '') WHERE id = $1", 2, v,
				   nullptr);
		free(t);
		bool ok = mh_db_ok(r);
		if (!ok)
			mh_db_error(c, r);
		PQclear(r);
		if (!ok)
			return -1;
	}
	return 0;
}

/* POST /api/v1/users {username, password?, role, email?} */
void mh_h_core_create_user(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[4] = {{.name = "username", .type = MH_T_STR},
			 {.name = "password", .type = MH_T_OPT_STR},
			 {.name = "role", .type = MH_T_STR},
			 {.name = "email", .type = MH_T_OPT_STR}};
	char *trimmed = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "NewUser", f, 4) != 0)
		goto done;
	if (u.role < MH_ROLE_ADMIN) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_step_up(c, db, &u) != 0)
		goto done;
	mh_role role = mh_role_parse(f[2].s, f[2].len);
	if (role == MH_ROLE_NONE) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "rôle inconnu", 0);
		goto done;
	}
	size_t a, n;
	mh_trim_unicode(f[0].s, f[0].len, &a, &n);
	if (n == 0 || f[0].len > 64) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "identifiant invalide", 0);
		goto done;
	}
	char gen[17];
	const char *pw;
	size_t pwl;
	if (f[1].present) {
		pw = f[1].s;
		pwl = f[1].len;
	} else {
		if (mh_random_token(gen, 16) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
			goto done;
		}
		pw = gen;
		pwl = 16;
	}
	if (pwl < 10) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "10 caractères minimum", 0);
		goto done;
	}
	char hash[MH_PHC_MAX];
	if (mh_password_hash(pw, pwl, hash) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "argon2", 0);
		goto done;
	}
	if (!sql_text_ok(c, f[0].s + a, n) || !sql_text_ok(c, f[3].s, f[3].len))
		goto done;
	trimmed = dup_range(f[0].s, a, n);
	if (!trimmed) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *v[4] = {trimmed, hash, mh_role_str(role), f[3].present ? f[3].s : nullptr};
	PGresult *r = mh_q(db,
			   "INSERT INTO users (username, password_hash, role, email) VALUES ($1, $2, $3, $4) RETURNING id",
			   4, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	if (role == MH_ROLE_ADMIN) {
		mh_buf d;
		mh_buf_init(&d, 0);
		/* numéros de compte, pas les noms (audit de conservation, décision D4) */
		mh_buf_putf(&d, "Nouveau compte administrateur n° %lld, créé par le compte n° %lld.",
			    (long long)id, (long long)u.id);
		if (!mh_buf_failed(&d))
			mh_securite_evenement(c, db, "admin", d.data);
		mh_buf_free(&d);
	}
	mh_resp_json(c, 200,
		     json_pack("{s:I, s:s%, s:s, s:s%}", "id", (json_int_t)id, "username", f[0].s,
			       f[0].len, "role", mh_role_str(role), "password", pw, pwl));
	mh_wipe(gen, sizeof gen);
done:
	free(trimmed);
	mh_fields_free(f, 4);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Exécute une mise à jour d'un champ ; 0, ou -1 (erreur écrite). */
static int exec_update(mh_ctx *c, PGresult *r)
{
	bool ok = mh_db_ok(r);
	if (!ok)
		mh_db_error(c, r);
	PQclear(r);
	return ok ? 0 : -1;
}

/* Pose l'adresse de courriel (`courriel`) ou l'état « désactivé » du compte v[0] à v[1] ; si la
 * valeur a changé, annule les liens « mot de passe oublié » encore ouverts du compte (écart
 * voulu avec le Rust). Deux requêtes, dans cet ordre : la première prend le compte et attend une
 * demande de lien en cours, la seconde voit donc le lien inscrit. 0, ou -1 (erreur écrite). */
static int maj_et_liens(mh_ctx *c, mh_db *db, bool courriel, const char *const v[2])
{
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN", 0);
		return -1;
	}
	PGresult *r = courriel
			      ? mh_q(db, "UPDATE users SET email = $2 WHERE id = $1 AND email IS DISTINCT FROM $2", 2, v, nullptr)
			      : mh_q(db, "UPDATE users SET disabled = $2 WHERE id = $1 AND disabled IS DISTINCT FROM $2", 2, v, nullptr);
	bool change = mh_db_ok(r) && strcmp(PQcmdTuples(r), "0") != 0;
	if (mh_tx_step(c, db, r))
		return -1;
	if (change && mh_tx_step(c, db, mh_q(db, "UPDATE password_resets SET used_at = now() WHERE user_id = $1 AND used_at IS NULL",
					     1, v, nullptr)))
		return -1;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT", 0);
		return -1;
	}
	return 0;
}

/* PATCH /api/v1/users/{id} */
void mh_h_core_update_user(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[6] = {{.name = "role", .type = MH_T_OPT_STR},
			 {.name = "disabled", .type = MH_T_OPT_BOOL},
			 {.name = "password", .type = MH_T_OPT_STR},
			 {.name = "email", .type = MH_T_OPT_STR},
			 {.name = "telegram_chat_id", .type = MH_T_OPT_STR},
			 {.name = "webhook_url", .type = MH_T_OPT_STR}};
	int64_t id;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_path_id(c, "id", &id) != 0 || mh_body(c, "UpdateUser", f, 6) != 0)
		goto done;
	if (u.role < MH_ROLE_ADMIN) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_step_up(c, db, &u) != 0)
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	if (f[0].present) {
		mh_role r = mh_role_parse(f[0].s, f[0].len);
		if (r == MH_ROLE_NONE) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "rôle inconnu", 0);
			goto done;
		}
		if (id == u.id && r != MH_ROLE_ADMIN) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "impossible de retirer son propre rôle admin", 0);
			goto done;
		}
		const char *v[2] = {ids, mh_role_str(r)};
		if (exec_update(c, mh_q(db, "UPDATE users SET role = $2 WHERE id = $1", 2, v, nullptr)))
			goto done;
		if (r == MH_ROLE_ADMIN) {
			mh_buf d;
			mh_buf_init(&d, 0);
			mh_buf_putf(&d, "Le compte n° %lld reçoit le rôle administrateur, par le compte n° %lld.",
				    (long long)id, (long long)u.id);
			if (!mh_buf_failed(&d))
				mh_securite_evenement(c, db, "admin", d.data);
			mh_buf_free(&d);
		}
	}
	if (f[1].present) {
		if (id == u.id && f[1].b) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "impossible de se désactiver soi-même", 0);
			goto done;
		}
		const char *v[2] = {ids, f[1].b ? "true" : "false"};
		if (maj_et_liens(c, db, false, v))
			goto done;
	}
	if (f[2].present) {
		if (f[2].len < 10) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "10 caractères minimum", 0);
			goto done;
		}
		if (mh_set_password(c, db, id, f[2].s, f[2].len) < 0)
			goto done;
	}
	if (f[3].present) {
		if (!sql_text_ok(c, f[3].s, f[3].len))
			goto done;
		const char *v[2] = {ids, f[3].s};
		if (maj_et_liens(c, db, true, v))
			goto done;
	}
	if (set_channels(c, db, id, &f[4], &f[5]) != 0)
		goto done;
	mh_resp_json(c, 200, json_pack("{s:b}", "ok", 1));
done:
	mh_fields_free(f, 6);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Compte `ids` sur le point d'être supprimé (ses bases n'auront plus de propriétaire) : les accords météo qu'il a
 * donnés sont effacés, avec les valeurs gardées pour eux (routes_meteo_commun.h). Le compte est verrouillé d'abord :
 * aucune base ne peut lui être donnée entre-temps. Dans la transaction ; faux : annuler. */
static bool accords_meteo_oublier(mh_db *db, const char *ids, int64_t acteur)
{
	if (!mh_meteo_accords_verrouiller(db))
		return false;
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT 1 FROM users WHERE id = $1 FOR UPDATE", 1, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok)
		return false;
	r = mh_q(db, "SELECT mountpoint FROM bases WHERE owner_id = $1 ORDER BY mountpoint FOR UPDATE", 1, v, nullptr);
	ok = mh_db_ok(r);
	for (int i = 0; ok && i < PQntuples(r); i++)
		ok = mh_meteo_accord_oublier(db, PQgetvalue(r, i, 0), acteur);
	PQclear(r);
	return ok;
}

/* DELETE /api/v1/users/{id} */
void mh_h_core_delete_user(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	int64_t id;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_path_id(c, "id", &id) != 0)
		goto done;
	if (u.role < MH_ROLE_ADMIN) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (mh_step_up(c, db, &u) != 0)
		goto done;
	if (id == u.id) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "impossible de se supprimer soi-même", 0);
		goto done;
	}
	char ids[32];
	mh_i64s(id, ids);
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	if (!accords_meteo_oublier(db, ids, u.id)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[1] = {ids};
	/* Les appareils du compte et leurs travaux partent avec lui (ON DELETE CASCADE) : la même
	 * requête rend ces travaux, dont les fichiers sont effacés ensuite (propre au hub C). */
	PGresult *r = mh_q(db,
			   "WITH parti AS (DELETE FROM users WHERE id = $1 RETURNING id),"
			   " travaux AS (SELECT id, device_id FROM ppk_jobs UNION ALL SELECT id, device_id FROM rinex_jobs)"
			   " SELECT t.id FROM parti LEFT JOIN rover_devices d ON d.owner_id = parti.id"
			   " LEFT JOIN travaux t ON t.device_id = d.id",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		(void)mh_tx_step(c, db, r); /* répond, libère « r » et annule */
		goto done;
	}
	if (PQntuples(r) == 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
	} else { /* fichiers effacés une fois la suppression acquise */
		for (int i = 0; i < PQntuples(r); i++)
			if (!PQgetisnull(r, i, 0))
				mh_travail_effacer(&c->app->cfg, PQgetvalue(r, i, 0));
		mh_resp_json(c, 200, json_pack("{s:b}", "ok", 1));
	}
	PQclear(r);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

static json_t *opt_text(const PGresult *r, int col)
{
	if (!r || PQntuples(r) == 0 || PQgetisnull(r, 0, col))
		return json_null();
	return json_stringn(PQgetvalue(r, 0, col), (size_t)PQgetlength(r, 0, col));
}

/* core::my_channels pour le compte `u` (réponse écrite). `veille` : avec le relevé de la veille du hub par
 * la machine (« watch », veille.h). */
static void channels(mh_ctx *c, mh_db *db, const mh_user *u, bool veille)
{
	char ids[32];
	mh_i64s(u->id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db, "SELECT email, telegram_chat_id, webhook_url FROM users WHERE id = $1", 1, v,
			   nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return;
	}
	const mh_config *cfg = &c->app->cfg;
	const char *d = getenv("HUB_HOST_DIR");
	json_t *reseau = nullptr;
	if (veille && u->role == MH_ROLE_ADMIN) {
		PGresult *dest = mh_q(db, "SELECT 1 FROM users WHERE " MH_DEST_ADMIN " LIMIT 1", 0, nullptr, nullptr);
		if (mh_db_ok(dest))
			reseau = json_pack("{s:b,s:b}", "email", cfg->smtp_url && cfg->smtp_from && PQntuples(dest),
					   "other", cfg->webhook_url || (cfg->telegram_token && cfg->telegram_chat_id));
		PQclear(dest);
	}
	json_t *releve = veille ? mh_veille_lire(d && *d ? d : "/var/lib/hub/host", (int64_t)time(nullptr)) : nullptr;
	mh_resp_json(c, 200,
		     json_pack("{s:o, s:o, s:o, s:b, s:b, s:o*, s:o*}", "email", opt_text(r, 0), "telegram_chat_id",
			       opt_text(r, 1), "webhook_url", opt_text(r, 2), "telegram_available",
			       cfg->telegram_token != nullptr, "email_available",
			       cfg->smtp_url && cfg->smtp_from, "watch", releve, "network", reseau));
	PQclear(r);
}

/* GET /api/v1/me/channels. Propre au hub C : avec ?watch=true, la réponse ajoute « watch » pour le
 * personnel (page Vigie « Alertes ») ; sans ce paramètre, réponse du hub Rust. */
void mh_h_core_my_channels(mh_ctx *c)
{
	mh_qfield q[] = {{.name = "watch", .type = MH_Q_BOOL}};
	if (mh_query(c, q, 1) != 0)
		return;
	bool veille = q[0].present && q[0].b;
	mh_qfields_free(q, 1);
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		channels(c, db, &u, veille && u.role != MH_ROLE_OWNER);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

/* Changer SON courriel : 0 si l'adresse demandée est déjà celle du compte (rien à faire), 1 si
 * elle a été changée, -1 (erreur écrite). Le courriel reçoit le lien de « mot de passe oublié » :
 * sans cette vérification, une session volée suffisait à prendre le compte. Le mot de passe actuel
 * est donc exigé dès que l'adresse change (pas quand elle est renvoyée telle quelle), le
 * changement est noté dans le journal de modération, sans l'adresse, et les liens déjà envoyés à
 * l'ancienne adresse sont annulés. */
static int changer_mon_courriel(mh_ctx *c, mh_db *db, const mh_user *u, const char *e, const mh_field *mdp)
{
	char ids[32];
	mh_i64s(u->id, ids);
	const char *v[2] = {ids, e};
	PGresult *r = mh_q(db, "SELECT COALESCE(email, '') = $2 FROM users WHERE id = $1", 2, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	bool pareil = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (pareil)
		return 0;
	if (!mdp->present || mdp->len == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "mot de passe actuel requis pour changer l'adresse de courriel", 0);
		return -1;
	}
	if (u->agent) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		return -1;
	}
	if (!sql_text_ok(c, mdp->s, mdp->len) || mh_check_password(c, db, u, mdp->s, mdp->len) != 0)
		return -1;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN", 0);
		return -1;
	}
	const char *lv[2] = {ids, ids};
	if (mh_tx_step(c, db, mh_q(db, "UPDATE users SET email = NULLIF($2, '') WHERE id = $1", 2, v, nullptr)) ||
	    mh_tx_step(c, db, mh_q(db, "UPDATE password_resets SET used_at = now() WHERE user_id = $1 AND used_at IS NULL",
				1, v, nullptr)) ||
	    mh_tx_step(c, db, mh_qt(db, "INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, 'email_changed', $2, '{}'::jsonb)",
				 2, lv, nullptr, ((const unsigned[]){INT8OID, 0}))))
		return -1;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT", 0);
		return -1;
	}
	mh_warn("compte n° %lld : adresse de courriel changée (mot de passe vérifié)", (long long)u->id);
	return 1;
}

/* PATCH /api/v1/me/channels {telegram_chat_id?, webhook_url?, email?, current_password?}
 * « current_password » (propre au hub C) : exigé seulement si « email » change l'adresse du compte. */
void mh_h_core_set_my_channels(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[4] = {{.name = "telegram_chat_id", .type = MH_T_OPT_STR},
			 {.name = "webhook_url", .type = MH_T_OPT_STR},
			 {.name = "email", .type = MH_T_OPT_STR},
			 {.name = "current_password", .type = MH_T_OPT_STR, .dflt = true}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "MyChannels", f, 4) != 0)
		goto done;
	if (u.id == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mode développement : pas de compte", 0);
		goto done;
	}
	if (f[2].present) {
		size_t a, n;
		mh_trim_unicode(f[2].s, f[2].len, &a, &n);
		if (n > 0 && !memchr(f[2].s + a, '@', n)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "adresse de courriel invalide", 0);
			goto done;
		}
		if (!sql_text_ok(c, f[2].s + a, n))
			goto done;
		char *e = dup_range(f[2].s, a, n);
		if (!e) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		int rc = changer_mon_courriel(c, db, &u, e, &f[3]);
		free(e);
		if (rc < 0)
			goto done;
	}
	if (set_channels(c, db, u.id, &f[0], &f[1]) != 0)
		goto done;
	channels(c, db, &u, false);
done:
	mh_fields_free(f, 4); /* efface aussi le mot de passe reçu */
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
