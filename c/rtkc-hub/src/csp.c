/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Politique de sécurité de contenu et en-têtes de protection du navigateur (voir csp.h).
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>

#include "b64.h"
#include "csp.h"

#include "mh_common.h"

/* ---- relevé d'une page ---- */

static bool blanc(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static char minuscule(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool lettre(char c)
{
	c = minuscule(c);
	return c >= 'a' && c <= 'z';
}

/* Les `n` octets de `p` sont-ils `lit`, sans tenir compte de la casse ASCII ? */
static bool est(const char *p, size_t n, const char *lit)
{
	if (strlen(lit) != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (minuscule(p[i]) != lit[i])
			return false;
	return true;
}

/* Position de la balise fermante « </nom » (suivie d'un blanc, de « / » ou de « > ») à partir de
 * `de`, ou `n` si elle manque. */
static size_t fermante(const char *h, size_t n, size_t de, const char *nom)
{
	size_t l = strlen(nom);
	for (size_t i = de; i < n; i++) {
		if (h[i] != '<' || n - i < l + 3 || h[i + 1] != '/')
			continue;
		if (!est(h + i + 2, l, nom))
			continue;
		char s = h[i + 2 + l];
		if (blanc(s) || s == '/' || s == '>')
			return i;
	}
	return n;
}

/* La valeur d'attribut porte-t-elle une référence de caractère (« &amp; », « &#39; »…) ? Le
 * navigateur compare l'empreinte de la valeur une fois ces références traduites : une valeur qui
 * en porte n'a pas d'empreinte sûre ici. Un « & » suivi d'autre chose (« a&&b ») reste tel quel. */
static bool reference(const char *v, size_t n)
{
	for (size_t i = 0; i + 1 < n; i++)
		if (v[i] == '&' && (lettre(v[i + 1]) || (v[i + 1] >= '0' && v[i + 1] <= '9') || v[i + 1] == '#'))
			return true;
	return false;
}

/* Source CSP « 'sha256-…' » des `n` octets de `d`, ajoutée à `liste` si elle n'y est pas. */
static void ajouter(char liste[][MH_CSP_SRC_MAX], size_t *compte, size_t max, const char *d, size_t n, bool *deborde)
{
	unsigned char h[EVP_MAX_MD_SIZE];
	unsigned int hl = 0;
	/* EVP_Digest refuse un pointeur nul même pour 0 octet. */
	if (EVP_Digest(n ? d : "", n, h, &hl, EVP_sha256(), nullptr) != 1 || hl != 32) {
		*deborde = true;
		return;
	}
	char src[MH_CSP_SRC_MAX];
	static_assert(sizeof "'sha256-" - 1 + 43 + 1 + 1 + 1 <= MH_CSP_SRC_MAX);
	size_t o = sizeof "'sha256-" - 1;
	memcpy(src, "'sha256-", o);
	o += mh_b64_encode(MH_B64_STD, h, 32, src + o); /* 43 caractères, sans bourrage */
	src[o++] = '='; /* 32 octets : un caractère de bourrage */
	src[o++] = '\'';
	src[o] = '\0';
	for (size_t i = 0; i < *compte; i++)
		if (!strcmp(liste[i], src))
			return;
	if (*compte >= max) {
		*deborde = true;
		return;
	}
	memcpy(liste[*compte], src, o + 1);
	(*compte)++;
}

void mh_csp_scan(const char *h, size_t n, mh_csp_page *out)
{
	memset(out, 0, sizeof *out);
	size_t i = 0;
	while (i < n) {
		if (h[i] != '<') {
			i++;
			continue;
		}
		if (n - i >= 4 && !memcmp(h + i, "<!--", 4)) {
			/* Commentaire : jusqu'à « --> » (ou la fin de la page). */
			size_t j = i + 4;
			while (j + 3 <= n && memcmp(h + j, "-->", 3) != 0)
				j++;
			i = j + 3 <= n ? j + 3 : n;
			continue;
		}
		if (i + 1 >= n || !lettre(h[i + 1])) {
			/* Balise fermante, déclaration, ou « < » de texte : rien à relever. */
			i++;
			continue;
		}
		/* Balise ouvrante : nom, puis attributs. */
		size_t nom = i + 1, j = nom;
		while (j < n && !blanc(h[j]) && h[j] != '/' && h[j] != '>')
			j++;
		size_t nom_len = j - nom;
		bool a_src = false;
		while (j < n && h[j] != '>') {
			if (blanc(h[j]) || h[j] == '/') {
				j++;
				continue;
			}
			size_t an = j;
			while (j < n && !blanc(h[j]) && h[j] != '/' && h[j] != '>' && (h[j] != '=' || j == an))
				j++;
			size_t an_len = j - an;
			while (j < n && blanc(h[j]))
				j++;
			const char *val = nullptr;
			size_t val_len = 0;
			if (j < n && h[j] == '=') {
				j++;
				while (j < n && blanc(h[j]))
					j++;
				if (j < n && (h[j] == '"' || h[j] == '\'')) {
					char q = h[j++];
					size_t v = j;
					while (j < n && h[j] != q)
						j++;
					val = h + v;
					val_len = j - v;
					if (j < n)
						j++;
				} else {
					size_t v = j;
					while (j < n && !blanc(h[j]) && h[j] != '>')
						j++;
					val = h + v;
					val_len = j - v;
				}
			}
			if (est(h + an, an_len, "src")) {
				a_src = true;
			} else if (est(h + an, an_len, "style")) {
				if (val && reference(val, val_len))
					out->attr_complexe = true;
				else
					/* Trop de valeurs différentes : plus de liste d'empreintes sûre non plus. */
					ajouter(out->attrs, &out->n_attrs, MH_CSP_MAX_ATTRS, val ? val : "", val_len,
						&out->attr_complexe);
			} else if (an_len > 2 && minuscule(h[an]) == 'o' && minuscule(h[an + 1]) == 'n') {
				bool refuse = !val || reference(val, val_len);
				if (!refuse)
					ajouter(out->gestionnaires, &out->n_gestionnaires, MH_CSP_MAX_GEST, val, val_len,
						&refuse);
				if (refuse)
					out->gest_refuses++;
			}
		}
		if (j < n)
			j++; /* « > » */
		i = j;
		/* Éléments dont le contenu n'est pas du balisage : relevé (script, style) ou sauté. */
		static const char *const BRUTS[] = {"script",  "style",	   "textarea", "title", "xmp",
						    "iframe",  "noembed",  "noframes", "noscript"};
		for (size_t k = 0; k < sizeof BRUTS / sizeof BRUTS[0]; k++) {
			if (!est(h + nom, nom_len, BRUTS[k]))
				continue;
			size_t f = fermante(h, n, i, BRUTS[k]);
			if (f < n && k == 0 && !a_src)
				ajouter(out->scripts, &out->n_scripts, MH_CSP_MAX_BLOCS, h + i, f - i, &out->deborde);
			else if (f < n && k == 1)
				ajouter(out->styles, &out->n_styles, MH_CSP_MAX_BLOCS, h + i, f - i, &out->deborde);
			i = f;
			break;
		}
	}
}

/* ---- politiques ---- */

/* Fin commune à toutes les politiques : pas de cadre dans un autre site, pas de <base> qui
 * détourne les adresses relatives, pas de formulaire envoyé où que ce soit. */
#define FIN "; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"

static void sources(mh_buf *out, const char liste[][MH_CSP_SRC_MAX], size_t n)
{
	for (size_t i = 0; i < n; i++) {
		mh_buf_putc(out, ' ');
		mh_buf_puts(out, liste[i]);
	}
}

void mh_csp_politique(mh_csp_profil p, const mh_csp_page *page, mh_buf *out)
{
	static const mh_csp_page vide;
	if (!page)
		page = &vide;
	mh_buf_puts(out, "default-src 'none'");
	switch (p) {
	case MH_CSP_BACKOFFICE:
	case MH_CSP_ROVER:
	case MH_CSP_AIDE:
	case MH_CSP_VIE_PRIVEE:
		/* Scripts : fichiers du hub et blocs de la page, par leur empreinte. Jamais
		 * 'unsafe-inline' ni 'unsafe-eval'. */
		if (p != MH_CSP_VIE_PRIVEE || page->n_scripts) {
			mh_buf_puts(out, "; script-src");
			if (p != MH_CSP_VIE_PRIVEE)
				mh_buf_puts(out, " 'self'");
			sources(out, page->scripts, page->n_scripts);
		}
		/* Gestionnaires en ligne (onclick, oninput…) : refusés. Seule exception, sur les pages au
		 * contenu fixe : ceux que la page servie porte, permis par l'empreinte de leur texte
		 * exact ('unsafe-hashes' ; aujourd'hui le filtre du sommaire de /aide et /help, écrit dans
		 * le gabarit du hub Rust). Jamais sur le back-office. */
		if (p != MH_CSP_BACKOFFICE && page->n_gestionnaires) {
			mh_buf_puts(out, "; script-src-attr 'unsafe-hashes'");
			sources(out, page->gestionnaires, page->n_gestionnaires);
		} else {
			mh_buf_puts(out, "; script-src-attr 'none'");
		}
		/* Styles : feuilles du hub et blocs <style> de la page, par leur empreinte. style-src
		 * sert aux navigateurs qui ne connaissent pas style-src-elem et style-src-attr. */
		for (int k = 0; k < 2; k++) {
			mh_buf_puts(out, k ? "; style-src-elem" : "; style-src");
			if (p == MH_CSP_BACKOFFICE)
				mh_buf_puts(out, " 'self'");
			sources(out, page->styles, page->n_styles);
			if (!page->n_styles && p != MH_CSP_BACKOFFICE)
				mh_buf_puts(out, " 'none'");
		}
		/* Attributs style="…". Back-office : 'unsafe-inline' pour eux seuls (la page les écrit
		 * par centaines dans ses gabarits JavaScript, avec des valeurs calculées : aucune liste
		 * d'empreintes possible sans réécrire la page ; un attribut style ne peut ni exécuter de
		 * code ni charger hors de img-src). Autres pages : valeurs fixes, permises une à une par
		 * leur empreinte ('unsafe-hashes') ; à défaut d'empreinte sûre, 'unsafe-inline' pour les
		 * attributs seulement, et le démarrage le signale. */
		if (p == MH_CSP_BACKOFFICE || page->attr_complexe) {
			mh_buf_puts(out, "; style-src-attr 'unsafe-inline'");
		} else if (page->n_attrs) {
			mh_buf_puts(out, "; style-src-attr 'unsafe-hashes'");
			sources(out, page->attrs, page->n_attrs);
		} else {
			mh_buf_puts(out, "; style-src-attr 'none'");
		}
		if (p == MH_CSP_BACKOFFICE)
			/* Images : celles du hub ; « data: » parce que Leaflet et ECharts (cartes) en posent
			 * (image vide d'une tuile retirée, pictogrammes), ce qui ne permet ni code ni envoi
			 * de données ; et la seule origine extérieure du hub, les tuiles d'OpenStreetMap. */
			mh_buf_puts(out, "; img-src 'self' data: https://tile.openstreetmap.org; connect-src 'self'"
					 /* Polices : la seule de la charte, servie par le hub lui-même (/polices/). */
					 "; font-src 'self'");
		else if (p == MH_CSP_ROVER)
			mh_buf_puts(out, "; img-src 'self'; connect-src 'self'; manifest-src 'self'; worker-src 'self'");
		else if (p == MH_CSP_AIDE)
			mh_buf_puts(out, "; img-src 'self'");
		break;
	case MH_CSP_SERVICE:
		/* Service worker de la page des rovers : il ne fait que relire les fichiers du hub. */
		mh_buf_puts(out, "; connect-src 'self'");
		break;
	case MH_CSP_VIGIE:
	case MH_CSP_VIGIE_ROVER:
		/* Pages Vigie : aucun bloc <script> ni <style> en ligne, aucun gestionnaire en ligne
		 * (le balisage des pages n'en a pas). Attributs style : 'unsafe-inline' pour eux
		 * seuls, comme le back-office, parce que les scripts des pages écrivent le balisage
		 * des pages, qui en porte partout ; un attribut style ne peut ni exécuter de code ni
		 * charger quoi que ce soit (img-src 'self', rien d'autre). Aucune origine extérieure. */
		mh_buf_puts(out, "; script-src 'self'; script-src-attr 'none'; style-src 'self'; style-src-elem 'self'"
				 "; style-src-attr 'unsafe-inline'; img-src 'self'; connect-src 'self'; font-src 'self'");
		/* Application des rovers : manifeste et service worker, fichiers du hub seulement. La
		 * passerelle des corrections (WebSocket) est sur le hub lui-même : connect-src 'self'. */
		if (p == MH_CSP_VIGIE_ROVER)
			mh_buf_puts(out, "; manifest-src 'self'; worker-src 'self'");
		break;
	case MH_CSP_PAGE_WASM:
		/* Réservé (aucune route) : WebAssembly compilé dans un worker du hub, rien d'autre. */
		mh_buf_puts(out, "; script-src 'self' 'wasm-unsafe-eval'; worker-src 'self'; connect-src 'self'; "
				 "style-src 'self'; img-src 'self'");
		break;
	case MH_CSP_RIEN:
	case MH_CSP_NPROFILS:
		break;
	}
	/* Pages seulement : où le navigateur envoie le rapport d'une violation (csp_releve.h : le hub
	 * n'en garde qu'un compte par jour, sans adresse ni identifiant). */
	if (p != MH_CSP_RIEN && p != MH_CSP_NPROFILS)
		mh_buf_puts(out, "; report-uri " MH_CSP_RAPPORTS_URI);
	mh_buf_puts(out, FIN);
}

char *mh_csp_pour(mh_csp_profil p, const char *html, size_t n, char *avis, size_t na)
{
	if (avis && na)
		avis[0] = '\0';
	/* Le relevé tient 6 Kio d'empreintes : sur le tas, pas sur la pile d'un fil de travail. */
	mh_csp_page *page = calloc(1, sizeof *page);
	if (!page)
		return nullptr;
	mh_csp_scan(html ? html : "", html ? n : 0, page);
	size_t refuses = page->gest_refuses + (p == MH_CSP_BACKOFFICE ? page->n_gestionnaires : 0);
	if (avis && na && (refuses || page->deborde || (page->attr_complexe && p != MH_CSP_BACKOFFICE)))
		snprintf(avis, na, "%zu gestionnaire(s) en ligne refusé(s) par la politique%s%s", refuses,
			 page->deborde ? " ; plus de blocs <script> ou <style> que la politique n'en porte" : "",
			 page->attr_complexe && p != MH_CSP_BACKOFFICE
				 ? " ; attribut style sans empreinte sûre ('unsafe-inline' pour les attributs style)"
				 : "");
	mh_buf b;
	mh_buf_init(&b, 16 * 1024);
	mh_csp_politique(p, page, &b);
	free(page);
	char *s = nullptr;
	if (!mh_buf_failed(&b) && b.data) {
		size_t l;
		s = mh_buf_steal(&b, &l);
	}
	mh_buf_free(&b);
	return s;
}

/* ---- mode et en-têtes ---- */

const char *mh_csp_entete(bool bloquant)
{
	return bloquant ? "content-security-policy" : "content-security-policy-report-only";
}

void mh_csp_page_entete(mh_ctx *c, const char *politique)
{
	mh_resp_header(&c->resp, mh_csp_entete(atomic_load(&c->app->csp_bloquant)),
		       politique ? politique : "default-src 'none'" FIN);
}

void mh_csp_finir(mh_resp *r, bool bloquant)
{
	if (r->status == 101)
		return;
	if (!mh_resp_has_header(r, "x-content-type-options"))
		mh_resp_header(r, "x-content-type-options", "nosniff");
	if (!mh_resp_has_header(r, "x-frame-options"))
		mh_resp_header(r, "x-frame-options", "DENY");
	if (!mh_resp_has_header(r, "referrer-policy"))
		mh_resp_header(r, "referrer-policy", "no-referrer");
	if (!mh_resp_has_header(r, "content-security-policy") &&
	    !mh_resp_has_header(r, "content-security-policy-report-only"))
		mh_resp_header(r, mh_csp_entete(bloquant), "default-src 'none'" FIN);
}
