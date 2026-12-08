// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Historique des connexions en CSV : voir historique.h et docs/extensions/historique-gelf.md § 1.

#define _POSIX_C_SOURCE 200809L

#include "admin/historique.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "journal/journal.h"

const char HISTORIQUE_ENTETE[] = "debut,fin,duree_ms,role,connexion,montage,base_servie,utilisateur,adresse_ip,"
				 "octets_recus,octets_envoyes,reason_code\n";

enum { JOUR_LONGUEUR = 10 };

static const char CSV[] = ".csv";

[[nodiscard]] static bool debut_formule(char o)
{
	return o == '=' || o == '+' || o == '-' || o == '@' || o == '\t' || o == '\r';
}

[[nodiscard]] bool historique_champ(const char *texte, size_t n, char *sortie, size_t taille, size_t *lg)
{
	*lg = 0;
	if (taille == 0) {
		return false;
	}
	sortie[0] = '\0';
	bool formule = n > 0 && debut_formule(texte[0]);
	bool guillemets = formule;
	for (size_t k = 0; k < n && !guillemets; k++) {
		char o = texte[k];
		guillemets = o == ',' || o == '"' || o == '\r' || o == '\n';
	}
	size_t j = 0;
	// Place nécessaire vérifiée octet par octet : `j` ne dépasse jamais taille - 1.
	if (guillemets) {
		if (j + 1 >= taille) {
			return false;
		}
		sortie[j++] = '"';
		if (formule) {
			if (j + 1 >= taille) {
				sortie[0] = '\0';
				return false;
			}
			sortie[j++] = '\'';
		}
	}
	for (size_t k = 0; k < n; k++) {
		size_t besoin = texte[k] == '"' ? 2 : 1;
		if (j + besoin >= taille) {
			sortie[0] = '\0';
			return false;
		}
		if (texte[k] == '"') {
			sortie[j++] = '"';
		}
		sortie[j++] = texte[k];
	}
	if (guillemets) {
		if (j + 1 >= taille) {
			sortie[0] = '\0';
			return false;
		}
		sortie[j++] = '"';
	}
	sortie[j] = '\0';
	*lg = j;
	return true;
}

void historique_heure(int64_t unix_ms, char heure[HISTORIQUE_HEURE_TAILLE])
{
	int64_t s = unix_ms / 1000;
	int64_t ms = unix_ms % 1000;
	if (ms < 0) {
		ms += 1000;
		s--;
	}
	time_t t = (time_t)s;
	struct tm tm;
	char base[20];
	char decalage[8];
	if (localtime_r(&t, &tm) == nullptr || strftime(base, sizeof base, "%Y-%m-%dT%H:%M:%S", &tm) != 19 ||
	    strftime(decalage, sizeof decalage, "%z", &tm) != 5) {
		snprintf(heure, HISTORIQUE_HEURE_TAILLE, "1970-01-01T00:00:00.000+00:00");
		return;
	}
	// « +0100 » devient « +01:00 » (forme étendue d'ISO 8601, comme le reste de l'heure).
	snprintf(heure, HISTORIQUE_HEURE_TAILLE, "%s.%03d%.3s:%.2s", base, (int)ms, decalage, decalage + 3);
}

void historique_jour(int64_t unix_s, int64_t moins_jours, char jour[HISTORIQUE_JOUR_TAILLE])
{
	time_t t = (time_t)unix_s;
	struct tm tm;
	if (localtime_r(&t, &tm) == nullptr) {
		snprintf(jour, HISTORIQUE_JOUR_TAILLE, "1970-01-01");
		return;
	}
	// Midi : un changement d'heure (23 ou 25 h dans la journée) ne fait pas sauter de jour.
	tm.tm_hour = 12;
	tm.tm_min = 0;
	tm.tm_sec = 0;
	tm.tm_isdst = -1;
	if (moins_jours > HISTORIQUE_RETENTION_MAX) {
		moins_jours = HISTORIQUE_RETENTION_MAX;
	}
	tm.tm_mday -= (int)moins_jours;
	if (mktime(&tm) == (time_t)-1 || strftime(jour, HISTORIQUE_JOUR_TAILLE, "%Y-%m-%d", &tm) != JOUR_LONGUEUR) {
		snprintf(jour, HISTORIQUE_JOUR_TAILLE, "1970-01-01");
	}
}

// Ajoute `n` octets à la ligne ; faux si la place manque.
[[nodiscard]] static bool ajouter(char *sortie, size_t taille, size_t *j, const char *t, size_t n)
{
	size_t fin;
	if (ckd_add(&fin, *j, n) || fin > taille) {
		return false;
	}
	memcpy(sortie + *j, t, n);
	*j = fin;
	return true;
}

[[nodiscard]] static bool ajouter_texte(char *sortie, size_t taille, size_t *j, const char *texte, bool virgule)
{
	char echappe[HISTORIQUE_CHAMP_MAX] = {}; // tout à zéro : terminé même vu d'ici (clang-analyzer)
	char champ[2 * HISTORIQUE_CHAMP_MAX + 4];
	size_t n = 0;
	if (texte != nullptr) {
		journal_echapper(texte, strlen(texte), echappe, sizeof echappe);
	}
	if (!historique_champ(echappe, strlen(echappe), champ, sizeof champ, &n)) {
		return false; // ne peut pas arriver : chaque octet est au plus doublé
	}
	return ajouter(sortie, taille, j, champ, n) && (!virgule || ajouter(sortie, taille, j, ",", 1));
}

[[nodiscard]] static bool ajouter_entier(char *sortie, size_t taille, size_t *j, uint64_t v)
{
	char t[24];
	int n = snprintf(t, sizeof t, "%" PRIu64 ",", v);
	return n > 0 && ajouter(sortie, taille, j, t, (size_t)n);
}

[[nodiscard]] bool historique_formater(const struct historique_ligne *l, char *sortie, size_t taille, size_t *n)
{
	*n = 0;
	size_t j = 0;
	char debut[HISTORIQUE_HEURE_TAILLE];
	char fin[HISTORIQUE_HEURE_TAILLE];
	historique_heure(l->debut_ms, debut);
	historique_heure(l->fin_ms, fin);
	bool ok = ajouter(sortie, taille, &j, debut, strlen(debut)) && ajouter(sortie, taille, &j, ",", 1) &&
		  ajouter(sortie, taille, &j, fin, strlen(fin)) && ajouter(sortie, taille, &j, ",", 1) &&
		  ajouter_entier(sortie, taille, &j, l->duree_ms > 0 ? (uint64_t)l->duree_ms : 0) &&
		  ajouter_texte(sortie, taille, &j, l->role, true) && ajouter_entier(sortie, taille, &j, l->connexion) &&
		  ajouter_texte(sortie, taille, &j, l->montage, true) && ajouter_texte(sortie, taille, &j, l->base, true) &&
		  ajouter_texte(sortie, taille, &j, l->utilisateur, true) &&
		  ajouter_texte(sortie, taille, &j, l->adresse, true) && ajouter_entier(sortie, taille, &j, l->recus) &&
		  ajouter_entier(sortie, taille, &j, l->envoyes) && ajouter_texte(sortie, taille, &j, l->raison, false) &&
		  ajouter(sortie, taille, &j, "\n", 1);
	if (!ok) {
		return false;
	}
	*n = j;
	return true;
}

[[nodiscard]] static bool finit_par_csv(const char *chemin, size_t n)
{
	size_t c = sizeof CSV - 1;
	return n > c && strcmp(chemin + n - c, CSV) == 0;
}

[[nodiscard]] bool historique_nom_jour(const char *chemin, const char *jour, char *sortie, size_t taille)
{
	size_t n = strlen(chemin);
	int r;
	if (finit_par_csv(chemin, n)) {
		r = snprintf(sortie, taille, "%.*s.%s%s", (int)(n - (sizeof CSV - 1)), chemin, jour, CSV);
	} else {
		r = snprintf(sortie, taille, "%s.%s", chemin, jour);
	}
	return r > 0 && (size_t)r < taille;
}

// « AAAA-MM-JJ », chiffres et tirets à leur place.
[[nodiscard]] static bool forme_jour(const char *t)
{
	for (size_t k = 0; k < JOUR_LONGUEUR; k++) {
		bool tiret = k == 4 || k == 7;
		if (tiret ? t[k] != '-' : (t[k] < '0' || t[k] > '9')) {
			return false;
		}
	}
	return true;
}

// Dossier de `chemin`, puis début et fin des noms datés : « nom. » et « .csv », ou « nom. » et rien.
// `*nom` : dernier élément de `chemin` ; `*debut` : octets de « nom » avant le point.
[[nodiscard]] static bool decouper(const char *chemin, char dossier[HISTORIQUE_CHEMIN_MAX], const char **nom,
				   size_t *debut, const char **suffixe)
{
	const char *barre = strrchr(chemin, '/');
	*nom = barre != nullptr ? barre + 1 : chemin;
	if (barre == nullptr) {
		snprintf(dossier, HISTORIQUE_CHEMIN_MAX, ".");
	} else if (barre == chemin) {
		snprintf(dossier, HISTORIQUE_CHEMIN_MAX, "/");
	} else if ((size_t)(barre - chemin) < HISTORIQUE_CHEMIN_MAX) {
		snprintf(dossier, HISTORIQUE_CHEMIN_MAX, "%.*s", (int)(barre - chemin), chemin);
	} else {
		return false;
	}
	size_t ln = strlen(*nom);
	bool csv = finit_par_csv(*nom, ln);
	*debut = csv ? ln - (sizeof CSV - 1) : ln;
	*suffixe = csv ? CSV : "";
	return true;
}

// Date du nom `f` s'il est nommé exactement comme historique_nom_jour le nomme ; sinon nul.
[[nodiscard]] static const char *date_du_nom(const char *f, const char *nom, size_t debut, const char *suffixe)
{
	size_t lf = strlen(f);
	size_t ls = strlen(suffixe);
	if (lf != debut + 1 + JOUR_LONGUEUR + ls || strncmp(f, nom, debut) != 0 || f[debut] != '.' ||
	    !forme_jour(f + debut + 1) || strcmp(f + debut + 1 + JOUR_LONGUEUR, suffixe) != 0) {
		return nullptr;
	}
	return f + debut + 1;
}

// « dossier/f » dans `p`, vrai seulement pour un fichier ordinaire (lstat : lien, dossier, fichier
// spécial jamais touchés, jamais comptés).
[[nodiscard]] static bool chemin_regulier(const char *dossier, const char *f, char *p, size_t taille, struct stat *st)
{
	int r = snprintf(p, taille, "%s/%s", dossier, f);
	return r > 0 && (size_t)r < taille && lstat(p, st) == 0 && S_ISREG(st->st_mode);
}

// Parcourt les fichiers datés de l'historique (fichiers ordinaires nommés exactement comme
// historique_nom_jour les nomme). `limite` non nul : efface ceux datés d'avant `limite`.
// `recent` non nul : reçoit la date la plus récente vue ("" : aucune). Rend le nombre d'effacés.
[[nodiscard]] static size_t parcourir(const char *chemin, const char *limite, char recent[HISTORIQUE_JOUR_TAILLE],
				      size_t *echecs)
{
	*echecs = 0;
	if (recent != nullptr) {
		recent[0] = '\0';
	}
	char dossier[HISTORIQUE_CHEMIN_MAX];
	const char *nom;
	size_t debut;
	const char *suffixe;
	if (!decouper(chemin, dossier, &nom, &debut, &suffixe)) {
		return 0;
	}
	DIR *d = opendir(dossier);
	if (d == nullptr) {
		return 0;
	}
	size_t effaces = 0;
	struct dirent *e;
	while ((e = readdir(d)) != nullptr) {
		const char *date = date_du_nom(e->d_name, nom, debut, suffixe);
		char p[HISTORIQUE_CHEMIN_MAX];
		struct stat st;
		if (date == nullptr || !chemin_regulier(dossier, e->d_name, p, sizeof p, &st)) {
			continue;
		}
		if (recent != nullptr && strncmp(date, recent, JOUR_LONGUEUR) > 0) {
			memcpy(recent, date, JOUR_LONGUEUR);
			recent[JOUR_LONGUEUR] = '\0';
		}
		if (limite == nullptr || strncmp(date, limite, JOUR_LONGUEUR) >= 0) {
			continue;
		}
		if (unlink(p) == 0) {
			effaces++;
		} else {
			(*echecs)++;
		}
	}
	closedir(d);
	return effaces;
}

[[nodiscard]] size_t historique_purger(const char *chemin, const char *limite, size_t *echecs)
{
	return parcourir(chemin, limite, nullptr, echecs);
}

[[nodiscard]] size_t historique_effacer(const char *chemin, int64_t maintenant_s, int64_t retention, size_t *echecs,
					bool *horloge_douteuse)
{
	*echecs = 0;
	*horloge_douteuse = false;
	if (retention <= 0) {
		return 0;
	}
	char recent[HISTORIQUE_JOUR_TAILLE];
	char garde[HISTORIQUE_JOUR_TAILLE];
	size_t e;
	(void)parcourir(chemin, nullptr, recent, &e);
	historique_jour(maintenant_s, HISTORIQUE_GARDE_JOURS, garde);
	if (recent[0] == '\0' || strcmp(recent, garde) < 0) {
		*horloge_douteuse = true; // aucun fichier récent : l'horloge a peut-être sauté en avant
		return 0;
	}
	// Aucune ligne ne dépasse `retention` jours : gardés, les fichiers datés d'aujourd'hui −
	// (retention − 2) ou après : le plus vieux gardé a retention − 2 jours pleins, retention − 1
	// à la purge du lendemain, jamais retention (même règle que les journaux : service.c,
	// journaux_purger ; avant le 05/12/2026 le fichier d'aujourd'hui − retention était gardé).
	// Le fichier d'aujourd'hui, en cours d'écriture, n'est jamais effacé : `retention` 1 garde
	// donc comme 2 (une ligne vit alors jusqu'à la purge du lendemain, un jour et un instant).
	char limite[HISTORIQUE_JOUR_TAILLE];
	historique_jour(maintenant_s, retention >= 2 ? retention - 2 : 0, limite);
	return parcourir(chemin, limite, nullptr, echecs);
}

struct date_taille {
	char date[HISTORIQUE_JOUR_TAILLE];
	off_t taille;
};

[[nodiscard]] static int par_date(const void *a, const void *b)
{
	return strcmp(((const struct date_taille *)a)->date, ((const struct date_taille *)b)->date);
}

[[nodiscard]] size_t historique_plafonner(const char *chemin, const char *courant, int64_t plafond, size_t *echecs)
{
	*echecs = 0;
	if (plafond <= 0) {
		return 0;
	}
	char dossier[HISTORIQUE_CHEMIN_MAX];
	const char *nom;
	size_t debut;
	const char *suffixe;
	if (!decouper(chemin, dossier, &nom, &debut, &suffixe)) {
		return 0;
	}
	DIR *d = opendir(dossier);
	if (d == nullptr) {
		return 0;
	}
	int64_t total = 0;
	struct stat st;
	if (lstat(chemin, &st) == 0 && S_ISREG(st.st_mode)) {
		total = (int64_t)st.st_size; // fichier unique (`retention` = 0), jamais effacé
	}
	struct date_taille *liste = nullptr;
	size_t n = 0;
	size_t place = 0;
	bool ok = true;
	struct dirent *e;
	while (ok && (e = readdir(d)) != nullptr) {
		const char *date = date_du_nom(e->d_name, nom, debut, suffixe);
		char p[HISTORIQUE_CHEMIN_MAX];
		if (date == nullptr || !chemin_regulier(dossier, e->d_name, p, sizeof p, &st)) {
			continue;
		}
		if (ckd_add(&total, total, (int64_t)st.st_size)) {
			total = INT64_MAX;
		}
		if (courant != nullptr && strncmp(date, courant, JOUR_LONGUEUR) == 0) {
			continue; // fichier courant : compté, jamais effacé
		}
		if (n == place) {
			size_t nouvelle;
			size_t octets;
			if (ckd_mul(&nouvelle, place == 0 ? (size_t)16 : place, (size_t)2) ||
			    ckd_mul(&octets, nouvelle, sizeof *liste)) {
				ok = false;
				break;
			}
			struct date_taille *l = realloc(liste, octets);
			if (l == nullptr) {
				ok = false;
				break;
			}
			liste = l;
			place = nouvelle;
		}
		memcpy(liste[n].date, date, JOUR_LONGUEUR);
		liste[n].date[JOUR_LONGUEUR] = '\0';
		liste[n].taille = st.st_size;
		n++;
	}
	closedir(d);
	size_t effaces = 0;
	if (ok && n > 0) {
		qsort(liste, n, sizeof *liste, par_date);
		for (size_t k = 0; k < n && total > plafond; k++) {
			char f[HISTORIQUE_CHEMIN_MAX];
			char p[HISTORIQUE_CHEMIN_MAX];
			if (!historique_nom_jour(nom, liste[k].date, f, sizeof f) ||
			    !chemin_regulier(dossier, f, p, sizeof p, &st)) {
				continue;
			}
			if (unlink(p) == 0) {
				effaces++;
				total -= (int64_t)st.st_size;
			} else {
				(*echecs)++;
			}
		}
	} else if (!ok) {
		(*echecs)++;
	}
	free(liste);
	return effaces;
}

[[nodiscard]] bool historique_annuler(int fd, off_t taille)
{
	return ftruncate(fd, taille) == 0;
}

[[nodiscard]] bool historique_init(struct historique *h, const char *chemin, int64_t retention)
{
	*h = (struct historique){.fd = -1, .retention = retention};
	h->chemin = strdup(chemin);
	return h->chemin != nullptr;
}

void historique_clore(struct historique *h)
{
	if (h->fd >= 0) {
		close(h->fd);
		h->fd = -1;
	}
}

[[nodiscard]] static bool ouvrir(struct historique *h, const char *jour, struct erreur *err)
{
	char nom[HISTORIQUE_CHEMIN_MAX];
	if (h->retention > 0) {
		if (!historique_nom_jour(h->chemin, jour, nom, sizeof nom)) {
			erreur_fixer(err, 0, "nom de fichier trop long");
			return false;
		}
	} else if (snprintf(nom, sizeof nom, "%s", h->chemin) >= (int)sizeof nom) {
		erreur_fixer(err, 0, "nom de fichier trop long");
		return false;
	}
	// O_NOFOLLOW : un lien posé au nom du fichier n'est jamais suivi (écriture refusée, comptée).
	int fd = open(nom, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0640);
	if (fd < 0) {
		erreur_fixer(err, 0, "%s : %s", nom, strerror(errno));
		return false;
	}
	struct stat st;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 0) {
		ssize_t w = write(fd, HISTORIQUE_ENTETE, sizeof HISTORIQUE_ENTETE - 1);
		if (w != (ssize_t)(sizeof HISTORIQUE_ENTETE - 1)) {
			erreur_fixer(err, 0, "%s : %s", nom, w < 0 ? strerror(errno) : "écriture incomplète");
			if (w > 0) {
				(void)historique_annuler(fd, 0); // jamais un en-tête à moitié écrit
			}
			close(fd);
			return false;
		}
	}
	h->fd = fd;
	snprintf(h->jour, sizeof h->jour, "%s", jour);
	return true;
}

[[nodiscard]] bool historique_ecrire(struct historique *h, const char *ligne, size_t n, const char *jour,
				     struct erreur *err)
{
	erreur_effacer(err);
	if (h->fd >= 0 && h->retention > 0 && strcmp(h->jour, jour) != 0) {
		historique_clore(h); // jour changé : fichier du nouveau jour
	}
	if (h->fd < 0 && !ouvrir(h, jour, err)) {
		return false;
	}
	// Taille avant l'écriture : une écriture incomplète (disque plein) est retirée, jamais une
	// demi-ligne dans le fichier.
	struct stat st;
	bool taille_connue = fstat(h->fd, &st) == 0 && S_ISREG(st.st_mode);
	ssize_t w = write(h->fd, ligne, n);
	if (w != (ssize_t)n) {
		erreur_fixer(err, 0, "%s", w < 0 ? strerror(errno) : "écriture incomplète");
		if (w > 0 && taille_connue && !historique_annuler(h->fd, st.st_size)) {
			erreur_fixer(err, 0, "écriture incomplète, non retirée : %s", strerror(errno));
		}
		historique_clore(h);
		return false;
	}
	return true;
}

void historique_fermer(struct historique *h)
{
	historique_clore(h);
	free(h->chemin);
	*h = (struct historique){.fd = -1};
}
