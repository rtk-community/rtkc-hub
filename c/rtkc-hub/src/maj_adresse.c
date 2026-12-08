/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Analyse d'une adresse de source de mises à jour : voir maj_adresse.h pour la forme acceptée.
 * Écrit pour ce dépôt, sans bibliothèque (libc seule), sans allocation, sans réseau.
 */
#include "maj_adresse.h"

#include <stdio.h>

static_assert(MH_MAJ_ADR_MAX >= 64);

static bool est_chiffre(unsigned char c)
{
	return c >= '0' && c <= '9';
}

static bool est_lettre(unsigned char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static char minuscule(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int hexa(unsigned char c)
{
	if (est_chiffre(c))
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* IPv4 décimale stricte : quatre nombres de 0 à 255, sans zéro de tête, rien d'autre. */
static bool lire_ipv4(const char *s, size_t n, uint8_t ip[4])
{
	size_t i = 0;
	for (int k = 0; k < 4; k++) {
		if (k > 0) {
			if (i >= n || s[i] != '.')
				return false;
			i++;
		}
		size_t debut = i;
		unsigned v = 0;
		while (i < n && est_chiffre((unsigned char)s[i]) && i - debut < 3) {
			v = v * 10 + (unsigned)(s[i] - '0');
			i++;
		}
		size_t len = i - debut;
		if (len == 0 || (len > 1 && s[debut] == '0') || v > 255)
			return false;
		ip[k] = (uint8_t)v;
	}
	return i == n;
}

/* Classement d'une IPv4 : code de refus, ou MH_MAJ_ADR_OK. */
static enum mh_maj_adr_code classer_ipv4(const uint8_t ip[4], unsigned options)
{
	if (ip[0] == 0 || (ip[0] == 169 && ip[1] == 254) || ip[0] >= 224)
		return MH_MAJ_ADR_HOTE_INTERDIT;
	if (ip[0] == 127)
		return (options & MH_MAJ_ADR_BOUCLE_LOCALE) ? MH_MAJ_ADR_OK : MH_MAJ_ADR_BOUCLE;
	if (ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) || (ip[0] == 192 && ip[1] == 168) ||
	    (ip[0] == 100 && ip[1] >= 64 && ip[1] <= 127))
		return (options & MH_MAJ_ADR_RESEAU_PRIVE) ? MH_MAJ_ADR_OK : MH_MAJ_ADR_PRIVE;
	return MH_MAJ_ADR_OK;
}

/* IPv6 (contenu des crochets) : huit groupes de 1 à 4 chiffres hexadécimaux, un seul « :: »,
 * IPv4 décimale admise à la place des deux derniers groupes. Ni zone, ni rien d'autre. */
static bool lire_ipv6(const char *s, size_t n, uint16_t g[8])
{
	uint16_t avant[8], apres[8];
	size_t na = 0, np = 0;
	bool ellipse = false;
	size_t i = 0;

	if (n < 2)
		return false;
	if (s[0] == ':') {
		if (s[1] != ':')
			return false;
		ellipse = true;
		i = 2;
	}
	while (i < n) {
		/* Un groupe commence ici : hexadécimal, ou IPv4 finale. */
		size_t debut = i;
		unsigned v = 0;
		while (i < n && hexa((unsigned char)s[i]) >= 0 && i - debut < 4) {
			v = (v << 4) | (unsigned)hexa((unsigned char)s[i]);
			i++;
		}
		if (i < n && s[i] == '.') {
			uint8_t ip[4];
			if (!lire_ipv4(s + debut, n - debut, ip))
				return false;
			uint16_t *t = ellipse ? apres : avant;
			size_t *nt = ellipse ? &np : &na;
			if (*nt + 2 > 8)
				return false;
			t[(*nt)++] = (uint16_t)((ip[0] << 8) | ip[1]);
			t[(*nt)++] = (uint16_t)((ip[2] << 8) | ip[3]);
			i = n;
			break;
		}
		if (i == debut)
			return false; /* groupe vide, ou caractère non admis */
		if (ellipse) {
			if (np >= 8)
				return false;
			apres[np++] = (uint16_t)v;
		} else {
			if (na >= 8)
				return false;
			avant[na++] = (uint16_t)v;
		}
		if (i == n)
			break;
		if (s[i] != ':')
			return false; /* cinquième chiffre, ou autre caractère */
		i++;
		if (i < n && s[i] == ':') {
			if (ellipse)
				return false; /* second « :: » */
			ellipse = true;
			i++;
		} else if (i == n) {
			return false; /* « : » final seul */
		}
	}
	if (ellipse) {
		if (na + np > 7)
			return false; /* « :: » remplace au moins un groupe */
	} else if (na != 8) {
		return false;
	}
	size_t k = 0;
	for (size_t j = 0; j < na; j++)
		g[k++] = avant[j];
	for (size_t j = na + np; j < 8; j++)
		g[k++] = 0;
	for (size_t j = 0; j < np; j++)
		g[k++] = apres[j];
	return true;
}

static enum mh_maj_adr_code classer_ipv6(const uint16_t g[8], unsigned options)
{
	bool zero_0_4 = true;
	for (int i = 0; i < 5; i++)
		if (g[i])
			zero_0_4 = false;
	bool zero_0_5 = zero_0_4 && g[5] == 0;
	bool zero_0_6 = zero_0_5 && g[6] == 0;

	if (zero_0_6 && g[7] == 0)
		return MH_MAJ_ADR_HOTE_INTERDIT; /* :: */
	if (zero_0_6 && g[7] == 1)
		return (options & MH_MAJ_ADR_BOUCLE_LOCALE) ? MH_MAJ_ADR_OK : MH_MAJ_ADR_BOUCLE; /* ::1 */
	if (zero_0_5)
		return MH_MAJ_ADR_HOTE_INTERDIT; /* ::a.b.c.d (IPv4 « compatible ») */
	if (zero_0_4 && g[5] == 0xffff)
		return MH_MAJ_ADR_HOTE_INTERDIT; /* ::ffff:a.b.c.d (IPv4 « projetée ») */
	if (g[0] == 0x64 && g[1] == 0xff9b && !g[2] && !g[3] && !g[4] && !g[5])
		return MH_MAJ_ADR_HOTE_INTERDIT; /* 64:ff9b::/96 (NAT64) */
	if ((g[0] & 0xffc0) == 0xfe80 || (g[0] & 0xff00) == 0xff00)
		return MH_MAJ_ADR_HOTE_INTERDIT; /* lien local, multidiffusion */
	if ((g[0] & 0xfe00) == 0xfc00)
		return (options & MH_MAJ_ADR_RESEAU_PRIVE) ? MH_MAJ_ADR_OK : MH_MAJ_ADR_PRIVE;
	return MH_MAJ_ADR_OK;
}

/* Ajoute `t` (terminé par un zéro) à out[*k…], sans dépasser cap - 1 octets. */
static void ajouter(char *out, size_t cap, size_t *k, const char *t)
{
	for (; *t && *k + 1 < cap; t++)
		out[(*k)++] = *t;
	out[*k] = '\0';
}

/* Écriture courte de la RFC 5952 : minuscules, sans zéro de tête, la plus longue suite d'au moins
 * deux groupes nuls (la première en cas d'égalité) remplacée par « :: ». 39 octets au plus. */
static void ecrire_ipv6(const uint16_t g[8], char *out, size_t cap)
{
	int meilleur = -1, long_meilleur = 0;
	for (int i = 0; i < 8;) {
		if (g[i] != 0) {
			i++;
			continue;
		}
		int j = i;
		while (j < 8 && g[j] == 0)
			j++;
		if (j - i >= 2 && j - i > long_meilleur) {
			meilleur = i;
			long_meilleur = j - i;
		}
		i = j;
	}
	size_t k = 0;
	bool apres_ellipse = false;
	out[0] = '\0';
	for (int i = 0; i < 8;) {
		if (i == meilleur) {
			ajouter(out, cap, &k, "::");
			apres_ellipse = true;
			i += long_meilleur;
			continue;
		}
		if (i > 0 && !apres_ellipse)
			ajouter(out, cap, &k, ":");
		apres_ellipse = false;
		char groupe[8];
		snprintf(groupe, sizeof groupe, "%x", (unsigned)g[i]);
		ajouter(out, cap, &k, groupe);
		i++;
	}
}

/* Nom DNS : étiquettes de 1 à 63 lettres, chiffres ou tirets, pas de tiret au bord, au moins deux
 * étiquettes, 253 octets au plus, la dernière commençant par une lettre. */
static bool nom_dns_valide(const char *s, size_t n)
{
	if (n == 0 || n > 253)
		return false;
	size_t debut = 0, etiquettes = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && s[i] != '.') {
			unsigned char c = (unsigned char)s[i];
			if (!est_lettre(c) && !est_chiffre(c) && c != '-')
				return false;
			continue;
		}
		size_t len = i - debut;
		if (len == 0 || len > 63 || s[debut] == '-' || s[i - 1] == '-')
			return false;
		etiquettes++;
		if (i == n && !est_lettre((unsigned char)s[debut]))
			return false;
		debut = i + 1;
	}
	return etiquettes >= 2;
}

/* « localhost » ou « *.localhost », casse indifférente. */
static bool est_localhost(const char *s, size_t n)
{
	static const char L[] = "localhost";
	const size_t l = sizeof L - 1;
	if (n < l)
		return false;
	for (size_t i = 0; i < l; i++)
		if (minuscule(s[n - l + i]) != L[i])
			return false;
	return n == l || s[n - l - 1] == '.';
}

/* s commence par « / ». Segments non vides, ni « . » ni « .. » ; un « / » final est admis. */
static bool chemin_valide(const char *s, size_t n)
{
	size_t i = 1;
	while (i < n) {
		size_t debut = i;
		while (i < n && s[i] != '/') {
			unsigned char c = (unsigned char)s[i];
			if (!est_lettre(c) && !est_chiffre(c) && c != '-' && c != '.' && c != '_' && c != '~')
				return false;
			i++;
		}
		size_t len = i - debut;
		if (len == 0)
			return false;
		if (s[debut] == '.' && (len == 1 || (len == 2 && s[debut + 1] == '.')))
			return false;
		if (i < n)
			i++; /* le « / » */
	}
	return true;
}

static enum mh_maj_adr_code analyser(const char *s, size_t n, unsigned options, struct mh_maj_adresse *out)
{
	if (!s || n == 0)
		return MH_MAJ_ADR_VIDE;
	if (n > MH_MAJ_ADR_MAX)
		return MH_MAJ_ADR_LONGUEUR;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c <= 0x20 || c >= 0x7f || c == '\\' || c == '%')
			return MH_MAJ_ADR_CARACTERE;
	}
	static const char SCHEMA[] = "https://";
	const size_t ls = sizeof SCHEMA - 1;
	if (n < ls)
		return MH_MAJ_ADR_SCHEMA;
	for (size_t i = 0; i < ls; i++)
		if (minuscule(s[i]) != SCHEMA[i])
			return MH_MAJ_ADR_SCHEMA;
	if (memchr(s, '@', n))
		return MH_MAJ_ADR_IDENTIFIANT;
	if (memchr(s, '?', n))
		return MH_MAJ_ADR_PARAMETRES;
	if (memchr(s, '#', n))
		return MH_MAJ_ADR_FRAGMENT;

	/* Autorité : jusqu'au premier « / ». */
	const char *a = s + ls;
	size_t reste = n - ls;
	const char *barre = reste ? memchr(a, '/', reste) : nullptr;
	size_t la = barre ? (size_t)(barre - a) : reste;
	const char *chemin = a + la;
	size_t lc = reste - la;

	const char *h;
	size_t lh;
	const char *p = nullptr; /* texte du port, après « : » */
	size_t lp = 0;
	bool ipv6 = false;
	if (la > 0 && a[0] == '[') {
		const char *fin = memchr(a, ']', la);
		if (!fin)
			return MH_MAJ_ADR_HOTE;
		h = a + 1;
		lh = (size_t)(fin - h);
		size_t apres = (size_t)(fin + 1 - a);
		if (apres < la) {
			if (a[apres] != ':')
				return MH_MAJ_ADR_HOTE;
			p = a + apres + 1;
			lp = la - apres - 1;
		}
		ipv6 = true;
	} else {
		const char *dp = la ? memchr(a, ':', la) : nullptr;
		h = a;
		lh = dp ? (size_t)(dp - a) : la;
		if (dp) {
			p = dp + 1;
			lp = la - lh - 1;
		}
	}
	if (lh == 0)
		return MH_MAJ_ADR_HOTE;

	unsigned port = 443;
	if (p) {
		if (lp == 0 || lp > 5 || (lp > 1 && p[0] == '0'))
			return MH_MAJ_ADR_PORT;
		port = 0;
		for (size_t i = 0; i < lp; i++) {
			if (!est_chiffre((unsigned char)p[i]))
				return MH_MAJ_ADR_PORT;
			port = port * 10 + (unsigned)(p[i] - '0');
		}
		if (port == 0 || port > 65535)
			return MH_MAJ_ADR_PORT;
	}

	if (ipv6) {
		uint16_t g[8];
		if (!lire_ipv6(h, lh, g))
			return MH_MAJ_ADR_HOTE;
		enum mh_maj_adr_code c = classer_ipv6(g, options);
		if (c != MH_MAJ_ADR_OK)
			return c;
		out->genre = MH_MAJ_ADR_IPV6;
		ecrire_ipv6(g, out->hote, sizeof out->hote);
	} else if (est_localhost(h, lh)) {
		return MH_MAJ_ADR_HOTE_INTERDIT;
	} else {
		/* Dernière étiquette commençant par un chiffre : IPv4 stricte, ou rien. */
		size_t d = lh;
		while (d > 0 && h[d - 1] != '.')
			d--;
		if (d < lh && est_chiffre((unsigned char)h[d])) {
			uint8_t ip[4];
			if (!lire_ipv4(h, lh, ip))
				return MH_MAJ_ADR_HOTE;
			enum mh_maj_adr_code c = classer_ipv4(ip, options);
			if (c != MH_MAJ_ADR_OK)
				return c;
			out->genre = MH_MAJ_ADR_IPV4;
		} else {
			if (!nom_dns_valide(h, lh))
				return MH_MAJ_ADR_HOTE;
			out->genre = MH_MAJ_ADR_NOM;
		}
		/* lh ≤ 253 (nom) ou ≤ 15 (IPv4) : tient dans hote[256]. */
		for (size_t i = 0; i < lh; i++)
			out->hote[i] = minuscule(h[i]);
		out->hote[lh] = '\0';
	}

	if (lc > 0 && !chemin_valide(chemin, lc))
		return MH_MAJ_ADR_CHEMIN;

	/* Chemin : « / » seul s'il manque, « / » final ajouté. lc ≤ MH_MAJ_ADR_MAX - 9. */
	size_t k = 0;
	if (lc == 0) {
		out->chemin[k++] = '/';
	} else {
		memcpy(out->chemin, chemin, lc);
		k = lc;
		if (out->chemin[k - 1] != '/')
			out->chemin[k++] = '/';
	}
	out->chemin[k] = '\0';
	out->port = (uint16_t)port;

	int w;
	const char *o = ipv6 ? "[" : "", *f = ipv6 ? "]" : "";
	if (port == 443)
		w = snprintf(out->norme, sizeof out->norme, "https://%s%s%s%s", o, out->hote, f, out->chemin);
	else
		w = snprintf(out->norme, sizeof out->norme, "https://%s%s%s:%u%s", o, out->hote, f, port,
			     out->chemin);
	/* La forme unique doit elle-même être une adresse admise (elle peut dépasser l'entrée de deux
	 * octets : « / » final, « :: » d'un seul groupe récrit « :0: »). */
	if (w < 0 || (size_t)w > MH_MAJ_ADR_MAX)
		return MH_MAJ_ADR_LONGUEUR;
	return MH_MAJ_ADR_OK;
}

enum mh_maj_adr_code mh_maj_adresse_analyser(const char *s, size_t n, unsigned options, struct mh_maj_adresse *out)
{
	memset(out, 0, sizeof *out);
	enum mh_maj_adr_code c = analyser(s, n, options, out);
	if (c != MH_MAJ_ADR_OK)
		memset(out, 0, sizeof *out);
	return c;
}

const char *mh_maj_adresse_raison(enum mh_maj_adr_code code)
{
	switch (code) {
	case MH_MAJ_ADR_OK:
		return "adresse acceptée";
	case MH_MAJ_ADR_VIDE:
		return "aucune adresse : la recherche de mises à jour est éteinte";
	case MH_MAJ_ADR_LONGUEUR:
		return "adresse trop longue (1024 caractères au plus)";
	case MH_MAJ_ADR_CARACTERE:
		return "caractère interdit : espace, caractère invisible ou accentué, « \\ » ou « % »";
	case MH_MAJ_ADR_SCHEMA:
		return "l'adresse doit commencer par https://";
	case MH_MAJ_ADR_IDENTIFIANT:
		return "pas d'identifiant ni de mot de passe dans l'adresse (« @ » interdit)";
	case MH_MAJ_ADR_PARAMETRES:
		return "pas de paramètres dans l'adresse (« ? » interdit)";
	case MH_MAJ_ADR_FRAGMENT:
		return "pas de fragment dans l'adresse (« # » interdit)";
	case MH_MAJ_ADR_HOTE:
		return "nom ou adresse du serveur mal écrit (nom complet, IPv4, ou IPv6 entre crochets)";
	case MH_MAJ_ADR_PORT:
		return "port mal écrit (un nombre de 1 à 65535)";
	case MH_MAJ_ADR_CHEMIN:
		return "chemin mal écrit (lettres, chiffres, « - . _ ~ », sans « .. » ni « // »)";
	case MH_MAJ_ADR_HOTE_INTERDIT:
		return "cette adresse de serveur n'est jamais admise (adresse locale ou non routable)";
	case MH_MAJ_ADR_BOUCLE:
		return "adresse de la machine elle-même : admise pour les essais seulement";
	case MH_MAJ_ADR_PRIVE:
		return "adresse d'un réseau privé : à autoriser d'abord (miroir ou serveur interne)";
	case MH_MAJ_ADR_NB_CODES:
		break;
	}
	return "adresse refusée";
}
