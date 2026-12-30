/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster (Réseau › Caster), PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ;
 * le hub Rust répond 404) :
 *
 *   GET  /api/v1/caster/settings    personnel (require_staff, comme GET /api/v1/caster/status) :
 *        ports, fichiers écrits, heure de la sourcetable et du dernier rechargement, réglages
 *        (castreg.h), différence avec le choix recommandé, journal des changements ;
 *   PUT  /api/v1/caster/settings    administrateur (et double authentification si la règle la
 *        demande) : changements partiels (castreg_reglages.h) ; chaque changement est inscrit au
 *        journal de modération (action « caster_setting ») ; réponse : la vue à jour ;
 *   POST /api/v1/caster/hot-reload  opérateur : « Recharger sans couper » (rechargement du caster
 *        par son API d'administration, sans régénérer les fichiers ; régénérer et recharger reste
 *        POST /api/v1/caster/reload).
 *
 * Variables lues ici (rien d'autre n'est changé dans la configuration du hub) :
 *   HUB_CASTER_YAML     chemin absolu du caster.yaml dont le hub réécrit le bloc balisé des ports
 *                       d'écoute ; vide : réglage éteint ;
 *   HUB_CASTER_TLS_DIR  dossier de fullchain.pem et privkey.pem, même chemin pour le hub et le
 *                       caster (défaut /etc/rtkc/tls) ; la clé privée n'est jamais lue, seule
 *                       sa présence compte.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "castercfg.h"
#include "castreg.h"
#include "castreg_db.h"
#include "castreg_muette.h"
#include "comptes.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_publiques.h"
#include "quotas.h"
#include "sql_rust.h"

#include "mh_common.h"

/* Chemin vu par le CASTER (il est écrit dans sa configuration, mh_castreg_bloc_ecrire) : il suit le
 * caster, pas le hub, et garde son nom tant que le caster n'est pas renommé (docs/renommage-rtkc.md). */
#define TLS_DIR_DEFAUT "/etc/rtkc/tls"

/* Comme var() de config.c : une variable vide ou blanche vaut absente (défaut du hub). */
static const char *variable(const char *k)
{
	const char *v = getenv(k);
	for (const char *p = v; p && *p; p++)
		if (!(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\v' || *p == '\f'))
			return v;
	return nullptr;
}

/* Chemin absolu sans « .. », en caractères sûrs pour une ligne de YAML. */
static bool chemin_sur(const char *p)
{
	size_t n = p ? strlen(p) : 0;
	if (n < 2 || n > 512 || p[0] != '/' || strstr(p, "..") || p[n - 1] == '/')
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = p[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
		      c == '_' || c == '.' || c == '-'))
			return false;
	}
	return true;
}

static bool fichier_present(const char *dir, const char *nom)
{
	char p[1024];
	struct stat st;
	int n = snprintf(p, sizeof p, "%s/%s", dir, nom);
	return n > 0 && (size_t)n < sizeof p && stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

/* État du caster.yaml : lit le fichier (texte neuf dans *texte, à libérer) et le bloc balisé. */
static void lire_yaml(mh_castreg_entree *e, char **texte, size_t *n)
{
	*texte = nullptr;
	*n = 0;
	e->ports = MH_PORTS_INCONNU;
	const char *y = variable("HUB_CASTER_YAML");
	if (!y) {
		e->yaml_etat = MH_CASTREG_YAML_NON_REGLE;
		return;
	}
	if (!chemin_sur(e->tls_dir)) {
		e->yaml_etat = MH_CASTREG_YAML_TLS_DIR;
		return;
	}
	*texte = y[0] == '/' ? mh_castreg_lire_fichier(y, n) : nullptr;
	if (!*texte) {
		e->yaml_etat = MH_CASTREG_YAML_ILLISIBLE;
		return;
	}
	size_t d = 0, f = 0;
	if (mh_castreg_bloc_trouver(*texte, *n, &d, &f) != 0) {
		e->yaml_etat = MH_CASTREG_YAML_BALISES;
		return;
	}
	e->ports = mh_castreg_bloc_ports(*texte + d, f - d);
	/* Lu mais pas inscriptible (droits du dossier monté) : montré, éteint avec sa raison, plutôt
	 * qu'un choix permis qui échouerait à l'enregistrement. */
	e->yaml_etat = mh_castreg_inscriptible(y) ? MH_CASTREG_YAML_LU : MH_CASTREG_YAML_LECTURE;
}

/* Journal des changements (50 derniers) : [{at, actor, key, from, to}] ; coupures automatiques des
 * sources muettes (mh-poller) : key « silent_source_cut », from = point de montage, to = secondes
 * sans données, actor null. */
static json_t *journal(mh_db *db)
{
	PGresult *r = mh_q(db,
			   "SELECT to_char(m.at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"'), u.username,"
			   " m.details->>'key', m.details->'from', m.details->'to'"
			   " FROM moderation_log m LEFT JOIN users u ON u.id = m.actor"
			   " WHERE m.action IN ('caster_setting', 'caster_silent_cut') AND jsonb_typeof(m.details) = 'object'"
			   " ORDER BY m.at DESC, m.id DESC LIMIT 50",
			   0, nullptr, nullptr);
	json_t *a = mh_db_ok(r) ? json_array() : nullptr;
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *de = PQgetisnull(r, i, 3) ? json_null() : json_loads(PQgetvalue(r, i, 3), JSON_DECODE_ANY, nullptr);
		json_t *vers = PQgetisnull(r, i, 4) ? json_null() : json_loads(PQgetvalue(r, i, 4), JSON_DECODE_ANY, nullptr);
		json_t *o = json_pack("{s:s, s:o, s:o, s:o, s:o}", "at", PQgetvalue(r, i, 0), "actor",
				      PQgetisnull(r, i, 1) ? json_null() : json_string(PQgetvalue(r, i, 1)), "key",
				      PQgetisnull(r, i, 2) ? json_null() : json_string(PQgetvalue(r, i, 2)), "from",
				      de ? de : json_null(), "to", vers ? vers : json_null());
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	return a;
}

/* Remplit l'entrée de la vue ; *yaml et *yn : texte du caster.yaml (à libérer). 0, ou -1 (base). */
static int remplir(mh_ctx *c, mh_db *db, mh_castreg_entree *e, char **yaml, size_t *yn)
{
	const mh_config *cfg = &c->app->cfg;
	*e = (mh_castreg_entree){
		.caster_host = cfg->caster_host,
		.caster_port = cfg->caster_port,
		.adm_port = cfg->caster_adm_port,
		.hashed_auth = cfg->caster_hashed_auth,
		.auth_env = variable("CASTER_AUTH_HASH"),
		.public_host = cfg->public_caster_host,
		.has_public_port = cfg->has_public_caster_port,
		.public_port = cfg->public_caster_port,
		.tls_dir = variable("HUB_CASTER_TLS_DIR") ? variable("HUB_CASTER_TLS_DIR") : TLS_DIR_DEFAUT,
		.mfa_env = cfg->mfa_policy,
		.silent_env = cfg->silent_after_s,
		.coupure_permise = mh_castreg_coupure_permise(variable(MH_CASTREG_COUPURE_ENV)),
	};
	mh_castreg_fichiers(cfg->caster_config_dir, e);
	if (mh_castreg_charger(db, &e->reg, &e->reg_illisible) != 0)
		return -1;
	lire_yaml(e, yaml, yn);
	bool dir_sur = chemin_sur(e->tls_dir);
	e->tls_present = dir_sur && fichier_present(e->tls_dir, "fullchain.pem") && fichier_present(e->tls_dir, "privkey.pem");
	e->cert_etat = 1;
	if (dir_sur && fichier_present(e->tls_dir, "fullchain.pem")) {
		char p[1024], err[128];
		snprintf(p, sizeof p, "%s/fullchain.pem", e->tls_dir);
		e->cert_etat = mh_castreg_cert_expire(p, &e->cert_expire, err, sizeof err) == 0 ? 0 : 2;
	}
	char p[4096];
	snprintf(p, sizeof p, "%s/caster.yaml", cfg->caster_config_dir);
	size_t n = 0;
	char *service = mh_castreg_lire_fichier(p, &n);
	e->detail_permis = service && mh_caster_bloc_journal(service, n, MH_DETAIL_ETEINT, nullptr) == 0;
	e->l2_permis = service && mh_caster_bloc_l2(service, n, false, nullptr) == 0;
	free(service);
	int det = mh_caster_detail(db);
	if (det < 0)
		return -1;
	e->detail = (mh_detail)det;
	const char *v[1] = {MH_CASTREG_CLE_RECHARGE};
	PGresult *r = mh_q(db, "SELECT floor(extract(epoch FROM updated_at) * 1000)::int8 FROM settings WHERE key = $1",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		int64_t ms = mh_db_i64(r, 0, 0);
		e->recharge_connu = true;
		e->recharge = (time_t)(ms / 1000);
		e->recharge_ms = (long)(ms % 1000);
	}
	PQclear(r);
	return 0;
}

static void repondre(mh_ctx *c, mh_db *db)
{
	mh_castreg_entree e;
	char *yaml = nullptr;
	size_t yn = 0;
	if (remplir(c, db, &e, &yaml, &yn) != 0) {
		free(yaml);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "base", 0);
		return;
	}
	free(yaml);
	json_t *j = journal(db);
	e.journal = j;
	json_t *v = j ? mh_castreg_vue(&e) : nullptr;
	json_decref(j);
	if (v)
		mh_resp_json(c, 200, v);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}

static mh_db *entree(mh_ctx *c, mh_user *u, mh_role min)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!(min == MH_ROLE_VIEWER ? mh_staff(c, u) : mh_require(c, u, min))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* GET /api/v1/caster/settings */
void mh_h_c_seul_caster_settings(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_VIEWER);
	if (!db)
		return;
	repondre(c, db);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* Inscrit un changement au journal de modération : {key, from, to}. Prend `de` et `vers`. */
static bool inscrire(mh_db *db, const mh_user *u, const char *cle, json_t *de, json_t *vers)
{
	json_t *d = json_pack("{s:s, s:o, s:o}", "key", cle, "from", de ? de : json_null(), "to", vers ? vers : json_null());
	char *t = d ? json_dumps(d, JSON_COMPACT) : nullptr;
	json_decref(d);
	if (!t)
		return false;
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, "caster_setting", MH_CASTREG_CLE, "", t};
	static const unsigned ty[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, ty);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(t);
	return ok;
}

static json_t *nom_ou_null(const char *s)
{
	return s ? json_string(s) : json_null();
}

static pthread_mutex_t verrou_put = PTHREAD_MUTEX_INITIALIZER;

/* PUT /api/v1/caster/settings */
void mh_h_c_seul_caster_settings_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_ADMIN);
	if (!db)
		return;
	json_t *corps = nullptr;
	char err[512] = "";
	mh_castreg_changement ch;
	if (mh_body_value(c, &corps))
		goto fin;
	json_t *mdp = json_object_get(corps, "current_password");
	json_t *mfa = json_object_get(corps, "mfa");
	bool seul = json_object_size(corps) == 2 && json_is_string(mdp) && json_is_string(mfa) &&
		    json_string_length(mfa) == 8 && !strcmp(json_string_value(mfa), "optional");
	if (seul && u.id && !c->app->cfg.auth_off && !u.agent) {
		int actif = mh_mfa_enabled(c, db, u.id);
		if (actif < 0)
			goto fin;
		if (!actif) {
			char cle[64];
			snprintf(cle, sizeof cle, "mfa-option:%lld", (long long)u.id);
			uint64_t pause = mh_limiter_check(mh_limiter(), cle, 5, mh_now_s());
			if (pause) {
				mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)pause);
				goto fin;
			}
			if (mh_check_password(c, db, u.id, json_string_value(mdp), json_string_length(mdp)))
				goto fin;
			json_object_del(corps, "current_password");
		} else if (mh_step_up(c, db, &u)) {
			goto fin;
		}
	} else if (mh_step_up(c, db, &u)) {
		goto fin;
	}
	if (mh_castreg_put_analyser(corps, &ch, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err, 0);
		goto fin;
	}
	if (ch.a_certificat && ch.certificat_auto) {
		mh_api_error(c, MH_E_DISABLED, nullptr,
			     "certificat automatique éteint : le certificat de production n'est pas permis sur ce hub", 0);
		goto fin;
	}
	if (ch.a_versions && !ch.versions_toutes) {
		mh_api_error(c, MH_E_DISABLED, nullptr,
			     "versions NTRIP : aucune clé connue de la configuration du caster ne les règle", 0);
		goto fin;
	}
	/* Double authentification exigée de son propre rôle : refusée tant que le compte qui la demande
	 * ne l'a pas activée. Sinon il se fermerait à lui-même toute action sensible, y compris revenir
	 * sur ce réglage (mh_step_up), jusqu'à activer la double authentification. */
	const char *mfa_demande = ch.a_mfa ? mh_castreg_mfa_nom(ch.mfa) : nullptr;
	if (mfa_demande && !c->app->cfg.auth_off && u.id != 0 && mh_castreg_mfa_requise(mfa_demande, u.role)) {
		int a = mh_mfa_enabled(c, db, u.id);
		if (a < 0)
			goto fin;
		if (!a) {
			mh_api_error(c, MH_E_MFA, "mfa_self_required",
				     "double authentification : activez-la d'abord pour votre propre compte (Mon compte), "
				     "sinon vous ne pourriez plus changer ce réglage",
				     0);
			goto fin;
		}
	}
	if (ch.a_action && ch.action == MH_MUETTE_COUPER && !mh_castreg_coupure_permise(variable(MH_CASTREG_COUPURE_ENV))) {
		mh_api_error(c, MH_E_DISABLED, nullptr,
			     "coupure des sources muettes éteinte : demande l'accord du propriétaire (coupe des flux réels), "
			     "variable HUB_CASTER_COUPURE_AUTO=1 du hub",
			     0);
		goto fin;
	}
	pthread_mutex_lock(&verrou_put);
	mh_castreg_entree e;
	char *yaml = nullptr;
	size_t yn = 0;
	mh_buf bloc, neuf;
	mh_buf_init(&bloc, 0);
	mh_buf_init(&neuf, 0);
	bool commence = false;
	if (remplir(c, db, &e, &yaml, &yn) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "base", 0);
		goto deverrouiller;
	}
	bool ecrire_ports = ch.a_ports && ch.ports != e.ports;
	if (ch.a_ports && e.yaml_etat != MH_CASTREG_YAML_LU) {
		snprintf(err, sizeof err, "ports d'écoute : réglage éteint (%s)", mh_castreg_yaml_raison(e.yaml_etat));
		mh_api_error(c, MH_E_DISABLED, nullptr, err, 0);
		goto deverrouiller;
	}
	if (ecrire_ports && ch.ports != MH_PORTS_2101 && !e.tls_present) {
		snprintf(err, sizeof err, "port 443 chiffré refusé : %s/fullchain.pem ou %s/privkey.pem absent", e.tls_dir,
			 e.tls_dir);
		mh_api_error(c, MH_E_CONFLICT, nullptr, err, 0);
		goto deverrouiller;
	}
	if (ch.a_detail && ch.detail != MH_DETAIL_ETEINT && !e.detail_permis) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "journal détaillé : le caster doit d'abord redémarrer avec la configuration de cette version", 0);
		goto deverrouiller;
	}
	if (ch.a_l2 && ch.l2 && !e.l2_permis) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "correction GPS L2 : le caster doit d'abord redémarrer avec la configuration de cette version", 0);
		goto deverrouiller;
	}
	mh_castreg_reglages r = e.reg;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "base", 0);
		goto deverrouiller;
	}
	commence = true;
	bool ok = true;
	mh_mdp mdp_avant = r.mots_de_passe == MH_MDP_DEFAUT ? MH_MDP_PROGRESSIF : r.mots_de_passe;
	if (ok && ch.a_mdp && ch.mots_de_passe != mdp_avant)
		ok = inscrire(db, &u, "wrong_passwords", nom_ou_null(mh_castreg_mdp_nom(mdp_avant)),
			      nom_ou_null(mh_castreg_mdp_nom(ch.mots_de_passe)));
	if (ch.a_mdp)
		r.mots_de_passe = ch.mots_de_passe;
	const char *mfa_avant = mh_castreg_mfa_politique(db, &c->app->cfg);
	if (ok && ch.a_mfa && strcmp(mfa_avant, mh_castreg_mfa_nom(ch.mfa)) != 0)
		ok = inscrire(db, &u, "mfa", json_string(mfa_avant), nom_ou_null(mh_castreg_mfa_nom(ch.mfa)));
	if (ch.a_mfa)
		r.mfa = ch.mfa;
	int64_t muette_avant = r.muette_s ? r.muette_s : c->app->cfg.silent_after_s;
	if (ok && ch.a_muette && ch.muette_s != muette_avant)
		ok = inscrire(db, &u, "silent_source_s", json_integer((json_int_t)muette_avant), json_integer(ch.muette_s));
	if (ch.a_muette)
		r.muette_s = ch.muette_s;
	if (ok && ch.a_action && ch.action != r.muette_action)
		ok = inscrire(db, &u, "silent_source_action", nom_ou_null(mh_castreg_action_nom(r.muette_action)),
			      nom_ou_null(mh_castreg_action_nom(ch.action)));
	if (ch.a_action)
		r.muette_action = ch.action;
	bool detail_change = ch.a_detail && ch.detail != e.detail;
	if (ok && detail_change) {
		ok = inscrire(db, &u, "log_detail", nom_ou_null(mh_castreg_detail_nom(e.detail)),
			      nom_ou_null(mh_castreg_detail_nom(ch.detail)));
		r.detail = ch.detail;
		r.detail_fin[0] = 0;
		ok = ok && (ch.detail != MH_DETAIL_24H || mh_castreg_date(time(nullptr) + 24 * 3600, 0, r.detail_fin));
	}
	bool l2_change = ch.a_l2 && ch.l2 != r.l2;
	if (ok && l2_change) {
		ok = inscrire(db, &u, "gps_l2_correction", nom_ou_null(mh_castreg_l2_nom(r.l2)),
			      nom_ou_null(mh_castreg_l2_nom(ch.l2)));
		r.l2 = ch.l2;
	}
	if (ok && ecrire_ports) {
		ok = inscrire(db, &u, "ports", nom_ou_null(mh_castreg_ports_nom(e.ports)),
			      nom_ou_null(mh_castreg_ports_nom(ch.ports)));
		time_t t = time(nullptr);
		ok = ok && mh_castreg_date(t, 0, r.ports_ecrit);
	}
	json_t *jr = ok ? mh_castreg_reglages_json(&r) : nullptr;
	char *texte = jr ? json_dumps(jr, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	json_decref(jr);
	if (texte) {
		const char *v[2] = {MH_CASTREG_CLE, texte};
		PGresult *q = mh_q(db,
				   "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
				   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				   2, v, nullptr);
		ok = mh_db_ok(q);
		PQclear(q);
		free(texte);
	} else {
		ok = false;
	}
	if (!ok) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "base", 0);
		goto deverrouiller;
	}
	/* Le fichier en dernier, avant la validation : s'il ne s'écrit pas, rien n'est gardé. */
	if (ecrire_ports) {
		mh_castreg_bloc_ecrire(ch.ports, e.tls_dir, &bloc);
		if (mh_buf_failed(&bloc) ||
		    mh_castreg_bloc_remplacer(yaml, yn, bloc.data, bloc.len, &neuf, err, sizeof err) != 0 ||
		    mh_castreg_ecrire_fichier(variable("HUB_CASTER_YAML"), yaml, yn, neuf.data, neuf.len, err,
					      sizeof err) != 0) {
			char m[640];
			snprintf(m, sizeof m, "caster.yaml non écrit : %s", err[0] ? err : "mémoire");
			mh_api_error(c, MH_E_CONFLICT, nullptr, m, 0);
			goto deverrouiller;
		}
	}
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "base", 0);
		goto deverrouiller;
	}
	commence = false;
	if (ecrire_ports)
		mh_info("ports d'écoute du caster : bloc balisé de caster.yaml réécrit (%s) ; s'applique au prochain "
			"redémarrage du caster",
			mh_castreg_ports_nom(ch.ports));
	if (detail_change)
		mh_publiques_oublier(); /* journal détaillé annoncé par la page Vie privée publique */
	if (detail_change || l2_change) {
		/* Ce qui a été gardé s'efface tout de suite ; le caster injoignable, la collecte reprend chaque minute. */
		if (mh_caster_sync(db, &c->app->cfg, err, sizeof err) < 0)
			mh_warn("réglages du caster : %s", err);
	}
	mh_info("réglages du caster changés dans le back-office (compte n° %lld)", (long long)u.id);
	repondre(c, db);
deverrouiller:
	if (commence)
		mh_db_rollback(db);
	pthread_mutex_unlock(&verrou_put);
	free(yaml);
	mh_buf_free(&bloc);
	mh_buf_free(&neuf);
fin:
	json_decref(corps);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/caster/hot-reload */
void mh_h_c_seul_caster_hot_reload(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_OPERATOR);
	if (!db)
		return;
	char err[512] = "";
	if (mh_caster_reload(&c->app->cfg, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_CASTER, *mh_caster_refuses() ? "caster_refused" : nullptr, err, 0);
	} else {
		mh_caster_note_reload(db);
		mh_resp_json(c, 200, json_pack("{s:b}", "ok", 1));
	}
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
