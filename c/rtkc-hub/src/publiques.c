/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pages publiques du hub (cœur, non branché). Voir publiques.h.
 */
#include "publiques.h"

#include <math.h>
#include <stdlib.h>
#include <time.h>

#include <openssl/rand.h>

/* ---------------------------------------------------------------- réglages */

static const mh_pub_reglage_desc DESC[MH_PUB_NREGLAGES] = {
	[MH_PUB_R_ETAT] = {"pages_publiques.etat", true, 0, 0, 1, 1, "Page « État du service » (/etat)",
			   "“Service status” page (/etat)",
			   "Recommandé : allumée. Elle ne montre que l'état des services et des nombres de stations.",
			   "Recommended: on. It only shows service status and station counts."},
	[MH_PUB_R_COUVERTURE] = {"pages_publiques.couverture", true, 0, 0, 1, 1, "Page « Couverture » (/couverture)",
				 "“Coverage” page (/couverture)",
				 "Recommandé : allumée. Seules les stations dont le propriétaire a donné son accord "
				 "paraissent, avec une position arrondie.",
				 "Recommended: on. Only stations whose owner agreed are listed, with a rounded "
				 "position."},
	[MH_PUB_R_RECEPTEURS] = {"pages_publiques.recepteurs", true, 0, 0, 1, 1,
				 "Page « Récepteurs compatibles » (/recepteurs)",
				 "“Compatible receivers” page (/recepteurs)",
				 "Recommandé : allumée, une fois la liste remplie par l'administrateur.",
				 "Recommended: on, once the administrator has filled in the list."},
	[MH_PUB_R_BILAN] = {"pages_publiques.bilan", true, 0, 0, 1, 1, "Page « Bilan annuel » (/bilan)",
			    "“Yearly report” page (/bilan)",
			    "Recommandé : allumée, une fois le bilan de l'année relu par l'administrateur.",
			    "Recommended: on, once the administrator has reviewed the year's report."},
	[MH_PUB_R_ARRONDI_M] = {"pages_publiques.arrondi_m", false, MH_PUB_ARRONDI_DEFAUT_M, 100, 50000, 1000,
				"Arrondi des positions publiées (mètres)", "Rounding of published positions (metres)",
				"Recommandé : 1000. Assez précis pour situer une station sur une carte, trop peu pour "
				"désigner une maison.",
				"Recommended: 1000. Precise enough to place a station on a map, too coarse to single "
				"out a house."},
	[MH_PUB_R_CACHE_S] = {"pages_publiques.cache_s", false, 60, 5, 3600, 60,
			      "Durée de vie d'une page calculée (secondes)", "Lifetime of a computed page (seconds)",
			      "Recommandé : 60. La base n'est lue qu'une fois par minute et par page, quel que soit "
			      "le nombre de visiteurs.",
			      "Recommended: 60. The database is read once a minute per page, whatever the number of "
			      "visitors."},
	[MH_PUB_R_VISITES_MIN] = {"pages_publiques.visites_par_minute", false, 60, 1, 6000, 60,
				  "Visites permises par adresse et par minute", "Visits allowed per address per minute",
				  "Recommandé : 60. Large pour un visiteur, serré pour un robot.",
				  "Recommended: 60. Generous for a visitor, tight for a robot."},
};

const mh_pub_reglage_desc *mh_pub_reglages_desc(size_t *n)
{
	*n = MH_PUB_NREGLAGES;
	return DESC;
}

void mh_pub_reglages_defaut(mh_pub_reglages *r)
{
	for (size_t i = 0; i < MH_PUB_NREGLAGES; i++)
		r->v[i] = DESC[i].defaut;
}

bool mh_pub_reglage_poser(mh_pub_reglages *r, const char *cle, const char *valeur)
{
	if (cle == nullptr || valeur == nullptr)
		return false;
	for (size_t i = 0; i < MH_PUB_NREGLAGES; i++) {
		if (strcmp(cle, DESC[i].cle) != 0)
			continue;
		unsigned v = 0;
		if (DESC[i].interrupteur) {
			if (strcmp(valeur, "on") == 0)
				v = 1;
			else if (strcmp(valeur, "off") != 0)
				return false;
		} else {
			size_t n = strlen(valeur);
			if (n == 0 || n > 6)
				return false;
			for (size_t k = 0; k < n; k++) {
				if (valeur[k] < '0' || valeur[k] > '9')
					return false;
				v = v * 10 + (unsigned)(valeur[k] - '0');
			}
			if (v < DESC[i].min || v > DESC[i].max)
				return false;
		}
		r->v[i] = v;
		return true;
	}
	return false;
}

/* Réglage ramené dans ses bornes : une structure remplie à la main ne peut pas donner un arrondi
 * nul ou une limite infinie. */
static unsigned reglage(const mh_pub_reglages *r, mh_pub_reglage i)
{
	unsigned v = r->v[i];
	if (DESC[i].interrupteur)
		return v != 0;
	if (v < DESC[i].min)
		return DESC[i].min;
	if (v > DESC[i].max)
		return DESC[i].max;
	return v;
}

/* ---------------------------------------------------------------- demande */

static const struct {
	const char *chemin;
	mh_pub_page page;
	mh_pub_format format;
} CHEMINS[] = {
	{"/etat", MH_PUB_ETAT, MH_PUB_HTML},
	{"/couverture", MH_PUB_COUVERTURE, MH_PUB_HTML},
	{"/couverture.geojson", MH_PUB_COUVERTURE, MH_PUB_GEOJSON},
	{"/recepteurs", MH_PUB_RECEPTEURS, MH_PUB_HTML},
	{"/bilan", MH_PUB_BILAN, MH_PUB_HTML},
};

#define REQUETE_MAX ((size_t)2048) /* au-delà, la suite de la chaîne de requête n'est pas lue */
#define LANGUES_MAX ((size_t)512)

static bool egal(const char *p, size_t n, const char *s)
{
	return strlen(s) == n && memcmp(p, s, n) == 0;
}

static char minuscule(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* Poids « q » d'un élément d'Accept-Language, en millièmes ; 1000 s'il n'y en a pas, 0 si
 * illisible (l'élément est alors écarté). */
static unsigned poids(const char *p, size_t n)
{
	size_t i = 0;
	while (i < n && (p[i] == ' ' || p[i] == '\t'))
		i++;
	if (i == n)
		return 1000;
	if (n - i < 3 || minuscule(p[i]) != 'q' || p[i + 1] != '=')
		return 0;
	i += 2;
	if (p[i] != '0' && p[i] != '1')
		return 0;
	unsigned q = (unsigned)(p[i] - '0') * 1000;
	i++;
	if (i < n && p[i] == '.') {
		i++;
		unsigned m = 100;
		while (i < n && p[i] >= '0' && p[i] <= '9' && m > 0) {
			q += (unsigned)(p[i] - '0') * m;
			m /= 10;
			i++;
		}
	}
	while (i < n && (p[i] == ' ' || p[i] == '\t'))
		i++;
	return i == n && q <= 1000 ? q : 0;
}

/* Langue préférée parmi le français et l'anglais ; le français si rien n'est dit. */
static mh_pub_langue langue_preferee(const char *l, size_t n)
{
	if (l == nullptr)
		return MH_PUB_FR;
	if (n > LANGUES_MAX)
		n = LANGUES_MAX;
	unsigned meilleur = 0;
	mh_pub_langue choix = MH_PUB_FR;
	size_t i = 0;
	while (i < n) {
		size_t fin = i;
		while (fin < n && l[fin] != ',')
			fin++;
		size_t a = i;
		while (a < fin && (l[a] == ' ' || l[a] == '\t'))
			a++;
		size_t pv = a;
		while (pv < fin && l[pv] != ';')
			pv++;
		size_t b = pv;
		while (b > a && (l[b - 1] == ' ' || l[b - 1] == '\t'))
			b--;
		if (b - a >= 2 && (b - a == 2 || l[a + 2] == '-')) {
			char c0 = minuscule(l[a]), c1 = minuscule(l[a + 1]);
			bool fr = c0 == 'f' && c1 == 'r', en = c0 == 'e' && c1 == 'n';
			if (fr || en) {
				unsigned q = pv < fin ? poids(l + pv + 1, fin - pv - 1) : 1000;
				if (q > meilleur) {
					meilleur = q;
					choix = fr ? MH_PUB_FR : MH_PUB_EN;
				}
			}
		}
		i = fin + 1;
	}
	return choix;
}

bool mh_pub_route(const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues, size_t nl,
		  mh_pub_requete *out)
{
	if (chemin == nullptr)
		return false;
	size_t k = 0;
	for (; k < sizeof CHEMINS / sizeof CHEMINS[0]; k++) {
		if (egal(chemin, nc, CHEMINS[k].chemin))
			break;
	}
	if (k == sizeof CHEMINS / sizeof CHEMINS[0])
		return false;
	out->page = CHEMINS[k].page;
	out->format = CHEMINS[k].format;
	out->langue = langue_preferee(langues, nl);
	out->annee = 0;
	if (requete == nullptr)
		return true;
	if (nr > REQUETE_MAX)
		nr = REQUETE_MAX;
	bool vu_langue = false, vu_annee = false;
	size_t i = 0;
	while (i < nr) {
		size_t fin = i;
		while (fin < nr && requete[fin] != '&')
			fin++;
		const char *p = requete + i;
		size_t n = fin - i;
		if (!vu_langue && egal(p, n, "lang=fr")) {
			out->langue = MH_PUB_FR;
			vu_langue = true;
		} else if (!vu_langue && egal(p, n, "lang=en")) {
			out->langue = MH_PUB_EN;
			vu_langue = true;
		} else if (!vu_annee && out->page == MH_PUB_BILAN && n == 10 && memcmp(p, "annee=", 6) == 0) {
			int a = 0;
			bool ok = true;
			for (size_t j = 6; j < 10; j++) {
				if (p[j] < '0' || p[j] > '9')
					ok = false;
				else
					a = a * 10 + (p[j] - '0');
			}
			if (ok && a >= 2000) {
				out->annee = a;
				vu_annee = true;
			}
		}
		i = fin + 1;
	}
	return true;
}

/* ---------------------------------------------------------------- arrondi */

#define METRES_PAR_DEGRE 111320.0

bool mh_pub_arrondir(double lat, double lon, unsigned pas_m, double *olat, double *olon)
{
	if (!isfinite(lat) || !isfinite(lon) || lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0)
		return false;
	if (pas_m < DESC[MH_PUB_R_ARRONDI_M].min)
		pas_m = DESC[MH_PUB_R_ARRONDI_M].min;
	if (pas_m > DESC[MH_PUB_R_ARRONDI_M].max)
		pas_m = DESC[MH_PUB_R_ARRONDI_M].max;
	double pas_lat = (double)pas_m / METRES_PAR_DEGRE;
	double la = round(lat / pas_lat) * pas_lat;
	if (la > 90.0)
		la = 90.0;
	if (la < -90.0)
		la = -90.0;
	/* Le pas en longitude suit la latitude ARRONDIE : il est le même pour toute la case. */
	double c = cos(la * (3.14159265358979323846 / 180.0));
	if (c < 0.01)
		c = 0.01;
	double pas_lon = pas_lat / c;
	double lo = round(lon / pas_lon) * pas_lon;
	if (lo > 180.0)
		lo = 180.0; /* dernière case avant le méridien 180 : ramenée sur lui */
	if (lo < -180.0)
		lo = -180.0;
	if (la == 0.0)
		la = 0.0; /* jamais « -0 » */
	if (lo == 0.0)
		lo = 0.0;
	*olat = la;
	*olon = lo;
	return true;
}

/* ---------------------------------------------------------------- textes */

typedef struct {
	const char *code, *autre_code, *autre_nom;
	const char *menu[MH_PUB_NPAGES];
	const char *releve, *non_renseigne, *trop;
	const char *service, *etat, *etats[4];
	const char *stations_en_ligne, *aucun_service;
	const char *station, *latitude, *longitude, *en_ligne, *hors_ligne, *position_inconnue;
	const char *couv_intro1, *couv_intro2, *couv_c1, *couv_c2, *couv_aucune;
	const char *marque, *modele, *compat, *compats[3], *note, *rec_aucun, *historique, *date, *changement;
	const char *bilan_titre, *bilan_aucun, *b_stations, *b_comptes, *b_dispo, *b_volume, *b_couts, *b_soutiens;
	const char *b_periode, *du, *au, *b_releve;
	const char *unites[5];
	char virgule;
} textes;

static const textes TEXTES[2] = {
	[MH_PUB_FR] = {
		.code = "fr",
		.autre_code = "en",
		.autre_nom = "English",
		.menu = {"État du service", "Couverture", "Récepteurs compatibles", "Bilan annuel"},
		.releve = "Relevé du",
		.non_renseigne = "non renseigné",
		.trop = "Trop de visites depuis cette adresse. Réessayez dans une minute.\n",
		.service = "Service",
		.etat = "État",
		.etats = {"en service", "dégradé", "en panne", "inconnu"},
		.stations_en_ligne = "Stations en ligne",
		.aucun_service = "Aucun service n'est suivi pour le moment.",
		.station = "Station",
		.latitude = "Latitude",
		.longitude = "Longitude",
		.en_ligne = "en ligne",
		.hors_ligne = "hors ligne",
		.position_inconnue = "position non connue",
		.couv_intro1 = "Seules les stations dont le propriétaire a donné son accord paraissent ici. Les "
			       "positions sont arrondies (environ ",
		.couv_intro2 = " m).",
		.couv_c1 = " stations dans le réseau, dont ",
		.couv_c2 = " affichées ici.",
		.couv_aucune = "Aucune station n'est affichée pour le moment.",
		.marque = "Marque",
		.modele = "Modèle",
		.compat = "Compatibilité",
		.compats = {"compatible", "compatible en partie", "non compatible"},
		.note = "Remarque",
		.rec_aucun = "La liste n'est pas encore renseignée.",
		.historique = "Historique de la liste",
		.date = "Date",
		.changement = "Changement",
		.bilan_titre = "Bilan de l'année",
		.bilan_aucun = "Aucun bilan n'est publié pour le moment.",
		.b_stations = "Stations",
		.b_comptes = "Comptes",
		.b_dispo = "Disponibilité du service (part des contrôles automatiques réussis)",
		.b_volume = "Volume de données servi",
		.b_periode = "Période mesurée (disponibilité et volume)",
		.du = "du ",
		.au = " au ",
		.b_releve = "Nombres de stations et de comptes relevés le",
		.b_couts = "Coûts",
		.b_soutiens = "Soutiens",
		.unites = {"o", "ko", "Mo", "Go", "To"},
		.virgule = ',',
	},
	[MH_PUB_EN] = {
		.code = "en",
		.autre_code = "fr",
		.autre_nom = "Français",
		.menu = {"Service status", "Coverage", "Compatible receivers", "Yearly report"},
		.releve = "As of",
		.non_renseigne = "not provided",
		.trop = "Too many visits from this address. Try again in a minute.\n",
		.service = "Service",
		.etat = "Status",
		.etats = {"up", "degraded", "down", "unknown"},
		.stations_en_ligne = "Stations online",
		.aucun_service = "No service is monitored yet.",
		.station = "Station",
		.latitude = "Latitude",
		.longitude = "Longitude",
		.en_ligne = "online",
		.hors_ligne = "offline",
		.position_inconnue = "position unknown",
		.couv_intro1 = "Only stations whose owner agreed are listed here. Positions are rounded (about ",
		.couv_intro2 = " m).",
		.couv_c1 = " stations in the network, ",
		.couv_c2 = " of them listed here.",
		.couv_aucune = "No station is listed yet.",
		.marque = "Brand",
		.modele = "Model",
		.compat = "Compatibility",
		.compats = {"compatible", "partly compatible", "not compatible"},
		.note = "Note",
		.rec_aucun = "The list has not been filled in yet.",
		.historique = "History of the list",
		.date = "Date",
		.changement = "Change",
		.bilan_titre = "Report for the year",
		.bilan_aucun = "No report has been published yet.",
		.b_stations = "Stations",
		.b_comptes = "Accounts",
		.b_dispo = "Service availability (share of successful automatic checks)",
		.b_volume = "Data volume served",
		.b_periode = "Measurement period (availability and volume)",
		.du = "from ",
		.au = " to ",
		.b_releve = "Station and account counts taken on",
		.b_couts = "Costs",
		.b_soutiens = "Support",
		.unites = {"B", "kB", "MB", "GB", "TB"},
		.virgule = '.',
	},
};

/* Plafonds : au-delà, la suite d'une liste ou d'un texte n'est pas écrite. */
#define TEXTE_MAX ((size_t)2000)
#define LIBRE_MAX ((size_t)8000)
#define SERVICES_MAX ((size_t)64)
#define STATIONS_MAX ((size_t)20000)
#define RECEPTEURS_MAX ((size_t)2000)
#define HISTO_MAX ((size_t)500)

/* Longueur de la suite UTF-8 valide qui commence en `s` (texte terminé par un zéro), 0 sinon. */
static size_t utf8(const unsigned char *s)
{
	unsigned char c = s[0];
	if (c < 0x80)
		return 1;
	if (c >= 0xC2 && c <= 0xDF)
		return (s[1] & 0xC0) == 0x80 ? 2 : 0;
	if (c >= 0xE0 && c <= 0xEF) {
		if ((s[1] & 0xC0) != 0x80 || (c == 0xE0 && s[1] < 0xA0) || (c == 0xED && s[1] >= 0xA0))
			return 0;
		return (s[2] & 0xC0) == 0x80 ? 3 : 0;
	}
	if (c >= 0xF0 && c <= 0xF4) {
		if ((s[1] & 0xC0) != 0x80 || (c == 0xF0 && s[1] < 0x90) || (c == 0xF4 && s[1] >= 0x90))
			return 0;
		return (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80 ? 4 : 0;
	}
	return 0;
}

#define REMPLACEMENT "\xEF\xBF\xBD"

/* Texte quelconque écrit dans une page HTML : signes actifs remplacés, caractères de commande
 * retirés, octets qui ne sont pas de l'UTF-8 remplacés par U+FFFD. `lignes` : garde les retours
 * à la ligne (champ libre). */
static void html(mh_buf *b, const char *s, size_t max, bool lignes)
{
	if (s == nullptr)
		return;
	const unsigned char *u = (const unsigned char *)s;
	size_t i = 0;
	while (u[i] != 0 && i < max) {
		unsigned char c = u[i];
		if (c >= 0x80) {
			size_t n = utf8(u + i);
			if (n == 0) {
				mh_buf_puts(b, REMPLACEMENT);
				i++;
			} else {
				mh_buf_put(b, u + i, n);
				i += n;
			}
			continue;
		}
		switch (c) {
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
		case '\'':
			mh_buf_puts(b, "&#39;");
			break;
		case '\n':
			mh_buf_puts(b, lignes ? "<br>" : " ");
			break;
		case '\t':
			mh_buf_putc(b, ' ');
			break;
		default:
			if (c >= 0x20 && c != 0x7F)
				mh_buf_putc(b, (char)c);
		}
		i++;
	}
}

/* Le même texte dans une chaîne JSON (« < » compris, pour qui collerait le JSON dans une page). */
static void json(mh_buf *b, const char *s, size_t max)
{
	mh_buf_putc(b, '"');
	const unsigned char *u = (const unsigned char *)(s != nullptr ? s : "");
	size_t i = 0;
	while (u[i] != 0 && i < max) {
		unsigned char c = u[i];
		if (c >= 0x80) {
			size_t n = utf8(u + i);
			if (n == 0) {
				mh_buf_puts(b, "\\ufffd");
				i++;
			} else {
				mh_buf_put(b, u + i, n);
				i += n;
			}
			continue;
		}
		if (c == '"' || c == '\\') {
			mh_buf_putc(b, '\\');
			mh_buf_putc(b, (char)c);
		} else if (c < 0x20 || c == 0x7F || c == '<' || c == '>' || c == '&') {
			mh_buf_putf(b, "\\u%04x", (unsigned)c);
		} else {
			mh_buf_putc(b, (char)c);
		}
		i++;
	}
	mh_buf_putc(b, '"');
}

/* Vrai si le texte est absent ou ne contient que des blancs. */
static bool vide(const char *s)
{
	if (s == nullptr)
		return true;
	for (; *s != 0; s++) {
		if (*s != ' ' && *s != '\t' && *s != '\n' && *s != '\r')
			return false;
	}
	return true;
}

/* Texte dans la langue demandée ; à défaut, dans l'autre langue ; nul si aucun n'est écrit. */
static const char *choisir(mh_pub_langue l, const char *fr, const char *en)
{
	const char *a = l == MH_PUB_FR ? fr : en, *b = l == MH_PUB_FR ? en : fr;
	return !vide(a) ? a : !vide(b) ? b : nullptr;
}

static void date(mh_buf *b, const textes *t, int64_t quand, bool heure)
{
	struct tm tm;
	time_t tt = (time_t)quand;
	if (quand < 0 || quand > INT64_C(253402300799) || gmtime_r(&tt, &tm) == nullptr) {
		mh_buf_puts(b, t->non_renseigne);
		return;
	}
	mh_buf_putf(b, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
	if (heure)
		mh_buf_putf(b, " %02d:%02d UTC", tm.tm_hour, tm.tm_min);
}

static const char *chemin_de(mh_pub_page p)
{
	static const char *const c[MH_PUB_NPAGES] = {"/etat", "/couverture", "/recepteurs", "/bilan"};
	return c[p];
}

static void tete(mh_buf *b, const textes *t, const mh_pub_requete *q, const mh_pub_reglages *r,
		 const mh_pub_donnees *d)
{
	const char *reseau = vide(d->nom_reseau) ? "RTK Community" : d->nom_reseau;
	mh_buf_putf(b, "<!doctype html>\n<html lang=\"%s\"><head><meta charset=\"utf-8\">", t->code);
	mh_buf_puts(b, "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
	mh_buf_puts(b, t->menu[q->page]);
	mh_buf_puts(b, " · ");
	html(b, reseau, TEXTE_MAX, false);
	mh_buf_puts(b, "</title><style>body{font:16px/1.5 system-ui,sans-serif;max-width:60rem;margin:0 auto;"
		       "padding:1rem;color:#1a1a1a;background:#fff}nav a{margin-right:1rem}table{border-collapse:"
		       "collapse;width:100%}th,td{text-align:left;padding:.3rem .6rem;border-bottom:1px solid #ccc}"
		       "footer{margin-top:2rem;font-size:.9rem;color:#444}.s1{color:#8a5a00}.s2{color:#a40000}"
		       "</style></head><body><header><h1>");
	html(b, reseau, TEXTE_MAX, false);
	mh_buf_puts(b, "</h1><nav>");
	for (int p = 0; p < MH_PUB_NPAGES; p++) {
		if (reglage(r, (mh_pub_reglage)p) == 0)
			continue;
		mh_buf_putf(b, "<a href=\"%s?lang=%s\">%s</a>", chemin_de((mh_pub_page)p), t->code, t->menu[p]);
	}
	mh_buf_puts(b, "</nav></header><main><h2>");
	mh_buf_puts(b, t->menu[q->page]);
	mh_buf_puts(b, "</h2>");
}

static void pied(mh_buf *b, const textes *t, const mh_pub_requete *q, const mh_pub_donnees *d)
{
	mh_buf_puts(b, "</main><footer>");
	mh_buf_puts(b, t->releve);
	mh_buf_putc(b, ' ');
	date(b, t, d->maintenant_unix, true);
	mh_buf_putf(b, " · <a href=\"%s?lang=%s", chemin_de(q->page), t->autre_code);
	if (q->annee != 0)
		mh_buf_putf(b, "&amp;annee=%d", q->annee);
	mh_buf_putf(b, "\" hreflang=\"%s\">%s</a></footer></body></html>\n", t->autre_code, t->autre_nom);
}

static void page_etat(mh_buf *b, const textes *t, mh_pub_langue l, const mh_pub_donnees *d)
{
	size_t n = d->services != nullptr ? d->n_services : 0;
	if (n > SERVICES_MAX)
		n = SERVICES_MAX;
	if (n == 0) {
		mh_buf_putf(b, "<p>%s</p>", t->aucun_service);
	} else {
		mh_buf_putf(b, "<table><thead><tr><th>%s</th><th>%s</th></tr></thead><tbody>", t->service, t->etat);
		for (size_t i = 0; i < n; i++) {
			const mh_pub_service *s = &d->services[i];
			unsigned e = (unsigned)s->etat <= MH_PUB_S_INCONNU ? (unsigned)s->etat : MH_PUB_S_INCONNU;
			const char *nom = choisir(l, s->nom_fr, s->nom_en);
			mh_buf_puts(b, "<tr><td>");
			html(b, nom != nullptr ? nom : t->non_renseigne, TEXTE_MAX, false);
			mh_buf_putf(b, "</td><td class=\"s%u\">%s</td></tr>", e, t->etats[e]);
		}
		mh_buf_puts(b, "</tbody></table>");
	}
	size_t total = d->stations != nullptr ? d->n_stations : 0, en_ligne = 0;
	for (size_t i = 0; i < total; i++)
		en_ligne += d->stations[i].en_ligne ? 1 : 0;
	mh_buf_putf(b, "<p>%s : %zu / %zu</p>", t->stations_en_ligne, en_ligne, total);
}

/* Position publiée d'une station : faux si elle n'en a pas (inconnue ou hors de la Terre). */
static bool position(const mh_pub_station *s, const mh_pub_reglages *r, double *la, double *lo)
{
	return s->position_connue && mh_pub_arrondir(s->lat, s->lon, reglage(r, MH_PUB_R_ARRONDI_M), la, lo);
}

static void page_couverture(mh_buf *b, const textes *t, const mh_pub_reglages *r, const mh_pub_donnees *d)
{
	size_t total = d->stations != nullptr ? d->n_stations : 0, montrees = 0;
	for (size_t i = 0; i < total; i++)
		montrees += d->stations[i].accord_public ? 1 : 0;
	if (montrees > STATIONS_MAX)
		montrees = STATIONS_MAX;
	mh_buf_putf(b, "<p>%s%u%s</p><p>%zu%s%zu%s</p>", t->couv_intro1, reglage(r, MH_PUB_R_ARRONDI_M),
		    t->couv_intro2, total, t->couv_c1, montrees, t->couv_c2);
	if (montrees == 0) {
		mh_buf_putf(b, "<p>%s</p>", t->couv_aucune);
		return;
	}
	mh_buf_putf(b, "<table><thead><tr><th>%s</th><th>%s</th><th>%s</th><th>%s</th></tr></thead><tbody>",
		    t->station, t->latitude, t->longitude, t->etat);
	size_t ecrites = 0;
	for (size_t i = 0; i < total && ecrites < montrees; i++) {
		const mh_pub_station *s = &d->stations[i];
		if (!s->accord_public)
			continue; /* pas d'accord : ni le nom ni la position ne sortent */
		ecrites++;
		mh_buf_puts(b, "<tr><td>");
		html(b, vide(s->nom) ? t->non_renseigne : s->nom, TEXTE_MAX, false);
		double la, lo;
		if (position(s, r, &la, &lo))
			mh_buf_putf(b, "</td><td>%.4f</td><td>%.4f</td><td>", la, lo);
		else
			mh_buf_putf(b, "</td><td colspan=\"2\">%s</td><td>", t->position_inconnue);
		mh_buf_putf(b, "%s</td></tr>", s->en_ligne ? t->en_ligne : t->hors_ligne);
	}
	mh_buf_puts(b, "</tbody></table>");
}

static void geojson(mh_buf *b, const mh_pub_reglages *r, const mh_pub_donnees *d)
{
	size_t total = d->stations != nullptr ? d->n_stations : 0, ecrites = 0;
	mh_buf_puts(b, "{\"type\":\"FeatureCollection\",\"features\":[");
	for (size_t i = 0; i < total && ecrites < STATIONS_MAX; i++) {
		const mh_pub_station *s = &d->stations[i];
		double la, lo;
		if (!s->accord_public || !position(s, r, &la, &lo))
			continue;
		mh_buf_putf(b, "%s{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[%.4f,%.4f]},"
			       "\"properties\":{\"name\":",
			    ecrites != 0 ? "," : "", lo, la);
		json(b, s->nom, TEXTE_MAX);
		mh_buf_putf(b, ",\"online\":%s}}", s->en_ligne ? "true" : "false");
		ecrites++;
	}
	mh_buf_puts(b, "]}\n");
}

static void page_recepteurs(mh_buf *b, const textes *t, mh_pub_langue l, const mh_pub_donnees *d)
{
	size_t n = d->recepteurs != nullptr ? d->n_recepteurs : 0;
	if (n > RECEPTEURS_MAX)
		n = RECEPTEURS_MAX;
	if (n == 0) {
		mh_buf_putf(b, "<p>%s</p>", t->rec_aucun);
	} else {
		mh_buf_putf(b, "<table><thead><tr><th>%s</th><th>%s</th><th>%s</th><th>%s</th></tr></thead><tbody>",
			    t->marque, t->modele, t->compat, t->note);
		for (size_t i = 0; i < n; i++) {
			const mh_pub_recepteur *x = &d->recepteurs[i];
			unsigned c = (unsigned)x->compat <= MH_PUB_C_NON ? (unsigned)x->compat : MH_PUB_C_NON;
			mh_buf_puts(b, "<tr><td>");
			html(b, vide(x->marque) ? t->non_renseigne : x->marque, TEXTE_MAX, false);
			mh_buf_puts(b, "</td><td>");
			html(b, vide(x->modele) ? t->non_renseigne : x->modele, TEXTE_MAX, false);
			mh_buf_putf(b, "</td><td class=\"s%u\">%s</td><td>", c, t->compats[c]);
			html(b, choisir(l, x->note_fr, x->note_en), TEXTE_MAX, false);
			mh_buf_puts(b, "</td></tr>");
		}
		mh_buf_puts(b, "</tbody></table>");
	}
	size_t h = d->histo != nullptr ? d->n_histo : 0;
	if (h > HISTO_MAX)
		h = HISTO_MAX;
	if (h == 0)
		return;
	mh_buf_putf(b, "<h3>%s</h3><table><thead><tr><th>%s</th><th>%s</th></tr></thead><tbody>", t->historique,
		    t->date, t->changement);
	for (size_t i = 0; i < h; i++) {
		const char *texte = choisir(l, d->histo[i].texte_fr, d->histo[i].texte_en);
		mh_buf_puts(b, "<tr><td>");
		date(b, t, d->histo[i].quand_unix, false);
		mh_buf_puts(b, "</td><td>");
		html(b, texte != nullptr ? texte : t->non_renseigne, TEXTE_MAX, false);
		mh_buf_puts(b, "</td></tr>");
	}
	mh_buf_puts(b, "</tbody></table>");
}

static void ligne(mh_buf *b, const char *titre)
{
	mh_buf_putf(b, "<tr><th>%s</th><td>", titre);
}

static void entier(mh_buf *b, const textes *t, const char *titre, mh_pub_entier e)
{
	ligne(b, titre);
	if (e.connu && e.v >= 0)
		mh_buf_putf(b, "%lld</td></tr>", (long long)e.v);
	else
		mh_buf_putf(b, "%s</td></tr>", t->non_renseigne);
}

static void page_bilan(mh_buf *b, const textes *t, mh_pub_langue l, const mh_pub_donnees *d)
{
	const mh_pub_bilan *x = d->bilan;
	if (x == nullptr) {
		mh_buf_putf(b, "<p>%s</p>", t->bilan_aucun);
		return;
	}
	mh_buf_putf(b, "<h3>%s %d</h3><table><tbody>", t->bilan_titre, x->annee);
	entier(b, t, t->b_stations, x->stations);
	entier(b, t, t->b_comptes, x->comptes);
	ligne(b, t->b_dispo);
	if (x->disponibilite_pct.connu && isfinite(x->disponibilite_pct.v) && x->disponibilite_pct.v >= 0.0 &&
	    x->disponibilite_pct.v <= 100.0) {
		/* Arrondi vers le bas : 99,996 % ne s'écrit jamais « 100,00 % ». La marge d'un
		 * millionième de centième rattrape les valeurs à deux décimales que le binaire
		 * représente juste en dessous (0,29 × 100 = 28,999…). */
		long c = (long)floor(x->disponibilite_pct.v * 100.0 + 1e-6);
		if (c > 10000)
			c = 10000;
		mh_buf_putf(b, "%ld%c%02ld %%</td></tr>", c / 100, t->virgule, c % 100);
	} else {
		mh_buf_putf(b, "%s</td></tr>", t->non_renseigne);
	}
	ligne(b, t->b_volume);
	if (x->volume_octets.connu && x->volume_octets.v >= 0) {
		int64_t v = x->volume_octets.v, diviseur = 1;
		int u = 0;
		while (u < 4 && v / diviseur >= 1000) {
			diviseur *= 1000;
			u++;
		}
		if (u == 0)
			mh_buf_putf(b, "%lld %s</td></tr>", (long long)v, t->unites[0]);
		else
			mh_buf_putf(b, "%lld%c%lld %s</td></tr>", (long long)(v / diviseur), t->virgule,
				    (long long)(v % diviseur / (diviseur / 10)), t->unites[u]);
	} else {
		mh_buf_putf(b, "%s</td></tr>", t->non_renseigne);
	}
	if (x->mesure_debut > 0 && x->mesure_fin > x->mesure_debut) {
		ligne(b, t->b_periode);
		mh_buf_puts(b, t->du);
		date(b, t, x->mesure_debut, false);
		mh_buf_puts(b, t->au);
		date(b, t, x->mesure_fin - 1, false); /* fin exclue : dernier jour mesuré */
		mh_buf_puts(b, "</td></tr>");
	}
	if (x->releve_le > 0) {
		ligne(b, t->b_releve);
		date(b, t, x->releve_le, false);
		mh_buf_puts(b, "</td></tr>");
	}
	const char *libres[2][2] = {{t->b_couts, choisir(l, x->couts_fr, x->couts_en)},
				    {t->b_soutiens, choisir(l, x->soutiens_fr, x->soutiens_en)}};
	for (int i = 0; i < 2; i++) {
		ligne(b, libres[i][0]);
		html(b, libres[i][1] != nullptr ? libres[i][1] : t->non_renseigne, LIBRE_MAX, true);
		mh_buf_puts(b, "</td></tr>");
	}
	mh_buf_puts(b, "</tbody></table>");
}

int mh_pub_rendre(const mh_pub_requete *q, const mh_pub_reglages *r, const mh_pub_donnees *d, mh_buf *out)
{
	if ((unsigned)q->page >= MH_PUB_NPAGES)
		return -1;
	mh_pub_langue l = q->langue == MH_PUB_EN ? MH_PUB_EN : MH_PUB_FR;
	const textes *t = &TEXTES[l];
	if (q->format == MH_PUB_GEOJSON) {
		if (q->page != MH_PUB_COUVERTURE)
			return -1;
		geojson(out, r, d);
		return mh_buf_failed(out) ? -1 : 0;
	}
	tete(out, t, q, r, d);
	switch (q->page) {
	case MH_PUB_ETAT:
		page_etat(out, t, l, d);
		break;
	case MH_PUB_COUVERTURE:
		page_couverture(out, t, r, d);
		break;
	case MH_PUB_RECEPTEURS:
		page_recepteurs(out, t, l, d);
		break;
	default:
		page_bilan(out, t, l, d);
	}
	pied(out, t, q, d);
	return mh_buf_failed(out) ? -1 : 0;
}

/* ---------------------------------------------------------------- service */

#define CACHE_N 16 /* pages calculées gardées (4 pages, 2 langues, GeoJSON, quelques années) */
#define TABLE_N ((size_t)8192) /* adresses suivies pour la limite de visites */
#define FENETRE_MS INT64_C(60000)

typedef struct {
	bool pris;
	mh_pub_requete q;
	int64_t ecrit_ms, fin_ms;
	char *corps;
	size_t n;
} entree;

typedef struct {
	uint64_t cle;
	int64_t fenetre;
	uint32_t compte;
	uint8_t famille; /* 0 : case libre */
} visiteur;

struct mh_pub {
	mh_pub_reglages r;
	uint64_t graine[2]; /* tirée au hasard : nul ne peut choisir la case d'une adresse */
	entree cache[CACHE_N];
	visiteur *table;
	mh_buf dernier; /* page servie hors cache quand la mémoire manque pour la garder */
};

mh_pub *mh_pub_creer(void)
{
	mh_pub *p = calloc(1, sizeof *p);
	if (p == nullptr)
		return nullptr;
	p->table = calloc(TABLE_N, sizeof *p->table);
	if (p->table == nullptr || RAND_bytes((unsigned char *)p->graine, (int)sizeof p->graine) != 1) {
		free(p->table);
		free(p);
		return nullptr;
	}
	mh_pub_reglages_defaut(&p->r);
	mh_buf_init(&p->dernier, MH_PUB_PAGE_MAX);
	return p;
}

void mh_pub_vider_cache(mh_pub *p)
{
	for (size_t i = 0; i < CACHE_N; i++) {
		free(p->cache[i].corps);
		p->cache[i] = (entree){0};
	}
}

void mh_pub_liberer(mh_pub *p)
{
	if (p == nullptr)
		return;
	mh_pub_vider_cache(p);
	mh_buf_free(&p->dernier);
	free(p->table);
	free(p);
}

void mh_pub_regler(mh_pub *p, const mh_pub_reglages *r)
{
	p->r = *r;
	mh_pub_vider_cache(p);
}

static uint64_t melange(uint64_t x)
{
	x ^= x >> 33;
	x *= UINT64_C(0xff51afd7ed558ccd);
	x ^= x >> 33;
	x *= UINT64_C(0xc4ceb9fe1a85ec53);
	x ^= x >> 33;
	return x;
}

/* Limite de visites : compteur par adresse et par minute d'horloge, dans une table de taille
 * fixe. Chaque adresse a deux cases possibles ; quand les deux sont prises par d'autres adresses
 * encore actives, celle qui a le moins de visites est reprise (un visiteur très actif garde son
 * compteur). Vrai si la visite est permise. */
static bool permis(mh_pub *p, const unsigned char *ip, size_t nip, int64_t ms, unsigned *reessayer)
{
	static const unsigned char projete[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	uint64_t cle = 0;
	uint8_t famille = 3; /* adresse inconnue : un seul compteur pour toutes */
	if (ip != nullptr && nip == 16 && memcmp(ip, projete, 12) == 0) {
		ip += 12;
		nip = 4;
	}
	if (ip != nullptr && nip == 4) {
		famille = 1;
		for (size_t i = 0; i < 4; i++)
			cle = cle << 8 | ip[i];
	} else if (ip != nullptr && nip == 16) {
		famille = 2; /* préfixe /64 : un abonné ne multiplie pas ses compteurs */
		for (size_t i = 0; i < 8; i++)
			cle = cle << 8 | ip[i];
	}
	if (ms < 0)
		ms = 0;
	int64_t fenetre = ms / FENETRE_MS;
	uint64_t h = melange(cle ^ p->graine[0] ^ famille);
	visiteur *a = &p->table[h % TABLE_N], *b = &p->table[melange(h ^ p->graine[1]) % TABLE_N], *v = nullptr;
	if (a->famille == famille && a->cle == cle)
		v = a;
	else if (b->famille == famille && b->cle == cle)
		v = b;
	if (v == nullptr) {
		if (a->famille == 0 || a->fenetre != fenetre)
			v = a;
		else if (b->famille == 0 || b->fenetre != fenetre)
			v = b;
		else
			v = a->compte <= b->compte ? a : b;
		*v = (visiteur){.cle = cle, .fenetre = fenetre, .compte = 0, .famille = famille};
	} else if (v->fenetre != fenetre) {
		v->fenetre = fenetre;
		v->compte = 0;
	}
	if (v->compte >= reglage(&p->r, MH_PUB_R_VISITES_MIN)) {
		*reessayer = (unsigned)((FENETRE_MS - ms % FENETRE_MS + 999) / 1000);
		return false;
	}
	v->compte++;
	return true;
}

static bool meme_demande(const mh_pub_requete *a, const mh_pub_requete *b)
{
	return a->page == b->page && a->format == b->format && a->langue == b->langue && a->annee == b->annee;
}

void mh_pub_servir(mh_pub *p, const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
		   size_t nl, const unsigned char *ip, size_t nip, int64_t ms, mh_pub_source *source, void *ctx,
		   mh_pub_reponse *out)
{
	*out = (mh_pub_reponse){.statut = 404};
	mh_pub_requete q;
	if (p == nullptr || !mh_pub_route(chemin, nc, requete, nr, langues, nl, &q))
		return;
	if (reglage(&p->r, (mh_pub_reglage)q.page) == 0)
		return; /* page éteinte : rien de plus n'est calculé ni retenu */
	out->langue = q.langue;
	if (ms < 0)
		ms = 0;
	if (ms > INT64_MAX / 2)
		ms = INT64_MAX / 2; /* horloge absurde : aucun calcul de date ne déborde */
	if (!permis(p, ip, nip, ms, &out->reessayer_s)) {
		out->statut = 429;
		out->type = "text/plain; charset=utf-8";
		out->corps = TEXTES[q.langue].trop;
		out->n = strlen(out->corps);
		return;
	}
	out->type = q.format == MH_PUB_GEOJSON ? "application/geo+json" : "text/html; charset=utf-8";
	out->max_age_s = reglage(&p->r, MH_PUB_R_CACHE_S);
	entree *libre = nullptr, *ancienne = &p->cache[0];
	for (size_t i = 0; i < CACHE_N; i++) {
		entree *e = &p->cache[i];
		if (e->pris && meme_demande(&e->q, &q)) {
			if (ms >= e->ecrit_ms && ms < e->fin_ms) {
				out->statut = 200;
				out->corps = e->corps;
				out->n = e->n;
				out->du_cache = true;
				return;
			}
			libre = e; /* périmée : sa case sert à la nouvelle page */
			break;
		}
		if (libre == nullptr && (!e->pris || ms < e->ecrit_ms || ms >= e->fin_ms))
			libre = e;
		if (e->ecrit_ms < ancienne->ecrit_ms)
			ancienne = e;
	}
	out->statut = 503;
	if (source == nullptr)
		return;
	mh_pub_donnees d = {0};
	int s = source(ctx, &q, &d);
	if (s != 0) {
		if (s == 1)
			out->statut = 404;
		return;
	}
	mh_buf_reset(&p->dernier);
	if (mh_pub_rendre(&q, &p->r, &d, &p->dernier) != 0)
		return;
	out->statut = 200;
	out->corps = p->dernier.data;
	out->n = p->dernier.len;
	char *copie = malloc(p->dernier.len + 1);
	if (copie == nullptr)
		return; /* servie quand même, sans être gardée */
	memcpy(copie, p->dernier.data, p->dernier.len + 1);
	entree *e = libre != nullptr ? libre : ancienne;
	free(e->corps);
	*e = (entree){.pris = true, .q = q, .ecrit_ms = ms, .fin_ms = ms + (int64_t)out->max_age_s * 1000, .corps = copie,
		      .n = p->dernier.len};
	out->corps = copie;
}
