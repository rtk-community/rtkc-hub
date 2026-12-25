/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture de grilles régulières : voir raster.h. Écrit pour le hub, d'après les descriptions
 * publiques des formats (TIFF 6.0 et notes techniques d'Adobe pour DEFLATE et le prédicteur des
 * réels, norme GeoTIFF 1.1 de l'OGC, format GTX de la NOAA, format ASCII Grid d'ESRI).
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "raster.h"

const char *mh_rst_etat_str(mh_rst_etat e)
{
	switch (e) {
	case MH_RST_OK:
		return "";
	case MH_RST_E_ABSENT:
		return "absent";
	case MH_RST_E_ILLISIBLE:
		return "illisible";
	case MH_RST_E_FORMAT:
		return "format";
	case MH_RST_E_MEMOIRE:
		return "memoire";
	case MH_RST_E_HORS:
		return "hors";
	case MH_RST_E_VIDE:
		return "vide";
	}
	return "format";
}

/* ------------------------------------------------------------------ source des octets */

typedef struct {
	int fd;              /* -1 : tampon */
	const uint8_t *mem;
	uint64_t taille;
} mh_rst_src;

static bool lire(const mh_rst_src *s, uint64_t off, void *buf, size_t n)
{
	if (off > s->taille || n > s->taille - off)
		return false;
	if (s->fd < 0) {
		if (n)
			memcpy(buf, s->mem + off, n);
		return true;
	}
	size_t fait = 0;
	while (fait < n) {
		ssize_t k = pread(s->fd, (uint8_t *)buf + fait, n - fait, (off_t)(off + fait));
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return false;
		fait += (size_t)k;
	}
	return true;
}

/* ------------------------------------------------------------------ grille */

typedef struct {
	int64_t num;     /* morceau décompressé, -1 : place libre */
	uint8_t *octets; /* valeurs en ordre de la machine */
	size_t n;
	uint64_t servi;
} mh_rst_morceau;

struct mh_rst {
	mh_rst_geo geo;
	mh_rst_src src;
	/* GeoTIFF */
	bool gros;          /* fichier gros-boutiste */
	int octets_val;     /* 2, 4 ou 8 */
	int sorte;          /* 1 entier non signé, 2 entier signé, 3 réel */
	int compression, predicteur;
	bool tuiles;
	int64_t mw, mh;     /* largeur, hauteur d'un morceau (bandes : colonnes, lignes par bande) */
	int64_t parx;       /* morceaux par rangée */
	int64_t nmorceaux;
	uint64_t *offs, *tailles;
	mh_rst_morceau m[MH_RST_MORCEAUX];
	uint64_t horloge, decompressions;
	/* ASC */
	float *valeurs;
};

const mh_rst_geo *mh_rst_geo_de(const mh_rst *r)
{
	return &r->geo;
}

/* Géoréférence plausible : pas de 1e-9 à 1e7 (degrés ou mètres), coin à moins de 1e8 ; au-delà, le
 * calcul des positions perdrait toute précision. */
static bool geo_ok(double x0, double y0, double dx, double dy)
{
	return isfinite(x0) && isfinite(y0) && fabs(x0) <= 1e8 && fabs(y0) <= 1e8 && dx >= 1e-9 && dx <= 1e7 &&
	       dy >= 1e-9 && dy <= 1e7;
}

uint64_t mh_rst_decompressions(const mh_rst *r)
{
	return r->decompressions;
}

void mh_rst_fermer(mh_rst *r)
{
	if (!r)
		return;
	if (r->src.fd >= 0)
		close(r->src.fd);
	free(r->offs);
	free(r->tailles);
	for (int i = 0; i < MH_RST_MORCEAUX; i++)
		free(r->m[i].octets);
	free(r->valeurs);
	free(r);
}

static bool machine_gros(void)
{
	const uint16_t x = 1;
	uint8_t b[2];
	memcpy(b, &x, 2);
	return b[0] == 0;
}

static uint16_t u16(const uint8_t *p, bool gros)
{
	return gros ? (uint16_t)((unsigned)p[0] << 8 | p[1]) : (uint16_t)((unsigned)p[1] << 8 | p[0]);
}

static uint32_t u32(const uint8_t *p, bool gros)
{
	return gros ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
		    : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

static uint64_t u64(const uint8_t *p, bool gros)
{
	uint64_t a = u32(p, gros), b = u32(p + 4, gros);
	return gros ? a << 32 | b : b << 32 | a;
}

static double f64(const uint8_t *p, bool gros)
{
	uint64_t x = u64(p, gros);
	double d;
	memcpy(&d, &x, 8);
	return d;
}

/* ------------------------------------------------------------------ étiquettes TIFF */

typedef struct {
	uint16_t tag, type;
	uint32_t n;
	uint8_t val[4]; /* valeur en place ou décalage */
} mh_rst_entree;

static int taille_type(uint16_t type)
{
	switch (type) {
	case 1: /* BYTE */
	case 2: /* ASCII */
	case 6: /* SBYTE */
	case 7: /* UNDEFINED */
		return 1;
	case 3: /* SHORT */
	case 8: /* SSHORT */
		return 2;
	case 4:  /* LONG */
	case 9:  /* SLONG */
	case 11: /* FLOAT */
		return 4;
	case 5:  /* RATIONAL */
	case 10: /* SRATIONAL */
	case 12: /* DOUBLE */
		return 8;
	}
	return 0;
}

/* Octets de l'entrée (au plus `max`) dans *buf (à libérer) ; faux si illisible. */
static bool octets_entree(const mh_rst *r, const mh_rst_entree *e, size_t max, uint8_t **buf, size_t *n)
{
	int t = taille_type(e->type);
	uint64_t tot;
	if (!t || ckd_mul(&tot, (uint64_t)e->n, (uint64_t)t) || tot > max || tot == 0)
		return false;
	uint8_t *b = malloc((size_t)tot + 1);
	if (!b)
		return false;
	if (tot <= 4)
		memcpy(b, e->val, (size_t)tot);
	else if (!lire(&r->src, u32(e->val, r->gros), b, (size_t)tot)) {
		free(b);
		return false;
	}
	b[tot] = 0;
	*buf = b;
	*n = (size_t)tot;
	return true;
}

/* Entiers non signés (BYTE, SHORT, LONG) de l'entrée : tableau alloué de e->n valeurs. */
static bool entiers(const mh_rst *r, const mh_rst_entree *e, size_t max_n, uint64_t **out)
{
	if (e->type != 1 && e->type != 3 && e->type != 4)
		return false;
	if (e->n == 0 || e->n > max_n)
		return false;
	uint8_t *b;
	size_t n;
	if (!octets_entree(r, e, max_n * 4, &b, &n))
		return false;
	uint64_t *v = malloc(sizeof *v * e->n);
	if (!v) {
		free(b);
		return false;
	}
	int t = taille_type(e->type);
	for (uint32_t i = 0; i < e->n; i++) {
		const uint8_t *p = b + (size_t)i * (size_t)t;
		v[i] = t == 1 ? p[0] : t == 2 ? u16(p, r->gros) : u32(p, r->gros);
	}
	free(b);
	*out = v;
	return true;
}

static bool entier1(const mh_rst *r, const mh_rst_entree *e, uint64_t *x)
{
	uint64_t *v;
	if (e->n != 1 || !entiers(r, e, 1, &v))
		return false;
	*x = v[0];
	free(v);
	return true;
}

static bool reels(const mh_rst *r, const mh_rst_entree *e, size_t min_n, size_t max_n, double *out)
{
	if (e->type != 12 || e->n < min_n || e->n > max_n)
		return false;
	uint8_t *b;
	size_t n;
	if (!octets_entree(r, e, max_n * 8, &b, &n))
		return false;
	for (uint32_t i = 0; i < e->n; i++)
		out[i] = f64(b + 8 * (size_t)i, r->gros);
	free(b);
	return true;
}

/* Texte ASCII de l'entrée (terminé par NUL), à libérer. */
static char *texte(const mh_rst *r, const mh_rst_entree *e)
{
	uint8_t *b;
	size_t n;
	if (e->type != 2 || !octets_entree(r, e, MH_RST_TEXTE_MAX, &b, &n))
		return nullptr;
	return (char *)b;
}

/* Réel qui suit name="<nom>" dans le GDAL_METADATA (élément de l'échantillon 0). */
static bool meta_reel(const char *meta, const char *nom, double *x)
{
	char motif[64];
	snprintf(motif, sizeof motif, "name=\"%s\"", nom);
	const char *p = strstr(meta, motif);
	if (!p)
		return false;
	p = strchr(p, '>');
	if (!p)
		return false;
	char *fin;
	errno = 0;
	double v = strtod(p + 1, &fin);
	if (fin == p + 1 || errno || !isfinite(v) || *fin != '<')
		return false;
	*x = v;
	return true;
}

static mh_rst_etat ouvrir_tiff(mh_rst *r)
{
	uint8_t h[8];
	if (!lire(&r->src, 0, h, 8))
		return MH_RST_E_FORMAT;
	r->gros = h[0] == 'M';
	if (u16(h + 2, r->gros) != 42) /* 43 : BigTIFF, non pris en charge */
		return MH_RST_E_FORMAT;
	uint32_t ifd = u32(h + 4, r->gros);
	uint8_t c[2];
	if (ifd < 8 || !lire(&r->src, ifd, c, 2))
		return MH_RST_E_FORMAT;
	uint16_t n = u16(c, r->gros);
	if (n == 0 || n > MH_RST_IFD_MAX)
		return MH_RST_E_FORMAT;
	uint8_t *tab = malloc((size_t)n * 12);
	if (!tab)
		return MH_RST_E_MEMOIRE;
	if (!lire(&r->src, (uint64_t)ifd + 2, tab, (size_t)n * 12)) {
		free(tab);
		return MH_RST_E_FORMAT;
	}
	uint64_t largeur = 0, hauteur = 0, bits = 0, comp = 1, spp = 1, planar = 1, pred = 1, sorte = 1;
	uint64_t rps = 0, tw = 0, th = 0, rtype = 1;
	bool a_l = false, a_h = false, a_bits = false, a_echelle = false, a_attache = false;
	const mh_rst_entree *e_offs = nullptr, *e_tailles = nullptr;
	double echelle[3] = {0}, attache[6] = {0};
	mh_rst_entree ent[MH_RST_IFD_MAX];
	mh_rst_etat res = MH_RST_E_FORMAT;
	char *meta = nullptr, *vide = nullptr;
	for (uint16_t i = 0; i < n; i++) {
		const uint8_t *p = tab + 12 * (size_t)i;
		mh_rst_entree *e = &ent[i];
		e->tag = u16(p, r->gros);
		e->type = u16(p + 2, r->gros);
		e->n = u32(p + 4, r->gros);
		memcpy(e->val, p + 8, 4);
	}
	free(tab);
	for (uint16_t i = 0; i < n; i++) {
		const mh_rst_entree *e = &ent[i];
		bool ok = true;
		switch (e->tag) {
		case 256:
			ok = a_l = entier1(r, e, &largeur);
			break;
		case 257:
			ok = a_h = entier1(r, e, &hauteur);
			break;
		case 258: {
			uint64_t *v;
			ok = e->n >= 1 && e->n <= 16 && entiers(r, e, 16, &v);
			if (ok) {
				bits = v[0];
				for (uint32_t k = 1; k < e->n; k++)
					ok = ok && v[k] == bits;
				free(v);
				a_bits = true;
			}
			break;
		}
		case 259:
			ok = entier1(r, e, &comp);
			break;
		case 277:
			ok = entier1(r, e, &spp);
			break;
		case 278:
			ok = entier1(r, e, &rps);
			break;
		case 284:
			ok = entier1(r, e, &planar);
			break;
		case 317:
			ok = entier1(r, e, &pred);
			break;
		case 322:
			ok = entier1(r, e, &tw);
			break;
		case 323:
			ok = entier1(r, e, &th);
			break;
		case 339: {
			uint64_t *v;
			ok = e->n >= 1 && e->n <= 16 && entiers(r, e, 16, &v);
			if (ok) {
				sorte = v[0];
				free(v);
			}
			break;
		}
		case 273: /* StripOffsets */
		case 324: /* TileOffsets */
			e_offs = e;
			break;
		case 279: /* StripByteCounts */
		case 325: /* TileByteCounts */
			e_tailles = e;
			break;
		case 33550:
			ok = a_echelle = reels(r, e, 2, 3, echelle);
			break;
		case 33922: {
			/* Premier point d'attache seulement ; plusieurs points : grille déformée, refusée. */
			ok = e->n == 6 && reels(r, e, 6, 6, attache);
			a_attache = ok;
			break;
		}
		case 34264: /* ModelTransformation : rotation possible, non prise en charge */
			ok = false;
			break;
		case 34735: {
			uint64_t *v;
			ok = e->n >= 4 && e->n <= 4 * 64 && entiers(r, e, 4 * 64, &v);
			if (ok) {
				uint64_t nk = v[3];
				for (uint64_t k = 0; k < nk && 4 + 4 * k + 3 < e->n; k++)
					if (v[4 + 4 * k] == 1025 && v[4 + 4 * k + 1] == 0 && v[4 + 4 * k + 2] == 1)
						rtype = v[4 + 4 * k + 3];
				free(v);
			}
			break;
		}
		case 42112:
			free(meta);
			meta = texte(r, e);
			ok = meta != nullptr;
			break;
		case 42113:
			free(vide);
			vide = texte(r, e);
			ok = vide != nullptr;
			break;
		default:
			break;
		}
		if (!ok)
			goto fin;
	}
	if (!a_l || !a_h || !a_bits || !a_echelle || !a_attache || !e_offs || !e_tailles)
		goto fin;
	if (largeur == 0 || hauteur == 0 || largeur > MH_RST_DIM_MAX || hauteur > MH_RST_DIM_MAX || spp != 1 ||
	    (planar != 1 && planar != 2) || (rtype != 1 && rtype != 2))
		goto fin;
	if (!((sorte == 3 && (bits == 32 || bits == 64)) || ((sorte == 1 || sorte == 2) && (bits == 16 || bits == 32))))
		goto fin;
	if (comp != 1 && comp != 5 && comp != 8 && comp != 32946)
		goto fin;
	if (pred != 1 && !(pred == 2 && sorte != 3) && !(pred == 3 && sorte == 3))
		goto fin;
	r->octets_val = (int)(bits / 8);
	r->sorte = (int)sorte;
	r->compression = (int)comp;
	r->predicteur = (int)pred;
	r->tuiles = tw || th;
	if (r->tuiles) {
		if (tw == 0 || th == 0 || tw > MH_RST_DIM_MAX || th > MH_RST_DIM_MAX)
			goto fin;
		r->mw = (int64_t)tw;
		r->mh = (int64_t)th;
	} else {
		if (rps == 0 || rps > hauteur)
			rps = hauteur;
		r->mw = (int64_t)largeur;
		r->mh = (int64_t)rps;
	}
	{
		int64_t oct;
		if (ckd_mul(&oct, r->mw, r->mh) || ckd_mul(&oct, oct, (int64_t)r->octets_val) || oct > MH_RST_MORCEAU_MAX)
			goto fin;
	}
	r->parx = ((int64_t)largeur + r->mw - 1) / r->mw;
	int64_t pary = ((int64_t)hauteur + r->mh - 1) / r->mh;
	if (ckd_mul(&r->nmorceaux, r->parx, pary) || r->nmorceaux > MH_RST_MORCEAUX_MAX)
		goto fin;
	if (e_offs->n != (uint64_t)r->nmorceaux || e_tailles->n != (uint64_t)r->nmorceaux)
		goto fin;
	if (!entiers(r, e_offs, (size_t)r->nmorceaux, &r->offs) || !entiers(r, e_tailles, (size_t)r->nmorceaux, &r->tailles))
		goto fin;
	double sx = echelle[0], sy = echelle[1];
	if (!geo_ok(0.0, 0.0, sx, sy))
		goto fin;
	for (int k = 0; k < 6; k++)
		if (!isfinite(attache[k]))
			goto fin;
	r->geo.format = MH_RST_GTIFF;
	r->geo.lignes = (int64_t)hauteur;
	r->geo.colonnes = (int64_t)largeur;
	r->geo.dx = sx;
	r->geo.dy = sy;
	r->geo.point = rtype == 2;
	/* Centre du pixel (0, 0) : le point d'attache (i, j) → (x, y) désigne un coin en
	 * pixel-is-area, un centre en pixel-is-point. */
	double demi = r->geo.point ? 0.0 : 0.5;
	r->geo.x0 = attache[3] + (demi - attache[0]) * sx;
	r->geo.y0 = attache[4] - (demi - attache[1]) * sy;
	if (!geo_ok(r->geo.x0, r->geo.y0, sx, sy))
		goto fin;
	r->geo.echelle = 1.0;
	r->geo.decalage = 0.0;
	if (meta) {
		double x;
		if (strstr(meta, "name=\"SCALE\"")) {
			if (!meta_reel(meta, "SCALE", &x))
				goto fin;
			r->geo.echelle = x;
		}
		if (strstr(meta, "name=\"OFFSET\"")) {
			if (!meta_reel(meta, "OFFSET", &x))
				goto fin;
			r->geo.decalage = x;
		}
		if (!(r->geo.echelle != 0.0))
			goto fin;
	}
	if (vide) {
		char *f;
		errno = 0;
		double x = strtod(vide, &f);
		while (*f == ' ')
			f++;
		if (f == vide || errno || *f)
			goto fin;
		/* « nan » : toute valeur non finie est déjà absente. */
		r->geo.a_vide = isfinite(x);
		r->geo.vide = x;
	}
	if (!isfinite(r->geo.x0) || !isfinite(r->geo.y0))
		goto fin;
	res = MH_RST_OK;
fin:
	free(meta);
	free(vide);
	return res;
}

/* ------------------------------------------------------------------ GTX */

static mh_rst_etat ouvrir_gtx(mh_rst *r)
{
	uint8_t h[40];
	if (!lire(&r->src, 0, h, 40))
		return MH_RST_E_FORMAT;
	double lat0 = f64(h, true), lon0 = f64(h + 8, true), dlat = f64(h + 16, true), dlon = f64(h + 24, true);
	int32_t lignes = (int32_t)u32(h + 32, true), colonnes = (int32_t)u32(h + 36, true);
	if (!geo_ok(lon0, lat0, dlon, dlat) || lignes < 1 || colonnes < 1 || lignes > MH_RST_DIM_MAX || colonnes > MH_RST_DIM_MAX)
		return MH_RST_E_FORMAT;
	uint64_t attendu = 40 + 4 * (uint64_t)lignes * (uint64_t)colonnes;
	if (r->src.taille != attendu)
		return MH_RST_E_FORMAT;
	r->geo = (mh_rst_geo){.format = MH_RST_GTX, .lignes = lignes, .colonnes = colonnes, .x0 = lon0, .dx = dlon,
			      .dy = dlat, .y0 = lat0 + (double)(lignes - 1) * dlat, .point = true, .a_vide = true,
			      .vide = -88.8888, .echelle = 1.0, .decalage = 0.0};
	if (!isfinite(r->geo.y0))
		return MH_RST_E_FORMAT;
	return MH_RST_OK;
}

/* ------------------------------------------------------------------ ASCII Grid */

static bool mot_egal(const char *a, size_t n, const char *b)
{
	if (strlen(b) != n)
		return false;
	for (size_t i = 0; i < n; i++) {
		char x = a[i];
		if (x >= 'A' && x <= 'Z')
			x = (char)(x - 'A' + 'a');
		if (x != b[i])
			return false;
	}
	return true;
}

static const char *blancs(const char *p)
{
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
		p++;
	return p;
}

/* En-tête d'un .asc (`s` terminé par NUL) : géoréférence dans *g, *fin après l'en-tête. */
static mh_rst_etat entete_asc(const char *s, mh_rst_geo *g, const char **fin)
{
	double v[7];
	bool a[7] = {0};
	enum { NC, NR, XC, YC, CS, ND, NK };
	bool xcentre = false, ycentre = false;
	const char *p = s;
	for (int k = 0; k < 7; k++) {
		p = blancs(p);
		const char *m = p;
		while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_')
			p++;
		size_t lm = (size_t)(p - m);
		if (lm == 0)
			break;
		int i;
		if (mot_egal(m, lm, "ncols"))
			i = NC;
		else if (mot_egal(m, lm, "nrows"))
			i = NR;
		else if (mot_egal(m, lm, "xllcorner") || mot_egal(m, lm, "xllcenter")) {
			i = XC;
			xcentre = mot_egal(m, lm, "xllcenter");
		} else if (mot_egal(m, lm, "yllcorner") || mot_egal(m, lm, "yllcenter")) {
			i = YC;
			ycentre = mot_egal(m, lm, "yllcenter");
		} else if (mot_egal(m, lm, "cellsize"))
			i = CS;
		else if (mot_egal(m, lm, "nodata_value"))
			i = ND;
		else
			return MH_RST_E_FORMAT;
		if (a[i] || (*p != ' ' && *p != '\t'))
			return MH_RST_E_FORMAT;
		char *f;
		errno = 0;
		v[i] = strtod(p, &f);
		if (f == p || errno || !isfinite(v[i]))
			return MH_RST_E_FORMAT;
		a[i] = true;
		p = f;
	}
	if (!a[NC] || !a[NR] || !a[XC] || !a[YC] || !a[CS] || xcentre != ycentre)
		return MH_RST_E_FORMAT;
	if (v[NC] < 1 || v[NR] < 1 || v[NC] > (double)MH_RST_DIM_MAX || v[NR] > (double)MH_RST_DIM_MAX || v[NC] != floor(v[NC]) ||
	    v[NR] != floor(v[NR]) || !geo_ok(v[XC], v[YC], v[CS], v[CS]))
		return MH_RST_E_FORMAT;
	int64_t nc = (int64_t)v[NC], nr = (int64_t)v[NR];
	double cs = v[CS], demi = xcentre ? 0.0 : cs / 2.0;
	*g = (mh_rst_geo){.format = MH_RST_ASC, .lignes = nr, .colonnes = nc, .dx = cs, .dy = cs,
			  .x0 = v[XC] + demi, .y0 = v[YC] + demi + (double)(nr - 1) * cs, .point = xcentre,
			  .a_vide = a[ND], .vide = a[ND] ? (double)(float)v[ND] : 0.0, .echelle = 1.0};
	if (!isfinite(g->x0) || !isfinite(g->y0))
		return MH_RST_E_FORMAT;
	*fin = p;
	return MH_RST_OK;
}

mh_rst_etat mh_rst_asc_entete(const char *s, size_t n, mh_rst_geo *g)
{
	/* Copie terminée par NUL (au plus 4 Kio : l'en-tête tient bien en deçà). */
	char b[4096];
	size_t k = n < sizeof b - 1 ? n : sizeof b - 1;
	memcpy(b, s, k);
	b[k] = '\0';
	if (memchr(b, '\0', k))
		return MH_RST_E_FORMAT;
	const char *fin;
	return entete_asc(b, g, &fin);
}

/* `s` terminé par NUL. */
static mh_rst_etat lire_asc(mh_rst *r, const char *s)
{
	mh_rst_geo g;
	const char *p;
	mh_rst_etat e = entete_asc(s, &g, &p);
	if (e != MH_RST_OK)
		return e;
	int64_t nc = g.colonnes, nr = g.lignes, tot;
	if (ckd_mul(&tot, nc, nr) || tot > MH_RST_ASC_POINTS_MAX)
		return MH_RST_E_FORMAT;
	float *val = malloc(sizeof *val * (size_t)tot);
	if (!val)
		return MH_RST_E_MEMOIRE;
	for (int64_t i = 0; i < tot; i++) {
		p = blancs(p);
		char *f;
		errno = 0;
		double x = strtod(p, &f);
		/* Pas de « inf », « nan », ni de nombre hexadécimal : chiffres, signe, point, exposant. */
		bool ok = f != p && !errno && isfinite(x);
		for (const char *q = p; ok && q < f; q++)
			ok = (*q >= '0' && *q <= '9') || *q == '-' || *q == '+' || *q == '.' || *q == 'e' || *q == 'E';
		if (!ok || fabs(x) > 1e30) {
			free(val);
			return MH_RST_E_FORMAT;
		}
		val[i] = (float)x;
		p = f;
	}
	if (*blancs(p) != '\0') {
		free(val);
		return MH_RST_E_FORMAT;
	}
	r->valeurs = val;
	r->geo = g;
	return MH_RST_OK;
}

static mh_rst_etat ouvrir_asc(mh_rst *r)
{
	if (r->src.taille > MH_RST_ASC_MAX)
		return MH_RST_E_FORMAT;
	char *s = malloc((size_t)r->src.taille + 1);
	if (!s)
		return MH_RST_E_MEMOIRE;
	if (!lire(&r->src, 0, s, (size_t)r->src.taille)) {
		free(s);
		return MH_RST_E_ILLISIBLE;
	}
	s[r->src.taille] = '\0';
	mh_rst_etat e = memchr(s, '\0', (size_t)r->src.taille) ? MH_RST_E_FORMAT : lire_asc(r, s);
	free(s);
	return e;
}

/* ------------------------------------------------------------------ ouverture */

static mh_rst *nouveau(void)
{
	mh_rst *r = calloc(1, sizeof *r);
	if (!r)
		return nullptr;
	r->src.fd = -1;
	for (int i = 0; i < MH_RST_MORCEAUX; i++)
		r->m[i].num = -1;
	return r;
}

static mh_rst_etat reconnaitre(mh_rst *r, bool asc)
{
	if (asc)
		return ouvrir_asc(r);
	uint8_t h[4];
	if (!lire(&r->src, 0, h, 4))
		return MH_RST_E_FORMAT;
	if ((h[0] == 'I' && h[1] == 'I') || (h[0] == 'M' && h[1] == 'M'))
		return ouvrir_tiff(r);
	return ouvrir_gtx(r);
}

static bool finit_par(const char *s, const char *suf)
{
	size_t a = strlen(s), b = strlen(suf);
	return a >= b && mot_egal(s + a - b, b, suf);
}

mh_rst_etat mh_rst_ouvrir(const char *chemin, mh_rst **out)
{
	*out = nullptr;
	int fd = open(chemin, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
	if (fd < 0)
		return errno == ENOENT || errno == ENOTDIR ? MH_RST_E_ABSENT : MH_RST_E_ILLISIBLE;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
		close(fd);
		return MH_RST_E_ILLISIBLE;
	}
	mh_rst *r = nouveau();
	if (!r) {
		close(fd);
		return MH_RST_E_MEMOIRE;
	}
	r->src.fd = fd;
	r->src.taille = (uint64_t)st.st_size;
	mh_rst_etat e = reconnaitre(r, finit_par(chemin, ".asc"));
	if (e == MH_RST_OK && r->geo.format == MH_RST_ASC) {
		close(r->src.fd); /* tout est en mémoire */
		r->src.fd = -1;
		r->src.mem = nullptr;
		r->src.taille = 0;
	}
	if (e != MH_RST_OK) {
		mh_rst_fermer(r);
		return e;
	}
	*out = r;
	return MH_RST_OK;
}

mh_rst_etat mh_rst_tampon(const uint8_t *b, size_t n, bool asc, mh_rst **out)
{
	*out = nullptr;
	mh_rst *r = nouveau();
	if (!r)
		return MH_RST_E_MEMOIRE;
	r->src.mem = b;
	r->src.taille = n;
	mh_rst_etat e = reconnaitre(r, asc);
	if (e != MH_RST_OK) {
		mh_rst_fermer(r);
		return e;
	}
	*out = r;
	return MH_RST_OK;
}

/* ------------------------------------------------------------------ LZW (TIFF) */

bool mh_rst_lzw(const uint8_t *in, size_t nin, uint8_t *out, size_t n)
{
	enum { CLEAR = 256, FIN = 257, PREMIER = 258, MAXC = 4096 };
	static_assert(MAXC == 4096);
	uint16_t *pref = malloc(sizeof *pref * MAXC);
	uint8_t *suff = malloc(MAXC), *prem = malloc(MAXC);
	uint16_t *lon = malloc(sizeof *lon * MAXC);
	bool ok = false;
	if (!pref || !suff || !prem || !lon)
		goto fin;
	for (unsigned i = 0; i < 256; i++) {
		pref[i] = 0;
		suff[i] = (uint8_t)i;
		prem[i] = (uint8_t)i;
		lon[i] = 1;
	}
	size_t pos = 0, bit = 0;
	unsigned largeur = 9, suivant = PREMIER;
	int prec = -1;
	for (;;) {
		if (bit + largeur > nin * 8)
			break; /* fin des données sans code de fin */
		unsigned code = 0;
		for (unsigned k = 0; k < largeur; k++, bit++)
			code = code << 1 | (((unsigned)in[bit / 8] >> (7u - (unsigned)(bit % 8))) & 1u);
		if (code == CLEAR) {
			largeur = 9;
			suivant = PREMIER;
			prec = -1;
			continue;
		}
		if (code == FIN)
			break;
		unsigned ecrit;
		if (prec < 0) {
			if (code >= 256)
				goto fin;
			if (pos >= n)
				goto fin;
			out[pos++] = (uint8_t)code;
			prec = (int)code;
			continue;
		}
		if (code > suivant || suivant >= MAXC)
			goto fin;
		/* Chaîne du code (ou, pour code == suivant, chaîne de prec + son premier octet). */
		unsigned c = code == suivant ? (unsigned)prec : code;
		unsigned l = lon[c] + (code == suivant ? 1u : 0u);
		if (l > n - pos)
			goto fin;
		ecrit = l;
		size_t q = pos + lon[c];
		if (code == suivant)
			out[pos + lon[c]] = prem[prec];
		for (unsigned x = c;; x = pref[x]) {
			out[--q] = suff[x];
			if (x < 256)
				break;
		}
		pref[suivant] = (uint16_t)prec;
		suff[suivant] = out[pos]; /* premier octet de la chaîne du code */
		prem[suivant] = prem[prec];
		lon[suivant] = (uint16_t)(lon[prec] + 1);
		pos += ecrit;
		suivant++;
		if (suivant == (1u << largeur) - 1 && largeur < 12)
			largeur++;
		prec = (int)code;
	}
	ok = pos == n;
fin:
	free(pref);
	free(suff);
	free(prem);
	free(lon);
	return ok;
}

/* ------------------------------------------------------------------ morceaux GeoTIFF */

static bool inflater(const uint8_t *in, size_t nin, uint8_t *out, size_t n)
{
	z_stream z;
	memset(&z, 0, sizeof z);
	if (inflateInit(&z) != Z_OK)
		return false;
	z.next_in = (Bytef *)(uintptr_t)in;
	z.avail_in = (uInt)nin;
	z.next_out = out;
	z.avail_out = (uInt)n;
	int e = inflate(&z, Z_FINISH);
	bool ok = (e == Z_STREAM_END || e == Z_BUF_ERROR || e == Z_OK) && z.avail_out == 0;
	inflateEnd(&z);
	return ok;
}

static void retourner(uint8_t *p, int k)
{
	for (int i = 0; i < k / 2; i++) {
		uint8_t t = p[i];
		p[i] = p[k - 1 - i];
		p[k - 1 - i] = t;
	}
}

/* Prédicteur et ordre des octets : valeurs ramenées dans l'ordre de la machine. */
static bool apres(const mh_rst *r, uint8_t *b, int64_t w, int64_t h)
{
	int k = r->octets_val;
	size_t ligne = (size_t)w * (size_t)k;
	if (r->predicteur == 3) {
		uint8_t *tmp = malloc(ligne);
		if (!tmp)
			return false;
		bool gros = machine_gros();
		for (int64_t y = 0; y < h; y++) {
			uint8_t *l = b + (size_t)y * ligne;
			for (size_t i = 1; i < ligne; i++)
				l[i] = (uint8_t)(l[i] + l[i - 1]);
			/* Octets rangés par plans, le plus significatif d'abord. */
			for (int64_t i = 0; i < w; i++)
				for (int o = 0; o < k; o++) {
					uint8_t x = l[(size_t)o * (size_t)w + (size_t)i];
					tmp[(size_t)i * (size_t)k + (size_t)(gros ? o : k - 1 - o)] = x;
				}
			memcpy(l, tmp, ligne);
		}
		free(tmp);
		return true;
	}
	if (r->gros != machine_gros())
		for (size_t i = 0; i < ligne * (size_t)h; i += (size_t)k)
			retourner(b + i, k);
	if (r->predicteur == 2) {
		for (int64_t y = 0; y < h; y++) {
			uint8_t *l = b + (size_t)y * ligne;
			for (int64_t i = 1; i < w; i++) {
				uint8_t *p = l + (size_t)i * (size_t)k, *q = p - k;
				if (k == 2) {
					uint16_t a, c;
					memcpy(&a, p, 2);
					memcpy(&c, q, 2);
					a = (uint16_t)(a + c);
					memcpy(p, &a, 2);
				} else {
					uint32_t a, c;
					memcpy(&a, p, 4);
					memcpy(&c, q, 4);
					a += c;
					memcpy(p, &a, 4);
				}
			}
		}
	}
	return true;
}

static mh_rst_etat morceau(mh_rst *r, int64_t num, const mh_rst_morceau **out)
{
	r->horloge++;
	for (int i = 0; i < MH_RST_MORCEAUX; i++)
		if (r->m[i].num == num) {
			r->m[i].servi = r->horloge;
			*out = &r->m[i];
			return MH_RST_OK;
		}
	int k = 0;
	for (int i = 1; i < MH_RST_MORCEAUX; i++)
		if (r->m[i].servi < r->m[k].servi)
			k = i;
	mh_rst_morceau *m = &r->m[k];
	free(m->octets);
	*m = (mh_rst_morceau){.num = -1};
	/* Bandes : la dernière peut être plus courte. */
	int64_t h = r->mh;
	if (!r->tuiles) {
		int64_t reste = r->geo.lignes - num * r->mh;
		if (reste < h)
			h = reste;
	}
	size_t n = (size_t)r->mw * (size_t)h * (size_t)r->octets_val;
	uint64_t off = r->offs[num], nc = r->tailles[num];
	if (nc == 0 || nc > MH_RST_COMPRESSE_MAX)
		return MH_RST_E_FORMAT;
	uint8_t *c = malloc((size_t)nc), *o = malloc(n);
	if (!c || !o) {
		free(c);
		free(o);
		return MH_RST_E_MEMOIRE;
	}
	mh_rst_etat e = MH_RST_OK;
	r->decompressions++;
	if (!lire(&r->src, off, c, (size_t)nc))
		e = r->src.fd >= 0 && off + nc <= r->src.taille ? MH_RST_E_ILLISIBLE : MH_RST_E_FORMAT;
	else if (r->compression == 1) {
		if (nc < n)
			e = MH_RST_E_FORMAT;
		else
			memcpy(o, c, n);
	} else if (r->compression == 5) {
		if (!mh_rst_lzw(c, (size_t)nc, o, n))
			e = MH_RST_E_FORMAT;
	} else if (!inflater(c, (size_t)nc, o, n))
		e = MH_RST_E_FORMAT;
	free(c);
	if (e == MH_RST_OK && !apres(r, o, r->mw, h))
		e = MH_RST_E_MEMOIRE;
	if (e != MH_RST_OK) {
		free(o);
		return e;
	}
	*m = (mh_rst_morceau){.num = num, .octets = o, .n = n, .servi = r->horloge};
	*out = m;
	return MH_RST_OK;
}

static double brute(const mh_rst *r, const uint8_t *p)
{
	switch (r->octets_val) {
	case 2: {
		uint16_t x;
		memcpy(&x, p, 2);
		return r->sorte == 2 ? (double)(int16_t)x : (double)x;
	}
	case 4: {
		if (r->sorte == 3) {
			float f;
			memcpy(&f, p, 4);
			return (double)f;
		}
		uint32_t x;
		memcpy(&x, p, 4);
		return r->sorte == 2 ? (double)(int32_t)x : (double)x;
	}
	default: {
		double d;
		memcpy(&d, p, 8);
		return d;
	}
	}
}

mh_rst_etat mh_rst_valeur(mh_rst *r, int64_t ligne, int64_t colonne, double *v)
{
	if (ligne < 0 || colonne < 0 || ligne >= r->geo.lignes || colonne >= r->geo.colonnes)
		return MH_RST_E_HORS;
	double x;
	switch (r->geo.format) {
	case MH_RST_ASC:
		x = (double)r->valeurs[ligne * r->geo.colonnes + colonne];
		if (r->geo.a_vide && x == r->geo.vide)
			return MH_RST_E_VIDE;
		break;
	case MH_RST_GTX: {
		uint8_t b[4];
		uint64_t i = (uint64_t)(r->geo.lignes - 1 - ligne) * (uint64_t)r->geo.colonnes + (uint64_t)colonne;
		if (!lire(&r->src, 40 + 4 * i, b, 4))
			return MH_RST_E_ILLISIBLE;
		uint32_t u = u32(b, true);
		float f;
		memcpy(&f, &u, 4);
		x = (double)f;
		if (fabs(x - r->geo.vide) < 1e-4)
			return MH_RST_E_VIDE;
		break;
	}
	default: {
		int64_t num = (ligne / r->mh) * r->parx + colonne / r->mw;
		const mh_rst_morceau *m;
		mh_rst_etat e = morceau(r, num, &m);
		if (e != MH_RST_OK)
			return e;
		size_t i = (size_t)((ligne % r->mh) * r->mw + colonne % r->mw) * (size_t)r->octets_val;
		x = brute(r, m->octets + i);
		if (r->geo.a_vide && (x == r->geo.vide || (r->octets_val == 4 && r->sorte == 3 &&
							     (double)(float)r->geo.vide == x)))
			return MH_RST_E_VIDE;
		break;
	}
	}
	if (!isfinite(x))
		return MH_RST_E_VIDE;
	*v = x * r->geo.echelle + r->geo.decalage;
	return isfinite(*v) ? MH_RST_OK : MH_RST_E_VIDE;
}

/* ------------------------------------------------------------------ interpolation */

bool mh_rst_global(const mh_rst *r)
{
	return (double)r->geo.colonnes * r->geo.dx >= 360.0 - 1e-6;
}

/* Fraction ramenée sur un nœud si elle en est à 1e-9 près (bord exact de la grille). */
static double caler(double f, double max)
{
	if (f < 0.0 && f > -1e-9)
		return 0.0;
	if (f > max && f < max + 1e-9)
		return max;
	return f;
}

mh_rst_etat mh_rst_bilineaire(mh_rst *r, double x, double y, bool global, double *v)
{
	if (!isfinite(x) || !isfinite(y))
		return MH_RST_E_HORS;
	const mh_rst_geo *g = &r->geo;
	bool tour = global && mh_rst_global(r);
	if (tour) {
		double d = fmod(x - g->x0, 360.0);
		if (d < 0.0)
			d += 360.0;
		x = g->x0 + d;
	}
	double cmax = (double)(g->colonnes - 1), lmax = (double)(g->lignes - 1);
	/* Grille qui fait exactement le tour : la colonne « colonnes » est la colonne 0. */
	bool boucle = tour && fabs((double)g->colonnes * g->dx - 360.0) < 1e-6;
	double fx = caler((x - g->x0) / g->dx, boucle ? (double)g->colonnes : cmax);
	double fy = caler((g->y0 - y) / g->dy, lmax);
	if (!(fy >= 0.0 && fy <= lmax) || !(fx >= 0.0 && fx <= (boucle ? (double)g->colonnes : cmax)))
		return MH_RST_E_HORS;
	int64_t l0 = (int64_t)floor(fy), c0 = (int64_t)floor(fx);
	if (l0 > g->lignes - 2)
		l0 = g->lignes > 1 ? g->lignes - 2 : 0;
	if (!boucle && c0 > g->colonnes - 2)
		c0 = g->colonnes > 1 ? g->colonnes - 2 : 0;
	if (boucle && c0 > g->colonnes - 1)
		c0 = g->colonnes - 1;
	double ax = fx - (double)c0, ay = fy - (double)l0;
	int64_t l1 = g->lignes > 1 ? l0 + 1 : l0;
	int64_t c1 = c0 + 1;
	if (boucle && c1 == g->colonnes)
		c1 = 0;
	else if (g->colonnes == 1)
		c1 = c0;
	double q[4];
	const int64_t L[4] = {l0, l0, l1, l1}, C[4] = {c0, c1, c0, c1};
	for (int i = 0; i < 4; i++) {
		mh_rst_etat e = mh_rst_valeur(r, L[i], C[i], &q[i]);
		if (e != MH_RST_OK)
			return e;
	}
	double haut = (1.0 - ax) * q[0] + ax * q[1];
	double bas = (1.0 - ax) * q[2] + ax * q[3];
	*v = (1.0 - ay) * haut + ay * bas;
	return isfinite(*v) ? MH_RST_OK : MH_RST_E_VIDE;
}
