/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Politique de sécurité de contenu du hub C (src/csp.c, audit F-09) : relevé de ce qu'une page
 * porte en ligne (empreintes connues d'avance, calculées hors du C), politique de chaque profil mot
 * pour mot, en-têtes posés en fin de réponse dans les deux modes, et règles qui ne doivent jamais
 * céder : ni 'unsafe-eval', ni 'unsafe-inline' pour un script, 'wasm-unsafe-eval' sur le seul
 * profil réservé.
 *
 *   build/test-csp-san
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "csp.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Empreintes calculées par python3 (hashlib, base64), pas par le code essayé. */
#define H_ALERT "'sha256-bhHHL3z2vDgxUt0W3dWQOrprscmda2Y5pLsLg4GF+pI='" /* alert(1) */
#define H_VIDE "'sha256-47DEQpj8HBSa+/TImW+5JCeuQeRkm5NMpJWZG3hSuFU='"	/* chaîne vide */
#define H_MARGE "'sha256-Q6l/5JQ8gS4/hmb/iuI7UP6nV9T9k4kqc1rFNxUTXG0='" /* margin-top:8px */
#define H_GO "'sha256-5KYv+PUboo5h+0+YAtGRPbwv5d/QxzHslP4YGnUaxRw='"	/* go() */
#define H_ET "'sha256-iIVBuNq5qAEKrMPzqK/F6i1QDr4sBY1/bstMwGW1+v0='"	/* a&&!b() */

#define RAP "; report-uri /api/v1/security/csp-reports"
#define FIN "; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"

static mh_csp_page *lire(const char *html, size_t n)
{
	static mh_csp_page p;
	mh_csp_scan(html, n, &p);
	return &p;
}

static mh_csp_page *lit(const char *html)
{
	return lire(html, strlen(html));
}

static void releve(void)
{
	mh_csp_page *p = lit("<!doctype html><html><head><script>alert(1)</script></head></html>");
	CHECK(p->n_scripts == 1 && !strcmp(p->scripts[0], H_ALERT) && p->n_styles == 0 && p->n_attrs == 0);
	CHECK(p->n_gestionnaires == 0 && p->gest_refuses == 0 && !p->attr_complexe && !p->deborde);
	/* Casse, attributs, fermeture avec blanc ; même bloc deux fois : une seule empreinte. */
	p = lit("<SCRIPT type=\"module\" >alert(1)</ScRiPt ><script\n>alert(1)</script>");
	CHECK(p->n_scripts == 1 && !strcmp(p->scripts[0], H_ALERT));
	/* Bloc vide, et bloc avec src : le second n'a pas d'empreinte (il est permis par 'self'). */
	p = lit("<script></script><script src=\"/a.js\">alert(1)</script><script SRC=/b.js></script>");
	CHECK(p->n_scripts == 1 && !strcmp(p->scripts[0], H_VIDE));
	/* Un script jamais fermé n'est pas exécuté par le navigateur : pas d'empreinte. */
	p = lit("<p>x</p><script>alert(1)");
	CHECK(p->n_scripts == 0);
	/* Ce qui ressemble à une balise dans un commentaire, un textarea, un titre ou un script
	 * n'en est pas une. */
	p = lit("<!-- <script>alert(1)</script> --><textarea><script>alert(1)</script></textarea>"
		"<title><style>x</style></title><script>var s = '<style>y</style><b style=\"a\" onclick=\"z\">';</script>");
	CHECK(p->n_scripts == 1 && p->n_styles == 0 && p->n_attrs == 0 && p->n_gestionnaires == 0 && p->gest_refuses == 0);
	CHECK(strcmp(p->scripts[0], H_ALERT) != 0);
	/* Commentaire jamais fermé : tout le reste est du commentaire. */
	p = lit("<!-- <script>alert(1)</script>");
	CHECK(p->n_scripts == 0);
	/* Styles : bloc et attributs (guillemets doubles, simples, sans guillemets), sans doublon. */
	p = lit("<style>alert(1)</style><div style=\"margin-top:8px\"><p STYLE='margin-top:8px'><i style=margin-top:8px>"
		"<b style=\"\"></b>");
	CHECK(p->n_styles == 1 && !strcmp(p->styles[0], H_ALERT));
	CHECK(p->n_attrs == 2 && !strcmp(p->attrs[0], H_MARGE) && !strcmp(p->attrs[1], H_VIDE) && !p->attr_complexe);
	/* « > » dans une valeur entre guillemets ne ferme pas la balise. */
	p = lit("<a title=\"a>b\" style=\"margin-top:8px\">x</a>");
	CHECK(p->n_attrs == 1 && !strcmp(p->attrs[0], H_MARGE));
	/* Référence de caractère dans un attribut style : pas d'empreinte sûre. « a&&!b » n'en est pas une. */
	p = lit("<p style=\"content:&quot;x&quot;\">");
	CHECK(p->attr_complexe && p->n_attrs == 0);
	p = lit("<p style=\"a&&!b()\" onclick=\"a&&!b()\">");
	CHECK(!p->attr_complexe && p->n_attrs == 1 && !strcmp(p->attrs[0], H_ET));
	CHECK(p->n_gestionnaires == 1 && !strcmp(p->gestionnaires[0], H_ET) && p->gest_refuses == 0);
	/* « &b » pourrait être une référence ancienne sans point-virgule (« &lt », « &copy ») : dans le
	 * doute, pas d'empreinte (le gestionnaire est refusé, l'attribut style passe en 'unsafe-inline'). */
	p = lit("<p style=\"a&&b()\" onclick=\"a&&b()\">");
	CHECK(p->attr_complexe && p->n_attrs == 0 && p->n_gestionnaires == 0 && p->gest_refuses == 1);
	/* Gestionnaires : empreinte du texte exact ; avec une référence de caractère, ou sans valeur : refusé. */
	p = lit("<button onclick=\"go()\">x</button><input ONINPUT='go()'><b onmouseover=\"x(&#39;a&#39;)\"></b><i onload></i>");
	CHECK(p->n_gestionnaires == 1 && !strcmp(p->gestionnaires[0], H_GO) && p->gest_refuses == 2);
	/* « on » seul, ou attribut qui commence autrement : pas un gestionnaire. */
	p = lit("<p on=\"x\" once=\"y\" data-onclick=\"z\">");
	CHECK(p->n_gestionnaires == 1 && p->gest_refuses == 0); /* « once » commence par « on » : compté, par prudence */
	/* Entrées limites : vide, « < » final, octet nul au milieu, balise coupée. */
	p = lire("", 0);
	CHECK(p->n_scripts + p->n_styles + p->n_attrs + p->n_gestionnaires == 0);
	p = lire(nullptr, 0);
	CHECK(p->n_scripts == 0);
	p = lit("abc<");
	CHECK(p->n_scripts == 0);
	p = lit("<script");
	CHECK(p->n_scripts == 0);
	p = lit("<div style=\"margin-top:8px");
	CHECK(p->n_attrs == 1); /* valeur jusqu'à la fin de la page */
	static const char nul[] = "<script>alert(1)</script>\0<script>alert(1)</script><p style=\"margin-top:8px\">";
	p = lire(nul, sizeof nul - 1);
	CHECK(p->n_scripts == 1 && p->n_attrs == 1);
}

static void bornes(void)
{
	mh_buf b;
	mh_buf_init(&b, 1 << 20);
	for (int i = 0; i < MH_CSP_MAX_BLOCS + 3; i++)
		mh_buf_putf(&b, "<script>s%d</script><style>t%d</style>", i, i);
	mh_csp_page *p = lire(b.data, b.len);
	CHECK(p->n_scripts == MH_CSP_MAX_BLOCS && p->n_styles == MH_CSP_MAX_BLOCS && p->deborde && !p->attr_complexe);
	mh_buf_reset(&b);
	for (int i = 0; i < MH_CSP_MAX_ATTRS; i++)
		mh_buf_putf(&b, "<p style=\"top:%dpx\">", i);
	p = lire(b.data, b.len);
	CHECK(p->n_attrs == MH_CSP_MAX_ATTRS && !p->attr_complexe && !p->deborde);
	mh_buf_puts(&b, "<p style=\"top:9999px\">");
	p = lire(b.data, b.len);
	CHECK(p->n_attrs == MH_CSP_MAX_ATTRS && p->attr_complexe && !p->deborde);
	mh_buf_reset(&b);
	for (int i = 0; i < MH_CSP_MAX_GEST + 2; i++)
		mh_buf_putf(&b, "<p onclick=\"f(%d)\">", i);
	p = lire(b.data, b.len);
	CHECK(p->n_gestionnaires == MH_CSP_MAX_GEST && p->gest_refuses == 2);
	mh_buf_free(&b);
}

/* Dernière politique rendue par pol() : libérée à l'appel suivant, et à la fin par main(). */
static char *garde;

static char *pol(mh_csp_profil profil, const char *html)
{
	free(garde);
	char avis[256];
	garde = html ? mh_csp_pour(profil, html, strlen(html), avis, sizeof avis) : mh_csp_pour(profil, nullptr, 0, avis, sizeof avis);
	return garde ? garde : (char *)"";
}

static void politiques(void)
{
	const char *page = "<script>alert(1)</script><style>alert(1)</style><p style=\"margin-top:8px\" onclick=\"go()\">";
	CHECK(!strcmp(pol(MH_CSP_RIEN, page), "default-src 'none'" FIN));
	CHECK(!strcmp(pol(MH_CSP_RIEN, nullptr), "default-src 'none'" FIN));
	/* Back-office : 'unsafe-inline' pour les attributs style seulement ; aucun gestionnaire en
	 * ligne, même présent dans la page. */
	CHECK(!strcmp(pol(MH_CSP_BACKOFFICE, page),
		      "default-src 'none'; script-src 'self' " H_ALERT "; script-src-attr 'none'; style-src 'self' " H_ALERT
		      "; style-src-elem 'self' " H_ALERT "; style-src-attr 'unsafe-inline'; img-src 'self' data: "
		      "https://tile.openstreetmap.org; connect-src 'self'; font-src 'self'" RAP FIN));
	CHECK(!strcmp(pol(MH_CSP_ROVER, page),
		      "default-src 'none'; script-src 'self' " H_ALERT "; script-src-attr 'unsafe-hashes' " H_GO
		      "; style-src " H_ALERT "; style-src-elem " H_ALERT "; style-src-attr 'unsafe-hashes' " H_MARGE
		      "; img-src 'self'; connect-src 'self'; manifest-src 'self'; worker-src 'self'" RAP FIN));
	CHECK(!strcmp(pol(MH_CSP_AIDE, page),
		      "default-src 'none'; script-src 'self' " H_ALERT "; script-src-attr 'unsafe-hashes' " H_GO
		      "; style-src " H_ALERT "; style-src-elem " H_ALERT "; style-src-attr 'unsafe-hashes' " H_MARGE
		      "; img-src 'self'" RAP FIN));
	CHECK(!strcmp(pol(MH_CSP_VIE_PRIVEE, page),
		      "default-src 'none'; script-src " H_ALERT "; script-src-attr 'unsafe-hashes' " H_GO "; style-src "
		      H_ALERT "; style-src-elem " H_ALERT "; style-src-attr 'unsafe-hashes' " H_MARGE RAP FIN));
	/* Page sans rien en ligne : tout est refusé nommément. */
	CHECK(!strcmp(pol(MH_CSP_VIE_PRIVEE, "<p>bonjour</p>"),
		      "default-src 'none'; script-src-attr 'none'; style-src 'none'; style-src-elem 'none'; "
		      "style-src-attr 'none'" RAP FIN));
	CHECK(!strcmp(pol(MH_CSP_AIDE, "<p>bonjour</p>"),
		      "default-src 'none'; script-src 'self'; script-src-attr 'none'; style-src 'none'; style-src-elem 'none'; "
		      "style-src-attr 'none'; img-src 'self'" RAP FIN));
	/* Attribut style sans empreinte sûre : 'unsafe-inline' pour les attributs style, rien d'autre. */
	CHECK(!strcmp(pol(MH_CSP_AIDE, "<p style=\"a:&amp;\">"),
		      "default-src 'none'; script-src 'self'; script-src-attr 'none'; style-src 'none'; style-src-elem 'none'; "
		      "style-src-attr 'unsafe-inline'; img-src 'self'" RAP FIN));
	CHECK(!strcmp(pol(MH_CSP_SERVICE, page), "default-src 'none'; connect-src 'self'" RAP FIN));
	CHECK(!strcmp(pol(MH_CSP_PAGE_WASM, page),
		      "default-src 'none'; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self'; connect-src 'self'; "
		      "style-src 'self'; img-src 'self'" RAP FIN));
	/* Pages Vigie : la même politique quelle que soit la page (rien en ligne n'est permis par
	 * empreinte : le balisage est écrit par les scripts du hub). */
	const char *vigie = "default-src 'none'; script-src 'self'; script-src-attr 'none'; style-src 'self'; "
			    "style-src-elem 'self'; style-src-attr 'unsafe-inline'; img-src 'self'; connect-src 'self'; "
			    "font-src 'self'" RAP FIN;
	CHECK(!strcmp(pol(MH_CSP_VIGIE, page), vigie));
	CHECK(!strcmp(pol(MH_CSP_VIGIE, ""), vigie));
	CHECK(!strcmp(pol(MH_CSP_VIGIE, nullptr), vigie));
	/* Application des rovers (page Vigie /rover) : la même, plus le manifeste et le service worker. */
	CHECK(!strcmp(pol(MH_CSP_VIGIE_ROVER, page),
		      "default-src 'none'; script-src 'self'; script-src-attr 'none'; style-src 'self'; "
		      "style-src-elem 'self'; style-src-attr 'unsafe-inline'; img-src 'self'; connect-src 'self'; "
		      "font-src 'self'; manifest-src 'self'; worker-src 'self'" RAP FIN));
	/* Règles qui ne cèdent sur aucun profil, quelle que soit la page. */
	const char *pages[] = {page, "", "<p style=\"a:&amp;\" onclick=\"x(&#39;)\">", nullptr};
	for (int p = 0; p < MH_CSP_NPROFILS; p++)
		for (size_t i = 0; i < sizeof pages / sizeof pages[0]; i++) {
			const char *s = pol((mh_csp_profil)p, pages[i]);
			CHECK(!strncmp(s, "default-src 'none'", 18));
			CHECK(strlen(s) > sizeof FIN && !strcmp(s + strlen(s) - (sizeof FIN - 1), FIN));
			CHECK(!strstr(s, "'unsafe-eval'") && !strstr(s, "*") && !strstr(s, "http:") && !strstr(s, "blob:"));
			CHECK((strstr(s, "wasm") != nullptr) == (p == MH_CSP_PAGE_WASM));
			/* Rapports de violation : pages seulement, vers le hub lui-même. */
			CHECK((strstr(s, RAP FIN) != nullptr) == (p != MH_CSP_RIEN));
			CHECK((strstr(s, "data:") != nullptr) == (p == MH_CSP_BACKOFFICE));
			CHECK((strstr(s, "https:") != nullptr) == (p == MH_CSP_BACKOFFICE));
			/* 'unsafe-inline' : jamais ailleurs que dans style-src-attr. */
			for (const char *u = strstr(s, "'unsafe-inline'"); u; u = strstr(u + 1, "'unsafe-inline'"))
				CHECK(u - s >= 17 && !strncmp(u - 17, "; style-src-attr ", 17));
		}
	/* Avis au démarrage : rien pour une page saine ; un gestionnaire sans empreinte est nommé ; un
	 * gestionnaire du back-office est toujours refusé. */
	char avis[256];
	char *s = mh_csp_pour(MH_CSP_AIDE, page, strlen(page), avis, sizeof avis);
	CHECK(s && !avis[0]);
	free(s);
	s = mh_csp_pour(MH_CSP_BACKOFFICE, page, strlen(page), avis, sizeof avis);
	CHECK(s && strstr(avis, "1 gestionnaire"));
	free(s);
	s = mh_csp_pour(MH_CSP_AIDE, "<p onclick=\"x(&#39;)\">", 21, avis, sizeof avis);
	CHECK(s && strstr(avis, "1 gestionnaire"));
	free(s);
}

static size_t compte(const mh_resp *r, const char *ligne)
{
	size_t n = 0;
	for (const char *p = r->headers.data ? strstr(r->headers.data, ligne) : nullptr; p; p = strstr(p + 1, ligne))
		n++;
	return n;
}

static void entetes(void)
{
	static mh_app app;
	for (int bloquant = 0; bloquant < 2; bloquant++) {
		const char *nom = bloquant ? "content-security-policy: " : "content-security-policy-report-only: ";
		const char *autre = bloquant ? "content-security-policy-report-only: " : "content-security-policy: ";
		CHECK(!strncmp(nom, mh_csp_entete(bloquant), strlen(nom) - 2));
		/* Réponse quelconque : les trois protections et la politique « rien ». */
		mh_resp r;
		mh_resp_init(&r);
		mh_csp_finir(&r, bloquant);
		CHECK(compte(&r, "x-content-type-options: nosniff\r\n") == 1 && compte(&r, "x-frame-options: DENY\r\n") == 1);
		CHECK(compte(&r, "referrer-policy: no-referrer\r\n") == 1);
		char attendu[256];
		snprintf(attendu, sizeof attendu, "%sdefault-src 'none'" FIN "\r\n", nom);
		CHECK(compte(&r, attendu) == 1 && compte(&r, autre) == 0);
		/* Appelée deux fois : rien en double. */
		mh_csp_finir(&r, bloquant);
		CHECK(compte(&r, "nosniff") == 1 && compte(&r, "DENY") == 1 && compte(&r, "no-referrer") == 1 &&
		      compte(&r, "default-src") == 1 && !r.bad_header);
		mh_resp_free(&r);
		/* Page : sa politique reste la seule. */
		mh_ctx c = {0};
		app.cfg.csp_bloquant = bloquant;
		app.csp_bloquant = bloquant;
		c.app = &app;
		mh_resp_init(&c.resp);
		mh_csp_page_entete(&c, "default-src 'none'; script-src 'self'" FIN);
		mh_csp_finir(&c.resp, bloquant);
		snprintf(attendu, sizeof attendu, "%sdefault-src 'none'; script-src 'self'" FIN "\r\n", nom);
		CHECK(compte(&c.resp, attendu) == 1 && compte(&c.resp, "default-src") == 1 && compte(&c.resp, autre) == 0);
		CHECK(compte(&c.resp, "nosniff") == 1);
		mh_resp_free(&c.resp);
		/* Politique absente (mémoire au chargement) : la plus stricte. */
		mh_resp_init(&c.resp);
		mh_csp_page_entete(&c, nullptr);
		snprintf(attendu, sizeof attendu, "%sdefault-src 'none'" FIN "\r\n", nom);
		CHECK(compte(&c.resp, attendu) == 1);
		mh_resp_free(&c.resp);
		/* Passage en WebSocket (101) : rien n'est ajouté à la poignée de main. */
		mh_resp_init(&r);
		r.status = 101;
		mh_csp_finir(&r, bloquant);
		CHECK(r.headers.len == 0);
		mh_resp_free(&r);
	}
}

int main(void)
{
	releve();
	bornes();
	politiques();
	entetes();
	free(garde);
	garde = nullptr;
	if (failures) {
		fprintf(stderr, "test-csp : %d échec(s) sur %d vérifications\n", failures, checks);
		return 1;
	}
	printf("test-csp : %d vérifications réussies (politique de sécurité de contenu, hub C seulement)\n", checks);
	return 0;
}
