/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Altitude du sol d'après des tuiles SRTM (.hgt) : voir srtm.h. Écrit pour le hub, sans code repris
 * d'un autre projet ; le format suit la description publique de la NASA (SRTM v3, « HGT »).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "srtm.h"

const char *mh_srtm_raison(mh_srtm_etat e)
{
	switch (e) {
	case MH_SRTM_OK:
		return "";
	case MH_SRTM_E_POSITION:
		return "position";
	case MH_SRTM_E_DOSSIER:
		return "dossier_absent";
	case MH_SRTM_E_ABSENTE:
		return "tuile_absente";
	case MH_SRTM_E_ILLISIBLE:
		return "tuile_illisible";
	case MH_SRTM_E_VIDE:
		return "point_vide";
	case MH_SRTM_E_HORS_BORNES:
		return "valeur_hors_bornes";
	}
	return "tuile_illisible";
}

static int64_t octets(int cote)
{
	return 2 * (int64_t)cote * (int64_t)cote;
}

int mh_srtm_cote(int64_t taille)
{
	if (taille == octets(MH_SRTM_N1))
		return MH_SRTM_N1;
	if (taille == octets(MH_SRTM_N3))
		return MH_SRTM_N3;
	return 0;
}

bool mh_srtm_tuile(double lat, double lon, int *lat0, int *lon0, char nom[static 12])
{
	if (!isfinite(lat) || !isfinite(lon) || lat < -90.0 || lat >= 90.0 || lon < -180.0 || lon > 180.0)
		return false;
	int la = (int)floor(lat), lo = (int)floor(lon);
	if (lo == 180)
		lo = 179;
	*lat0 = la;
	*lon0 = lo;
	int n = snprintf(nom, 12, "%c%02d%c%03d.hgt", la < 0 ? 'S' : 'N', la < 0 ? -la : la, lo < 0 ? 'W' : 'E',
			 lo < 0 ? -lo : lo);
	return n == 11;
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

bool mh_srtm_nom_lire(const char *nom, size_t n, int *lat0, int *lon0)
{
	int la, lo;
	if (n != 11 || (nom[0] != 'N' && nom[0] != 'S') || (nom[3] != 'E' && nom[3] != 'W') ||
	    memcmp(nom + 7, ".hgt", 4) != 0 || !chiffres(nom + 1, 2, &la) || !chiffres(nom + 4, 3, &lo))
		return false;
	if (nom[0] == 'N' ? la > 89 : (la < 1 || la > 90))
		return false;
	if (nom[3] == 'E' ? lo > 179 : (lo < 1 || lo > 180))
		return false;
	*lat0 = nom[0] == 'N' ? la : -la;
	*lon0 = nom[3] == 'E' ? lo : -lo;
	return true;
}

static int16_t be16(const uint8_t *p)
{
	return (int16_t)(uint16_t)((unsigned)p[0] << 8 | p[1]);
}

mh_srtm_etat mh_srtm_voisins_lire(int cote, mh_srtm_lire_fn lire, void *arg, int lat0, int lon0, double lat, double lon,
				  mh_srtm_voisins *out)
{
	if (cote != MH_SRTM_N1 && cote != MH_SRTM_N3)
		return MH_SRTM_E_ILLISIBLE;
	if (!isfinite(lat) || !isfinite(lon))
		return MH_SRTM_E_POSITION;
	double pas = (double)(cote - 1);
	double y = ((double)lat0 + 1.0 - lat) * pas, x = (lon - (double)lon0) * pas;
	if (!(y >= 0.0 && y <= pas && x >= 0.0 && x <= pas))
		return MH_SRTM_E_POSITION;
	int r = (int)floor(y), c = (int)floor(x);
	if (r > cote - 2)
		r = cote - 2;
	if (c > cote - 2)
		c = cote - 2;
	out->fy = y - (double)r;
	out->fx = x - (double)c;
	uint8_t b[4];
	for (int k = 0; k < 2; k++) {
		uint64_t off = 2 * ((uint64_t)(r + k) * (uint64_t)cote + (uint64_t)c);
		if (lire(arg, off, b, sizeof b) != 0)
			return MH_SRTM_E_ILLISIBLE;
		out->v[2 * k] = be16(b);
		out->v[2 * k + 1] = be16(b + 2);
	}
	return MH_SRTM_OK;
}

static double point(int16_t v, bool mer)
{
	return mer && v < 0 ? 0.0 : (double)v;
}

mh_srtm_etat mh_srtm_bilineaire(const mh_srtm_voisins *v, bool mer, double *h)
{
	for (int i = 0; i < 4; i++)
		if (v->v[i] == MH_SRTM_VIDE)
			return MH_SRTM_E_VIDE;
	for (int i = 0; i < 4; i++)
		if (v->v[i] < MH_SRTM_MIN || v->v[i] > MH_SRTM_MAX)
			return MH_SRTM_E_HORS_BORNES;
	if (!(v->fx >= 0.0 && v->fx <= 1.0 && v->fy >= 0.0 && v->fy <= 1.0))
		return MH_SRTM_E_POSITION;
	double n = (1.0 - v->fx) * point(v->v[0], mer) + v->fx * point(v->v[1], mer);
	double s = (1.0 - v->fx) * point(v->v[2], mer) + v->fx * point(v->v[3], mer);
	*h = (1.0 - v->fy) * n + v->fy * s;
	return MH_SRTM_OK;
}

bool mh_srtm_negatif(const mh_srtm_voisins *v)
{
	for (int i = 0; i < 4; i++)
		if (v->v[i] < 0 && v->v[i] != MH_SRTM_VIDE)
			return true;
	return false;
}

typedef struct {
	const uint8_t *t;
	size_t len;
} mh_srtm_mem;

static int lire_mem(void *arg, uint64_t off, uint8_t *buf, size_t n)
{
	const mh_srtm_mem *m = arg;
	if (off > m->len || n > m->len - off)
		return -1;
	memcpy(buf, m->t + off, n);
	return 0;
}

mh_srtm_etat mh_srtm_tampon(const uint8_t *t, size_t len, int lat0, int lon0, double lat, double lon, bool mer,
			    double *h)
{
	if (len > (size_t)INT64_MAX)
		return MH_SRTM_E_ILLISIBLE;
	int cote = mh_srtm_cote((int64_t)len);
	if (!cote)
		return MH_SRTM_E_ILLISIBLE;
	mh_srtm_mem m = {t, len};
	mh_srtm_voisins v;
	mh_srtm_etat e = mh_srtm_voisins_lire(cote, lire_mem, &m, lat0, lon0, lat, lon, &v);
	return e == MH_SRTM_OK ? mh_srtm_bilineaire(&v, mer, h) : e;
}

/* ------------------------------------------------------------------ tuiles sur disque */

typedef struct {
	int fd;
	int64_t taille;
} mh_srtm_fichier;

/* pread() bornée : toute lecture courte (tuile tronquée depuis son ouverture) est une erreur. */
static int lire_fd(void *arg, uint64_t off, uint8_t *buf, size_t n)
{
	const mh_srtm_fichier *f = arg;
	if (off > (uint64_t)f->taille || n > (uint64_t)f->taille - off)
		return -1;
	size_t fait = 0;
	while (fait < n) {
		ssize_t k = pread(f->fd, buf + fait, n - fait, (off_t)(off + fait));
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return -1;
		fait += (size_t)k;
	}
	return 0;
}

static void fermer(mh_srtm_entree *e)
{
	if (e->pris && e->fd >= 0)
		close(e->fd);
	e->fd = -1;
	e->pris = false;
}

void mh_srtm_cache_init(mh_srtm_cache *c, const char *dossier)
{
	memset(c, 0, sizeof *c);
	for (int i = 0; i < MH_SRTM_CACHE; i++)
		c->e[i].fd = -1;
	size_t n = dossier ? strlen(dossier) : 0;
	if (n == 0 || dossier[0] != '/' || n >= MH_SRTM_DOSSIER_MAX - 13)
		return;
	memcpy(c->dossier, dossier, n + 1);
	c->a_dossier = true;
}

void mh_srtm_cache_vider(mh_srtm_cache *c)
{
	for (int i = 0; i < MH_SRTM_CACHE; i++)
		fermer(&c->e[i]);
}

/* Ouvre la tuile : O_NONBLOCK (un tube nommé comme une tuile ne bloque pas), fichier ordinaire de
 * taille exacte seulement. */
static void ouvrir(mh_srtm_cache *c, mh_srtm_entree *e, const char *nom, int lat0, int lon0, int64_t t)
{
	char chemin[MH_SRTM_DOSSIER_MAX + 16];
	*e = (mh_srtm_entree){.lat0 = lat0, .lon0 = lon0, .fd = -1, .etat = MH_SRTM_E_ILLISIBLE,
			      .ouverte_s = t, .servie_s = t, .pris = true};
	c->ouvertures++;
	int n = snprintf(chemin, sizeof chemin, "%s/%s", c->dossier, nom);
	if (n < 0 || (size_t)n >= sizeof chemin)
		return;
	int fd = open(chemin, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
	if (fd < 0) {
		e->etat = errno == ENOENT || errno == ENOTDIR ? MH_SRTM_E_ABSENTE : MH_SRTM_E_ILLISIBLE;
		return;
	}
	struct stat st;
	int cote = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? mh_srtm_cote((int64_t)st.st_size) : 0;
	if (!cote) {
		close(fd);
		return;
	}
	e->fd = fd;
	e->cote = cote;
	e->etat = MH_SRTM_OK;
}

mh_srtm_etat mh_srtm_sol(mh_srtm_cache *c, double lat, double lon, bool mer, int64_t maintenant_s, double *h,
			 int *cote, bool *negatif)
{
	if (!c->a_dossier)
		return MH_SRTM_E_DOSSIER;
	int lat0, lon0;
	char nom[12];
	if (!mh_srtm_tuile(lat, lon, &lat0, &lon0, nom))
		return MH_SRTM_E_POSITION;
	mh_srtm_entree *e = nullptr;
	for (int i = 0; i < MH_SRTM_CACHE && !e; i++)
		if (c->e[i].pris && c->e[i].lat0 == lat0 && c->e[i].lon0 == lon0)
			e = &c->e[i];
	if (e) {
		int64_t age = maintenant_s - e->ouverte_s;
		int64_t vie = e->fd >= 0 ? MH_SRTM_CACHE_S : MH_SRTM_ABSENT_S;
		if (age < 0 || age >= vie) {
			fermer(e);
			ouvrir(c, e, nom, lat0, lon0, maintenant_s);
		}
	} else {
		/* Place libre, sinon la moins récemment servie. */
		for (int i = 0; i < MH_SRTM_CACHE && !e; i++)
			if (!c->e[i].pris)
				e = &c->e[i];
		if (!e) {
			int k = 0;
			for (int j = 1; j < MH_SRTM_CACHE; j++)
				if (c->e[j].servie_s < c->e[k].servie_s)
					k = j;
			e = &c->e[k];
		}
		fermer(e);
		ouvrir(c, e, nom, lat0, lon0, maintenant_s);
	}
	e->servie_s = maintenant_s;
	if (e->etat != MH_SRTM_OK)
		return e->etat;
	mh_srtm_fichier f = {e->fd, octets(e->cote)};
	mh_srtm_voisins v;
	mh_srtm_etat r = mh_srtm_voisins_lire(e->cote, lire_fd, &f, lat0, lon0, lat, lon, &v);
	if (r == MH_SRTM_E_ILLISIBLE) {
		/* Tuile tronquée ou disque en erreur : fermée, recherchée de nouveau plus tard. */
		close(e->fd);
		e->fd = -1;
		e->etat = MH_SRTM_E_ILLISIBLE;
		e->ouverte_s = maintenant_s;
		return r;
	}
	if (r != MH_SRTM_OK)
		return r;
	if (cote)
		*cote = e->cote;
	if (negatif)
		*negatif = mh_srtm_negatif(&v);
	return mh_srtm_bilineaire(&v, mer, h);
}

long mh_srtm_compter(const char *dossier)
{
	if (!dossier || dossier[0] != '/')
		return -1;
	int dfd = open(dossier, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dfd < 0)
		return -1;
	DIR *d = fdopendir(dfd);
	if (!d) {
		close(dfd);
		return -1;
	}
	long n = 0, vus = 0;
	const struct dirent *de;
	while (vus < MH_SRTM_COMPTE_MAX && (de = readdir(d)) != nullptr) {
		vus++;
		int la, lo;
		struct stat st;
		if (mh_srtm_nom_lire(de->d_name, strlen(de->d_name), &la, &lo) && fstatat(dfd, de->d_name, &st, 0) == 0 &&
		    S_ISREG(st.st_mode) && mh_srtm_cote((int64_t)st.st_size))
			n++;
	}
	closedir(d);
	return n;
}
