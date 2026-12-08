/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du contrôle de bascule (propre au hub C). Voir bascule.h.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bascule.h"

#include "mh_common.h"

void mh_basc_defauts(mh_bascule *r)
{
	/* Tout à zéro d'abord, remplissage compris : deux réglages égaux le sont octet pour octet. */
	memset(r, 0, sizeof *r);
	r->actif = false;
	r->facteur_docker = 5;
	r->facteur_sauvegardes = 2;
	r->reserve_mo = 9000;
	r->seuil_disque_pct = 90;
	r->conservation_jours = MH_BASC_CONSERVATION_MAX;
	r->lignes_max_empreinte = 0;
	snprintf(r->tables_prevues, sizeof r->tables_prevues, "_sqlx_migrations");
}

static bool nom_table(const char *s, size_t n)
{
	if (n == 0 || n > MH_BASC_NOM_MAX)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		bool lettre = (c >= 'a' && c <= 'z') || c == '_';
		bool chiffre = c >= '0' && c <= '9';
		if (!(lettre || (chiffre && i > 0)))
			return false;
	}
	return true;
}

bool mh_basc_tables_valides(const char *s, size_t n)
{
	if (n == 0)
		return true;
	if (n >= MH_BASC_TABLES_MAX)
		return false;
	size_t noms = 0, debut = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && s[i] != ',')
			continue;
		if (!nom_table(s + debut, i - debut) || ++noms > MH_BASC_TABLES_N)
			return false;
		debut = i + 1;
	}
	return true;
}

const char *mh_basc_valider(const mh_bascule *r)
{
	if (r->facteur_docker < 1 || r->facteur_docker > MH_BASC_FACTEUR_MAX)
		return "facteur_docker hors de 1 à 20";
	if (r->facteur_sauvegardes < 1 || r->facteur_sauvegardes > MH_BASC_FACTEUR_MAX)
		return "facteur_sauvegardes hors de 1 à 20";
	if (r->reserve_mo < 0 || r->reserve_mo > MH_BASC_RESERVE_MAX)
		return "reserve_mo hors de 0 à 1048576";
	if (r->seuil_disque_pct < MH_BASC_SEUIL_MIN || r->seuil_disque_pct > MH_BASC_SEUIL_MAX)
		return "seuil_disque_pct hors de 50 à 99";
	if (r->conservation_jours < 1 || r->conservation_jours > MH_BASC_CONSERVATION_MAX)
		return "conservation_jours hors de 1 à 182 (6 mois au plus)";
	if (r->lignes_max_empreinte < 0 || r->lignes_max_empreinte > MH_BASC_LIGNES_MAX)
		return "lignes_max_empreinte hors bornes";
	size_t n = strnlen(r->tables_prevues, sizeof r->tables_prevues);
	if (n == sizeof r->tables_prevues || !mh_basc_tables_valides(r->tables_prevues, n))
		return "tables_prevues doit être une liste de noms de tables";
	return nullptr;
}

/* Nombre en chiffres, 12 au plus, sans signe ni zéro de tête (le script calcule avec ces
 * valeurs : un zéro de tête y serait lu en octal). */
static bool nombre(const char *s, size_t n, int64_t *out)
{
	if (n == 0 || n > 12 || (n > 1 && s[0] == '0'))
		return false;
	int64_t v = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		if (ckd_mul(&v, v, (int64_t)10) || ckd_add(&v, v, (int64_t)(s[i] - '0')))
			return false;
	}
	*out = v;
	return true;
}

static bool egal(const char *s, size_t n, const char *mot)
{
	return strlen(mot) == n && memcmp(s, mot, n) == 0;
}

int mh_basc_analyser(const char *texte, size_t n, mh_bascule *out, char *err, size_t el)
{
	mh_basc_defauts(out);
	if (n > MH_BASC_FICHIER_MAX) {
		snprintf(err, el, "réglages de plus de %d octets", MH_BASC_FICHIER_MAX);
		return -1;
	}
	if (memchr(texte, '\0', n) || memchr(texte, '\r', n)) {
		snprintf(err, el, "octet nul ou retour chariot dans les réglages");
		return -1;
	}
	static const struct {
		const char *cle;
		size_t champ;
	} NOMBRES[] = {
	    {"facteur_docker", offsetof(mh_bascule, facteur_docker)},
	    {"facteur_sauvegardes", offsetof(mh_bascule, facteur_sauvegardes)},
	    {"reserve_mo", offsetof(mh_bascule, reserve_mo)},
	    {"seuil_disque_pct", offsetof(mh_bascule, seuil_disque_pct)},
	    {"conservation_jours", offsetof(mh_bascule, conservation_jours)},
	    {"lignes_max_empreinte", offsetof(mh_bascule, lignes_max_empreinte)},
	};
	size_t debut = 0;
	while (debut < n) {
		const char *l = texte + debut;
		const char *fin = memchr(l, '\n', n - debut);
		size_t ll = fin ? (size_t)(fin - l) : n - debut;
		debut += ll + (fin ? 1 : 0);
		if (ll == 0 || l[0] == '#')
			continue;
		const char *eq = memchr(l, '=', ll);
		if (!eq) {
			snprintf(err, el, "ligne sans « = »");
			return -1;
		}
		size_t lc = (size_t)(eq - l), lv = ll - lc - 1;
		const char *v = eq + 1;
		if (egal(l, lc, "actif")) {
			if (egal(v, lv, "oui")) {
				out->actif = true;
			} else if (egal(v, lv, "non")) {
				out->actif = false;
			} else {
				snprintf(err, el, "actif doit valoir oui ou non");
				return -1;
			}
			continue;
		}
		if (egal(l, lc, "tables_prevues")) {
			if (!mh_basc_tables_valides(v, lv)) {
				snprintf(err, el, "tables_prevues doit être une liste de noms de tables");
				return -1;
			}
			/* Une clé répétée ne laisse rien de la valeur d'avant derrière le zéro final. */
			memset(out->tables_prevues, 0, sizeof out->tables_prevues);
			memcpy(out->tables_prevues, v, lv);
			continue;
		}
		bool connue = false;
		for (size_t i = 0; i < sizeof NOMBRES / sizeof NOMBRES[0]; i++) {
			if (!egal(l, lc, NOMBRES[i].cle))
				continue;
			int64_t x;
			if (!nombre(v, lv, &x)) {
				snprintf(err, el, "%s : nombre attendu", NOMBRES[i].cle);
				return -1;
			}
			memcpy((char *)out + NOMBRES[i].champ, &x, sizeof x);
			connue = true;
			break;
		}
		if (!connue) {
			snprintf(err, el, "clé inconnue");
			return -1;
		}
	}
	const char *refus = mh_basc_valider(out);
	if (refus) {
		snprintf(err, el, "%s", refus);
		return -1;
	}
	return 0;
}

int mh_basc_texte(const mh_bascule *r, mh_buf *out)
{
	mh_buf_puts(out, "# Réglages du contrôle de bascule (deploy/bascule/controle-bascule.sh).\n"
			 "# Écrit par le back-office du hub C : Serveur › Contrôle de bascule.\n");
	mh_buf_putf(out, "actif=%s\n", r->actif ? "oui" : "non");
	mh_buf_putf(out, "facteur_docker=%lld\n", (long long)r->facteur_docker);
	mh_buf_putf(out, "facteur_sauvegardes=%lld\n", (long long)r->facteur_sauvegardes);
	mh_buf_putf(out, "reserve_mo=%lld\n", (long long)r->reserve_mo);
	mh_buf_putf(out, "seuil_disque_pct=%lld\n", (long long)r->seuil_disque_pct);
	mh_buf_putf(out, "conservation_jours=%lld\n", (long long)r->conservation_jours);
	mh_buf_putf(out, "lignes_max_empreinte=%lld\n", (long long)r->lignes_max_empreinte);
	mh_buf_putf(out, "tables_prevues=%s\n", r->tables_prevues);
	return mh_buf_failed(out) ? -1 : 0;
}

static int chemin(const char *dir, const char *nom, char out[PATH_MAX], char *err, size_t el)
{
	int k = snprintf(out, PATH_MAX, "%s/%s", dir, nom);
	if (k < 0 || k >= PATH_MAX) {
		snprintf(err, el, "chemin trop long");
		return -1;
	}
	return 0;
}

int mh_basc_lire(const char *dir, mh_bascule *out, char *err, size_t el)
{
	mh_basc_defauts(out);
	char p[PATH_MAX];
	if (chemin(dir, MH_BASC_FICHIER, p, err, el) != 0)
		return -1;
	/* O_NONBLOCK : un tube nommé posé à la place du fichier ne bloque pas l'ouverture. */
	int fd = open(p, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ENOENT)
			return 0;
		snprintf(err, el, "%s illisible : %s", MH_BASC_FICHIER, strerror(errno));
		return -1;
	}
	int rc = -1;
	struct stat st;
	char texte[MH_BASC_FICHIER_MAX + 1];
	size_t n = 0;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, el, "%s : pas un fichier ordinaire", MH_BASC_FICHIER);
		goto out;
	}
	for (;;) {
		ssize_t k = read(fd, texte + n, sizeof texte - n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			snprintf(err, el, "%s illisible : %s", MH_BASC_FICHIER, strerror(errno));
			goto out;
		}
		if (k == 0)
			break;
		n += (size_t)k;
		if (n == sizeof texte) {
			snprintf(err, el, "%s dépasse %d octets", MH_BASC_FICHIER, MH_BASC_FICHIER_MAX);
			goto out;
		}
	}
	rc = mh_basc_analyser(texte, n, out, err, el);
out:
	close(fd);
	if (rc != 0)
		mh_basc_defauts(out);
	return rc;
}

static int ecrire_tout(int fd, const char *s, size_t n)
{
	while (n > 0) {
		ssize_t k = write(fd, s, n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return -1;
		s += k;
		n -= (size_t)k;
	}
	return 0;
}

int mh_basc_enregistrer(const char *dir, const mh_bascule *r, char *err, size_t el)
{
	const char *refus = mh_basc_valider(r);
	if (refus) {
		snprintf(err, el, "%s", refus);
		return -1;
	}
	char p[PATH_MAX], tmp[PATH_MAX];
	if (chemin(dir, MH_BASC_FICHIER, p, err, el) != 0 || chemin(dir, MH_BASC_FICHIER ".tmp", tmp, err, el) != 0)
		return -1;
	if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
		snprintf(err, el, "dossier impossible à créer : %s", strerror(errno));
		return -1;
	}
	mh_buf b;
	mh_buf_init(&b, MH_BASC_FICHIER_MAX);
	int rc = -1, fd = -1;
	if (mh_basc_texte(r, &b) != 0) {
		snprintf(err, el, "réglages trop longs");
		goto out;
	}
	/* Un reste d'écriture interrompue (ou un lien posé là) est retiré, jamais suivi. */
	if (unlink(tmp) != 0 && errno != ENOENT) {
		snprintf(err, el, "fichier provisoire : %s", strerror(errno));
		goto out;
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0) {
		snprintf(err, el, "fichier provisoire : %s", strerror(errno));
		goto out;
	}
	if (ecrire_tout(fd, b.data, b.len) != 0 || fsync(fd) != 0) {
		snprintf(err, el, "écriture : %s", strerror(errno));
		goto out;
	}
	if (close(fd) != 0) {
		fd = -1;
		snprintf(err, el, "écriture : %s", strerror(errno));
		goto out;
	}
	fd = -1;
	if (rename(tmp, p) != 0) {
		snprintf(err, el, "renommage : %s", strerror(errno));
		goto out;
	}
	rc = 0;
out:
	if (fd >= 0)
		close(fd);
	if (rc != 0)
		unlink(tmp);
	mh_buf_free(&b);
	return rc;
}

bool mh_basc_inscriptible(const char *dir)
{
	struct stat st;
	if (stat(dir, &st) == 0)
		return S_ISDIR(st.st_mode) && access(dir, W_OK | X_OK) == 0;
	if (errno != ENOENT)
		return false;
	char p[PATH_MAX];
	int k = snprintf(p, sizeof p, "%s", dir);
	if (k <= 0 || k >= (int)sizeof p)
		return false;
	char *s = strrchr(p, '/');
	if (!s)
		return access(".", W_OK | X_OK) == 0;
	if (s == p)
		s++;
	*s = '\0';
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode) && access(p, W_OK | X_OK) == 0;
}

static bool chiffres(const char *s, size_t n, int *v)
{
	int x = 0;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		x = x * 10 + (s[i] - '0');
	}
	*v = x;
	return true;
}

/* Même calcul que le script (lister_perimes) : jours comptés depuis une origine commune. */
static int64_t jour(int a, int m, int j)
{
	if (m <= 2) {
		a--;
		m += 12;
	}
	return (int64_t)365 * a + a / 4 - a / 100 + a / 400 + (153 * (m - 3) + 2) / 5 + j;
}

bool mh_basc_date_releve(const char *nom, int64_t *out)
{
	/* releve-AAAAMMJJTHHMMSSZ-<étiquette>.txt */
	size_t n = strlen(nom);
	if (n < 29 || n >= MH_BASC_RELEVE_NOM_MAX || memcmp(nom, "releve-", 7) != 0 || nom[15] != 'T' ||
	    nom[22] != 'Z' || nom[23] != '-' || memcmp(nom + n - 4, ".txt", 4) != 0)
		return false;
	for (size_t i = 24; i < n - 4; i++) {
		char c = nom[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
			return false;
	}
	int a, m, j, h, mi, s;
	if (!chiffres(nom + 7, 4, &a) || !chiffres(nom + 11, 2, &m) || !chiffres(nom + 13, 2, &j) ||
	    !chiffres(nom + 16, 2, &h) || !chiffres(nom + 18, 2, &mi) || !chiffres(nom + 20, 2, &s))
		return false;
	if (m < 1 || m > 12 || j < 1 || j > 31 || h > 23 || mi > 59 || s > 60)
		return false;
	/* 1970-01-01 dans le même compte de jours : 719469. */
	*out = (jour(a, m, j) - 719469) * 86400 + h * 3600 + mi * 60 + s;
	return true;
}

static int plus_recent_d_abord(const void *a, const void *b)
{
	const mh_basc_releve *x = a, *y = b;
	if (x->cree != y->cree)
		return x->cree < y->cree ? 1 : -1;
	return strcmp(x->nom, y->nom);
}

int mh_basc_releves(const char *dir, int64_t maintenant, int64_t conservation_jours, mh_basc_releve *v, size_t max,
		    size_t *n, size_t *total, size_t *perimes, char *err, size_t el)
{
	*n = *total = *perimes = 0;
	char p[PATH_MAX];
	if (chemin(dir, MH_BASC_RELEVES, p, err, el) != 0)
		return -1;
	DIR *d = opendir(p);
	if (!d) {
		if (errno == ENOENT)
			return 0;
		snprintf(err, el, "dossier des relevés illisible : %s", strerror(errno));
		return -1;
	}
	int64_t garde = conservation_jours * 86400;
	for (;;) {
		errno = 0;
		const struct dirent *e = readdir(d);
		if (!e)
			break;
		mh_basc_releve r = {0};
		if (!mh_basc_date_releve(e->d_name, &r.cree))
			continue;
		/* mh_basc_date_releve a borné la longueur du nom. */
		memcpy(r.nom, e->d_name, strlen(e->d_name) + 1);
		r.perime = maintenant - r.cree > garde;
		(*total)++;
		if (r.perime)
			(*perimes)++;
		if (max == 0)
			continue;
		/* On garde les `max` plus récents : le tableau reste trié, le plus ancien sort. */
		if (*n < max) {
			v[(*n)++] = r;
		} else if (plus_recent_d_abord(&r, &v[max - 1]) < 0) {
			v[max - 1] = r;
		} else {
			continue;
		}
		qsort(v, *n, sizeof v[0], plus_recent_d_abord);
	}
	int rc = errno ? -1 : 0;
	if (rc != 0)
		snprintf(err, el, "dossier des relevés illisible : %s", strerror(errno));
	closedir(d);
	return rc;
}
