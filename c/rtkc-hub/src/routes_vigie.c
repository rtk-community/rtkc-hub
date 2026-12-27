/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /vigie/{*name} : fichiers de l'interface Vigie intégrés au programme (vigie.h), PROPRE AU
 * HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404).
 *
 * Nom cherché tel quel dans la liste fermée : « .. », chemin absolu, majuscules différentes, tout
 * autre nom → 404 sans corps. Polices gardées un an par le navigateur (fichiers d'origine qui ne
 * changent pas) ; feuille de style et scripts revalidés au bout de 5 minutes, comme les pages, pour
 * qu'une mise à jour du hub se voie vite. Pages (text/html) : revalidées à chaque chargement, avec
 * la politique de sécurité de contenu des pages Vigie (MH_CSP_VIGIE, csp.h), la même pour toutes,
 * calculée une fois. Aucune donnée de visiteur n'est lue ni gardée.
 *
 * Revalidation et compression (calculées une fois, au premier fichier demandé, gardées jusqu'à
 * l'arrêt) : chaque fichier a une étiquette ETag (empreinte SHA-256 de son contenu) ; un
 * navigateur qui la renvoie (If-None-Match, vigie_entetes.h) reçoit 304 sans corps au lieu du
 * fichier. Un client qui accepte gzip (Accept-Encoding) reçoit la version compressée (zlib,
 * niveau 9), quand elle est plus petite, avec sa propre étiquette (« …-gz ») et
 * « Vary: Accept-Encoding ».
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>
#include <zlib.h>

#include "comptes.h"
#include "csp.h"
#include "routes.h"
#include "sauvegarde.h"
#include "routes_bases.h"
#include "vigie.h"
#include "vigie_entetes.h"

#include "mh_common.h"

void mh_h_c_seul_vigie(mh_ctx *c);

static pthread_once_t csp_une_fois = PTHREAD_ONCE_INIT;
static char *csp_pages; /* gardée jusqu'à l'arrêt ; NULL si la mémoire a manqué */

static void csp_calculer(void)
{
	csp_pages = mh_csp_pour(MH_CSP_VIGIE, "", 0, nullptr, 0);
}

/* Étiquettes et versions compressées, une entrée par fichier de mh_vigie. */
typedef struct {
	char etag[32];    /* « "<24 chiffres hexadécimaux>" » ; vide si l'empreinte a échoué */
	char etag_gz[36]; /* « "<…>-gz" » */
	unsigned char *gz; /* nul : pas de version compressée (pas plus petite, ou échec) */
	size_t gz_n;
} variantes;

static pthread_once_t var_une_fois = PTHREAD_ONCE_INIT;
static variantes *var; /* gardées jusqu'à l'arrêt ; nul si la mémoire a manqué */

/* Compresse (gzip, niveau 9) ; nul si échec ou pas plus petit. */
static unsigned char *compresser(const unsigned char *d, size_t n, size_t *out_n)
{
	if (n > (size_t)UINT32_MAX)
		return nullptr;
	z_stream z = {0};
	if (deflateInit2(&z, 9, Z_DEFLATED, 15 + 16, 9, Z_DEFAULT_STRATEGY) != Z_OK)
		return nullptr;
	size_t cap = deflateBound(&z, (uLong)n);
	unsigned char *o = malloc(cap);
	if (o) {
		z.next_in = (Bytef *)(uintptr_t)d;
		z.avail_in = (uInt)n;
		z.next_out = o;
		z.avail_out = (uInt)cap;
		if (deflate(&z, Z_FINISH) != Z_STREAM_END || z.total_out >= n) {
			free(o);
			o = nullptr;
		} else {
			*out_n = z.total_out;
		}
	}
	deflateEnd(&z);
	return o;
}

static void var_calculer(void)
{
	var = calloc(mh_vigie_n ? mh_vigie_n : 1, sizeof *var);
	if (!var)
		return;
	for (size_t i = 0; i < mh_vigie_n; i++) {
		const vg_fichier *f = &mh_vigie[i];
		unsigned char h[32];
		unsigned int hl = 0;
		if (EVP_Digest(f->octets, f->taille, h, &hl, EVP_sha256(), nullptr) == 1 && hl == 32) {
			char hex[25];
			for (int k = 0; k < 12; k++)
				snprintf(hex + 2 * k, 3, "%02x", h[k]);
			snprintf(var[i].etag, sizeof var[i].etag, "\"%s\"", hex);
			snprintf(var[i].etag_gz, sizeof var[i].etag_gz, "\"%s-gz\"", hex);
		}
		var[i].gz = compresser(f->octets, f->taille, &var[i].gz_n);
	}
}

void mh_h_c_seul_vigie(mh_ctx *c)
{
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	if (!name)
		return;
	const vg_fichier *f = vg_cherche(mh_vigie, mh_vigie_n, name, n);
	if (!f) {
		c->resp.status = 404;
		return;
	}
	bool prive = !strcmp(f->nom, "sauvegarde.html");
	if (prive && !mh_sauvegarde_admin(c, nullptr))
		return;
	bool page = strncmp(f->mime, "text/html", 9) == 0;
	if (page) {
		pthread_once(&csp_une_fois, csp_calculer);
		if (!csp_pages) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "politique de sécurité des pages Vigie : mémoire", 0);
			return;
		}
	}
	pthread_once(&var_une_fois, var_calculer);
	const variantes *v = var ? &var[f - mh_vigie] : nullptr;
	const mh_slice *ae = mh_header_str(c, "accept-encoding");
	bool gz = v && v->gz && mh_accepte_gzip(ae ? ae->p : nullptr, ae ? ae->n : 0);
	const char *etag = v && v->etag[0] ? (gz ? v->etag_gz : v->etag) : nullptr;
	const mh_slice *inm = mh_header_str(c, "if-none-match");
	if (etag && inm && mh_etag_correspond(inm->p, inm->n, etag))
		mh_resp_text(c, 304, nullptr, "", 0);
	else if (gz)
		mh_resp_static(c, 200, f->mime, (const char *)v->gz, v->gz_n);
	else
		mh_resp_static(c, 200, f->mime, (const char *)f->octets, f->taille);
	bool police = strncmp(f->nom, "polices/", 8) == 0;
	mh_resp_header(&c->resp, "cache-control",
		       prive ? "private, no-store" : page ? "no-cache" : police ? "public, max-age=31536000" : "public, max-age=300");
	if (etag)
		mh_resp_header(&c->resp, "etag", etag);
	if (v && v->gz)
		mh_resp_header(&c->resp, "vary", "accept-encoding");
	if (gz && c->resp.status == 200)
		mh_resp_header(&c->resp, "content-encoding", "gzip");
	if (page)
		mh_csp_page_entete(c, csp_pages);
}
