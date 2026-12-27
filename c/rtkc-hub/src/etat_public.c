/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Page d'état publique : fonctions pures (voir etat_public.h). */
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "etat_public.h"
#include "http.h"
#include "nom_hub.h"
#include "publiques.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ textes */

/* Une ligne par texte : français (source), puis chaque langue de mh_etat_langue, dans l'ordre. */
/* Une ligne par texte : français (source), puis chaque langue de mh_etat_langue, dans l'ordre.
 * es, de, it : traductions À FAIRE RELIRE par un locuteur natif (docs/hub-c/langues-a-relire.md). */
static const char *const TEXTES[MH_ETAT_NTEXTES][MH_ETAT_NLANGUES] = {
	[MH_ETAT_T_TITRE] = {"État des points de montage", "Mountpoint status", "Estado de los puntos de montaje",
			     "Status der Mountpoints", "Stato dei mountpoint"},
	[MH_ETAT_T_INTRO] = {"Bases de ce caster et ce qu’elles diffusent. Page publique, mise à jour toutes les 30 secondes.",
			     "Base stations of this caster and what they broadcast. Public page, updated every 30 seconds.",
			     "Estaciones base de este caster y lo que difunden. Página pública, actualizada cada 30 segundos.",
			     "Basisstationen dieses Casters und was sie senden. Öffentliche Seite, alle 30 Sekunden aktualisiert.",
			     "Stazioni base di questo caster e ciò che trasmettono. Pagina pubblica, aggiornata ogni 30 secondi."},
	[MH_ETAT_T_MAJ] = {"Mise à jour :", "Updated:", "Actualizado:", "Aktualisiert:", "Aggiornato:"},
	[MH_ETAT_T_EN_LIGNE_TOTAL] = {"en ligne", "online", "en línea", "online", "in linea"},
	[MH_ETAT_T_COL_MP] = {"Point de montage", "Mountpoint", "Punto de montaje", "Mountpoint", "Mountpoint"},
	[MH_ETAT_T_COL_ID] = {"Identifiant", "Identifier", "Identificador", "Kennung", "Identificativo"},
	[MH_ETAT_T_COL_PAYS] = {"Pays", "Country", "País", "Land", "Paese"},
	[MH_ETAT_T_COL_ETAT] = {"État", "Status", "Estado", "Status", "Stato"},
	[MH_ETAT_T_COL_AGE] = {"Âge des données", "Data age", "Antigüedad de los datos", "Alter der Daten",
			       "Età dei dati"},
	[MH_ETAT_T_COL_DEBIT] = {"Débit", "Data rate", "Tasa de datos", "Datenrate", "Velocità dati"},
	[MH_ETAT_T_COL_MSG] = {"Messages RTCM", "RTCM messages", "Mensajes RTCM", "RTCM-Nachrichten", "Messaggi RTCM"},
	[MH_ETAT_T_COL_CONST] = {"Constellations", "Constellations", "Constelaciones", "Konstellationen", "Costellazioni"},
	[MH_ETAT_T_COL_POS] = {"Position (à 1 km près)", "Position (to within 1 km)", "Posición (con 1 km de precisión)",
			       "Position (auf 1 km genau)", "Posizione (con precisione di 1 km)"},
	[MH_ETAT_T_EN_LIGNE] = {"en ligne", "online", "en línea", "online", "in linea"},
	[MH_ETAT_T_HORS_LIGNE] = {"hors ligne", "offline", "fuera de línea", "offline", "fuori linea"},
	[MH_ETAT_T_JAMAIS] = {"jamais", "never", "nunca", "nie", "mai"},
	[MH_ETAT_T_AUCUNE_BASE] = {"Aucune base n’est publiée pour l’instant.", "No base station is published yet.",
				   "Todavía no se ha publicado ninguna estación base.",
				   "Noch ist keine Basisstation veröffentlicht.",
				   "Nessuna stazione base è ancora pubblicata."},
	[MH_ETAT_T_VIE_PRIVEE] = {"Aucune donnée personnelle sur cette page : ni rover, ni adresse IP, ni compte. "
				  "Seules les bases dont le propriétaire a donné son accord sont montrées ; "
				  "leurs positions sont arrondies à une grille d’environ 1 km.",
				  "No personal data on this page: no rover, no IP address, no account. "
				  "Only base stations whose owner agreed are shown; "
				  "their positions are rounded to a grid of about 1 km.",
				  "Ningún dato personal en esta página: ni rover, ni dirección IP, ni cuenta. "
				  "Solo se muestran las estaciones base cuyo propietario ha dado su consentimiento; "
				  "sus posiciones se redondean a una cuadrícula de aproximadamente 1 km.",
				  "Keine personenbezogenen Daten auf dieser Seite: kein Rover, keine IP-Adresse, kein Konto. "
				  "Es werden nur Basisstationen gezeigt, deren Eigentümer zugestimmt hat; "
				  "ihre Positionen sind auf ein Raster von etwa 1 km gerundet.",
				  "Nessun dato personale in questa pagina: nessun rover, nessun indirizzo IP, nessun account. "
				  "Sono mostrate solo le stazioni base il cui proprietario ha dato il consenso; "
				  "le loro posizioni sono arrotondate a una griglia di circa 1 km."},
	[MH_ETAT_T_LICENCE] = {"Logiciel libre, licence AGPL-3.0", "Free software, AGPL-3.0 licence",
			       "Software libre, licencia AGPL-3.0", "Freie Software, Lizenz AGPL-3.0",
			       "Software libero, licenza AGPL-3.0"},
	[MH_ETAT_T_CODE_SOURCE] = {"Code source", "Source code", "Código fuente", "Quellcode", "Codice sorgente"},
	[MH_ETAT_T_LANGUE] = {"Langue", "Language", "Idioma", "Sprache", "Lingua"},
	[MH_ETAT_T_UNITE_JOUR] = {"j", "d", "d", "T", "g"},
};

/* Code, nom de la langue dans cette langue, virgule décimale. */
static const struct {
	const char *code, *nom;
	char decimale;
} LANGUES[MH_ETAT_NLANGUES] = {
	[MH_ETAT_FR] = {"fr", "Français", ','},
	[MH_ETAT_EN] = {"en", "English", '.'},
	[MH_ETAT_ES] = {"es", "Español", ','},
	[MH_ETAT_DE] = {"de", "Deutsch", ','},
	[MH_ETAT_IT] = {"it", "Italiano", ','},
};

const char *mh_etat_texte(mh_etat_langue l, mh_etat_texte_id t)
{
	if ((unsigned)l >= MH_ETAT_NLANGUES)
		l = MH_ETAT_FR;
	if ((unsigned)t >= MH_ETAT_NTEXTES)
		return "";
	const char *s = TEXTES[t][l];
	return s ? s : TEXTES[t][MH_ETAT_FR];
}

const char *mh_etat_code(mh_etat_langue l)
{
	return (unsigned)l < MH_ETAT_NLANGUES ? LANGUES[l].code : LANGUES[MH_ETAT_FR].code;
}

mh_etat_langue mh_etat_langue_de(const char *s, size_t n)
{
	if (s)
		for (int l = 0; l < MH_ETAT_NLANGUES; l++)
			if (strlen(LANGUES[l].code) == n && !memcmp(LANGUES[l].code, s, n))
				return (mh_etat_langue)l;
	return MH_ETAT_FR;
}

/* Poids « q » d'un élément d'Accept-Language (texte après le « ; »), en millièmes ; 1000 si absent ou
 * illisible d'une façon qui ne l'annule pas ; 0 pour « q=0 ». */
static unsigned poids_q(const char *p, size_t n)
{
	size_t i = 0;
	while (i < n) {
		while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == ';'))
			i++;
		if (i + 1 < n && (p[i] == 'q' || p[i] == 'Q') && p[i + 1] == '=') {
			i += 2;
			if (i >= n || (p[i] != '0' && p[i] != '1'))
				return 0;
			unsigned v = p[i] == '1' ? 1000U : 0U;
			i++;
			if (i < n && p[i] == '.') {
				i++;
				unsigned m = 100;
				while (i < n && p[i] >= '0' && p[i] <= '9') {
					if (v < 1000)
						v += (unsigned)(p[i] - '0') * m;
					m /= 10;
					i++;
				}
			}
			return v > 1000 ? 1000 : v;
		}
		while (i < n && p[i] != ';')
			i++;
	}
	return 1000;
}

mh_etat_langue mh_etat_langue_accept(const char *s, size_t n)
{
	if (!s)
		return MH_ETAT_FR;
	if (n > MH_ETAT_LANGUES_MAX)
		n = MH_ETAT_LANGUES_MAX;
	mh_etat_langue choix = MH_ETAT_FR;
	unsigned meilleur = 0;
	size_t i = 0;
	while (i < n) {
		size_t fin = i;
		while (fin < n && s[fin] != ',')
			fin++;
		size_t a = i;
		while (a < fin && (s[a] == ' ' || s[a] == '\t'))
			a++;
		size_t b = a;
		while (b < fin && ((s[b] >= 'a' && s[b] <= 'z') || (s[b] >= 'A' && s[b] <= 'Z')))
			b++;
		/* langue principale de deux lettres, suivie de rien, d'un sous-code ou des paramètres */
		bool forme = b - a == 2 && (b == fin || s[b] == '-' || s[b] == ';' || s[b] == ' ' || s[b] == '\t');
		if (forme) {
			char c0 = (char)(s[a] | 0x20), c1 = (char)(s[a + 1] | 0x20);
			size_t pv = b;
			while (pv < fin && s[pv] != ';')
				pv++;
			unsigned q = pv < fin ? poids_q(s + pv + 1, fin - pv - 1) : 1000;
			for (int l = 0; l < MH_ETAT_NLANGUES; l++)
				if (LANGUES[l].code[0] == c0 && LANGUES[l].code[1] == c1 && q > meilleur) {
					meilleur = q;
					choix = (mh_etat_langue)l;
				}
		}
		i = fin + 1;
	}
	return choix;
}

/* ------------------------------------------------------------------ réglage */

bool mh_etat_reglage_lire(const char *txt, size_t n, bool *actif)
{
	if (!txt || n == 0 || n > MH_ETAT_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *a = json_object_get(v, "enabled");
		if (json_is_boolean(a)) {
			*actif = json_is_true(a);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}

/* ------------------------------------------------------------------ rendu */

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
		case '\'':
			mh_buf_puts(b, "&#39;");
			break;
		default:
			mh_buf_putc(b, s[i]);
		}
}

static void esc_s(mh_buf *b, const char *s)
{
	esc(b, s, strlen(s));
}

#define TIRET "—"
enum { NCHAMPS = 11 }; /* STR;mp;identifiant;…;pays(8);lat(9);lon(10) */

/* Découpe la ligne sur « ; » : nombre de champs (au plus NCHAMPS). */
static size_t champs(const char *l, size_t n, const char **f, size_t *fl)
{
	size_t k = 0, a = 0;
	for (size_t i = 0; i <= n && k < NCHAMPS; i++)
		if (i == n || l[i] == ';') {
			f[k] = l + a;
			fl[k++] = i - a;
			a = i + 1;
		}
	return k;
}

/* Texte d'un champ : échappé s'il est en UTF-8 valide et non vide, sinon un tiret. */
static void champ(mh_buf *b, const char *s, size_t n)
{
	if (n && n <= 200 && mh_utf8_valid(s, n))
		esc(b, s, n);
	else
		mh_buf_puts(b, TIRET);
}

/* Coordonnée de la table des sources, lue si c'est un nombre décimal simple dans [-max, max] ;
 * sinon faux. */
static bool coordonnee(const char *s, size_t n, double max, double *out)
{
	if (n == 0 || n > 24)
		return false;
	char t[32];
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= '0' && c <= '9') || c == '.' || ((c == '-' || c == '+') && i == 0)))
			return false;
		t[i] = c;
	}
	t[n] = '\0';
	char *fin = nullptr;
	double v = strtod(t, &fin);
	if (fin != t + n || !isfinite(v) || fabs(v) > max)
		return false;
	*out = v;
	return true;
}

/* Âge : « 12 s », « 5 min », « 3 h », « 2 j » ; tiret si négatif ou non fini. */
static void age(mh_buf *b, mh_etat_langue l, double s)
{
	if (!isfinite(s) || s < 0 || s > 1e12) {
		mh_buf_puts(b, TIRET);
		return;
	}
	long long v = (long long)s;
	if (v < 120)
		mh_buf_putf(b, "%lld s", v);
	else if (v < 7200)
		mh_buf_putf(b, "%lld min", v / 60);
	else if (v < 172800)
		mh_buf_putf(b, "%lld h", v / 3600);
	else {
		mh_buf_putf(b, "%lld ", v / 86400);
		esc_s(b, mh_etat_texte(l, MH_ETAT_T_UNITE_JOUR));
	}
}

/* Débit avec une décimale, virgule ou point selon la langue. */
static void debit(mh_buf *b, mh_etat_langue l, double k)
{
	if (!isfinite(k) || k < 0 || k > 1e9) {
		mh_buf_puts(b, TIRET);
		return;
	}
	char t[48];
	int w = snprintf(t, sizeof t, "%.1f", k);
	if (w <= 0 || (size_t)w >= sizeof t) {
		mh_buf_puts(b, TIRET);
		return;
	}
	char *p = strchr(t, '.');
	if (p)
		*p = LANGUES[l].decimale;
	mh_buf_putf(b, "%s kbit/s", t);
}

/* Types de messages : clés entières de 1 à 4095 dont le compte est un entier positif, en ordre
 * croissant, MH_ETAT_MAX_TYPES au plus (puis « … »). */
static void messages(mh_buf *b, const char *s, size_t n)
{
	json_error_t e;
	json_t *o = (s && n && n <= 65536 && !memchr(s, '\0', n)) ? json_loadb(s, n, 0, &e) : nullptr;
	bool vu[4096] = {false};
	size_t total = 0;
	if (json_is_object(o)) {
		const char *k;
		json_t *v;
		json_object_foreach(o, k, v)
		{
			size_t kl = strlen(k);
			if (kl == 0 || kl > 4 || !json_is_integer(v) || json_integer_value(v) <= 0)
				continue;
			unsigned t = 0;
			bool ok = true;
			for (size_t i = 0; i < kl && ok; i++) {
				ok = k[i] >= '0' && k[i] <= '9';
				t = t * 10 + (unsigned)(k[i] - '0');
			}
			if (ok && t >= 1 && t <= 4095 && k[0] != '0' && !vu[t]) {
				vu[t] = true;
				total++;
			}
		}
	}
	json_decref(o);
	if (!total) {
		mh_buf_puts(b, TIRET);
		return;
	}
	size_t ecrits = 0;
	for (unsigned t = 1; t < 4096 && ecrits < MH_ETAT_MAX_TYPES; t++)
		if (vu[t])
			mh_buf_putf(b, "%s%u", ecrits++ ? " " : "", t);
	if (total > ecrits)
		mh_buf_puts(b, " …");
}

/* Constellations : nombre de satellites par code de sats, dans un ordre fixe. */
static void constellations(mh_buf *b, const char *s, size_t n)
{
	static const struct {
		const char *code, *nom;
	} C[] = {{"G", "GPS"},  {"R", "GLONASS"}, {"E", "Galileo"}, {"C", "BeiDou"},
		 {"J", "QZSS"}, {"S", "SBAS"},	  {"I", "NavIC"}};
	json_error_t e;
	json_t *o = (s && n && n <= 4096 && !memchr(s, '\0', n)) ? json_loadb(s, n, 0, &e) : nullptr;
	size_t ecrits = 0;
	if (json_is_object(o))
		for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) {
			json_t *v = json_object_get(o, C[i].code);
			if (!json_is_integer(v) || json_integer_value(v) <= 0 || json_integer_value(v) > 999)
				continue;
			mh_buf_putf(b, "%s%s %lld", ecrits++ ? " · " : "", C[i].nom, (long long)json_integer_value(v));
		}
	json_decref(o);
	if (!ecrits)
		mh_buf_puts(b, TIRET);
}

/* Feuille de style de la page (bloc unique, permis par son empreinte : csp.h). */
#define STYLE                                                                                               \
	"body{margin:0;font:15px/1.45 system-ui,-apple-system,'Segoe UI',sans-serif;color:#1d232a;"            \
	"background:#f6f7f9}main{max-width:1200px;margin:0 auto;padding:18px}h1{font-size:1.5em;margin:0 0 6px}" \
	".mut{color:#5b6672}.total{font-size:1.1em}.tbl{overflow-x:auto}table{border-collapse:collapse;"         \
	"width:100%;background:#fff}th,td{padding:6px 8px;border-bottom:1px solid #e3e6ea;text-align:left;"     \
	"vertical-align:top}th{font-weight:600;background:#eef1f4}.mono{font-family:ui-monospace,monospace}"    \
	".on{color:#16794c;font-weight:600}.off{color:#a23b2a;font-weight:600}nav{margin-top:14px}"            \
	"a{color:#1e5bb8}@media (prefers-color-scheme:dark){body{color:#e3e6ea;background:#15191e}"            \
	"table{background:#1d232a}th{background:#262d35}th,td{border-color:#323a44}.mut{color:#a3adb8}"        \
	".on{color:#5fd39b}.off{color:#f08a76}a{color:#8db8ff}}"

void mh_etat_page(mh_etat_langue l, const mh_etat_base *b, size_t n, int64_t maj, mh_buf *out)
{
	if ((unsigned)l >= MH_ETAT_NLANGUES)
		l = MH_ETAT_FR;
	if (n > MH_ETAT_MAX_BASES)
		n = MH_ETAT_MAX_BASES;
#define T(id) esc_s(out, mh_etat_texte(l, MH_ETAT_T_##id))
	mh_buf_puts(out, "<!DOCTYPE html>\n<html lang=\"");
	mh_buf_puts(out, LANGUES[l].code);
	mh_buf_puts(out, "\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" "
			 "content=\"width=device-width, initial-scale=1\"><title>");
	T(TITRE);
	mh_buf_puts(out, " — " MH_NOM_HUB_DEFAUT "</title><style>" STYLE "</style></head>\n<body><main><h1>");
	T(TITRE);
	mh_buf_puts(out, "</h1>\n<p class=\"mut\">");
	T(INTRO);
	mh_buf_puts(out, "</p>\n<p class=\"mut\">");
	T(MAJ);
	time_t tt = (time_t)maj;
	struct tm tm;
	char quand[40] = TIRET;
	if (gmtime_r(&tt, &tm))
		strftime(quand, sizeof quand, "%Y-%m-%d %H:%M:%S UTC", &tm);
	mh_buf_putf(out, " %s</p>\n", quand);
	/* Lignes retenues : commencent par « STR; » et portent un point de montage. */
	size_t vues = 0, en_ligne = 0;
	for (size_t i = 0; i < n; i++) {
		const char *f[NCHAMPS];
		size_t fl[NCHAMPS];
		if (!b[i].ligne || b[i].ligne_len < 4 || memcmp(b[i].ligne, "STR;", 4) ||
		    champs(b[i].ligne, b[i].ligne_len, f, fl) < 2 || !fl[1])
			continue;
		vues++;
		en_ligne += b[i].en_ligne;
	}
	mh_buf_putf(out, "<p class=\"total\"><strong>%zu / %zu</strong> ", en_ligne, vues);
	T(EN_LIGNE_TOTAL);
	mh_buf_puts(out, "</p>\n");
	if (!vues) {
		mh_buf_puts(out, "<p>");
		T(AUCUNE_BASE);
		mh_buf_puts(out, "</p>\n");
	} else {
		mh_buf_puts(out, "<div class=\"tbl\"><table><thead><tr>");
		static const mh_etat_texte_id COLS[] = {MH_ETAT_T_COL_MP,    MH_ETAT_T_COL_ID,	  MH_ETAT_T_COL_PAYS,
							MH_ETAT_T_COL_ETAT,  MH_ETAT_T_COL_AGE,	  MH_ETAT_T_COL_DEBIT,
							MH_ETAT_T_COL_MSG,   MH_ETAT_T_COL_CONST, MH_ETAT_T_COL_POS};
		for (size_t k = 0; k < sizeof COLS / sizeof COLS[0]; k++) {
			mh_buf_puts(out, "<th scope=\"col\">");
			esc_s(out, mh_etat_texte(l, COLS[k]));
			mh_buf_puts(out, "</th>");
		}
		mh_buf_puts(out, "</tr></thead>\n<tbody>\n");
		for (size_t i = 0; i < n; i++) {
			const char *f[NCHAMPS];
			size_t fl[NCHAMPS];
			if (!b[i].ligne || b[i].ligne_len < 4 || memcmp(b[i].ligne, "STR;", 4))
				continue;
			size_t k = champs(b[i].ligne, b[i].ligne_len, f, fl);
			if (k < 2 || !fl[1])
				continue;
			mh_buf_puts(out, "<tr><td class=\"mono\">");
			champ(out, f[1], fl[1]);
			mh_buf_puts(out, "</td><td>");
			champ(out, k > 2 ? f[2] : "", k > 2 ? fl[2] : 0);
			mh_buf_puts(out, "</td><td>");
			champ(out, k > 8 ? f[8] : "", k > 8 ? fl[8] : 0);
			mh_buf_puts(out, b[i].en_ligne ? "</td><td><span class=\"on\">" : "</td><td><span class=\"off\">");
			esc_s(out, mh_etat_texte(l, b[i].en_ligne ? MH_ETAT_T_EN_LIGNE : MH_ETAT_T_HORS_LIGNE));
			mh_buf_puts(out, "</span></td><td>");
			if (b[i].vue)
				age(out, l, b[i].age_s);
			else
				T(JAMAIS);
			mh_buf_puts(out, "</td><td>");
			if (b[i].mesure)
				debit(out, l, b[i].kbits);
			else
				mh_buf_puts(out, TIRET);
			mh_buf_puts(out, "</td><td class=\"mono\">");
			if (b[i].mesure)
				messages(out, b[i].messages, b[i].messages_len);
			else
				mh_buf_puts(out, TIRET);
			mh_buf_puts(out, "</td><td>");
			if (b[i].mesure)
				constellations(out, b[i].sats, b[i].sats_len);
			else
				mh_buf_puts(out, TIRET);
			mh_buf_puts(out, "</td><td class=\"mono\">");
			/* Jamais la position de la table des sources telle quelle : le nœud de la grille. */
			double la, lo, gla, glo;
			if (k > 10 && coordonnee(f[9], fl[9], 90.0, &la) && coordonnee(f[10], fl[10], 180.0, &lo) &&
			    mh_pub_arrondir(la, lo, MH_ETAT_GRILLE_M, &gla, &glo)) {
				mh_buf_putf(out, "%.4f / %.4f", gla, glo);
			} else {
				mh_buf_puts(out, TIRET);
			}
			mh_buf_puts(out, "</td></tr>\n");
		}
		mh_buf_puts(out, "</tbody></table></div>\n");
	}
	mh_buf_puts(out, "<p class=\"mut\">");
	T(VIE_PRIVEE);
	/* Licence et code source de la version servie (AGPL-3.0, article 13 ; /source, routes_static.c). */
	mh_buf_puts(out, "</p>\n<p class=\"mut\">");
	T(LICENCE);
	mh_buf_puts(out, " · <a href=\"/source\">");
	T(CODE_SOURCE);
	mh_buf_puts(out, "</a></p>\n<nav aria-label=\"");
	T(LANGUE);
	mh_buf_puts(out, "\">");
	for (int k = 0; k < MH_ETAT_NLANGUES; k++) {
		if (k)
			mh_buf_puts(out, " · ");
		if (k == (int)l)
			mh_buf_putf(out, "<strong lang=\"%s\">%s</strong>", LANGUES[k].code, LANGUES[k].nom);
		else /* « ?lang=fr » aussi : sans lui, la page suit la langue du navigateur */
			mh_buf_putf(out, "<a href=\"/points-de-montage?lang=%s\" hreflang=\"%s\" lang=\"%s\">%s</a>",
				    LANGUES[k].code, LANGUES[k].code, LANGUES[k].code, LANGUES[k].nom);
	}
	mh_buf_puts(out, "</nav>\n</main></body></html>\n");
#undef T
}
