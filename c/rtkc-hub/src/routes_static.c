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
#include "csp.h"
#include "log.h"
#include "routes_bases.h"
#include "statics.h"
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
	F_ROVER_HTML,
	F_ROVER_APP,
	F_ROVER_LINKS,
	F_ROVER_MANIFEST,
	F_ROVER_ICON,
	F_ROVER_SW,
	F_I18N_EN,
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
	[F_ROVER_HTML] = {"rover.html", nullptr, 0},
	[F_ROVER_APP] = {"rover-app.js", nullptr, 0},
	[F_ROVER_LINKS] = {"rover-links.js", nullptr, 0},
	[F_ROVER_MANIFEST] = {"rover.webmanifest", nullptr, 0},
	[F_ROVER_ICON] = {"rover-icon.svg", nullptr, 0},
	[F_ROVER_SW] = {"rover-sw.js", nullptr, 0},
	[F_I18N_EN] = {"i18n/en.json", nullptr, 0},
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

/* Politiques des deux pages lues au démarrage (csp.h) : calculées une fois sur le contenu servi. */
static char *csp_index, *csp_rover, *csp_service;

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
	} pages[] = {{F_INDEX, MH_CSP_BACKOFFICE, &csp_index},
		     {F_ROVER_HTML, MH_CSP_ROVER, &csp_rover},
		     {F_ROVER_SW, MH_CSP_SERVICE, &csp_service}};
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
	free(csp_index);
	free(csp_rover);
	free(csp_service);
	csp_index = csp_rover = csp_service = nullptr;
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

/* GET / : Html(index.html), revalidé à chaque chargement */
void mh_h_core_index(mh_ctx *c)
{
	serve(c, F_INDEX, "text/html; charset=utf-8", "no-cache");
	mh_csp_page_entete(c, csp_index);
}

/* GET /charte.css */
void mh_h_core_charte(mh_ctx *c)
{
	serve(c, F_CHARTE, "text/css; charset=utf-8", "no-cache");
}

/* GET /i18n/{name} : seul « en.json » existe ; sinon 404 sans corps. */
void mh_h_core_i18n(mh_ctx *c)
{
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	if (!name)
		return;
	if (n == 7 && !memcmp(name, "en.json", 7)) {
		serve(c, F_I18N_EN, "application/json; charset=utf-8", "no-cache");
		return;
	}
	c->resp.status = 404;
}

/* core::rover_static : fichier de l'application des rovers, revalidé à chaque chargement */
void mh_h_core_rover_page(mh_ctx *c)
{
	serve(c, F_ROVER_HTML, "text/html; charset=utf-8", "no-cache");
	mh_csp_page_entete(c, csp_rover);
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

void mh_h_c_seul_geo(mh_ctx *c)
{
	carte(c, MH_CARTE_GEO);
}

/* privacy::esc */
static void esc(mh_buf *b, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		switch (s[i]) {
		case '&':
			mh_buf_puts(b, "&amp;");
			break;
		case '<':
			mh_buf_puts(b, "&lt;");
			break;
		case '>':
			mh_buf_puts(b, "&gt;");
			break;
		case '"':
			mh_buf_puts(b, "&quot;");
			break;
		default:
			mh_buf_putc(b, s[i]);
		}
}

/* std::env::var : valeur si elle est de l'UTF-8 valide (sinon Err, comme absente). */
static const char *env_utf8(const char *k)
{
	const char *v = getenv(k);
	return v && mh_utf8_valid(v, strlen(v)) ? v : nullptr;
}

/* str::parse::<i64> */
static bool parse_i64(const char *s, int64_t *out)
{
	bool neg = *s == '-';
	if (*s == '+' || *s == '-')
		s++;
	if (!*s)
		return false;
	uint64_t v = 0, lim = neg ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
	for (; *s; s++) {
		if (*s < '0' || *s > '9')
			return false;
		unsigned d = (unsigned)(*s - '0');
		if (v > (lim - d) / 10)
			return false;
		v = v * 10 + d;
	}
	*out = neg ? (v == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)v) : (int64_t)v;
	return true;
}

/* GET /vie-privee (privacy::page) */
void mh_h_privacy_page(mh_ctx *c)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_puts(&b, PAGE_PRIVACY_0);
	/* {operator} */
	const char *op = env_utf8("HUB_OPERATOR_NAME");
	size_t a = 0, n = 0;
	if (op)
		mh_trim_unicode(op, strlen(op), &a, &n);
	if (op && n)
		esc(&b, op + a, n);
	else
		mh_buf_puts(&b, "l’opérateur de ce hub (nom non renseigné : <code>HUB_OPERATOR_NAME</code>)");
	mh_buf_puts(&b, PAGE_PRIVACY_1);
	/* {contact} */
	const char *ct = env_utf8("HUB_OPERATOR_CONTACT");
	if (ct)
		mh_trim_unicode(ct, strlen(ct), &a, &n);
	if (ct && n) {
		mh_buf_puts(&b, " — contact : ");
		esc(&b, ct + a, n);
	}
	mh_buf_puts(&b, PAGE_PRIVACY_2);
	/* {track_h} */
	int64_t track_h = 24;
	const char *th = env_utf8("ROVER_TRACK_HOURS");
	if (th && !parse_i64(th, &track_h))
		track_h = 24;
	mh_buf_putf(&b, "%" PRId64, track_h);
	mh_buf_puts(&b, PAGE_PRIVACY_3);
	mh_buf_putf(&b, "%" PRId64, c->app->cfg.retention_days);
	mh_buf_puts(&b, PAGE_PRIVACY_4);
	mh_buf_puts(&b, c->app->version);
	mh_buf_puts(&b, PAGE_PRIVACY_5);
	static_assert(PAGE_PRIVACY_N == 6);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		return;
	}
	mh_resp_text(c, 200, "text/html; charset=utf-8", b.data, b.len);
	mh_resp_header(&c->resp, "cache-control", "public, max-age=300");
	/* Page composée à chaque réponse : sa politique aussi (quelques Kio à relever). */
	char *csp = mh_csp_pour(MH_CSP_VIE_PRIVEE, b.data, b.len, nullptr, 0);
	mh_csp_page_entete(c, csp);
	free(csp);
	mh_buf_free(&b);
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
