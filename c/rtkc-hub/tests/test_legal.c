/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Textes légaux (src/legal.c, propre au hub C) : modèles et cases, remplissage, contrôles du
 * brouillon, des valeurs et du HTML produit. Les routes sont essayées de bout en bout par
 * tools/essai_legal.py.
 */
#include <stdio.h>
#include <string.h>

#include "comptes.h"
#include "legal.h"
#include "markdown.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

typedef struct {
	const char *cles[8], *vals[8];
} table;

static const char *val(void *ctx, const mh_legal_case *c)
{
	const table *t = ctx;
	for (size_t i = 0; i < 8 && t->cles[i]; i++)
		if (!strcmp(t->cles[i], c->cle))
			return t->vals[i];
	return nullptr;
}

/* Rempli + rendu ; rend le HTML (à libérer par l'appelant via mh_buf_free). */
static void rendre(const char *md, const char *langue, table *t, mh_buf *html, mh_legal_bilan *b)
{
	mh_buf r;
	mh_buf_init(&r, 0);
	CHECK(mh_legal_remplir(md, strlen(md), langue, val, t, &r, b) == 0);
	mh_buf_init(html, 0);
	CHECK(mh_markdown_html(r.data ? r.data : "", r.len, html) == 0);
	mh_buf_free(&r);
}

static void modeles(void)
{
	CHECK(mh_legal_docs_n == 5);
	for (size_t i = 0; i < mh_legal_docs_n; i++) {
		const mh_legal_doc *d = &mh_legal_docs[i];
		CHECK(mh_legal_doc_trouver(d->genre, strlen(d->genre)) == d);
		for (int l = 0; l < 2; l++) {
			const char *m = mh_legal_modele(d, l ? "en" : "fr");
			CHECK(m != nullptr);
			if (!m)
				continue;
			/* Chaque modèle est un brouillon recevable, sans clé inconnue, au rendu sûr. */
			CHECK(mh_legal_texte_refus(m, strlen(m)) == nullptr);
			mh_buf h;
			mh_legal_bilan b;
			table vide = {0};
			rendre(m, l ? "en" : "fr", &vide, &h, &b);
			CHECK(b.n_inconnues == 0 && b.en_trop == 0);
			CHECK(mh_legal_html_refus(h.data ? h.data : "", h.len) == nullptr);
			mh_buf_free(&h);
		}
	}
	CHECK(mh_legal_modele(&mh_legal_docs[0], "de") == nullptr);
	CHECK(mh_legal_doc_trouver("mentionsx", 9) == nullptr);
	/* Les clés des cases sont uniques et bien formées. */
	for (size_t i = 0; i < mh_legal_cases_n; i++) {
		const mh_legal_case *c = &mh_legal_cases[i];
		CHECK(strlen(c->cle) <= MH_LEGAL_CLE_MAX && strspn(c->cle, "abcdefghijklmnopqrstuvwxyz_") == strlen(c->cle));
		CHECK(mh_legal_case_trouver(c->cle, strlen(c->cle)) == c);
		CHECK((c->type == MH_LEGAL_CHOIX) == (c->options != nullptr));
	}
}

static void remplissage(void)
{
	/* Mentions légales vides : les 8 cases saisies manquent, les 2 automatiques aussi ; le délégué
	 * à la protection des données, facultatif, ne manque pas. */
	mh_buf r0;
	const char *m = mh_legal_modele(mh_legal_doc_trouver("mentions", 8), "fr");
	mh_buf h;
	mh_legal_bilan b;
	table vide = {0};
	rendre(m, "fr", &vide, &h, &b);
	CHECK(b.n_manquantes == 8);
	CHECK(!strcmp(b.manquantes[0], "nom_du_hub") && !strcmp(b.manquantes[1], "organisation"));
	CHECK(h.data && strstr(h.data, "[Adresse du siège]"));
	mh_buf_free(&h);

	/* Toutes remplies, choix écrit dans la langue, valeur protégée. */
	table t = {{"nom_du_hub", "organisation", "forme_juridique", "siege", "identification", "responsable", "contact",
		    "hebergeur"},
		   {"Hub *essai*", "Réseau <b>Bocage</b>", "association", "1 rue [x](javascript:alert(1))", "aucun",
		    "Camille, présidente", "contact@exemple.invalid", "Hébergeur, Paris"}};
	rendre(m, "fr", &t, &h, &b);
	CHECK(b.n_manquantes == 0 && b.n_inconnues == 0);
	CHECK(h.data && strstr(h.data, "association loi 1901"));
	CHECK(h.data && strstr(h.data, "Hub *essai*")); /* astérisques littéraux, pas d'italique */
	CHECK(h.data && strstr(h.data, "&lt;b&gt;Bocage&lt;/b&gt;"));
	CHECK(h.data && !strstr(h.data, "href"));
	CHECK(mh_legal_html_refus(h.data, h.len) == nullptr);
	mh_buf_free(&h);
	rendre(mh_legal_modele(mh_legal_doc_trouver("mentions", 8), "en"), "en", &t, &h, &b);
	CHECK(h.data && strstr(h.data, "non-profit association"));
	mh_buf_free(&h);

	/* Délégué à la protection des données : case facultative des mentions légales. Vide, le texte
	 * reste publiable et dit « non désigné » ; remplie, il écrit sa valeur (protégée). */
	const mh_legal_case *dpo = mh_legal_case_trouver("dpo", 3);
	CHECK(dpo && dpo->vide_fr && dpo->vide_en && !strcmp(dpo->vide_fr, "non désigné") && !strcmp(dpo->vide_en, "not appointed"));
	CHECK(strstr(m, "{{dpo}}") != nullptr);
	CHECK(strstr(mh_legal_modele(mh_legal_doc_trouver("mentions", 8), "en"), "{{dpo}}") != nullptr);
	rendre(m, "fr", &t, &h, &b);
	CHECK(b.n_manquantes == 0 && h.data && strstr(h.data, "Délégué à la protection des données : non désigné."));
	mh_buf_free(&h);
	rendre(mh_legal_modele(mh_legal_doc_trouver("mentions", 8), "en"), "en", &t, &h, &b);
	CHECK(b.n_manquantes == 0 && h.data && strstr(h.data, "Data protection officer: not appointed."));
	mh_buf_free(&h);
	table avec = {{"dpo"}, {"Jeanne Martin, dpo@exemple.invalid"}};
	mh_buf_init(&r0, 0);
	CHECK(mh_legal_remplir("{{dpo}}", 7, "fr", val, &avec, &r0, &b) == 0);
	CHECK(b.n_manquantes == 0 && r0.data && !strcmp(r0.data, "Jeanne Martin\\, dpo\\@exemple\\.invalid"));
	mh_buf_free(&r0);
	/* Les autres cases saisies restent obligatoires. */
	for (size_t i = 0; i < mh_legal_cases_n; i++) {
		const mh_legal_case *c = &mh_legal_cases[i];
		CHECK((c->vide_fr == nullptr) == (c->vide_en == nullptr));
		CHECK(!strcmp(c->cle, "dpo") || c->vide_fr == nullptr);
	}

	/* Choix inconnu stocké : la case reste à remplir. */
	table mauvais = {{"forme_juridique"}, {"autre"}};
	mh_buf r;
	mh_buf_init(&r, 0);
	CHECK(mh_legal_remplir("{{forme_juridique}}", 19, "fr", val, &mauvais, &r, &b) == 0);
	CHECK(b.n_manquantes == 1 && r.data && !strcmp(r.data, "\\[Forme juridique\\]"));
	mh_buf_free(&r);

	/* Clés inconnues gardées telles quelles ; accolades mal formées recopiées. */
	const char *x = "a {{inconnue}} {{ organisation}} {{}} {{x {{organisation}";
	mh_buf_init(&r, 0);
	CHECK(mh_legal_remplir(x, strlen(x), "fr", val, &vide, &r, &b) == 0);
	CHECK(b.n_inconnues == 1 && !strcmp(b.inconnues[0], "inconnue") && b.n_manquantes == 0);
	CHECK(r.data && !strcmp(r.data, x));
	mh_buf_free(&r);
	/* Doublons comptés une fois. */
	mh_buf_init(&r, 0);
	CHECK(mh_legal_remplir("{{siege}}{{siege}}{{zz}}{{zz}}", 30, "fr", val, &vide, &r, &b) == 0);
	CHECK(b.n_manquantes == 1 && b.n_inconnues == 1);
	mh_buf_free(&r);
	/* Plus de 64 clés inconnues distinctes : le reste est compté, pas écrit. */
	mh_buf big;
	mh_buf_init(&big, 0);
	for (int i = 0; i < 70; i++)
		mh_buf_putf(&big, "{{k%c%c}}", 'a' + i / 26, 'a' + i % 26);
	mh_buf_init(&r, 0);
	CHECK(mh_legal_remplir(big.data, big.len, "fr", val, &vide, &r, &b) == 0);
	CHECK(b.n_inconnues == MH_LEGAL_CASES_MAX && b.en_trop == 6);
	mh_buf_free(&r);
	mh_buf_free(&big);
	/* Clé de 40 octets acceptée, 41 refusée. */
	char k41[64];
	memset(k41, 'a', sizeof k41);
	snprintf(k41, sizeof k41, "{{%.*s}}", 41, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	mh_buf_init(&r, 0);
	CHECK(mh_legal_remplir(k41, strlen(k41), "fr", val, &vide, &r, &b) == 0 && b.n_inconnues == 0);
	mh_buf_free(&r);
	snprintf(k41, sizeof k41, "{{%.*s}}", 40, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
	mh_buf_init(&r, 0);
	CHECK(mh_legal_remplir(k41, strlen(k41), "fr", val, &vide, &r, &b) == 0 && b.n_inconnues == 1);
	mh_buf_free(&r);
	/* Tampon plafonné : erreur rendue. */
	mh_buf_init(&r, 4);
	CHECK(mh_legal_remplir(m, strlen(m), "fr", val, &t, &r, &b) == -1);
	mh_buf_free(&r);
}

static void controles(void)
{
	CHECK(mh_legal_texte_refus("# Titre\n\n\tTexte é", strlen("# Titre\n\n\tTexte é")) == nullptr);
	CHECK(mh_legal_texte_refus("a <b>", 5) != nullptr);
	CHECK(mh_legal_texte_refus("a\rb", 3) != nullptr);
	CHECK(mh_legal_texte_refus("a\0b", 3) != nullptr);
	CHECK(mh_legal_texte_refus("\xC3", 1) != nullptr);
	CHECK(mh_legal_texte_refus("\xED\xA0\x80", 3) != nullptr); /* demi-paire UTF-16 */
	CHECK(mh_legal_texte_refus("\xE0\x80\x80", 3) != nullptr); /* forme trop longue */
	CHECK(mh_legal_texte_refus("\xF4\x90\x80\x80", 4) != nullptr);
	CHECK(mh_legal_texte_refus("\xF0\x9F\x98\x80", 4) == nullptr);
	static char gros[MH_LEGAL_TEXTE_MAX + 1];
	memset(gros, 'a', sizeof gros);
	CHECK(mh_legal_texte_refus(gros, MH_LEGAL_TEXTE_MAX) == nullptr);
	CHECK(mh_legal_texte_refus(gros, MH_LEGAL_TEXTE_MAX + 1) != nullptr);

	const mh_legal_case *org = mh_legal_case_trouver("organisation", 12),
			    *forme = mh_legal_case_trouver("forme_juridique", 15),
			    *jours = mh_legal_case_trouver("conservation_jours", 18);
	CHECK(org && forme && jours);
	CHECK(mh_legal_valeur_refus(org, "Réseau Bocage", 14) == nullptr);
	CHECK(mh_legal_valeur_refus(org, "a\nb", 3) != nullptr);
	CHECK(mh_legal_valeur_refus(org, "a<b", 3) != nullptr);
	CHECK(mh_legal_valeur_refus(org, "a{{b}}", 6) != nullptr);
	CHECK(mh_legal_valeur_refus(org, gros, MH_LEGAL_VALEUR_MAX) == nullptr);
	CHECK(mh_legal_valeur_refus(org, gros, MH_LEGAL_VALEUR_MAX + 1) != nullptr);
	CHECK(mh_legal_valeur_refus(forme, "entreprise", 10) == nullptr);
	CHECK(mh_legal_valeur_refus(forme, "entrepris", 9) != nullptr);
	CHECK(mh_legal_valeur_refus(forme, "", 0) == nullptr);
	CHECK(mh_legal_valeur_refus(jours, "12", 2) != nullptr);
	CHECK(mh_legal_valeur_refus(nullptr, "x", 1) != nullptr);

	/* HTML : liens et images. */
	const char *ok[] = {"[a](https://exemple.invalid)", "[a](http://x)", "[a](mailto:x@y)", "[a](#ancre)"};
	const char *ko[] = {"[a](javascript:alert(1))", "[a](JAVASCRIPT:x)", "[a](java&#115;cript:x)",
			    "[a](data:text/html,x)", "![i](https://x/p.png)", "[a](/relatif)", "[a](//x)", "[a]\n\n[a]: vbscript:x",
			    /* Contrôle prudent : le texte « href="… » écrit tel quel (markdown.c, comme
			     * pulldown-cmark, n'échappe pas les guillemets du texte) est refusé aussi. */
			    "texte href=\"javascript:x\" écrit"};
	for (size_t i = 0; i < sizeof ok / sizeof *ok; i++) {
		mh_buf h;
		mh_buf_init(&h, 0);
		CHECK(mh_markdown_html(ok[i], strlen(ok[i]), &h) == 0);
		CHECK(mh_legal_html_refus(h.data, h.len) == nullptr);
		mh_buf_free(&h);
	}
	for (size_t i = 0; i < sizeof ko / sizeof *ko; i++) {
		mh_buf h;
		mh_buf_init(&h, 0);
		CHECK(mh_markdown_html(ko[i], strlen(ko[i]), &h) == 0);
		CHECK(mh_legal_html_refus(h.data, h.len) != nullptr);
		mh_buf_free(&h);
	}
}

/* Le modèle « Cookies » décrit le vrai cookie du hub : même nom que celui que pose la connexion
 * (comptes.c, mh_set_cookie), durée d'un an, attributs ; et ne prétend plus qu'il n'y en a aucun. */
static void cookie(void)
{
	CHECK(!strcmp(MH_LEGAL_COOKIE, MH_SESSION_COOKIE));
	for (size_t i = 0; i < mh_legal_docs_n; i++) {
		const mh_legal_doc *d = &mh_legal_docs[i];
		if (strcmp(d->genre, "cookies") != 0)
			continue;
		const char *fr = mh_legal_modele(d, "fr"), *en = mh_legal_modele(d, "en");
		CHECK(strstr(fr, "`" MH_SESSION_COOKIE "`") && strstr(en, "`" MH_SESSION_COOKIE "`"));
		CHECK(strstr(fr, "un an au plus") && strstr(en, "one year at most"));
		CHECK(strstr(fr, "HttpOnly") && strstr(fr, "SameSite=Strict") && strstr(en, "HttpOnly"));
		CHECK(strstr(fr, "strictement nécessaire") && strstr(en, "strictly necessary"));
		CHECK(!strstr(fr, "aucun cookie et") && !strstr(en, "sets no cookie and"));
		mh_buf h;
		mh_buf_init(&h, 0);
		CHECK(mh_markdown_html(fr, strlen(fr), &h) == 0 && h.data &&
		      strstr(h.data, "<code>" MH_SESSION_COOKIE "</code>"));
		mh_buf_free(&h);
	}
}

int main(void)
{
	cookie();
	modeles();
	remplissage();
	controles();
	printf("test_legal : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
