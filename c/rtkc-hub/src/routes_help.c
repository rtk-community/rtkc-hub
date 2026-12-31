/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page Aide (crates/hub/src/api/help.rs) : GET /aide (français) et GET /help (anglais), le manuel
 * Markdown rendu en HTML avec sa table des matières. Hub C : le manuel français est servi à /manuel
 * (propre au C), /aide étant la page publique Vigie (éteinte par défaut).
 *
 * Le Rust embarque le manuel (include_str! de docs/manuel/fr/guide-proprietaire.md,
 * docs/manuel/fr/manuel.md, docs/manuel/en/manual.md) et rend les deux pages au premier appel
 * (OnceLock). Le C (sans #embed : docs/hub-c/regles-c.md) lit ces fichiers au démarrage depuis
 * MH_MANUEL_DIR (copie de docs/manuel) et rend les deux pages aussitôt : un fichier absent,
 * illisible ou qui n'est pas de l'UTF-8 valide (include_str! l'exige) empêche le démarrage.
 * Rendu Markdown : src/markdown.c (pulldown-cmark, ENABLE_TABLES) ; gabarit : PAGE_HELP_* de
 * src/pages_rust.h, tiré de help.rs par tools/pages_rust.py.
 *
 * Fiches d'incident (propres au C) : GET /manuel/incidents/{fiche}, liste fermée, en français, sans
 * compte comme le manuel. Mêmes rendu et présentation.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "csp.h"
#include "http.h"
#include "log.h"
#include "markdown.h"
#include "manuel_vue.h"
#include "nom_hub.h"
#include "pages_rust.h"
#include "publiques.h"
#include "routes.h"
#include "routes_publiques.h"
#include "statics.h"
#include "text.h"

#include "mh_common.h"

void mh_h_c_seul_manuel(mh_ctx *c);
void mh_h_c_seul_fiche_incident(mh_ctx *c);

#define MANUEL_MAX ((size_t)16 * 1024 * 1024)
#define PAGE_MAX ((size_t)64 * 1024 * 1024)

/* Pages rendues (appartiennent à ce module ; mh_help_free). */
static char *page_fr, *page_en;
static size_t page_fr_len, page_en_len;
/* Politique de chaque page (csp.h), calculée une fois sur la page rendue. */
static char *csp_fr, *csp_en;

/* Fiches d'incident : les fichiers de docs/exploitation/incidents, sans README.md (c'est la table des
 * matières du dossier). tools/essai_interne_page.py compare cette liste au dossier. */
#define FICHE_MAX ((size_t)256 * 1024)
static struct {
	const char *nom;
	char *titre, *page, *csp;
	size_t len;
} fiches[] = {{.nom = "base-muette"},	    {.nom = "certificat-expire"},	 {.nom = "disque-plein"},
	      {.nom = "hub-lent"},	    {.nom = "postgresql-arrete"},	 {.nom = "restauration-complete"},
	      {.nom = "rovers-sans-correction"}, {.nom = "station-ne-se-reappaire-pas"}};
enum { NFICHES = sizeof fiches / sizeof *fiches };

static int read_file(const char *dir, const char *rel, mh_buf *b, char *err, size_t el)
{
	char path[4096];
	int w = snprintf(path, sizeof path, "%s/%s", dir, rel);
	if (w < 0 || (size_t)w >= sizeof path) {
		snprintf(err, el, "chemin du manuel trop long");
		return -1;
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, el, "%s : %s", path, strerror(errno));
		return -1;
	}
	char tmp[65536];
	size_t n;
	while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(b, tmp, n);
	bool bad = ferror(f) != 0;
	fclose(f);
	if (bad || mh_buf_failed(b)) {
		snprintf(err, el, "%s : lecture impossible (ou plus de %zu octets)", path, MANUEL_MAX);
		return -1;
	}
	if (!mh_utf8_valid(b->data ? b->data : "", b->len)) {
		snprintf(err, el, "%s : pas de l'UTF-8 valide", path);
		return -1;
	}
	return 0;
}

/* help::esc */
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

static bool prefix(const char *s, size_t n, const char *p)
{
	size_t k = strlen(p);
	return n >= k && !memcmp(s, p, k);
}

static bool slice_is(const char *s, size_t n, const char *lit)
{
	return n == strlen(lit) && !memcmp(s, lit, n);
}

/* help::toc puis la colonne `nav` de help::render : `<a href="#ancre">titre</a>` pour chaque
 * `## titre` précédé immédiatement d'une ligne `<a id="ancre">` (sauf sommaire / contents). */
static void nav(mh_buf *b, const char *md, size_t n)
{
	const char *anchor = nullptr;
	size_t alen = 0;
	bool has = false;
	size_t i = 0;
	while (i < n) {
		/* str::lines : coupe à « \n », retire un « \r » final ; pas de ligne vide en fin. */
		const char *nl = memchr(md + i, '\n', n - i);
		size_t e = nl ? (size_t)(nl - md) : n;
		const char *line = md + i;
		size_t ll = e - i;
		if (ll && line[ll - 1] == '\r')
			ll--;
		i = nl ? e + 1 : n;
		size_t a, l;
		mh_trim_unicode(line, ll, &a, &l);
		const char *t = line + a;
		if (prefix(t, l, "<a id=\"")) {
			const char *rest = t + 7;
			size_t rl = l - 7;
			const char *q = memchr(rest, '"', rl);
			anchor = rest;
			alen = q ? (size_t)(q - rest) : rl;
			has = true;
			continue;
		}
		bool take = has;
		has = false; /* anchor.take() */
		if (take && prefix(t, l, "## ")) {
			if (slice_is(anchor, alen, "sommaire") || slice_is(anchor, alen, "contents"))
				continue;
			mh_buf_puts(b, "<a href=\"#");
			esc(b, anchor, alen);
			mh_buf_puts(b, "\">");
			esc(b, t + 3, l - 3);
			mh_buf_puts(b, "</a>");
		}
	}
}

/* Écarts voulus avec help.rs (décision du 17/12/2026, recette de l'interface Vigie), appliqués à la
 * page rendue : le nom du produit (MH_NOM_HUB_DEFAUT) à la place de l'ancien nom, « Retour au
 * back-office » vers l'accueil de l'interface Vigie (l'adresse « / » n'est plus l'ancienne
 * interface), et rel="noopener noreferrer" sur les liens vers un autre site. Les noms techniques
 * (commandes, chemins, variables d'environnement : rtkc-station, /etc/rtkc-station…)
 * restent : ce sont les vrais noms sur la machine. */
typedef struct {
	const char *de, *vers;
} remplacement;

static const remplacement REMPLACEMENTS[] = {
	{"<header><b>Hub de RTK Community</b>", "<header><b>" MH_NOM_HUB_DEFAUT "</b>"},
	{"</a><a href=\"/\">", "</a><a href=\"/vigie/accueil.html\">"},
	{"<a href=\"https://", "<a rel=\"noopener noreferrer\" href=\"https://"},
	{"<a href=\"http://", "<a rel=\"noopener noreferrer\" href=\"http://"},
	{"Hub de RTK Community", MH_NOM_HUB_DEFAUT},
	{"Hub de RTK Community", MH_NOM_HUB_DEFAUT},
	{"Station de RTK Community", "RTKC Station"},
	{"Station de RTK Community", "RTKC Station"},
	{"Rover de RTK Community", "RTKC Rover"},
	{"Rover de RTK Community", "RTKC Rover"},
};

static void remplacer(const char *s, size_t n, mh_buf *out)
{
	size_t i = 0;
	while (i < n) {
		bool fait = false;
		for (size_t k = 0; k < sizeof REMPLACEMENTS / sizeof REMPLACEMENTS[0]; k++) {
			const remplacement *r = &REMPLACEMENTS[k];
			if (prefix(s + i, n - i, r->de)) {
				mh_buf_puts(out, r->vers);
				i += strlen(r->de);
				fait = true;
				break;
			}
		}
		if (!fait)
			mh_buf_putc(out, s[i++]);
	}
}

/* help::render */
static int render(const char *md, size_t n, bool fr, char **out, size_t *out_len)
{
	mh_buf body, page, fin_page = {0};
	mh_buf_init(&body, PAGE_MAX);
	mh_buf_init(&page, PAGE_MAX);
	int rc = -1;
	if (mh_markdown_html(md, n, &body) != 0)
		goto fin;
	mh_buf_puts(&page, PAGE_HELP_0);
	mh_buf_puts(&page, fr ? "fr" : "en");
	mh_buf_puts(&page, PAGE_HELP_1);
	mh_buf_puts(&page, fr ? "Aide — " MH_NOM_HUB_DEFAUT : "Help — " MH_NOM_HUB_DEFAUT);
	mh_buf_puts(&page, MH_MANUEL_TETE);
	/* Écart voulu avec help.rs (banc/scenarios/aide.json, « ecarts_voulus ») : le lien « Français »
	 * de /help mène au manuel des opérateurs, /manuel?lang=fr, et non à /aide (page publique Vigie,
	 * éteinte par défaut). « lang=fr » : /manuel suit sinon la langue du navigateur, et un
	 * navigateur réglé en anglais y retrouverait le manuel anglais. */
	mh_buf_puts(&page, fr ? "/help" : "/manuel?lang=fr");
	mh_buf_puts(&page, PAGE_HELP_3);
	mh_buf_puts(&page, fr ? "English" : "Français");
	mh_buf_puts(&page, PAGE_HELP_4);
	mh_buf_puts(&page, fr ? "Retour au back-office" : "Back to the back-office");
	mh_buf_puts(&page, "</a></header>\n<div class=\"wrap\"><nav><details open><summary>");
	mh_buf_puts(&page, fr ? "Sommaire" : "Contents");
	mh_buf_puts(&page, "</summary><input hidden type=\"search\" placeholder=\"");
	mh_buf_puts(&page, fr ? "Filtrer le sommaire" : "Filter contents");
	mh_buf_puts(&page, PAGE_HELP_6);
	nav(&page, md, n);
	mh_buf_puts(&page, "</details>");
	mh_buf_puts(&page, PAGE_HELP_7);
	if (body.len)
		mh_buf_put(&page, body.data, body.len);
	/* Écart voulu avec help.rs (banc/ecarts_c.json) : licence et code source de la version servie, comme
	 * au bas des autres pages (AGPL-3.0, article 13 ; /source, routes_static.c). */
	mh_buf_puts(&page, fr ? "<hr>\n<footer>Logiciel libre, licence AGPL-3.0 · <a href=\"/source\">Code source</a></footer>"
			      : "<hr>\n<footer>Free software, AGPL-3.0 licence · <a href=\"/source\">Source code</a></footer>");
	mh_buf_puts(&page, PAGE_HELP_8);
	static_assert(PAGE_HELP_N == 9);
	if (mh_buf_failed(&page) || !page.data)
		goto fin;
	mh_buf_init(&fin_page, PAGE_MAX);
	remplacer(page.data, page.len, &fin_page);
	if (mh_buf_failed(&fin_page) || !fin_page.data)
		goto fin;
	*out = mh_buf_steal(&fin_page, out_len);
	rc = 0;
fin:
	mh_buf_free(&body);
	mh_buf_free(&page);
	mh_buf_free(&fin_page);
	return rc;
}

int mh_help_load(const mh_config *cfg, char *err, size_t el)
{
	mh_buf guide, fr, en, fr_md;
	mh_buf_init(&guide, MANUEL_MAX);
	mh_buf_init(&fr, MANUEL_MAX);
	mh_buf_init(&en, MANUEL_MAX);
	mh_buf_init(&fr_md, 2 * MANUEL_MAX + 2);
	int rc = -1;
	if (!cfg->manuel_dir) {
		snprintf(err, el, "MH_MANUEL_DIR : mémoire");
		goto fin;
	}
	if (read_file(cfg->manuel_dir, "fr/guide-proprietaire.md", &guide, err, el) != 0 ||
	    read_file(cfg->manuel_dir, "fr/manuel.md", &fr, err, el) != 0 ||
	    read_file(cfg->manuel_dir, "en/manual.md", &en, err, el) != 0)
		goto fin;
	/* format!("{GUIDE_FR}\n\n{FR}") */
	if (guide.len)
		mh_buf_put(&fr_md, guide.data, guide.len);
	mh_buf_puts(&fr_md, "\n\n");
	if (fr.len)
		mh_buf_put(&fr_md, fr.data, fr.len);
	if (mh_buf_failed(&fr_md)) {
		snprintf(err, el, "manuel : mémoire");
		goto fin;
	}
	mh_help_free();
	if (render(fr_md.data, fr_md.len, true, &page_fr, &page_fr_len) != 0 ||
	    render(en.data ? en.data : "", en.len, false, &page_en, &page_en_len) != 0) {
		mh_help_free();
		snprintf(err, el, "manuel : rendu impossible (mémoire)");
		goto fin;
	}
	char avis_fr[256], avis_en[256];
	csp_fr = mh_csp_pour(MH_CSP_AIDE, page_fr, page_fr_len, avis_fr, sizeof avis_fr);
	csp_en = mh_csp_pour(MH_CSP_AIDE, page_en, page_en_len, avis_en, sizeof avis_en);
	if (!csp_fr || !csp_en) {
		mh_help_free();
		snprintf(err, el, "manuel : politique de sécurité de contenu (mémoire)");
		goto fin;
	}
	if (avis_fr[0])
		mh_warn("/aide : %s", avis_fr);
	if (avis_en[0])
		mh_warn("/help : %s", avis_en);
	rc = 0;
fin:
	mh_buf_free(&guide);
	mh_buf_free(&fr);
	mh_buf_free(&en);
	mh_buf_free(&fr_md);
	return rc;
}

void mh_help_free(void)
{
	free(page_fr);
	free(page_en);
	free(csp_fr);
	free(csp_en);
	page_fr = page_en = csp_fr = csp_en = nullptr;
	page_fr_len = page_en_len = 0;
	for (size_t i = 0; i < NFICHES; i++) {
		free(fiches[i].titre);
		free(fiches[i].page);
		free(fiches[i].csp);
		fiches[i].titre = fiches[i].page = fiches[i].csp = nullptr;
	}
}

static size_t fiche_de(const char *nom, size_t n)
{
	size_t i = 0;
	while (i < NFICHES && !slice_is(nom, n, fiches[i].nom))
		i++;
	return i;
}

/* Première ligne d'une fiche : « # Fiche : une base est muette » rend « une base est muette ». */
static char *fiche_titre(const char *md, size_t n)
{
	const char *nl = memchr(md, '\n', n);
	size_t l = nl ? (size_t)(nl - md) : n;
	static const char *const TETES[] = {"# ", "Fiche : "};
	for (size_t i = 0; i < sizeof TETES / sizeof *TETES; i++)
		if (prefix(md, l, TETES[i])) {
			md += strlen(TETES[i]);
			l -= strlen(TETES[i]);
		}
	return strndup(md, l);
}

/* Liens d'une fiche rendue. Vers une autre fiche (« base-muette.md ») : son adresse sur le hub. Vers un autre
 * document du dépôt, que le hub ne sert pas : le texte seul. Les liens « http » et « # » restent. */
static void fiche_liens(const char *s, size_t n, mh_buf *out)
{
	static const char A[] = "<a href=\"", FIN[] = "</a>";
	bool sans_lien = false;
	for (size_t i = 0; i < n;) {
		if (sans_lien && prefix(s + i, n - i, FIN)) {
			sans_lien = false;
			i += sizeof FIN - 1;
			continue;
		}
		const char *c = s + i + sizeof A - 1, *q = nullptr;
		if (prefix(s + i, n - i, A))
			q = memchr(c, '"', n - i - (sizeof A - 1));
		size_t l = q ? (size_t)(q - c) : 0;
		if (l < 3 || memcmp(q - 3, ".md", 3) != 0 || prefix(c, l, "http")) {
			mh_buf_putc(out, s[i++]);
			continue;
		}
		size_t f = fiche_de(c, l - 3);
		if (f < NFICHES) {
			mh_buf_putf(out, "%s/manuel/incidents/%s", A, fiches[f].nom);
			i = (size_t)(q - s);
		} else {
			const char *gt = memchr(q, '>', n - (size_t)(q - s));
			sans_lien = gt != nullptr;
			i = gt ? (size_t)(gt - s) + 1 : n;
		}
	}
}

/* La page d'une fiche : gabarit du manuel ; à gauche, les autres fiches. */
static int fiche_rendre(size_t f, const char *md, size_t n)
{
	mh_buf corps, page, fin_page;
	mh_buf_init(&corps, PAGE_MAX);
	mh_buf_init(&page, PAGE_MAX);
	mh_buf_init(&fin_page, PAGE_MAX);
	int rc = mh_markdown_html(md, n, &corps);
	mh_buf_puts(&page, PAGE_HELP_0 "fr" PAGE_HELP_1);
	esc(&page, fiches[f].titre, strlen(fiches[f].titre));
	mh_buf_puts(&page, " — " MH_NOM_HUB_DEFAUT);
	mh_buf_puts(&page, MH_MANUEL_TETE);
	mh_buf_puts(&page, "/manuel?lang=fr" PAGE_HELP_3 "Manuel" PAGE_HELP_4 "Retour au back-office</a></header>\n"
			   "<div class=\"wrap\"><nav><details open><summary>Fiches d’incident</summary>"
			   "<input hidden type=\"search\" placeholder=\"Filtrer les fiches" PAGE_HELP_6);
	for (size_t i = 0; i < NFICHES; i++)
		if (fiches[i].titre) {
			mh_buf_putf(&page, "<a href=\"/manuel/incidents/%s\"%s>", fiches[i].nom,
				    i == f ? " aria-current=\"page\"" : "");
			esc(&page, fiches[i].titre, strlen(fiches[i].titre));
			mh_buf_puts(&page, "</a>");
		}
	mh_buf_puts(&page, "</details>" PAGE_HELP_7);
	fiche_liens(corps.data ? corps.data : "", corps.len, &page);
	mh_buf_puts(&page, PAGE_HELP_8);
	if (rc == 0 && !mh_buf_failed(&page) && page.data)
		remplacer(page.data, page.len, &fin_page);
	if (rc == 0 && !mh_buf_failed(&fin_page) && fin_page.data) {
		char avis[256] = "";
		fiches[f].page = mh_buf_steal(&fin_page, &fiches[f].len);
		fiches[f].csp = mh_csp_pour(MH_CSP_AIDE, fiches[f].page, fiches[f].len, avis, sizeof avis);
		if (avis[0])
			mh_warn("fiche d'incident « %s » : %s", fiches[f].nom, avis);
	} else
		rc = -1;
	mh_buf_free(&corps);
	mh_buf_free(&page);
	mh_buf_free(&fin_page);
	return rc == 0 && fiches[f].csp ? 0 : -1;
}

void mh_fiches_charger(const mh_config *cfg)
{
	mh_buf md[NFICHES];
	/* Tous les titres d'abord : chaque page porte la liste des fiches. */
	for (size_t i = 0; i < NFICHES; i++) {
		char rel[128], err[4400] = "fichier vide";
		snprintf(rel, sizeof rel, "../exploitation/incidents/%s.md", fiches[i].nom);
		mh_buf_init(&md[i], FICHE_MAX);
		if (read_file(cfg->manuel_dir, rel, &md[i], err, sizeof err) == 0 && md[i].len)
			fiches[i].titre = fiche_titre(md[i].data, md[i].len);
		else
			mh_warn("fiche d'incident non servie : %s", err);
	}
	for (size_t i = 0; i < NFICHES; i++) {
		if (fiches[i].titre && fiche_rendre(i, md[i].data, md[i].len) != 0) {
			mh_warn("fiche d'incident « %s » non servie : rendu impossible (mémoire)", fiches[i].nom);
			free(fiches[i].page);
			fiches[i].page = nullptr;
		}
		mh_buf_free(&md[i]);
	}
}

json_t *mh_fiches_json(void)
{
	json_t *l = json_array();
	for (size_t i = 0; i < NFICHES; i++)
		if (fiches[i].page && json_array_append_new(l, json_string(fiches[i].nom)) != 0) {
			json_decref(l);
			return nullptr;
		}
	return l;
}

/* GET /manuel/incidents/{fiche} (propre au C) : une fiche d'incident, sans compte, comme /manuel. */
void mh_h_c_seul_fiche_incident(mh_ctx *c)
{
	size_t n = 0;
	const char *nom = mh_param_len(c, "fiche", &n);
	size_t f = nom && !c->params_bad ? fiche_de(nom, n) : (size_t)NFICHES;
	if (f == NFICHES || !fiches[f].page) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return;
	}
	mh_resp_text(c, 200, "text/html; charset=utf-8", fiches[f].page, fiches[f].len);
	mh_resp_header(&c->resp, "cache-control", "no-cache");
	mh_resp_header(&c->resp, "content-language", "fr");
	mh_csp_page_entete(c, fiches[f].csp);
}

/* help::page : ([(CACHE_CONTROL, "no-cache")], Html(page)).into_response() */
static void page(mh_ctx *c, bool fr)
{
	const char *d = fr ? page_fr : page_en;
	if (!d) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "page d'aide non chargée", 0);
		return;
	}
	mh_resp_text(c, 200, "text/html; charset=utf-8", d, fr ? page_fr_len : page_en_len);
	mh_resp_header(&c->resp, "cache-control", "no-cache");
	mh_csp_page_entete(c, fr ? csp_fr : csp_en);
}

/* GET /aide : la page Vigie des utilisateurs si elle est allumée, sinon 404 avec la page
 * « fonction éteinte » (routes_publiques.h) ; le manuel des opérateurs est à /manuel (français) et
 * à /help (anglais), allumée ou non. */
void mh_h_help_aide(mh_ctx *c)
{
	mh_publiques_aide(c);
}

/* GET /manuel[?lang=fr|en] (propre au C) : le manuel des opérateurs. En français, celui que le hub
 * Rust sert à /aide, octet pour octet ; en anglais, la page de /help. La langue suit « lang= »,
 * sinon la langue préférée du navigateur (Accept-Language), sinon le français : mêmes règles que les
 * pages publiques (mh_pub_langue_demandee). Adresse du back-office (liens d'aide de l'interface), qui
 * ne dépend pas de l'interrupteur de la page publique Aide. */
void mh_h_c_seul_manuel(mh_ctx *c)
{
	const mh_slice *al = mh_header_str(c, "accept-language");
	const char *qs = c->req->query.p;
	mh_pub_langue l = mh_pub_langue_demandee(qs, qs ? c->req->query.n : 0, al ? al->p : nullptr, al ? al->n : 0);
	page(c, l != MH_PUB_EN);
	if (c->resp.status == 200) {
		mh_resp_header(&c->resp, "content-language", l == MH_PUB_EN ? "en" : "fr");
		mh_resp_header(&c->resp, "vary", "Accept-Language");
	}
}

/* GET /help */
void mh_h_help_help(mh_ctx *c)
{
	page(c, false);
}
