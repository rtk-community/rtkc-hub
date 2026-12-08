// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Petit lecteur du format texte de Prometheus 0.0.4, pour les essais de la page des métriques
// (tests/test_metriques.c, fuzz/fuzz_metriques.c), écrit d'après la description du format, pas
// d'après le code qu'il vérifie. Plus strict que le format : tout ce que docs/contrats/metrics.md
// § 2 promet est exigé (HELP puis TYPE en tête de chaque famille, familles d'un seul tenant,
// `_total` pour un compteur et pour lui seul, valeurs entières, étiquettes en ASCII imprimable,
// aucune série en double, fins de ligne `\n` seules).

#ifndef CASTER_TESTS_PROMETHEUS_H
#define CASTER_TESTS_PROMETHEUS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PROM_NOM_MAX = 128, PROM_FAMILLES_MAX = 256 };

struct prom_lecture {
	size_t echantillons;
	size_t familles;
	char erreur[160]; // vide si la page est bonne
	size_t ligne;     // ligne de l'erreur (1 pour la première)
};

[[maybe_unused]] [[nodiscard]] static bool prom_car_nom(char c, bool premier)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' ||
	       (!premier && c >= '0' && c <= '9');
}

// Nom en tête de `p` (jusqu'à `fin`) : longueur, 0 si aucun.
[[maybe_unused]] [[nodiscard]] static size_t prom_nom(const char *p, const char *fin, bool etiquette)
{
	size_t n = 0;
	while (p + n < fin && prom_car_nom(p[n], n == 0) && !(etiquette && p[n] == ':')) {
		n++;
	}
	return n;
}

[[maybe_unused]] [[nodiscard]] static int prom_comparer(const void *a, const void *b)
{
	const char *const *x = a;
	const char *const *y = b;
	return strcmp(*x, *y);
}

[[maybe_unused]] [[nodiscard]] static bool prom_echec(struct prom_lecture *l, size_t ligne, const char *texte)
{
	l->ligne = ligne;
	snprintf(l->erreur, sizeof l->erreur, "%s", texte);
	return false;
}

// Échantillon « nom{a="x",b="y"} entier » (sans la fin de ligne). `cle` reçoit « nom{…} »
// (alloué, la série telle qu'écrite), `nom` le nom.
[[maybe_unused]] [[nodiscard]] static bool prom_echantillon(const char *p, const char *fin, char nom[PROM_NOM_MAX],
							   char **cle, const char **pourquoi)
{
	*cle = nullptr;
	size_t n = prom_nom(p, fin, false);
	if (n == 0 || n >= PROM_NOM_MAX) {
		*pourquoi = "nom de série illisible";
		return false;
	}
	memcpy(nom, p, n);
	nom[n] = '\0';
	const char *q = p + n;
	if (q < fin && *q == '{') {
		q++;
		char vues[8][PROM_NOM_MAX];
		size_t nb_vues = 0;
		while (q < fin && *q != '}') {
			size_t m = prom_nom(q, fin, true);
			if (m == 0 || m >= PROM_NOM_MAX || q + m + 1 >= fin || q[m] != '=' || q[m + 1] != '"') {
				*pourquoi = "étiquette illisible";
				return false;
			}
			for (size_t k = 0; k < nb_vues; k++) {
				if (strlen(vues[k]) == m && memcmp(vues[k], q, m) == 0) {
					*pourquoi = "étiquette en double";
					return false;
				}
			}
			if (nb_vues == 8) {
				*pourquoi = "trop d'étiquettes";
				return false;
			}
			memcpy(vues[nb_vues], q, m);
			vues[nb_vues++][m] = '\0';
			q += m + 2;
			while (q < fin && *q != '"') {
				unsigned char c = (unsigned char)*q;
				if (c == '\\') {
					if (q + 1 >= fin || (q[1] != '\\' && q[1] != '"' && q[1] != 'n')) {
						*pourquoi = "échappement inconnu dans une valeur";
						return false;
					}
					q += 2;
				} else if (c < 0x20 || c >= 0x7F) {
					*pourquoi = "octet hors de l'ASCII imprimable dans une valeur";
					return false;
				} else {
					q++;
				}
			}
			if (q >= fin) {
				*pourquoi = "valeur d'étiquette non fermée";
				return false;
			}
			q++; // guillemet fermant
			if (q < fin && *q == ',') {
				q++;
				if (q < fin && *q == '}') {
					*pourquoi = "virgule finale";
					return false;
				}
			} else if (q >= fin || *q != '}') {
				*pourquoi = "« , » ou « } » attendu";
				return false;
			}
		}
		if (q >= fin) {
			*pourquoi = "« } » manquant";
			return false;
		}
		q++;
	}
	size_t lc = (size_t)(q - p);
	if (q >= fin || *q != ' ' || q + 1 >= fin) {
		*pourquoi = "espace puis valeur attendus";
		return false;
	}
	for (const char *v = q + 1; v < fin; v++) {
		if (*v < '0' || *v > '9') {
			*pourquoi = "valeur entière attendue (sans horodatage)";
			return false;
		}
	}
	if (fin - (q + 1) > 20) {
		*pourquoi = "valeur trop longue";
		return false;
	}
	*cle = malloc(lc + 1);
	if (*cle == nullptr) {
		*pourquoi = "mémoire";
		return false;
	}
	memcpy(*cle, p, lc);
	(*cle)[lc] = '\0';
	return true;
}

// Lit la page ; vrai si elle est bonne (sinon l->erreur et l->ligne disent pourquoi).
[[maybe_unused]] [[nodiscard]] static bool prom_lire(const char *texte, size_t n, struct prom_lecture *l)
{
	*l = (struct prom_lecture){0};
	if (n == 0 || texte[n - 1] != '\n') {
		return prom_echec(l, 0, "page vide ou sans fin de ligne finale");
	}
	if (memchr(texte, '\r', n) != nullptr || memchr(texte, '\0', n) != nullptr) {
		return prom_echec(l, 0, "« \\r » ou octet nul dans la page");
	}
	char familles[PROM_FAMILLES_MAX][PROM_NOM_MAX];
	size_t nb_familles = 0;
	char courante[PROM_NOM_MAX] = "";
	bool compteur = false;
	bool attend_type = false;
	char **cles = nullptr;
	size_t nb_cles = 0;
	size_t cap_cles = 0;
	bool ok = true;
	const char *p = texte;
	size_t ligne = 0;
	while (ok && p < texte + n) {
		const char *fin = memchr(p, '\n', (size_t)(texte + n - p));
		ligne++;
		if (fin == p) {
			ok = prom_echec(l, ligne, "ligne vide");
			break;
		}
		if (strncmp(p, "# HELP ", 7) == 0) {
			if (attend_type) {
				ok = prom_echec(l, ligne, "TYPE attendu après HELP");
				break;
			}
			size_t m = prom_nom(p + 7, fin, false);
			if (m == 0 || m >= PROM_NOM_MAX || p + 7 + m >= fin || p[7 + m] != ' ' || p + 8 + m >= fin) {
				ok = prom_echec(l, ligne, "HELP illisible");
				break;
			}
			if (memchr(p + 8 + m, '\\', (size_t)(fin - (p + 8 + m))) != nullptr) {
				ok = prom_echec(l, ligne, "« \\ » dans un texte d'aide");
				break;
			}
			memcpy(courante, p + 7, m);
			courante[m] = '\0';
			for (size_t k = 0; k < nb_familles; k++) {
				if (strcmp(familles[k], courante) == 0) {
					ok = prom_echec(l, ligne, "famille en deux morceaux");
					break;
				}
			}
			if (!ok) {
				break;
			}
			if (nb_familles == PROM_FAMILLES_MAX) {
				ok = prom_echec(l, ligne, "trop de familles");
				break;
			}
			memcpy(familles[nb_familles++], courante, m + 1);
			attend_type = true;
		} else if (strncmp(p, "# TYPE ", 7) == 0) {
			size_t m = strlen(courante);
			if (!attend_type || (size_t)(fin - p) < 8 + m || memcmp(p + 7, courante, m) != 0 || p[7 + m] != ' ') {
				ok = prom_echec(l, ligne, "TYPE sans HELP de la même famille juste avant");
				break;
			}
			const char *t = p + 8 + m;
			size_t lt = (size_t)(fin - t);
			bool total = m > 6 && strcmp(courante + m - 6, "_total") == 0;
			if (lt == 7 && memcmp(t, "counter", 7) == 0) {
				compteur = true;
			} else if (lt == 5 && memcmp(t, "gauge", 5) == 0) {
				compteur = false;
			} else {
				ok = prom_echec(l, ligne, "type ni counter ni gauge");
				break;
			}
			if (total != compteur) {
				ok = prom_echec(l, ligne, "« _total » : pour un compteur et pour lui seul");
				break;
			}
			attend_type = false;
		} else if (p[0] == '#') {
			ok = prom_echec(l, ligne, "commentaire inattendu");
			break;
		} else {
			char nom[PROM_NOM_MAX];
			char *cle;
			const char *pourquoi = "";
			if (attend_type || courante[0] == '\0') {
				ok = prom_echec(l, ligne, "échantillon hors d'une famille annoncée");
				break;
			}
			if (!prom_echantillon(p, fin, nom, &cle, &pourquoi)) {
				ok = prom_echec(l, ligne, pourquoi);
				break;
			}
			if (strcmp(nom, courante) != 0) {
				free(cle);
				ok = prom_echec(l, ligne, "échantillon d'une autre famille que la courante");
				break;
			}
			if (nb_cles == cap_cles) {
				size_t cap = cap_cles == 0 ? 64 : cap_cles * 2;
				char **c = realloc(cles, cap * sizeof *c);
				if (c == nullptr) {
					free(cle);
					ok = prom_echec(l, ligne, "mémoire");
					break;
				}
				cles = c;
				cap_cles = cap;
			}
			cles[nb_cles++] = cle;
		}
		p = fin + 1;
	}
	if (ok && attend_type) {
		ok = prom_echec(l, ligne, "famille sans TYPE à la fin");
	}
	if (ok && nb_cles > 1) {
		qsort(cles, nb_cles, sizeof *cles, prom_comparer);
		for (size_t k = 1; k < nb_cles; k++) {
			if (strcmp(cles[k - 1], cles[k]) == 0) {
				ok = prom_echec(l, 0, "série en double");
				break;
			}
		}
	}
	for (size_t k = 0; k < nb_cles; k++) {
		free(cles[k]);
	}
	free(cles);
	l->echantillons = nb_cles;
	l->familles = nb_familles;
	return ok;
}

// Valeur de la série `serie` (« nom{…} » tel qu'écrit) ; faux si elle est absente.
[[maybe_unused]] [[nodiscard]] static bool prom_valeur(const char *texte, size_t n, const char *serie,
						      unsigned long long *v)
{
	size_t ls = strlen(serie);
	const char *p = texte;
	while (p < texte + n) {
		const char *fin = memchr(p, '\n', (size_t)(texte + n - p));
		if (fin == nullptr) {
			return false;
		}
		if ((size_t)(fin - p) > ls && memcmp(p, serie, ls) == 0 && p[ls] == ' ') {
			*v = strtoull(p + ls + 1, nullptr, 10);
			return true;
		}
		p = fin + 1;
	}
	return false;
}

#endif
