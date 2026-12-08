// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "journal/journal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int fd_general = STDERR_FILENO;
static int fd_acces = -1;
static enum niveau_journal niveau_courant = NIVEAU_INFO;
// Chemins des journaux ouverts dans un fichier (rotation, purge) ; nullptr sinon.
static char *chemin_general_ouvert;
static char *chemin_acces_ouvert;
// Vrai après une réouverture refusée à la rotation : journal_reessayer la retente.
static bool a_rouvrir;

[[nodiscard]] static int ouvrir(const char *chemin, struct erreur *err)
{
	int fd = open(chemin, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0640);
	if (fd < 0) {
		erreur_fixer(err, 0, "impossible d'ouvrir le journal « %s » : %s", chemin, strerror(errno));
	}
	return fd;
}

[[nodiscard]] bool journal_ouvrir(const char *chemin_general, const char *chemin_acces,
				  enum niveau_journal niveau, struct erreur *err)
{
	int g = STDERR_FILENO;
	int a = -1;
	char *cg = chemin_general != nullptr ? strdup(chemin_general) : nullptr;
	char *ca = chemin_acces != nullptr ? strdup(chemin_acces) : nullptr;
	if ((chemin_general != nullptr && cg == nullptr) || (chemin_acces != nullptr && ca == nullptr)) {
		free(cg);
		free(ca);
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	if (chemin_general != nullptr) {
		g = ouvrir(chemin_general, err);
		if (g < 0) {
			free(cg);
			free(ca);
			return false;
		}
	}
	if (chemin_acces != nullptr) {
		a = ouvrir(chemin_acces, err);
		if (a < 0) {
			if (g != STDERR_FILENO) {
				close(g);
			}
			free(cg);
			free(ca);
			return false;
		}
	}
	journal_fermer();
	fd_general = g;
	fd_acces = a;
	chemin_general_ouvert = cg;
	chemin_acces_ouvert = ca;
	niveau_courant = niveau;
	return true;
}

void journal_niveau(enum niveau_journal niveau)
{
	niveau_courant = niveau;
}

[[nodiscard]] bool journal_actif(enum niveau_journal niveau)
{
	return niveau <= niveau_courant;
}

void journal_fermer(void)
{
	if (fd_general != STDERR_FILENO && fd_general >= 0) {
		close(fd_general);
	}
	if (fd_acces >= 0) {
		close(fd_acces);
	}
	fd_general = STDERR_FILENO;
	fd_acces = -1;
	a_rouvrir = false;
	free(chemin_general_ouvert);
	free(chemin_acces_ouvert);
	chemin_general_ouvert = nullptr;
	chemin_acces_ouvert = nullptr;
}

[[nodiscard]] static bool jour_valide(const char *j)
{
	for (size_t k = 0; k < 10; k++) {
		bool chiffre = j[k] >= '0' && j[k] <= '9';
		if ((k == 4 || k == 7) ? j[k] != '-' : !chiffre) {
			return false;
		}
	}
	return j[10] == '\0';
}

// Jour local « AAAA-MM-JJ » de `t`.
[[nodiscard]] static bool jour_de(time_t t, char sortie[static 11])
{
	struct tm tm;
	return localtime_r(&t, &tm) != nullptr && strftime(sortie, 11, "%Y-%m-%d", &tm) == 10;
}

// Renomme `chemin` en `dest` sans jamais écraser : lien puis effacement de l'ancien nom (un
// « dest » apparu entre-temps fait échouer link, pas disparaître). Là où les liens durs sont
// refusés : vérification puis rename (la course entre les deux reste possible).
[[nodiscard]] static bool renommer_sans_ecraser(const char *chemin, const char *dest, struct erreur *err)
{
	if (link(chemin, dest) != 0) {
		int e = errno;
		struct stat st;
		if (e == EEXIST) {
			erreur_fixer(err, 0, "« %s » existe déjà : journal non renommé", dest);
			return false;
		}
		// Liens durs refusés (FAT, certains partages, protected_hardlinks) : renommage simple
		// après vérification que le nom daté est libre.
		if (e != EPERM && e != EOPNOTSUPP && e != ENOSYS && e != EACCES && e != EMLINK) {
			erreur_fixer(err, 0, "impossible de renommer le journal « %s » : %s", chemin, strerror(e));
			return false;
		}
		if (lstat(dest, &st) == 0) {
			erreur_fixer(err, 0, "« %s » existe déjà : journal non renommé", dest);
			return false;
		}
		if (rename(chemin, dest) != 0) {
			erreur_fixer(err, 0, "impossible de renommer le journal « %s » : %s", chemin, strerror(errno));
			return false;
		}
		return true;
	}
	if (unlink(chemin) != 0) {
		erreur_fixer(err, 0, "impossible de renommer le journal « %s » : %s", chemin, strerror(errno));
		if (unlink(dest) != 0) {
			erreur_fixer(err, 0, "impossible de renommer le journal « %s » : %s ; « %s » reste aussi", chemin,
				     strerror(errno), dest);
		}
		return false;
	}
	return true;
}

// Rotation commune. `jour` non nul : chaque journal devient « chemin.jour ». `jour` nul
// (rattrapage) : seul un journal non vide dont la dernière écriture date d'un jour avant
// `avant` est renommé, sous le jour de cette écriture. Seuls les fichiers ordinaires sont
// renommés : un lien (vers /dev/stdout ou un autre fichier) ou un fichier spécial reste tel quel.
[[nodiscard]] static bool tourner(const char *jour, const char *avant, struct erreur *err)
{
	bool ok = true;
	struct erreur e = {};
	const char *chemins[2] = {chemin_general_ouvert, chemin_acces_ouvert};
	for (size_t k = 0; k < 2; k++) {
		if (chemins[k] == nullptr || (k == 1 && chemins[0] != nullptr && strcmp(chemins[0], chemins[1]) == 0)) {
			continue; // même fichier pour les deux journaux : renommé une fois
		}
		struct stat st;
		if (lstat(chemins[k], &st) != 0 || !S_ISREG(st.st_mode)) {
			continue;
		}
		char date[11];
		if (jour != nullptr) {
			memcpy(date, jour, sizeof date);
		} else if (avant == nullptr || st.st_size == 0 || !jour_de(st.st_mtime, date) || strcmp(date, avant) >= 0) {
			continue;
		}
		size_t n = strlen(chemins[k]) + 12;
		char *dest = malloc(n);
		if (dest == nullptr) {
			erreur_fixer(err, 0, "mémoire épuisée");
			return false;
		}
		(void)snprintf(dest, n, "%s.%s", chemins[k], date);
		// Le premier échec est gardé dans `err`.
		if (!renommer_sans_ecraser(chemins[k], dest, ok ? err : &e)) {
			ok = false;
		}
		free(dest);
	}
	// Réouverture sous les mêmes noms (copies : journal_ouvrir remplace les chemins gardés).
	char *g = chemin_general_ouvert != nullptr ? strdup(chemin_general_ouvert) : nullptr;
	char *a = chemin_acces_ouvert != nullptr ? strdup(chemin_acces_ouvert) : nullptr;
	bool copies = (chemin_general_ouvert == nullptr || g != nullptr) && (chemin_acces_ouvert == nullptr || a != nullptr);
	struct erreur e2 = {};
	if (!copies || !journal_ouvrir(g, a, niveau_courant, &e2)) {
		a_rouvrir = true;
		if (ok) {
			erreur_fixer(err, 0, "%s", copies ? e2.texte : "mémoire épuisée");
		}
		ok = false;
	}
	free(g);
	free(a);
	return ok;
}

[[nodiscard]] enum journal_reouverture journal_reessayer(void)
{
	if (!a_rouvrir) {
		return JOURNAL_REOUVERTURE_RIEN;
	}
	char *g = chemin_general_ouvert != nullptr ? strdup(chemin_general_ouvert) : nullptr;
	char *a = chemin_acces_ouvert != nullptr ? strdup(chemin_acces_ouvert) : nullptr;
	bool copies = (chemin_general_ouvert == nullptr || g != nullptr) && (chemin_acces_ouvert == nullptr || a != nullptr);
	struct erreur e = {};
	bool ok = copies && journal_ouvrir(g, a, niveau_courant, &e);
	free(g);
	free(a);
	return ok ? JOURNAL_REOUVERTS : JOURNAL_REOUVERTURE_REFUSEE;
}

[[nodiscard]] bool journal_tourner(const char *jour, struct erreur *err)
{
	if (!jour_valide(jour)) {
		erreur_fixer(err, 0, "jour de rotation invalide");
		return false;
	}
	return tourner(jour, nullptr, err);
}

[[nodiscard]] bool journal_rattraper(const char *aujourdhui, struct erreur *err)
{
	if (!jour_valide(aujourdhui)) {
		erreur_fixer(err, 0, "jour de rotation invalide");
		return false;
	}
	return tourner(nullptr, aujourdhui, err);
}

// Vrai si `x` est « nom.AAAA-MM-JJ » (nom de longueur `ln`, date en chiffres).
[[nodiscard]] static bool nom_date(const char *x, const char *nom, size_t ln)
{
	return strlen(x) == ln + 11 && strncmp(x, nom, ln) == 0 && x[ln] == '.' && jour_valide(x + ln + 1);
}

// Vrai si `st` est le fichier où un journal écrit en ce moment (même appareil, même nœud) : il
// n'est jamais effacé, même sous un nom daté (celui de l'autre journal, ou le sien quand la
// réouverture qui suit une rotation a été refusée : les lignes y continuent).
[[nodiscard]] static bool fichier_courant(const struct stat *st)
{
	const int fds[2] = {fd_general, fd_acces};
	for (size_t k = 0; k < 2; k++) {
		struct stat c;
		if (fds[k] >= 0 && fstat(fds[k], &c) == 0 && c.st_dev == st->st_dev && c.st_ino == st->st_ino) {
			return true;
		}
	}
	return false;
}

// Efface à côté de `chemin` les « nom.AAAA-MM-JJ » d'avant `limite`, seulement si un fichier
// daté de `recent` ou après existe (sinon l'horloge est peut-être fausse : `*refuse` passe à vrai).
[[nodiscard]] static size_t purger_un(const char *chemin, const char *limite, const char *recent, size_t *echecs,
				      bool *refuse)
{
	const char *barre = strrchr(chemin, '/');
	const char *nom = barre != nullptr ? barre + 1 : chemin;
	size_t ln = strlen(nom);
	char *dossier = barre != nullptr ? strndup(chemin, (size_t)(barre - chemin) + (barre == chemin ? 1 : 0)) : strdup(".");
	if (dossier == nullptr) {
		(*echecs)++;
		return 0;
	}
	DIR *d = opendir(dossier);
	free(dossier);
	if (d == nullptr) {
		(*echecs)++;
		return 0;
	}
	const struct dirent *f;
	bool vieux = false;
	bool frais = false;
	while ((f = readdir(d)) != nullptr) {
		if (nom_date(f->d_name, nom, ln)) {
			frais = frais || strcmp(f->d_name + ln + 1, recent) >= 0;
			vieux = vieux || strcmp(f->d_name + ln + 1, limite) < 0;
		}
	}
	if (!vieux) {
		closedir(d);
		return 0;
	}
	if (!frais) {
		*refuse = true;
		closedir(d);
		return 0;
	}
	rewinddir(d);
	size_t efface = 0;
	while ((f = readdir(d)) != nullptr) {
		const char *x = f->d_name;
		if (!nom_date(x, nom, ln) || strcmp(x + ln + 1, limite) >= 0) {
			continue;
		}
		struct stat st;
		if (fstatat(dirfd(d), x, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) || fichier_courant(&st)) {
			continue;
		}
		if (unlinkat(dirfd(d), x, 0) == 0) {
			efface++;
		} else {
			(*echecs)++;
		}
	}
	closedir(d);
	return efface;
}

[[nodiscard]] size_t journal_purger(const char *limite, const char *recent, size_t *echecs, bool *refuse)
{
	*echecs = 0;
	*refuse = false;
	if (!jour_valide(limite) || !jour_valide(recent)) {
		return 0;
	}
	size_t n = 0;
	if (chemin_general_ouvert != nullptr) {
		n += purger_un(chemin_general_ouvert, limite, recent, echecs, refuse);
	}
	if (chemin_acces_ouvert != nullptr && (chemin_general_ouvert == nullptr || strcmp(chemin_acces_ouvert, chemin_general_ouvert) != 0)) {
		n += purger_un(chemin_acces_ouvert, limite, recent, echecs, refuse);
	}
	return n;
}

struct date_fichier {
	char *chemin;
	char date[11];
	uint64_t taille;
};

[[nodiscard]] static int comparer_dates(const void *a, const void *b)
{
	const struct date_fichier *x = a;
	const struct date_fichier *y = b;
	int c = strcmp(x->date, y->date);
	return c != 0 ? c : strcmp(x->chemin, y->chemin);
}

// Ajoute à `liste` les « nom.AAAA-MM-JJ » ordinaires à côté de `chemin`, et à `total` leur taille
// et celle du journal courant. Faux si la mémoire manque.
[[nodiscard]] static bool recenser(const char *chemin, struct date_fichier **liste, size_t *n, size_t *cap,
				   uint64_t *total)
{
	struct stat st;
	if (lstat(chemin, &st) == 0 && S_ISREG(st.st_mode)) {
		*total += (uint64_t)st.st_size;
	}
	const char *barre = strrchr(chemin, '/');
	const char *nom = barre != nullptr ? barre + 1 : chemin;
	size_t ln = strlen(nom);
	char *dossier = barre != nullptr ? strndup(chemin, (size_t)(barre - chemin) + (barre == chemin ? 1 : 0)) : strdup(".");
	if (dossier == nullptr) {
		return false;
	}
	DIR *d = opendir(dossier);
	if (d == nullptr) {
		free(dossier);
		return true;
	}
	bool ok = true;
	const struct dirent *f;
	while (ok && (f = readdir(d)) != nullptr) {
		const char *x = f->d_name;
		// Un journal courant sous un nom daté est compté par son propre chemin (pas deux fois).
		if (!nom_date(x, nom, ln) || fstatat(dirfd(d), x, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) ||
		    fichier_courant(&st)) {
			continue;
		}
		if (*n == *cap) {
			size_t c = *cap == 0 ? 16 : *cap * 2;
			struct date_fichier *l = c > SIZE_MAX / sizeof *l ? nullptr : realloc(*liste, c * sizeof *l);
			if (l == nullptr) {
				ok = false;
				break;
			}
			*liste = l;
			*cap = c;
		}
		size_t t = strlen(dossier) + 1 + strlen(x) + 1;
		char *p = malloc(t);
		if (p == nullptr) {
			ok = false;
			break;
		}
		(void)snprintf(p, t, "%s/%s", dossier, x);
		struct date_fichier *e = &(*liste)[(*n)++];
		e->chemin = p;
		memcpy(e->date, x + ln + 1, sizeof e->date);
		e->taille = (uint64_t)st.st_size;
		*total += e->taille;
	}
	closedir(d);
	free(dossier);
	return ok;
}

[[nodiscard]] size_t journal_plafonner(uint64_t max_octets, size_t *echecs)
{
	*echecs = 0;
	struct date_fichier *liste = nullptr;
	size_t n = 0;
	size_t cap = 0;
	uint64_t total = 0;
	bool ok = true;
	if (chemin_general_ouvert != nullptr) {
		ok = recenser(chemin_general_ouvert, &liste, &n, &cap, &total);
	}
	if (ok && chemin_acces_ouvert != nullptr &&
	    (chemin_general_ouvert == nullptr || strcmp(chemin_acces_ouvert, chemin_general_ouvert) != 0)) {
		ok = recenser(chemin_acces_ouvert, &liste, &n, &cap, &total);
	}
	size_t efface = 0;
	if (!ok) {
		(*echecs)++;
	} else if (n > 0) {
		qsort(liste, n, sizeof *liste, comparer_dates);
		for (size_t k = 0; k < n && total > max_octets; k++) {
			struct stat st;
			if (lstat(liste[k].chemin, &st) != 0 || !S_ISREG(st.st_mode) || fichier_courant(&st)) {
				continue;
			}
			if (unlink(liste[k].chemin) == 0) {
				total -= liste[k].taille;
				efface++;
			} else {
				(*echecs)++;
			}
		}
	}
	for (size_t k = 0; k < n; k++) {
		free(liste[k].chemin);
	}
	free(liste);
	return efface;
}

// Écrit « heure message\n » d'un seul write ; le message est tronqué s'il est trop long.
[[gnu::format(printf, 2, 0)]]
static void ecrire(int fd, const char *format, va_list ap)
{
	if (fd < 0) {
		return;
	}
	char ligne[JOURNAL_LIGNE_MAX];
	struct timespec ts;
	struct tm tm;
	clock_gettime(CLOCK_REALTIME, &ts);
	time_t s = ts.tv_sec;
	size_t n = 0;
	if (localtime_r(&s, &tm) != nullptr) {
		n = strftime(ligne, sizeof ligne, "%Y-%m-%d %H:%M:%S", &tm);
	}
	int r = snprintf(ligne + n, sizeof ligne - n, ".%03ld ", (long)(ts.tv_nsec / 1000000));
	if (r > 0) {
		n += (size_t)r;
	}
	if (n < sizeof ligne - 1) {
		r = vsnprintf(ligne + n, sizeof ligne - 1 - n, format, ap);
		if (r > 0) {
			n += (size_t)r < sizeof ligne - 1 - n ? (size_t)r : sizeof ligne - 2 - n;
		}
	}
	ligne[n++] = '\n';
	size_t fait = 0;
	while (fait < n) {
		ssize_t w = write(fd, ligne + fait, n - fait);
		if (w < 0) {
			if (errno == EINTR) {
				continue;
			}
			return; // un journal plein ou fermé n'arrête pas le service
		}
		fait += (size_t)w;
	}
}

// Longueur de la séquence UTF-8 qui commence en `s` (`n` octets disponibles, s[0] >= 0x80) et
// peut être écrite telle quelle ; 0 sinon : octet de suite seul, séquence coupée, forme trop
// longue, demi-codet, au-delà de U+10FFFF, et les commandes C1 (U+0080 à U+009F, par exemple
// CSI : un terminal qui affiche le journal peut les exécuter comme une séquence d'échappement).
// Aussi, les séparateurs de ligne et de paragraphe Unicode (U+2028, U+2029 : une nouvelle ligne
// pour certains lecteurs) et les contrôles bidirectionnels (U+061C, U+200E, U+200F, U+202A à
// U+202E, U+2066 à U+2069 : ils retournent l'ordre d'affichage, une ligne lue n'est plus celle
// qui est écrite) : relecture de la PR 31.
[[nodiscard]] static bool invisible_trompeur(uint32_t point)
{
	return point == 0x061C || point == 0x200E || point == 0x200F || (point >= 0x2028 && point <= 0x202E) ||
	       (point >= 0x2066 && point <= 0x2069);
}

[[nodiscard]] static size_t utf8_ecrivable(const unsigned char *s, size_t n)
{
	size_t l;
	uint32_t point;
	uint32_t minimum;
	if (s[0] >= 0xC2 && s[0] <= 0xDF) {
		l = 2;
		point = s[0] & 0x1FU;
		minimum = 0x80;
	} else if (s[0] >= 0xE0 && s[0] <= 0xEF) {
		l = 3;
		point = s[0] & 0x0FU;
		minimum = 0x800;
	} else if (s[0] >= 0xF0 && s[0] <= 0xF4) {
		l = 4;
		point = s[0] & 0x07U;
		minimum = 0x10000;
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
		point = point << 6 | (s[k] & 0x3FU);
	}
	if (point < minimum || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF) || point <= 0x9F ||
	    invisible_trompeur(point)) {
		return 0;
	}
	return l;
}

void journal_echapper(const char *source, size_t n, char *sortie, size_t taille)
{
	static const char hexa[] = "0123456789abcdef";
	if (taille == 0) {
		return;
	}
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char o = (unsigned char)source[i];
		size_t l = o >= 0x80 ? utf8_ecrivable((const unsigned char *)source + i, n - i) : 0;
		if (l > 0) {
			// Caractère UTF-8 valide (un nom accentué reste lisible) : entier ou pas du tout.
			if (k + l >= taille) {
				break;
			}
			memcpy(sortie + k, source + i, l);
			k += l;
			i += l - 1;
		} else if (o >= 0x20 && o < 0x7F && o != '\\' && o != '"') {
			if (k + 1 >= taille) {
				break;
			}
			sortie[k++] = (char)o;
		} else {
			if (k + 4 >= taille) {
				break;
			}
			sortie[k++] = '\\';
			sortie[k++] = 'x';
			sortie[k++] = hexa[o >> 4];
			sortie[k++] = hexa[o & 0xFU];
		}
	}
	sortie[k] = '\0';
}

void journal_ecrire(enum niveau_journal niveau, const char *format, ...)
{
	if (!journal_actif(niveau)) {
		return;
	}
	va_list ap;
	va_start(ap, format);
	ecrire(fd_general, format, ap);
	va_end(ap);
}

void journal_acces(const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	ecrire(fd_acces, format, ap);
	va_end(ap);
}
