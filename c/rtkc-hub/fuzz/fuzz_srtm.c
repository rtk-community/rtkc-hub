/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : lecteur des tuiles SRTM (src/srtm.c, propre au hub C). Entrées extérieures :
 * les noms de fichier du dossier des tuiles, le contenu des tuiles (installées par l'administrateur)
 * et la position du rover (venue de sa GGA).
 *
 * Premier octet : 0 nom de fichier ; 1 tuile virtuelle (contenu de l'entrée répété) et position ;
 * 2 vraie tuile sur disque (fichier creux de taille exacte, entrée écrite à un décalage choisi par
 * l'entrée), lue par le cache comme dans le hub.
 * Propriétés : jamais de plantage, de lecture hors de la tuile ni de fuite ; un nom accepté se relit
 * à l'identique depuis sa tuile ; une altitude rendue est finie et comprise entre le plus bas et le
 * plus haut des quatre voisins.
 */
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "srtm.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

typedef struct {
	const uint8_t *d;
	size_t n;
	uint64_t taille;
} virt;

static int lire_virt(void *arg, uint64_t off, uint8_t *buf, size_t n)
{
	const virt *v = arg;
	if (off > v->taille || n > v->taille - off)
		abort(); /* lecture hors de la tuile */
	for (size_t i = 0; i < n; i++)
		buf[i] = v->n ? v->d[(off + i) % v->n] : 0;
	return 0;
}

static double reel(const uint8_t *p)
{
	double x;
	memcpy(&x, p, sizeof x);
	return x;
}

/* Position dans la tuile la plupart du temps (deux octets de fraction), parfois brute. */
static void position(const uint8_t *p, int lat0, int lon0, double *lat, double *lon)
{
	if (p[0] & 1) {
		*lat = reel(p + 1);
		*lon = reel(p + 9);
	} else {
		*lat = lat0 + (double)(p[1] | p[2] << 8) / 65535.0;
		*lon = lon0 + (double)(p[3] | p[4] << 8) / 65535.0;
	}
}

static void encadre(const mh_srtm_voisins *v, bool mer, double h)
{
	double lo = INFINITY, hi = -INFINITY;
	for (int i = 0; i < 4; i++) {
		double x = mer && v->v[i] < 0 ? 0.0 : (double)v->v[i];
		lo = fmin(lo, x);
		hi = fmax(hi, x);
	}
	if (!isfinite(h) || h < lo - 1e-6 || h > hi + 1e-6)
		abort();
}

static char dossier[64];

/* Le dossier temporaire part avec le programme. */
static void nettoyer(void)
{
	char p[128];
	snprintf(p, sizeof p, "%s/N00E000.hgt", dossier);
	unlink(p);
	rmdir(dossier);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const uint8_t *s = data + 1;
	size_t n = size - 1;
	switch (data[0] % 3) {
	case 0: {
		int la, lo, la2, lo2;
		char nom[12];
		if (mh_srtm_nom_lire((const char *)s, n, &la, &lo)) {
			if (!mh_srtm_tuile(la + 0.5, lo + 0.5, &la2, &lo2, nom) || la2 != la || lo2 != lo || n != 11 ||
			    memcmp(nom, s, 11) != 0)
				abort();
		}
		return 0;
	}
	case 1: {
		if (n < 24)
			return 0;
		int cote = s[0] & 1 ? MH_SRTM_N1 : MH_SRTM_N3;
		int lat0 = (int)(s[1] % 180) - 90, lon0 = (int)(s[2] % 360) - 180;
		double lat, lon;
		position(s + 3, lat0, lon0, &lat, &lon);
		bool mer = s[20] & 1;
		virt v = {s + 21, n - 21, 2 * (uint64_t)cote * (uint64_t)cote};
		mh_srtm_voisins w;
		if (mh_srtm_voisins_lire(cote, lire_virt, &v, lat0, lon0, lat, lon, &w) != MH_SRTM_OK)
			return 0;
		double h;
		if (mh_srtm_bilineaire(&w, mer, &h) == MH_SRTM_OK)
			encadre(&w, mer, h);
		/* Tampon de mauvaise taille : toujours refusé. */
		if (mh_srtm_tampon(s, n, lat0, lon0, lat, lon, mer, &h) != MH_SRTM_E_ILLISIBLE)
			abort();
		return 0;
	}
	default: {
		if (n < 24)
			return 0;
		if (!dossier[0]) {
			snprintf(dossier, sizeof dossier, "/tmp/fuzz-srtm-XXXXXX");
			if (!mkdtemp(dossier) || atexit(nettoyer) != 0)
				abort();
		}
		char p[128];
		snprintf(p, sizeof p, "%s/N00E000.hgt", dossier);
		int cote = s[0] & 1 ? MH_SRTM_N1 : MH_SRTM_N3;
		off_t taille = 2 * (off_t)cote * cote;
		/* Parfois une taille fausse ou un fichier tronqué. */
		if (s[0] & 2)
			taille -= (off_t)(s[1] % 7) + 1;
		int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (fd < 0)
			abort();
		uint64_t dec = ((uint64_t)s[2] << 16 | (uint64_t)s[3] << 8 | s[4]) % (uint64_t)taille;
		size_t m = n - 21;
		if (m > (uint64_t)taille - dec)
			m = (size_t)((uint64_t)taille - dec);
		bool ok = ftruncate(fd, taille) == 0 && pwrite(fd, s + 21, m, (off_t)dec) == (ssize_t)m;
		if (close(fd) != 0 || !ok)
			abort();
		double lat, lon;
		position(s + 3, 0, 0, &lat, &lon);
		mh_srtm_cache c;
		mh_srtm_cache_init(&c, dossier);
		double h;
		int ct = 0;
		bool neg = false;
		mh_srtm_etat e = mh_srtm_sol(&c, lat, lon, s[20] & 1, 0, &h, &ct, &neg);
		if (e == MH_SRTM_OK && (!isfinite(h) || h < (double)MH_SRTM_MIN - 1e-6 || h > (double)MH_SRTM_MAX + 1e-6 || ct != cote))
			abort();
		if ((s[0] & 2) && e != MH_SRTM_E_ILLISIBLE && e != MH_SRTM_E_POSITION && e != MH_SRTM_E_ABSENTE)
			abort();
		mh_srtm_cache_vider(&c);
		return 0;
	}
	}
}
