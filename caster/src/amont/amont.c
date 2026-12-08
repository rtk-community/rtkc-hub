// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Relais amont, fonctions pures : voir amont.h.

#define _POSIX_C_SOURCE 200809L

#include "amont/amont.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

// ---------------------------------------------------------------------------------------------
// Identifiants

[[nodiscard]] static char *copier_secret(const char *t, size_t n)
{
	size_t taille;
	char *c = ckd_add(&taille, n, (size_t)1) ? nullptr : malloc(taille);
	if (c != nullptr) {
		memcpy(c, t, n);
		c[n] = '\0';
	}
	return c;
}

static void liberer_secret(char **p)
{
	if (*p != nullptr) {
		OPENSSL_cleanse(*p, strlen(*p));
		free(*p);
		*p = nullptr;
	}
}

void amont_identifiants_liberer(struct amont_identifiants *id)
{
	liberer_secret(&id->utilisateur);
	liberer_secret(&id->mdp);
}

[[nodiscard]] bool amont_identifiants_egaux(const struct amont_identifiants *a, const struct amont_identifiants *b)
{
	bool va = a->utilisateur == nullptr;
	bool vb = b->utilisateur == nullptr;
	if (va || vb) {
		return va && vb;
	}
	return strcmp(a->utilisateur, b->utilisateur) == 0 && strcmp(a->mdp, b->mdp) == 0;
}

[[nodiscard]] bool amont_identifiants_lire_texte(const char *texte, size_t n, struct amont_identifiants *id,
						 struct erreur *err)
{
	*id = (struct amont_identifiants){};
	erreur_effacer(err);
	if (n > 0 && texte[n - 1] == '\n') {
		n--;
	}
	if (n > 0 && texte[n - 1] == '\r') {
		n--;
	}
	const char *dp = n > 0 ? memchr(texte, ':', n) : nullptr;
	if (dp == nullptr || dp == texte) {
		erreur_fixer(err, 1, "une ligne « utilisateur:mot de passe » attendue");
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		unsigned char o = (unsigned char)texte[k];
		if (o < 0x20 || o == 0x7f) {
			erreur_fixer(err, 1, "caractère de contrôle (une seule ligne attendue)");
			return false;
		}
	}
	size_t lu = (size_t)(dp - texte);
	id->utilisateur = copier_secret(texte, lu);
	id->mdp = copier_secret(dp + 1, n - lu - 1);
	if (id->utilisateur == nullptr || id->mdp == nullptr) {
		amont_identifiants_liberer(id);
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	return true;
}

[[nodiscard]] bool amont_identifiants_lire(const char *chemin, struct amont_identifiants *id, struct erreur *err)
{
	*id = (struct amont_identifiants){};
	erreur_effacer(err);
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		erreur_fixer(err, 0, "ouverture impossible : %s", strerror(errno));
		return false;
	}
	struct stat st;
	char t[AMONT_IDENTIFIANTS_MAX + 1];
	size_t total = 0;
	bool ok = false;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		erreur_fixer(err, 0, "pas un fichier ordinaire");
	} else if (st.st_uid != geteuid() || ((st.st_mode & 07777) != 0600 && (st.st_mode & 07777) != 0400)) {
		erreur_fixer(err, 0, "doit appartenir à l'utilisateur du caster, droits 0600 ou 0400");
	} else {
		ssize_t lu;
		do {
			lu = read(fd, t + total, sizeof t - total);
			if (lu > 0) {
				total += (size_t)lu;
			}
		} while ((lu > 0 && total < sizeof t) || (lu < 0 && errno == EINTR));
		if (lu < 0) {
			erreur_fixer(err, 0, "lecture impossible : %s", strerror(errno));
		} else if (total > AMONT_IDENTIFIANTS_MAX) {
			erreur_fixer(err, 0, "fichier trop gros");
		} else {
			ok = amont_identifiants_lire_texte(t, total, id, err);
		}
	}
	OPENSSL_cleanse(t, sizeof t);
	(void)close(fd);
	return ok;
}

// ---------------------------------------------------------------------------------------------
// Requête

[[nodiscard]] static bool hote_admis(const char *h, bool *ipv6)
{
	*ipv6 = false;
	size_t n = h != nullptr ? strlen(h) : 0;
	if (n == 0 || n > 253) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		char o = h[k];
		if (!((o >= 'a' && o <= 'z') || (o >= 'A' && o <= 'Z') || (o >= '0' && o <= '9') || o == '.' || o == '-' ||
		      o == '_' || o == ':')) {
			return false; // rien qui puisse couper la requête (CR, LF, espace…)
		}
		*ipv6 = *ipv6 || o == ':';
	}
	return true;
}

[[nodiscard]] static bool montage_admis(const char *m)
{
	size_t n = m != nullptr ? strlen(m) : 0;
	if (n == 0 || n > 100) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		char o = m[k];
		if (!((o >= 'a' && o <= 'z') || (o >= 'A' && o <= 'Z') || (o >= '0' && o <= '9') || o == '.' || o == '-' ||
		      o == '_')) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] static bool texte_sans_controle(const char *t)
{
	for (; *t != '\0'; t++) {
		unsigned char o = (unsigned char)*t;
		if (o < 0x20 || o == 0x7f) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] static bool jeton_admis(const char *j)
{
	size_t n = strlen(j);
	if (n == 0 || n >= AMONT_JETON_TEXTE) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		if (!((j[k] >= '0' && j[k] <= '9') || (j[k] >= 'a' && j[k] <= 'f'))) {
			return false;
		}
	}
	return true;
}

// Ajoute « Authorization: Basic base64(u:p)\r\n » à `sortie` (place `reste`) ; rend les octets
// écrits, 0 si la place manque. Les copies de travail sont effacées.
[[nodiscard]] static size_t ecrire_basic(const struct amont_identifiants *id, char *sortie, size_t reste)
{
	size_t lu = strlen(id->utilisateur);
	size_t lp = strlen(id->mdp);
	size_t clair;
	size_t code;
	if (ckd_add(&clair, lu, lp) || ckd_add(&clair, clair, (size_t)1) || clair > AMONT_IDENTIFIANTS_MAX) {
		return 0;
	}
	code = 4 * ((clair + 2) / 3);
	static const char tete[] = "Authorization: Basic ";
	size_t total = sizeof tete - 1 + code + 2;
	if (total >= reste) {
		return 0;
	}
	unsigned char paire[AMONT_IDENTIFIANTS_MAX + 1];
	memcpy(paire, id->utilisateur, lu);
	paire[lu] = ':';
	memcpy(paire + lu + 1, id->mdp, lp);
	memcpy(sortie, tete, sizeof tete - 1);
	// EVP_EncodeBlock écrit `code` octets et un octet nul (place vérifiée : total < reste).
	int e = EVP_EncodeBlock((unsigned char *)sortie + sizeof tete - 1, paire, (int)clair);
	OPENSSL_cleanse(paire, sizeof paire);
	if (e < 0 || (size_t)e != code) {
		return 0;
	}
	memcpy(sortie + sizeof tete - 1 + code, "\r\n", 2);
	return total;
}

[[nodiscard]] size_t amont_requete(const struct amont_demande *d, char *sortie, size_t n)
{
	bool ipv6;
	if (n == 0 || !hote_admis(d->hote, &ipv6) || !montage_admis(d->montage) || (d->version != 1 && d->version != 2)) {
		return 0;
	}
	bool avec_id = d->id != nullptr && d->id->utilisateur != nullptr && d->id->mdp != nullptr;
	if (avec_id && (!texte_sans_controle(d->id->utilisateur) || !texte_sans_controle(d->id->mdp) ||
			strchr(d->id->utilisateur, ':') != nullptr)) {
		return 0;
	}
	if (d->jeton != nullptr && !jeton_admis(d->jeton)) {
		return 0;
	}
	int r;
	if (d->version == 2) {
		r = snprintf(sortie, n,
			     "GET /%s HTTP/1.1\r\n"
			     "Host: %s%s%s:%u\r\n"
			     "User-Agent: NTRIP RTK Community Client 0.8.1\r\n"
			     "Ntrip-Version: Ntrip/2.0\r\n"
			     "Connection: close\r\n",
			     d->montage, ipv6 ? "[" : "", d->hote, ipv6 ? "]" : "", (unsigned int)d->port);
	} else {
		r = snprintf(sortie, n,
			     "GET /%s HTTP/1.0\r\n"
			     "Host: %s%s%s:%u\r\n"
			     "User-Agent: NTRIP RTK Community Client 0.8.1\r\n",
			     d->montage, ipv6 ? "[" : "", d->hote, ipv6 ? "]" : "", (unsigned int)d->port);
	}
	if (r <= 0 || (size_t)r >= n) {
		OPENSSL_cleanse(sortie, n);
		return 0;
	}
	size_t l = (size_t)r;
	if (d->jeton != nullptr) {
		r = snprintf(sortie + l, n - l, AMONT_ENTETE_JETON ": %s\r\n", d->jeton);
		if (r <= 0 || (size_t)r >= n - l) {
			OPENSSL_cleanse(sortie, n);
			return 0;
		}
		l += (size_t)r;
	}
	if (avec_id) {
		size_t b = ecrire_basic(d->id, sortie + l, n - l);
		if (b == 0) {
			OPENSSL_cleanse(sortie, n);
			return 0;
		}
		l += b;
	}
	if (n - l < 3) {
		OPENSSL_cleanse(sortie, n);
		return 0;
	}
	memcpy(sortie + l, "\r\n", 3);
	return l + 2;
}

// ---------------------------------------------------------------------------------------------
// GGA

// « DDMM.MMMMM » (largeur des degrés : 2 ou 3) depuis la valeur absolue en degrés.
[[nodiscard]] static bool coordonnee(double v, int largeur, char *sortie, size_t n)
{
	// En cent-millièmes de minute, arrondi une fois : jamais « 60.00000 » minutes.
	double u = round(fabs(v) * 60.0 * 100000.0);
	if (!(u >= 0.0 && u <= 180.0 * 60.0 * 100000.0)) {
		return false;
	}
	long long t = (long long)u;
	long long degres = t / 6000000;
	long long reste = t % 6000000;
	int r = snprintf(sortie, n, "%0*lld%02lld.%05lld", largeur, degres, reste / 100000, reste % 100000);
	return r > 0 && (size_t)r < n;
}

[[nodiscard]] size_t amont_gga(double lat, double lon, double alt, time_t t, char *sortie, size_t n)
{
	if (!isfinite(lat) || !isfinite(lon) || !isfinite(alt) || lat < -90.0 || lat > 90.0 || lon < -180.0 ||
	    lon > 180.0 || alt < -99999.0 || alt > 99999.0) {
		return 0;
	}
	struct tm h;
	if (gmtime_r(&t, &h) == nullptr) {
		return 0;
	}
	char la[16];
	char lo[16];
	if (!coordonnee(lat, 2, la, sizeof la) || !coordonnee(lon, 3, lo, sizeof lo)) {
		return 0;
	}
	char corps[AMONT_GGA_MAX];
	int r = snprintf(corps, sizeof corps, "GPGGA,%02d%02d%02d.00,%s,%c,%s,%c,1,12,1.0,%.1f,M,0.0,M,,", h.tm_hour,
			 h.tm_min, h.tm_sec, la, lat < 0 ? 'S' : 'N', lo, lon < 0 ? 'W' : 'E', alt);
	if (r <= 0 || (size_t)r >= sizeof corps) {
		return 0;
	}
	unsigned int somme = 0;
	for (int k = 0; k < r; k++) {
		somme ^= (unsigned char)corps[k];
	}
	int s = snprintf(sortie, n, "$%s*%02X\r\n", corps, somme);
	return s > 0 && (size_t)s < n ? (size_t)s : 0;
}

// ---------------------------------------------------------------------------------------------
// Attente

[[nodiscard]] int64_t amont_attente_s(unsigned int echecs, int64_t min_s, int64_t max_s)
{
	if (min_s < 1) {
		min_s = 1;
	}
	if (max_s < min_s) {
		max_s = min_s;
	}
	int64_t a = min_s;
	for (unsigned int k = 1; k < echecs && a < max_s; k++) {
		if (ckd_mul(&a, a, (int64_t)2)) {
			return max_s;
		}
	}
	return a < max_s ? a : max_s;
}

// ---------------------------------------------------------------------------------------------
// Réponse

void amont_reponse_init(struct amont_reponse *r)
{
	*r = (struct amont_reponse){0};
}

// « HTTP/1.x NNN … » ou « ICY NNN … » : le code (et `*icy`), -2 pour « SOURCETABLE 200 », -1 sinon.
[[nodiscard]] static int statut(const char *l, size_t n, bool *icy)
{
	*icy = false;
	size_t p;
	if (n >= 15 && memcmp(l, "SOURCETABLE 200", 15) == 0) {
		return -2;
	}
	if (n >= 9 && memcmp(l, "HTTP/1.", 7) == 0 && l[7] >= '0' && l[7] <= '9' && l[8] == ' ') {
		p = 9;
	} else if (n >= 4 && memcmp(l, "ICY ", 4) == 0) {
		p = 4;
		*icy = true;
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

// Valeur de l'en-tête `nom` (« nom: », casse indifférente), sans les blancs de tête ; nullptr si
// la ligne est un autre en-tête. `*lv` : longueur de la valeur.
[[nodiscard]] static const char *valeur(const char *l, size_t n, const char *nom, size_t *lv)
{
	size_t ln = strlen(nom);
	if (n <= ln || strncasecmp(l, nom, ln) != 0 || l[ln] != ':') {
		return nullptr;
	}
	size_t k = ln + 1;
	while (k < n && (l[k] == ' ' || l[k] == '\t')) {
		k++;
	}
	*lv = n - k;
	return l + k;
}

[[nodiscard]] static bool contient(const char *v, size_t n, const char *mot)
{
	size_t lm = strlen(mot);
	for (size_t k = 0; k + lm <= n; k++) {
		if (strncasecmp(v + k, mot, lm) == 0) {
			return true;
		}
	}
	return false;
}

static void entete(struct amont_reponse *r, const char *l, size_t n)
{
	size_t lv;
	const char *v = valeur(l, n, "transfer-encoding", &lv);
	if (v != nullptr && !r->icy && contient(v, lv, "chunked")) {
		r->chunked = true;
	}
	v = valeur(l, n, "content-type", &lv);
	if (v != nullptr && contient(v, lv, "sourcetable")) {
		r->table = true;
	}
}

[[nodiscard]] enum amont_lecture amont_reponse_avancer(struct amont_reponse *r, const unsigned char *octets,
						       size_t n, size_t *pris)
{
	*pris = 0;
	while (*pris < n) {
		unsigned char o = octets[*pris];
		if (r->etape == 2) {
			// Juste après « ICY 200 OK » : une ligne vide, des en-têtes (« Nom: », nom de
			// lettres, chiffres et « - » commencé par une lettre), ou directement le flux (RTCM 3
			// commence par 0xD3 ; RTCM 2 par 0x66, « f », sans fin de ligne). Les octets lus avant
			// de savoir restent dans `ligne` ; si c'est le flux, ils en sont le début (`prefixe`).
			bool lettre = (o >= 'A' && o <= 'Z') || (o >= 'a' && o <= 'z');
			bool nom = lettre || (r->n > 0 && ((o >= '0' && o <= '9') || o == '-'));
			if ((r->n == 0 && (o == '\r' || o == '\n')) || (r->n > 0 && o == ':')) {
				r->etape = 3; // ligne vide, ou en-tête : lu comme les autres lignes
			} else if (nom && r->n < AMONT_NOM_ICY_MAX) {
				r->ligne[r->n++] = (char)o;
				(*pris)++;
				r->total++;
				continue;
			} else {
				r->prefixe = r->n;
				r->n = 0;
				return AMONT_FLUX;
			}
		}
		(*pris)++;
		r->total++;
		if (r->total > AMONT_ENTETES_MAX) {
			return AMONT_ILLISIBLE;
		}
		if (o != '\n') {
			if (r->n >= sizeof r->ligne) {
				return AMONT_ILLISIBLE;
			}
			r->ligne[r->n++] = (char)o;
			continue;
		}
		size_t l = r->n;
		if (l > 0 && r->ligne[l - 1] == '\r') {
			l--;
		}
		r->n = 0;
		if (r->etape == 0) {
			int code = statut(r->ligne, l, &r->icy);
			if (code == -2) {
				return AMONT_TABLE;
			}
			if (code < 0) {
				return AMONT_ILLISIBLE;
			}
			r->code = code;
			if (code != 200) {
				return AMONT_REFUS;
			}
			r->etape = r->icy ? 2 : 1;
			continue;
		}
		if (l == 0) {
			return r->table ? AMONT_TABLE : AMONT_FLUX;
		}
		if (++r->lignes > AMONT_LIGNES_MAX) {
			return AMONT_ILLISIBLE;
		}
		entete(r, r->ligne, l);
	}
	return AMONT_ATTENTE;
}
