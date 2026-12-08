// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "ntrip/reponse.h"

#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENTETES_COMMUNS "Server: " REPONSE_SERVEUR "\r\nDate: %s\r\nNtrip-Version: Ntrip/2.0\r\n"
#define FLUX_CACHE "Cache-Control: no-store, no-cache, max-age=0\r\nPragma: no-cache\r\n"

[[nodiscard]] enum reponse_forme reponse_forme(bool ua_ntrip, bool ntrip_v2)
{
	if (ntrip_v2) {
		return FORME_NTRIP2;
	}
	return ua_ntrip ? FORME_NTRIP1 : FORME_HTTP;
}

void reponse_date(time_t t, char *sortie, size_t n)
{
	static const char jours[7][4] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	static const char mois[12][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
					 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	struct tm tm;
	if (gmtime_r(&t, &tm) == nullptr || tm.tm_wday < 0 || tm.tm_wday > 6 || tm.tm_mon < 0 || tm.tm_mon > 11) {
		snprintf(sortie, n, "Thu, 01 Jan 1970 00:00:00 GMT");
		return;
	}
	// Noms anglais écrits ici : indépendant de la langue du système.
	snprintf(sortie, n, "%s, %02d %s %04d %02d:%02d:%02d GMT", jours[tm.tm_wday], tm.tm_mday, mois[tm.tm_mon],
		 tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

[[nodiscard]] const char *reponse_texte(int code)
{
	switch (code) {
	case 400:
		return "Bad Request";
	case 401:
		return "Unauthorized";
	case 403:
		return "Forbidden";
	case 404:
		return "Not Found";
	case 405:
		return "Method Not Allowed";
	case 409:
		return "Conflict";
	case 411:
		return "Length Required"; // idem
	case 413:
		return "Content Too Large";
	case 415:
		return "Unsupported Media Type"; // idem
	case 431:
		return "Request Header Fields Too Large";
	case 501:
		return "Not Implemented";
	case 503:
		return "Service Unavailable";
	default:
		return nullptr;
	}
}

[[nodiscard]] static size_t ecrit(int r, size_t n)
{
	return r > 0 && (size_t)r < n ? (size_t)r : 0;
}

[[nodiscard]] size_t reponse_erreur(int code, const char *date, char *sortie, size_t n)
{
	const char *texte = reponse_texte(code);
	if (texte == nullptr) {
		return 0;
	}
	int r = snprintf(sortie, n, "HTTP/1.1 %d %s\r\n" ENTETES_COMMUNS "Connection: close\r\n\r\n", code, texte, date);
	return ecrit(r, n);
}

[[nodiscard]] size_t reponse_refus_rover(int code, const char *date, char *sortie, size_t n)
{
	const char *texte = reponse_texte(code);
	if (texte == nullptr) {
		return 0;
	}
	int r = snprintf(sortie, n, "HTTP/1.1 %d %s\r\n" ENTETES_COMMUNS "%sConnection: close\r\n\r\n", code, texte, date,
			 code == 401 ? "WWW-Authenticate: Basic realm=\"NTRIP\"\r\n" : "");
	return ecrit(r, n);
}

[[nodiscard]] size_t reponse_adm_erreur(int code, bool defi, const char *date, char *sortie, size_t n)
{
	const char *texte = reponse_texte(code);
	if (texte == nullptr) {
		return 0;
	}
	int r = snprintf(sortie, n, "HTTP/1.1 %d %s\r\n" ENTETES_COMMUNS "%sConnection: close\r\n\r\n", code, texte, date,
			 defi ? "WWW-Authenticate: Basic realm=\"/adm\"\r\n" : "");
	return ecrit(r, n);
}

[[nodiscard]] size_t reponse_adm_tete(const char *type, const char *date, size_t corps, char *sortie, size_t n)
{
	int r = snprintf(sortie, n,
			 "HTTP/1.1 200 OK\r\n" ENTETES_COMMUNS "Content-Type: %s\r\n"
			 "Content-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
			 date, type, corps);
	return ecrit(r, n);
}

[[nodiscard]] size_t reponse_api_erreur(int code, bool defi, const char *date, char *sortie, size_t n)
{
	const char *texte = reponse_texte(code);
	if (texte == nullptr) {
		return 0;
	}
	int r = snprintf(sortie, n, "HTTP/1.1 %d %s\r\n" ENTETES_COMMUNS "Connection: close\r\n%s\r\n", code, texte, date,
			 defi ? "WWW-Authenticate: Basic realm=\"/adm\"\r\n" : "");
	return ecrit(r, n);
}

[[nodiscard]] size_t reponse_api_tete(const char *date, size_t corps, char *sortie, size_t n)
{
	int r = snprintf(sortie, n,
			 "HTTP/1.1 200 OK\r\n" ENTETES_COMMUNS "Content-Length: %zu\r\nContent-Type: application/json\r\n"
			 "Connection: close\r\n\r\n",
			 date, corps);
	return ecrit(r, n);
}

[[nodiscard]] size_t reponse_flux(enum reponse_forme forme, bool rover, const char *date, char *sortie, size_t n)
{
	int r;
	if (forme == FORME_NTRIP1) {
		r = snprintf(sortie, n, "ICY 200 OK\r\n\r\n");
	} else {
		r = snprintf(sortie, n, "HTTP/1.1 200 OK\r\n" ENTETES_COMMUNS "Connection: close\r\n%s" FLUX_CACHE "\r\n", date,
			     rover ? "Content-Type: gnss/data\r\n" : "");
	}
	return ecrit(r, n);
}

[[nodiscard]] bool reponse_sourcetable_corps(const struct sourcetable *st, reponse_vivant vivant, void *contexte,
					     char **sortie, size_t *longueur)
{
	*sortie = nullptr;
	*longueur = 0;
	static const char fin[] = "ENDSOURCETABLE\r\n";
	size_t corps = sizeof fin - 1;
	bool ok = true;
	for (size_t k = 0; k < st->nb_entete; k++) {
		ok = ok && !ckd_add(&corps, corps, strlen(st->entete[k]) + 2);
	}
	// Bases listées : décidé une fois (la taille calculée et les lignes copiées vont ensemble).
	size_t listees = 0;
	for (size_t k = 0; k < st->nb_str; k++) {
		const struct str_entree *e = &st->str[k];
		if (e->virtuel || vivant(e->mountpoint, contexte)) {
			ok = ok && !ckd_add(&corps, corps, e->longueur + 2);
			listees++;
		}
	}
	size_t taille;
	if (!ok || ckd_add(&taille, corps, (size_t)1)) {
		return false;
	}
	char *t = malloc(taille);
	if (t == nullptr) {
		return false;
	}
	char *p = t;
	for (size_t k = 0; k < st->nb_entete; k++) {
		size_t l = strlen(st->entete[k]);
		memcpy(p, st->entete[k], l);
		p += l;
		*p++ = '\r';
		*p++ = '\n';
	}
	for (size_t k = 0; k < st->nb_str && listees > 0; k++) {
		const struct str_entree *e = &st->str[k];
		if (e->virtuel || vivant(e->mountpoint, contexte)) {
			memcpy(p, e->ligne, e->longueur);
			p += e->longueur;
			*p++ = '\r';
			*p++ = '\n';
			listees--;
		}
	}
	memcpy(p, fin, sizeof fin - 1);
	p += sizeof fin - 1;
	*p = '\0';
	*sortie = t;
	*longueur = (size_t)(p - t);
	return true;
}

[[nodiscard]] size_t reponse_sourcetable_tete(enum reponse_forme forme, const char *date, size_t corps, char *sortie,
					     size_t n)
{
	int r = snprintf(sortie, n,
			 "%s\r\n" ENTETES_COMMUNS "Content-Length: %zu\r\nContent-Type: %s\r\nConnection: close\r\n\r\n",
			 forme == FORME_NTRIP1 ? "SOURCETABLE 200 OK" : "HTTP/1.1 200 OK", date, corps,
			 forme == FORME_NTRIP2 ? "gnss/sourcetable" : "text/plain");
	return ecrit(r, n);
}
