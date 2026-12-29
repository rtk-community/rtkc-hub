/*
 * Premières routes converties (étape 0) : santé, découverte, sous-titre.
 * Rust : crates/hub/src/api/core.rs (health, well_known) et api/branding.rs (get).
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "disques_hub.h"
#include "fond.h"
#include "json.h"
#include "outils_routes.h"
#include "poller_relance.h"
#include "log.h"
#include "mapi.h"
#include "nom_hub.h"
#include "routes.h"
#include "station.h"
#include "routes_nom_hub.h"
#include "text.h"

#include "mh_common.h"

/* Sous-titre par défaut : vide (aucun nom de réseau tiers ; décision du 17/12/2026, recette de
 * l'interface Vigie). Écart voulu avec le Rust, qui écrit le nom d'un réseau tiers. */
#define DEFAULT_TAGLINE ""

/* branding::tagline : réglage « hub:tagline » (chaîne JSON), blancs retirés, défaut sinon.
 * Rend une chaîne allouée, ou NULL si la base a refusé (erreur interne). */
static char *tagline(mh_app *app)
{
	mh_db *db = mh_db_acquire(app->db, 10000);
	if (!db)
		return nullptr;
	const char *v[1] = {"hub:tagline"};
	PGresult *r = mh_q(db, "SELECT value FROM settings WHERE key = $1", 1, v, nullptr);
	char *out = nullptr;
	if (!mh_db_ok(r))
		goto done;
	out = strdup(DEFAULT_TAGLINE);
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), JSON_DECODE_ANY, nullptr);
		if (j && json_is_string(j)) {
			const char *s = json_string_value(j);
			size_t a, n;
			mh_trim_unicode(s, json_string_length(j), &a, &n);
			if (n > 0) {
				char *t = strndup(s + a, n);
				if (t) {
					free(out);
					out = t;
				}
			}
		}
		json_decref(j);
	}
done:
	PQclear(r);
	mh_db_release(app->db, db);
	return out;
}

/* GET /api/v1/branding */
void mh_h_branding_get(mh_ctx *c)
{
	char *t = tagline(c->app);
	if (!t) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "lecture du sous-titre", 0);
		return;
	}
	mh_resp_json(c, 200, json_pack("{s:s, s:s}", "tagline", t, "default", DEFAULT_TAGLINE));
	free(t);
}

/* Sonde du caster de GET /health (audit de décembre 2026, P-07) : l'appel à l'API du caster
 * (10 s au plus) se fait dans un fil détaché, pas dans un fil de travail ; les requêtes attendent
 * son résultat sans fil (mh_ctx_wait), comme le Rust qui attend sans bloquer. Une seule sonde à
 * la fois : les requêtes qui arrivent pendant une sonde en prennent le résultat (un caster muet
 * et cent /health simultanés ne lancent qu'un appel et ne prennent aucun fil de travail). */
static pthread_mutex_t sonde_mu = PTHREAD_MUTEX_INITIALIZER;
static bool sonde_en_cours, sonde_ok;
static uint64_t sonde_lancee, sonde_finie; /* numéro de la dernière sonde lancée, finie */

static void sonde_caster(mh_app *app, void *arg)
{
	(void)arg;
	bool ok = mh_mapi_get(&app->cfg, "mem", nullptr) == 0;
	pthread_mutex_lock(&sonde_mu);
	sonde_ok = ok;
	sonde_finie = sonde_lancee;
	sonde_en_cours = false;
	pthread_mutex_unlock(&sonde_mu);
}

/* Rend le numéro de la sonde à attendre (lancée au besoin : travail détaché de fond.c, attendu
 * à l'arrêt du hub), 0 si aucun fil n'a pu partir. Le lancement se fait sous le verrou : une
 * requête ne peut pas attendre une sonde dont le lancement échoue. */
static uint64_t sonde_demander(mh_app *app)
{
	uint64_t n = 0;
	pthread_mutex_lock(&sonde_mu);
	if (sonde_en_cours) {
		n = sonde_lancee;
	} else if (mh_fond_lancer(app, sonde_caster, nullptr, nullptr) == 0) {
		/* La sonde publie son résultat sous ce même verrou : elle voit ce numéro. */
		sonde_en_cours = true;
		n = ++sonde_lancee;
	}
	pthread_mutex_unlock(&sonde_mu);
	return n;
}

struct health_wait {
	bool db_ok;
	uint64_t sonde;
};

/* GET /health */
void mh_h_core_health(mh_ctx *c)
{
	struct health_wait *w = c->wait_state, local;
	bool premier = !w;
	if (premier) {
		w = &local;
		w->db_ok = false;
		mh_db *db = mh_db_acquire(c->app->db, 10000);
		if (db) {
			PGresult *r = mh_q(db, "SELECT 1", 0, nullptr, nullptr);
			w->db_ok = mh_db_ok(r) && PQntuples(r) == 1;
			PQclear(r);
			mh_db_release(c->app->db, db);
		}
		w->sonde = sonde_demander(c->app);
	}
	bool caster;
	if (w->sonde == 0) {
		/* Aucun fil disponible : appel direct, comme avant. */
		caster = mh_mapi_get(&c->app->cfg, "mem", nullptr) == 0;
	} else {
		pthread_mutex_lock(&sonde_mu);
		bool fini = sonde_finie >= w->sonde;
		caster = sonde_ok;
		pthread_mutex_unlock(&sonde_mu);
		if (!fini) {
			struct health_wait *garde = premier ? malloc(sizeof *garde) : w;
			if (garde) {
				*garde = *w;
				mh_ctx_wait(c, garde, free, 0.02);
				return;
			}
			caster = mh_mapi_get(&c->app->cfg, "mem", nullptr) == 0;
		}
	}
	bool db_ok = w->db_ok;
	/* Tâches de fond (propre au hub C, poller_relance.h) : arrêtées ou bloquées, plus aucune alerte. */
	const mh_poller_etat fond = mh_poller_etat_lire();
	/* Propre au hub C : réserve d'un disque entamée, ou écriture refusée faute de place. Le code reste 200 : le
	 * hub répond et ne gagnerait rien à être relancé (sondes de Docker et de l'installation). */
	bool bas = mh_disques_bas(&c->app->cfg), refus = mh_db_place_refusee();
	bool ok = db_ok && (!fond.voulu || fond.ok) && !bas && !refus;
	json_t *j = json_pack("{s:s, s:b, s:b, s:s, s:s}", "status", ok ? "ok" : "degraded", "db", db_ok, "caster",
			      caster, "version", c->app->version, "auth", c->app->cfg.auth_off ? "off" : "on");
	if (j && fond.voulu && json_object_set_new(j, "poller", json_boolean(fond.ok)) != 0) {
		json_decref(j);
		j = nullptr;
	}
	if (j && (bas || refus))
		(void)json_object_set_new(j, "disk", json_string(refus ? "write_refused" : "reserve"));
	mh_resp_json(c, 200, j);
}

/* decipede::station_base_url */
char *mh_station_base_url(const mh_config *cfg)
{
	mh_buf b;
	mh_buf_init(&b, 4096);
	if (cfg->decipede_url) {
		size_t a, n;
		mh_trim_unicode(cfg->decipede_url, strlen(cfg->decipede_url), &a, &n);
		while (n && cfg->decipede_url[a + n - 1] == '/')
			n--;
		if (n || a == 0) {
			mh_buf_put(&b, cfg->decipede_url + a, n);
			return b.data ? mh_buf_steal(&b, nullptr) : strdup("");
		}
	}
	/* port : après le dernier « : » de HUB_TLS_BIND, entier u16 */
	long port = -1;
	if (cfg->tls_bind) {
		const char *p = strrchr(cfg->tls_bind, ':');
		p = p ? p + 1 : cfg->tls_bind;
		const char *q = p[0] == '+' ? p + 1 : p;
		char *end;
		long v = *q ? strtol(q, &end, 10) : -1;
		if (*q >= '0' && *q <= '9' && *end == '\0' && v >= 0 && v <= 65535)
			port = v;
		/* Le port publié par Docker peut différer du port d'écoute. */
		if (cfg->tls_port)
			port = cfg->tls_port;
	}
	const char *host = nullptr;
	for (size_t i = 0; i < cfg->tls_sans.n; i++) {
		const char *s = cfg->tls_sans.v[i];
		if (*s && strncmp(s, "127.", 4) && strcmp(s, "::1") && strcmp(s, "localhost") &&
		    strncmp(s, "10.88.", 6)) {
			host = s;
			break;
		}
	}
	if (host && port >= 0) {
		bool v6 = strchr(host, ':') != nullptr;
		if (port == 443)
			mh_buf_putf(&b, "https://%s%s%s", v6 ? "[" : "", host, v6 ? "]" : "");
		else
			mh_buf_putf(&b, "https://%s%s%s:%ld", v6 ? "[" : "", host, v6 ? "]" : "", port);
	} else {
		const char *u = cfg->public_url ? cfg->public_url : "https://hub";
		size_t n = strlen(u);
		while (n && u[n - 1] == '/')
			n--;
		mh_buf_put(&b, u, n);
	}
	return b.data ? mh_buf_steal(&b, nullptr) : strdup("");
}

/* GET /.well-known/rtkc-hub */
void mh_h_core_well_known(mh_ctx *c)
{
	const mh_config *cfg = &c->app->cfg;
	char *t = tagline(c->app);
	if (!t)
		t = strdup(DEFAULT_TAGLINE);
	char *nom = mh_nom_hub_garde(c->app);
	mh_buf name;
	mh_buf_init(&name, 4096);
	/* « <nom du hub> — <sous-titre> », nom de service que la Station montre pour un hub trouvé.
	 * Le nom est celui que l'administrateur a réglé (« hub:name », Système › Serveur), « RTKC Hub »
	 * par défaut (décision du propriétaire du 17/12/2026 : tout renommer en rtkc ; le Rust écrit
	 * « Hub de RTK Community », écart voulu, banc/ecarts_c.json). Le sous-titre étant vide par défaut côté
	 * C (DEFAULT_TAGLINE), le nom seul tant qu'aucun n'est réglé, sans tiret pendant. `service`
	 * garde l'identifiant « rtkc-hub » lu par les Stations déjà installées. */
	const char *n = nom ? nom : MH_NOM_HUB_DEFAUT;
	if (t && t[0])
		mh_buf_putf(&name, "%s — %s", n, t);
	else
		mh_buf_puts(&name, n);
	free(t);
	free(nom);
	json_t *url = json_null(), *port = json_null();
	if (cfg->tls_bind) {
		char *u = mh_station_base_url(cfg);
		if (u)
			url = json_string(u);
		free(u);
		const char *p = strrchr(cfg->tls_bind, ':');
		p = p ? p + 1 : cfg->tls_bind;
		const char *q = p[0] == '+' ? p + 1 : p;
		char *end;
		long v = *q ? strtol(q, &end, 10) : -1;
		if (*q >= '0' && *q <= '9' && *end == '\0' && v >= 0 && v <= 65535)
			port = json_integer(v);
	}
	mh_resp_header(&c->resp, "cache-control", "no-store");
	json_t *annonce = json_pack("{s:s, s:s, s:s, s:o, s:o}", "service", "rtkc-hub", "name",
				    name.data ? name.data : "", "version", c->app->version, "pairing_url",
				    url ? url : json_null(), "pairing_port", port);
	char *ca = nullptr, fp[100];
	size_t taille;
	if (cfg->tls_bind && mh_tls_public_info(cfg, &ca, &taille, fp))
		json_object_set_new(annonce, "ca_fingerprint_sha256", json_string(fp));
	free(ca);
	mh_resp_json(c, 200, annonce);
	mh_buf_free(&name);
}

/* PUT /api/v1/branding (administrateur) : vide → retour au sous-titre par défaut. */
void mh_h_branding_put(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "tagline", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_body_axum(c, "Put", f, 1) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	/* chars().filter(|c| !c.is_control()) : catégorie Cc (U+0000–U+001F, U+007F–U+009F) */
	mh_buf t;
	mh_buf_init(&t, 0);
	const unsigned char *s = (const unsigned char *)f[0].s;
	for (size_t i = 0; i < f[0].len;) {
		size_t w = s[i] < 0x80 ? 1 : s[i] < 0xE0 ? 2 : s[i] < 0xF0 ? 3 : 4;
		bool cc = s[i] < 0x20 || s[i] == 0x7F || (s[i] == 0xC2 && i + 1 < f[0].len && s[i + 1] >= 0x80 && s[i + 1] <= 0x9F);
		if (!cc)
			mh_buf_put(&t, s + i, w);
		i += w;
	}
	size_t a = 0, n = 0;
	if (t.data)
		mh_trim_unicode(t.data, t.len, &a, &n);
	if (mh_buf_failed(&t)) {
		mh_buf_free(&t);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (mh_utf8_chars(t.data ? t.data + a : "", n) > 80) {
		mh_buf_free(&t);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "sous-titre trop long (80 caractères au plus)", 0);
		goto done;
	}
	PGresult *r;
	if (n == 0) {
		const char *v[1] = {"hub:tagline"};
		r = mh_q(db, "DELETE FROM settings WHERE key = $1", 1, v, nullptr);
	} else {
		json_t *js = json_stringn(t.data + a, n);
		mh_buf d;
		mh_buf_init(&d, 0);
		if (!js || mh_json_dump(js, &d) != 0) {
			json_decref(js);
			mh_buf_free(&d);
			mh_buf_free(&t);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		json_decref(js);
		const char *v[2] = {"hub:tagline", d.data};
		static const unsigned ty[2] = {MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db,
			  "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())\n"
			  "             ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			  2, v, nullptr, ty);
		mh_buf_free(&d);
	}
	mh_buf_free(&t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	PQclear(r);
	mh_db_release(c->app->db, db);
	db = nullptr;
	mh_h_branding_get(c);
done:
	mh_fields_free(f, 1);
	mh_user_free(&u);
out:
	if (db)
		mh_db_release(c->app->db, db);
}
