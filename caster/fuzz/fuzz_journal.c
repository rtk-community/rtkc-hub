// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : journaux (src/journal/journal.c, docs/contrats/journaux.md § 2 et § 6).
//
// 1. journal_echapper sur les octets tels quels (noms, agents et requêtes viennent du réseau),
//    pour une taille de sortie tirée et pour une sortie assez grande. Propriétés : la sortie est
//    terminée dans sa taille ; elle n'a que des caractères imprimables, des « \xNN » d'octets qui
//    doivent l'être, et des caractères UTF-8 valides hors C1, U+2028, U+2029 et contrôles
//    bidirectionnels ; relue, elle redonne le début exact de l'entrée ; elle n'est coupée que
//    faute de place.
// 2. Noms de fichiers datés (« nom.AAAA-MM-JJ ») : les lignes de l'entrée nomment le journal
//    d'accès, la limite et la date récente de journal_purger, le plafond de journal_plafonner,
//    puis des fichiers créés dans un dossier vide (« @ » devant : lien vers le journal général ;
//    « + » : dossier). Propriétés : les journaux courants ne sont jamais effacés ; seul un fichier
//    ordinaire au nom daté exact d'un des deux journaux peut partir ; par l'âge, seulement avant
//    la limite ; par le plafond, les plus anciens d'abord, et jamais plus qu'il ne faut.

#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "journal/journal.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

enum { FICHIERS_MAX = 40, NOM_MAX = 120 };

// --- 1. Échappement ----------------------------------------------------------------------------

[[nodiscard]] static bool doit_etre_echappe(unsigned char o)
{
	return o < 0x20 || o == 0x7F || o == '\\' || o == '"' || o >= 0x80;
}

[[nodiscard]] static int hexa(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	return -1;
}

// Longueur d'un caractère UTF-8 admis tel quel dans un journal en `s` (0 : aucun).
[[nodiscard]] static size_t utf8_admis(const unsigned char *s, size_t n)
{
	size_t l;
	uint32_t p;
	uint32_t min;
	if (s[0] >= 0xC2 && s[0] <= 0xDF) {
		l = 2;
		p = s[0] & 0x1FU;
		min = 0x80;
	} else if (s[0] >= 0xE0 && s[0] <= 0xEF) {
		l = 3;
		p = s[0] & 0x0FU;
		min = 0x800;
	} else if (s[0] >= 0xF0 && s[0] <= 0xF4) {
		l = 4;
		p = s[0] & 0x07U;
		min = 0x10000;
	} else {
		return 0;
	}
	if (n < l) {
		return 0;
	}
	for (size_t k = 1; k < l; k++) {
		if ((s[k] & 0xC0U) != 0x80U) {
			return 0;
		}
		p = p << 6 | (s[k] & 0x3FU);
	}
	if (p < min || p > 0x10FFFF || (p >= 0xD800 && p <= 0xDFFF) || p <= 0x9F || p == 0x061C || p == 0x200E ||
	    p == 0x200F || (p >= 0x2028 && p <= 0x202E) || (p >= 0x2066 && p <= 0x2069)) {
		return 0;
	}
	return l;
}

static void echapper(const char *source, size_t n, size_t t)
{
	char *sortie = malloc(t);
	unsigned char *relu = malloc(n + 1);
	if (sortie == nullptr || relu == nullptr) {
		free(sortie);
		free(relu);
		return;
	}
	journal_echapper(source, n, sortie, t);
	const char *fin = memchr(sortie, '\0', t);
	if (fin == nullptr) {
		abort(); // non terminée dans sa taille
	}
	size_t k = (size_t)(fin - sortie);
	size_t lu = 0;
	for (size_t i = 0; i < k;) {
		unsigned char o = (unsigned char)sortie[i];
		if (o == '\\') {
			if (i + 3 >= k || sortie[i + 1] != 'x' || hexa(sortie[i + 2]) < 0 || hexa(sortie[i + 3]) < 0) {
				abort();
			}
			unsigned char b = (unsigned char)(hexa(sortie[i + 2]) * 16 + hexa(sortie[i + 3]));
			if (!doit_etre_echappe(b)) {
				abort(); // un octet imprimable n'est jamais écrit « \xNN »
			}
			relu[lu++] = b;
			i += 4;
		} else if (o >= 0x80) {
			size_t l = utf8_admis((const unsigned char *)sortie + i, k - i);
			if (l == 0) {
				abort(); // octet haut hors d'un caractère admis
			}
			memcpy(relu + lu, sortie + i, l);
			lu += l;
			i += l;
		} else {
			if (doit_etre_echappe(o)) {
				abort(); // contrôle, DEL, « \ » ou « " » écrit tel quel
			}
			relu[lu++] = o;
			i++;
		}
		if (lu > n) {
			abort();
		}
	}
	if (memcmp(relu, source, lu) != 0) {
		abort(); // la sortie relue n'est pas le début de l'entrée
	}
	if (lu < n && k + 4 < t) {
		abort(); // coupée alors que l'unité suivante (4 octets au plus) tenait
	}
	free(sortie);
	free(relu);
}

// --- 2. Fichiers datés -------------------------------------------------------------------------

static char dossier[] = "/tmp/caster-fuzz-journal-XXXXXX";
static bool dossier_pret;

struct vu {
	char nom[NOM_MAX + 1];
	bool ordinaire;
	dev_t dev;
	ino_t ino;
	off_t taille;
};

[[nodiscard]] static bool jour_valide(const char *j, size_t n)
{
	if (n != 10) {
		return false;
	}
	for (size_t k = 0; k < 10; k++) {
		bool chiffre = j[k] >= '0' && j[k] <= '9';
		if ((k == 4 || k == 7) ? j[k] != '-' : !chiffre) {
			return false;
		}
	}
	return true;
}

// Date du nom si c'est « base.AAAA-MM-JJ », sinon nullptr.
[[nodiscard]] static const char *date_de(const char *nom, const char *base)
{
	size_t lb = strlen(base);
	size_t ln = strlen(nom);
	if (ln != lb + 11 || strncmp(nom, base, lb) != 0 || nom[lb] != '.' || !jour_valide(nom + lb + 1, 10)) {
		return nullptr;
	}
	return nom + lb + 1;
}

// Relevé du dossier ; nombre d'entrées (au plus `max`).
[[nodiscard]] static size_t relever(struct vu *v, size_t max)
{
	DIR *d = opendir(dossier);
	if (d == nullptr) {
		abort();
	}
	size_t n = 0;
	const struct dirent *e;
	while ((e = readdir(d)) != nullptr && n < max) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 || strlen(e->d_name) > NOM_MAX) {
			continue;
		}
		struct stat st;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			continue;
		}
		struct vu *x = &v[n++];
		memcpy(x->nom, e->d_name, strlen(e->d_name) + 1);
		x->ordinaire = S_ISREG(st.st_mode);
		x->dev = st.st_dev;
		x->ino = st.st_ino;
		x->taille = st.st_size;
	}
	closedir(d);
	return n;
}

[[nodiscard]] static const struct vu *chercher(const struct vu *v, size_t n, const char *nom)
{
	for (size_t k = 0; k < n; k++) {
		if (strcmp(v[k].nom, nom) == 0) {
			return &v[k];
		}
	}
	return nullptr;
}

static void vider(void)
{
	DIR *d = opendir(dossier);
	if (d == nullptr) {
		return;
	}
	const struct dirent *e;
	while ((e = readdir(d)) != nullptr) {
		if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 && unlinkat(dirfd(d), e->d_name, 0) != 0) {
			(void)unlinkat(dirfd(d), e->d_name, AT_REMOVEDIR);
		}
	}
	closedir(d);
}

static void effacer_dossier(void)
{
	vider();
	(void)rmdir(dossier);
}

[[nodiscard]] static bool nom_admis(const char *x, size_t l)
{
	return l > 0 && l <= NOM_MAX && memchr(x, '/', l) == nullptr && memchr(x, '\0', l) == nullptr &&
	       !(l == 1 && x[0] == '.') && !(l == 2 && x[0] == '.' && x[1] == '.');
}

// Fichier effaçable : ordinaire, nom daté exact d'un journal, pas un journal courant.
[[nodiscard]] static const char *effacable(const struct vu *x, const char *acces, const struct vu *cg,
					   const struct vu *ca)
{
	if (!x->ordinaire || (cg != nullptr && x->ino == cg->ino && x->dev == cg->dev) ||
	    (ca != nullptr && x->ino == ca->ino && x->dev == ca->dev)) {
		return nullptr;
	}
	const char *d = date_de(x->nom, "j.log");
	return d != nullptr ? d : date_de(x->nom, acces);
}

static void fichiers(const char *texte, size_t n)
{
	if (!dossier_pret) {
		if (mkdtemp(dossier) == nullptr || atexit(effacer_dossier) != 0) {
			abort();
		}
		dossier_pret = true;
	}
	// Lignes : accès, limite, récent, plafond, puis les fichiers.
	const char *lignes[4 + FICHIERS_MAX] = {};
	size_t longueurs[4 + FICHIERS_MAX] = {};
	size_t nl = 0;
	for (size_t i = 0; i <= n && nl < 4 + FICHIERS_MAX;) {
		const char *f = memchr(texte + i, '\n', n - i);
		size_t l = f == nullptr ? n - i : (size_t)(f - (texte + i));
		lignes[nl] = texte + i;
		longueurs[nl++] = l;
		i += l + 1;
	}
	if (nl < 4) {
		return;
	}
	char acces[NOM_MAX + 1] = "ja.log";
	if (nom_admis(lignes[0], longueurs[0]) && lignes[0][0] != '@' && lignes[0][0] != '+') {
		memcpy(acces, lignes[0], longueurs[0]);
		acces[longueurs[0]] = '\0';
	}
	char limite[11] = "";
	char recent[11] = "";
	if (longueurs[1] <= 10) {
		memcpy(limite, lignes[1], longueurs[1]);
		limite[longueurs[1]] = '\0';
	}
	if (longueurs[2] <= 10) {
		memcpy(recent, lignes[2], longueurs[2]);
		recent[longueurs[2]] = '\0';
	}
	uint64_t plafond = 0;
	for (size_t k = 0; k < longueurs[3] && k < 6; k++) {
		plafond = plafond * 10 + (uint64_t)(unsigned char)lignes[3][k] % 10U;
	}
	char nom[NOM_MAX + 1];
	char chemin[sizeof dossier + NOM_MAX + 2];
	for (size_t k = 4; k < nl; k++) {
		if (!nom_admis(lignes[k], longueurs[k])) {
			continue;
		}
		char genre = lignes[k][0];
		size_t debut = genre == '@' || genre == '+' ? 1 : 0;
		if (!nom_admis(lignes[k] + debut, longueurs[k] - debut)) {
			continue;
		}
		memcpy(nom, lignes[k] + debut, longueurs[k] - debut);
		nom[longueurs[k] - debut] = '\0';
		(void)snprintf(chemin, sizeof chemin, "%s/%s", dossier, nom);
		if (genre == '@') {
			if (symlink("j.log", chemin) != 0) {
				continue; // nom déjà pris : ignoré
			}
		} else if (genre == '+') {
			(void)mkdir(chemin, 0700);
		} else {
			int fd = open(chemin, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
			if (fd >= 0) {
				ssize_t w = write(fd, lignes[k], longueurs[k]);
				(void)w;
				(void)close(fd);
			}
		}
	}
	char cg[sizeof chemin];
	char ca[sizeof chemin];
	(void)snprintf(cg, sizeof cg, "%s/j.log", dossier);
	(void)snprintf(ca, sizeof ca, "%s/%s", dossier, acces);
	struct erreur err = {};
	if (!journal_ouvrir(cg, ca, NIVEAU_INFO, &err)) {
		vider();
		return; // journal d'accès sur un dossier, par exemple
	}
	journal_ecrire(NIVEAU_INFO, "general");
	journal_acces("acces");
	static struct vu avant[FICHIERS_MAX + 8];
	static struct vu apres[FICHIERS_MAX + 8];
	size_t na = relever(avant, FICHIERS_MAX + 8);
	// Journaux courants : par le chemin ouvert (un lien est suivi).
	struct stat sg;
	struct stat sa;
	if (stat(cg, &sg) != 0 || stat(ca, &sa) != 0) {
		abort();
	}
	const struct vu courant_g = {.dev = sg.st_dev, .ino = sg.st_ino};
	const struct vu courant_a = {.dev = sa.st_dev, .ino = sa.st_ino};

	// Effacement par l'âge.
	size_t echecs;
	bool refuse;
	size_t efface = journal_purger(limite, recent, &echecs, &refuse);
	size_t np = relever(apres, FICHIERS_MAX + 8);
	if (na - np != efface || echecs != 0) {
		abort();
	}
	for (size_t k = 0; k < na; k++) {
		if (chercher(apres, np, avant[k].nom) != nullptr) {
			continue;
		}
		const char *d = effacable(&avant[k], acces, &courant_g, &courant_a);
		if (d == nullptr || !jour_valide(limite, strlen(limite)) || strncmp(d, limite, 10) >= 0) {
			abort(); // effacé à tort
		}
	}

	// Plafond : relevé après l'âge.
	na = relever(avant, FICHIERS_MAX + 8);
	efface = journal_plafonner(plafond, &echecs);
	np = relever(apres, FICHIERS_MAX + 8);
	if (na - np != efface || echecs != 0) {
		abort();
	}
	uint64_t reste = 0;
	const struct vu *dernier_efface = nullptr;
	const struct vu *premier_garde = nullptr;
	for (size_t k = 0; k < na; k++) {
		const struct vu *x = &avant[k];
		bool parti = chercher(apres, np, x->nom) == nullptr;
		const char *d = effacable(x, acces, &courant_g, &courant_a);
		if (parti && d == nullptr) {
			abort(); // effacé à tort (journal courant, lien, dossier, autre nom)
		}
		if (d == nullptr) {
			continue;
		}
		const struct vu **borne = parti ? &dernier_efface : &premier_garde;
		const char *db = *borne == nullptr ? nullptr : effacable(*borne, acces, &courant_g, &courant_a);
		int c = db == nullptr ? 0 : strncmp(d, db, 10);
		if (c == 0 && db != nullptr) {
			c = strcmp(x->nom, (*borne)->nom);
		}
		if (*borne == nullptr || (parti ? c > 0 : c < 0)) {
			*borne = x;
		}
		if (!parti) {
			reste += (uint64_t)x->taille;
		}
	}
	if (dernier_efface != nullptr && premier_garde != nullptr) {
		const char *de = effacable(dernier_efface, acces, &courant_g, &courant_a);
		const char *dg = effacable(premier_garde, acces, &courant_g, &courant_a);
		int c = strncmp(de, dg, 10);
		if (c > 0 || (c == 0 && strcmp(dernier_efface->nom, premier_garde->nom) > 0)) {
			abort(); // un plus récent effacé avant un plus ancien
		}
	}
	if (dernier_efface != nullptr) {
		// Le dernier effacé était nécessaire : sans lui, le total dépassait le plafond.
		// Journaux courants comptés comme journal_plafonner : fichiers ordinaires, un seul si
		// les deux chemins sont le même texte.
		const struct vu *g = chercher(apres, np, "j.log");
		const struct vu *a = strcmp(acces, "j.log") != 0 ? chercher(apres, np, acces) : nullptr;
		uint64_t courants = (g != nullptr && g->ordinaire ? (uint64_t)g->taille : 0) +
				    (a != nullptr && a->ordinaire ? (uint64_t)a->taille : 0);
		if (courants + reste + (uint64_t)dernier_efface->taille <= plafond) {
			abort(); // effacé de trop
		}
	}
	if (chercher(apres, np, "j.log") == nullptr || chercher(apres, np, acces) == nullptr) {
		abort(); // journal courant effacé
	}
	journal_fermer();
	vider();
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	const char *texte = (const char *)donnees;
	if (taille > 0) {
		echapper(texte, taille, 1 + (size_t)donnees[0] % 64U);
	}
	size_t grand = taille * 4 + 1;
	echapper(texte, taille, grand);
	if (taille <= 4096) {
		fichiers(texte, taille);
	}
	return 0;
}
