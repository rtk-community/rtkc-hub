/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page d'état publique (src/etat_public.c, propre au hub C) : réglage éteint par défaut et
 * valeurs douteuses refusées, choix de la langue (français sans choix), rendu de la page :
 * colonnes, état, âge, débit, types de messages, constellations, position telle que dans la
 * table des sources (jamais réécrite), échappement de tout ce qui vient d'une Station, aucun
 * script, une seule feuille de style. Le côté base (droits, cache, limite de débit, CSP, aucune
 * donnée personnelle) est essayé de bout en bout par tools/essai_etat_public.py.
 */
#include <stdio.h>
#include <string.h>

#include "etat_public.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lit(const char *s, bool *a)
{
	return mh_etat_reglage_lire(s, strlen(s), a);
}

static size_t compte(const char *h, const char *aig)
{
	size_t n = 0, k = strlen(aig);
	for (const char *p = h; (p = strstr(p, aig)); p += k)
		n++;
	return n;
}

static mh_etat_base base(const char *ligne)
{
	return (mh_etat_base){.ligne = ligne, .ligne_len = strlen(ligne)};
}

/* Rend la page dans un tampon terminé par un zéro (à libérer). */
static char *page(mh_etat_langue l, const mh_etat_base *b, size_t n)
{
	mh_buf out;
	mh_buf_init(&out, 0);
	mh_etat_page(l, b, n, 1797336000 /* 2026-12-15 12:00:00 UTC */, &out);
	CHECK(!mh_buf_failed(&out));
	size_t len;
	char *s = mh_buf_steal(&out, &len);
	mh_buf_free(&out);
	CHECK(s && strlen(s) == len);
	return s;
}

static void reglage(void)
{
	bool a = false;
	CHECK(lit("{\"enabled\": true}", &a) && a);
	CHECK(lit("{\"enabled\":false}", &a) && !a);
	CHECK(lit(" { \"enabled\" : true , \"autre\" : [1] } ", &a) && a);
	const char *mauvais[] = {"", "{}", "[]", "true", "null", "{\"enabled\": 1}", "{\"enabled\": \"true\"}",
				 "{\"enabled\": null}", "{\"enabled\": true, \"enabled\": false}", "{\"enabled\": tru",
				 "{\"Enabled\": true}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		a = true;
		CHECK(!lit(mauvais[i], &a) && a);
	}
	char long_[MH_ETAT_REGLAGE_MAX + 2];
	memset(long_, ' ', sizeof long_);
	memcpy(long_, "{\"enabled\": true}", 17);
	long_[sizeof long_ - 1] = '\0';
	a = false;
	CHECK(!lit(long_, &a) && !a);
	CHECK(!mh_etat_reglage_lire("{\"enabled\": true}\0", 18, &a) && !a);
	CHECK(!mh_etat_reglage_lire(nullptr, 0, &a));
}

static void langues(void)
{
	CHECK(mh_etat_langue_de(nullptr, 0) == MH_ETAT_FR);
	CHECK(mh_etat_langue_de("fr", 2) == MH_ETAT_FR);
	CHECK(mh_etat_langue_de("en", 2) == MH_ETAT_EN);
	CHECK(mh_etat_langue_de("EN", 2) == MH_ETAT_FR);
	CHECK(mh_etat_langue_de("en-GB", 5) == MH_ETAT_FR);
	CHECK(mh_etat_langue_de("e", 1) == MH_ETAT_FR);
	CHECK(mh_etat_langue_de("", 0) == MH_ETAT_FR);
	CHECK(mh_etat_langue_de("en\0", 3) == MH_ETAT_FR);
	CHECK(!strcmp(mh_etat_code(MH_ETAT_FR), "fr") && !strcmp(mh_etat_code(MH_ETAT_EN), "en"));
	CHECK(mh_etat_langue_de("es", 2) == MH_ETAT_ES && mh_etat_langue_de("de", 2) == MH_ETAT_DE &&
	      mh_etat_langue_de("it", 2) == MH_ETAT_IT);
	CHECK(mh_etat_langue_de("ES", 2) == MH_ETAT_FR && mh_etat_langue_de("de-CH", 5) == MH_ETAT_FR &&
	      mh_etat_langue_de("pt", 2) == MH_ETAT_FR);
	CHECK(!strcmp(mh_etat_code(MH_ETAT_ES), "es") && !strcmp(mh_etat_code(MH_ETAT_DE), "de") &&
	      !strcmp(mh_etat_code(MH_ETAT_IT), "it"));
	CHECK(!strcmp(mh_etat_code(MH_ETAT_NLANGUES), "fr"));
	/* Accept-Language (sans ?lang=) : langue principale, poids q, premier à poids égal. */
	CHECK(mh_etat_langue_accept(nullptr, 0) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("", 0) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("en-GB", 5) == MH_ETAT_EN);
	CHECK(mh_etat_langue_accept("en-GB,en;q=0.9", 14) == MH_ETAT_EN);
	CHECK(mh_etat_langue_accept("EN-us", 5) == MH_ETAT_EN);
	CHECK(mh_etat_langue_accept("pt-BR, de;q=0.7, en;q=0.6", 25) == MH_ETAT_DE);
	CHECK(mh_etat_langue_accept("en;q=0.5, it;q=0.8", 18) == MH_ETAT_IT);
	CHECK(mh_etat_langue_accept("es;q=0, en;q=0.001", 18) == MH_ETAT_EN);
	CHECK(mh_etat_langue_accept("es;q=0", 6) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("de, en", 6) == MH_ETAT_DE);
	CHECK(mh_etat_langue_accept("*", 1) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("pt, zh-CN", 9) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("eng, english", 12) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("fr-FR,fr;q=0.9,en;q=0.8", 23) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("en;q=abc", 8) == MH_ETAT_FR);
	CHECK(mh_etat_langue_accept("en ;q=1", 7) == MH_ETAT_EN);
	CHECK(mh_etat_langue_accept("en\0de", 5) == MH_ETAT_FR);
	{
		/* au-delà de MH_ETAT_LANGUES_MAX octets : rien n'est lu */
		static char long_[MH_ETAT_LANGUES_MAX + 8];
		memset(long_, ' ', sizeof long_);
		memcpy(long_ + MH_ETAT_LANGUES_MAX + 2, "en", 2);
		CHECK(mh_etat_langue_accept(long_, sizeof long_) == MH_ETAT_FR);
	}
	/* Chaque texte existe dans chaque langue, sans balise. */
	for (int l = 0; l < MH_ETAT_NLANGUES; l++)
		for (int t = 0; t < MH_ETAT_NTEXTES; t++) {
			const char *s = mh_etat_texte((mh_etat_langue)l, (mh_etat_texte_id)t);
			CHECK(s && *s && !strchr(s, '<') && !strchr(s, '>'));
		}
}

static void rendu(void)
{
	mh_etat_base b[6];
	b[0] = base("STR;QVNT;Valence;RTCM 3.3;1005(10);2;GPS+GAL;RTKC-HUB;FRA;44.9300;4.8900;0;0;x;none;B;N;;");
	b[0].en_ligne = b[0].vue = true;
	b[0].age_s = 3.7;
	b[0].mesure = true;
	b[0].messages = "{\"1077\": 30, \"1005\": 3, \"1230\": 1, \"abc\": 2, \"0\": 1, \"4096\": 1, \"1097\": 0, \"01\": 2}";
	b[0].messages_len = strlen(b[0].messages);
	b[0].sats = "{\"E\": 8, \"G\": 12, \"X\": 3, \"R\": 0}";
	b[0].sats_len = strlen(b[0].sats);
	b[0].kbits = 3.25;
	/* Ligne d'une Station avec du balisage : échappé ; position illisible : tiret. */
	b[1] = base("STR;HOST;<script>alert(1)</script>;RTCM;;;;;F&R;4x.1;5;");
	b[1].vue = true;
	b[1].age_s = 7300;
	/* Jamais vue, sans mesure, ligne coupée avant la position. */
	b[2] = base("STR;MUET;Muette;RTCM 3.3;;2;GPS;RTKC-HUB;FRA");
	/* Lignes écartées : sans « STR; », sans point de montage. */
	b[3] = base("CAS;x;y");
	b[4] = base("STR;;vide");
	b[5] = base("STR;JOUR;Jour;;;;;;BEL;-12.5;+170.25");
	b[5].vue = true;
	b[5].age_s = 3 * 86400 + 5;
	b[5].mesure = true;
	b[5].messages = "pas du json";
	b[5].messages_len = strlen(b[5].messages);
	b[5].sats = "[]";
	b[5].sats_len = 2;
	b[5].kbits = -1;

	char *fr = page(MH_ETAT_FR, b, 6);
	CHECK(!strncmp(fr, "<!DOCTYPE html>\n<html lang=\"fr\">", 32));
	CHECK(strstr(fr, "<h1>État des points de montage</h1>"));
	/* Nom du produit dans le titre (recette du 17/12 : plus de « RTK Community » servi). */
	CHECK(strstr(fr, "<title>État des points de montage — RTKC Hub</title>"));
	CHECK(!strstr(fr, "RTK Community") && !strstr(fr, "RTK Community"));
	CHECK(strstr(fr, "Mise à jour : 2026-12-15 12:00:00 UTC"));
	CHECK(strstr(fr, "<strong>1 / 4</strong> en ligne"));
	CHECK(compte(fr, "<tr><td class=\"mono\">") == 4);
	CHECK(strstr(fr, "<td class=\"mono\">QVNT</td><td>Valence</td><td>FRA</td><td><span class=\"on\">en ligne</span></td><td>3 s</td><td>3,2 kbit/s</td>"
			 "<td class=\"mono\">1005 1077 1230</td><td>GPS 12 · Galileo 8</td><td class=\"mono\">44.9335 / 4.8854</td>"));
	CHECK(!strstr(fr, "44.93;") && !strstr(fr, "44.9300") && !strstr(fr, "4.8900")); /* jamais la position exacte */
	CHECK(strstr(fr, "<td class=\"mono\">HOST</td><td>&lt;script&gt;alert(1)&lt;/script&gt;</td><td>F&amp;R</td>"
			 "<td><span class=\"off\">hors ligne</span></td><td>2 h</td><td>—</td><td class=\"mono\">—</td><td>—</td>"
			 "<td class=\"mono\">—</td>"));
	CHECK(strstr(fr, "<td class=\"mono\">MUET</td><td>Muette</td><td>FRA</td><td><span class=\"off\">hors ligne</span></td>"
			 "<td>jamais</td><td>—</td><td class=\"mono\">—</td><td>—</td><td class=\"mono\">—</td>"));
	CHECK(strstr(fr, "<td>3 j</td><td>—</td><td class=\"mono\">—</td><td>—</td><td class=\"mono\">-12.5045 / 170.2531</td>"));
	CHECK(!strstr(fr, "CAS;") && !strstr(fr, ">vide<"));
	CHECK(!strstr(fr, "<script"));
	CHECK(compte(fr, "<style>") == 1 && !strstr(fr, "style=\""));
	CHECK(strstr(fr, "<strong lang=\"fr\">Français</strong> · <a href=\"/points-de-montage?lang=en\" hreflang=\"en\" lang=\"en\">English</a>"));
	CHECK(strstr(fr, "ni rover, ni adresse IP, ni compte") && strstr(fr, "accord") && strstr(fr, "1 km"));
	/* licence et code source de la version servie, dans chaque langue */
	CHECK(strstr(fr, "<p class=\"mut\">Logiciel libre, licence AGPL-3.0 · <a href=\"/source\">Code source</a></p>"));

	/* Grille d'environ 1 km : deux bases de la même case ont exactement la même position écrite ;
	 * une base de la case voisine, une autre. */
	mh_etat_base g[3] = {base("STR;G1;;;;;;;FRA;44.93;4.89"), base("STR;G2;;;;;;;FRA;44.9312;4.8888"),
			     base("STR;G3;;;;;;;FRA;44.9288;4.8912")};
	char *gp = page(MH_ETAT_FR, g, 3);
	CHECK(compte(gp, "<td class=\"mono\">44.9335 / 4.8854</td>") == 2);
	CHECK(compte(gp, "<td class=\"mono\">44.9245 / 4.8973</td>") == 1);
	CHECK(!strstr(gp, "44.9312") && !strstr(gp, "4.8888") && !strstr(gp, "44.9288"));
	free(gp);

	char *en = page(MH_ETAT_EN, b, 6);
	CHECK(!strncmp(en, "<!DOCTYPE html>\n<html lang=\"en\">", 32));
	CHECK(strstr(en, "<h1>Mountpoint status</h1>") && strstr(en, "Updated: 2026-12-15 12:00:00 UTC"));
	CHECK(strstr(en, "<strong>1 / 4</strong> online"));
	CHECK(strstr(en, "<p class=\"mut\">Free software, AGPL-3.0 licence · <a href=\"/source\">Source code</a></p>"));
	CHECK(strstr(en, "<td>3.2 kbit/s</td>") && strstr(en, "<td>3 d</td>") && strstr(en, "<td>never</td>"));
	CHECK(strstr(en, "<a href=\"/points-de-montage?lang=fr\" hreflang=\"fr\" lang=\"fr\">Français</a> · <strong lang=\"en\">English</strong>"));

	free(en);

	/* es, de, it : titre, virgule décimale, unité de jour, liens de langue. */
	const struct {
		mh_etat_langue l;
		const char *debut, *titre, *debit, *jour, *nav;
	} autres[] = {
		{MH_ETAT_ES, "<!DOCTYPE html>\n<html lang=\"es\">", "<h1>Estado de los puntos de montaje</h1>",
		 "<td>3,2 kbit/s</td>", "<td>3 d</td>", "<strong lang=\"es\">Español</strong>"},
		{MH_ETAT_DE, "<!DOCTYPE html>\n<html lang=\"de\">", "<h1>Status der Mountpoints</h1>",
		 "<td>3,2 kbit/s</td>", "<td>3 T</td>", "<strong lang=\"de\">Deutsch</strong>"},
		{MH_ETAT_IT, "<!DOCTYPE html>\n<html lang=\"it\">", "<h1>Stato dei mountpoint</h1>",
		 "<td>3,2 kbit/s</td>", "<td>3 g</td>", "<strong lang=\"it\">Italiano</strong>"},
	};
	for (size_t i = 0; i < sizeof autres / sizeof autres[0]; i++) {
		char *x = page(autres[i].l, b, 6);
		CHECK(!strncmp(x, autres[i].debut, strlen(autres[i].debut)));
		CHECK(strstr(x, autres[i].titre) && strstr(x, autres[i].debit) && strstr(x, autres[i].jour));
		CHECK(strstr(x, "AGPL-3.0") && strstr(x, "<a href=\"/source\">"));
		CHECK(strstr(x, autres[i].nav) && strstr(x, "<a href=\"/points-de-montage?lang=fr\" hreflang=\"fr\" lang=\"fr\">Français</a>"));
		free(x);
	}
	char *fr2 = page(MH_ETAT_FR, b, 6);
	CHECK(strstr(fr2, "<a href=\"/points-de-montage?lang=es\" hreflang=\"es\" lang=\"es\">Español</a>") &&
	      strstr(fr2, "<a href=\"/points-de-montage?lang=de\" hreflang=\"de\" lang=\"de\">Deutsch</a>") &&
	      strstr(fr2, "<a href=\"/points-de-montage?lang=it\" hreflang=\"it\" lang=\"it\">Italiano</a>"));
	free(fr2);

	/* Âges et débits aux bornes. */
	mh_etat_base a = base("STR;A;;;;;;;;;");
	a.vue = a.mesure = true;
	double ages[] = {0, 119.9, 120, 7199, 7200, 172799, 172800, -1, 1e300};
	const char *attendus[] = {"<td>0 s</td>", "<td>119 s</td>", "<td>2 min</td>", "<td>119 min</td>", "<td>2 h</td>",
				  "<td>47 h</td>", "<td>2 j</td>", "<td>—</td>", "<td>—</td>"};
	for (size_t i = 0; i < sizeof ages / sizeof ages[0]; i++) {
		a.age_s = ages[i];
		a.kbits = (double)i * 1000.04;
		char *s = page(MH_ETAT_FR, &a, 1);
		char cellule[64];
		snprintf(cellule, sizeof cellule, "</span></td>%s", attendus[i]);
		CHECK(strstr(s, cellule));
		free(s);
	}
	a.kbits = 0.05;
	char *s = page(MH_ETAT_FR, &a, 1);
	CHECK(strstr(s, "<td>0,1 kbit/s</td>"));
	free(s);

	/* Aucune base : phrase dédiée, pas de tableau. */
	char *vide = page(MH_ETAT_FR, nullptr, 0);
	CHECK(strstr(vide, "<strong>0 / 0</strong>") && strstr(vide, "Aucune base n’est publiée") && !strstr(vide, "<table"));
	free(vide);

	/* Plus de MH_ETAT_MAX_TYPES types : « … ». */
	char gros[4096] = "{";
	for (int t = 1; t <= 70; t++)
		snprintf(gros + strlen(gros), sizeof gros - strlen(gros), "%s\"%d\": 1", t > 1 ? ", " : "", 1000 + t);
	strcat(gros, "}");
	a.messages = gros;
	a.messages_len = strlen(gros);
	a.kbits = 1;
	s = page(MH_ETAT_FR, &a, 1);
	CHECK(strstr(s, " 1064 …</td>") && !strstr(s, "1065"));
	free(s);
	free(fr);
}

int main(void)
{
	reglage();
	langues();
	rendu();
	printf("test_etat_public : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
