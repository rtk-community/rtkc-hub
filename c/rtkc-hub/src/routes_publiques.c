/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pages publiques Vigie du hub C (cœur : publiques.c ; gabarit : publiques_vigie.c), PROPRES AU
 * HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404) :
 *
 *   GET /etat, /couverture, /couverture.geojson, /recepteurs, /bilan [?lang=fr|en] (et /aide,
 *       /vie-privee par leurs routes d'avant) : sans compte ; tant que la page est éteinte
 *       (réglage de l'administrateur, éteint par défaut), 404 avec la page « fonction éteinte »
 *       (le GeoJSON : 404 sans corps), jamais l'ancienne page ; 429 au-delà des visites permises
 *       par adresse ; Cache-Control public.
 *   GET /rover [?lang=fr|en]  application web des rovers (route d'avant, core::rover_page) : page
 *       Vigie si elle est allumée (pages_publiques.rover), sinon 404 avec la page « fonction éteinte »
 *   GET /rover-vigie.webmanifest, /rover-vigie-icone.svg (et /rover-vigie-sw.js, routes_rover_vigie.c) :
 *       manifeste, icône et service worker de l'application installable ; 404 si /rover est éteinte
 *   GET /api/v1/public-pages/settings   personnel : réglages en vigueur, avec leur description
 *   PUT /api/v1/public-pages/settings   administrateur : {clé: valeur, …} (« on »/« off » ou vrai/faux
 *       pour un interrupteur, nombre sinon) ; chaque changement est noté au journal de modération
 *       (public_pages_setting, avec le compte) et au journal du hub (sans compte).
 *   GET /api/v1/public-pages/operator   personnel : {name, default_fr, default_en}, exploitant
 *       nommé par le badge des coûts de /bilan (name vide : défaut, « l'administrateur »)
 *   PUT /api/v1/public-pages/operator   administrateur : {name} (règles du nom du hub, nom_hub.h ;
 *       vide : défaut) ; noté au journal de modération (public_pages_operator, avec le compte) et
 *       au journal du hub (sans compte)
 *   GET /api/v1/public-pages/receivers  personnel : {receivers: [...], history: [...]}
 *   PUT /api/v1/public-pages/receivers  administrateur : {receivers: [{brand, model, compat,
 *       note_fr?, note_en?}]} remplace la liste ; l'historique public est complété sans nom de
 *       personne (publiques_recepteurs.c) ; le changement est noté au journal de modération
 *       (public_pages_receivers, avec le compte).
 *   GET    /api/v1/public-pages/reports               personnel : {reports: [{year, report}]}, bilans publiés
 *   POST   /api/v1/public-pages/reports/{year}/draft  administrateur : cumul mis à jour, puis relevé de
 *       l'année dans la base (proposition, rien n'est publié) : {report}
 *   PUT    /api/v1/public-pages/reports/{year}        administrateur : bilan relu (forme de
 *       publiques_bilan.h), publié sur /bilan ; noté au journal de modération (public_pages_report)
 *   DELETE /api/v1/public-pages/reports/{year}        administrateur : bilan retiré de /bilan (journal)
 *
 * Réglages : table settings, clé « pages_publiques » ({clé: valeur}), sans migration. Relus au plus
 * tard 30 s après un changement fait hors du hub ; tout de suite après un PUT.
 *
 * Aucune donnée personnelle : l'adresse du visiteur ne sert qu'à la limite de visites (publiques.c,
 * jamais écrite) ; les données d'une page ne portent ni compte, ni adresse, ni position exacte.
 *
 * Politique de sécurité : celle des pages Vigie (MH_CSP_VIGIE), toujours BLOQUANTE sur ces pages
 * (elles n'ont aucun script), comme la page /points-de-montage.
 */
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "conservation_db.h"
#include "csp.h"
#include "db.h"
#include "garde.h"
#include "json.h"
#include "log.h"
#include "nom_hub.h"
#include "outils_routes.h"
#include "publiques.h"
#include "publiques_bilan.h"
#include "publiques_recepteurs.h"
#include "publiques_rover.h"
#include "routes.h"
#include "routes_publiques.h"
#include "sql_rust.h"

#include "mh_common.h"

void mh_h_c_seul_publiques(mh_ctx *c);
void mh_h_c_seul_publiques_reglages_lire(mh_ctx *c);
void mh_h_c_seul_publiques_reglages_regler(mh_ctx *c);
void mh_h_c_seul_publiques_exploitant_lire(mh_ctx *c);
void mh_h_c_seul_publiques_exploitant_regler(mh_ctx *c);
void mh_h_c_seul_publiques_recepteurs_lire(mh_ctx *c);
void mh_h_c_seul_publiques_recepteurs_regler(mh_ctx *c);
void mh_h_c_seul_publiques_bilans_lire(mh_ctx *c);
void mh_h_c_seul_publiques_bilan_brouillon(mh_ctx *c);
void mh_h_c_seul_publiques_bilan_publier(mh_ctx *c);
void mh_h_c_seul_publiques_bilan_retirer(mh_ctx *c);
void mh_h_c_seul_rover_manifeste(mh_ctx *c);
void mh_h_c_seul_rover_icone(mh_ctx *c);

#define CLE MH_PUBLIQUES_CLE
#define RELIRE_MS INT64_C(30000)

/* Verrou des pages publiques : il garde g_pub (cache, limite de visites), les réglages en vigueur
 * et le nom du hub, et n'est JAMAIS tenu pendant une lecture de la base (réglages relus, données
 * d'une page) : une page lue en boucle ne bloque ni les autres pages ni l'API. */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static mh_pub *g_pub;          /* créé à la première visite, gardé jusqu'à l'arrêt */
static mh_pub_reglages g_reg; /* derniers réglages lus (verrou tenu) */
static int64_t g_lus_ms = -1;  /* date (horloge monotone) de la dernière lecture des réglages */
static uint64_t g_gen_reg;     /* +1 à chaque réglage posé par l'API : une relecture plus ancienne est jetée */
static bool g_relire;          /* donnée publiée changée (mh_publiques_oublier) : relire à la prochaine visite */
static bool g_relecture;       /* une relecture est en cours (un seul fil relit) */
static char *g_nom;            /* nom du hub lu avec les réglages (page « fonction éteinte ») */
static char *g_csp;            /* politique des pages, calculée une fois */
static char *g_csp_rover;      /* politique de /rover (scripts, manifeste, service worker du hub) */

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ réglages en base */

/* Lit les réglages gardés dans `r` (défauts d'abord, puis chaque clé reconnue et valide ; une
 * valeur illisible est ignorée, elle garde le défaut : éteint). 0, ou -1 si la base a refusé. */
int mh_publiques_reglages_lire(mh_db *db, mh_pub_reglages *r)
{
	mh_pub_reglages_defaut(r);
	const char *v[1] = {CLE};
	PGresult *res = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(res)) {
		PQclear(res);
		return -1;
	}
	if (PQntuples(res) > 0 && !PQgetisnull(res, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(res, 0, 0), 0, nullptr);
		const char *k;
		json_t *x;
		if (json_is_object(j)) {
			json_object_foreach(j, k, x)
			{
				char nb[24];
				const char *s = nullptr;
				if (json_is_string(x))
					s = json_string_value(x);
				else if (json_is_true(x))
					s = "on";
				else if (json_is_false(x))
					s = "off";
				else if (json_is_integer(x) && json_integer_value(x) >= 0 && json_integer_value(x) < 1000000) {
					snprintf(nb, sizeof nb, "%" PRId64, (int64_t)json_integer_value(x));
					s = nb;
				}
				if (s != nullptr && !mh_pub_reglage_poser(r, k, s))
					mh_warn("pages publiques : réglage « %s » illisible, valeur par défaut gardée", k);
			}
		}
		json_decref(j);
	}
	PQclear(res);
	return 0;
}

/* Texte gardé sous la clé `cle` (chaîne JSON), nettoyé et revérifié comme le nom du hub
 * (nom_hub.h) ; alloué ; nul si absent, refusé ou si la base refuse. */
static char *texte_garde(mh_db *db, const char *cle)
{
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value FROM settings WHERE key = $1", 1, v, nullptr);
	char *out = nullptr;
	if (mh_db_ok(r) && PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), JSON_DECODE_ANY, nullptr);
		if (j && json_is_string(j) &&
		    mh_nom_hub_nettoyer(json_string_value(j), json_string_length(j), &out) != MH_NOM_OK)
			out = nullptr;
		json_decref(j);
	}
	PQclear(r);
	return out;
}

/* Exploitant par défaut, alloué : HUB_OPERATOR_NAME s'il est défini et accepté comme un nom écrit
 * dans le back-office (déploiements d'avant, où il nommait le responsable de l'ancienne page
 * /vie-privee) ; nul sinon (le gabarit écrit alors « l'administrateur »). Ne sert que tant
 * qu'aucun nom n'est enregistré par l'API (réglage « pages_publiques.exploitant ») ; vider le nom
 * par l'API y revient. */
static char *exploitant_defaut(const mh_config *cfg)
{
	char *out = nullptr;
	if (cfg->operator_name == nullptr ||
	    mh_nom_hub_nettoyer(cfg->operator_name, strlen(cfg->operator_name), &out) != MH_NOM_OK)
		return nullptr;
	return out;
}

/* Nom du hub (réglage « hub:name », D2), alloué ; nul si absent ou refusé (le gabarit écrit alors
 * le nom par défaut). */
static char *nom_hub(mh_db *db)
{
	return texte_garde(db, MH_NOM_HUB_CLE);
}

/* ------------------------------------------------------------------ données d'une page */

/* Ce que la source a lu pour une demande, libéré après le calcul de la page. */
typedef struct {
	mh_app *app;
	mh_db *db;
	char *nom, *exploitant;
	mh_publiques_lot lot;
} source_ctx;

static int source(void *ctx, const mh_pub_requete *q, mh_pub_donnees *d)
{
	source_ctx *s = ctx;
	s->db = mh_db_acquire(s->app->db, 2000);
	if (!s->db)
		return -1;
	s->nom = nom_hub(s->db);
	s->exploitant = texte_garde(s->db, MH_PUBLIQUES_EXPLOITANT_CLE);
	if (s->exploitant == nullptr)
		s->exploitant = exploitant_defaut(&s->app->cfg);
	d->nom_reseau = s->nom;
	d->exploitant = s->exploitant;
	d->maintenant_unix = (int64_t)time(nullptr);
	return mh_publiques_donnees(s->db, &s->app->cfg, q, d, &s->lot);
}

static void source_fin(source_ctx *s)
{
	mh_publiques_lot_liberer(&s->lot);
	free(s->nom);
	free(s->exploitant);
	if (s->db)
		mh_db_release(s->app->db, s->db);
}

/* ------------------------------------------------------------------ pages */

/* Crée g_pub et la politique à la première visite (verrou tenu). Faux si la mémoire manque. */
static bool pret(void)
{
	if (g_pub == nullptr)
		g_pub = mh_pub_creer();
	if (g_csp == nullptr)
		g_csp = mh_csp_pour(MH_CSP_VIGIE, "", 0, nullptr, 0);
	if (g_csp_rover == nullptr)
		g_csp_rover = mh_csp_pour(MH_CSP_VIGIE_ROVER, "", 0, nullptr, 0);
	return g_pub != nullptr && g_csp != nullptr && g_csp_rover != nullptr;
}

/* Réglages et nom du hub relus si leur lecture date de plus de RELIRE_MS, la base lue SANS le
 * verrou ; un seul fil relit, les autres servent avec les réglages en vigueur. Une relecture
 * commencée avant un réglage posé par l'API est jetée (g_gen_reg). */
static void reglages_a_jour(mh_app *app, int64_t ms)
{
	pthread_mutex_lock(&g_mu);
	bool frais = !g_relire && g_lus_ms >= 0 && ms - g_lus_ms < RELIRE_MS && ms >= g_lus_ms;
	if (frais || g_relecture) {
		pthread_mutex_unlock(&g_mu);
		return;
	}
	g_relecture = true;
	uint64_t gen = g_gen_reg;
	pthread_mutex_unlock(&g_mu);

	mh_pub_reglages r;
	char *nom = nullptr;
	int rc = -1;
	mh_db *db = mh_db_acquire(app->db, 2000);
	if (db) {
		rc = mh_publiques_reglages_lire(db, &r);
		if (rc == 0)
			nom = nom_hub(db);
		mh_db_release(app->db, db);
	}

	pthread_mutex_lock(&g_mu);
	g_relecture = false;
	if (rc == 0 && gen == g_gen_reg && g_pub != nullptr) {
		if (memcmp(&r, &g_reg, sizeof r) != 0 || g_lus_ms < 0)
			mh_pub_regler(g_pub, &r); /* cache vidé seulement si un réglage a changé */
		g_reg = r;
		g_lus_ms = ms;
		g_relire = false;
		free(g_nom);
		g_nom = nom;
		nom = nullptr;
	}
	pthread_mutex_unlock(&g_mu);
	free(nom);
}

/* 404 avec la page « fonction éteinte » de `page` (réglages et nom copiés sous le verrou). */
static void eteinte(mh_ctx *c, mh_pub_page page, mh_pub_langue l, const mh_pub_reglages *r, const char *nom,
		    const char *csp, bool sans_operateurs)
{
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	if (mh_pub_rendre_eteinte_pour(page, l, r, nom, sans_operateurs, &b) != 0 || b.data == nullptr) {
		mh_buf_free(&b);
		c->resp.status = 404;
		return;
	}
	mh_resp_text(c, 404, "text/html; charset=utf-8", b.data, b.len);
	mh_buf_free(&b);
	mh_resp_header(&c->resp, "cache-control", "no-store");
	mh_resp_header(&c->resp, "content-language", l == MH_PUB_EN ? "en" : "fr");
	mh_resp_header(&c->resp, "vary", "Accept-Language");
	mh_resp_header(&c->resp, "content-security-policy", csp);
}

/* La visite vient-elle par le frontal public, qui ne sert jamais l'administration ? Sa connexion vient de
 * l'adresse surveillée (HUB_FRONTAL_CHECK), qui est un mandataire de confiance et annonce le visiteur.
 * Réglage absent ou donné par un nom : non, le lien reste. */
static bool du_frontal(const mh_ctx *c)
{
	const char *v = getenv("HUB_FRONTAL_CHECK");
	const char *deux = v != nullptr ? strrchr(v, ':') : nullptr;
	if (deux == nullptr || mh_header_str(c, "x-forwarded-for") == nullptr)
		return false;
	const char *a = v;
	size_t n = (size_t)(deux - v);
	while (n > 0 && *a == ' ') {
		a++;
		n--;
	}
	if (n >= 2 && a[0] == '[' && a[n - 1] == ']') {
		a++;
		n -= 2;
	}
	unsigned char frontal[16], pair[16];
	size_t nf = 0, np = c->peer_len;
	if (!mh_ip_parse(a, n, frontal, &nf) || np > sizeof pair)
		return false;
	mh_ip_canonical(frontal, &nf);
	memcpy(pair, c->peer_bin, np);
	mh_ip_canonical(pair, &np);
	return np == nf && memcmp(pair, frontal, np) == 0 &&
	       mh_netlist_contains(&c->app->cfg.trusted_proxies, pair, np);
}

/* Sert une page publique : la page allumée, sinon 404 avec la page « fonction éteinte » (jamais
 * l'ancienne page). */
static void servir(mh_ctx *c)
{
	const mh_slice *al = mh_header_str(c, "accept-language");
	unsigned char ip[16];
	size_t nip = 0;
	mh_client_ip(c->peer_bin, c->peer_len, c->req, &c->app->cfg.trusted_proxies, ip, &nip);
	bool sans_operateurs = du_frontal(c);
	int64_t ms = mono_ms();
	const char *qs = c->req->query.p;
	size_t nq = qs ? c->req->query.n : 0;

	pthread_mutex_lock(&g_mu);
	bool ok = pret();
	pthread_mutex_unlock(&g_mu);
	if (!ok) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "pages publiques : mémoire", 0);
		return;
	}
	reglages_a_jour(c->app, ms); /* base lue sans le verrou */

	pthread_mutex_lock(&g_mu);
	mh_pub_reponse r;
	mh_pub_calcul k = {0};
	if (g_lus_ms < 0) {
		/* réglages jamais lus (base injoignable) : tout est éteint */
		mh_pub_requete q;
		r = (mh_pub_reponse){.statut = 404};
		if (mh_pub_route(c->req->path.p, c->req->path.n, qs, nq, al ? al->p : nullptr, al ? al->n : 0, &q))
			r = (mh_pub_reponse){.statut = 404, .eteinte = true, .page = q.page, .langue = q.langue};
	} else {
		mh_pub_preparer_pour(g_pub, c->req->path.p, c->req->path.n, qs, nq, al ? al->p : nullptr, al ? al->n : 0, ip, nip,
				     ms, sans_operateurs, &r, &k);
	}
	/* calculées une fois, jamais libérées avant l'arrêt ; /rover a ses scripts, la page « fonction
	 * éteinte » n'en a aucun */
	const char *csp = r.page == MH_PUB_ROVER ? g_csp_rover : g_csp;
	if (!k.calculer) {
		switch (r.statut) {
		case 200: {
			mh_resp_text(c, 200, r.type, r.corps, r.n); /* copié avant de rendre le verrou */
			char cc[48];
			snprintf(cc, sizeof cc, "public, max-age=%u", r.max_age_s);
			mh_resp_header(&c->resp, "cache-control", cc);
			mh_resp_header(&c->resp, "content-language", r.langue == MH_PUB_EN ? "en" : "fr");
			mh_resp_header(&c->resp, "vary", "Accept-Language");
			if (strncmp(r.type, "text/html", 9) == 0)
				mh_resp_header(&c->resp, "content-security-policy", csp);
			pthread_mutex_unlock(&g_mu);
			return;
		}
		case 429: {
			mh_resp_text(c, 429, r.type, r.corps, r.n);
			pthread_mutex_unlock(&g_mu);
			char ra[16];
			snprintf(ra, sizeof ra, "%u", r.reessayer_s);
			mh_resp_header(&c->resp, "retry-after", ra);
			mh_resp_header(&c->resp, "cache-control", "no-store");
			return;
		}
		default:
			break;
		}
		mh_pub_reglages reg = g_reg;
		char *nom = g_nom != nullptr ? strdup(g_nom) : nullptr;
		pthread_mutex_unlock(&g_mu);
		/* page éteinte : la page « fonction éteinte » (le GeoJSON : 404 sans corps) ; adresse
		 * inconnue : 404 sans corps */
		if (r.eteinte && !(r.page == MH_PUB_COUVERTURE && c->req->path.n > 11 &&
				   memcmp(c->req->path.p + c->req->path.n - 8, ".geojson", 8) == 0))
			eteinte(c, r.page, r.langue, &reg, nom, g_csp, sans_operateurs);
		else
			c->resp.status = 404;
		free(nom);
		return;
	}
	pthread_mutex_unlock(&g_mu);

	/* Page à calculer : base lue et page écrite sans le verrou. */
	source_ctx s = {.app = c->app};
	mh_buf page;
	mh_buf_init(&page, MH_PUB_PAGE_MAX);
	int rc = mh_pub_calculer(&k, source, &s, &page);
	source_fin(&s);
	if (rc == 0 && page.data != nullptr) {
		pthread_mutex_lock(&g_mu);
		mh_pub_garder(g_pub, &k, page.data, page.len);
		pthread_mutex_unlock(&g_mu);
		mh_resp_text(c, 200, r.type, page.data, page.len);
		char cc[48];
		snprintf(cc, sizeof cc, "public, max-age=%u", r.max_age_s);
		mh_resp_header(&c->resp, "cache-control", cc);
		mh_resp_header(&c->resp, "content-language", r.langue == MH_PUB_EN ? "en" : "fr");
		mh_resp_header(&c->resp, "vary", "Accept-Language");
		if (strncmp(r.type, "text/html", 9) == 0)
			mh_resp_header(&c->resp, "content-security-policy", csp);
	} else if (rc == 1) {
		c->resp.status = 404; /* rien à montrer (année sans bilan) : comme une adresse inconnue */
	} else {
		mh_resp_text(c, 503, "text/plain; charset=utf-8", "Page indisponible pour l’instant : réessayez plus tard.\n",
			     strlen("Page indisponible pour l’instant : réessayez plus tard.\n"));
		mh_resp_header(&c->resp, "retry-after", "5");
		mh_resp_header(&c->resp, "cache-control", "no-store");
	}
	mh_buf_free(&page);
}

/* GET /etat, /couverture, /couverture.geojson, /recepteurs, /bilan, et /aide, /vie-privee (par
 * leurs routes d'avant) : la page Vigie allumée, sinon 404 « fonction éteinte ». */
void mh_h_c_seul_publiques(mh_ctx *c)
{
	servir(c);
}

void mh_publiques_aide(mh_ctx *c)
{
	servir(c);
}

void mh_publiques_vie_privee(mh_ctx *c)
{
	servir(c);
}

/* GET /rover : application web des rovers (page Vigie) si elle est allumée, sinon 404 avec la page
 * « fonction éteinte » propre à /rover. L'ancien écran (c/rtkc-hub/static/rover.html)
 * n'est plus servi. */
void mh_publiques_rover(mh_ctx *c)
{
	servir(c);
}

bool mh_publiques_rover_allumee(mh_app *app, char **nom)
{
	if (nom != nullptr)
		*nom = nullptr;
	pthread_mutex_lock(&g_mu);
	bool ok = pret();
	pthread_mutex_unlock(&g_mu);
	if (!ok)
		return false;
	reglages_a_jour(app, mono_ms()); /* base lue sans le verrou */
	pthread_mutex_lock(&g_mu);
	ok = g_lus_ms >= 0 && g_reg.v[MH_PUB_R_ROVER] != 0;
	if (ok && nom != nullptr && g_nom != nullptr)
		*nom = strdup(g_nom);
	pthread_mutex_unlock(&g_mu);
	return ok;
}

/* GET /rover-vigie.webmanifest : manifeste de l'application installable, au nom du hub ; 404 si
 * /rover est éteinte. */
void mh_h_c_seul_rover_manifeste(mh_ctx *c)
{
	char *nom = nullptr;
	if (!mh_publiques_rover_allumee(c->app, &nom)) {
		c->resp.status = 404;
		return;
	}
	const mh_slice *al = mh_header_str(c, "accept-language");
	mh_pub_requete q;
	if (!mh_pub_route("/rover", 6, c->req->query.p, c->req->query.p ? c->req->query.n : 0, al ? al->p : nullptr,
			  al ? al->n : 0, &q))
		q.langue = MH_PUB_FR;
	mh_buf b;
	mh_buf_init(&b, 64 * 1024);
	mh_pub_rover_manifeste(&b, q.langue, nom);
	free(nom);
	if (mh_buf_failed(&b) || b.data == nullptr) {
		mh_buf_free(&b);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		return;
	}
	mh_resp_text(c, 200, "application/manifest+json", b.data, b.len);
	mh_resp_header(&c->resp, "cache-control", "no-cache");
	mh_resp_header(&c->resp, "vary", "Accept-Language");
	mh_buf_free(&b);
}

/* GET /rover-vigie-icone.svg : icône de l'application ; 404 si /rover est éteinte. */
void mh_h_c_seul_rover_icone(mh_ctx *c)
{
	if (!mh_publiques_rover_allumee(c->app, nullptr)) {
		c->resp.status = 404;
		return;
	}
	mh_resp_static(c, 200, "image/svg+xml", MH_PUB_ROVER_ICONE, strlen(MH_PUB_ROVER_ICONE));
	mh_resp_header(&c->resp, "cache-control", "public, max-age=86400");
}

/* À appeler quand une donnée publiée change (accord retiré, liste des récepteurs, bilan,
 * exploitant) : la prochaine visite recalcule la page. Verrou tenu un instant, jamais pendant une
 * lecture de la base. */
void mh_publiques_oublier(void)
{
	pthread_mutex_lock(&g_mu);
	if (g_pub != nullptr)
		mh_pub_vider_cache(g_pub);
	/* Réglages et nom du hub relus à la prochaine visite (page « fonction éteinte » comprise) ; une
	 * relecture déjà partie, qui a pu lire l'ancienne valeur, est jetée. */
	g_relire = true;
	g_gen_reg++;
	pthread_mutex_unlock(&g_mu);
}

/* ------------------------------------------------------------------ réglages : routes */

static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!(admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* {settings: [{key, switch, value, default, min, max, recommended, title_fr, title_en, reason_fr,
 * reason_en}], pages: [{key, path}]} */
static void repondre(mh_ctx *c, const mh_pub_reglages *r)
{
	size_t n;
	const mh_pub_reglage_desc *d = mh_pub_reglages_desc(&n);
	json_t *liste = json_array();
	for (size_t i = 0; liste && i < n; i++) {
		json_t *e = json_pack("{s:s, s:b, s:I, s:I, s:I, s:I, s:I, s:s, s:s, s:s, s:s}", "key", d[i].cle, "switch",
				      d[i].interrupteur, "value", (json_int_t)r->v[i], "default", (json_int_t)d[i].defaut,
				      "min", (json_int_t)d[i].min, "max", (json_int_t)d[i].max, "recommended",
				      (json_int_t)d[i].recommande, "title_fr", d[i].titre_fr, "title_en", d[i].titre_en,
				      "reason_fr", d[i].raison_fr, "reason_en", d[i].raison_en);
		if (!e || json_array_append_new(liste, e) != 0) {
			json_decref(liste);
			liste = nullptr;
		}
	}
	json_t *doc = liste ? json_pack("{s:o}", "settings", liste) : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/public-pages/settings */
void mh_h_c_seul_publiques_reglages_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	mh_pub_reglages r;
	if (mh_publiques_reglages_lire(db, &r) != 0)
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	else
		repondre(c, &r);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

static bool journal_action(mh_db *db, const mh_user *u, const char *action, const char *cible, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, cible, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* PUT /api/v1/public-pages/settings : {clé: valeur, …}. Toute clé inconnue ou valeur hors bornes
 * refuse la demande entière (400), sans rien changer. */
void mh_h_c_seul_publiques_reglages_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	json_t *corps = nullptr;
	if (mh_body_value(c, &corps) != 0)
		goto out;
	if (!json_is_object(corps) || json_object_size(corps) == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "objet {clé: valeur} attendu", 0);
		goto out;
	}
	mh_pub_reglages avant, apres;
	if (mh_publiques_reglages_lire(db, &avant) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	apres = avant;
	const char *k;
	json_t *x;
	json_object_foreach(corps, k, x)
	{
		char nb[24];
		const char *s = nullptr;
		if (json_is_true(x))
			s = "on";
		else if (json_is_false(x))
			s = "off";
		else if (json_is_string(x))
			s = json_string_value(x);
		else if (json_is_integer(x) && json_integer_value(x) >= 0 && json_integer_value(x) < 1000000) {
			snprintf(nb, sizeof nb, "%" PRId64, (int64_t)json_integer_value(x));
			s = nb;
		}
		if (s == nullptr || !mh_pub_reglage_poser(&apres, k, s)) {
			char m[160];
			snprintf(m, sizeof m, "réglage « %.60s » inconnu ou valeur refusée", k);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
			goto out;
		}
	}
	/* Forme gardée : toutes les clés, interrupteurs en « on »/« off ». */
	size_t n;
	const mh_pub_reglage_desc *d = mh_pub_reglages_desc(&n);
	json_t *garde = json_object();
	for (size_t i = 0; garde && i < n; i++) {
		json_t *v = d[i].interrupteur ? json_string(apres.v[i] ? "on" : "off") : json_integer((json_int_t)apres.v[i]);
		if (!v || json_object_set_new(garde, d[i].cle, v) != 0) {
			json_decref(garde);
			garde = nullptr;
		}
	}
	char *texte = garde ? json_dumps(garde, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	json_decref(garde);
	if (!texte || mh_db_begin(db) != 0) {
		free(texte);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	const char *v[2] = {CLE, texte};
	static const unsigned ty[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db,
			    "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())"
			    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			    2, v, nullptr, ty);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(texte);
	for (size_t i = 0; ok && i < n; i++) {
		if (avant.v[i] == apres.v[i])
			continue;
		char det[200];
		if (d[i].interrupteur)
			snprintf(det, sizeof det, "{\"key\": \"%s\", \"from\": \"%s\", \"to\": \"%s\"}", d[i].cle,
				 avant.v[i] ? "on" : "off", apres.v[i] ? "on" : "off");
		else
			snprintf(det, sizeof det, "{\"key\": \"%s\", \"from\": %u, \"to\": %u}", d[i].cle, avant.v[i], apres.v[i]);
		ok = journal_action(db, &u, "public_pages_setting", d[i].cle, det);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	for (size_t i = 0; i < n; i++) {
		if (avant.v[i] == apres.v[i])
			continue;
		if (d[i].interrupteur)
			mh_info("pages publiques : %s %s dans le back-office", d[i].cle, apres.v[i] ? "allumée" : "éteinte");
		else
			mh_info("pages publiques : %s passe de %u à %u dans le back-office", d[i].cle, avant.v[i], apres.v[i]);
	}
	pthread_mutex_lock(&g_mu);
	g_gen_reg++; /* une relecture commencée avant ce réglage est jetée */
	if (g_pub != nullptr) {
		mh_pub_regler(g_pub, &apres); /* effet immédiat, cache vidé */
		g_reg = apres;
		g_lus_ms = mono_ms();
	}
	pthread_mutex_unlock(&g_mu);
	repondre(c, &apres);
out:
	json_decref(corps);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ exploitant */

/* {name, default_fr, default_en} : name vide tant que rien n'est enregistré ; les défauts sont
 * HUB_OPERATOR_NAME (jamais traduit) s'il est défini, sinon « l'administrateur ». */
static void repondre_exploitant(mh_ctx *c, const char *nom)
{
	char *env = exploitant_defaut(&c->app->cfg);
	json_t *doc = json_pack("{s:s, s:s, s:s}", "name", nom != nullptr ? nom : "", "default_fr",
				env != nullptr ? env : MH_PUB_EXPLOITANT_FR, "default_en",
				env != nullptr ? env : MH_PUB_EXPLOITANT_EN);
	free(env);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/public-pages/operator */
void mh_h_c_seul_publiques_exploitant_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	char *nom = texte_garde(db, MH_PUBLIQUES_EXPLOITANT_CLE);
	repondre_exploitant(c, nom);
	free(nom);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/public-pages/operator : {name}. Nom refusé : 400, rien ne change. */
void mh_h_c_seul_publiques_exploitant_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	mh_field f[1] = {{.name = "name", .type = MH_T_STR}};
	char *nom = nullptr, *avant = nullptr, *texte = nullptr;
	if (mh_body_deny(c, "PublicPagesOperator", f, 1) != 0)
		goto out;
	mh_nom_res res = mh_nom_hub_nettoyer(f[0].s, f[0].len, &nom);
	if (res == MH_NOM_MEMOIRE) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	if (res != MH_NOM_OK && res != MH_NOM_VIDE) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_nom_hub_raison(res), 0);
		goto out;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	avant = texte_garde(db, MH_PUBLIQUES_EXPLOITANT_CLE);
	PGresult *r;
	if (res == MH_NOM_VIDE) {
		const char *v[1] = {MH_PUBLIQUES_EXPLOITANT_CLE};
		r = mh_q(db, "DELETE FROM settings WHERE key = $1", 1, v, nullptr);
	} else {
		json_t *js = json_string(nom);
		texte = js ? json_dumps(js, JSON_ENCODE_ANY | JSON_COMPACT) : nullptr;
		json_decref(js);
		const char *v[2] = {MH_PUBLIQUES_EXPLOITANT_CLE, texte};
		static const unsigned ty[2] = {MH_OID_TEXT, MH_OID_JSONB};
		r = texte ? mh_qt(db,
				  "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())"
				  " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				  2, v, nullptr, ty)
			  : nullptr;
	}
	bool ok = r != nullptr && mh_db_ok(r);
	PQclear(r);
	json_t *det = ok ? json_pack("{s:s?, s:s?}", "from", avant, "to", nom) : nullptr;
	char *dets = det ? json_dumps(det, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	json_decref(det);
	ok = ok && dets != nullptr && journal_action(db, &u, "public_pages_operator", MH_PUBLIQUES_EXPLOITANT_CLE, dets);
	free(dets);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("pages publiques : exploitant %s dans le back-office", res == MH_NOM_VIDE ? "remis par défaut" : "changé");
	mh_publiques_oublier();
	repondre_exploitant(c, nom);
out:
	free(nom);
	free(avant);
	free(texte);
	mh_fields_free(f, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ liste des récepteurs */

/* Liste gardée (forme de publiques_recepteurs.h), ou une liste vide. `verrou` : ligne verrouillée
 * jusqu'à la fin de la transaction en cours. Nul en cas d'erreur de la base. */
static json_t *recepteurs_lire(mh_db *db, bool verrou)
{
	const char *v[1] = {MH_PUBR_CLE};
	PGresult *r = verrou ? mh_q(db, "SELECT value::text FROM settings WHERE key = $1 FOR UPDATE", 1, v, nullptr)
			     : mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return nullptr;
	}
	json_t *doc = PQntuples(r) == 1 ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
	PQclear(r);
	if (!json_is_object(doc) || !json_is_array(json_object_get(doc, "receivers")) ||
	    !json_is_array(json_object_get(doc, "history"))) {
		json_decref(doc);
		doc = json_pack("{s:[], s:[]}", "receivers", "history");
	}
	return doc;
}

/* GET /api/v1/public-pages/receivers */
void mh_h_c_seul_publiques_recepteurs_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	json_t *doc = recepteurs_lire(db, false);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/public-pages/receivers : {receivers: [...]}. Une ligne refusée refuse la demande
 * entière (400), sans rien changer. */
void mh_h_c_seul_publiques_recepteurs_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	json_t *corps = nullptr, *avant = nullptr, *apres = nullptr;
	if (mh_body_value(c, &corps) != 0)
		goto out;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	avant = recepteurs_lire(db, true);
	if (avant == nullptr) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_pubr_bilan bilan;
	char raison[256];
	if (mh_pubr_appliquer(avant, corps, (int64_t)time(nullptr), &apres, &bilan, raison, sizeof raison) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, raison, 0);
		goto out;
	}
	char *texte = json_dumps(apres, JSON_COMPACT);
	const char *v[2] = {MH_PUBR_CLE, texte};
	static const unsigned ty[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = texte ? mh_qt(db,
				    "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())"
				    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				    2, v, nullptr, ty)
			    : nullptr;
	bool ok = r != nullptr && mh_db_ok(r);
	PQclear(r);
	free(texte);
	char det[160];
	snprintf(det, sizeof det, "{\"added\": %zu, \"removed\": %zu, \"changed\": %zu, \"count\": %zu}", bilan.ajoutes,
		 bilan.retires, bilan.changes, json_array_size(json_object_get(apres, "receivers")));
	if (ok)
		ok = journal_action(db, &u, "public_pages_receivers", MH_PUBR_CLE, det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("pages publiques : liste des récepteurs changée dans le back-office (%zu ajoutés, %zu retirés, %zu changés)",
		bilan.ajoutes, bilan.retires, bilan.changes);
	mh_publiques_oublier();
	mh_resp_json(c, 200, apres);
	apres = nullptr;
out:
	json_decref(corps);
	json_decref(avant);
	json_decref(apres);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ bilans annuels */

/* Année du chemin (2000 à 9999), ou 0 et la réponse 400 déjà écrite. */
static int annee_chemin(mh_ctx *c)
{
	const char *s = mh_param(c, "year");
	int a = 0;
	for (size_t i = 0; s != nullptr && i < 5; i++) {
		if (s[i] == 0) {
			if (i == 4 && a >= 2000)
				return a;
			break;
		}
		if (s[i] < '0' || s[i] > '9')
			break;
		a = a * 10 + (s[i] - '0');
	}
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "année de 2000 à 9999 attendue", 0);
	return 0;
}

static void cle_bilan(char *cle, size_t n, int annee)
{
	snprintf(cle, n, MH_PUB_BILAN_CLE "%04d", annee);
}

/* GET /api/v1/public-pages/reports */
void mh_h_c_seul_publiques_bilans_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	PGresult *r = mh_q(db,
			   "SELECT substr(key, 23)::int, value::text FROM settings"
			   " WHERE key ~ '^pages_publiques[.]bilan[.][0-9]{4}$' ORDER BY 1 DESC LIMIT 100",
			   0, nullptr, nullptr);
	json_t *liste = mh_db_ok(r) ? json_array() : nullptr;
	for (int i = 0; liste != nullptr && i < PQntuples(r); i++) {
		json_t *doc = json_loads(PQgetvalue(r, i, 1), 0, nullptr);
		json_t *e = json_pack("{s:I, s:o}", "year", (json_int_t)strtol(PQgetvalue(r, i, 0), nullptr, 10), "report",
				      doc != nullptr ? doc : json_null());
		if (e == nullptr || json_array_append_new(liste, e) != 0) {
			json_decref(liste);
			liste = nullptr;
		}
	}
	PQclear(r);
	json_t *rep = liste != nullptr ? json_pack("{s:o}", "reports", liste) : nullptr;
	if (rep)
		mh_resp_json(c, 200, rep);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* Bilan en JSON (forme gardée) dans {report: …}, ou nul. */
static json_t *rendre_bilan(const mh_pub_bilan *b)
{
	mh_buf out;
	mh_buf_init(&out, MH_PUB_BILAN_JSON_MAX);
	json_t *doc = nullptr;
	if (mh_pub_bilan_ecrire_json(b, &out) == 0 && out.data != nullptr)
		doc = json_loadb(out.data, out.len, 0, nullptr);
	mh_buf_free(&out);
	return doc != nullptr ? json_pack("{s:o}", "report", doc) : nullptr;
}

/* POST /api/v1/public-pages/reports/{year}/draft : proposition, rien n'est publié. */
void mh_h_c_seul_publiques_bilan_brouillon(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	int annee = annee_chemin(c);
	if (annee != 0) {
		int64_t maintenant = (int64_t)time(nullptr);
		char err[200];
		mh_pub_bilan b;
		/* durée réellement gardée du trafic et des sondes (RETENTION_DAYS sous le plafond du
		 * back-office), comme la purge du relevé (watch_db.c) */
		mh_conservation cons;
		int32_t reglage;
		bool illisible;
		if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0 ||
		    cons.series < 1 ||
		    mh_pub_cumul_mettre_a_jour(db, maintenant, (int64_t)cons.series * 86400, err, sizeof err) != 0) {
			mh_warn("pages publiques : cumul du bilan refusé (%s)", err);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		} else if (mh_pub_bilan_relever(db, annee, maintenant, &b) != 0) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "année future ou relevé impossible", 0);
		} else {
			json_t *rep = rendre_bilan(&b);
			if (rep)
				mh_resp_json(c, 200, rep);
			else
				mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		}
	}
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/public-pages/reports/{year} : le bilan relu, publié tel quel. */
void mh_h_c_seul_publiques_bilan_publier(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	json_t *corps = nullptr;
	mh_pub_bilan_doc doc;
	mh_pub_bilan_doc_init(&doc);
	int annee = annee_chemin(c);
	if (annee == 0 || mh_body_value(c, &corps) != 0)
		goto out;
	char *texte = json_dumps(corps, JSON_COMPACT);
	char err[200] = "";
	int lu = texte != nullptr ? mh_pub_bilan_lire_json(texte, strlen(texte), &doc, err, sizeof err) : -1;
	free(texte);
	if (lu != 0 || doc.b.annee != annee) {
		char m[260];
		snprintf(m, sizeof m, "bilan refusé : %s", lu != 0 ? err : "l'année du bilan n'est pas celle de l'adresse");
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, m, 0);
		goto out;
	}
	/* forme gardée : celle qu'écrit le hub (clés triées), relue à l'identique */
	mh_buf out;
	mh_buf_init(&out, MH_PUB_BILAN_JSON_MAX);
	if (mh_pub_bilan_ecrire_json(&doc.b, &out) != 0 || out.data == nullptr || mh_db_begin(db) != 0) {
		mh_buf_free(&out);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	char cle[40], det[80];
	cle_bilan(cle, sizeof cle, annee);
	const char *v[2] = {cle, out.data};
	static const unsigned ty[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db,
			    "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())"
			    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			    2, v, nullptr, ty);
	bool ok = mh_db_ok(r);
	PQclear(r);
	snprintf(det, sizeof det, "{\"year\": %d, \"published\": true}", annee);
	ok = ok && journal_action(db, &u, "public_pages_report", cle, det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_buf_free(&out);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("pages publiques : bilan %d publié dans le back-office", annee);
	mh_publiques_oublier();
	json_t *rep = json_pack("{s:o}", "report", json_loadb(out.data, out.len, 0, nullptr));
	mh_buf_free(&out);
	if (rep)
		mh_resp_json(c, 200, rep);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	mh_pub_bilan_doc_free(&doc);
	json_decref(corps);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/public-pages/reports/{year} */
void mh_h_c_seul_publiques_bilan_retirer(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	int annee = annee_chemin(c);
	if (annee != 0) {
		char cle[40], det[80];
		cle_bilan(cle, sizeof cle, annee);
		const char *v[1] = {cle};
		bool ok = mh_db_begin(db) == 0;
		PGresult *r = ok ? mh_q(db, "DELETE FROM settings WHERE key = $1", 1, v, nullptr) : nullptr;
		ok = ok && mh_db_ok(r);
		bool trouve = ok && strcmp(PQcmdTuples(r), "1") == 0;
		PQclear(r);
		snprintf(det, sizeof det, "{\"year\": %d, \"published\": false}", annee);
		if (ok && trouve)
			ok = journal_action(db, &u, "public_pages_report", cle, det);
		if (!ok || mh_db_commit(db) != 0) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		} else if (!trouve) {
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		} else {
			mh_info("pages publiques : bilan %d retiré dans le back-office", annee);
			mh_publiques_oublier();
			mh_resp_json(c, 200, json_pack("{s:I, s:b}", "year", (json_int_t)annee, "published", false));
		}
	}
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
