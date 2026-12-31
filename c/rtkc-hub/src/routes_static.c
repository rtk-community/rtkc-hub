/*
 * Fichiers statiques et pages publiques (crates/hub/src/api/core.rs : index, rover_*, i18n,
 * charte, vendor_leaflet ; api/privacy.rs : page).
 *
 * Le Rust embarque ces fichiers dans le programme (include_str!, include_bytes!) ; le C les lit
 * une fois au démarrage (C23 sans #embed : docs/hub-c/regles-c.md), depuis MH_STATIC_DIR (copie
 * de crates/hub/static) et MH_CHARTE_CSS (crates/charte/charte.css). Un fichier absent ou
 * illisible empêche le démarrage : le contenu servi est fixé pour toute la vie du programme,
 * comme dans le Rust.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pages_rust.h"
#include "routes.h"
#include "routes_publiques.h"
#include "csp.h"
#include "log.h"
#include "routes_bases.h"
#include "statics.h"
#include "bases_lieux.h"
#include "statics_carte.h"
#include "text.h"

#include "mh_common.h"

/* Fichier servi : chemin sous MH_STATIC_DIR (nullptr : MH_CHARTE_CSS). */
typedef struct {
	const char *rel;
	char *data;
	size_t len;
} static_file;

enum {
	F_INDEX,
	F_ROVER_APP,
	F_ROVER_LINKS,
	F_ROVER_MANIFEST,
	F_ROVER_ICON,
	F_ROVER_SW,
	F_I18N_EN,
	F_I18N_ES,
	F_I18N_DE,
	F_I18N_IT,
	F_CHARTE,
	F_LEAFLET_JS,
	F_LEAFLET_CSS,
	F_LEAFLET_LICENSE,
	F_LAYERS,
	F_LAYERS_2X,
	F_MARKER,
	F_MARKER_2X,
	F_MARKER_SHADOW,
	F_N
};

static static_file files[F_N] = {
	[F_INDEX] = {"index.html", nullptr, 0},
	[F_ROVER_APP] = {"rover-app.js", nullptr, 0},
	[F_ROVER_LINKS] = {"rover-links.js", nullptr, 0},
	[F_ROVER_MANIFEST] = {"rover.webmanifest", nullptr, 0},
	[F_ROVER_ICON] = {"rover-icon.svg", nullptr, 0},
	[F_ROVER_SW] = {"rover-sw.js", nullptr, 0},
	[F_I18N_EN] = {"i18n/en.json", nullptr, 0},
	[F_I18N_ES] = {"i18n/es.json", nullptr, 0},
	[F_I18N_DE] = {"i18n/de.json", nullptr, 0},
	[F_I18N_IT] = {"i18n/it.json", nullptr, 0},
	[F_CHARTE] = {nullptr, nullptr, 0},
	[F_LEAFLET_JS] = {"vendor/leaflet/leaflet.js", nullptr, 0},
	[F_LEAFLET_CSS] = {"vendor/leaflet/leaflet.css", nullptr, 0},
	[F_LEAFLET_LICENSE] = {"vendor/leaflet/LICENSE", nullptr, 0},
	[F_LAYERS] = {"vendor/leaflet/images/layers.png", nullptr, 0},
	[F_LAYERS_2X] = {"vendor/leaflet/images/layers-2x.png", nullptr, 0},
	[F_MARKER] = {"vendor/leaflet/images/marker-icon.png", nullptr, 0},
	[F_MARKER_2X] = {"vendor/leaflet/images/marker-icon-2x.png", nullptr, 0},
	[F_MARKER_SHADOW] = {"vendor/leaflet/images/marker-shadow.png", nullptr, 0},
};

/* Police des titres de la charte (crates/charte/polices, à côté de MH_CHARTE_CSS) et sa licence,
 * hub C SEULEMENT : le hub Rust n'a pas la route /polices/ et répond 404 ; la page garde alors la
 * police du système (font-display: swap). */
static const struct {
	const char *name, *mime;
} POLICES[] = {{"BricolageGrotesque-variable.ttf", "font/ttf"},
	       {"OFL-BricolageGrotesque.txt", "text/plain; charset=utf-8"}};
#define N_POLICES (sizeof POLICES / sizeof POLICES[0])
static static_file polices[N_POLICES];

/* Politiques des pages lues au démarrage (csp.h) : calculées une fois sur le contenu servi. */
static char *csp_index, *csp_service;

#define STATIC_MAX ((size_t)16 * 1024 * 1024)

static int read_file(const char *path, char **data, size_t *len, char *err, size_t el)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, el, "%s : %s", path, strerror(errno));
		return -1;
	}
	mh_buf b;
	mh_buf_init(&b, STATIC_MAX);
	char tmp[65536];
	size_t n;
	while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&b, tmp, n);
	bool bad = ferror(f) != 0;
	fclose(f);
	if (bad || mh_buf_failed(&b)) {
		mh_buf_free(&b);
		snprintf(err, el, "%s : lecture impossible (ou plus de %zu octets)", path, STATIC_MAX);
		return -1;
	}
	if (b.data) {
		*data = mh_buf_steal(&b, len);
	} else {
		*data = calloc(1, 1);
		*len = 0;
	}
	mh_buf_free(&b);
	if (!*data) {
		snprintf(err, el, "%s : mémoire", path);
		return -1;
	}
	return 0;
}

/* Liens d'aide du back-office (propre au C) : index.html, partagé avec le hub Rust, mène au manuel
 * par « /aide » et « /aide#ancre ». Dans le hub C, /aide est la page publique Vigie (éteinte par
 * défaut) ; le manuel des opérateurs est à /manuel, avec les mêmes ancres. Chaque « href="/aide" »
 * et « href="/aide# » devient « href="/manuel" » et « href="/manuel# » au chargement, avant le calcul
 * de la politique de sécurité de la page ; rien d'autre ne change (le texte « Aide (/aide) » des
 * politiques reste). Rend le nombre de liens changés, ou -1 (mémoire). À retirer quand index.html ne
 * sera plus servi que par le hub C : on y écrira alors /manuel directement. */
static long liens_manuel(char **data, size_t *len)
{
	static const char avant[] = "href=\"/aide";
	static const char apres[] = "href=\"/manuel";
	const size_t na = sizeof avant - 1;
	mh_buf b;
	mh_buf_init(&b, STATIC_MAX + STATIC_MAX / 8);
	long n = 0;
	size_t i = 0;
	while (i < *len) {
		/* memmem n'est pas dans POSIX.1-2008 : recherche simple. */
		size_t j = i;
		while (j + na <= *len && memcmp(*data + j, avant, na) != 0)
			j++;
		bool trouve = j + na <= *len;
		if (!trouve)
			j = *len;
		mh_buf_put(&b, *data + i, j - i);
		if (!trouve)
			break;
		char suite = j + na < *len ? (*data)[j + na] : 0;
		if (suite == '"' || suite == '#') {
			mh_buf_puts(&b, apres);
			n++;
		} else {
			mh_buf_put(&b, avant, na);
		}
		i = j + na;
	}
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return -1;
	}
	size_t nl = 0;
	char *neuf = b.data ? mh_buf_steal(&b, &nl) : calloc(1, 1);
	mh_buf_free(&b);
	if (!neuf)
		return -1;
	free(*data);
	*data = neuf;
	*len = nl;
	return n;
}

int mh_statics_load(const mh_config *cfg, char *err, size_t el)
{
	for (size_t i = 0; i < F_N; i++) {
		char path[4096];
		int w = files[i].rel ? snprintf(path, sizeof path, "%s/%s", cfg->static_dir, files[i].rel)
				     : snprintf(path, sizeof path, "%s", cfg->charte_css);
		if (w < 0 || (size_t)w >= sizeof path) {
			snprintf(err, el, "chemin de fichier statique trop long");
			mh_statics_free();
			return -1;
		}
		if (read_file(path, &files[i].data, &files[i].len, err, el) != 0) {
			mh_statics_free();
			return -1;
		}
	}
	long liens = liens_manuel(&files[F_INDEX].data, &files[F_INDEX].len);
	if (liens < 0) {
		snprintf(err, el, "index.html : mémoire");
		mh_statics_free();
		return -1;
	}
	mh_info("index.html : %ld lien(s) d'aide menés au manuel (/manuel)", liens);
	/* Dossier de MH_CHARTE_CSS, puis polices/<nom>. */
	const char *barre = strrchr(cfg->charte_css, '/');
	int dl = barre ? (int)(barre - cfg->charte_css) : 1;
	for (size_t i = 0; i < N_POLICES; i++) {
		char path[4096];
		int w = snprintf(path, sizeof path, "%.*s/polices/%s", dl, barre ? cfg->charte_css : ".",
				 POLICES[i].name);
		if (w < 0 || (size_t)w >= sizeof path) {
			snprintf(err, el, "chemin de police trop long");
			mh_statics_free();
			return -1;
		}
		if (read_file(path, &polices[i].data, &polices[i].len, err, el) != 0) {
			mh_statics_free();
			return -1;
		}
	}
	static const struct {
		size_t f;
		mh_csp_profil profil;
		char **politique;
	} pages[] = {{F_INDEX, MH_CSP_BACKOFFICE, &csp_index}, {F_ROVER_SW, MH_CSP_SERVICE, &csp_service}};
	for (size_t i = 0; i < sizeof pages / sizeof pages[0]; i++) {
		char avis[256];
		bool page = pages[i].profil != MH_CSP_SERVICE;
		*pages[i].politique = mh_csp_pour(pages[i].profil, page ? files[pages[i].f].data : "",
						  page ? files[pages[i].f].len : 0, avis, sizeof avis);
		if (!*pages[i].politique) {
			snprintf(err, el, "politique de sécurité de contenu : mémoire");
			mh_statics_free();
			return -1;
		}
		if (avis[0])
			mh_warn("%s : %s", files[pages[i].f].rel, avis);
	}
	/* Carte de couverture VBS (ECharts, fonds de carte) : hub C seulement, voir statics_carte.h. */
	if (mh_carte_load(cfg->static_dir, err, el) != 0) {
		mh_statics_free();
		return -1;
	}
	return 0;
}

void mh_statics_free(void)
{
	mh_carte_free();
	mh_lieux_vider(); /* pays et régions déduits des fonds (bases_lieux.h) */
	free(csp_index);
	free(csp_service);
	csp_index = csp_service = nullptr;
	for (size_t i = 0; i < F_N; i++) {
		free(files[i].data);
		files[i].data = nullptr;
		files[i].len = 0;
	}
	for (size_t i = 0; i < N_POLICES; i++) {
		free(polices[i].data);
		polices[i].data = nullptr;
		polices[i].len = 0;
	}
}

/* (en-têtes, corps).into_response() : content-type et cache-control donnés, corps tel quel. */
static void serve(mh_ctx *c, size_t f, const char *mime, const char *cache)
{
	if (!files[f].data) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "fichier statique non chargé", 0);
		return;
	}
	/* Fichier lu au démarrage, gardé jusqu'à l'arrêt : prêté, sans copie (P-02). */
	mh_resp_static(c, 200, mime, files[f].data, files[f].len);
	if (cache)
		mh_resp_header(&c->resp, "cache-control", cache);
}

/* GET / : l'interface Vigie (décision du 17/12/2026, recette de l'interface ; ÉCART VOULU avec le
 * Rust, qui sert l'ancien back-office index.html). Renvoi vers /vigie/accueil.html, qui mène à la
 * page de connexion Vigie sans session ; l'ancre d'une ancienne adresse (« /#/bases ») est gardée
 * par le navigateur et la coquille Vigie ouvre la page correspondante. index.html reste lu au
 * démarrage (sa politique de sécurité est calculée comme avant) mais n'est plus servi. */
void mh_h_core_index(mh_ctx *c)
{
	c->resp.status = 302;
	mh_resp_header(&c->resp, "location", "/vigie/accueil.html");
	mh_resp_header(&c->resp, "cache-control", "no-store");
}

/* GET /source (propre au hub C) : code source de la version servie (AGPL-3.0, article 13), sans
 * compte. Les pages Vigie et les pages publiques y mènent toutes : l'adresse (HUB_SOURCE_URL,
 * contrôlée au démarrage) ne se règle qu'à un endroit et ne coûte aucune lecture aux pages. */
void mh_h_c_seul_code_source(mh_ctx *c)
{
	c->resp.status = 302;
	mh_resp_header(&c->resp, "location", c->app->cfg.source_url);
	mh_resp_header(&c->resp, "cache-control", "no-store");
}

/* GET /charte.css */
void mh_h_core_charte(mh_ctx *c)
{
	serve(c, F_CHARTE, "text/css; charset=utf-8", "no-cache");
}

/* GET /i18n/{name} : « en.json » comme le Rust ; « es.json », « de.json », « it.json » (écran de
 * connexion seulement, à faire relire : docs/hub-c/langues-a-relire.md) PROPRES AU HUB C : le hub
 * Rust répond 404 et l'interface reste alors en anglais. Tout autre nom : 404 sans corps. */
void mh_h_core_i18n(mh_ctx *c)
{
	static const struct {
		const char *nom;
		size_t f;
	} DICOS[] = {{"en.json", F_I18N_EN}, {"es.json", F_I18N_ES}, {"de.json", F_I18N_DE}, {"it.json", F_I18N_IT}};
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	if (!name)
		return;
	for (size_t i = 0; i < sizeof DICOS / sizeof DICOS[0]; i++)
		if (n == 7 && !memcmp(name, DICOS[i].nom, 7)) {
			serve(c, DICOS[i].f, "application/json; charset=utf-8", "no-cache");
			return;
		}
	c->resp.status = 404;
}

/* GET /rover (core::rover_page) : DIFFÉRENCE VOULUE avec le hub Rust. Le hub C sert la page Vigie
 * des pages publiques (routes_publiques.c, publiques_rover.c) quand l'administrateur l'a allumée
 * (pages_publiques.rover), sinon 404 avec la page « fonction éteinte » ; l'ancien écran
 * (crates/hub/static/rover.html) n'est plus lu. Les fichiers de l'ancien écran (rover-app.js…)
 * restent servis comme par le Rust. */
void mh_h_core_rover_page(mh_ctx *c)
{
	mh_publiques_rover(c);
}

void mh_h_core_rover_app(mh_ctx *c)
{
	serve(c, F_ROVER_APP, "text/javascript; charset=utf-8", "no-cache");
}

void mh_h_core_rover_links(mh_ctx *c)
{
	serve(c, F_ROVER_LINKS, "text/javascript; charset=utf-8", "no-cache");
}

void mh_h_core_rover_manifest(mh_ctx *c)
{
	serve(c, F_ROVER_MANIFEST, "application/manifest+json", "no-cache");
}

void mh_h_core_rover_icon(mh_ctx *c)
{
	serve(c, F_ROVER_ICON, "image/svg+xml", "no-cache");
}

void mh_h_core_rover_sw(mh_ctx *c)
{
	serve(c, F_ROVER_SW, "text/javascript; charset=utf-8", "no-cache");
	/* La politique d'un service worker est celle de la réponse qui porte son script. */
	mh_csp_page_entete(c, csp_service);
}

/* GET /vendor/leaflet/{*name} : Leaflet embarqué, gardé une semaine par le navigateur */
void mh_h_core_vendor_leaflet(mh_ctx *c)
{
	static const struct {
		const char *name;
		size_t f;
		const char *mime;
	} map[] = {
		{"leaflet.js", F_LEAFLET_JS, "text/javascript; charset=utf-8"},
		{"leaflet.css", F_LEAFLET_CSS, "text/css; charset=utf-8"},
		{"LICENSE", F_LEAFLET_LICENSE, "text/plain; charset=utf-8"},
		{"images/layers.png", F_LAYERS, "image/png"},
		{"images/layers-2x.png", F_LAYERS_2X, "image/png"},
		{"images/marker-icon.png", F_MARKER, "image/png"},
		{"images/marker-icon-2x.png", F_MARKER_2X, "image/png"},
		{"images/marker-shadow.png", F_MARKER_SHADOW, "image/png"},
	};
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	if (!name)
		return;
	for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
		if (strlen(map[i].name) == n && !memcmp(map[i].name, name, n)) {
			serve(c, map[i].f, map[i].mime, "public, max-age=604800");
			return;
		}
	c->resp.status = 404;
}

/* GET /vendor/echarts/{*name} et GET /geo/{*name} : carte de couverture VBS, hub C SEULEMENT
 * (différence voulue : le hub Rust n'a pas ces routes et répond 404 ; la page garde alors
 * l'ancienne carte). Nom cherché tel quel dans la liste chargée au démarrage : « .. », chemin
 * absolu, nom inconnu → 404 sans corps, comme vendor_leaflet. Gardés une semaine (l'adresse porte
 * la version, ?v=). */
static void carte(mh_ctx *c, mh_carte_groupe g)
{
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	if (!name)
		return;
	const mh_carte_file *f = mh_carte_find(g, name, n);
	if (!f) {
		c->resp.status = 404;
		return;
	}
	mh_resp_static(c, 200, f->mime, f->data, f->len);
	mh_resp_header(&c->resp, "cache-control", "public, max-age=604800");
}

void mh_h_c_seul_vendor_echarts(mh_ctx *c)
{
	carte(c, MH_CARTE_ECHARTS);
}

/* Politique du worker de MapLibre. Un worker prend la politique de sécurité de la réponse qui le
 * sert, pas celle de la page : avec la politique par défaut des fichiers (default-src 'none'), il ne
 * pouvait lire aucune tuile vectorielle (/carte-fond/…, connect-src) et le fond restait vide. Ici :
 * lire sur le hub seulement (tuiles, polices), ses propres morceaux de script, images du hub
 * décodées en mémoire (data:, blob:), rien d'autre. */
#define CSP_WORKER_MAPLIBRE                                                                                   \
	"default-src 'none'; script-src 'self'; connect-src 'self'; img-src 'self' data: blob:; frame-ancestors " \
	"'none'; base-uri 'none'; form-action 'none'"

/* GET /vendor/maplibre/{*name} : MapLibre GL JS, fond de carte OpenFreeMap des cartes de Vigie
 * (fond_carte.h), hub C SEULEMENT. Même règle que vendor_echarts ; le worker a sa politique. */
void mh_h_c_seul_vendor_maplibre(mh_ctx *c)
{
	carte(c, MH_CARTE_MAPLIBRE);
	if (c->resp.status != 200)
		return;
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	static const char worker[] = "maplibre-gl-worker.mjs";
	if (name && n == sizeof worker - 1 && !memcmp(name, worker, n))
		mh_csp_page_entete(c, CSP_WORKER_MAPLIBRE);
}

void mh_h_c_seul_geo(mh_ctx *c)
{
	carte(c, MH_CARTE_GEO);
}

/* GET /vie-privee (privacy::page) : la page Vigie des utilisateurs si elle est allumée, sinon 404
 * avec la page « fonction éteinte » (routes_publiques.h). L'ancienne page (privacy.rs) n'est plus
 * servie (décision du 16/12/2026). */
void mh_h_privacy_page(mh_ctx *c)
{
	mh_publiques_vie_privee(c);
}

/* GET /polices/{*name} : police des titres de la charte et sa licence, hub C SEULEMENT (voir
 * POLICES). Nom cherché tel quel : « .. », chemin absolu, autre nom → 404 sans corps. Gardée un an
 * par le navigateur : le fichier ne change pas ; une nouvelle version prendra un autre nom. */
void mh_h_c_seul_polices(mh_ctx *c)
{
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	if (!name)
		return;
	for (size_t i = 0; i < N_POLICES; i++)
		if (strlen(POLICES[i].name) == n && !memcmp(POLICES[i].name, name, n) && polices[i].data) {
			mh_resp_static(c, 200, POLICES[i].mime, polices[i].data, polices[i].len);
			mh_resp_header(&c->resp, "cache-control", "public, max-age=31536000");
			return;
		}
	c->resp.status = 404;
}
