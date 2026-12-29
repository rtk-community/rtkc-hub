/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Adresse d'une IA saisie par un administrateur : voir ai_adresse.h. */
#include <event2/http.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ai_adresse.h"
#include "maj_adresse.h"
#include "notify.h"

/* ------------------------------------------------------------------ forme */

static void origine(mh_ai_adresse *a)
{
	bool v6 = strchr(a->hote, ':') != nullptr;
	snprintf(a->origine, sizeof a->origine, v6 ? "%s://[%s]:%u" : "%s://%s:%u", a->http ? "http" : "https", a->hote,
		 (unsigned)a->port);
}

static const char *raison(enum mh_maj_adr_code c)
{
	switch (c) {
	case MH_MAJ_ADR_VIDE:
		return "vide";
	case MH_MAJ_ADR_IDENTIFIANT:
		return "identifiant";
	case MH_MAJ_ADR_PRIVE:
		return "privee";
	case MH_MAJ_ADR_HOTE_INTERDIT:
	case MH_MAJ_ADR_BOUCLE:
		return "interdite";
	default:
		return "forme";
	}
}

static bool finit_par(const char *s, const char *fin)
{
	size_t n = strlen(s), f = strlen(fin);
	return n >= f && !strcmp(s + n - f, fin);
}

const char *mh_ai_adresse_analyser(const char *s, size_t n, bool reseau, bool essai, mh_ai_adresse *out)
{
	*out = (mh_ai_adresse){0};
	while (n > 0 && (s[0] == ' ' || s[0] == '\t')) {
		s++;
		n--;
	}
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '/'))
		n--;
	if (n == 0)
		return "vide";
	bool http = n > 7 && !strncasecmp(s, "http://", 7);
	if (n > MH_MAJ_ADR_MAX)
		return "forme";
	/* même analyse que les adresses de mises à jour, qui ne connaît que https */
	char t[MH_MAJ_ADR_MAX + 8];
	int tl = http ? snprintf(t, sizeof t, "https://%.*s", (int)(n - 7), s + 7) : snprintf(t, sizeof t, "%.*s", (int)n, s);
	if (tl <= 0 || (size_t)tl != (http ? n + 1 : n))
		return "forme"; /* un octet nul coupe le texte */
	struct mh_maj_adresse a;
	enum mh_maj_adr_code c = mh_maj_adresse_analyser(
		t, (size_t)tl, (reseau ? MH_MAJ_ADR_RESEAU_PRIVE : 0) | (essai ? MH_MAJ_ADR_BOUCLE_LOCALE : 0), &a);
	if (c != MH_MAJ_ADR_OK)
		return raison(c);
	bool boucle = !strncmp(a.hote, "127.", 4);
	if (http && !reseau && !(essai && boucle))
		return "https";
	/* port écrit ? (sinon celui du schéma) */
	const char *aut = t + 8, *barre = strchr(aut, '/'), *croch = strchr(aut, ']');
	const char *dp = strchr(croch && (!barre || croch < barre) ? croch : aut, ':');
	bool port_ecrit = dp && (!barre || dp < barre);
	out->http = http;
	out->port = port_ecrit || !http ? a.port : 80;
	snprintf(out->hote, sizeof out->hote, "%s", a.hote);
	if (a.genre != MH_MAJ_ADR_NOM) {
		unsigned char ip[16];
		size_t il;
		mh_ai_filtre f = {.reseau = reseau, .essai = essai};
		if (!mh_ip_parse(a.hote, strlen(a.hote), ip, &il))
			return "forme";
		if (!mh_ai_ip_permise(ip, il, &f))
			return reseau && mh_ip_publique(ip, il) ? "publique" : "interdite";
	}
	origine(out);
	char chemin[MH_MAJ_ADR_MAX];
	snprintf(chemin, sizeof chemin, "%s", a.chemin);
	/* jusqu'au bout, même répétée : l'adresse gardée doit se relire à l'identique (fuzz_ai_adresse) */
	for (;;) {
		size_t cl = strlen(chemin);
		if (cl > 0 && chemin[cl - 1] == '/')
			chemin[cl - 1] = '\0';
		if (!finit_par(chemin, "/chat/completions"))
			break;
		chemin[strlen(chemin) - strlen("/chat/completions")] = '\0';
	}
	bool v6 = a.genre == MH_MAJ_ADR_IPV6;
	bool defaut = out->port == (http ? 80 : 443);
	char pt[8] = "";
	if (!defaut)
		snprintf(pt, sizeof pt, ":%u", (unsigned)out->port);
	int bl = snprintf(out->base, sizeof out->base, "%s://%s%s%s%s%s", http ? "http" : "https", v6 ? "[" : "", out->hote,
			  v6 ? "]" : "", pt, chemin[0] ? chemin : "/v1");
	if (bl < 0 || (size_t)bl >= sizeof out->base)
		return "forme";
	return nullptr;
}

void mh_ai_url_afficher(const char *url, mh_buf *out)
{
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(url, 0);
	const char *sc = u ? evhttp_uri_get_scheme(u) : nullptr, *h = u ? evhttp_uri_get_host(u) : nullptr;
	if (!sc || !h) {
		mh_buf_puts(out, url);
		/* evhttp_uri_free ne tolère pas un pointeur nul (adresse illisible) : P-05. */
		if (u)
			evhttp_uri_free(u);
		return;
	}
	for (const char *p = sc; *p; p++)
		mh_buf_putc(out, (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p));
	mh_buf_puts(out, "://");
	bool v6 = h[0] != '[' && strchr(h, ':') != nullptr; /* libevent garde les crochets écrits */
	if (v6)
		mh_buf_putc(out, '[');
	for (const char *p = h; *p; p++)
		mh_buf_putc(out, (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p));
	if (v6)
		mh_buf_putc(out, ']');
	int port = evhttp_uri_get_port(u);
	bool dflt = (!strcasecmp(sc, "http") && port == 80) || (!strcasecmp(sc, "https") && port == 443);
	if (port >= 0 && !dflt) {
		char pb[16];
		snprintf(pb, sizeof pb, ":%d", port);
		mh_buf_puts(out, pb);
	}
	const char *path = evhttp_uri_get_path(u), *q = evhttp_uri_get_query(u);
	mh_buf_puts(out, path && *path ? path : "/");
	if (q) {
		mh_buf_putc(out, '?');
		mh_buf_puts(out, q);
	}
	evhttp_uri_free(u);
}

bool mh_ai_adresse_fixe(const char *url, mh_ai_adresse *out)
{
	*out = (mh_ai_adresse){0};
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(url, 0);
	if (!u)
		return false;
	const char *sc = evhttp_uri_get_scheme(u), *h = evhttp_uri_get_host(u);
	bool ok = sc && h && *h && strlen(h) < sizeof out->hote && strlen(url) < sizeof out->base &&
		  (!strcasecmp(sc, "http") || !strcasecmp(sc, "https"));
	if (ok) {
		int p = evhttp_uri_get_port(u);
		out->http = !strcasecmp(sc, "http");
		out->port = (uint16_t)(p > 0 && p <= 65535 ? p : out->http ? 80 : 443);
		for (size_t i = 0; h[i]; i++)
			out->hote[i] = (char)(h[i] >= 'A' && h[i] <= 'Z' ? h[i] + 32 : h[i]);
		snprintf(out->base, sizeof out->base, "%s", url);
		for (size_t n = strlen(out->base); n > 0 && out->base[n - 1] == '/'; n--)
			out->base[n - 1] = '\0';
		origine(out);
	}
	evhttp_uri_free(u);
	return ok;
}

/* ------------------------------------------------------------------ adresses IP */

bool mh_ai_ip_permise(const unsigned char *ip, size_t len, void *arg)
{
	const mh_ai_filtre *f = arg;
	if (f->essai && len == 4 && ip[0] == 127)
		return true;
	if (mh_netlist_contains(&f->hub, ip, len))
		return false;
	if (!f->reseau)
		return mh_ip_publique(ip, len);
	if (len == 4)
		return ip[0] == 10 || (ip[0] == 172 && (ip[1] & 0xf0) == 16) || (ip[0] == 192 && ip[1] == 168);
	/* métadonnées d'un hébergeur, dans les adresses privées IPv6 */
	static const unsigned char META[16] = {0xfd, 0x00, 0x0e, 0xc2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02, 0x54};
	return len == 16 && (ip[0] & 0xfe) == 0xfc && memcmp(ip, META, 16) != 0;
}

static bool ajouter(mh_netlist *l, const unsigned char *ip, size_t len, unsigned prefixe)
{
	mh_net *v = realloc(l->v, (l->n + 1) * sizeof *v);
	if (!v)
		return false;
	l->v = v;
	mh_net *x = &v[l->n++];
	*x = (mh_net){.len = len, .prefix = prefixe};
	memcpy(x->addr, ip, len);
	return true;
}

bool mh_ai_interface(mh_netlist *l, const char *nom, const unsigned char *ip, size_t len, unsigned prefixe,
		     bool conteneur)
{
	bool pont = !strncmp(nom, "docker", 6) || !strncmp(nom, "br-", 3) || !strncmp(nom, "veth", 4) ||
		    !strncmp(nom, "podman", 6) || !strncmp(nom, "cni", 3);
	return ajouter(l, ip, len, pont || conteneur ? prefixe : (unsigned)len * 8);
}

static unsigned prefixe_de(const unsigned char *m, size_t len)
{
	unsigned p = 0;
	for (size_t i = 0; i < len; i++)
		for (unsigned b = 0x80; b; b >>= 1) {
			if (!(m[i] & b))
				return p;
			p++;
		}
	return p;
}

/* Octets d'une adresse IPv4 ou IPv6 ; 0 pour une autre famille. */
static size_t octets(const struct sockaddr *sa, unsigned char out[16])
{
	if (sa && sa->sa_family == AF_INET) {
		memcpy(out, &((const struct sockaddr_in *)(const void *)sa)->sin_addr, 4);
		return 4;
	}
	if (sa && sa->sa_family == AF_INET6) {
		memcpy(out, &((const struct sockaddr_in6 *)(const void *)sa)->sin6_addr, 16);
		return 16;
	}
	return 0;
}

/* Un serveur du hub réglé par son nom : toutes ses adresses. Sans réponse, rien à ajouter. */
static bool serveur_du_hub(mh_netlist *l, const char *hote)
{
	struct addrinfo hints = {.ai_socktype = SOCK_STREAM}, *res = nullptr;
	if (!hote || !*hote || *hote == '/' || getaddrinfo(hote, nullptr, &hints, &res) != 0)
		return true;
	bool ok = true;
	for (struct addrinfo *p = res; p && ok; p = p->ai_next) {
		unsigned char ip[16];
		size_t n = octets(p->ai_addr, ip);
		if (n)
			ok = ajouter(l, ip, n, (unsigned)n * 8);
	}
	freeaddrinfo(res);
	return ok;
}

int mh_ai_reseaux_du_hub(const mh_config *cfg, mh_ai_filtre *f)
{
	struct ifaddrs *ifs = nullptr;
	if (getifaddrs(&ifs) != 0)
		return -1;
	/* Un conteneur sur le réseau du serveur (network_mode: host) voit le vrai réseau local : ses ponts
	 * le trahissent, et seul leur réseau est alors refusé en entier. */
	bool conteneur = access("/.dockerenv", F_OK) == 0 || access("/run/.containerenv", F_OK) == 0 ||
			 getenv("KUBERNETES_SERVICE_HOST") != nullptr;
	for (const struct ifaddrs *i = ifs; i; i = i->ifa_next)
		if (!strncmp(i->ifa_name, "docker", 6) || !strncmp(i->ifa_name, "br-", 3))
			conteneur = false;
	bool ok = true;
	for (const struct ifaddrs *i = ifs; i && ok; i = i->ifa_next) {
		unsigned char ip[16], m[16];
		size_t n = octets(i->ifa_addr, ip);
		if (!n || (i->ifa_flags & IFF_LOOPBACK))
			continue;
		size_t mn = octets(i->ifa_netmask, m);
		ok = mh_ai_interface(&f->hub, i->ifa_name, ip, n, mn == n ? prefixe_de(m, n) : (unsigned)n * 8, conteneur);
	}
	freeifaddrs(ifs);
	ok = ok && serveur_du_hub(&f->hub, cfg->caster_host);
	struct evhttp_uri *u = cfg->database_url ? evhttp_uri_parse_with_flags(cfg->database_url, EVHTTP_URI_NONCONFORMANT)
						 : nullptr;
	if (u) {
		ok = ok && serveur_du_hub(&f->hub, evhttp_uri_get_host(u));
		evhttp_uri_free(u);
	}
	return ok ? 0 : -1;
}
