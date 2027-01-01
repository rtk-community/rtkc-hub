/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Serveur hôte (crates/hub/src/api/host.rs : get, redundancy, history, report, security_event,
 * request, cancel_request). Les rapports et événements viennent de l'agent `hub-host` (jeton
 * X-Host-Token) ; les demandes d'action sont seulement enregistrées en base et transmises à
 * l'agent à son prochain relevé : le hub n'exécute rien lui-même.
 */
#include <arpa/inet.h>
#include <inttypes.h>
#include <math.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "chrono.h"
#include "comptes.h"
#include "disques_hub.h"
#include "garde.h"
#include "host.h"
#include "json.h"
#include "local_ctl.h"
#include "log.h"
#include "outils_routes.h"
#include "planif.h"
#include "poller_relance.h"
#include "programmes.h"
#include "query.h"
#include "sauvegarde.h"
#include "sql_rust.h"
#include "versions_etiquette.h"
#include "versions_routes.h"

#include "mh_common.h"

static int64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static const json_t *at(const json_t *v, const char *k)
{
	return json_is_object(v) ? json_object_get(v, k) : nullptr;
}

/* Jeton X-Host-Token de l'agent : vrai s'il est celui de HOST_AGENT_TOKEN, sinon 401 écrit. */
static bool host_token(mh_ctx *c)
{
	const char *expected = c->app->cfg.host_agent_token;
	const mh_slice *g = mh_header_str(c, "x-host-token");
	if (!expected || !g || g->n == 0 || g->n != strlen(expected) || CRYPTO_memcmp(g->p, expected, g->n) != 0) {
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		return false;
	}
	return true;
}

/* ------------------------------------------------------------------ redundancy */

/* GET /api/v1/host/redundancy (équipe) : projection du rapport local, jamais d'autorité. */
void mh_h_host_redundancy(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	mh_db_release(c->app->db, db);
	db = nullptr;
	if (mh_staff(c, &u)) {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_redundancy_status(&b);
		if (mh_buf_failed(&b)) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "controller report unavailable", 0);
		} else {
			mh_resp_text(c, 200, "application/json", b.data, b.len);
			mh_resp_header(&c->resp, "cache-control", "no-store");
		}
		mh_buf_free(&b);
	}
	mh_user_free(&u);
out:
	if (db)
		mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ security_event */

/* text(k, max) : caractères ASCII alphanumériques ou « .:-, » seulement, `max` au plus. */
static void text(const json_t *b, const char *k, size_t max, char *out)
{
	const json_t *v = at(b, k);
	size_t n = 0;
	if (json_is_string(v)) {
		const char *s = json_string_value(v);
		size_t l = json_string_length(v);
		for (size_t i = 0; i < l && n < max; i++) {
			unsigned char ch = (unsigned char)s[i];
			if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
			    (ch && strchr(".:-, ", ch)))
				out[n++] = (char)ch;
		}
	}
	out[n] = '\0';
}

/* POST /api/v1/host/security-event (agent : pare-feu de l'hôte) */
void mh_h_host_security_event(mh_ctx *c)
{
	json_t *b = nullptr;
	mh_db *db = nullptr;
	if (mh_body_value(c, &b) != 0 || !host_token(c))
		goto out;
	char kind[21], src[65], ports[201], when[41];
	text(b, "kind", 20, kind);
	text(b, "src", 64, src);
	text(b, "ports", 200, ports);
	text(b, "at", 40, when);
	unsigned char ip[16];
	if (inet_pton(AF_INET, src, ip) != 1 && inet_pton(AF_INET6, src, ip) != 1) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "adresse source illisible", 0);
		goto out;
	}
	/* Dans l'alerte et sa clé : l'adresse abrégée (audit de conservation, décision D4). */
	char abr[MH_IP_TRONQUEE_MAX];
	mh_ip_tronquee(src, strlen(src), abr);
	bool blocked = json_is_true(at(b, "blocked"));
	const char *level;
	mh_buf m;
	mh_buf_init(&m, 0);
	if (!strcmp(kind, "piege")) {
		level = "critical";
		mh_buf_putf(&m,
			    "Appareil suspect sur le réseau local : %s a tenté le(s) port(s) piège %s (%s). Aucun service n'y répond ici : seul un balayage ou un logiciel malveillant les essaie. "
			    "Cause probable : un appareil de votre réseau est peut-être compromis, ou un outil d'inventaire. "
			    "Que faire : identifiez l'appareil %s (liste des appareils de la box), isolez-le ou débranchez-le s'il n'est pas à vous, puis changez les mots de passe qu'il a pu voir.",
			    abr, ports, when, abr);
	} else if (!strcmp(kind, "balayage")) {
		level = "warning";
		mh_buf_putf(&m,
			    "Balayage de ports depuis %s : ports %s essayés en peu de temps (%s)%s. "
			    "Cause probable : un robot d'internet qui cherche des services ouverts%s. "
			    "Que faire : rien si l'adresse est inconnue et bloquée ; vérifiez que la box ne redirige que WireGuard (UDP 51820), que l'UPnP est coupé et qu'aucune machine n'est en DMZ.",
			    abr, ports, when,
			    blocked ? " ; adresse bloquée une heure" : " ; adresse du réseau local, non bloquée",
			    blocked ? "" : ", ou un appareil du réseau local compromis (à identifier)");
	} else {
		mh_buf_free(&m);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "événement inconnu (piege, balayage)", 0);
		goto out;
	}
	time_t t = time(nullptr);
	struct tm tm;
	char hour[16], key[160];
	gmtime_r(&t, &tm);
	strftime(hour, sizeof hour, "%Y%m%d%H", &tm);
	snprintf(key, sizeof key, "pare-feu:%s:%s:%s", kind, abr, hour);
	db = mh_db_or_500(c);
	if (db && !mh_buf_failed(&m)) {
		mh_securite_alerte(c, db, key, level, m.data);
		mh_resp_json(c, 200, json_pack("{s:b}", "ok", 1));
	}
	mh_buf_free(&m);
out:
	if (db)
		mh_db_release(c->app->db, db);
	json_decref(b);
}

/* ------------------------------------------------------------------ report */

static void alert_set(mh_db *db, bool active, const char *key, const char *level, const char *msg)
{
	if (active)
		mh_alert_raise_mp(db, key, level, "serveur", nullptr, msg);
	else
		mh_alert_resolve(db, key);
}

static bool level_is(const json_t *r, const char *l)
{
	const json_t *v = at(r, "level");
	return json_is_string(v) && !strcmp(json_string_value(v), l) && json_string_length(v) == strlen(l);
}

/* Propre au hub C : l'alerte « hub:poller » (poller_relance.h) est-elle ouverte ? */
static bool taches_arretees(mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT 1 FROM alerts WHERE key = 'hub:poller' AND resolved_at IS NULL", 0, nullptr,
			   nullptr);
	bool oui = mh_db_ok(r) && PQntuples(r) > 0;
	PQclear(r);
	return oui;
}

static bool cle_est(const mh_buf *k, const char *cle)
{
	return !mh_buf_failed(k) && k->len == strlen(cle) && !memcmp(k->data, cle, k->len);
}

/* Une mesure absente ou indéterminée ne peut ni ouvrir ni fermer une alerte. */
static void alertes_serveur(mh_db *db, const json_t *b)
{
	const json_t *horloge = at(at(b, "data"), "clock");
	const json_t *synchrone = at(horloge, "synchronized");
	bool retard = json_is_false(synchrone) && json_integer_value(at(horloge, "unsynced_s")) >= 900;
	if (retard || json_is_true(synchrone))
		alert_set(db, retard, "host:clock", "warning",
			  "Horloge du serveur non synchronisée depuis au moins 15 minutes. "
			  "Vérifiez le service de temps avec timedatectl status.");

	const json_t *inventaire = at(b, "updates");
	const json_t *valeur = at(inventaire, "firewall");
	if (!json_is_string(valeur) || mh_inventaire_ancien(at(inventaire, "at"), now_ns()))
		return;
	const char *etat = json_string_value(valeur);
	if (json_string_length(valeur) != strlen(etat))
		return;
	bool absent = !strcmp(etat, "absent");
	if (absent || !strcmp(etat, "enabled") || !strcmp(etat, "unmanaged"))
		alert_set(db, absent, "host:firewall", "warning",
			  "Le pare-feu du hub n’est pas chargé. "
			  "Consultez la page Serveur pour l’appliquer et confirmer la connexion.");
}

/* check_alerts : stockage, température, disque, mémoire, bridage, conteneurs. */
static void check_alerts(const mh_app *app, mh_db *db, const json_t *b)
{
	const json_t *storage = at(at(b, "data"), "storage");
	json_t *findings = mh_host_storage_findings(storage);
	static const char *const CATS[] = {"fill", "smart", "placement"};
	for (int k = 0; k < 3 && findings; k++) {
		bool bad = false, info = false, crit = false;
		for (size_t i = 0; i < json_array_size(findings); i++) {
			const json_t *r = json_array_get(findings, i);
			if (strcmp(json_string_value(at(r, "category")), CATS[k]) != 0)
				continue;
			bad = bad || level_is(r, "warn") || level_is(r, "crit");
			info = info || level_is(r, "info");
			crit = crit || level_is(r, "crit");
		}
		bool known = true;
		if (k == 2) {
			const json_t *p = at(storage, "placements");
			known = json_is_array(p) && json_array_size(p) > 0;
			for (size_t i = 0; known && i < json_array_size(p); i++)
				known = json_is_string(at(json_array_get(p, i), "kind"));
		}
		if (json_is_true(at(storage, "available")) && (bad || (known && !info))) {
			char key[32];
			snprintf(key, sizeof key, "host:storage:%s", CATS[k]);
			alert_set(db, bad, key, crit ? "critical" : "warning",
				  k == 0   ? "Un volume de données est presque plein"
				  : k == 1 ? "La santé SMART d’un disque nécessite une vérification"
					   : "Des données importantes sont sur SD alors qu’un SSD est disponible");
		}
	}
	json_decref(findings);
	char m[128];
	const json_t *v;
	if (json_is_number(v = at(b, "temp_c"))) {
		double t = json_number_value(v);
		snprintf(m, sizeof m, "température du processeur %.0f °C", t);
		alert_set(db, t >= 80.0, "host:temp", "critical", m);
	}
	if (json_is_number(v = at(b, "disk_used_pct"))) {
		double d = json_number_value(v);
		snprintf(m, sizeof m, "disque rempli à %.0f %%", d);
		alert_set(db, d >= 90.0, "host:disk", "warning", m);
	}
	if (json_is_number(v = at(b, "mem_used_pct"))) {
		double d = json_number_value(v);
		snprintf(m, sizeof m, "mémoire utilisée à %.0f %%", d);
		alert_set(db, d >= 92.0, "host:mem", "warning", m);
	}
	if (json_is_boolean(v = at(b, "throttled")))
		alert_set(db, json_is_true(v), "host:throttled", "critical",
			  "Raspberry Pi bridé : sous-tension ou limitation thermique (vcgencmd get_throttled)");
	alertes_serveur(db, b);
	/* Propre au hub C : sauvegardes seulement sur ce serveur (aucune copie hors machine, ou trop
	 * ancienne). Alerte de sécurité, toujours allumée ; évaluée à chaque inventaire (10 min). */
	{
		mh_buf hm;
		mh_buf_init(&hm, 0);
		int e = mh_sauvegarde_recente(app) ? MH_HORS_MACHINE_OK :
						      mh_host_hors_machine(at(b, "inventory"), now_ns(), &hm);
		if (e != MH_HORS_MACHINE_INCONNU && !mh_buf_failed(&hm))
			alert_set(db, e == MH_HORS_MACHINE_ALERTE, MH_HORS_MACHINE_CLE, "warning", hm.data ? hm.data : "");
		mh_buf_free(&hm);
	}
	const json_t *cs = at(at(b, "data"), "containers");
	for (size_t i = 0; json_is_array(cs) && i < json_array_size(cs); i++) {
		const json_t *c = json_array_get(cs, i);
		const json_t *nm = json_is_string(at(c, "service")) ? at(c, "service") : at(c, "name");
		const json_t *st = at(c, "state"), *hl = at(c, "health"), *ss = at(c, "status");
		bool arrete = !(json_is_string(st) && json_string_length(st) == 7 && !strcmp(json_string_value(st), "running"));
		bool bad = arrete || (json_is_string(hl) && json_string_length(hl) == 9 && !strcmp(json_string_value(hl), "unhealthy"));
		mh_buf k, msg;
		mh_buf_init(&k, 0);
		mh_buf_init(&msg, 0);
		mh_buf_puts(&k, "host:container:");
		mh_buf_puts(&msg, "conteneur ");
		for (mh_buf *x = &k; x; x = x == &k ? &msg : nullptr) {
			if (json_is_string(nm))
				mh_buf_put(x, json_string_value(nm), json_string_length(nm));
			else
				mh_buf_puts(x, "?");
		}
		mh_buf_puts(&msg, " : ");
		if (json_is_string(ss))
			mh_buf_put(&msg, json_string_value(ss), json_string_length(ss));
		else
			mh_buf_puts(&msg, "arrêté");
		/* Propre au hub C : sonde de la copie de nuit (deploy/backup.sh, « sante »). */
		if (bad && !arrete && cle_est(&k, "host:container:backup")) {
			mh_buf_reset(&msg);
			mh_buf_puts(&msg, "sauvegarde de la nuit en échec, ou aucune copie depuis plus de 26 h : la cause est dans"
					  " « docker compose logs backup » (disque plein, base bloquée, mot de passe de la base,"
					  " ou machine éteinte à l'heure de la copie). L'alerte se ferme à la prochaine copie"
					  " réussie ; pour la faire tout de suite :"
					  " docker compose exec backup sh /usr/local/bin/hub-backup maintenant");
		}
		/* Propre au hub C : sonde du back-office en défaut parce que mh-poller est arrêté : « hub:poller » le
		 * dit déjà, avec la cause et quoi faire. */
		bool deja = bad && !arrete && cle_est(&k, "host:container:backoffice") && taches_arretees(db);
		/* texte lié par sqlx : un octet nul fait échouer la requête (erreur ignorée) */
		if (!deja && !mh_buf_failed(&k) && !mh_buf_failed(&msg) && strlen(k.data) == k.len && strlen(msg.data) == msg.len)
			alert_set(db, bad, k.data, "critical", msg.data);
		mh_buf_free(&k);
		mh_buf_free(&msg);
	}
}

/* Valeur JSON en texte (paramètre jsonb), ou nullptr. À libérer. */
static char *json_text(const json_t *v)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_json_dump(v, &b) != 0 || mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	return mh_buf_steal(&b, nullptr);
}

/* Propre au hub C (incident du 20/12/2026 : une demande annulée dans Vigie avait été exécutée par
 * l'hôte, faute d'annulation transmise). Une demande d'action vaut 10 minutes : passé ce délai elle
 * est retirée et l'hôte la refuse (not_after) ; il faut la redemander. Son état est renvoyé à
 * chaque relevé (« demande ») à l'agent qui le sait lire (« demande_v »: 1 dans son relevé), pour
 * qu'il retire le fichier de l'hôte dès l'annulation ; un autre relevé reçoit la réponse du Rust. */
#define SQL_C_HOST_EXPIRE_COURT \
	"UPDATE host_state SET request = NULL, request_sent_at = NULL WHERE id = 1 AND request IS NOT NULL" \
	" AND (requested_at IS NULL OR requested_at < now() - interval '10 minutes')"
#define SQL_C_HOST_DEMANDE \
	"SELECT json_build_object('action', request," \
	" 'id', to_char(requested_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"')," \
	" 'requested_at', to_char(requested_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')," \
	" 'not_after', to_char((requested_at + interval '10 minutes') AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"')," \
	" 'requested_by', requested_by)::text FROM host_state WHERE id = 1 AND request IS NOT NULL AND requested_at IS NOT NULL"
#define SQL_C_HOST_CANCEL \
	"UPDATE host_state h SET request = NULL, request_sent_at = NULL" \
	" FROM (SELECT request AS ancienne FROM host_state WHERE id = 1 FOR UPDATE) o WHERE h.id = 1 RETURNING o.ancienne"
/* SQL_HOST_REQUEST du Rust, qui rend aussi l'autre action encore valable dont elle a pris la place. */
#define SQL_C_HOST_REQUEST \
	"UPDATE host_state h SET request = $1, requested_by = $2, requested_at = now(), request_sent_at = NULL" \
	" FROM (SELECT request AS ancienne, requested_at AS quand FROM host_state WHERE id = 1 FOR UPDATE) o WHERE h.id = 1" \
	" RETURNING CASE WHEN o.ancienne IN ('upgrade', 'prune', 'reboot') AND o.quand >= now() - interval '10 minutes' THEN o.ancienne END"
/* Une demande autre qu'une mise à jour du hub attend-elle la machine ? */
#define SQL_C_HOST_AUTRE_DEMANDE \
	"SELECT 1 FROM host_state WHERE id = 1 AND request IS NOT NULL AND request <> 'hub-update' AND request NOT LIKE 'hub-update@%'"
static bool exec_ok(mh_ctx *c, PGresult *r)
{
	if (mh_db_ok(r)) {
		PQclear(r);
		return true;
	}
	mh_db_error(c, r);
	PQclear(r);
	return false;
}

/* Relevé que la base n'a pas pu ranger : mh-poller ne verra pas les disques que l'agent seul voit. */
static void disques_non_ranges(mh_ctx *c, mh_db *db, const json_t *volumes)
{
	mh_disques ici = {.n = 0}, l = {.n = 0};
	mh_disques_locaux(&ici, &c->app->cfg);
	mh_disques_volumes(&l, volumes);
	for (size_t i = 0; i < l.n; i++) {
		bool vu = !mh_reserve_suspendre(l.d[i].place.total, l.d[i].place.libre, false);
		for (size_t k = 0; k < ici.n; k++)
			vu = vu || ici.d[k].place.dev == l.d[i].place.dev;
		if (vu)
			continue;
		char cle[64], m[400];
		mh_disque_cle(&l.d[i], cle);
		mh_disque_message(&l.d[i], m);
		mh_alert_raise(db, cle, "critical", "serveur", m);
	}
}

/* POST /api/v1/host/report (agent) : relevé, inventaire, mises à jour, résultat d'une action ;
 * rend la demande d'action en attente (une seule fois). */
void mh_h_host_report(mh_ctx *c)
{
	json_t *b = nullptr;
	mh_db *db = nullptr;
	char *texts[4] = {nullptr, nullptr, nullptr, nullptr};
	if (mh_body_value(c, &b) != 0 || !host_token(c))
		goto out;
	if (!(db = mh_db_or_500(c)))
		goto out;
	const json_t *volumes = at(at(b, "data"), "hub_volumes");
	mh_disques_retenir(volumes);
	static const char *const KEYS[8] = {"cpu_pct", "load_1", "temp_c", "mem_used_pct", "swap_used_pct",
					    "disk_used_pct", "net_rx_bps", "net_tx_bps"};
	char nums[8][40];
	const char *v[10];
	static const unsigned t[10] = {MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8,
				       MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_BOOL, MH_OID_JSONB};
	for (int k = 0; k < 8; k++) {
		const json_t *x = at(b, KEYS[k]);
		if (json_is_number(x)) {
			mh_f64s(json_number_value(x), nums[k]);
			v[k] = nums[k];
		} else {
			v[k] = nullptr;
		}
	}
	const json_t *th = at(b, "throttled");
	v[8] = json_is_boolean(th) ? (json_is_true(th) ? "true" : "false") : nullptr;
	const json_t *data = at(b, "data");
	json_t *empty = json_object();
	texts[0] = json_text(data ? data : empty);
	json_decref(empty);
	if (!texts[0]) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	v[9] = texts[0];
	if (!exec_ok(c, mh_qt(db, SQL_HOST_REPORT_METRICS, 10, v, nullptr, t))) {
		disques_non_ranges(c, db, volumes);
		goto out;
	}
	static const unsigned tj[1] = {MH_OID_JSONB};
	const json_t *inv = at(b, "inventory");
	if (json_is_object(inv)) {
		const char *p[1] = {texts[1] = json_text(inv)};
		if (!p[0] || !exec_ok(c, mh_qt(db, SQL_HOST_REPORT_INVENTORY, 1, p, nullptr, tj)))
			goto fail;
	}
	const json_t *up = at(b, "updates");
	if (json_is_object(up) && json_object_size(up) > 0) {
		const char *p[1] = {texts[2] = json_text(up)};
		if (!p[0] || !exec_ok(c, mh_qt(db, SQL_HOST_REPORT_UPDATES, 1, p, nullptr, tj)))
			goto fail;
		mh_versions_relevees(db, up); /* propre au C : recherche des versions publiées (routes_versions.c) */
	}
	const json_t *la = at(b, "last_action");
	if (json_is_object(la)) {
		const char *p[1] = {texts[3] = json_text(la)};
		if (!p[0] || !exec_ok(c, mh_qt(db, SQL_HOST_REPORT_LAST_ACTION, 1, p, nullptr, tj)))
			goto fail;
	}
	if (!exec_ok(c, mh_q(db, SQL_HOST_REPORT_TOUCH, 0, nullptr, nullptr)) ||
	    !exec_ok(c, mh_q(db, SQL_HOST_REPORT_EXPIRE, 0, nullptr, nullptr)) ||
	    !exec_ok(c, mh_q(db, SQL_C_HOST_EXPIRE_COURT, 0, nullptr, nullptr)))
		goto out;
	mh_planif_livrer(c, db); /* propre au C : actions planifiées (routes_planif.c), désactivé par défaut */
	mh_versions_revoir_demande(db); /* propre au C : version suspendue depuis le clic (routes_versions.c) */
	PGresult *r = mh_q(db, SQL_HOST_REPORT_PENDING, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		exec_ok(c, r);
		goto out;
	}
	json_t *pending = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)
				  ? json_stringn(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0))
				  : json_null();
	PQclear(r);
	json_t *demande = nullptr;
	if (json_integer_value(at(b, "demande_v")) == 1) {
		r = mh_q(db, SQL_C_HOST_DEMANDE, 0, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			json_decref(pending);
			exec_ok(c, r);
			goto out;
		}
		demande = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)
				  ? mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0))
				  : json_null();
		PQclear(r);
		if (!demande)
			demande = json_null();
	}
	check_alerts(c->app, db, b);
	json_t *rep = json_pack("{s:b, s:o}", "ok", 1, "request", pending ? pending : json_null());
	if (rep && demande)
		json_object_set_new(rep, "demande", demande);
	else
		json_decref(demande);
	mh_resp_json(c, 200, rep);
	goto out;
fail:
	if (c->resp.status == 0 || c->resp.status == 200)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
out:
	for (int k = 0; k < 4; k++)
		free(texts[k]);
	if (db)
		mh_db_release(c->app->db, db);
	json_decref(b);
}

/* ------------------------------------------------------------------ get, history */

/* Valeur JSON d'une cellule (nullptr si NULL ou illisible). */
static json_t *cell(const PGresult *r, int row, int col)
{
	if (PQntuples(r) <= row || PQgetisnull(r, row, col))
		return nullptr;
	return mh_json_parse_serde(PQgetvalue(r, row, col), (size_t)PQgetlength(r, row, col));
}

/* GET /api/v1/host (équipe) : dernier relevé, état, base, suggestions. */
void mh_h_host_get(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	json_t *last = nullptr, *state = nullptr, *dbv = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	PGresult *r = mh_q(db, SQL_HOST_LAST, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		exec_ok(c, r);
		goto done;
	}
	bool has_last = PQntuples(r) > 0;
	last = cell(r, 0, 0);
	PQclear(r);
	if (has_last && !last) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "JSON de la base illisible", 0);
		goto done;
	}
	r = mh_q(db, SQL_HOST_STATE, 0, nullptr, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	if (!(state = mh_json_cell(c, r)))
		goto done;
	r = mh_q(db, SQL_HOST_AVERAGES, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		exec_ok(c, r);
		goto done;
	}
	double avg[5] = {0};
	bool has[5] = {false};
	bool row = PQntuples(r) > 0;
	for (int k = 0; row && k < 5; k++)
		if ((has[k] = !PQgetisnull(r, 0, k)))
			avg[k] = strtod(PQgetvalue(r, 0, k), nullptr);
	PQclear(r);
	if (!(dbv = mh_json_cell(c, mh_q(db, SQL_HOST_DB, 0, nullptr, nullptr))))
		goto done;
	int64_t now = now_ns();
	json_t *sug = mh_host_suggest(last, state, row, avg, has, dbv, c->app->cfg.retention_days, now);
	if (mh_host_detail_c(c->req->query.p, c->req->query.n))
		mh_host_codes(sug);
	else if (last)
		mh_host_sans_detail_c(last);
	mh_programmes_vue(state, now); /* propre au C : programmes extérieurs, valeurs contrôlées */
	/* stale : relevé de plus de 120 s (num_seconds), ou absent, ou date illisible */
	bool stale = true;
	const json_t *a = at(last, "at");
	int64_t s;
	int32_t ns;
	if (json_is_string(a) && mh_rfc3339_strict(json_string_value(a), json_string_length(a), &s, &ns)) {
		/* num_seconds : vers zéro (secondes négatives et nanosecondes non nulles : +1) */
		int64_t ds = mh_since_secs(now, s, ns), dn = mh_since_nanos(now, s, ns);
		stale = (ds < 0 && dn > 0 ? ds + 1 : ds) > 120;
	}
	json_t *rep = json_pack("{s:O, s:b, s:O, s:O, s:o, s:b, s:I}", "last", last ? last : json_null(), "stale", stale,
				"state", state, "db", dbv, "suggestions", sug ? sug : json_array(), "agent_configured",
				c->app->cfg.host_agent_token != nullptr, "retention_days",
				(json_int_t)c->app->cfg.retention_days);
	/* Tâches de fond (poller_relance.h), pour Vigie ; absent si ce hub ne les lance pas. */
	const mh_poller_etat f = mh_poller_etat_lire();
	if (rep && f.voulu && mh_host_detail_c(c->req->query.p, c->req->query.n)) {
		char vie[64] = "";
		bool vu = f.vie_s && mh_chrono_secs(f.vie_s, 0, vie);
		if (json_object_set_new(rep, "background_tasks",
					json_pack("{s:b, s:s?, s:I}", "ok", f.ok, "last_sign_at", vu ? vie : nullptr,
						  "stops", (json_int_t)f.arrets)) != 0) {
			json_decref(rep);
			rep = nullptr;
		}
	}
	mh_resp_json(c, 200, rep);
done:
	mh_user_free(&u);
out:
	json_decref(last);
	json_decref(state);
	json_decref(dbv);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/host/history?hours= (équipe) : moyennes par tranche (360 points au plus). */
void mh_h_host_history(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "hours", .type = MH_Q_F64}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 1) != 0 || !mh_staff(c, &u))
		goto done;
	/* unwrap_or(6.0).clamp(0.5, 744.0) : NaN reste NaN */
	double hours = q[0].present ? q[0].f : 6.0;
	if (!isnan(hours))
		hours = hours < 0.5 ? 0.5 : hours > 744.0 ? 744.0 : hours;
	double bucket = hours * 3600.0 / 360.0;
	bucket = ceil(isnan(bucket) || bucket < 30.0 ? 30.0 : bucket); /* f64::max ignore NaN */
	char hs[40], bs[40];
	mh_f64s(hours * 3600.0, hs);
	mh_f64s(bucket, bs);
	const char *v[2] = {hs, bs};
	static const unsigned t[2] = {MH_OID_FLOAT8, MH_OID_FLOAT8};
	json_t *pts = mh_json_cell(c, mh_qt(db, SQL_HOST_HISTORY, 2, v, nullptr, t));
	if (pts)
		mh_resp_json(c, 200, json_pack("{s:f, s:o}", "bucket_s", bucket, "points", pts));
done:
	mh_user_free(&u);
out:
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ request, cancel_request */

/* POST /api/v1/host/request (administrateur) : upgrade, hub-update, prune, reboot ; propre au C :
 * hub-update@vX.Y.Z, la version publiée que Vigie montre (versions_hub.h), et aucune autre. */
void mh_h_host_request(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "action", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body(c, "RequestBody", f, 1) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	static const char *const OK[] = {"upgrade", "hub-update", "prune", "reboot"};
	bool known = false;
	for (int k = 0; k < 4; k++)
		known = known || (f[0].len == strlen(OK[k]) && !memcmp(f[0].s, OK[k], f[0].len));
	const char *version = f[0].len == strlen(f[0].s) ? mh_vh_demandee(f[0].s) : nullptr;
	if (!known && !version) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "action inconnue (upgrade, hub-update, prune, reboot)", 0);
		goto done;
	}
	if (!c->app->cfg.host_agent_token) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "agent serveur non configuré (HOST_AGENT_TOKEN)", 0);
		goto done;
	}
	/* Une mise à jour du hub remplace toute demande en attente (dit dans la « note ») ; une autre action ne
	 * remplace jamais une mise à jour du hub demandée. */
	bool maj = version || !strcmp(f[0].s, "hub-update");
	if (mh_nul_500(c, u.name, u.name_len) || (maj ? mh_maj_refuser(c, MH_MAJ_REFUS) : mh_maj_refuser_action(c, db)))
		goto done;
	if (version) {
		int ici = mh_versions_installable(db, version);
		if (ici <= 0) {
			mh_api_error(c, ici < 0 ? MH_E_INTERNAL : MH_E_CONFLICT, nullptr,
				     ici < 0 ? nullptr : "cette version n'est pas, ou n'est plus, proposée à ce hub : relancer la recherche", 0);
			goto done;
		}
	}
	const char *v[2] = {f[0].s, u.name};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_C_HOST_REQUEST, 2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		exec_ok(c, r);
		goto done;
	}
	char remplacee[16] = "", note[256];
	if (maj && PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) /* les autres : réponse du Rust */
		snprintf(remplacee, sizeof remplacee, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	snprintf(note, sizeof note, "%s%s%s",
		 "transmise à l'agent au prochain relevé (≤ 30 s), exécutée par l'hôte au prochain passage du minuteur (≤ 5 min)",
		 *remplacee ? " ; remplace la demande en attente : " : "", remplacee);
	/* Auteur : numéro du compte au journal (jamais son nom) ; son nom reste dans requested_by. */
	mh_warn("demande d'action serveur (%s) par le compte n°%" PRId64, f[0].s, u.id);
	json_t *rep = json_pack("{s:b, s:s, s:s}", "ok", 1, "action", f[0].s, "note", note);
	if (rep && *remplacee)
		json_object_set_new(rep, "remplace", json_string(remplacee));
	mh_resp_json(c, 200, rep);
done:
	mh_user_free(&u);
out:
	mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/host/request (administrateur) */
void mh_h_host_cancel_request(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	/* Mise à jour commencée : trop tard pour elle, pas pour une autre action qui attend. */
	PGresult *a = mh_q(db, SQL_C_HOST_AUTRE_DEMANDE, 0, nullptr, nullptr);
	bool su = mh_db_ok(a), autre = su && PQntuples(a) > 0;
	if (!su)
		mh_db_error(c, a);
	PQclear(a);
	if (su && (autre || !mh_maj_refuser(c, "trop tard pour annuler : la mise à jour a commencé"))) {
		/* L'agent retire la demande du dossier de l'hôte à son prochain relevé (≤ 30 s). */
		PGresult *r = mh_q(db, SQL_C_HOST_CANCEL, 0, nullptr, nullptr);
		if (mh_db_ok(r)) {
			bool avait = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0);
			char ancienne[64] = "";
			if (avait)
				snprintf(ancienne, sizeof ancienne, "%s", PQgetvalue(r, 0, 0));
			PQclear(r);
			if (avait)
				mh_warn("demande d'action serveur (%s) annulée par le compte n°%" PRId64, ancienne, u.id);
			mh_resp_json(c, 200, json_pack("{s:b}", "ok", 1));
		} else {
			exec_ok(c, r);
		}
	}
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
