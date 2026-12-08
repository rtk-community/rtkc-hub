// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Sortie GELF 1.1 des événements : voir gelf.h et docs/extensions/historique-gelf.md § 2.
// Format GELF 1.1 d'après sa documentation publique (Graylog) : objet JSON, champs « version »,
// « host », « short_message » obligatoires, « timestamp » et « level » facultatifs, champs
// additionnels préfixés de « _ » (« _id » interdit), en UDP un message par datagramme.

#define _POSIX_C_SOURCE 200809L

#include "evt/gelf.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum {
	CLE_MAX = 64,          // octets d'un nom de champ (ceux des événements sont bien plus courts)
	LISTE_MAX = 256,       // octets d'une liste jointe (fichiers_gardes : cinq noms courts)
	SYSLOG_WARNING = 4,
	SYSLOG_NOTICE = 5,
	SYSLOG_INFO = 6,
};

[[nodiscard]] static bool lire_port(const char *t, in_port_t *port)
{
	size_t n = strlen(t);
	if (n == 0 || n > 5) {
		return false;
	}
	unsigned long v = 0;
	for (size_t k = 0; k < n; k++) {
		if (t[k] < '0' || t[k] > '9') {
			return false;
		}
		v = v * 10 + (unsigned long)(t[k] - '0');
	}
	if (v == 0 || v > 65535) {
		return false;
	}
	*port = htons((uint16_t)v);
	return true;
}

[[nodiscard]] bool gelf_adresse_lire(const char *texte, struct sockaddr_storage *sa, socklen_t *lg)
{
	size_t n = strnlen(texte, GELF_ADRESSE_MAX);
	if (n == 0 || n >= GELF_ADRESSE_MAX) {
		return false;
	}
	char ip[GELF_ADRESSE_MAX];
	const char *port;
	memset(sa, 0, sizeof *sa);
	if (texte[0] == '[') {
		const char *fin = strchr(texte, ']');
		if (fin == nullptr || fin[1] != ':') {
			return false;
		}
		size_t l = (size_t)(fin - texte - 1);
		memcpy(ip, texte + 1, l);
		ip[l] = '\0';
		port = fin + 2;
		struct sockaddr_in6 *a = (struct sockaddr_in6 *)sa;
		if (inet_pton(AF_INET6, ip, &a->sin6_addr) != 1 || !lire_port(port, &a->sin6_port)) {
			return false;
		}
		a->sin6_family = AF_INET6;
		*lg = sizeof *a;
		return true;
	}
	const char *deux = strrchr(texte, ':');
	if (deux == nullptr) {
		return false;
	}
	size_t l = (size_t)(deux - texte);
	memcpy(ip, texte, l);
	ip[l] = '\0';
	port = deux + 1;
	struct sockaddr_in *a = (struct sockaddr_in *)sa;
	if (inet_pton(AF_INET, ip, &a->sin_addr) != 1 || !lire_port(port, &a->sin_port)) {
		return false;
	}
	a->sin_family = AF_INET;
	*lg = sizeof *a;
	return true;
}

[[nodiscard]] static int niveau(const char *type)
{
	if (strcmp(type, "alerte") == 0) {
		return SYSLOG_WARNING;
	}
	if (strcmp(type, "acces.refus") == 0 || strcmp(type, "acces.ban") == 0) {
		return SYSLOG_NOTICE;
	}
	return SYSLOG_INFO;
}

// Liste de textes jointe par « , » ; nullptr si un élément n'est pas un texte ou si elle est trop
// longue.
[[nodiscard]] static json_t *joindre(const json_t *liste)
{
	char t[LISTE_MAX];
	size_t j = 0;
	size_t k;
	json_t *v;
	json_array_foreach(liste, k, v)
	{
		if (!json_is_string(v)) {
			return nullptr;
		}
		size_t l = json_string_length(v);
		if (j + l + 1 >= sizeof t) {
			return nullptr;
		}
		if (k > 0) {
			t[j++] = ',';
		}
		memcpy(t + j, json_string_value(v), l);
		j += l;
	}
	return json_stringn(t, j);
}

// Valeur GELF d'un champ d'événement (texte ou nombre) ; nullptr : champ laissé de côté.
[[nodiscard]] static json_t *valeur(json_t *v)
{
	switch (json_typeof(v)) {
	case JSON_STRING:
		return json_stringn(json_string_value(v), json_string_length(v));
	case JSON_INTEGER:
		return json_integer(json_integer_value(v));
	case JSON_REAL:
		return json_real(json_real_value(v));
	case JSON_TRUE:
		return json_integer(1);
	case JSON_FALSE:
		return json_integer(0);
	case JSON_ARRAY:
		return joindre(v);
	default:
		return nullptr;
	}
}

[[nodiscard]] static bool poser(json_t *o, const char *cle, json_t *v)
{
	return v != nullptr && json_object_set_new(o, cle, v) == 0;
}

[[nodiscard]] bool gelf_construire(const char *evenement, size_t n, const char *hote, int64_t unix_ms, char *sortie,
				   size_t taille, size_t *lg)
{
	*lg = 0;
	json_error_t e;
	json_t *src = json_loadb(evenement, n, JSON_REJECT_DUPLICATES, &e);
	json_t *g = json_object();
	bool ok = src != nullptr && g != nullptr && json_is_object(src);
	const char *type = ok ? json_string_value(json_object_get(src, "type")) : nullptr;
	const char *raison = ok ? json_string_value(json_object_get(src, "reason_code")) : nullptr;
	ok = ok && type != nullptr && raison != nullptr;
	char court[CLE_MAX * 2];
	if (ok) {
		int r = snprintf(court, sizeof court, "%s %s", type, raison);
		ok = r > 0 && (size_t)r < sizeof court;
	}
	ok = ok && poser(g, "version", json_string("1.1")) && poser(g, "host", json_string(hote)) &&
	     poser(g, "short_message", json_string(court)) &&
	     poser(g, "timestamp", json_real((double)unix_ms / 1000.0)) && poser(g, "level", json_integer(niveau(type)));
	if (ok) {
		const char *cle;
		json_t *v;
		json_object_foreach(src, cle, v)
		{
			char nom[CLE_MAX + 2];
			int r = snprintf(nom, sizeof nom, "_%s", cle);
			if (r <= 0 || (size_t)r >= sizeof nom || strcmp(nom, "_id") == 0) {
				continue; // « _id » est réservé par GELF ; aucun événement n'a de champ « id »
			}
			json_t *x = valeur(v);
			if (x != nullptr && json_object_set_new(g, nom, x) != 0) {
				ok = false;
				break;
			}
		}
	}
	if (ok) {
		// 13 chiffres significatifs : secondes Unix (10) et millisecondes (3).
		size_t t = json_dumpb(g, sortie, taille, JSON_COMPACT | JSON_ENSURE_ASCII | JSON_REAL_PRECISION(13));
		ok = t > 0 && t <= taille;
		*lg = ok ? t : 0;
	}
	json_decref(src);
	json_decref(g);
	return ok;
}

[[nodiscard]] bool gelf_ouvrir(struct gelf *g, const char *adresse, struct erreur *err)
{
	*g = (struct gelf){.fd = -1};
	if (!gelf_adresse_lire(adresse, &g->dest, &g->lg_dest)) {
		erreur_fixer(err, 0, "adresse illisible");
		return false;
	}
	snprintf(g->texte, sizeof g->texte, "%s", adresse);
	int fd = socket(g->dest.ss_family, SOCK_DGRAM, 0);
	if (fd < 0) {
		erreur_fixer(err, 0, "socket : %s", strerror(errno));
		return false;
	}
	int f = fcntl(fd, F_GETFL);
	if (f < 0 || fcntl(fd, F_SETFL, f | O_NONBLOCK) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
		erreur_fixer(err, 0, "fcntl : %s", strerror(errno));
		close(fd);
		return false;
	}
	g->fd = fd;
	return true;
}

[[nodiscard]] bool gelf_envoyer(struct gelf *g, const char *evenement, size_t n, const char *hote, int64_t unix_ms)
{
	char m[GELF_TAILLE_MAX];
	size_t lg;
	if (g->fd < 0 || !gelf_construire(evenement, n, hote, unix_ms, m, sizeof m, &lg)) {
		g->jetes++;
		return false;
	}
	// Non bloquant : file d'envoi pleine (EAGAIN), destination injoignable… le message est jeté.
	ssize_t w = sendto(g->fd, m, lg, 0, (const struct sockaddr *)&g->dest, g->lg_dest);
	if (w != (ssize_t)lg) {
		g->jetes++;
		return false;
	}
	g->envoyes++;
	return true;
}

void gelf_fermer(struct gelf *g)
{
	if (g->fd >= 0) {
		close(g->fd);
	}
	*g = (struct gelf){.fd = -1};
}
