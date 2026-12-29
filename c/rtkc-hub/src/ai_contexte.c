/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Ce qui part chez le fournisseur d'IA : protection du contexte (voir ai_contexte.h). */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ai_contexte.h"
#include "ai_positions.h"

const char *const MH_AI_CHAMPS_RETIRES[] = {
	/* adresses et accès */
	"remote_host", "remote_port", "vpn_address", "address", "ip", "host", "hostname",
	/* personnes et appareils */
	"owner_id", "email", "decipede_id", "hardware_id", "acked_by", "decided_by", "username",
	/* positions précises (ECEF de référence, du réseau, du RTK, moyennes, reçue dans le flux, d'avant une
	 * adoption ; ligne de table des sources). Toute colonne de la base dont le nom finit ainsi doit être
	 * ici : tools/essai_ia_apercu.py le vérifie. */
	"ref_x", "ref_y", "ref_z", "x", "y", "z", "mean_x", "mean_y", "mean_z", "pos_x", "pos_y", "pos_z", "old_x", "old_y",
	"old_z", "str_line",
	nullptr,
};

static const char IP[] = "[adresse IP]";
static const char COURRIEL[] = "[courriel]";
static const char POSITION[] = "[position]";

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

/* Lettre hors ASCII (« é », « ü », « 中 ») commençant en u[i] : ses octets, ou 0. Les espaces, les signes
 * et la ponctuation (« », ’, …, ×) n'en sont pas : ils bornent une adresse. */
static size_t lettre(const unsigned char *u, size_t n, size_t i)
{
	unsigned char c = u[i];
	size_t w = c >= 0xC2 && c <= 0xDF ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
	if (!w || w > n - i)
		return 0;
	for (size_t k = 1; k < w; k++)
		if ((u[i + k] & 0xC0) != 0x80)
			return 0;
	unsigned char d = u[i + 1];
	if (c == 0xC2)
		return d == 0xAA || d == 0xB5 || d == 0xBA ? w : 0; /* ª µ º */
	if ((c == 0xC3 && (d == 0x97 || d == 0xB7)) || (c == 0xE2 && d <= 0xAF) || (c == 0xE3 && d == 0x80) ||
	    (c == 0xEF && d == 0xBF))
		return 0;
	return w;
}

/* Caractère de la partie locale d'un courriel (`dom` : de son domaine) en u[i] : ses octets, ou 0. */
static size_t de_courriel(const unsigned char *u, size_t n, size_t i, bool dom)
{
	unsigned char c = u[i];
	if (c >= 0x80)
		return lettre(u, n, i);
	return alnum(c) || c == '.' || c == '-' || (!dom && (c == '_' || c == '%' || c == '+'));
}

/* Vrai si le caractère qui finit juste avant u[i] est de la partie locale d'un courriel. */
static bool local_avant(const unsigned char *u, size_t i)
{
	if (i == 0)
		return false;
	size_t d = i - 1;
	while (d > 0 && i - d < 4 && (u[d] & 0xC0) == 0x80)
		d--;
	return de_courriel(u, i, d, false) == i - d;
}

/* Courriel commençant en s[i] : longueur, ou 0. */
static size_t courriel(const char *s, size_t n, size_t i, bool libre)
{
	const unsigned char *u = (const unsigned char *)s;
	if (!libre && local_avant(u, i))
		return 0;
	size_t j = i, w;
	while (j < n && (w = de_courriel(u, n, j, false)) > 0)
		j += w;
	if (j == i || j >= n || u[j] != '@')
		return 0;
	size_t d = j + 1, k = d;
	while (k < n && (w = de_courriel(u, n, k, true)) > 0)
		k += w;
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

/* Fin du port (« :2101 ») écrit en u[j], ou j. */
static size_t port(const unsigned char *u, size_t n, size_t j)
{
	size_t k = j + 1;
	while (k < n && k - j <= 5 && chiffre(u[k]))
		k++;
	return j < n && u[j] == ':' && k > j + 1 && (k == n || (!alnum(u[k]) && u[k] != ':' && u[k] != '_')) ? k : j;
}

/* Adresse IPv6 (ou adresse matérielle « aa:bb:… ») commençant en s[i] : longueur, ou 0. Au moins
 * deux « : », des groupes de 4 chiffres hexadécimaux au plus, et « :: » ou une lettre a-f : une
 * heure « 12:34:56 » ou un chemin « hub::erreur » ne sont pas pris. La forme abrégée de
 * mh_ip_tronquee (« a:b:c::x ») est prise aussi, comme une IPv4 à la fin (« ::ffff:a.b.c.d »), avec son port. */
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
	/* fin en IPv4, entière, abrégée (« .x ») ou incomplète : « ::ffff:192.0.2.1 » */
	bool v4 = false;
	while (j + 1 < n && u[j] == '.' && groupe && (chiffre(u[j + 1]) || (v4 && u[j + 1] == 'x'))) {
		v4 = true;
		for (j += 2; j < n && chiffre(u[j]); j++)
			;
	}
	if (!v4 && j < n && u[j] == 'x' && double_colon && u[j - 1] == ':' && u[j - 2] == ':')
		j++;
	if (j < n && (alnum(u[j]) || u[j] == '_'))
		return 0;
	/* huit groupes, dont deux pour l'IPv4 finale : une adresse entière, même toute en chiffres */
	bool entiere = colons == (v4 ? 6u : 7u);
	if (colons < 2 || chiffres < (double_colon ? 1u : 2u) || !(lettre || double_colon || entiere))
		return 0;
	if (v4)
		return port(u, n, j) - i;
	/* un « : » seul à la fin n'en fait pas partie (« fe80::1: ») */
	if (u[j - 1] == ':' && !(j - i >= 2 && u[j - 2] == ':'))
		j--;
	return j - i;
}

/* Adresse IPv6 entre crochets, avec ou sans port (« [2001:db8::1]:2101 »), en s[i] : longueur, ou 0. */
static size_t ipv6_crochets(const char *s, size_t n, size_t i)
{
	const unsigned char *u = (const unsigned char *)s;
	size_t l = u[i] == '[' && i + 1 < n ? ipv6(s, n, i + 1, true) : 0;
	return l && i + 1 + l < n && u[i + 1 + l] == ']' ? port(u, n, i + l + 2) - i : 0;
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
		} else if ((l = ipv6_crochets(s, n, i)) > 0 || (l = ipv6(s, n, i, libre)) > 0) {
			memcpy(o + k, IP, sizeof IP - 1);
			k += sizeof IP - 1;
			if (r)
				r->adresses_ip++;
		} else if ((l = mh_ai_position(s, n, i, libre)) > 0) {
			memcpy(o + k, POSITION, sizeof POSITION - 1);
			k += sizeof POSITION - 1;
			if (r)
				r->positions_arrondies++;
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

/* Octets des `max` premiers caractères de s[0..n), jamais au milieu d'un caractère UTF-8 ; *plus
 * dit s'il en reste. */
static size_t debut_utf8(const char *s, size_t n, size_t max, bool *plus)
{
	size_t chars = 0, i = 0;
	for (; i < n; i++) {
		if (((unsigned char)s[i] & 0xC0) == 0x80)
			continue;
		if (chars == max)
			break;
		chars++;
	}
	*plus = i < n;
	return i;
}

/* Octets que la fin de o[0..d) tient d'un remplacement `m` tranché en d ; 0 sinon. */
static size_t tranche(const char *o, size_t k, size_t d, const char *m)
{
	size_t l = strlen(m);
	for (size_t b = 1; b < l && b <= d; b++)
		if (l <= k - (d - b) && !memcmp(o + d - b, m, l))
			return b;
	return 0;
}

char *mh_ai_question_proteger(const char *s, size_t n, size_t max, size_t *out_len, mh_ai_retraits *r, bool *coupee)
{
	size_t k = 0;
	bool plus = false;
	char *o = mh_ai_texte_proteger(s, n, &k, r);
	if (!o)
		return nullptr;
	size_t d = debut_utf8(o, k, max, &plus);
	if (plus) {
		d -= tranche(o, k, d, IP);
		d -= tranche(o, k, d, COURRIEL);
		d -= tranche(o, k, d, POSITION);
		while (d > 0 && (o[d - 1] == ' ' || o[d - 1] == '\n'))
			d--;
		o[d] = 0;
	}
	*out_len = d;
	if (coupee)
		*coupee = plus;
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

/* « agent:proposal: » : alerte née d'une proposition d'IA (routes_agent.c). Son texte reprend le nom du compte IA
 * et le titre qu'il a écrit : une IA ne lit pas ce qu'une autre a écrit. */
const char *const MH_AI_ALERTES_CLES[] = {"securite:", "pairing:", "pairing-auto:", "network:adopt:", "agent:proposal:", nullptr};
const char *const MH_AI_ALERTES_SOURCES[] = {"securite", "pairing", "ia", nullptr};

bool mh_ai_alerte_ecartee(const char *cle, const char *source)
{
	for (size_t i = 0; cle && MH_AI_ALERTES_CLES[i]; i++)
		if (!strncmp(cle, MH_AI_ALERTES_CLES[i], strlen(MH_AI_ALERTES_CLES[i])))
			return true;
	for (size_t i = 0; source && MH_AI_ALERTES_SOURCES[i]; i++)
		if (!strcmp(source, MH_AI_ALERTES_SOURCES[i]))
			return true;
	return false;
}

/* Alerte d'une liste, reconnue à sa clé ou à sa source. */
static bool alerte_ecartee(const json_t *x)
{
	const char *s = json_string_value(json_object_get(x, "source"));
	return s && mh_ai_alerte_ecartee(json_string_value(json_object_get(x, "key")), s);
}

static int proteger(json_t *v, mh_ai_retraits *r, int prof)
{
	if (prof > 64) /* le contexte vient du hub : jamais si profond ; on vide par prudence */
		return -1;
	if (json_is_string(v))
		return chaine(v, r);
	if (json_is_array(v)) {
		bool change = false;
		if (mh_ai_position_liste(v, &change) != 0)
			return -1;
		if (change && r)
			r->positions_arrondies++;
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
		bool change = false;
		int position = mh_ai_position_champ(v, cles[i], x, &change);
		if (position) {
			rc = position < 0 ? -1 : 0;
			if (change && r)
				r->positions_arrondies++;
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

/* ------------------------------------------------------------------ textes venus de l'extérieur */

const char *const MH_AI_CHAMPS_EXTERIEURS[] = {
	/* alertes : le texte reprend ce qu'une Station, un caster amont ou un compte ont écrit ; textes
	 * d'état des moteurs et du SSR : ils relaient la réponse d'un serveur extérieur */
	"message", "detail",
	/* fiche d'une base : champs libres de la table des sources, de la Station ou de l'opérateur,
	 * descripteurs lus dans le flux RTCM, télémétrie envoyée par la Station */
	"identifier", "country", "network_name", "antenna_real", "antennas", "receiver", "decipede", "station_snapshot",
	/* agents des Stations : diagnostics envoyés par la Station, familles qui en viennent */
	"diagnoses", "family", "label",
	nullptr,
};

static const char SUITE[] = "…"; /* un caractère, trois octets */

static bool exterieur(const char *cle)
{
	/* une clé qui porte déjà ce nom ne vient pas d'ici : rangée comme les autres */
	if (!strcmp(cle, MH_AI_CLE_EXTERIEUR))
		return true;
	for (size_t i = 0; MH_AI_CHAMPS_EXTERIEURS[i]; i++)
		if (!strcmp(cle, MH_AI_CHAMPS_EXTERIEURS[i]))
			return true;
	return false;
}

static bool trop_long(const char *s, size_t n)
{
	bool plus;
	(void)debut_utf8(s, n, MH_AI_EXTERIEUR_MAX, &plus);
	return plus;
}

/* Clé d'alerte (« key ») que le hub n'a pas écrite en entier : « fleet: » porte la famille envoyée par les
 * Stations (fleet_db.c), et une clé du hub n'a que des lettres, des chiffres et « _.:- ». */
static bool cle_exterieure(const char *s, size_t n)
{
	static const char FLOTTE[] = "fleet:";
	if (n >= sizeof FLOTTE - 1 && !memcmp(s, FLOTTE, sizeof FLOTTE - 1))
		return true;
	for (size_t i = 0; i < n; i++)
		if (!alnum((unsigned char)s[i]) && !(s[i] && strchr("_.:-", s[i])))
			return true;
	return false;
}

/* Ce qui reste à sa place d'une telle clé : ce qui précède le premier « : », si c'est bien un mot du hub ;
 * sinon null. */
static json_t *cle_debut(const char *s, size_t n)
{
	const char *p = memchr(s, ':', n);
	size_t k = p ? (size_t)(p - s) : 0;
	return k > 0 && k <= 32 && !cle_exterieure(s, k) ? json_stringn(s, k) : json_null();
}

/* Copie de s[0..n) coupée à MH_AI_EXTERIEUR_MAX caractères, dont « … » à la fin : chaîne allouée
 * (longueur dans *k), ou nullptr si la mémoire manque. Pour un texte trop long seulement. */
static char *coupe(const char *s, size_t n, size_t *k)
{
	bool plus;
	size_t d = debut_utf8(s, n, MH_AI_EXTERIEUR_MAX - 1, &plus);
	char *o = malloc(d + sizeof SUITE);
	if (!o)
		return nullptr;
	memcpy(o, s, d);
	memcpy(o + d, SUITE, sizeof SUITE);
	*k = d + sizeof SUITE - 1;
	return o;
}

/* Coupe tous les textes de `v`, valeurs et clés, à toute profondeur : 0, ou -1. */
static int borner(json_t *v, mh_ai_marques *m, int prof)
{
	if (prof > 64)
		return -1;
	if (json_is_string(v)) {
		size_t n = json_string_length(v), k;
		if (!trop_long(json_string_value(v), n))
			return 0;
		char *o = coupe(json_string_value(v), n, &k);
		if (!o)
			return -1;
		int rc = json_string_setn_nocheck(v, o, k);
		free(o);
		if (rc == 0 && m)
			m->textes_coupes++;
		return rc;
	}
	if (json_is_array(v)) {
		size_t i;
		json_t *x;
		json_array_foreach(v, i, x)
		{
			if (borner(x, m, prof + 1) != 0)
				return -1;
		}
		return 0;
	}
	if (!json_is_object(v))
		return 0;
	const char *cle;
	json_t *x;
	size_t longues = 0, i = 0;
	json_object_foreach(v, cle, x)
	{
		if (borner(x, m, prof + 1) != 0)
			return -1;
		longues += trop_long(cle, strlen(cle));
	}
	if (!longues)
		return 0;
	/* clés trop longues : relevées, puis renommées (deux clés de même début : la dernière reste) */
	char **cles = calloc(longues, sizeof *cles);
	if (!cles)
		return -1;
	int rc = 0;
	json_object_foreach(v, cle, x)
	{
		if (trop_long(cle, strlen(cle)) && i < longues && !(cles[i++] = strdup(cle)))
			rc = -1;
	}
	for (i = 0; i < longues && rc == 0; i++) {
		size_t k;
		char *o = cles[i] ? coupe(cles[i], strlen(cles[i]), &k) : nullptr;
		json_t *val = cles[i] ? json_object_get(v, cles[i]) : nullptr;
		if (!o || !val || json_object_set_nocheck(v, o, val) != 0 || json_object_del(v, cles[i]) != 0)
			rc = -1;
		else if (m)
			m->textes_coupes++;
		free(o);
	}
	for (i = 0; i < longues; i++)
		free(cles[i]);
	free(cles);
	return rc;
}

static int marquer(json_t *v, mh_ai_marques *m, int prof)
{
	if (prof > 64)
		return -1;
	if (json_is_array(v)) {
		size_t i;
		json_t *x;
		json_array_foreach(v, i, x)
		{
			if (marquer(x, m, prof + 1) != 0)
				return -1;
		}
		return 0;
	}
	if (!json_is_object(v))
		return 0;
	/* champs à ranger : relevés d'abord, l'objet n'est pas modifié pendant son parcours */
	size_t nk = json_object_size(v), n = 0;
	char **cles = nk ? calloc(nk, sizeof *cles) : nullptr;
	if (nk && !cles)
		return -1;
	const char *cle;
	json_t *x, *ext = nullptr;
	int rc = 0;
	json_object_foreach(v, cle, x)
	{
		if (exterieur(cle) && !json_is_null(x) && n < nk && !(cles[n++] = strdup(cle)))
			rc = -1;
	}
	/* clé d'alerte : rangée entière avec les textes de l'extérieur ; seul son début reste à sa place */
	json_t *debut = nullptr, *ka = json_object_get(v, "key");
	if (rc == 0 && json_is_string(ka) && n < nk && cle_exterieure(json_string_value(ka), json_string_length(ka)) &&
	    (!(debut = cle_debut(json_string_value(ka), json_string_length(ka))) || !(cles[n++] = strdup("key"))))
		rc = -1;
	if (rc == 0 && n > 0 && !(ext = json_object()))
		rc = -1;
	for (size_t i = 0; i < n && rc == 0; i++) {
		x = json_object_get(v, cles[i]);
		if (!x)
			continue;
		if (borner(x, m, prof + 1) != 0 || json_object_set_nocheck(ext, cles[i], x) != 0 || json_object_del(v, cles[i]) != 0)
			rc = -1;
		else if (m)
			m->champs_ranges++;
	}
	if (rc == 0 && debut && json_object_set(v, "key", debut) != 0)
		rc = -1;
	json_decref(debut);
	/* le reste de l'objet ; ce qui vient d'être rangé n'est pas relu */
	json_object_foreach(v, cle, x)
	{
		if (rc == 0 && marquer(x, m, prof + 1) != 0)
			rc = -1;
	}
	if (ext && rc == 0 && json_object_size(ext) > 0) {
		if (json_object_set_new_nocheck(v, MH_AI_CLE_EXTERIEUR, ext) != 0)
			rc = -1;
		ext = nullptr;
	}
	json_decref(ext);
	for (size_t i = 0; i < n; i++)
		free(cles[i]);
	free(cles);
	return rc;
}

/* Code d'un rapport réduit ({"count_24h", "texte_exterieur": {"code"}}). */
static const json_t *code_rapport(const json_t *x)
{
	return json_object_get(json_object_get(x, MH_AI_CLE_EXTERIEUR), "code");
}

static int cmp_texte(const json_t *a, const json_t *b)
{
	size_t na = json_string_length(a), nb = json_string_length(b);
	int c = memcmp(json_string_value(a), json_string_value(b), na < nb ? na : nb);
	return c ? c : na < nb ? -1 : na > nb;
}

/* Nombre décroissant, puis code (octets). */
static int cmp_rapport(const void *a, const void *b)
{
	const json_t *x = *(json_t *const *)a, *y = *(json_t *const *)b;
	json_int_t nx = json_integer_value(json_object_get(x, "count_24h")), ny = json_integer_value(json_object_get(y, "count_24h"));
	if (nx != ny)
		return nx > ny ? -1 : 1;
	return cmp_texte(code_rapport(x), code_rapport(y));
}

/* « error_reports_24h » : le code et le nombre de chaque rapport, rien d'autre ; les rapports de même
 * code sont réunis. Le texte d'un rapport peut être déposé sans compte : il ne sort pas. */
static int rapports(json_t *ctx, mh_ai_marques *m)
{
	json_t *l = json_is_object(ctx) ? json_object_get(ctx, "error_reports_24h") : nullptr;
	if (!l)
		return 0;
	json_t *neuf = json_array(), *tri = json_array();
	json_t **t = nullptr;
	int rc = neuf && tri ? 0 : -1;
	size_t i, j;
	json_t *x, *y;
	json_array_foreach(l, i, x)
	{
		if (rc != 0)
			break;
		if (!json_is_object(x))
			continue;
		const json_t *c = json_object_get(x, "code"), *nb = json_object_get(x, "count_24h");
		const char *s = json_is_string(c) ? json_string_value(c) : "";
		size_t n = json_is_string(c) ? json_string_length(c) : 0, k = n;
		json_int_t nombre = json_is_integer(nb) && json_integer_value(nb) > 0 ? json_integer_value(nb) : 0;
		char *o = nullptr;
		if (trop_long(s, n)) {
			if (!(o = coupe(s, n, &k))) {
				rc = -1;
				break;
			}
			s = o;
		}
		json_t *code = json_stringn_nocheck(s, k);
		free(o);
		if (!code) {
			rc = -1;
			break;
		}
		bool vu = false;
		json_array_foreach(neuf, j, y)
		{
			if (vu || cmp_texte(code_rapport(y), code) != 0)
				continue;
			json_int_t somme;
			if (ckd_add(&somme, json_integer_value(json_object_get(y, "count_24h")), nombre))
				somme = INT64_MAX;
			if (json_object_set_new(y, "count_24h", json_integer(somme)) != 0)
				rc = -1;
			vu = true;
		}
		if (vu) {
			json_decref(code);
		} else {
			/* json_pack prend « o » même en cas d'échec */
			json_t *r = json_pack("{s:I, s:{s:o}}", "count_24h", nombre, MH_AI_CLE_EXTERIEUR, "code", code);
			if (!r || json_array_append_new(neuf, r) != 0)
				rc = -1;
		}
		if (m)
			m->rapports++;
	}
	size_t n = rc == 0 ? json_array_size(neuf) : 0;
	if (n > 0 && !(t = calloc(n, sizeof *t)))
		rc = -1;
	if (rc == 0 && n > 0) {
		for (i = 0; i < n; i++)
			t[i] = json_array_get(neuf, i);
		qsort(t, n, sizeof *t, cmp_rapport);
		for (i = 0; i < n && rc == 0; i++)
			if (json_array_append(tri, t[i]) != 0)
				rc = -1;
	}
	free(t);
	json_decref(neuf);
	if (rc == 0 && json_object_set_new(ctx, "error_reports_24h", tri) != 0)
		rc = -1;
	else if (rc != 0)
		json_decref(tri);
	return rc;
}

int mh_ai_resume_marquer(json_t *ctx, mh_ai_marques *m)
{
	if (m)
		*m = (mh_ai_marques){0};
	if (marquer(ctx, m, 0) != 0)
		return -1;
	return rapports(ctx, m);
}

/* ------------------------------------------------------------------ coupe par éléments entiers */

typedef struct {
	const char *nom; /* nom dit dans « resume_coupe » */
	json_t *l;	 /* la liste, tenue par une référence : elle reste lisible si sa rubrique est retirée */
	size_t *t;	 /* taille de chaque élément */
	size_t total, garde, somme; /* éléments au départ, gardés ; caractères gardés, virgules comprises */
} liste;

enum { LISTES = 5 };

static void listes_liberer(liste *L)
{
	for (size_t k = 0; k < LISTES; k++) {
		free(L[k].t);
		json_decref(L[k].l);
	}
}

/* La plus longue des listes qui ont encore un élément, ou nullptr. */
static liste *plus_longue(liste *L)
{
	liste *g = nullptr;
	for (size_t k = 0; k < LISTES; k++)
		if (L[k].garde > 0 && (!g || L[k].somme > g->somme))
			g = &L[k];
	return g;
}

/* Retire du compte le dernier élément gardé de `g` ; rend les caractères gagnés. */
static size_t retirer_dernier(liste *g)
{
	size_t d = g->t[g->garde - 1] + (g->garde > 1 ? 1 : 0);
	g->garde--;
	g->somme -= d;
	return d;
}

/* Écrit « resume_coupe » dans le résumé et ramène chaque liste à ce qui est gardé : 0, ou -1. */
static int noter(json_t *ctx, liste *L, json_t *retires)
{
	json_t *o = json_object();
	if (!o)
		return -1;
	for (size_t k = 0; k < LISTES; k++) {
		if (!L[k].l || L[k].garde >= L[k].total)
			continue;
		while (json_array_size(L[k].l) > L[k].garde)
			if (json_array_remove(L[k].l, json_array_size(L[k].l) - 1) != 0)
				goto echec;
		if (json_object_set_new(o, L[k].nom,
					json_pack("{s:I, s:I}", "gardes", (json_int_t)L[k].garde, "total", (json_int_t)L[k].total)) != 0)
			goto echec;
	}
	if (json_array_size(retires) > 0 && json_object_set(o, "retires", retires) != 0)
		goto echec;
	return json_object_set_new(ctx, MH_AI_CLE_COUPE, o);
echec:
	json_decref(o);
	return -1;
}

/* Dernier recours : retire la plus longue rubrique du résumé (hors « base » et « resume_coupe »),
 * ou, quand il n'en reste pas, le plus long champ de la fiche « base ». 0 ; -1 s'il n'y a plus rien à
 * retirer ou si la mémoire manque. */
static int retirer_rubrique(json_t *ctx, mh_ai_taille_fn taille, json_t *retires)
{
	json_t *dans = ctx, *x;
	const char *cle, *pire = nullptr;
	size_t tp = 0;
	json_object_foreach(ctx, cle, x)
	{
		if (!strcmp(cle, MH_AI_CLE_COUPE) || !strcmp(cle, "base"))
			continue;
		size_t s = taille(x);
		if (s == SIZE_MAX)
			return -1;
		if (!pire || s > tp) {
			pire = cle;
			tp = s;
		}
	}
	if (!pire) {
		dans = json_object_get(ctx, "base");
		json_object_foreach(dans, cle, x)
		{
			size_t s = taille(x);
			if (s == SIZE_MAX)
				return -1;
			if (!pire || s > tp) {
				pire = cle;
				tp = s;
			}
		}
	}
	if (!pire) {
		/* une fiche qui n'est pas un objet, ou vidée : elle part en entier */
		if (!dans || json_object_del(ctx, "base") != 0)
			return -1;
		return json_array_append_new(retires, json_string("base"));
	}
	/* la clé appartient à l'objet : copiée avant d'être retirée ; un champ de la fiche est dit
	 * « base.<champ> », en court si son nom est long (clé venue de l'extérieur) */
	const char *avant = dans == ctx ? "" : "base.";
	size_t na = strlen(avant), n = strlen(pire), k = na + n;
	char *nom = malloc(k + 1), *court = nullptr;
	if (!nom)
		return -1;
	memcpy(nom, avant, na);
	memcpy(nom + na, pire, n + 1);
	int rc = 0;
	if (trop_long(nom, k) && !(court = coupe(nom, k, &k)))
		rc = -1;
	if (rc == 0 && (json_object_del(dans, nom + na) != 0 ||
			json_array_append_new(retires, json_stringn_nocheck(court ? court : nom, k)) != 0))
		rc = -1;
	free(court);
	free(nom);
	return rc;
}

int mh_ai_resume_couper(json_t *ctx, size_t max, mh_ai_taille_fn taille)
{
	if (!json_is_object(ctx) || !taille)
		return -1;
	size_t t = taille(ctx);
	if (t == SIZE_MAX)
		return -1;
	if (t <= max)
		return 0;
	/* 1. la ligne de la base visée en tête de « bases » : c'est la dernière à partir */
	json_t *bases = json_object_get(ctx, "bases"), *x;
	const char *mp = json_string_value(json_object_get(json_object_get(ctx, "base"), "mountpoint"));
	size_t i;
	json_array_foreach(bases, i, x)
	{
		const char *q = json_string_value(json_object_get(x, "mountpoint"));
		if (!mp || !q || strcmp(q, mp) != 0)
			continue;
		if (i > 0 && (json_array_insert(bases, 0, x) != 0 || json_array_remove(bases, i + 1) != 0))
			return -1;
		break;
	}
	/* 2. les listes, par éléments entiers */
	const json_t *ia = json_object_get(ctx, "internal_agents");
	liste L[LISTES] = {{.nom = "bases"},
			   {.nom = "alerts_open"},
			   {.nom = "error_reports_24h"},
			   {.nom = "internal_agents.stations"},
			   {.nom = "internal_agents.events"}};
	json_t *const ou[LISTES] = {bases, json_object_get(ctx, "alerts_open"), json_object_get(ctx, "error_reports_24h"),
				    json_object_get(ia, "stations"), json_object_get(ia, "events")};
	json_t *retires = json_array();
	int rc = retires ? 0 : -1;
	for (size_t k = 0; k < LISTES && rc == 0; k++) {
		liste *g = &L[k];
		if (!json_is_array(ou[k]))
			continue;
		g->l = json_incref(ou[k]);
		g->total = g->garde = json_array_size(g->l);
		if (g->total == 0)
			continue;
		if (!(g->t = calloc(g->total, sizeof *g->t))) {
			rc = -1;
			break;
		}
		g->somme = g->total - 1;
		for (i = 0; i < g->total && rc == 0; i++) {
			g->t[i] = taille(json_array_get(g->l, i));
			if (g->t[i] == SIZE_MAX || ckd_add(&g->somme, g->somme, g->t[i]))
				rc = -1;
		}
	}
	/* par le calcul d'abord (chaque élément retiré enlève sa taille et sa virgule), puis sur le texte
	 * lui-même, qui porte en plus la note « resume_coupe » */
	liste *g;
	while (rc == 0 && t > max && (g = plus_longue(L)))
		t -= retirer_dernier(g);
	while (rc == 0) {
		if (noter(ctx, L, retires) != 0 || (t = taille(ctx)) == SIZE_MAX) {
			rc = -1;
		} else if (t <= max) {
			break;
		} else if ((g = plus_longue(L))) {
			(void)retirer_dernier(g);
		} else if (retirer_rubrique(ctx, taille, retires) != 0) {
			/* 3. plus de liste : des rubriques entières, la fiche visée à la fin */
			rc = -1;
		}
	}
	listes_liberer(L);
	json_decref(retires);
	return rc;
}
