/*
 * Cible libFuzzer : fonctions pures de castercfg.c sur des textes venus de la base (préfixes de
 * la blocklist, lignes STR enregistrées, mots de passe de source.auth) et de l'API du caster.
 * Octet 0 : fonction. Propriétés : jamais de plantage ; un préfixe normalisé se renormalise à
 * l'identique ; mark_no_near laisse au moins 19 champs ; une empreinte SHA-512 crypt fait
 * 3 + 16 + 1 + 86 caractères ; une fiche quelconque donne une ligne STR de 19 champs sans caractère
 * de contrôle, de longueur bornée ; un mot de passe écrit en clair n'en contient pas non plus.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Texte que le caster peut relire : ni caractère de contrôle, ni plus de `max` octets. */
static void lisible(const mh_buf *b, size_t max)
{
	if (mh_buf_failed(b))
		return;
	if (b->len > max)
		abort();
	for (size_t i = 0; i < b->len; i++)
		if (((unsigned char)b->data[i] < 0x20 && b->data[i] != '\t') || b->data[i] == 0x7F)
			abort();
}

/* Fiche d'une base : la position (16 octets), puis le nom, le réseau et le pays séparés par un zéro. */
static void ligne(const char *s, size_t n, mh_buf *out)
{
	double pos[2];
	if (n < sizeof pos)
		return;
	memcpy(pos, s, sizeof pos);
	n -= sizeof pos;
	char *u = calloc(n + 3, 1);
	if (!u)
		return;
	memcpy(u, s + sizeof pos, n);
	const char *reseau = u + strlen(u) + 1, *pays = reseau + strlen(reseau) + 1;
	mh_str_line("M", u, reseau, pays, pos[0], pos[1], out);
	lisible(out, 1400);
	size_t k = 1;
	for (size_t i = 0; i < out->len; i++)
		k += out->data[i] == ';';
	if (!mh_buf_failed(out) && k != 19)
		abort();
	free(u);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0 || size > 4096)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	switch (data[0] % 6) {
	case 0:
		if (mh_normalize_prefix(s, n, &a)) {
			if (!mh_normalize_prefix(a.data, a.len, &b) || a.len != b.len || memcmp(a.data, b.data, a.len))
				abort();
			/* prefix_contains : l'adresse du réseau est dans son propre préfixe. */
			const char *sl = memchr(a.data, '/', a.len);
			size_t nl = sl ? (size_t)(sl - a.data) : a.len;
			if (!mh_prefix_contains(a.data, a.len, a.data, nl))
				abort();
		}
		/* et sur une entrée quelconque coupée en deux : jamais de plantage */
		if (n > 1)
			(void)!mh_prefix_contains(s, n / 2, s + n / 2, n - n / 2);
		break;
	case 1:
		mh_mark_ssr(s, n, &a);
		break;
	case 2: {
		mh_mark_no_near(s, n, &a);
		size_t k = 1;
		for (size_t i = 0; i < a.len; i++)
			k += a.data[i] == ';';
		if (!mh_buf_failed(&a) && k < 19)
			abort();
		break;
	}
	case 4:
		ligne(s, n, &a);
		break;
	case 5: { /* bloc du journal détaillé : changé puis remis, il rend le fichier d'avant */
		static const char *const FORMES[] = {"", MH_JOURNAL_CLE "\n", MH_JOURNAL_CLE "\n" MH_JOURNAL_GARDER "\n"};
		mh_buf y;
		mh_buf_init(&y, 0);
		mh_buf_putf(&y, "log: a\n%s\n%s%s\n", MH_JOURNAL_DEBUT, FORMES[n % 3], MH_JOURNAL_FIN);
		size_t k = n ? (size_t)data[0] % (n + 1) : 0;
		mh_buf z;
		mh_buf_init(&z, 0);
		mh_buf_put(&z, s, k);
		mh_buf_put(&z, y.data, y.len);
		mh_buf_put(&z, s + k, n - k);
		if (mh_caster_bloc_journal(z.data, z.len, (mh_detail)((n + 1 + n / 3 % 2) % 3), &a) == 0 &&
		    (mh_caster_bloc_journal(a.data, a.len, (mh_detail)(n % 3), &b) != 0 || b.len != z.len || memcmp(b.data, z.data, z.len)))
			abort();
		mh_buf_free(&y);
		mh_buf_free(&z);
		break;
	}
	default: {
		if (n > 200 || memchr(s, 0, n))
			break;
		char *t = strndup(s, n);
		if (!t)
			break;
		mh_auth_secret(true, "k", "u", t, &a);
		if (a.len >= 3 && !memcmp(a.data, "$6$", 3) && strncmp(t, "$6$", 3) != 0 &&
		    memchr(t, ';', n) == nullptr && a.len != 106)
			abort();
		mh_auth_secret(false, "k", "u", t, &b);
		lisible(&b, 200);
		free(t);
	}
	}
	mh_buf_free(&a);
	mh_buf_free(&b);
	return 0;
}
