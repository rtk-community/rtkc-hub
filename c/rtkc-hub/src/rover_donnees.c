/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données des pages Rovers de Vigie : fonctions pures (voir rover_donnees.h). Propre au hub C.
 */
#include "rover_donnees.h"

#include <jansson.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Un caractère UTF-8 valide à `p` (au plus `n` octets) : sa longueur et son code, ou 0. */
static size_t car(const unsigned char *p, size_t n, uint32_t *code)
{
	unsigned char b = p[0];
	size_t l = b < 0x80 ? 1 : b >= 0xC2 && b <= 0xDF ? 2 : b >= 0xE0 && b <= 0xEF ? 3 : b >= 0xF0 && b <= 0xF4 ? 4 : 0;
	if (l == 0 || l > n)
		return 0;
	uint32_t c = l == 1 ? b : l == 2 ? b & 0x1Fu : l == 3 ? b & 0x0Fu : b & 0x07u;
	for (size_t k = 1; k < l; k++) {
		if ((p[k] & 0xC0) != 0x80)
			return 0;
		c = (c << 6) | (p[k] & 0x3Fu);
	}
	if ((l == 3 && c < 0x800) || (l == 4 && c < 0x10000) || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF))
		return 0;
	*code = c;
	return l;
}

static bool commande(uint32_t c)
{
	return c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0) || c == 0x2028 || c == 0x2029;
}

static bool espace(uint32_t c)
{
	return c == ' ' || c == 0xA0 || c == 0x202F || c == 0x3000 || (c >= 0x2000 && c <= 0x200A);
}

int mh_rd_description(const char *s, size_t n, mh_buf *out, const char **raison)
{
	*raison = nullptr;
	const unsigned char *p = (const unsigned char *)s;
	size_t debut = n, fin = 0, nc = 0;
	for (size_t i = 0; i < n;) {
		uint32_t c;
		size_t l = car(p + i, n - i, &c);
		if (l == 0) {
			*raison = "texte UTF-8 invalide";
			return -1;
		}
		if (commande(c)) {
			*raison = "caractère de commande refusé";
			return -1;
		}
		if (!espace(c)) {
			if (debut == n)
				debut = i;
			fin = i + l;
		}
		i += l;
	}
	if (debut == n)
		return 0;
	for (size_t i = debut; i < fin;) {
		uint32_t c;
		i += car(p + i, fin - i, &c);
		nc++;
	}
	if (nc > MH_RD_DESCRIPTION_MAX) {
		*raison = "description de 120 caractères au plus";
		return -1;
	}
	mh_buf_put(out, s + debut, fin - debut);
	if (mh_buf_failed(out)) {
		*raison = "mémoire";
		return -1;
	}
	return 1;
}

static bool nom_ok(const json_t *v)
{
	if (!json_is_string(v))
		return false;
	const char *s = json_string_value(v);
	size_t n = json_string_length(v);
	if (n == 0 || n >= 64 || memchr(s, '\0', n))
		return false;
	for (size_t i = 0; i < n;) {
		uint32_t c;
		size_t l = car((const unsigned char *)s + i, n - i, &c);
		if (l == 0 || commande(c))
			return false;
		i += l;
	}
	return true;
}

int mh_rd_mers_lire(const char *json, size_t n, mh_rd_mers *out)
{
	memset(out, 0, sizeof *out);
	if (mh_couche_lire(json, n, &out->c) != 0)
		return -1;
	json_error_t e;
	json_t *d = json_loadb(json, n, 0, &e);
	const json_t *f = json_object_get(d, "features");
	if (!json_is_array(f) || json_array_size(f) != out->c.n)
		goto bad;
	out->nom = calloc(out->c.n + 1, sizeof *out->nom);
	out->en = calloc(out->c.n + 1, sizeof *out->en);
	if (!out->nom || !out->en)
		goto bad;
	for (size_t i = 0; i < out->c.n; i++) {
		const json_t *pr = json_object_get(json_array_get(f, i), "properties");
		const json_t *id = json_object_get(pr, "id"), *nom = json_object_get(pr, "nom"), *en = json_object_get(pr, "en");
		if (!nom_ok(id) || json_string_length(id) >= sizeof out->c.z[i].id || !nom_ok(nom) || !nom_ok(en) ||
		    strcmp(out->c.z[i].id, json_string_value(id)))
			goto bad;
		memcpy(out->nom[i], json_string_value(nom), json_string_length(nom) + 1);
		memcpy(out->en[i], json_string_value(en), json_string_length(en) + 1);
	}
	json_decref(d);
	return 0;
bad:
	json_decref(d);
	mh_rd_mers_free(out);
	return -1;
}

void mh_rd_mers_free(mh_rd_mers *m)
{
	mh_couche_free(&m->c);
	free(m->nom);
	free(m->en);
	m->nom = nullptr;
	m->en = nullptr;
}

int mh_rd_mer(const mh_rd_mers *m, double lat, double lon)
{
	if (!m || !m->nom || !isfinite(lat) || !isfinite(lon))
		return -1;
	for (size_t i = 0; i < m->c.n; i++) {
		mh_couche une = {.z = &m->c.z[i], .n = 1};
		bool dedans;
		double d;
		const char *ids[1];
		size_t nid;
		mh_couche_point(&une, lat, lon, 0.0, &dedans, &d, ids, 1, &nid);
		if (dedans)
			return (int)i;
	}
	return -1;
}
