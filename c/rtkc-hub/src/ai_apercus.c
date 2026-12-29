/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Aperçus de l'assistant IA gardés en mémoire : voir ai_apercus.h. */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include "ai_apercus.h"
#include "buf.h"
#include "mh_auth.h"

typedef struct {
	char numero[MH_APERCU_NUMERO]; /* case libre : a.corps nul */
	mh_ai_apercu_lien l;
	mh_ai_apercu a;
	double le;
	uint64_t rang; /* ordre d'arrivée */
} garde;

static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;
static garde gardes[MH_APERCUS_TOTAL];
static size_t octets;
static uint64_t tours, rangs;

void mh_ai_apercu_liberer(mh_ai_apercu *a)
{
	if (a->corps)
		mh_wipe(a->corps, a->n);
	free(a->corps);
	*a = (mh_ai_apercu){0};
}

/* Sous verrou. */
static void oter(garde *g)
{
	octets -= g->a.n;
	mh_ai_apercu_liberer(&g->a);
	mh_wipe(g, sizeof *g);
}

static bool perime(const garde *g, double maintenant)
{
	return !(maintenant - g->le < MH_APERCU_DUREE_S);
}

static void balayer(double maintenant)
{
	for (size_t i = 0; i < MH_APERCUS_TOTAL; i++)
		if (gardes[i].a.corps && perime(&gardes[i], maintenant))
			oter(&gardes[i]);
}

/* Plus ancien aperçu (d'un compte, ou de tous) ; *n : combien il y en a. */
static garde *ancien(const int64_t *compte, size_t *n)
{
	garde *g = nullptr;
	*n = 0;
	for (size_t i = 0; i < MH_APERCUS_TOTAL; i++) {
		if (!gardes[i].a.corps || (compte && gardes[i].l.compte != *compte))
			continue;
		++*n;
		if (!g || gardes[i].rang < g->rang)
			g = &gardes[i];
	}
	return g;
}

/* SHA-256 en hexadécimal ; -1 si le calcul échoue. */
static int empreinte(const char *s, size_t n, char out[65])
{
	static const char HEX[] = "0123456789abcdef";
	unsigned char h[32];
	unsigned int l = 0;
	if (EVP_Digest(s, n, h, &l, EVP_sha256(), nullptr) != 1 || l != sizeof h)
		return -1;
	for (size_t i = 0; i < sizeof h; i++) {
		out[2 * i] = HEX[h[i] >> 4];
		out[2 * i + 1] = HEX[h[i] & 15];
	}
	out[64] = '\0';
	return 0;
}

int mh_ai_apercu_demande(const char *question, size_t n, const char *base, char out[65])
{
	mh_buf b;
	mh_buf_init(&b, 0);
	/* la base, sans octet nul, puis un zéro : deux demandes différentes ne donnent jamais le même texte */
	mh_buf_puts(&b, base ? base : "");
	mh_buf_putc(&b, '\0');
	mh_buf_put(&b, question, n);
	int rc = mh_buf_failed(&b) ? -1 : empreinte(b.data, b.len, out);
	if (b.data)
		mh_wipe(b.data, b.len);
	mh_buf_free(&b);
	return rc;
}

uint64_t mh_ai_apercus_tour(void)
{
	pthread_mutex_lock(&verrou);
	uint64_t t = tours;
	pthread_mutex_unlock(&verrou);
	return t;
}

int mh_ai_apercu_garder(const mh_ai_apercu_lien *l, const mh_ai_apercu *a, uint64_t tour, double maintenant,
			char numero[MH_APERCU_NUMERO + 1])
{
	char num[MH_APERCU_NUMERO + 1];
	numero[0] = '\0';
	if (!a->n || a->n > MH_APERCU_OCTETS || mh_random_token(num, MH_APERCU_NUMERO) != 0)
		return -1;
	char *corps = malloc(a->n);
	if (!corps)
		return -1;
	memcpy(corps, a->corps, a->n);
	int rc = 1;
	pthread_mutex_lock(&verrou);
	if (tour == tours) {
		size_t n;
		balayer(maintenant);
		for (garde *g; (g = ancien(&l->compte, &n)) && n >= MH_APERCUS_PAR_COMPTE;)
			oter(g);
		for (garde *g; (g = ancien(nullptr, &n)) && (n >= MH_APERCUS_TOTAL || octets + a->n > MH_APERCUS_OCTETS);)
			oter(g);
		garde *g = gardes;
		while (g->a.corps) /* il y a toujours une case libre ici */
			g++;
		*g = (garde){.l = *l, .a = *a, .le = maintenant, .rang = ++rangs};
		memcpy(g->numero, num, sizeof g->numero);
		g->a.corps = corps;
		octets += a->n;
		corps = nullptr;
		memcpy(numero, num, sizeof num);
		rc = 0;
	}
	pthread_mutex_unlock(&verrou);
	if (corps)
		mh_wipe(corps, a->n);
	free(corps);
	mh_wipe(num, sizeof num);
	return rc;
}

mh_ai_apercu_issue mh_ai_apercu_prendre(const char *numero, size_t n, const mh_ai_apercu_lien *l, double maintenant,
					mh_ai_apercu *out)
{
	mh_ai_apercu_issue r = MH_APERCU_INCONNU;
	*out = (mh_ai_apercu){0};
	if (n != MH_APERCU_NUMERO)
		return r;
	pthread_mutex_lock(&verrou);
	garde *g = nullptr;
	for (size_t i = 0; i < MH_APERCUS_TOTAL; i++)
		if (gardes[i].a.corps && CRYPTO_memcmp(gardes[i].numero, numero, MH_APERCU_NUMERO) == 0)
			g = &gardes[i];
	if (g && g->l.compte == l->compte) {
		if (perime(g, maintenant)) {
			r = MH_APERCU_PERIME;
		} else if (strcmp(g->l.reglage, l->reglage) != 0) {
			r = MH_APERCU_REGLAGE;
		} else if (strcmp(g->l.demande, l->demande) != 0) {
			r = MH_APERCU_DEMANDE;
		} else {
			r = MH_APERCU_PRIS;
			*out = g->a;
			octets -= g->a.n;
			g->a = (mh_ai_apercu){0};
		}
		oter(g);
	}
	pthread_mutex_unlock(&verrou);
	return r;
}

void mh_ai_apercus_balayer(double maintenant)
{
	pthread_mutex_lock(&verrou);
	balayer(maintenant);
	pthread_mutex_unlock(&verrou);
}

void mh_ai_apercus_effacer(void)
{
	pthread_mutex_lock(&verrou);
	tours++;
	for (size_t i = 0; i < MH_APERCUS_TOTAL; i++)
		if (gardes[i].a.corps)
			oter(&gardes[i]);
	pthread_mutex_unlock(&verrou);
}

void mh_ai_apercus_compte(size_t *nombre, size_t *o)
{
	pthread_mutex_lock(&verrou);
	(void)ancien(nullptr, nombre);
	*o = octets;
	pthread_mutex_unlock(&verrou);
}
