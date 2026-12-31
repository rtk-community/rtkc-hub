/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Gabarit Vigie des pages publiques. Voir publiques_vigie.h. Le balisage reprend celui du
 * dessin des pages publiques, caractère pour caractère.
 */
#include "publiques_vigie.h"

#include <string.h>
#include <time.h>

#define MONO MH_PUBV_MONO
#define DISP MH_PUBV_DISP
#define TEXTE_MAX ((size_t)4000)

static const struct {
	const char *chemin, *fr, *en;
} PAGES[MH_PUBV_N] = {
	[MH_PUBV_ETAT] = {"/etat", "État", "Status"},
	[MH_PUBV_COUVERTURE] = {"/couverture", "Couverture", "Coverage"},
	[MH_PUBV_RECEPTEURS] = {"/recepteurs", "Récepteurs compatibles", "Compatible receivers"},
	[MH_PUBV_BILAN] = {"/bilan", "Bilan", "Yearly report"},
	[MH_PUBV_ROVER] = {"/rover", "Application Rover", "Rover app"},
	[MH_PUBV_AIDE] = {"/aide", "Aide", "Help"},
	[MH_PUBV_VIE_PRIVEE] = {"/vie-privee", "Vie privée", "Privacy"},
};

const char *mh_pubv_chemin(mh_pubv_page p)
{
	return (unsigned)p < MH_PUBV_N ? PAGES[p].chemin : "/";
}

const char *mh_pubv_nom_menu(mh_pubv_page p, mh_pub_langue l)
{
	if ((unsigned)p >= MH_PUBV_N)
		return "";
	return l == MH_PUB_EN ? PAGES[p].en : PAGES[p].fr;
}

const char *mh_pubv_code(mh_pub_langue l)
{
	return l == MH_PUB_EN ? "en" : "fr";
}

static const char *L(mh_pub_langue l, const char *fr, const char *en)
{
	return l == MH_PUB_EN ? en : fr;
}

static void esc(mh_buf *b, const char *s)
{
	mh_pub_html(b, s, TEXTE_MAX, false);
}

static const char *nom_hub(const mh_pubv_cadre *c)
{
	if (c->nom == nullptr)
		return "RTKC Hub";
	for (const char *s = c->nom; *s != 0; s++)
		if (*s != ' ' && *s != '\t')
			return c->nom;
	return "RTKC Hub";
}

void mh_pubv_tete(mh_buf *b, const mh_pubv_cadre *c)
{
	mh_pub_langue l = c->langue == MH_PUB_EN ? MH_PUB_EN : MH_PUB_FR;
	const char *code = mh_pubv_code(l), *autre = l == MH_PUB_EN ? "fr" : "en";
	const char *nom = nom_hub(c);
	mh_buf_putf(b,
		    "<!doctype html>\n<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->\n<html lang=\"%s\">\n<head>\n"
		    "<meta charset=\"utf-8\">\n<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
		    "<meta name=\"color-scheme\" content=\"light dark\">\n<title>",
		    code);
	esc(b, c->titre != nullptr ? c->titre : mh_pubv_nom_menu(c->page, l));
	mh_buf_puts(b, " — ");
	esc(b, nom);
	mh_buf_puts(b, "</title>\n<link rel=\"stylesheet\" href=\"/vigie/publiques.css\">\n");
	if (c->tete != nullptr)
		mh_buf_puts(b, c->tete);
	mh_buf_puts(b, "</head>\n<body>\n<div class=\"app\">\n");
	mh_buf_putf(b, "<a class=\"skip\" href=\"#contenu\">%s</a>\n", L(l, "Aller au contenu", "Skip to content"));
	mh_buf_puts(b, "<header class=\"top\"><div class=\"wrap\"><div class=\"bar\">\n<svg role=\"img\" aria-label=\"");
	esc(b, nom);
	mh_buf_puts(b, "\" width=\"38\" height=\"38\" viewBox=\"0 0 36 36\" style=\"flex:none\"><rect width=\"36\" height=\"36\" "
		       "rx=\"10\" style=\"fill:var(--ink)\"/><circle cx=\"18\" cy=\"21\" r=\"3\" style=\"fill:var(--bg)\"/><path "
		       "d=\"M11 21a7 7 0 0 1 14 0M6.5 21a11.5 11.5 0 0 1 23 0\" fill=\"none\" style=\"stroke:var(--bg)\" "
		       "stroke-width=\"2.4\" stroke-linecap=\"round\"/></svg>\n");
	mh_buf_putf(b,
		    "<div style=\"flex:1 1 0;min-width:0\"><div style=\"font-size:11px;font-weight:600;letter-spacing:.14em;"
		    "text-transform:uppercase;color:var(--mut)\">%s</div>\n<div class=\"nm\" style=\"font-family:" DISP
		    ";font-weight:600;letter-spacing:-.01em\">",
		    L(l, "Réseau RTK ouvert", "Open RTK network"));
	esc(b, nom);
	mh_buf_putf(b, "</div></div>\n<a class=\"lang\" href=\"%s?lang=%s", mh_pubv_chemin(c->page), autre);
	if (c->suite != nullptr)
		esc(b, c->suite);
	mh_buf_putf(b, "\" hreflang=\"%s\" lang=\"%s\">%s</a>\n</div>\n", autre, autre, L(l, "English", "Français"));
	mh_buf_putf(b, "<nav class=\"pnav\" aria-label=\"%s\">", L(l, "Pages publiques", "Public pages"));
	for (unsigned p = 0; p < MH_PUBV_N; p++) {
		if (p != (unsigned)c->page && (c->allumees & (1u << p)) == 0)
			continue; /* page éteinte : pas de lien vers une adresse qui répond 404 */
		mh_buf_putf(b, "<a href=\"%s?lang=%s\"%s>%s</a>", PAGES[p].chemin, code,
			    p == (unsigned)c->page ? " aria-current=\"page\"" : "", mh_pubv_nom_menu((mh_pubv_page)p, l));
	}
	mh_buf_puts(b, "</nav></div></header>\n<main class=\"main wrap\" id=\"contenu\">\n");
}

static const char *const MOIS_FR[12] = {"janv.", "févr.", "mars", "avr.", "mai", "juin",
					 "juil.", "août", "sept.", "oct.", "nov.", "déc."};
static const char *const MOIS_EN[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
					 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

static bool heure_locale(int64_t unix, struct tm *tm)
{
	time_t t = (time_t)unix;
	return unix > 0 && unix < INT64_C(253402300799) && localtime_r(&t, tm) != nullptr;
}

void mh_pubv_heure(mh_buf *b, mh_pub_langue l, int64_t unix, int64_t ref_unix, bool jour)
{
	struct tm tm, ref;
	if (!heure_locale(unix, &tm))
		return;
	bool autre_jour = jour && (!heure_locale(ref_unix, &ref) || ref.tm_year != tm.tm_year || ref.tm_yday != tm.tm_yday);
	if (!autre_jour)
		mh_buf_putf(b, "%02d:%02d", tm.tm_hour, tm.tm_min);
	else if (l == MH_PUB_EN)
		mh_buf_putf(b, "%d %s", tm.tm_mday, MOIS_EN[tm.tm_mon]);
	else
		mh_buf_putf(b, "le %d %s", tm.tm_mday, MOIS_FR[tm.tm_mon]);
}

void mh_pubv_date(mh_buf *b, mh_pub_langue l, int64_t unix, const char *repli)
{
	struct tm tm;
	if (!heure_locale(unix, &tm))
		mh_buf_puts(b, repli);
	else
		mh_buf_putf(b, "%d %s %d", tm.tm_mday, l == MH_PUB_EN ? MOIS_EN[tm.tm_mon] : MOIS_FR[tm.tm_mon], tm.tm_year + 1900);
}

void mh_pubv_periode(mh_buf *b, mh_pub_langue l, int64_t debut, int64_t fin)
{
	struct tm d, f;
	if (!heure_locale(debut, &d) || !heure_locale(fin, &f))
		return;
	const char *const *mois = l == MH_PUB_EN ? MOIS_EN : MOIS_FR;
	mh_buf_putf(b, "%s %d %s", L(l, "du", "from"), d.tm_mday, mois[d.tm_mon]);
	if (d.tm_year != f.tm_year)
		mh_buf_putf(b, " %d", d.tm_year + 1900);
	mh_buf_putf(b, " %s %d %s %d", L(l, "au", "to"), f.tm_mday, mois[f.tm_mon], f.tm_year + 1900);
}

void mh_pubv_pied(mh_buf *b, const mh_pubv_cadre *c)
{
	mh_pub_langue l = c->langue == MH_PUB_EN ? MH_PUB_EN : MH_PUB_FR;
	const char *code = mh_pubv_code(l);
	mh_buf_puts(b, "\n<footer class=\"pf\"><span>");
	struct tm tm;
	if (heure_locale(c->releve_unix, &tm)) {
		if (l == MH_PUB_EN)
			mh_buf_putf(b, "Reading of %d %s %d at %02d:%02d. ", tm.tm_mday, MOIS_EN[tm.tm_mon], tm.tm_year + 1900,
				    tm.tm_hour, tm.tm_min);
		else
			mh_buf_putf(b, "Relevé du %d %s %d à %02d:%02d. ", tm.tm_mday, MOIS_FR[tm.tm_mon], tm.tm_year + 1900,
				    tm.tm_hour, tm.tm_min);
	}
	mh_buf_puts(b, L(l, "Cette page ne montre aucune donnée personnelle.", "This page shows no personal data."));
	/* « Vie privée » et « Mentions légales » (texte publié par l'administrateur, Système › Textes
	 * légaux, montré sous l'ancre #mentions) : la page Vie privée Vigie. Ces liens ne sont écrits
	 * que quand elle est allumée : éteinte, /vie-privee répond 404 (page « fonction éteinte »), et
	 * « Espace des opérateurs » : la connexion du
	 * back-office Vigie. Avant eux, sur chaque page : la licence et le code source de la version
	 * servie (AGPL-3.0, article 13 ; /source, routes_static.c). */
	mh_buf_putf(b, "</span>\n<span>%s · <a href=\"/source\">%s</a></span>\n<span>",
		    L(l, "Logiciel libre, licence AGPL-3.0", "Free software, AGPL-3.0 licence"), L(l, "Code source", "Source code"));
	bool legal = (c->allumees & (1u << MH_PUBV_VIE_PRIVEE)) != 0;
	if (legal)
		mh_buf_putf(b, "<a href=\"/vie-privee?lang=%s\">%s</a> · <a href=\"/vie-privee?lang=%s#mentions\">%s</a>", code,
			    L(l, "Vie privée", "Privacy"), code, L(l, "Mentions légales", "Legal notice"));
	if (!c->sans_operateurs)
		mh_buf_putf(b, "%s<a href=\"/vigie/connexion.html\">%s</a>", legal ? " · " : "",
			    L(l, "Espace des opérateurs", "Operator sign-in"));
	mh_buf_puts(b, "</span></footer>\n");
	if (c->apres_pied != nullptr && c->apres_pied[0] != 0) {
		mh_buf_puts(b, "<!-- vigie:ajouts -->\n");
		mh_buf_puts(b, c->apres_pied);
		mh_buf_puts(b, "\n");
	}
	mh_buf_puts(b, "</main></div>\n</body>\n</html>\n");
}

/* ---------------------------------------------------------------- briques */

static const struct {
	const char *nom, *chemins;
} ICONES[] = {
	{"check", "<circle cx=\"12\" cy=\"12\" r=\"9\"/><path d=\"m8 12.5 2.8 2.8L16.2 9.5\"/>"},
	{"warn", "<path d=\"M12 3.5 22 20H2z\"/><path d=\"M12 10v4.5M12 17.2v.3\"/>"},
	{"stop", "<path d=\"M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z\"/><path d=\"m9 9 6 6M15 9l-6 6\"/>"},
	{"clock", "<circle cx=\"12\" cy=\"12\" r=\"9\"/><path d=\"M12 7v5l3.500 2\"/>"},
	{"pin", "<circle cx=\"12\" cy=\"12\" r=\"3\"/><path d=\"M12 2v4M12 18v4M2 12h4M18 12h4\"/>"},
	{"antenna", "<path d=\"M12 21V11\"/><circle cx=\"12\" cy=\"9\" r=\"2\"/><path d=\"M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 "
		    "0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13\"/><path d=\"M8 21h8\"/>"},
	{"chip", "<rect x=\"6\" y=\"6\" width=\"12\" height=\"12\" rx=\"2\"/><path d=\"M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 "
		 "18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5\"/>"},
	{"flux", "<path d=\"M3 12h4l2.5-7 5 14 2.5-7h4\"/>"},
	{"disk", "<ellipse cx=\"12\" cy=\"6\" rx=\"7.5\" ry=\"3\"/><path d=\"M4.5 6v12c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3V6\"/>"
		 "<path d=\"M4.5 12c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3\"/>"},
	{"user", "<circle cx=\"12\" cy=\"8.500\" r=\"3.500\"/><path d=\"M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500\"/>"},
	{"cast", "<path d=\"M12 20V12\"/><path d=\"M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0\"/>"},
	{"plus", "<path d=\"M12 5v14M5 12h14\"/>"},
};

/* Icône du générateur (gen.ico) : taille, couleur du trait, épaisseur. */
static void icone(mh_buf *b, const char *nom, int taille, const char *couleur, const char *trait)
{
	const char *ch = ICONES[0].chemins;
	for (size_t i = 0; i < sizeof ICONES / sizeof ICONES[0]; i++)
		if (strcmp(ICONES[i].nom, nom) == 0)
			ch = ICONES[i].chemins;
	mh_buf_putf(b,
		    "<svg aria-hidden=\"true\" width=\"%d\" height=\"%d\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"%s\" "
		    "stroke-width=\"%s\" stroke-linecap=\"round\" stroke-linejoin=\"round\" style=\"flex:none\">%s</svg>",
		    taille, taille, couleur, trait, ch);
}

void mh_pubv_entete(mh_buf *b, const char *titre, const char *texte, const char *droite)
{
	mh_buf_putf(b, "<div class=\"ph\"><div><h1>%s</h1><p>%s</p></div>", titre, texte);
	if (droite != nullptr && droite[0] != 0) /* rien à droite : pas de bloc vide */
		mh_buf_putf(b, "<div style=\"display:flex;gap:10px;flex-wrap:wrap;align-items:center\">%s</div>", droite);
	mh_buf_puts(b, "</div>");
}

void mh_pubv_panneau(mh_buf *b, const char *icon, const char *titre, const char *meta, const char *classe)
{
	mh_buf_putf(b, "<section class=\"p %s\"><div style=\"display:flex;align-items:center;gap:10px;margin-bottom:18px\">"
		       "<span style=\"color:var(--mut);display:flex\">",
		    classe != nullptr ? classe : "");
	icone(b, icon, 18, "currentColor", "1.7");
	mh_buf_putf(b, "</span><h2 style=\"margin:0;font-family:" DISP ";font-size:18px;font-weight:600;letter-spacing:-.01em\">%s</h2>",
		    titre);
	if (meta != nullptr && meta[0] != 0) {
		mh_buf_puts(b, "<span style=\"margin-left:auto;font-family:" MONO ";font-size:12px;color:var(--mut);text-align:right\">");
		esc(b, meta);
		mh_buf_puts(b, "</span>");
	}
	mh_buf_puts(b, "</div>");
}

static const struct {
	const char *col, *texte, *icone, *classe, *rayon;
} TONS[4] = {
	[MH_PUBV_OK] = {"var(--ok)", "var(--okt)", "check", "", "50%"},
	[MH_PUBV_WARN] = {"var(--warn)", "var(--warnt)", "warn", "hw", "2px"},
	[MH_PUBV_ERR] = {"var(--err)", "var(--errt)", "stop", "he", "2px"},
	[MH_PUBV_MUT] = {"var(--ink2)", "var(--ink2)", "clock", "", "2px"},
};

void mh_pubv_pastille(mh_buf *b, mh_pubv_ton t, const char *texte)
{
	unsigned k = (unsigned)t < 4 ? (unsigned)t : MH_PUBV_MUT;
	mh_buf_putf(b,
		    "<span style=\"display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;"
		    "border:1px solid color-mix(in srgb,%s 33%%,transparent);background:color-mix(in srgb,%s 10%%,transparent);"
		    "color:%s;font-size:12.500px;font-weight:600;white-space:nowrap\">",
		    TONS[k].col, TONS[k].col, TONS[k].texte);
	icone(b, TONS[k].icone, 14, TONS[k].col, "2");
	esc(b, texte);
	mh_buf_puts(b, "</span>");
}

void mh_pubv_point(mh_buf *b, mh_pubv_ton t, const char *texte)
{
	unsigned k = (unsigned)t < 4 ? (unsigned)t : MH_PUBV_MUT;
	mh_buf_putf(b,
		    "<span style=\"display:inline-flex;align-items:center;white-space:nowrap;gap:7px;font-size:13px;color:var(--ink)\">"
		    "<span class=\"%s\" aria-hidden=\"true\" style=\"flex:none;width:10px;height:10px;border-radius:%s;background:%s\">"
		    "</span>",
		    TONS[k].classe, TONS[k].rayon, k == MH_PUBV_MUT ? "var(--mut)" : TONS[k].col);
	esc(b, texte);
	mh_buf_puts(b, "</span>");
}

void mh_pubv_kpi(mh_buf *b, const char *libelle, const char *valeur, const char *unite, const char *sous)
{
	mh_buf_puts(b, "<div style=\"display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;"
		       "background:var(--p2);min-width:0\"><span style=\"font-size:12.5px;color:var(--mut)\">");
	esc(b, libelle);
	mh_buf_puts(b, "</span><div style=\"display:flex;align-items:baseline;gap:6px;flex-wrap:wrap\"><span class=\"kpi\" "
		       "style=\"font-family:" MONO ";font-weight:500;letter-spacing:-.02em;line-height:1\">");
	esc(b, valeur);
	mh_buf_puts(b, "</span><span style=\"font-size:13px;color:var(--ink2)\">");
	esc(b, unite);
	mh_buf_puts(b, "</span></div><span style=\"font-size:12px;color:var(--mut)\">");
	esc(b, sous);
	mh_buf_puts(b, "</span></div>");
}

void mh_pubv_tableau(mh_buf *b, const char *legende, const char *const *tetes, size_t n, unsigned min_px)
{
	mh_buf_puts(b, "<div class=\"tbl\" tabindex=\"0\" role=\"region\" aria-label=\"");
	esc(b, legende);
	mh_buf_putf(b, "\"><table style=\"min-width:%upx\"><caption style=\"position:absolute;width:1px;height:1px;"
		       "overflow:hidden;clip-path:inset(50%%)\">",
		    min_px);
	esc(b, legende);
	mh_buf_puts(b, "</caption><thead><tr>");
	for (size_t i = 0; i < n; i++) {
		mh_buf_puts(b, "<th scope=\"col\">");
		esc(b, tetes[i]);
		mh_buf_puts(b, "</th>");
	}
	mh_buf_puts(b, "</tr></thead><tbody>");
}

void mh_pubv_tableau_fin(mh_buf *b)
{
	mh_buf_puts(b, "</tbody></table></div>");
}

void mh_pubv_kv(mh_buf *b, const char *cle, const char *valeur)
{
	mh_buf_puts(b, "<div style=\"display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;"
		       "border-top:1px solid var(--line)\"><span style=\"font-size:13px;color:var(--mut)\">");
	esc(b, cle);
	mh_buf_puts(b, "</span><span style=\"font-family:" MONO ";font-size:13.500px;color:var(--ink);text-align:right\">");
	esc(b, valeur);
	mh_buf_puts(b, "</span></div>");
}

void mh_pubv_vide(mh_buf *b, mh_pub_langue l, const char *phrase, const char *classe)
{
	/* Le dessin montre ce panneau à part (« gabarit ») ; la page ne le montre qu'à la place des
	 * données absentes, sans la mention « gabarit ». */
	mh_pubv_panneau(b, "clock", L(l, "Rien à montrer pour le moment", "Nothing to show for now"), nullptr, classe);
	mh_buf_puts(b, "<p style=\"margin:0;font-size:14.5px;color:var(--ink2)\">");
	esc(b, phrase);
	mh_buf_puts(b, "</p></section>");
}
