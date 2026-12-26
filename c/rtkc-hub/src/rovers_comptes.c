/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Comptes des rovers, partie pure : voir rovers_comptes.h. */
#include "rovers_comptes.h"

#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"

#include "mh_common.h"

static const char CRYPT64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

bool mh_rc_nom_ok(const char *s, size_t n)
{
	if (n == 0 || n > MH_RC_NOM_MAX)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
		      c == '_' || c == '@' || c == '+' || c == '-'))
			return false;
	}
	return true;
}

bool mh_rc_mdp_ok(const char *s, size_t n)
{
	if (n < MH_RC_MDP_MIN || n > MH_RC_MDP_MAX)
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20 || c == 0x7F)
			return false;
	}
	return true;
}

static int calculer(const char *mdp, size_t n, const char *sel, size_t sl, unsigned tours,
		    char out[MH_RC_EMPREINTE_MAX])
{
	char h[87];
	if (mh_sha512_crypt((const unsigned char *)mdp, n, (const unsigned char *)sel, sl, tours, h) != 0)
		return -1;
	int w = snprintf(out, MH_RC_EMPREINTE_MAX, "$6$rounds=%u$%.*s$%s", tours, (int)sl, sel, h);
	mh_wipe(h, sizeof h);
	return w > 0 && w < MH_RC_EMPREINTE_MAX ? 0 : -1;
}

int mh_rc_empreinte(const char *mdp, size_t n, char out[MH_RC_EMPREINTE_MAX])
{
	unsigned char a[16];
	char sel[16];
	if (RAND_bytes(a, sizeof a) != 1)
		return -1;
	for (size_t i = 0; i < sizeof sel; i++)
		sel[i] = CRYPT64[a[i] & 63];
	return calculer(mdp, n, sel, sizeof sel, MH_RC_TOURS, out);
}

int mh_rc_empreinte_service(const char *nom, const char *mdp, size_t n, char out[MH_RC_EMPREINTE_MAX])
{
	if (!nom || !mdp || !mh_rc_nom_ok(nom, strlen(nom)) || n < MH_RC_SERVICE_MDP_MIN || !mh_rc_mdp_ok(mdp, n))
		return -1;
	static const char TETE[] = "rtkc-hub rover.auth service"; /* nul final compris */
	unsigned char m[sizeof TETE + MH_RC_NOM_MAX], d[SHA256_DIGEST_LENGTH];
	size_t nl = strlen(nom);
	memcpy(m, TETE, sizeof TETE);
	memcpy(m + sizeof TETE, nom, nl);
	if (!SHA256(m, sizeof TETE + nl, d))
		return -1;
	char sel[16];
	for (size_t i = 0; i < sizeof sel; i++)
		sel[i] = CRYPT64[d[i] & 63];
	return calculer(mdp, n, sel, sizeof sel, MH_RC_TOURS, out);
}

/* Découpe « $6$rounds=N$sel$h » : tours, sel (début, longueur), empreinte de 86. */
static bool lire_empreinte(const char *s, size_t n, unsigned *tours, const char **sel, size_t *sl)
{
	static const char T[] = "$6$rounds=";
	if (n < sizeof T - 1 || memcmp(s, T, sizeof T - 1) != 0)
		return false;
	size_t i = sizeof T - 1;
	unsigned long v = 0;
	size_t d = i;
	while (i < n && s[i] >= '0' && s[i] <= '9' && i - d < 7) {
		v = v * 10 + (unsigned long)(s[i] - '0');
		i++;
	}
	if (i == d || (s[d] == '0') || i >= n || s[i] != '$' || v < 1000 || v > 100000)
		return false;
	i++;
	size_t a = i;
	while (i < n && s[i] != '$') {
		if (!strchr(CRYPT64, s[i]) || s[i] == 0)
			return false;
		i++;
	}
	if (i == a || i - a > 16 || i >= n)
		return false;
	*sel = s + a;
	*sl = i - a;
	i++;
	if (n - i != 86)
		return false;
	for (; i < n; i++)
		if (s[i] == 0 || !strchr(CRYPT64, s[i]))
			return false;
	*tours = (unsigned)v;
	return true;
}

bool mh_rc_empreinte_ok(const char *s, size_t n)
{
	unsigned t;
	const char *sel;
	size_t sl;
	return lire_empreinte(s, n, &t, &sel, &sl);
}

bool mh_rc_verifier(const char *mdp, size_t n, const char *empreinte)
{
	size_t en = strlen(empreinte);
	unsigned t;
	const char *sel;
	size_t sl;
	if (n > MH_RC_MDP_MAX || !lire_empreinte(empreinte, en, &t, &sel, &sl))
		return false;
	char calc[MH_RC_EMPREINTE_MAX];
	bool ok = calculer(mdp, n, sel, sl, t, calc) == 0 && strlen(calc) == en &&
		  CRYPTO_memcmp(calc, empreinte, en) == 0;
	mh_wipe(calc, sizeof calc);
	return ok;
}

int mh_rc_generer(char out[MH_RC_MDP_GENERE + 1])
{
	/* Sans 0/O, 1/l/I : 54 caractères ; tirage sans biais (rejet au-delà de 4 × 54). */
	static const char A[] = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
	const size_t na = sizeof A - 1;
	size_t k = 0;
	while (k < MH_RC_MDP_GENERE) {
		unsigned char b[32];
		if (RAND_bytes(b, sizeof b) != 1)
			return -1;
		for (size_t i = 0; i < sizeof b && k < MH_RC_MDP_GENERE; i++)
			if (b[i] < 256 - 256 % na)
				out[k++] = A[b[i] % na];
		mh_wipe(b, sizeof b);
	}
	out[k] = 0;
	return 0;
}

static bool montage_ok(const char *m)
{
	return m && mh_valid_mountpoint(m, strlen(m));
}

void mh_rc_rendre(const mh_rc_compte *v, size_t n, const char *const *reserves, size_t nr, bool reserve_tout,
		  mh_buf *out, size_t *sautes)
{
	mh_rc_rendre_attente(v, n, reserves, nr, reserve_tout, 0, out, sautes);
}

void mh_rc_rendre_attente(const mh_rc_compte *v, size_t n, const char *const *reserves, size_t nr, bool reserve_tout, size_t groupes,
		  mh_buf *out, size_t *sautes)
{
	size_t sk = 0;
	mh_buf_puts(out, "# Comptes des rovers, produits par le Hub de RTK Community : ne pas éditer\n"
			 "# (back-office : Rovers > Comptes NTRIP).\n");
	if (reserve_tout) {
		mh_buf_puts(out, "# Tout le réseau est réservé aux comptes : aucune ligne « public ».\n");
	} else {
		/* Le caster refuse une ligne de plus de 8192 octets : « reservees », « reservees2 »… */
		size_t lus = 0, listes = 0, debut = 0;
		for (size_t i = 0; i < nr; i++)
			if (montage_ok(reserves[i])) {
				if (lus && out->len - debut + strlen(reserves[i]) + 2 < MH_RC_LIGNE_MAX) {
					mh_buf_putc(out, ',');
				} else {
					if (lus)
						mh_buf_putc(out, '\n');
					debut = out->len;
					mh_buf_puts(out, "group:reservees");
					if (++listes > 1)
						mh_buf_putf(out, "%zu", listes);
					mh_buf_putc(out, ':');
				}
				mh_buf_puts(out, reserves[i]);
				lus++;
			}
		if (lus)
			mh_buf_putc(out, '\n');
		mh_buf_puts(out, "public:*");
		for (size_t j = 1; j <= listes; j++) {
			mh_buf_puts(out, ",!@reservees");
			if (j > 1)
				mh_buf_putf(out, "%zu", j);
		}
		mh_buf_putc(out, '\n');
	}
	for (size_t i = 0; i < n; i++) {
		const mh_rc_compte *c = &v[i];
		size_t droits = 0;
		for (size_t j = 0; j < c->nd; j++)
			droits += montage_ok(c->droits[j]);
		if (!c->nom || !c->empreinte || !mh_rc_nom_ok(c->nom, strlen(c->nom)) ||
		    !mh_rc_empreinte_ok(c->empreinte, strlen(c->empreinte)) || c->sessions < -1 ||
		    c->sessions > MH_RC_SESSIONS_MAX || (!c->tous && droits == 0)) {
			sk++;
			continue;
		}
		mh_buf_putf(out, "user:%s:%s:%d:", c->nom, c->empreinte, c->sessions);
		if (c->tous) {
			if (!groupes || c->service)
				mh_buf_putc(out, '*');
			else
				for (size_t j = 1; j <= groupes; ++j)
					mh_buf_putf(out, "%s@diffusion%zu", j > 1 ? "," : "", j);
		} else {
			size_t k = 0;
			for (size_t j = 0; j < c->nd; j++)
				if (montage_ok(c->droits[j])) {
					if (k++)
						mh_buf_putc(out, ',');
					mh_buf_puts(out, c->droits[j]);
				}
		}
		mh_buf_putc(out, '\n');
	}
	if (sautes)
		*sautes = sk;
}

int mh_rc_journal_jours(bool etendu, int64_t jours)
{
	if (!etendu)
		return 7;
	return jours >= 8 && jours <= 365 ? (int)jours : -1;
}

int mh_rc_usage_jours(bool actif, int64_t jours)
{
	if (!actif)
		return 0;
	if (jours == 0)
		return MH_RC_USAGE_DEFAUT;
	return jours >= MH_RC_USAGE_MIN && jours <= MH_RC_USAGE_MAX ? (int)jours : -1;
}
