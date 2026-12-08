// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// État de l'API d'administration en Protobuf : listes, fichier d'état, journal des révisions
// (docs/contrats/admin-protobuf.md § 5 et § 6).

#define _POSIX_C_SOURCE 200809L

#include "api/etat.h"

#include <errno.h>
#include <fcntl.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char ENTETE[] = "caster-api-etat-1";
static const char MOT_REVISION[] = "revision_hub";
static const char MOT_MODIFIE[] = "modifie_localement";
static const char *const MOTS[API_LISTES] = {
	[API_QUARANTAINE] = "quarantaine",
	[API_ARRET] = "arret",
};

[[nodiscard]] bool api_nom_valide(const char *nom, size_t n)
{
	if (nom == nullptr || n == 0 || n > API_MONTAGE_MAX) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		unsigned char o = (unsigned char)nom[k];
		if (o < 0x21 || o > 0x7e || o == '/' || o == '?' || o == ';') {
			return false;
		}
	}
	return true;
}

void api_refus_noter(struct api_refus *r, const char *nom)
{
	for (size_t k = 0; k < r->nb; k++) {
		if (strcmp(r->noms[k], nom) == 0) {
			return;
		}
	}
	if (r->nb < API_REFUSES_MAX) {
		r->noms[r->nb++] = nom;
	}
}

// Rang de `nom` dans la liste rangée : indice où il est (`*trouve`), ou où l'insérer.
[[nodiscard]] static size_t rang(const struct api_noms *l, const char *nom, bool *trouve)
{
	size_t bas = 0;
	size_t haut = l->nb;
	*trouve = false;
	while (bas < haut) {
		size_t milieu = bas + (haut - bas) / 2;
		int c = strcmp(l->noms[milieu], nom);
		if (c == 0) {
			*trouve = true;
			return milieu;
		}
		if (c < 0) {
			bas = milieu + 1;
		} else {
			haut = milieu;
		}
	}
	return bas;
}

[[nodiscard]] bool api_etat_contient(const struct api_etat *e, enum api_liste l, const char *nom)
{
	if ((unsigned int)l >= API_LISTES || nom == nullptr) {
		return false;
	}
	bool trouve;
	(void)rang(&e->listes[l], nom, &trouve);
	return trouve;
}

[[nodiscard]] enum api_changement api_etat_changer(struct api_etat *e, enum api_liste l, const char *nom, bool present)
{
	if ((unsigned int)l >= API_LISTES || nom == nullptr || !api_nom_valide(nom, strlen(nom))) {
		return API_NOM;
	}
	struct api_noms *n = &e->listes[l];
	bool trouve;
	size_t k = rang(n, nom, &trouve);
	if (trouve == present) {
		return API_DEJA;
	}
	if (!present) {
		free(n->noms[k]);
		memmove(&n->noms[k], &n->noms[k + 1], (n->nb - k - 1) * sizeof n->noms[0]);
		n->nb--;
		if (n->nb == 0) {
			free(n->noms);
			n->noms = nullptr;
		}
		return API_CHANGE;
	}
	if (n->nb >= API_NOMS_MAX) {
		return API_PLEIN;
	}
	char *copie = strdup(nom);
	char **t = copie == nullptr ? nullptr : realloc(n->noms, (n->nb + 1) * sizeof n->noms[0]);
	if (t == nullptr) {
		free(copie);
		return API_MEMOIRE;
	}
	n->noms = t;
	memmove(&n->noms[k + 1], &n->noms[k], (n->nb - k) * sizeof n->noms[0]);
	n->noms[k] = copie;
	n->nb++;
	return API_CHANGE;
}

void api_etat_liberer(struct api_etat *e)
{
	for (size_t l = 0; l < API_LISTES; l++) {
		for (size_t k = 0; k < e->listes[l].nb; k++) {
			free(e->listes[l].noms[k]);
		}
		free(e->listes[l].noms);
	}
	*e = (struct api_etat){};
}

[[nodiscard]] bool api_etat_copier(const struct api_etat *src, struct api_etat *dst)
{
	*dst = (struct api_etat){};
	dst->revision_hub = src->revision_hub;
	dst->modifie_localement = src->modifie_localement;
	for (size_t l = 0; l < API_LISTES; l++) {
		const struct api_noms *s = &src->listes[l];
		if (s->nb == 0) {
			continue;
		}
		struct api_noms *d = &dst->listes[l];
		d->noms = calloc(s->nb, sizeof d->noms[0]);
		if (d->noms == nullptr) {
			api_etat_liberer(dst);
			return false;
		}
		for (size_t k = 0; k < s->nb; k++) {
			d->noms[k] = strdup(s->noms[k]);
			if (d->noms[k] == nullptr) {
				d->nb = k;
				api_etat_liberer(dst);
				return false;
			}
		}
		d->nb = s->nb;
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Texte du fichier d'état.

// Numéro de révision du hub : 1 à 20 chiffres, sans zéro de tête ni signe, de 1 à 2⁶⁴ − 1.
[[nodiscard]] static bool lire_revision(const char *p, size_t l, uint64_t *v)
{
	if (l == 0 || l > 20 || p[0] == '0') {
		return false;
	}
	uint64_t n = 0;
	for (size_t k = 0; k < l; k++) {
		if (p[k] < '0' || p[k] > '9' || ckd_mul(&n, n, (uint64_t)10) || ckd_add(&n, n, (uint64_t)(p[k] - '0'))) {
			return false;
		}
	}
	*v = n;
	return true;
}

[[nodiscard]] bool api_etat_lire_texte(const char *t, size_t n, struct api_etat *e, struct erreur *err)
{
	*e = (struct api_etat){};
	erreur_effacer(err);
	if (n > API_FICHIER_MAX) {
		erreur_fixer(err, 0, "fichier trop gros");
		return false;
	}
	if (n == 0 || t[n - 1] != '\n') {
		erreur_fixer(err, 0, "fin de ligne finale absente");
		return false;
	}
	size_t debut = 0;
	unsigned long numero = 0;
	while (debut < n) {
		const char *p = t + debut;
		const char *fin = memchr(p, '\n', n - debut);
		size_t l = (size_t)(fin - p); // fin existe : le dernier octet est « \n »
		debut += l + 1;
		numero++;
		if (numero == 1) {
			if (l != sizeof ENTETE - 1 || memcmp(p, ENTETE, l) != 0) {
				erreur_fixer(err, numero, "en-tête « %s » attendu", ENTETE);
				api_etat_liberer(e);
				return false;
			}
			continue;
		}
		// Révision du hub : ligne 2 seulement ; drapeau : ligne 3 seulement, après elle.
		if (numero == 2 && l > sizeof MOT_REVISION && memcmp(p, MOT_REVISION, sizeof MOT_REVISION - 1) == 0 &&
		    p[sizeof MOT_REVISION - 1] == ' ') {
			if (!lire_revision(p + sizeof MOT_REVISION, l - sizeof MOT_REVISION, &e->revision_hub)) {
				erreur_fixer(err, numero, "numéro de révision du hub refusé");
				api_etat_liberer(e);
				return false;
			}
			continue;
		}
		if (numero == 3 && e->revision_hub != 0 && l == sizeof MOT_MODIFIE - 1 && memcmp(p, MOT_MODIFIE, l) == 0) {
			e->modifie_localement = true;
			continue;
		}
		const char *espace = memchr(p, ' ', l);
		enum api_liste liste = API_LISTES;
		for (size_t k = 0; espace != nullptr && k < API_LISTES; k++) {
			size_t lm = strlen(MOTS[k]);
			if ((size_t)(espace - p) == lm && memcmp(p, MOTS[k], lm) == 0) {
				liste = (enum api_liste)k;
			}
		}
		if (liste == API_LISTES) {
			erreur_fixer(err, numero, "« quarantaine NOM » ou « arret NOM » attendu");
			api_etat_liberer(e);
			return false;
		}
		const char *nom = espace + 1;
		size_t ln = l - (size_t)(nom - p);
		if (!api_nom_valide(nom, ln)) {
			erreur_fixer(err, numero, "nom de point de montage refusé");
			api_etat_liberer(e);
			return false;
		}
		char copie[API_MONTAGE_MAX + 1];
		memcpy(copie, nom, ln);
		copie[ln] = '\0';
		enum api_changement c = api_etat_changer(e, liste, copie, true);
		if (c != API_CHANGE) {
			erreur_fixer(err, numero, "%s",
				     c == API_DEJA    ? "nom en double"
				     : c == API_PLEIN ? "trop de noms"
						      : "mémoire épuisée");
			api_etat_liberer(e);
			return false;
		}
	}
	if (numero == 0) {
		erreur_fixer(err, 0, "en-tête absent");
		return false;
	}
	return true;
}

// Lignes de la révision du hub (« revision_hub N », puis « modifie_localement » si le drapeau est
// levé), écrites dans `s` (`n` octets ; nul et 0 : la longueur seule). Rien sans révision du hub.
// Rend la longueur, comme snprintf.
[[nodiscard]] static int ecrire_revision(char *s, size_t n, const struct api_etat *e)
{
	if (e->revision_hub == 0) {
		return 0;
	}
	return snprintf(s, n, "%s %llu\n%s%s", MOT_REVISION, (unsigned long long)e->revision_hub,
			e->modifie_localement ? MOT_MODIFIE : "", e->modifie_localement ? "\n" : "");
}

[[nodiscard]] bool api_etat_ecrire_texte(const struct api_etat *e, char **t, size_t *n)
{
	*t = nullptr;
	*n = 0;
	size_t taille = sizeof ENTETE; // en-tête et sa fin de ligne
	int lr = ecrire_revision(nullptr, 0, e); // lignes de la révision du hub (0 octet sans elle)
	if (lr < 0 || ckd_add(&taille, taille, (size_t)lr)) {
		return false;
	}
	for (size_t l = 0; l < API_LISTES; l++) {
		for (size_t k = 0; k < e->listes[l].nb; k++) {
			size_t ligne;
			if (ckd_add(&ligne, strlen(MOTS[l]) + 2, strlen(e->listes[l].noms[k])) ||
			    ckd_add(&taille, taille, ligne)) {
				return false;
			}
		}
	}
	char *s = malloc(taille + 1);
	if (s == nullptr) {
		return false;
	}
	size_t p = 0;
	memcpy(s, ENTETE, sizeof ENTETE - 1);
	p += sizeof ENTETE - 1;
	s[p++] = '\n';
	if (ecrire_revision(s + p, taille + 1 - p, e) != lr) {
		free(s);
		return false;
	}
	p += (size_t)lr;
	for (size_t l = 0; l < API_LISTES; l++) {
		for (size_t k = 0; k < e->listes[l].nb; k++) {
			int r = snprintf(s + p, taille + 1 - p, "%s %s\n", MOTS[l], e->listes[l].noms[k]);
			if (r < 0 || (size_t)r >= taille + 1 - p) {
				free(s);
				return false;
			}
			p += (size_t)r;
		}
	}
	*t = s;
	*n = p;
	return true;
}

// ---------------------------------------------------------------------------------------------
// Fichier d'état.

static void dossier_de(const char *chemin, char *dossier, size_t n)
{
	const char *b = strrchr(chemin, '/');
	if (b == nullptr) {
		(void)snprintf(dossier, n, ".");
	} else if (b == chemin) {
		(void)snprintf(dossier, n, "/");
	} else {
		(void)snprintf(dossier, n, "%.*s", (int)(b - chemin), chemin);
	}
}

[[nodiscard]] bool api_etat_lire(const char *chemin, struct api_etat *e, bool *absent, struct erreur *err)
{
	*e = (struct api_etat){};
	erreur_effacer(err);
	*absent = false;
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ENOENT) {
			// Premier démarrage : état vide, mais seulement si le dossier existe. Un dossier absent
			// est plutôt un chemin faux (ou un disque non monté) : l'état écrit ailleurs serait
			// perdu, et un état existant ignoré.
			char d[4096];
			struct stat sd;
			dossier_de(chemin, d, sizeof d);
			if (stat(d, &sd) != 0 || !S_ISDIR(sd.st_mode)) {
				erreur_fixer(err, 0, "fichier absent et dossier %s introuvable", d);
				return false;
			}
			*absent = true;
			return true;
		}
		erreur_fixer(err, 0, "ouverture impossible : %s", strerror(errno));
		return false;
	}
	struct stat st;
	bool ok = false;
	char *tampon = malloc((size_t)API_FICHIER_MAX + 1);
	if (tampon == nullptr) {
		erreur_fixer(err, 0, "mémoire épuisée");
	} else if (fstat(fd, &st) != 0) {
		erreur_fixer(err, 0, "fstat impossible : %s", strerror(errno));
	} else if (!S_ISREG(st.st_mode)) {
		erreur_fixer(err, 0, "pas un fichier ordinaire");
	} else if (st.st_uid != geteuid()) {
		erreur_fixer(err, 0, "n'appartient pas à l'utilisateur du caster");
	} else if ((st.st_mode & 077) != 0) {
		erreur_fixer(err, 0, "droits trop larges (0600 attendu)");
	} else if (st.st_size < 0 || st.st_size > API_FICHIER_MAX) {
		erreur_fixer(err, 0, "fichier trop gros");
	} else {
		// Lu jusqu'à la fin, borné : un fichier qui grandit pendant la lecture est refusé.
		size_t total = 0;
		ssize_t lu = 0;
		for (;;) {
			lu = read(fd, tampon + total, (size_t)API_FICHIER_MAX + 1 - total);
			if (lu < 0 && errno == EINTR) {
				continue;
			}
			if (lu <= 0) {
				break;
			}
			total += (size_t)lu;
			if (total == (size_t)API_FICHIER_MAX + 1) {
				break;
			}
		}
		if (lu < 0) {
			erreur_fixer(err, 0, "lecture impossible : %s", strerror(errno));
		} else if (total > API_FICHIER_MAX) {
			erreur_fixer(err, 0, "fichier trop gros");
		} else {
			ok = api_etat_lire_texte(tampon, total, e, err);
		}
	}
	free(tampon);
	close(fd);
	return ok;
}

[[nodiscard]] static bool ecrire_tout(int fd, const char *octets, size_t n)
{
	while (n > 0) {
		ssize_t e = write(fd, octets, n);
		if (e < 0 && errno == EINTR) {
			continue;
		}
		if (e <= 0) {
			return false;
		}
		octets += e;
		n -= (size_t)e;
	}
	return true;
}

[[nodiscard]] bool api_etat_ecrire(const char *chemin, const struct api_etat *e, struct erreur *err)
{
	erreur_effacer(err);
	char tmp[4096];
	int l = snprintf(tmp, sizeof tmp, "%s.tmp", chemin);
	if (l < 0 || (size_t)l >= sizeof tmp) {
		erreur_fixer(err, 0, "chemin trop long");
		return false;
	}
	char *texte;
	size_t n;
	if (!api_etat_ecrire_texte(e, &texte, &n)) {
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	bool ok = false;
	(void)unlink(tmp); // reste d'une écriture interrompue
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		erreur_fixer(err, 0, "création impossible : %s", strerror(errno));
	} else {
		bool ecrit = ecrire_tout(fd, texte, n) && fsync(fd) == 0;
		int erreur_ecriture = errno;
		if (close(fd) != 0) {
			ecrit = false;
		}
		if (!ecrit) {
			erreur_fixer(err, 0, "écriture impossible : %s", strerror(erreur_ecriture));
			(void)unlink(tmp);
		} else if (rename(tmp, chemin) != 0) {
			erreur_fixer(err, 0, "renommage impossible : %s", strerror(errno));
			(void)unlink(tmp);
		} else {
			ok = true;
			char d[4096];
			dossier_de(chemin, d, sizeof d);
			int fdd = open(d, O_RDONLY | O_CLOEXEC);
			if (fdd < 0 || fsync(fdd) != 0) {
				erreur_fixer(err, 0, "dossier non synchronisé : %s", strerror(errno));
			}
			if (fdd >= 0) {
				close(fdd);
			}
		}
	}
	free(texte);
	return ok;
}

// ---------------------------------------------------------------------------------------------
// Journal des révisions.

void api_journal_noter(struct api_journal *j, const struct api_revision *r)
{
	if (j->nb < API_JOURNAL_MAX) {
		j->entrees[(j->debut + j->nb) % API_JOURNAL_MAX] = *r;
		j->nb++;
		return;
	}
	j->entrees[j->debut] = *r;
	j->debut = (j->debut + 1) % API_JOURNAL_MAX;
}

[[nodiscard]] const struct api_revision *api_journal_entree(const struct api_journal *j, size_t k)
{
	if (k >= j->nb) {
		return nullptr;
	}
	return &j->entrees[(j->debut + k) % API_JOURNAL_MAX];
}
