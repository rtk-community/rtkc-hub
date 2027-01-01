/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pages publiques du hub (cœur, non branché). Voir publiques.h.
 */
#include "publiques.h"
#include "publiques_rover.h"
#include "publiques_vigie.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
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
	[MH_PUB_R_AIDE] = {"pages_publiques.aide", true, 0, 0, 1, 1, "Page « Aide » des utilisateurs (/aide)",
			   "Users’ “Help” page (/aide)",
			   "Recommandé : allumée, une fois l'adresse publique du caster réglée. Éteinte, /aide répond "
			   "404 avec la page « fonction éteinte ».",
			   "Recommended: on, once the public caster address is set. Off, /aide answers 404 with the "
			   "“feature off” page."},
	[MH_PUB_R_VIE_PRIVEE] = {"pages_publiques.vie_privee", true, 0, 0, 1, 1,
				 "Page « Vie privée » des utilisateurs (/vie-privee)", "Users’ “Privacy” page (/vie-privee)",
				 "Recommandé : allumée, une fois les mentions légales remplies et publiées (Système › Textes "
				 "légaux). Éteinte, /vie-privee répond 404 avec la page « fonction éteinte ».",
				 "Recommended: on, once the legal notice is filled in and published (System › Legal texts). "
				 "Off, /vie-privee answers 404 with the “feature off” page."},
	[MH_PUB_R_ROVER] = {"pages_publiques.rover", true, 0, 0, 1, 1, "Application web des rovers (/rover)",
			    "Rovers’ web app (/rover)",
			    "Recommandé : allumée si vos utilisateurs relient un récepteur au téléphone par le navigateur. "
			    "Les positions et les points relevés restent dans le navigateur ; éteinte, /rover répond 404.",
			    "Recommended: on if your users link a receiver to their phone through the browser. Positions "
			    "and surveyed points stay in the browser; off, /rover answers 404."},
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
	{"/aide", MH_PUB_AIDE, MH_PUB_HTML},
	{"/vie-privee", MH_PUB_VIE_PRIVEE, MH_PUB_HTML},
	{"/rover", MH_PUB_ROVER, MH_PUB_HTML},
};

/* Chapitres de /aide (« chapitre=nom »), dans l'ordre du sommaire. */
static const struct {
	const char *nom, *fr, *en;
} CHAPITRES[MH_PUB_AIDE_CHAPITRES] = {
	{"premiers-pas", "Premiers pas", "Getting started"},
	{"relier-un-rover", "Relier un rover", "Linking a rover"},
	{"installer-une-base", "Installer une base", "Setting up a base"},
	{"questions", "Questions fréquentes", "Frequent questions"},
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
	out->chapitre = 0;
	if (requete == nullptr)
		return true;
	if (nr > REQUETE_MAX)
		nr = REQUETE_MAX;
	bool vu_langue = false, vu_annee = false, vu_chapitre = false;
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
		} else if (!vu_chapitre && out->page == MH_PUB_AIDE && n > 9 && memcmp(p, "chapitre=", 9) == 0) {
			for (int c = 0; c < MH_PUB_AIDE_CHAPITRES; c++)
				if (egal(p + 9, n - 9, CHAPITRES[c].nom)) {
					out->chapitre = c;
					vu_chapitre = true;
				}
		}
		i = fin + 1;
	}
	return true;
}

mh_pub_langue mh_pub_langue_demandee(const char *requete, size_t nr, const char *langues, size_t nl)
{
	/* Mêmes règles que les pages publiques : celles de mh_pub_route pour une page sans autre
	 * paramètre (/etat). */
	mh_pub_requete q;
	return mh_pub_route("/etat", 5, requete, nr, langues, nl, &q) ? q.langue : MH_PUB_FR;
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
	const char *bilan_aucun;
	const char *unites[5];
	char virgule;
} textes;

static const textes TEXTES[2] = {
	[MH_PUB_FR] = {
		.code = "fr",
		.autre_code = "en",
		.autre_nom = "English",
		.menu = {"État du service", "Couverture", "Récepteurs compatibles", "Bilan annuel", "Aide"},
		.releve = "Relevé du",
		.non_renseigne = "non renseigné",
		.trop = "Trop de visites depuis cette adresse. Réessayez dans une minute.\n",
		.service = "Service",
		.etat = "État",
		.etats = {"en service", "dégradé", "en panne", "inconnu"},
		.stations_en_ligne = "Stations en ligne",
		.aucun_service = "Aucun service n’est suivi pour le moment.",
		.station = "Station",
		.latitude = "Latitude",
		.longitude = "Longitude",
		.en_ligne = "en ligne",
		.hors_ligne = "hors ligne",
		.position_inconnue = "position non connue",
		.couv_intro1 = "Seules les stations dont le propriétaire a donné son accord paraissent ici. Les "
			       "positions sont arrondies (environ ",
		.couv_intro2 = " m).",
		.couv_c1 = " dans le réseau, dont ",
		.couv_c2 = " affichée(s) ici",
		.couv_aucune = "Aucune station n’est affichée pour le moment.",
		.marque = "Marque",
		.modele = "Modèle",
		.compat = "Compatibilité",
		.compats = {"compatible", "compatible en partie", "non compatible"},
		.note = "Remarque",
		.rec_aucun = "La liste n’est pas encore renseignée.",
		.historique = "Historique de la liste",
		.date = "Date",
		.changement = "Changement",
		.bilan_aucun = "Aucun bilan n’est publié pour le moment.",
		.unites = {"o", "ko", "Mo", "Go", "To"},
		.virgule = ',',
	},
	[MH_PUB_EN] = {
		.code = "en",
		.autre_code = "fr",
		.autre_nom = "Français",
		.menu = {"Service status", "Coverage", "Compatible receivers", "Yearly report", "Help"},
		.releve = "As of",
		.non_renseigne = "not given",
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
		.couv_intro1 = "Only stations whose owner agreed appear here. Positions are rounded (about ",
		.couv_intro2 = " m).",
		.couv_c1 = " in the network, ",
		.couv_c2 = " shown here",
		.couv_aucune = "No station is shown for now.",
		.marque = "Brand",
		.modele = "Model",
		.compat = "Compatibility",
		.compats = {"compatible", "partly compatible", "not compatible"},
		.note = "Note",
		.rec_aucun = "The list has not been filled in yet.",
		.historique = "List history",
		.date = "Date",
		.changement = "Change",
		.bilan_aucun = "No report is published for now.",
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

void mh_pub_html(mh_buf *b, const char *s, size_t max, bool lignes)
{
	html(b, s, max, lignes);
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

/* Rang de chaque page dans le menu du gabarit Vigie. */
static const mh_pubv_page VIGIE[MH_PUB_NPAGES] = {MH_PUBV_ETAT, MH_PUBV_COUVERTURE, MH_PUBV_RECEPTEURS, MH_PUBV_BILAN,
						  MH_PUBV_AIDE, MH_PUBV_VIE_PRIVEE, MH_PUBV_ROVER};

/* Pages allumées, en bits du menu Vigie. */
static unsigned allumees_vigie(const mh_pub_reglages *r)
{
	unsigned allumees = 0;
	for (int p = 0; p < MH_PUB_NPAGES; p++)
		if (reglage(r, (mh_pub_reglage)p) != 0)
			allumees |= 1u << VIGIE[p];
	return allumees;
}

/* Gabarit Vigie (publiques_vigie.h) : en-tête, menu des pages allumées, pied de page. */
static mh_pubv_cadre cadre(const mh_pub_requete *q, const mh_pub_reglages *r, const mh_pub_donnees *d, char *suite,
			   size_t n, char *titre, size_t nt)
{
	unsigned allumees = allumees_vigie(r);
	allumees |= 1u << VIGIE[q->page]; /* la page servie est allumée (lien des mentions légales du pied) */
	suite[0] = 0;
	if (q->annee != 0)
		snprintf(suite, n, "&annee=%d", q->annee);
	else if (q->page == MH_PUB_AIDE && q->chapitre > 0 && q->chapitre < MH_PUB_AIDE_CHAPITRES)
		snprintf(suite, n, "&chapitre=%s", CHAPITRES[q->chapitre].nom);
	/* <title> des pages dessinées : « État du réseau », « Bilan 2026 » ; les autres pages : leur nom au menu. */
	titre[0] = 0;
	if (q->page == MH_PUB_ETAT)
		snprintf(titre, nt, "%s", q->langue == MH_PUB_EN ? "Network status" : "État du réseau");
	else if (q->page == MH_PUB_BILAN && d->bilan != nullptr && d->bilan->annee >= 2000 && d->bilan->annee <= 9999) {
		if (q->langue == MH_PUB_EN)
			snprintf(titre, nt, "%d report", d->bilan->annee);
		else
			snprintf(titre, nt, "Bilan %d", d->bilan->annee);
	}
	return (mh_pubv_cadre){.page = VIGIE[q->page], .langue = q->langue, .nom = d->nom_reseau, .allumees = allumees,
			       .titre = titre[0] != 0 ? titre : nullptr, .suite = suite[0] != 0 ? suite : nullptr,
			       .releve_unix = d->maintenant_unix, .sans_operateurs = q->sans_operateurs};
}

#define JOUR_S INT64_C(86400)

static const char *LG(mh_pub_langue l, const char *fr, const char *en)
{
	return l == MH_PUB_EN ? en : fr;
}

/* /etat : bandeau (pastille, titre, phrase), tableau
 * des services, stations comptées (jamais nommées : les noms sont sur /couverture, avec accord). */
static void page_etat(mh_buf *b, const textes *t, mh_pub_langue l, const mh_pub_donnees *d)
{
	size_t n = d->services != nullptr ? d->n_services : 0;
	if (n > SERVICES_MAX)
		n = SERVICES_MAX;
	size_t total = d->stations != nullptr ? d->n_stations : 0, en_ligne = 0, longtemps = 0;
	if (total > STATIONS_MAX)
		total = STATIONS_MAX;
	for (size_t i = 0; i < total; i++) {
		const mh_pub_station *s = &d->stations[i];
		if (s->en_ligne)
			en_ligne++;
		else if (s->vu_unix > 0 && d->maintenant_unix - s->vu_unix > JOUR_S)
			longtemps++;
	}
	size_t panne = 0, degrade = 0, inconnu = 0;
	mh_pub_etat_service corr = MH_PUB_S_INCONNU;
	bool corr_vu = false;
	for (size_t i = 0; i < n; i++) {
		unsigned e = (unsigned)d->services[i].etat <= MH_PUB_S_INCONNU ? (unsigned)d->services[i].etat : MH_PUB_S_INCONNU;
		panne += e == MH_PUB_S_PANNE;
		degrade += e == MH_PUB_S_DEGRADE;
		inconnu += e == MH_PUB_S_INCONNU;
		if (d->services[i].corrections && !corr_vu) {
			corr = (mh_pub_etat_service)e;
			corr_vu = true;
		}
	}
	/* Bandeau : la pastille dit le pire état connu ; le titre, si les corrections sont diffusées. */
	mh_pubv_ton ton = panne > 0 ? MH_PUBV_ERR : degrade > 0 ? MH_PUBV_WARN : inconnu > 0 || n == 0 ? MH_PUBV_MUT : MH_PUBV_OK;
	static const char *const COUL[4] = {"var(--ok)", "var(--warn)", "var(--err)", "var(--mut)"};
	char pastille[96];
	if (panne > 0)
		snprintf(pastille, sizeof pastille, "%zu %s", panne,
			 LG(l, panne > 1 ? "services en panne" : "service en panne", panne > 1 ? "services down" : "service down"));
	else if (degrade > 0)
		snprintf(pastille, sizeof pastille, "%zu %s", degrade,
			 LG(l, degrade > 1 ? "services dégradés" : "service dégradé", degrade > 1 ? "services degraded" : "service degraded"));
	else
		snprintf(pastille, sizeof pastille, "%s",
			 ton == MH_PUBV_OK ? LG(l, "Tous les services fonctionnent", "All services running")
					   : LG(l, "État en partie inconnu", "Status partly unknown"));
	mh_buf_putf(b,
		    "<section class=\"p\" style=\"border-color:color-mix(in srgb,%s 40%%,transparent)\"><div style=\"display:flex;"
		    "flex-direction:column;gap:14px\"><div style=\"display:flex;align-items:center;gap:10px;flex-wrap:wrap\">",
		    COUL[ton]);
	mh_pubv_pastille(b, ton, pastille);
	mh_buf_putf(b, "<span style=\"font-family:" MH_PUBV_MONO ";font-size:12px;color:var(--mut)\">%s ",
		    LG(l, "relevé à", "reading at"));
	mh_pubv_heure(b, l, d->maintenant_unix, d->maintenant_unix, false);
	const char *titre = corr == MH_PUB_S_PANNE ? LG(l, "Le réseau ne diffuse pas ses corrections pour le moment.",
							  "The network is not broadcasting corrections right now.")
			    : total == 0     ? LG(l, "Le réseau n’a pas encore de station.", "The network has no station yet.")
			    : en_ligne == 0  ? LG(l, "Aucune station ne diffuse pour le moment.", "No station is broadcasting right now.")
			    : corr == MH_PUB_S_INCONNU ? LG(l, "Les stations envoient leurs corrections.", "Stations are sending their corrections.")
						 : LG(l, "Le réseau diffuse ses corrections.", "The network is broadcasting corrections.");
	mh_buf_putf(b,
		    "</span></div><h1 class=\"h1\" style=\"margin:0;font-family:" MH_PUBV_DISP ";font-weight:600;line-height:1.05;"
		    "letter-spacing:-.02em;text-wrap:balance\">%s</h1><p style=\"margin:0;font-size:16px;line-height:1.55;"
		    "color:var(--ink2);max-width:56ch\">",
		    titre);
	if (total > 0 && l == MH_PUB_EN)
		mh_buf_putf(b, "%zu of %zu station%s %s online.", en_ligne, total, total > 1 ? "s" : "", total > 1 ? "are" : "is");
	else if (total > 0)
		mh_buf_putf(b, "%zu station%s sur %zu %s en ligne.", en_ligne, en_ligne > 1 ? "s" : "", total,
			    en_ligne > 1 ? "sont" : "est");
	for (size_t i = 0; i < n; i++) {
		const mh_pub_service *s = &d->services[i];
		if (s->etat != MH_PUB_S_DEGRADE && s->etat != MH_PUB_S_PANNE)
			continue;
		const char *nom = choisir(l, s->nom_fr, s->nom_en);
		mh_buf_puts(b, " ");
		html(b, nom != nullptr ? nom : t->non_renseigne, TEXTE_MAX, false);
		mh_buf_puts(b, LG(l, " : ", ": "));
		mh_buf_puts(b, t->etats[s->etat]);
		mh_buf_puts(b, ".");
	}
	mh_buf_puts(b, "</p></div></section>");

	/* Services */
	char nb[24];
	snprintf(nb, sizeof nb, "%zu", n);
	mh_pubv_panneau(b, "check", LG(l, "Services", "Services"), nb, nullptr);
	if (n == 0) {
		mh_buf_putf(b, "<p style=\"margin:0;font-size:14.5px;color:var(--ink2)\">%s</p>", t->aucun_service);
	} else {
		const char *tetes[3] = {t->service, t->etat, LG(l, "Remarque", "Note")};
		mh_pubv_tableau(b, LG(l, "État de chaque service", "Status of each service"), tetes, 3, 520);
		for (size_t i = 0; i < n; i++) {
			const mh_pub_service *s = &d->services[i];
			unsigned e = (unsigned)s->etat <= MH_PUB_S_INCONNU ? (unsigned)s->etat : MH_PUB_S_INCONNU;
			const char *nom = choisir(l, s->nom_fr, s->nom_en), *note = choisir(l, s->note_fr, s->note_en);
			mh_buf_puts(b, "<tr><td>");
			html(b, nom != nullptr ? nom : t->non_renseigne, TEXTE_MAX, false);
			mh_buf_puts(b, "</td><td>");
			static const mh_pubv_ton TON[4] = {MH_PUBV_OK, MH_PUBV_WARN, MH_PUBV_ERR, MH_PUBV_MUT};
			if (e == MH_PUB_S_INCONNU)
				mh_buf_puts(b, t->etats[e]); /* « inconnu » s'écrit sans point d'état */
			else
				mh_pubv_point(b, TON[e], t->etats[e]);
			mh_buf_puts(b, "</td><td>");
			if (note != nullptr)
				html(b, note, TEXTE_MAX, false);
			if (s->depuis_unix > 0) {
				mh_buf_puts(b, note != nullptr ? " " : "");
				mh_buf_puts(b, LG(l, "depuis ", "since "));
				mh_pubv_heure(b, l, s->depuis_unix, d->maintenant_unix, true);
			}
			mh_buf_puts(b, "</td></tr>");
		}
		mh_pubv_tableau_fin(b);
	}
	mh_buf_puts(b, "</section>");

	/* Stations : comptées seulement */
	mh_pubv_panneau(b, "antenna", t->stations_en_ligne, nullptr, nullptr);
	if (total == 0) {
		mh_buf_putf(b, "<p style=\"margin:0;font-size:14.5px;color:var(--ink2)\">%s</p>",
			    LG(l, "Aucune station n’est inscrite pour le moment.", "No station is registered yet."));
	} else {
		char v1[24], v2[24], sur[48], sous[96];
		snprintf(v1, sizeof v1, "%zu", en_ligne);
		snprintf(v2, sizeof v2, "%zu", total - en_ligne);
		snprintf(sur, sizeof sur, "%s %zu", LG(l, "sur", "of"), total);
		sous[0] = 0;
		if (longtemps > 0 && l == MH_PUB_EN)
			snprintf(sous, sizeof sous, "%zu of them for over a day", longtemps);
		else if (longtemps > 0)
			snprintf(sous, sizeof sous, "dont %zu depuis plus d’un jour", longtemps);
		mh_buf_puts(b, "<div class=\"kp\">");
		mh_pubv_kpi(b, LG(l, "En ligne", "Online"), v1, sur, "");
		mh_pubv_kpi(b, LG(l, "Hors ligne", "Offline"), v2, "", sous);
		mh_buf_puts(b, "</div>");
	}
	mh_buf_putf(b, "<p style=\"margin:14px 0 0;font-size:13px;color:var(--mut)\">%s</p></section>",
		    LG(l, "Les stations sont seulement comptées ici. Celles dont le propriétaire a donné son accord sont "
			  "nommées sur la page Couverture.",
		       "Stations are only counted here. Those whose owner agreed are named on the Coverage page."));
}

/* Position publiée d'une station : faux si elle n'en a pas (inconnue ou hors de la Terre). */
static bool position(const mh_pub_station *s, const mh_pub_reglages *r, double *la, double *lo)
{
	return s->position_connue && mh_pub_arrondir(s->lat, s->lon, reglage(r, MH_PUB_R_ARRONDI_M), la, lo);
}

/* Nombre entier avec le séparateur des milliers de la langue (« 1 000 », « 1,000 »). */
static void milliers(mh_buf *b, mh_pub_langue l, uint64_t v)
{
	char ch[32];
	int n = snprintf(ch, sizeof ch, "%" PRIu64, v);
	for (int i = 0; i < n; i++) {
		if (i > 0 && (n - i) % 3 == 0)
			mh_buf_puts(b, l == MH_PUB_EN ? "," : " ");
		mh_buf_putf(b, "%c", ch[i]);
	}
}

/* Décimales d'une position publiée : assez pour le pas d'arrondi, pas davantage. */
static int decimales(unsigned pas_m)
{
	return pas_m <= 150 ? 3 : pas_m <= 1500 ? 2 : 1;
}

#define PLAN_L 560.0
#define PLAN_H 300.0
#define PLAN_MARGE 34.0

/* Le rayon est choisi par le visiteur. Aucun paramètre ni position du
 * visiteur n'est transmis au serveur. Un seul tracé par station active. */
static void distances(mh_buf *b, mh_pub_langue l)
{
	mh_buf_putf(b, "<fieldset class=\"distance\" data-couverture><legend>%s</legend>",
		    LG(l, "Rayon autour des bases en ligne", "Radius around online bases"));
	mh_buf_putf(b, "<input type=\"radio\" name=\"distance\" id=\"distance-0\" checked>"
		    "<label for=\"distance-0\">%s</label>", LG(l, "Aucun", "None"));
	static const unsigned km[] = {10, 20, 30, 50};
	for (size_t i = 0; i < sizeof km / sizeof km[0]; i++)
		mh_buf_putf(b, "<input type=\"radio\" name=\"distance\" id=\"distance-%u\">"
			    "<label for=\"distance-%u\">%u km</label>", km[i], km[i], km[i]);
	mh_buf_putf(b, "<p>%s</p>",
		    LG(l, "Distance indicative depuis la position arrondie. Aucune précision garantie dans le cercle.",
		       "Approximate distance from the rounded position. No accuracy guarantee inside the circle."));
}

/* L'intervalle le plus court évite d'écarter deux stations voisines
 * à l'est et à l'ouest du méridien de 180 degrés. */
static double longitude_plan(double lo, bool decaler)
{
	return decaler && lo < 0 ? lo + 360.0 : lo;
}

/* Plan schématique de /couverture : quadrillage, puis chaque station montrée à sa
 * position arrondie, cadrée sur l'ensemble des stations montrées (projection équirectangulaire,
 * échelle des longitudes corrigée par le cosinus de la latitude moyenne). */
static void plan(mh_buf *b, mh_pub_langue l, const mh_pub_reglages *r, const mh_pub_donnees *d, size_t total)
{
	double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180;
	double ouest = 360, est = 0;
	size_t n = 0, actives = 0;
	for (size_t i = 0; i < total; i++) {
		double la, lo;
		if (!d->stations[i].accord_public || !position(&d->stations[i], r, &la, &lo))
			continue;
		la0 = fmin(la0, la), la1 = fmax(la1, la), lo0 = fmin(lo0, lo), lo1 = fmax(lo1, lo);
		double x = longitude_plan(lo, true);
		ouest = fmin(ouest, x);
		est = fmax(est, x);
		actives += d->stations[i].en_ligne ? 1u : 0u;
		n++;
	}
	if (actives)
		distances(b, l);
	mh_buf_putf(b, "<svg role=\"img\" aria-label=\"%s\" viewBox=\"0 0 560 300\" style=\"width:100%%;height:auto;"
		       "border-radius:12px;background:var(--p2)\">",
		    LG(l, "Plan schématique des stations affichées ; la liste complète est dans le tableau",
		       "Schematic plan of the stations shown; the full list is in the table"));
	for (int x = 0; x <= 560; x += 80)
		mh_buf_putf(b, "<line x1=\"%d\" y1=\"0\" x2=\"%d\" y2=\"300\" style=\"stroke:var(--line)\"/>", x, x);
	for (int y = 0; y <= 300; y += 60)
		mh_buf_putf(b, "<line x1=\"0\" y1=\"%d\" x2=\"560\" y2=\"%d\" style=\"stroke:var(--line)\"/>", y, y);
	if (n > 0) {
		bool decaler = est - ouest < lo1 - lo0;
		if (decaler) {
			lo0 = ouest;
			lo1 = est;
		}
		double k = cos((la0 + la1) / 2 * (3.14159265358979323846 / 180)); /* longueur d'un degré de longitude, en degrés de latitude */
		double dx = fmax((lo1 - lo0) * k, 0.2), dy = fmax(la1 - la0, 0.2);
		/* Marge en degrés de latitude pour les deux bords du cercle maximal. */
		double rayon = actives ? 50.0 / 111.195 : 0.0;
		double e = fmin((PLAN_L - 2 * PLAN_MARGE) / (dx + 2 * rayon),
				(PLAN_H - 2 * PLAN_MARGE) / (dy + 2 * rayon));
		double cx = (lo0 + lo1) / 2, cy = (la0 + la1) / 2;
		for (size_t i = 0; i < total; i++) {
			const mh_pub_station *s = &d->stations[i];
			double la, lo;
			if (!s->accord_public || !position(s, r, &la, &lo))
				continue;
			double x = PLAN_L / 2 + (longitude_plan(lo, decaler) - cx) * k * e;
			double y = PLAN_H / 2 - (la - cy) * e;
			if (s->en_ligne)
				mh_buf_putf(b, "<ellipse cx=\"%.1f\" cy=\"%.1f\" rx=\"%.3f\" ry=\"%.3f\"/>",
					    x, y, e * rayon, e * rayon);
			if (s->en_ligne)
				mh_buf_putf(b, "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"6\" style=\"fill:var(--ok)\"/>", x, y);
			else
				mh_buf_putf(b, "<rect x=\"%.1f\" y=\"%.1f\" width=\"10\" height=\"10\" rx=\"2\" style=\"fill:var(--err)\"/>",
					    x - 5, y - 5);
			mh_buf_putf(b, "<text x=\"%.1f\" y=\"%.1f\" style=\"fill:var(--ink2);font:500 11px " MH_PUBV_MONO "\">",
				    x + 10, y + 4);
			html(b, vide(s->nom) ? "?" : s->nom, TEXTE_MAX, false);
			mh_buf_puts(b, "</text>");
		}
	}
	mh_buf_puts(b, "</svg>");
	if (actives)
		mh_buf_puts(b, "</fieldset>");
}

/* /couverture : en-tête et lien GeoJSON, plan,
 * tableau des stations qui ont l'accord de leur propriétaire (nom, position arrondie, état) ; les
 * autres ne sont que comptées. */
static void page_couverture(mh_buf *b, const textes *t, mh_pub_langue l, const mh_pub_reglages *r, const mh_pub_donnees *d)
{
	size_t total = d->stations != nullptr ? d->n_stations : 0, montrees = 0;
	if (total > STATIONS_MAX)
		total = STATIONS_MAX;
	for (size_t i = 0; i < total; i++)
		montrees += d->stations[i].accord_public ? 1 : 0;
	mh_buf b2;
	mh_buf_init(&b2, 256);
	mh_buf_puts(&b2, t->couv_intro1);
	milliers(&b2, l, reglage(r, MH_PUB_R_ARRONDI_M));
	mh_buf_puts(&b2, t->couv_intro2);
	const char *texte = mh_buf_failed(&b2) || b2.data == nullptr ? "" : b2.data;
	char droite[160];
	snprintf(droite, sizeof droite, "<a class=\"lang\" href=\"/couverture.geojson\">%s</a>",
		 LG(l, "Télécharger en GeoJSON", "Download as GeoJSON"));
	mh_pubv_entete(b, LG(l, "Couverture du réseau", "Network coverage"), texte, montrees > 0 ? droite : "");
	mh_buf_free(&b2);
	mh_buf_puts(b, "<div class=\"g\">");
	if (montrees == 0) {
		mh_pubv_vide(b, l, t->couv_aucune, "c12");
		mh_buf_puts(b, "</div>");
		return;
	}
	mh_pubv_panneau(b, "pin", LG(l, "Plan", "Plan"), LG(l, "positions arrondies", "rounded positions"), "c7");
	plan(b, l, r, d, total);
	mh_buf_puts(b, "<div style=\"display:flex;gap:16px;flex-wrap:wrap;margin-top:12px\">");
	mh_pubv_point(b, MH_PUBV_OK, t->en_ligne);
	mh_pubv_point(b, MH_PUBV_ERR, t->hors_ligne);
	mh_buf_puts(b, "</div></section>");
	mh_buf b3;
	mh_buf_init(&b3, 128);
	milliers(&b3, l, total);
	mh_buf_puts(&b3, t->couv_c1);
	milliers(&b3, l, montrees);
	if (l == MH_PUB_EN)
		mh_buf_puts(&b3, t->couv_c2);
	else
		mh_buf_puts(&b3, montrees > 1 ? " affichées ici" : " affichée ici");
	mh_pubv_panneau(b, "antenna", LG(l, "Stations affichées", "Stations shown"),
			mh_buf_failed(&b3) || b3.data == nullptr ? "" : b3.data, "c5");
	mh_buf_free(&b3);
	const char *tetes[4] = {t->station, t->latitude, t->longitude, t->etat};
	mh_pubv_tableau(b, LG(l, "Stations affichées, positions arrondies", "Stations shown, rounded positions"), tetes, 4, 420);
	int dec = decimales(reglage(r, MH_PUB_R_ARRONDI_M));
	for (size_t i = 0; i < total; i++) {
		const mh_pub_station *s = &d->stations[i];
		if (!s->accord_public)
			continue; /* pas d'accord : ni le nom ni la position ne sortent */
		mh_buf_puts(b, "<tr><td class=\"m\">");
		html(b, vide(s->nom) ? t->non_renseigne : s->nom, TEXTE_MAX, false);
		double la, lo;
		if (position(s, r, &la, &lo))
			mh_buf_putf(b, "</td><td class=\"m\">%.*f</td><td class=\"m\">%.*f</td><td>", dec, la, dec, lo);
		else
			mh_buf_putf(b, "</td><td colspan=\"2\">%s</td><td>", t->position_inconnue);
		mh_pubv_point(b, s->en_ligne ? MH_PUBV_OK : MH_PUBV_ERR, s->en_ligne ? t->en_ligne : t->hors_ligne);
		mh_buf_puts(b, "</td></tr>");
	}
	mh_pubv_tableau_fin(b);
	mh_buf_puts(b, "</section></div>");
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

/* /recepteurs : liste tenue par l'administrateur
 * (marque, modèle, compatibilité, remarque) et son historique, sans nom de personne. */
static void page_recepteurs(mh_buf *b, const textes *t, mh_pub_langue l, const mh_pub_donnees *d)
{
	size_t n = d->recepteurs != nullptr ? d->n_recepteurs : 0;
	if (n > RECEPTEURS_MAX)
		n = RECEPTEURS_MAX;
	size_t h = d->histo != nullptr ? d->n_histo : 0;
	if (h > HISTO_MAX)
		h = HISTO_MAX;
	mh_pubv_entete(b, LG(l, "Récepteurs compatibles", "Compatible receivers"),
		       LG(l, "Les récepteurs essayés avec les corrections de ce réseau. Une ligne sans remarque n’a rien de "
			     "particulier à signaler.",
			  "Receivers tried with this network’s corrections. A row with no note has nothing special to report."),
		       "");
	mh_buf_puts(b, "<div class=\"g\">");
	if (n == 0) {
		mh_pubv_vide(b, l, t->rec_aucun, "c12");
		mh_buf_puts(b, "</div>");
		return;
	}
	char nb[24];
	snprintf(nb, sizeof nb, "%zu", n);
	mh_pubv_panneau(b, "chip", LG(l, "Liste", "List"), nb, "c8");
	const char *tetes[4] = {t->marque, t->modele, t->compat, t->note};
	mh_pubv_tableau(b, LG(l, "Récepteurs et leur compatibilité", "Receivers and their compatibility"), tetes, 4, 560);
	static const mh_pubv_ton TON[3] = {MH_PUBV_OK, MH_PUBV_WARN, MH_PUBV_ERR};
	for (size_t i = 0; i < n; i++) {
		const mh_pub_recepteur *x = &d->recepteurs[i];
		unsigned c = (unsigned)x->compat <= MH_PUB_C_NON ? (unsigned)x->compat : MH_PUB_C_NON;
		const char *note = choisir(l, x->note_fr, x->note_en);
		mh_buf_puts(b, "<tr><td>");
		html(b, vide(x->marque) ? t->non_renseigne : x->marque, TEXTE_MAX, false);
		mh_buf_puts(b, "</td><td class=\"m\">");
		html(b, vide(x->modele) ? t->non_renseigne : x->modele, TEXTE_MAX, false);
		mh_buf_puts(b, "</td><td>");
		mh_pubv_point(b, TON[c], t->compats[c]);
		mh_buf_puts(b, "</td><td>");
		if (note != nullptr)
			html(b, note, TEXTE_MAX, false);
		mh_buf_puts(b, "</td></tr>");
	}
	mh_pubv_tableau_fin(b);
	mh_buf_puts(b, "</section>");
	mh_pubv_panneau(b, "clock", t->historique, nullptr, "c4");
	if (h == 0) {
		mh_buf_putf(b, "<p style=\"margin:0;font-size:14.5px;color:var(--ink2)\">%s</p>",
			    LG(l, "Aucun changement noté pour le moment.", "No change recorded yet."));
	} else {
		const char *th[2] = {t->date, t->changement};
		mh_pubv_tableau(b, LG(l, "Changements de la liste, sans nom de personne", "Changes to the list, with no person’s name"),
				th, 2, 300);
		for (size_t i = 0; i < h; i++) {
			const char *texte = choisir(l, d->histo[i].texte_fr, d->histo[i].texte_en);
			mh_buf_puts(b, "<tr><td class=\"m\">");
			mh_pubv_date(b, l, d->histo[i].quand_unix, t->non_renseigne);
			mh_buf_puts(b, "</td><td>");
			html(b, texte != nullptr ? texte : t->non_renseigne, TEXTE_MAX, false);
			mh_buf_puts(b, "</td></tr>");
		}
		mh_pubv_tableau_fin(b);
	}
	mh_buf_puts(b, "</section></div>");
}

#define ANNEES_MAX ((size_t)100) /* années écrites dans le choix de l'année */

/* Nombre entier d'un indicateur (séparateur des milliers de la langue), ou « non renseigné ». */
static void bilan_entier(char *v, size_t n, mh_pub_langue l, const textes *t, mh_pub_entier e)
{
	if (!e.connu || e.v < 0) {
		snprintf(v, n, "%s", t->non_renseigne);
		return;
	}
	mh_buf m;
	mh_buf_init(&m, 64);
	milliers(&m, l, (uint64_t)e.v);
	snprintf(v, n, "%s", mh_buf_failed(&m) || m.data == nullptr ? "" : m.data);
	mh_buf_free(&m);
}

/* /bilan : bilan de l'année validé par
 * l'administrateur (jamais un chiffre qu'il n'a pas relu), choix de l'année, chiffres, coûts et
 * soutiens écrits par lui ; une valeur effacée est dite « non renseigné ». */
static void page_bilan(mh_buf *b, const textes *t, mh_pub_langue l, const mh_pub_donnees *d)
{
	const mh_pub_bilan *x = d->bilan;
	const char *intro = LG(l, "Ce que le réseau a fait cette année, et ce qu’il a coûté. Une valeur que personne n’a écrite "
				  "est marquée « non renseigné ».",
			       "What the network did this year, and what it cost. A value nobody wrote is marked “not given”.");
	if (x == nullptr) {
		mh_pubv_entete(b, LG(l, "Bilan annuel", "Yearly report"), intro, "");
		mh_buf_puts(b, "<div class=\"g\">");
		mh_pubv_vide(b, l, t->bilan_aucun, "c12");
		mh_buf_puts(b, "</div>");
		return;
	}
	/* Choix de l'année : les années publiées, la courante marquée. */
	mh_buf nav;
	mh_buf_init(&nav, 65536);
	mh_buf_putf(&nav, "<nav aria-label=\"%s\" style=\"display:flex;gap:8px;flex-wrap:wrap\">",
		    LG(l, "Année du bilan", "Report year"));
	for (size_t i = 0; d->annees != nullptr && i < d->n_annees && i < ANNEES_MAX; i++) {
		int a = d->annees[i];
		if (a < 2000 || a > 9999)
			continue;
		if (a == x->annee)
			mh_buf_putf(&nav, "<a class=\"lang\" href=\"/bilan?annee=%d&amp;lang=%s\" aria-current=\"page\" "
					  "style=\"background:var(--ink);color:var(--bg);border-color:var(--ink)\">%d</a>",
				    a, mh_pubv_code(l), a);
		else
			mh_buf_putf(&nav, "<a class=\"lang\" href=\"/bilan?annee=%d&amp;lang=%s\">%d</a>", a, mh_pubv_code(l), a);
	}
	mh_buf_puts(&nav, "</nav>");
	char titre[64];
	snprintf(titre, sizeof titre, "%s %d", LG(l, "Bilan de l’année", "Report for the year"), x->annee);
	mh_pubv_entete(b, titre, intro, mh_buf_failed(&nav) || nav.data == nullptr ? "" : nav.data);
	mh_buf_free(&nav);
	mh_buf_puts(b, "<div class=\"g\">");

	char an[8], v[64], sous[64];
	snprintf(an, sizeof an, "%d", x->annee);
	mh_pubv_panneau(b, "flux", LG(l, "En chiffres", "In numbers"), an, "c12");
	mh_buf_puts(b, "<div class=\"kp\">");
	mh_buf rel;
	mh_buf_init(&rel, 256);
	if (x->releve_le > 0) {
		mh_buf_puts(&rel, LG(l, "relevé du ", "reading of "));
		mh_pubv_date(&rel, l, x->releve_le, "");
	}
	const char *releve = mh_buf_failed(&rel) || rel.data == nullptr ? "" : rel.data;
	bilan_entier(v, sizeof v, l, t, x->stations);
	mh_pubv_kpi(b, LG(l, "Stations", "Stations"), v, "", x->stations.connu ? releve : "");
	bilan_entier(v, sizeof v, l, t, x->comptes);
	mh_pubv_kpi(b, LG(l, "Comptes", "Accounts"), v, "", x->comptes.connu ? releve : "");
	bool periode = x->mesure_debut > 0 && x->mesure_fin > x->mesure_debut;
	snprintf(sous, sizeof sous, "%s", periode ? LG(l, "sur la période mesurée", "over the measured period") : "");
	const char *unite = "";
	if (x->volume_octets.connu && x->volume_octets.v >= 0) {
		int64_t o = x->volume_octets.v, diviseur = 1;
		int u = 0;
		while (u < 4 && o / diviseur >= 1000) {
			diviseur *= 1000;
			u++;
		}
		if (u == 0)
			snprintf(v, sizeof v, "%lld", (long long)o);
		else
			snprintf(v, sizeof v, "%lld%c%lld", (long long)(o / diviseur), t->virgule,
				 (long long)(o % diviseur / (diviseur / 10)));
		unite = t->unites[u];
	} else {
		snprintf(v, sizeof v, "%s", t->non_renseigne);
	}
	mh_pubv_kpi(b, LG(l, "Volume servi", "Volume served"), v, unite, x->volume_octets.connu ? sous : "");
	unite = "";
	if (x->disponibilite_pct.connu && isfinite(x->disponibilite_pct.v) && x->disponibilite_pct.v >= 0.0 &&
	    x->disponibilite_pct.v <= 100.0) {
		/* Arrondi vers le bas : 99,996 % ne s'écrit jamais « 100,00 % ». La marge d'un
		 * millionième de centième rattrape les valeurs à deux décimales que le binaire
		 * représente juste en dessous (0,29 × 100 = 28,999…). */
		long c = (long)floor(x->disponibilite_pct.v * 100.0 + 1e-6);
		if (c > 10000)
			c = 10000;
		snprintf(v, sizeof v, "%ld%c%02ld", c / 100, t->virgule, c % 100);
		unite = "%";
	} else {
		snprintf(v, sizeof v, "%s", t->non_renseigne);
	}
	mh_pubv_kpi(b, LG(l, "Disponibilité", "Availability"), v, unite, x->disponibilite_pct.connu ? sous : "");
	mh_buf_free(&rel);
	mh_buf_puts(b, "</div><p style=\"margin:14px 0 0;font-size:13px;color:var(--mut)\">");
	if (periode) {
		mh_buf_puts(b, LG(l, "Volume et disponibilité mesurés ", "Volume and availability measured "));
		mh_pubv_periode(b, l, x->mesure_debut, x->mesure_fin - 1); /* fin exclue : dernier jour mesuré */
		mh_buf_puts(b, LG(l, " ; la disponibilité est la part des contrôles automatiques du service réussis.",
				  "; availability is the share of successful automatic checks of the service."));
	} else {
		mh_buf_puts(b, LG(l, "Volume et disponibilité non renseignés : rien n’a été mesuré pour cette année.",
				  "Volume and availability not given: nothing was measured for this year."));
	}
	mh_buf_puts(b, "</p></section>");

	const char *libres[2][3] = {
		{"disk", LG(l, "Coûts", "Costs"), choisir(l, x->couts_fr, x->couts_en)},
		{"user", LG(l, "Soutiens", "Supporters"), choisir(l, x->soutiens_fr, x->soutiens_en)},
	};
	/* Badge des coûts : « écrit par » l'exploitant réglé par l'administrateur (nom propre, jamais
	 * traduit), sinon « l'administrateur ». */
	char par[320]; /* « written by » et 60 caractères de 4 octets au plus (nom_hub.h) */
	const char *qui = d->exploitant;
	if (vide(qui))
		qui = LG(l, MH_PUB_EXPLOITANT_FR, MH_PUB_EXPLOITANT_EN);
	snprintf(par, sizeof par, "%s %s", LG(l, "écrit par", "written by"), qui);
	for (int i = 0; i < 2; i++) {
		mh_pubv_panneau(b, libres[i][0], libres[i][1], i == 0 ? par : nullptr, "c6");
		mh_buf_puts(b, "<p style=\"margin:0 0 12px;font-size:14.5px;line-height:1.6;color:var(--ink2);max-width:70ch\">");
		html(b, libres[i][2] != nullptr ? libres[i][2] : t->non_renseigne, LIBRE_MAX, true);
		mh_buf_puts(b, "</p></section>");
	}
	mh_buf_puts(b, "</div>");
}

/* « (contact : …) » de l'opérateur, ou ce qui manque. */
static void contact(mh_buf *b, mh_pub_langue l, const mh_pub_aide *a)
{
	if (a != nullptr && !vide(a->contact)) {
		mh_buf_puts(b, LG(l, " (contact : ", " (contact: "));
		html(b, a->contact, 300, false);
		mh_buf_puts(b, ")");
	} else {
		mh_buf_puts(b, LG(l, " (contact non renseigné par l’opérateur)", " (contact not given by the operator)"));
	}
}

/* /aide : sommaire des chapitres et le chapitre
 * demandé, pour les utilisateurs du réseau. Les adresses, ports et points de montage cités sont
 * ceux de la configuration du hub ; ce qui n'est pas réglé est dit, jamais inventé. Les pages
 * citées ne le sont que si elles sont allumées. */
static void page_aide(mh_buf *b, const mh_pub_requete *q, mh_pub_langue l, const mh_pub_reglages *r,
		      const mh_pub_donnees *d)
{
	const mh_pub_aide *a = d->aide;
	int ch = q->chapitre >= 0 && q->chapitre < MH_PUB_AIDE_CHAPITRES ? q->chapitre : 0;
	bool etat = reglage(r, MH_PUB_R_ETAT) != 0, couv = reglage(r, MH_PUB_R_COUVERTURE) != 0,
	     recep = reglage(r, MH_PUB_R_RECEPTEURS) != 0;
	mh_buf_puts(b, "<div class=\"g\"><section class=\"p c4\">");
	mh_buf_putf(b, "<nav aria-label=\"%s\" style=\"display:flex;flex-direction:column;gap:4px\">",
		    LG(l, "Chapitres du manuel", "Manual chapters"));
	for (int i = 0; i < MH_PUB_AIDE_CHAPITRES; i++)
		mh_buf_putf(b,
			    "<a href=\"/aide?chapitre=%s&amp;lang=%s\"%s style=\"display:flex;align-items:center;min-height:44px;"
			    "padding:0 12px;border-radius:10px;font-size:14.5px;%s\">%s</a>",
			    CHAPITRES[i].nom, mh_pubv_code(l), i == ch ? " aria-current=\"page\"" : "",
			    i == ch ? "background:var(--p2);color:var(--ink);font-weight:600" : "",
			    LG(l, CHAPITRES[i].fr, CHAPITRES[i].en));
	mh_buf_puts(b, "</nav></section><div class=\"c8\"><article class=\"txt\">");
	const char *titre = LG(l, CHAPITRES[ch].fr, CHAPITRES[ch].en);
	switch (ch) {
	case 0: {
		mh_buf u;
		mh_buf_init(&u, 4096);
		html(&u, vide(d->nom_reseau) ? "RTKC Hub" : d->nom_reseau, 200, false);
		mh_buf_puts(&u, LG(l, " diffuse des corrections RTK : avec elles, un récepteur GNSS se place au centimètre.",
				   " broadcasts RTK corrections: with them, a GNSS receiver places itself to the centimetre."));
		mh_pubv_entete(b, titre, mh_buf_failed(&u) || u.data == nullptr ? "" : u.data, "");
		mh_buf_free(&u);
		mh_buf_putf(b, "<h2>%s</h2><ul><li>", LG(l, "Ce qu’il vous faut", "What you need"));
		mh_buf_puts(b, recep ? LG(l, "Un récepteur GNSS RTK : la page « Récepteurs compatibles » dit ceux qui ont été essayés.",
					  "An RTK GNSS receiver: the “Compatible receivers” page lists those that were tried.")
				     : LG(l, "Un récepteur GNSS RTK qui lit les corrections RTCM 3.",
					  "An RTK GNSS receiver that reads RTCM 3 corrections."));
		mh_buf_puts(b, LG(l, "</li><li>Un logiciel de terrain qui reçoit des corrections NTRIP.</li><li>Un compte du réseau : "
				     "demandez-le à l’opérateur",
				  "</li><li>Field software that receives NTRIP corrections.</li><li>An account on the network: ask "
				  "the operator"));
		contact(b, l, a);
		mh_buf_putf(b, ".</li></ul><h2>%s</h2><p>%s</p>", LG(l, "Ensuite", "Next"),
			    LG(l, "Le chapitre « Relier un rover » donne les trois réglages à faire.",
			       "The “Linking a rover” chapter gives the three settings to make."));
		break;
	}
	case 1:
		mh_pubv_entete(b, titre, LG(l, "Trois réglages suffisent dans votre logiciel de terrain.",
					    "Three settings are enough in your field software."),
			       "");
		mh_buf_puts(b, "<ol><li>");
		if (a != nullptr && !vide(a->caster_hote)) {
			mh_buf_puts(b, LG(l, "Adresse du caster : ", "Caster address: "));
			html(b, a->caster_hote, 253, false);
			if (a->caster_port != 0)
				mh_buf_putf(b, ", port %u.", a->caster_port);
			else
				mh_buf_puts(b, LG(l, " ; port : non disponible (l’opérateur n’a pas réglé le port public).",
						  "; port: not available (the operator has not set the public port)."));
		} else {
			mh_buf_puts(b, LG(l, "Adresse du caster : non disponible (l’opérateur n’a pas encore réglé l’adresse publique "
					     "du caster).",
					  "Caster address: not available (the operator has not set the public caster address yet)."));
		}
		mh_buf_puts(b, "</li><li>");
		if (a != nullptr && !vide(a->point_proche)) {
			mh_buf_puts(b, LG(l, "Point de montage : ", "Mountpoint: "));
			html(b, a->point_proche, 100, false);
			mh_buf_puts(b, LG(l, " pour la base la plus proche, ou le nom d’une base",
					  " for the nearest base, or the name of a base"));
		} else {
			mh_buf_puts(b, LG(l, "Point de montage : le nom d’une base", "Mountpoint: the name of a base"));
		}
		mh_buf_puts(b, ".");
		mh_buf_puts(b, LG(l, "</li><li>Identifiant et mot de passe : ceux de votre compte.</li></ol>",
				  "</li><li>Username and password: those of your account.</li></ol>"));
		mh_buf_putf(b, "<h2>%s</h2><p>", LG(l, "Si le fixe ne vient pas", "If the fix does not come"));
		mh_buf_puts(b, etat ? LG(l, "Regardez la page État : si un service est dégradé, il est nommé là-bas.",
					 "Look at the Status page: if a service is degraded, it is named there.")
				    : LG(l, "Vérifiez que l’antenne voit le ciel et que l’âge des corrections reste de quelques "
					    "secondes ; si cela dure, écrivez à l’opérateur.",
					 "Check that the antenna sees the sky and that the correction age stays at a few seconds; "
					 "if it lasts, write to the operator."));
		mh_buf_puts(b, "</p>");
		break;
	case 2: {
		mh_pubv_entete(b, titre, LG(l, "Une base est un récepteur GNSS fixe, posé à demeure, qui envoie ses mesures au réseau.",
					    "A base is a fixed GNSS receiver, installed for good, that sends its measurements to the network."),
			       "");
		mh_buf_puts(b, LG(l, "<ol><li>Demandez à l’opérateur un compte de propriétaire de base", "<ol><li>Ask the operator for a base owner account"));
		contact(b, l, a);
		mh_buf_puts(b, LG(l, ".</li><li>Installez le logiciel Station sur un petit ordinateur relié au récepteur (un Raspberry Pi "
				     "suffit) : sa page de réglages vous guide.</li><li>Inscrivez la base depuis la Station ; "
				     "l’opérateur la valide, puis elle sert les rovers.</li></ol>",
				  ".</li><li>Install the Station software on a small computer linked to the receiver (a Raspberry Pi "
				  "is enough): its settings page guides you.</li><li>Register the base from the Station; the "
				  "operator validates it, then it serves rovers.</li></ol>"));
		mh_buf_putf(b, "<h2>%s</h2><p>", LG(l, "Position publiée", "Published position"));
		if (couv) {
			mh_buf_puts(b, LG(l, "Une base ne paraît sur la page « Couverture » qu’avec l’accord de son propriétaire, à une "
					     "position arrondie (environ ",
					  "A base appears on the “Coverage” page only with its owner’s consent, at a rounded "
					  "position (about "));
			milliers(b, l, reglage(r, MH_PUB_R_ARRONDI_M));
			mh_buf_puts(b, " m).");
		} else {
			mh_buf_puts(b, LG(l, "Ce réseau ne publie pas la position de ses bases.",
					  "This network does not publish the position of its bases."));
		}
		mh_buf_puts(b, "</p>");
		break;
	}
	default:
		mh_pubv_entete(b, titre, LG(l, "Les réponses aux questions les plus courantes.", "Answers to the most common questions."),
			       "");
		mh_buf_putf(b, "<h2>%s</h2><p>%s</p>", LG(l, "Mes positions sont-elles gardées ?", "Are my positions kept?"),
			    LG(l, "La position approchée que votre logiciel envoie sert à choisir la base ; la page « Vie privée » "
				  "dit ce qui est gardé, et combien de temps.",
			       "The approximate position your software sends is used to choose the base; the “Privacy” page "
			       "says what is kept, and for how long."));
		mh_buf_putf(b, "<h2>%s</h2><p>%s</p>", LG(l, "Quels récepteurs marchent ?", "Which receivers work?"),
			    recep ? LG(l, "La page « Récepteurs compatibles » dit ceux qui ont été essayés avec ce réseau.",
				       "The “Compatible receivers” page lists those tried with this network.")
				  : LG(l, "Tout récepteur RTK qui lit les corrections RTCM 3 ; l’opérateur n’a pas publié de liste.",
				       "Any RTK receiver that reads RTCM 3 corrections; the operator has not published a list."));
		mh_buf_putf(b, "<h2>%s</h2><p>", LG(l, "Le service est-il en panne ?", "Is the service down?"));
		if (etat) {
			mh_buf_puts(b, LG(l, "La page « État » le dit, mise à jour en continu.", "The “Status” page says so, kept up to date."));
		} else {
			mh_buf_puts(b, LG(l, "Écrivez à l’opérateur", "Write to the operator"));
			contact(b, l, a);
			mh_buf_puts(b, ".");
		}
		mh_buf_puts(b, "</p>");
	}
	mh_buf_puts(b, "</article></div></div>");
}

/* Durée « N h » ou « N jours », séparateur des milliers selon la langue. */
static void duree(mh_buf *b, mh_pub_langue l, unsigned v, bool heures)
{
	milliers(b, l, v);
	if (heures)
		mh_buf_puts(b, " h");
	else
		mh_buf_puts(b, v == 1 ? LG(l, " jour", " day") : LG(l, " jours", " days"));
}

/* /vie-privee : responsable du traitement
 * (mentions légales écrites par l'administrateur), ce que le hub reçoit, durées de conservation en
 * vigueur dans ce hub, droits ; les mentions légales publiées suivent le pied (ancre #mentions,
 * apres_pied, écrit par mh_pub_rendre). */
static void page_vie_privee(mh_buf *b, mh_pub_langue l, const mh_pub_donnees *d)
{
	const mh_pub_vie_privee *v = d->vie_privee;
	bool org = v != nullptr && !vide(v->organisation), ct = v != nullptr && !vide(v->contact);
	mh_buf_puts(b, "<article class=\"txt\">");
	mh_pubv_entete(b, LG(l, "Vie privée des utilisateurs de rovers", "Privacy of rover users"),
		       LG(l, "La position d’un rover est celle d’une personne, d’un engin ou d’un chantier. Ce réseau n’en garde "
			     "que ce qu’il faut pour servir les corrections et se protéger des abus.",
			  "A rover’s position is that of a person, a machine or a site. This network keeps only what is needed "
			  "to serve corrections and guard against abuse."),
		       "");
	mh_buf_putf(b, "<p><strong>%s</strong> ", LG(l, "Responsable du traitement :", "Data controller:"));
	if (org || ct) {
		if (org)
			html(b, v->organisation, 300, false);
		else
			mh_buf_puts(b, LG(l, "nom non disponible (pas encore écrit dans les mentions légales)",
					  "name not available (not yet written in the legal notice)"));
		mh_buf_puts(b, ", ");
		if (ct)
			html(b, v->contact, 300, false);
		else
			mh_buf_puts(b, LG(l, "contact non disponible (pas encore écrit dans les mentions légales)",
					  "contact not available (not yet written in the legal notice)"));
		if (!vide(v->dpo)) { /* facultatif (RGPD, art. 37) : cité seulement s'il est désigné */
			mh_buf_puts(b, LG(l, ". Délégué à la protection des données : ", ". Data protection officer: "));
			html(b, v->dpo, 300, false);
		}
		mh_buf_puts(b, ".</p>");
	} else {
		mh_buf_puts(b, LG(l, "non disponible (l’administrateur n’a pas encore rempli les mentions légales).</p>",
				  "not available (the administrator has not filled in the legal notice yet).</p>"));
	}
	mh_buf_putf(b, "<h2>%s</h2><p>%s</p><h2>%s</h2></article>", LG(l, "Ce que le hub reçoit", "What the hub receives"),
		    LG(l, "La position approchée que votre logiciel envoie pour choisir la base la plus proche.",
		       "The approximate position your software sends to choose the nearest base."),
		    LG(l, "Ce qu’il garde, et combien de temps", "What it keeps, and for how long"));
	mh_pubv_panneau(b, "clock", LG(l, "Durées de conservation", "Retention periods"), nullptr, "");
	const char *tetes[2] = {LG(l, "Donnée", "Data"), LG(l, "Conservation", "Kept for")};
	mh_pubv_tableau(b, LG(l, "Ce que le hub garde, et combien de temps", "What the hub keeps, and for how long"), tetes, 2,
			320);
	mh_buf_putf(b, "<tr><td>%s</td><td>", LG(l, "Trace des positions d’une session", "Position trace of a session"));
	if (v != nullptr && v->trace_aucune) {
		mh_buf_puts(b, LG(l, "aucune trace gardée : la position sert en direct, puis la session n’en garde qu’un arrondi à 0,1°",
				  "no trace kept: the position is used live, then the session keeps only a value rounded to 0.1°"));
	} else if (v != nullptr && v->trace_h != 0) {
		duree(b, l, v->trace_h, true);
		mh_buf_puts(b, LG(l, ", puis effacée", ", then erased"));
	} else {
		mh_buf_puts(b, LG(l, "non disponible (durée non lue)", "not available (period not read)"));
	}
	mh_buf_putf(b, "</td></tr><tr><td>%s</td><td>", LG(l, "Journal des connexions", "Connection log"));
	if (v != nullptr && v->journal_j != 0) {
		duree(b, l, v->journal_j, false);
	} else {
		mh_buf_puts(b, LG(l, "non disponible (durée de conservation non réglée : RETENTION_DAYS)",
				  "not available (retention period not set: RETENTION_DAYS)"));
	}
	/* Journal détaillé du caster : seulement pendant qu'il est allumé. */
	if (v != nullptr && v->detail != nullptr && !strcmp(v->detail, "always")) {
		mh_buf_putf(b, "</td></tr><tr><td>%s</td><td>%s",
			    LG(l, "Journal du caster : adresse IP entière et position exacte",
			       "Caster log: full IP address and exact position"),
			    LG(l, "30 jours au plus, puis effacées", "30 days at most, then erased"));
	} else if (v != nullptr && v->detail != nullptr && strlen(v->detail) > 16) {
		mh_buf_putf(b, "</td></tr><tr><td>%s</td><td>%s ",
			    LG(l, "Journal de dépannage : adresse IP entière et position exacte",
			       "Troubleshooting log: full IP address and exact position"),
			    LG(l, "24 h au plus, effacé le", "24 h at most, erased on"));
		mh_buf_putf(b, "%.10s %.5s UTC", v->detail, v->detail + 11);
	}
	mh_buf_putf(b, "</td></tr><tr><td>%s</td><td>%s</td></tr>", LG(l, "Compte et adresse de courriel", "Account and e-mail address"),
		    LG(l, "tant que le compte existe", "as long as the account exists"));
	mh_pubv_tableau_fin(b);
	mh_buf_putf(b, "</section><article class=\"txt\"><h2>%s</h2><p>%s</p></article>", LG(l, "Vos droits", "Your rights"),
		    ct ? LG(l, "Vous pouvez demander à voir, corriger ou effacer vos données en écrivant à l’adresse ci-dessus.",
			    "You can ask to see, correct or erase your data by writing to the address above.")
		       : LG(l, "Vous pouvez demander à voir, corriger ou effacer vos données à l’opérateur du réseau ; son adresse "
			       "n’est pas encore publiée.",
			    "You can ask the network operator to see, correct or erase your data; their address is not "
			    "published yet."));
}

/* Mentions légales publiées (partie ajoutée après le pied, ancre #mentions), ou ce qui manque. */
static void mentions(mh_buf *b, mh_pub_langue l, const mh_pub_donnees *d)
{
	mh_buf_puts(b, "<article class=\"txt\" id=\"mentions\">");
	if (d->vie_privee != nullptr && !vide(d->vie_privee->mentions_html))
		mh_buf_puts(b, d->vie_privee->mentions_html);
	else
		mh_buf_putf(b, "<h2>%s</h2><p>%s</p>", LG(l, "Mentions légales", "Legal notice"),
			    LG(l, "Non disponibles : l’administrateur ne les a pas encore publiées.",
			       "Not available: the administrator has not published them yet."));
	mh_buf_puts(b, "</article>");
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
	char suite[32], titre[48];
	mh_pubv_cadre c = cadre(q, r, d, suite, sizeof suite, titre, sizeof titre);
	mh_buf apres;
	mh_buf_init(&apres, MH_PUB_PAGE_MAX);
	if (q->page == MH_PUB_VIE_PRIVEE)
		mentions(&apres, l, d);
	else if (q->page == MH_PUB_ROVER) {
		mh_pub_rover_ajouts(&apres, l, d);
		c.tete = mh_pub_rover_tete(l); /* scripts de l'application, manifeste */
	}
	if (mh_buf_failed(&apres)) {
		mh_buf_free(&apres);
		return -1;
	}
	c.apres_pied = apres.data;
	mh_pubv_tete(out, &c);
	switch (q->page) {
	case MH_PUB_ETAT:
		page_etat(out, t, l, d);
		break;
	case MH_PUB_COUVERTURE:
		page_couverture(out, t, l, r, d);
		break;
	case MH_PUB_RECEPTEURS:
		page_recepteurs(out, t, l, d);
		break;
	case MH_PUB_AIDE:
		page_aide(out, q, l, r, d);
		break;
	case MH_PUB_VIE_PRIVEE:
		page_vie_privee(out, l, d);
		break;
	case MH_PUB_ROVER:
		mh_pub_rover_page(out, l, d);
		break;
	default:
		page_bilan(out, t, l, d);
	}
	mh_pubv_pied(out, &c);
	mh_buf_free(&apres);
	return mh_buf_failed(out) ? -1 : 0;
}

/* Page « fonction éteinte » (dessin de la page éteinte du back-office : carte en
 * pointillés, pastille au cadenas, titre, deux phrases, un bouton), écrite avec la feuille des pages
 * publiques : les déclarations de la classe offcard de hub.css, qui n'est pas dans publiques.css,
 * sont dans l'attribut style. Le bouton mène à une page allumée ;
 * aucune page allumée : pas de bouton. */
static int rover_eteinte(mh_pub_langue langue, const mh_pub_reglages *r, const char *nom, bool sans_operateurs, mh_buf *out);

int mh_pub_rendre_eteinte(mh_pub_page page, mh_pub_langue langue, const mh_pub_reglages *r, const char *nom, mh_buf *out)
{
	return mh_pub_rendre_eteinte_pour(page, langue, r, nom, false, out);
}

int mh_pub_rendre_eteinte_pour(mh_pub_page page, mh_pub_langue langue, const mh_pub_reglages *r, const char *nom,
			       bool sans_operateurs, mh_buf *out)
{
	if ((unsigned)page >= MH_PUB_NPAGES)
		return -1;
	if (page == MH_PUB_ROVER)
		return rover_eteinte(langue, r, nom, sans_operateurs, out); /* page éteinte propre à /rover */
	mh_pub_langue l = langue == MH_PUB_EN ? MH_PUB_EN : MH_PUB_FR;
	unsigned allumees = allumees_vigie(r) & ~(1u << VIGIE[page]);
	mh_pubv_cadre c = {.page = VIGIE[page], .langue = l, .nom = nom, .allumees = allumees, .sans_operateurs = sans_operateurs,
			   .titre = LG(l, "Page éteinte", "Page off")};
	mh_pubv_tete(out, &c);
	mh_pubv_entete(out, mh_pubv_nom_menu(VIGIE[page], l),
		       LG(l, "Cette page n’est pas publiée par ce réseau.", "This page is not published by this network."), "");
	mh_buf_putf(out,
		    "<div class=\"g\"><section class=\"p c12\" style=\"border-style:dashed;border-color:var(--ink2);display:flex;"
		    "flex-direction:column;gap:14px;align-items:flex-start\"><span style=\"display:inline-flex;align-items:center;"
		    "gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid var(--ink2);color:var(--ink);"
		    "font-size:12.500px;font-weight:600;white-space:nowrap\"><svg aria-hidden=\"true\" width=\"14\" height=\"14\" "
		    "viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"var(--ink2)\" stroke-width=\"2\" stroke-linecap=\"round\" "
		    "stroke-linejoin=\"round\" style=\"flex:none\"><rect x=\"5\" y=\"10.500\" width=\"14\" height=\"10\" rx=\"2\"/>"
		    "<path d=\"M8 10.500V8a4 4 0 0 1 8 0v2.500\"/></svg>%s</span><h2 style=\"margin:0;font-family:" MH_PUBV_DISP
		    ";font-weight:600;font-size:26px;letter-spacing:-.01em\">%s</h2><p style=\"margin:0;font-size:15px;"
		    "line-height:1.55;color:var(--ink2);max-width:62ch\">%s</p><p style=\"margin:0;font-size:14px;line-height:1.55;"
		    "color:var(--ink2);max-width:62ch\">%s</p>",
		    LG(l, "Éteinte par l’administrateur", "Turned off by the administrator"),
		    LG(l, "Cette page est éteinte sur ce hub.", "This page is off on this hub."),
		    LG(l, "L’administrateur de ce hub ne l’a pas publiée. Rien n’est en panne : elle paraîtra à cette adresse le "
			  "jour où il l’allumera.",
		       "The administrator of this hub has not published it. Nothing is broken: it will appear at this address the "
		       "day they turn it on."),
		    LG(l, "Tant qu’elle est éteinte, elle ne montre aucune donnée.", "While it is off, it shows no data."));
	for (unsigned v = 0; v < MH_PUBV_N; v++) {
		if ((allumees & (1u << v)) == 0)
			continue;
		mh_buf_putf(out,
			    "<div style=\"display:flex;gap:10px;flex-wrap:wrap\"><a class=\"rbtn\" href=\"%s?lang=%s\"><svg "
			    "aria-hidden=\"true\" width=\"16\" height=\"16\" viewBox=\"0 0 24 24\" fill=\"none\" "
			    "stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\" "
			    "style=\"flex:none\"><path d=\"M5 12h14M13.500 6.500 19 12l-5.500 5.500\"/></svg>%s</a></div>",
			    mh_pubv_chemin((mh_pubv_page)v), mh_pubv_code(l), mh_pubv_nom_menu((mh_pubv_page)v, l));
		break; /* la première page allumée du menu */
	}
	mh_buf_puts(out, "</section></div>");
	mh_pubv_pied(out, &c);
	return mh_buf_failed(out) ? -1 : 0;
}

/* Page « fonction éteinte » de /rover (dessin de l'application des rovers). */
int mh_pub_rendre_rover_eteinte(mh_pub_langue langue, const mh_pub_reglages *r, const char *nom, mh_buf *out)
{
	return rover_eteinte(langue, r, nom, false, out);
}

static int rover_eteinte(mh_pub_langue langue, const mh_pub_reglages *r, const char *nom, bool sans_operateurs, mh_buf *out)
{
	mh_pub_requete q = {.page = MH_PUB_ROVER, .langue = langue == MH_PUB_EN ? MH_PUB_EN : MH_PUB_FR,
			    .sans_operateurs = sans_operateurs};
	mh_pub_donnees d = {.nom_reseau = nom};
	char suite[32], titre[48];
	mh_pubv_cadre c = cadre(&q, r, &d, suite, sizeof suite, titre, sizeof titre);
	mh_pubv_tete(out, &c);
	mh_pub_rover_eteinte(out, q.langue);
	mh_pubv_pied(out, &c);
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
	uint64_t generation; /* +1 à chaque cache vidé : une page calculée avant n'y entre plus */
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
	p->generation++;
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
	return a->page == b->page && a->format == b->format && a->langue == b->langue && a->annee == b->annee &&
	       a->chapitre == b->chapitre && a->sans_operateurs == b->sans_operateurs;
}

void mh_pub_preparer(mh_pub *p, const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
		     size_t nl, const unsigned char *ip, size_t nip, int64_t ms, mh_pub_reponse *out, mh_pub_calcul *k)
{
	mh_pub_preparer_pour(p, chemin, nc, requete, nr, langues, nl, ip, nip, ms, false, out, k);
}

void mh_pub_preparer_pour(mh_pub *p, const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
			  size_t nl, const unsigned char *ip, size_t nip, int64_t ms, bool sans_operateurs, mh_pub_reponse *out,
			  mh_pub_calcul *k)
{
	*out = (mh_pub_reponse){.statut = 404};
	*k = (mh_pub_calcul){0};
	mh_pub_requete q;
	if (p == nullptr || !mh_pub_route(chemin, nc, requete, nr, langues, nl, &q))
		return;
	q.sans_operateurs = sans_operateurs;
	out->langue = q.langue;
	out->page = q.page;
	if (reglage(&p->r, (mh_pub_reglage)q.page) == 0) {
		out->eteinte = true;
		return; /* page éteinte : rien de plus n'est calculé ni retenu */
	}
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
	for (size_t i = 0; i < CACHE_N; i++) {
		entree *e = &p->cache[i];
		if (e->pris && meme_demande(&e->q, &q) && ms >= e->ecrit_ms && ms < e->fin_ms) {
			out->statut = 200;
			out->corps = e->corps;
			out->n = e->n;
			out->du_cache = true;
			return;
		}
	}
	out->statut = 503;
	*k = (mh_pub_calcul){.calculer = true, .q = q, .r = p->r, .ms = ms, .generation = p->generation};
}

int mh_pub_calculer(const mh_pub_calcul *k, mh_pub_source *source, void *ctx, mh_buf *page)
{
	if (k == nullptr || !k->calculer || source == nullptr)
		return -1;
	mh_pub_donnees d = {0};
	int s = source(ctx, &k->q, &d);
	if (s != 0)
		return s == 1 ? 1 : -1;
	return mh_pub_rendre(&k->q, &k->r, &d, page) == 0 ? 0 : -1;
}

void mh_pub_garder(mh_pub *p, const mh_pub_calcul *k, const char *corps, size_t n)
{
	if (p == nullptr || k == nullptr || !k->calculer || corps == nullptr || k->generation != p->generation)
		return; /* réglages ou données publiées changés pendant le calcul : servie, pas gardée */
	entree *libre = nullptr, *ancienne = &p->cache[0];
	for (size_t i = 0; i < CACHE_N; i++) {
		entree *e = &p->cache[i];
		if (e->pris && meme_demande(&e->q, &k->q)) {
			if (e->ecrit_ms > k->ms)
				return; /* un autre fil a gardé une page plus récente */
			libre = e;
			break;
		}
		if (libre == nullptr && (!e->pris || k->ms < e->ecrit_ms || k->ms >= e->fin_ms))
			libre = e;
		if (e->ecrit_ms < ancienne->ecrit_ms)
			ancienne = e;
	}
	char *copie = malloc(n + 1);
	if (copie == nullptr)
		return; /* servie quand même, sans être gardée */
	memcpy(copie, corps, n);
	copie[n] = 0;
	entree *e = libre != nullptr ? libre : ancienne;
	free(e->corps);
	*e = (entree){.pris = true, .q = k->q, .ecrit_ms = k->ms,
		      .fin_ms = k->ms + (int64_t)reglage(&k->r, MH_PUB_R_CACHE_S) * 1000, .corps = copie, .n = n};
}

void mh_pub_servir(mh_pub *p, const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
		   size_t nl, const unsigned char *ip, size_t nip, int64_t ms, mh_pub_source *source, void *ctx,
		   mh_pub_reponse *out)
{
	mh_pub_calcul k;
	mh_pub_preparer(p, chemin, nc, requete, nr, langues, nl, ip, nip, ms, out, &k);
	if (!k.calculer)
		return;
	mh_buf_reset(&p->dernier);
	int s = mh_pub_calculer(&k, source, ctx, &p->dernier);
	if (s != 0) {
		out->statut = s == 1 ? 404 : 503;
		return;
	}
	mh_pub_garder(p, &k, p->dernier.data, p->dernier.len);
	out->statut = 200;
	out->corps = p->dernier.data;
	out->n = p->dernier.len;
	/* gardée : le corps est celui du cache (valable jusqu'au prochain appel, comme avant) */
	for (size_t i = 0; i < CACHE_N; i++) {
		entree *e = &p->cache[i];
		if (e->pris && meme_demande(&e->q, &k.q) && e->ecrit_ms == k.ms && e->n == p->dernier.len) {
			out->corps = e->corps;
			break;
		}
	}
}
