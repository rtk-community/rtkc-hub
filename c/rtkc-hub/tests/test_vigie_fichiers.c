/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essai de la table des fichiers de l'interface Vigie (src/vigie.h, produite par
 * c_port/vigie/embarquer.c) : la liste est exactement le contenu du dossier vigie/, les polices et
 * la liste des pages, chaque fichier est le fichier
 * source octet pour octet, avec son type, et la recherche par nom ne trouve rien d'autre.
 * Lancé depuis c/rtkc-hub (make vigie-check).
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vigie.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

/* Polices : liste fermée, copies de c_port/vigie/polices. */
static const struct {
	const char *nom, *mime;
} POLICES[] = {
	{"polices/BricolageGrotesque-variable.ttf", "font/ttf"},
	{"polices/IBMPlexSans-variable.ttf", "font/ttf"},
	{"polices/IBMPlexMono-Regular.ttf", "font/ttf"},
	{"polices/IBMPlexMono-Medium.ttf", "font/ttf"},
	{"polices/IBMPlexMono-SemiBold.ttf", "font/ttf"},
	{"polices/OFL-BricolageGrotesque.txt", "text/plain; charset=utf-8"},
	{"polices/OFL-IBMPlex.txt", "text/plain; charset=utf-8"},
};
#define N_POLICES (sizeof POLICES / sizeof POLICES[0])

/* Type servi d'un fichier du dossier vigie/, d'après son extension ; NULL : extension refusée. */
static const char *type_de(const char *nom)
{
	const char *p = strrchr(nom, '.');
	if (!p)
		return nullptr;
	if (!strcmp(p, ".html"))
		return "text/html; charset=utf-8";
	if (!strcmp(p, ".js"))
		return "text/javascript; charset=utf-8";
	if (!strcmp(p, ".css"))
		return "text/css; charset=utf-8";
	return nullptr;
}

static unsigned char *lire(const char *chemin, size_t *n)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	unsigned char *d = nullptr;
	size_t cap = 0, len = 0;
	for (;;) {
		if (len == cap) {
			size_t nc = cap ? cap * 2 : 65536;
			unsigned char *nd = realloc(d, nc);
			if (!nd) {
				free(d);
				fclose(f);
				return nullptr;
			}
			d = nd;
			cap = nc;
		}
		size_t r = fread(d + len, 1, cap - len, f);
		len += r;
		if (r == 0)
			break;
	}
	fclose(f);
	*n = len;
	return d;
}

int main(void)
{
	/* Chaque fichier du dossier vigie/ est dans la table, avec le type de son extension, octet pour
	 * octet ; le dossier ne contient rien d'autre (README et dossier « audit » des comptes rendus
	 * d'audit, jamais servis, exceptés) ; pages.js est la liste des pages, écrite à la construction. */
	size_t vus = 0;
	DIR *d = opendir("vigie");
	CHECK(d != nullptr);
	for (struct dirent *e = d ? readdir(d) : nullptr; e; e = readdir(d)) {
		if (e->d_name[0] == '.' || !strcmp(e->d_name, "README.md") || !strcmp(e->d_name, "audit"))
			continue;
		const char *mime = type_de(e->d_name);
		CHECK(mime != nullptr);
		CHECK(strcmp(e->d_name, "pages.js") != 0);
		if (!mime)
			continue;
		const vg_fichier *f = vg_cherche(mh_vigie, mh_vigie_n, e->d_name, strlen(e->d_name));
		CHECK(f != nullptr);
		if (!f)
			continue;
		vus++;
		CHECK(!strcmp(f->mime, mime));
		char chemin[512];
		snprintf(chemin, sizeof chemin, "vigie/%s", e->d_name);
		size_t n = 0;
		unsigned char *o = lire(chemin, &n);
		CHECK(o && n == f->taille && n > 0 && !memcmp(o, f->octets, n));
		free(o);
	}
	if (d)
		closedir(d);
	for (size_t i = 0; i < N_POLICES; i++) {
		const vg_fichier *f = vg_cherche(mh_vigie, mh_vigie_n, POLICES[i].nom, strlen(POLICES[i].nom));
		CHECK(f != nullptr);
		if (!f)
			continue;
		CHECK(!strcmp(f->mime, POLICES[i].mime));
		char chemin[512];
		snprintf(chemin, sizeof chemin, "../../c_port/vigie/%s", POLICES[i].nom);
		size_t n = 0;
		unsigned char *o = lire(chemin, &n);
		CHECK(o && n == f->taille && n > 0 && !memcmp(o, f->octets, n));
		free(o);
	}
	const vg_fichier *pg = vg_cherche(mh_vigie, mh_vigie_n, "pages.js", 8);
	CHECK(pg != nullptr && !strcmp(pg->mime, "text/javascript; charset=utf-8"));
	if (pg) {
		size_t n = 0;
		unsigned char *o = lire("build/gen/vigie/pages.js", &n);
		CHECK(o && n == pg->taille && !memcmp(o, pg->octets, n));
		free(o);
	}
	/* Rien d'autre dans la table. */
	CHECK(mh_vigie_n == vus + N_POLICES + 1);
	/* Rien d'autre : variantes de nom, détours, préfixes. */
	static const char *const AUTRES[] = {"", "/", "/hub.css", "Hub.css", "hub.css/", "hub.cs", "hub.css.map", "../hub.css",
					     "polices", "polices/", "polices/../hub.css", "./hub.css", "vigie/hub.css",
					     "polices/IBMPlexSans-variable.woff2", "polices/README.md"};
	for (size_t i = 0; i < sizeof AUTRES / sizeof AUTRES[0]; i++)
		CHECK(vg_cherche(mh_vigie, mh_vigie_n, AUTRES[i], strlen(AUTRES[i])) == nullptr);
	/* Nom avec un octet nul au milieu : pas de troncature. */
	CHECK(vg_cherche(mh_vigie, mh_vigie_n, "hub.css\0x", 9) == nullptr);
	/* Aucune adresse extérieure dans la feuille de style, les pages ni les scripts (politique stricte). */
	for (size_t i = 0; i < mh_vigie_n; i++) {
		const vg_fichier *f = &mh_vigie[i];
		if (strncmp(f->nom, "polices/", 8) == 0)
			continue;
		char *t = malloc(f->taille + 1);
		CHECK(t != nullptr);
		if (!t)
			continue;
		memcpy(t, f->octets, f->taille);
		t[f->taille] = '\0';
		/* rover.js : une seule exception, le nom d'espace de noms XML écrit dans le fichier KML exporté
		 * (un identifiant, jamais chargé) ; effacé ici avant la recherche, une seule fois. */
		if (!strcmp(f->nom, "rover.js")) {
			static const char NS_KML[] = "xmlns=\\\"http://www.opengis.net/kml/2.2\\\"";
			char *ns = strstr(t, NS_KML);
			CHECK(ns != nullptr);
			if (ns != nullptr) {
				memset(ns, ' ', sizeof NS_KML - 1);
				CHECK(strstr(t, NS_KML) == nullptr);
			}
		}
		/* Expressions imposées à l'identique, chacune dans son seul fichier.
		 * Le protocole est comparé, le signalement est un lien présenté à la
		 * personne (clic et destination vérifiés par vigie-rapport-technique-check).
		 * Aucune de ces expressions ne charge de ressource. */
		const char *expression = nullptr;
		if (!strcmp(f->nom, "appairages.js"))
			expression = "if (u.protocol !== \"https:\" || u.username || u.password) { return \"\"; }";
		if (!strcmp(f->nom, "serveur.js")) {
			expression = "var url = new URL(\"https://github.com/rtk-community/rtkc-hub/issues/new\");";
			CHECK(strstr(t, "lien.rel = \"noopener noreferrer\"; lien.href = href;") != nullptr);
		}
		/* sauvegarde.js : un lien vers le guide de la sauvegarde, que la personne suit. */
		if (!strcmp(f->nom, "sauvegarde.js")) {
			expression = "var DOC = \"https://github.com/rtk-community/rtkc-hub/blob/main/docs/exploitation.md#";
			CHECK(strstr(t, "<a href=\"' + DOC + '\" target=\"_blank\" rel=\"noopener noreferrer\">") != nullptr);
		}
		if (expression) {
			char *unique = strstr(t, expression);
			CHECK(unique != nullptr);
			if (unique)
				memset(unique, ' ', strlen(expression));
			CHECK(strstr(t, expression) == nullptr);
		}
		/* coquille.js : deux exceptions seulement, les deux liens de la mention d'origine des valeurs
		 * Open-Meteo (licence CC BY 4.0 : la source et la licence se citent avec leur adresse). Ce sont des
		 * liens que la personne suit, jamais une ressource que la page charge ; chacun est écrit une seule
		 * fois et effacé ici avant la recherche. Toute autre adresse dans ce fichier reste refusée. */
		if (!strcmp(f->nom, "coquille.js")) {
			static const char *const LIENS[] = {"lien(\"https://open-meteo.com/\"",
							    "lien(\"https://creativecommons.org/licenses/by/4.0/\""};
			for (size_t k = 0; k < sizeof LIENS / sizeof LIENS[0]; k++) {
				char *l = strstr(t, LIENS[k]);
				CHECK(l != nullptr);
				if (l != nullptr) {
					memset(l, ' ', strlen(LIENS[k]));
					CHECK(strstr(t, LIENS[k]) == nullptr);
				}
			}
		}
		/* mises-a-jour.js (« Programmes utilisés ») : le site officiel de chaque programme, un lien que
		 * l'administrateur clique, jamais une ressource. Chaque adresse est imposée, présente une seule fois et
		 * effacée ici, avec son nom de projet ; toute autre adresse dans ce fichier reste refusée. */
		if (!strcmp(f->nom, "mises-a-jour.js")) {
			static const char *const SITES[] = {
				"[\"PostgreSQL\", \"https://www.postgresql.org/\", ",
				"[\"MongoDB\", \"https://www.mongodb.com/\", ",
				"[\"Ginan\", \"https://github.com/GeoscienceAustralia/ginan\", ",
				"[\"Open-Meteo\", \"https://open-meteo.com/\", ",
				"[\"nginx\", \"https://nginx.org/\", ",
				"[\"Certbot\", \"https://certbot.eff.org/\", ",
				"[\"vbsd\", \"https://github.com/philippebourcier/millipede-vbs-service\", ",
				"[\"MRTKLIB\", \"https://github.com/h-shiono/MRTKLIB\", ",
			};
			CHECK(strstr(t, "<a href=\"' + q[1] + '\" target=\"_blank\" rel=\"noopener noreferrer\">") != nullptr);
			for (size_t k = 0; k < sizeof SITES / sizeof SITES[0]; k++) {
				char *p = strstr(t, SITES[k]);
				CHECK(p != nullptr);
				if (p != nullptr) {
					memset(p, ' ', strlen(SITES[k]));
					CHECK(strstr(t, SITES[k]) == nullptr);
				}
			}
		}
		/* agents.js (« Assistant IA ») : des adresses d'exemple et d'aide, écrites en toutes lettres pour la
		 * personne, en français et en anglais, et la comparaison du protocole de la page. Chaque phrase est
		 * imposée, présente une seule fois et effacée ici ; aucune n'est un lien ni une ressource. Toute autre
		 * adresse dans ce fichier reste refusée. */
		if (!strcmp(f->nom, "agents.js")) {
			static const char *const PHRASES[] = {
				"pas « localhost ». Exemple : http://192.168.1.20:11434/v1\"",
				"not “localhost”. Example: http://192.168.1.20:11434/v1\"",
				"donnée par ce fournisseur. Exemple : https://api.exemple.fr/v1\"",
				"given by this provider. Example: https://api.example.com/v1\"",
				"\"elle doit ressembler à http://192.168.1.20:11434/v1 ou https://api.exemple.fr/v1\"",
				"\"it must look like http://192.168.1.20:11434/v1 or https://api.example.com/v1\"",
				"https: \"elle doit commencer par https://\"",
				"https: \"it must start with https://\"",
				"(HUB_URL) y commence par https:// ; http:// n’est accepté que si l’outil tourne sur l’ordinateur du hub.\"",
				"(HUB_URL) there starts with https://; http:// is only accepted when the tool runs on the hub’s own computer.\"",
				"if (location.protocol !== \"https:\" && ",
			};
			for (size_t k = 0; k < sizeof PHRASES / sizeof PHRASES[0]; k++) {
				char *p = strstr(t, PHRASES[k]);
				CHECK(p != nullptr);
				if (p != nullptr) {
					memset(p, ' ', strlen(PHRASES[k]));
					CHECK(strstr(t, PHRASES[k]) == nullptr);
				}
			}
		}
		CHECK(strstr(t, "http:") == nullptr && strstr(t, "https:") == nullptr);
		/* Feuille de style : aucune adresse sans protocole (« //hôte/… ») ; le script a des commentaires « // ». */
		if (!strcmp(f->mime, "text/css; charset=utf-8"))
			CHECK(strstr(t, "//") == nullptr);
		CHECK(strstr(t, "illipede") == nullptr && strstr(t, "illipède") == nullptr);
		/* Pages : rien en ligne que la politique MH_CSP_VIGIE refuserait (bloc <script> sans
		 * src, bloc <style>, gestionnaire on…=) ; tout script vient du hub (/vigie/). */
		if (!strncmp(f->mime, "text/html", 9)) {
			CHECK(strstr(t, "<style") == nullptr);
			CHECK(strstr(t, " onclick") == nullptr && strstr(t, " onload") == nullptr && strstr(t, " oninput") == nullptr);
			for (const char *s = strstr(t, "<script"); s; s = strstr(s + 1, "<script")) {
				const char *fin = strchr(s, '>');
				CHECK(fin != nullptr);
				if (!fin)
					break;
				const char *src = strstr(s, " src=\"");
				CHECK(src != nullptr && src < fin && strchr(src + 6, '/') > fin);
				CHECK(!strncmp(fin, "></script>", 10));
			}
		}
		free(t);
	}
	printf("test_vigie_fichiers : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
