/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Ce qui part chez le fournisseur d'IA : protection du contexte (voir ai_contexte.h). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ai_contexte.h"

const char *const MH_AI_CHAMPS_RETIRES[] = {
	/* adresses et accès */
	"remote_host", "remote_port", "vpn_address", "address", "ip", "host", "hostname",
	/* personnes et appareils */
	"owner_id", "email", "decipede_id", "hardware_id", "acked_by", "decided_by", "username",
	/* positions précises (ECEF de référence, du réseau, du RTK, moyennes ; ligne de table des sources) */
	"ref_x", "ref_y", "ref_z", "x", "y", "z", "mean_x", "mean_y", "mean_z", "str_line",
	nullptr,
};

static const char IP[] = "[adresse IP]";
static const char COURRIEL[] = "[courriel]";

static bool chiffre(unsigned char c)
{
	return c >= '0' && c <= '9';
}

static bool hexa(unsigned char c)
{
	return chiffre(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool alnum(unsigned char c)
{
	return chiffre(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* Caractères de la partie locale d'un courriel. */
static bool local(unsigned char c)
{
	return alnum(c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-';
}

static bool domaine(unsigned char c)
{
	return alnum(c) || c == '.' || c == '-';
}

/* Courriel commençant en s[i] : longueur, ou 0. */
static size_t courriel(const char *s, size_t n, size_t i, bool libre)
{
	const unsigned char *u = (const unsigned char *)s;
	if (!libre && i > 0 && local(u[i - 1]))
		return 0;
	size_t j = i;
	while (j < n && local(u[j]))
		j++;
	if (j == i || j >= n || u[j] != '@')
		return 0;
	size_t d = j + 1, k = d;
	while (k < n && domaine(u[k]))
		k++;
	while (k > d && (u[k - 1] == '.' || u[k - 1] == '-'))
		k--;
	if (k == d || u[d] == '.' || !memchr(s + d, '.', k - d))
		return 0;
	return k - i;
}

/* Adresse IPv4 commençant en s[i], entière ou abrégée par mh_ip_tronquee (« a.b.c.x ») :
 * longueur, ou 0. */
static size_t ipv4(const char *s, size_t n, size_t i, bool libre)
{
	const unsigned char *u = (const unsigned char *)s;
	if (!libre && i > 0 && (alnum(u[i - 1]) || u[i - 1] == '.'))
		return 0;
	size_t j = i;
	for (int g = 0; g < 4; g++) {
		if (g > 0) {
			if (j >= n || u[j] != '.')
				return 0;
			j++;
		}
		if (g == 3 && j < n && u[j] == 'x') {
			j++;
			break;
		}
		size_t d = j;
		unsigned v = 0;
		while (j < n && chiffre(u[j]) && j - d < 3)
			v = v * 10 + (unsigned)(u[j++] - '0');
		if (j == d || v > 255 || (j < n && chiffre(u[j])))
			return 0;
	}
	if (j < n && (alnum(u[j]) || (u[j] == '.' && j + 1 < n && chiffre(u[j + 1]))))
		return 0;
	return j - i;
}

/* Adresse IPv6 (ou adresse matérielle « aa:bb:… ») commençant en s[i] : longueur, ou 0. Au moins
 * deux « : », des groupes de 4 chiffres hexadécimaux au plus, et « :: » ou une lettre a-f : une
 * heure « 12:34:56 » ou un chemin « hub::erreur » ne sont pas pris. La forme abrégée de
 * mh_ip_tronquee (« a:b:c::x ») est prise aussi. */
static size_t ipv6(const char *s, size_t n, size_t i, bool libre)
{
	const unsigned char *u = (const unsigned char *)s;
	if (!libre && i > 0 && (alnum(u[i - 1]) || u[i - 1] == ':' || u[i - 1] == '_'))
		return 0;
	size_t j = i, colons = 0, groupe = 0, chiffres = 0;
	bool lettre = false, double_colon = false;
	while (j < n && (hexa(u[j]) || u[j] == ':')) {
		if (u[j] == ':') {
			colons++;
			if (j > i && u[j - 1] == ':')
				double_colon = true;
			groupe = 0;
		} else {
			if (++groupe > 4)
				return 0;
			chiffres++;
			lettre = lettre || !chiffre(u[j]);
		}
		j++;
	}
	if (j < n && u[j] == 'x' && double_colon && u[j - 1] == ':' && u[j - 2] == ':')
		j++;
	if (j < n && (alnum(u[j]) || u[j] == '_'))
		return 0;
	if (colons < 2 || chiffres < (double_colon ? 1u : 2u) || !(lettre || double_colon))
		return 0;
	/* un « : » seul à la fin n'en fait pas partie (« fe80::1: ») */
	if (u[j - 1] == ':' && !(j - i >= 2 && u[j - 2] == ':'))
		j--;
	return j - i;
}

/* Une passe : chaque adresse ou courriel du texte remplacé. */
static char *passe(const char *s, size_t n, size_t *out_len, mh_ai_retraits *r)
{
	/* Chaque remplacement est au plus de 14 octets ; un motif en fait au moins 3 (« a@b.c » : 5,
	 * IPv4 : 7, IPv6 : 4) : la sortie fait au plus 5 fois l'entrée. */
	size_t cap;
	if (ckd_mul(&cap, n, (size_t)5) || ckd_add(&cap, cap, (size_t)1))
		return nullptr;
	char *o = malloc(cap);
	if (!o)
		return nullptr;
	size_t k = 0;
	/* juste après un remplacement, le caractère précédent n'est plus une borne : le texte rendu se
	 * relit alors à l'identique (protéger deux fois ne change rien) */
	bool libre = false;
	for (size_t i = 0; i < n;) {
		size_t l;
		bool remplace = true;
		if ((l = ipv4(s, n, i, libre)) > 0) {
			memcpy(o + k, IP, sizeof IP - 1);
			k += sizeof IP - 1;
			if (r)
				r->adresses_ip++;
		} else if ((l = courriel(s, n, i, libre)) > 0) {
			memcpy(o + k, COURRIEL, sizeof COURRIEL - 1);
			k += sizeof COURRIEL - 1;
			if (r)
				r->courriels++;
		} else if ((l = ipv6(s, n, i, libre)) > 0) {
			memcpy(o + k, IP, sizeof IP - 1);
			k += sizeof IP - 1;
			if (r)
				r->adresses_ip++;
		} else {
			o[k++] = s[i];
			l = 1;
			remplace = false;
		}
		libre = remplace;
		i += l;
	}
	o[k] = 0;
	*out_len = k;
	return o;
}

/* Les passes se répètent jusqu'à ce que plus rien ne change : un remplacement peut faire d'un
 * voisin collé une adresse bien bornée (« u@aa::u@5.l »). Les textes de remplacement ne sont
 * jamais pris eux-mêmes ; chaque passe qui change quelque chose en retire donc au moins 3 octets
 * d'origine, et la répétition s'arrête. */
char *mh_ai_texte_proteger(const char *s, size_t n, size_t *out_len, mh_ai_retraits *r)
{
	size_t k = 0;
	char *o = passe(s, n, &k, r);
	while (o) {
		size_t k2 = 0;
		char *o2 = passe(o, k, &k2, r);
		if (!o2) {
			free(o);
			return nullptr;
		}
		bool pareil = k2 == k && memcmp(o, o2, k) == 0;
		free(o);
		o = o2;
		k = k2;
		if (pareil)
			break;
	}
	if (o && out_len)
		*out_len = k;
	return o;
}

static bool retire(const char *cle)
{
	for (size_t i = 0; MH_AI_CHAMPS_RETIRES[i]; i++)
		if (!strcmp(cle, MH_AI_CHAMPS_RETIRES[i]))
			return true;
	return false;
}

/* Remplace la chaîne `v` si elle contient une adresse ou un courriel : 0, ou -1 (mémoire). */
static int chaine(json_t *v, mh_ai_retraits *r)
{
	size_t n = json_string_length(v), m;
	char *p = mh_ai_texte_proteger(json_string_value(v), n, &m, r);
	if (!p)
		return -1;
	int rc = 0;
	if (m != n || memcmp(p, json_string_value(v), n) != 0)
		rc = json_string_setn_nocheck(v, p, m);
	free(p);
	return rc;
}

bool mh_ai_alerte_ecartee(const char *cle)
{
	static const char *const DEBUTS[] = {"securite:", "pairing:", "pairing-auto:", "network:adopt:"};
	for (size_t i = 0; cle && i < sizeof DEBUTS / sizeof DEBUTS[0]; i++)
		if (!strncmp(cle, DEBUTS[i], strlen(DEBUTS[i])))
			return true;
	return false;
}

/* Alerte d'une liste, reconnue à sa clé ou à sa source. */
static bool alerte_ecartee(const json_t *x)
{
	const char *s = json_string_value(json_object_get(x, "source"));
	return (s && (!strcmp(s, "securite") || !strcmp(s, "pairing"))) ||
	       (s && mh_ai_alerte_ecartee(json_string_value(json_object_get(x, "key"))));
}

static int proteger(json_t *v, mh_ai_retraits *r, int prof)
{
	if (prof > 64) /* le contexte vient du hub : jamais si profond ; on vide par prudence */
		return -1;
	if (json_is_string(v))
		return chaine(v, r);
	if (json_is_array(v)) {
		for (size_t i = 0; i < json_array_size(v);) {
			json_t *x = json_array_get(v, i);
			if (alerte_ecartee(x)) {
				if (json_array_remove(v, i) != 0)
					return -1;
				if (r)
					r->champs_vides++;
				continue;
			}
			if (proteger(x, r, prof + 1) != 0)
				return -1;
			i++;
		}
		return 0;
	}
	if (!json_is_object(v))
		return 0;
	/* Clés : une clé qui contient une adresse ou un courriel (objet indexé par adresse) est
	 * renommée ; les objets sont d'abord relevés pour ne pas modifier pendant le parcours. */
	size_t nk = json_object_size(v), i = 0;
	char **cles = nk ? calloc(nk, sizeof *cles) : nullptr;
	if (nk && !cles)
		return -1;
	const char *cle;
	json_t *x;
	int rc = 0;
	json_object_foreach(v, cle, x)
	{
		if (i < nk && !(cles[i++] = strdup(cle)))
			rc = -1;
	}
	for (i = 0; i < nk && rc == 0; i++) {
		x = json_object_get(v, cles[i]);
		if (!x)
			continue;
		if (retire(cles[i])) {
			if (!json_is_null(x)) {
				if (json_object_set_new(v, cles[i], json_null()) != 0)
					rc = -1;
				else if (r)
					r->champs_vides++;
			}
			continue;
		}
		if ((!strcmp(cles[i], "lat") || !strcmp(cles[i], "lon")) && json_is_real(x)) {
			double d = json_real_value(x);
			if (isfinite(d)) {
				double a = round(d * MH_AI_DIXIEMES) / MH_AI_DIXIEMES;
				if (a != d) {
					if (json_real_set(x, a) != 0)
						rc = -1;
					else if (r)
						r->positions_arrondies++;
				}
			}
			continue;
		}
		if (proteger(x, r, prof + 1) != 0)
			rc = -1;
	}
	/* renommage des clés porteuses d'une adresse : après le parcours */
	for (i = 0; i < nk && rc == 0; i++) {
		size_t n = strlen(cles[i]), m;
		mh_ai_retraits tmp = {0};
		char *p = mh_ai_texte_proteger(cles[i], n, &m, &tmp);
		if (!p) {
			rc = -1;
			break;
		}
		if (m != n || memcmp(p, cles[i], n) != 0) {
			/* deux clés qui donnent le même texte : la dernière l'emporte (rien ne fuit) */
			json_t *val = json_incref(json_object_get(v, cles[i]));
			if (val && (json_object_del(v, cles[i]) != 0 || json_object_set_new(v, p, val) != 0))
				rc = -1;
			if (r) {
				r->adresses_ip += tmp.adresses_ip;
				r->courriels += tmp.courriels;
			}
		}
		free(p);
	}
	for (i = 0; i < nk; i++)
		free(cles[i]);
	free(cles);
	return rc;
}

int mh_ai_contexte_proteger(json_t *ctx, mh_ai_retraits *r)
{
	if (r)
		*r = (mh_ai_retraits){0};
	return proteger(ctx, r, 0);
}

int mh_agent_proteger(json_t *v)
{
	/* rovers/stats : la carte situe des rovers (cases de 0,1°) ; null si elle n'est pas demandée */
	json_t *carte = json_object_get(v, "heatmap");
	if (carte && !json_is_null(carte) && json_object_set_new(v, "heatmap", json_array()) != 0)
		return -1;
	return mh_ai_contexte_proteger(v, nullptr);
}
