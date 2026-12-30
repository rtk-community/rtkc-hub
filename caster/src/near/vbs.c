// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Aiguillage VBS : voir vbs.h.

#define _POSIX_C_SOURCE 200809L

#include "near/vbs.h"
#include "rtcm/decoupe.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define ALTITUDE_MAX 99999999.0

[[nodiscard]] bool vbs_dans_fenetre(float distance_m, double min_km, double max_km)
{
	double d = (double)distance_m;
	return d >= min_km * 1000 && d <= max_km * 1000;
}

[[nodiscard]] bool vbs_hors_fenetre(float distance_m, double min_km, double max_km, double hysteresis_m)
{
	double d = (double)distance_m;
	return d < min_km * 1000 - hysteresis_m || d > max_km * 1000 + hysteresis_m || isnan(d);
}

[[nodiscard]] bool vbs_chemin(struct near_position p, const struct gga *g, uint64_t rover, unsigned int essai,
			      char *sortie, size_t n)
{
	double alt = g != nullptr && g->altitude_lue ? g->altitude + g->ondulation : 0.0;
	if (!isfinite(alt)) {
		alt = 0.0;
	}
	alt = alt > ALTITUDE_MAX ? ALTITUDE_MAX : (alt < -ALTITUDE_MAX ? -ALTITUDE_MAX : alt);
	int r = snprintf(sortie, n, "/%f/%f/%.1f?c=%llu.%u", (double)p.lat, (double)p.lon, alt, (unsigned long long)rover,
			 essai);
	return r > 0 && (size_t)r < n;
}

[[nodiscard]] size_t vbs_requete(const char *chemin, const char *hote, uint16_t port, char *sortie, size_t n)
{
	bool ipv6 = false;
	if (hote == nullptr || hote[0] == '\0' || strlen(hote) > 253) {
		return 0;
	}
	for (const char *h = hote; *h != '\0'; h++) {
		char o = *h;
		if (!((o >= 'a' && o <= 'z') || (o >= 'A' && o <= 'Z') || (o >= '0' && o <= '9') || o == '.' || o == '-' ||
		      o == '_' || o == ':')) {
			return 0; // rien qui puisse couper la requête (CR, LF, espace…)
		}
		ipv6 = ipv6 || o == ':';
	}
	int r = snprintf(sortie, n,
			 "GET %s HTTP/1.1\r\n"
			 "Host: %s%s%s:%u\r\n"
			 "User-Agent: NTRIP RTK Community Client 0.8.1\r\n"
			 "Content-Length: 0\r\n"
			 "Connection: close\r\n"
			 "Ntrip-Version: Ntrip/2.0\r\n"
			 "\r\n",
			 chemin, ipv6 ? "[" : "", hote, ipv6 ? "]" : "", (unsigned int)port);
	return r > 0 && (size_t)r < n ? (size_t)r : 0;
}

void vbs_reponse_init(struct vbs_reponse *r)
{
	*r = (struct vbs_reponse){0};
}

// « HTTP/1.x NNN … » ou « ICY NNN … » : le code, ou -1.
[[nodiscard]] static int statut(const char *l, size_t n)
{
	size_t p;
	if (n >= 9 && memcmp(l, "HTTP/1.", 7) == 0 && l[7] >= '0' && l[7] <= '9' && l[8] == ' ') {
		p = 9;
	} else if (n >= 4 && memcmp(l, "ICY ", 4) == 0) {
		p = 4;
	} else {
		return -1;
	}
	if (n < p + 3 || (n > p + 3 && l[p + 3] != ' ')) {
		return -1;
	}
	int code = 0;
	for (size_t k = p; k < p + 3; k++) {
		if (l[k] < '0' || l[k] > '9') {
			return -1;
		}
		code = code * 10 + (l[k] - '0');
	}
	return code >= 100 ? code : -1;
}

// En-tête « Transfer-Encoding: …chunked… » (nom sans tenir compte de la casse).
static void entete(struct vbs_reponse *r, const char *l, size_t n)
{
	static const char nom[] = "transfer-encoding:";
	size_t ln = sizeof nom - 1;
	if (n < ln || strncasecmp(l, nom, ln) != 0) {
		return;
	}
	for (size_t k = ln; k + 7 <= n; k++) {
		if (strncasecmp(l + k, "chunked", 7) == 0) {
			r->chunked = true;
			return;
		}
	}
}

[[nodiscard]] enum vbs_lecture vbs_reponse_avancer(struct vbs_reponse *r, const unsigned char *octets, size_t n,
						   size_t *pris)
{
	*pris = 0;
	while (*pris < n) {
		// Un caster NTRIP 1 peut commencer le RTCM 3 juste après le statut.
		// Laisser sa première trame entière au relais, même si elle arrive seule.
		if (r->icy && r->lignes == 0 && r->n == 0 && octets[*pris] == RTCM_PREAMBULE) {
			return VBS_FLUX;
		}
		char o = (char)octets[(*pris)++];
		r->total++;
		if (r->total > VBS_ENTETES_MAX) {
			return VBS_ILLISIBLE;
		}
		if (o != '\n') {
			if (r->n >= sizeof r->ligne) {
				return VBS_ILLISIBLE;
			}
			r->ligne[r->n++] = o;
			continue;
		}
		size_t l = r->n;
		if (l > 0 && r->ligne[l - 1] == '\r') {
			l--;
		}
		r->n = 0;
		if (!r->statut_lu) {
			int code = statut(r->ligne, l);
			if (code < 0) {
				return VBS_ILLISIBLE;
			}
			r->statut_lu = true;
			r->icy = l >= 4 && memcmp(r->ligne, "ICY ", 4) == 0;
			r->code = code;
			if (code != 200) {
				return VBS_REFUS;
			}
			continue;
		}
		if (l == 0) {
			return VBS_FLUX;
		}
		if (++r->lignes > VBS_LIGNES_MAX) {
			return VBS_ILLISIBLE;
		}
		entete(r, r->ligne, l);
	}
	return VBS_ATTENTE;
}
