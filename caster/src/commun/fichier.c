// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "commun/fichier.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <stdarg.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

[[nodiscard]] bool fichier_lire(const char *chemin, size_t taille_max, char **tampon, size_t *taille,
				struct erreur *err)
{
	*tampon = nullptr;
	*taille = 0;
	size_t capacite;
	if (ckd_add(&capacite, taille_max, (size_t)2)) {
		erreur_fixer(err, 0, "taille maximale de fichier invalide");
		return false;
	}
	// O_NONBLOCK : ouvrir une FIFO ne bloque pas ; elle est ensuite refusée comme tout ce qui
	// n'est pas un fichier ordinaire (périphérique, dossier, tube).
	int fd = open(chemin, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		erreur_fixer(err, 0, "impossible d'ouvrir « %s » : %s", chemin, strerror(errno));
		return false;
	}
	struct stat etat;
	if (fstat(fd, &etat) != 0) {
		erreur_fixer(err, 0, "impossible d'examiner « %s » : %s", chemin, strerror(errno));
		close(fd);
		return false;
	}
	if (!S_ISREG(etat.st_mode)) {
		erreur_fixer(err, 0, "« %s » n'est pas un fichier ordinaire", chemin);
		close(fd);
		return false;
	}
	char *t = malloc(capacite);
	if (t == nullptr) {
		close(fd);
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	// Un octet de plus que la limite est demandé : s'il arrive, le fichier est trop gros.
	size_t lu = 0;
	bool ok = true;
	while (lu < taille_max + 1) {
		ssize_t r = read(fd, t + lu, taille_max + 1 - lu);
		if (r < 0) {
			if (errno == EINTR) {
				continue;
			}
			erreur_fixer(err, 0, "lecture de « %s » impossible : %s", chemin, strerror(errno));
			ok = false;
			break;
		}
		if (r == 0) {
			break;
		}
		lu += (size_t)r;
	}
	close(fd);
	if (ok && lu > taille_max) {
		erreur_fixer(err, 0, "« %s » : fichier trop gros (plus de %zu octets)", chemin, taille_max);
		ok = false;
	}
	if (!ok) {
		fichier_liberer(t, lu);
		return false;
	}
	t[lu] = '\0';
	*tampon = t;
	*taille = lu;
	return true;
}

void fichier_liberer(char *tampon, size_t taille)
{
	if (tampon != nullptr) {
		OPENSSL_cleanse(tampon, taille + 1);
		free(tampon);
	}
}

[[nodiscard]] char *fichier_chemin(const char *config, const char *chemin)
{
	const char *barre = strrchr(config, '/');
	if (chemin[0] == '/' || barre == nullptr) {
		return strdup(chemin);
	}
	size_t dossier = (size_t)(barre - config) + 1;
	size_t n = strlen(chemin);
	size_t total;
	if (ckd_add(&total, dossier, n) || ckd_add(&total, total, (size_t)1)) {
		return nullptr;
	}
	char *r = malloc(total);
	if (r != nullptr) {
		memcpy(r, config, dossier);
		memcpy(r + dossier, chemin, n + 1);
	}
	return r;
}

void lignes_debut(struct lignes *l, const char *texte, size_t taille)
{
	l->p = texte;
	l->fin = texte + taille;
	l->numero = 0;
}

[[nodiscard]] bool lignes_suivante(struct lignes *l, const char **debut, size_t *longueur)
{
	if (l->p >= l->fin) {
		return false;
	}
	const char *d = l->p;
	const char *nl = memchr(d, '\n', (size_t)(l->fin - d));
	const char *f = nl != nullptr ? nl : l->fin;
	l->p = nl != nullptr ? nl + 1 : l->fin;
	if (f > d && f[-1] == '\r') {
		f--;
	}
	l->numero++;
	*debut = d;
	*longueur = (size_t)(f - d);
	return true;
}

[[gnu::format(printf, 3, 4)]] [[nodiscard]] bool avertissements_ajouter(struct avertissements *a,
									unsigned long ligne,
									const char *format, ...)
{
	char texte[ERREUR_TEXTE_MAX];
	if (a->nb >= AVERTISSEMENTS_MAX) {
		return true;
	}
	if (a->nb == AVERTISSEMENTS_MAX - 1) {
		snprintf(texte, sizeof texte, "autres avertissements omis");
	} else {
		char message[ERREUR_TEXTE_MAX - 32];
		va_list ap;
		va_start(ap, format);
		int n = vsnprintf(message, sizeof message, format, ap);
		va_end(ap);
		if (n < 0) {
			message[0] = '\0';
		}
		utf8_retirer_coupure(message);
		if (ligne > 0) {
			snprintf(texte, sizeof texte, "ligne %lu : %s", ligne, message);
		} else {
			snprintf(texte, sizeof texte, "%s", message);
		}
		utf8_retirer_coupure(texte);
	}
	if (a->textes == nullptr) {
		a->textes = calloc(AVERTISSEMENTS_MAX, sizeof *a->textes);
		if (a->textes == nullptr) {
			return false;
		}
	}
	char *copie = strdup(texte);
	if (copie == nullptr) {
		return false;
	}
	a->textes[a->nb++] = copie;
	return true;
}

void avertissements_liberer(struct avertissements *a)
{
	for (size_t k = 0; k < a->nb; k++) {
		free(a->textes[k]);
	}
	free(a->textes);
	*a = (struct avertissements){};
}
