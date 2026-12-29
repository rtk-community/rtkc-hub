/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du courriel du hub C (src/mail.c) sur les points changés par lettre 0.11.25 et 0.11.26
 * (Cargo.lock du hub Rust depuis le 10/12/2026), relevés par le banc le 13/12/2026 :
 *  - l'en-tête « MIME-Version: 1.0 », après Content-Transfer-Encoding et avant Date ;
 *  - from_connection_url : fragment, paramètre autre que « tls » et « tls » donné deux fois
 *    refusés ; morceaux vides de la requête passés ; clé et valeur décodées ;
 *  - ServerInfo::from_response : mots-clés de l'EHLO et mécanismes d'AUTH lus sans tenir compte
 *    de la casse ASCII (« starttls » en minuscules n'est plus ignoré).
 * Attendus tirés du code de lettre 0.11.26 (connection_url.rs, extension.rs, message/mod.rs) ; la
 * parité avec le hub Rust lui-même est prouvée par le banc (scénarios courriel_smtp_url_* et
 * courriel_smtp_auth_minuscules et courriel_smtp_starttls_minuscules) et, pour le message, par compare_mail.py contre l'oracle.
 * Cas « C plus strict » : formes que lettre accepte mais que le C refuse (voir mail.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mail.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

enum { REFUS = -1 };

struct cas_url {
	const char *url;
	int tls; /* MH_SMTP_TLS_*, ou REFUS */
	unsigned port;
	const char *hello;
};

static const struct cas_url URLS[] = {
	/* acceptées par lettre 0.11.26 et par le C */
	{"smtp://smtp.exemple.invalid", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://smtp.exemple.invalid:2525?tls=required", MH_SMTP_TLS_REQUIRED, 2525, "[127.0.0.1]"},
	{"smtp://smtp.exemple.invalid?tls=opportunistic", MH_SMTP_TLS_OPPORTUNISTIC, 587, "[127.0.0.1]"},
	{"smtps://smtp.exemple.invalid", MH_SMTP_TLS_WRAPPER, 465, "[127.0.0.1]"},
	{"smtps://smtp.exemple.invalid?tls=autre", MH_SMTP_TLS_WRAPPER, 465, "[127.0.0.1]"},
	{"smtps://smtp.exemple.invalid?tls=%FF", MH_SMTP_TLS_WRAPPER, 465, "[127.0.0.1]"},
	{"smtp://u:m@smtp.exemple.invalid/hub.exemple.invalid/?tls=required", MH_SMTP_TLS_REQUIRED, 587,
	 "hub.exemple.invalid"},
	{"smtp://smtp.exemple.invalid?", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://smtp.exemple.invalid?&&tls=required&", MH_SMTP_TLS_REQUIRED, 587, "[127.0.0.1]"},
	{"smtp://smtp.exemple.invalid?t%6Cs=requ%69red", MH_SMTP_TLS_REQUIRED, 587, "[127.0.0.1]"},
	{"smtp://smtp.exemple.invalid/a.b/c.d", MH_SMTP_TLS_NONE, 25, "a.b/c.d"},
	/* propre au hub C : un mot de passe ne part jamais en clair vers un serveur non local ; seul
	 * « tls=none » (refusé par lettre) le permet */
	{"smtp://u:m@smtp.exemple.invalid:587", MH_SMTP_TLS_REQUIRED, 587, "[127.0.0.1]"},
	{"smtp://u:m@smtp.exemple.invalid", MH_SMTP_TLS_REQUIRED, 25, "[127.0.0.1]"},
	{"smtp://u:m@smtp.exemple.invalid:587?tls=opportunistic", MH_SMTP_TLS_REQUIRED, 587, "[127.0.0.1]"},
	{"smtp://u:m@smtp.exemple.invalid:587?tls=none", MH_SMTP_TLS_NONE, 587, "[127.0.0.1]"},
	{"smtp://u:m@203.0.113.9:587", MH_SMTP_TLS_REQUIRED, 587, "[127.0.0.1]"},
	{"smtp://u:m@172.32.0.1", MH_SMTP_TLS_REQUIRED, 25, "[127.0.0.1]"},
	{"smtp://u:m@134744072", MH_SMTP_TLS_REQUIRED, 25, "[127.0.0.1]"}, /* 8.8.8.8 en un seul nombre */
	{"smtp://u:m@0x08080808", MH_SMTP_TLS_REQUIRED, 25, "[127.0.0.1]"},
	{"smtp://u:m@local.exemple.invalid", MH_SMTP_TLS_REQUIRED, 25, "[127.0.0.1]"},
	/* serveur local : comme lettre */
	{"smtp://u:m@127.0.0.1:2525", MH_SMTP_TLS_NONE, 2525, "[127.0.0.1]"},
	{"smtp://u:m@192.168.1.7", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://u:m@172.16.0.1", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://u:m@localhost", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://u:m@relais.local", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://u:m@host.docker.internal", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://u:m@mail.maison.lan", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://u:m@mail.home.arpa", MH_SMTP_TLS_NONE, 25, "[127.0.0.1]"},
	{"smtp://u:m@mail.arpa", MH_SMTP_TLS_REQUIRED, 25, "[127.0.0.1]"},
	{"smtp://u:m@lan.exemple.invalid", MH_SMTP_TLS_REQUIRED, 25, "[127.0.0.1]"},
	{"smtp://u:m@relais?tls=opportunistic", MH_SMTP_TLS_OPPORTUNISTIC, 587, "[127.0.0.1]"},
	/* refusées par lettre 0.11.26 (acceptées par lettre 0.11.24) */
	{"smtp://smtp.exemple.invalid/?x=1&tls=required", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid?tls=required&x=1", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid?tls=required&tls=required", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid?tls=required&tls=opportunistic", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid?=x&tls=required", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid?tls=required#f", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid#", REFUS, 0, nullptr},
	{"smtp://u:m#x@smtp.exemple.invalid", REFUS, 0, nullptr},
	{"smtps://smtp.exemple.invalid?x=1", REFUS, 0, nullptr},
	/* refusées par lettre (avant comme après) */
	{"smtp://smtp.exemple.invalid?tls=autre", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid?tls", REFUS, 0, nullptr},
	{"http://smtp.exemple.invalid", REFUS, 0, nullptr},
	/* C plus strict : lettre accepte (l'analyseur d'URL ôte CR, LF et tabulations, code les
	 * espaces, réduit « . » et « .. ») ; le C refuse plutôt que d'envoyer un autre nom d'EHLO */
	{"smtp://smtp.exemple.invalid/a\r\nRSET", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid/a\tb", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid/a b", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid/a/../b", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid/a/%2e%2E/b", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid/./b", REFUS, 0, nullptr},
	{"smtp://smtp.exemple.invalid/a/b\x7f", REFUS, 0, nullptr},
};

static void essai_urls(void)
{
	for (size_t i = 0; i < sizeof URLS / sizeof URLS[0]; i++) {
		const struct cas_url *c = &URLS[i];
		int tls = -9;
		unsigned port = 0;
		char hello[256] = "";
		int rc = mh_smtp_url_check(c->url, &tls, &port, hello);
		if (c->tls == REFUS) {
			checks++;
			if (rc != -1) {
				failures++;
				fprintf(stderr, "ÉCHEC URL %zu : acceptée, attendue refusée\n", i);
			}
			continue;
		}
		checks++;
		if (rc != 0 || tls != c->tls || port != c->port || strcmp(hello, c->hello) != 0) {
			failures++;
			fprintf(stderr, "ÉCHEC URL %zu : rc %d tls %d port %u nom « %s »\n", i, rc, tls, port, hello);
		}
	}
}

/* Alerte du démarrage : en clair, STARTTLS exigé d'office, ou rien à dire. */
static void essai_clair(void)
{
	CHECK(mh_smtp_clair("smtp://smtp.exemple.invalid:25") == MH_SMTP_CLAIR_OUI);
	CHECK(mh_smtp_clair("smtp://u:m@smtp.exemple.invalid:587?tls=none") == MH_SMTP_CLAIR_OUI);
	CHECK(mh_smtp_clair("smtp://u:m@smtp.exemple.invalid:587") == MH_SMTP_CLAIR_REFUSE);
	CHECK(mh_smtp_clair("smtp://u:m@smtp.exemple.invalid:587?tls=opportunistic") == MH_SMTP_CLAIR_REFUSE);
	CHECK(mh_smtp_clair("smtp://smtp.exemple.invalid?tls=opportunistic") == MH_SMTP_CLAIR_OUI);
	CHECK(mh_smtp_clair("smtp://smtp.exemple.invalid?tls=required") == MH_SMTP_CLAIR_NON);
	CHECK(mh_smtp_clair("smtp://u:m@smtp.exemple.invalid:587?tls=required") == MH_SMTP_CLAIR_NON);
	CHECK(mh_smtp_clair("smtps://u:m@smtp.exemple.invalid") == MH_SMTP_CLAIR_NON);
	CHECK(mh_smtp_clair("smtp://u:m@127.0.0.1:25") == MH_SMTP_CLAIR_NON);
	CHECK(mh_smtp_clair("smtp://u:m@mail.maison.lan?tls=opportunistic") == MH_SMTP_CLAIR_NON);
	CHECK(mh_smtp_clair("illisible") == MH_SMTP_CLAIR_NON);
}

static unsigned ehlo(const char *const *lignes, size_t n)
{
	size_t lens[8];
	for (size_t i = 0; i < n; i++)
		lens[i] = strlen(lignes[i]);
	unsigned feat = 0;
	CHECK(mh_smtp_ehlo(lignes, lens, n, &feat) == 0);
	return feat;
}

static void essai_ehlo(void)
{
	const char *const maj[] = {"faux-smtp", "STARTTLS", "AUTH PLAIN LOGIN"};
	CHECK(ehlo(maj, 3) == (MH_SMTP_STARTTLS | MH_SMTP_AUTH_PLAIN | MH_SMTP_AUTH_LOGIN));
	/* test_serverinfo_keyword_case de lettre 0.11.26 */
	const char *const min[] = {"me", "starttls", "Auth plain"};
	CHECK(ehlo(min, 3) == (MH_SMTP_STARTTLS | MH_SMTP_AUTH_PLAIN));
	const char *const mixte[] = {"me", "StartTls", "aUtH lOgIn xoauth2"};
	CHECK(ehlo(mixte, 3) == (MH_SMTP_STARTTLS | MH_SMTP_AUTH_LOGIN));
	/* mot plus long, ou lettre hors ASCII (to_ascii_uppercase n'y touche pas) : rien */
	const char *const autres[] = {"me", "starttlsx", "AUTHX PLAIN", "\xc5\xbftarttls", "auth pl\xc3\xa0in"};
	CHECK(ehlo(autres, 5) == 0);
	/* le nom du serveur (premier mot de la première ligne) est exigé */
	const char *const vide[] = {"  "};
	size_t l = 2;
	unsigned feat = 0;
	CHECK(mh_smtp_ehlo(vide, &l, 1, &feat) == -1);
}

static void essai_mime_version(void)
{
	mh_mailbox de, a;
	CHECK(mh_mailbox_parse("hub@exemple.invalid", 19, &de) == 0);
	CHECK(mh_mailbox_parse("lucie@exemple.invalid", 21, &a) == 0);
	mh_buf m;
	mh_buf_init(&m, 0);
	CHECK(mh_mail_build(&de, &a, "Sujet", 5, "Bonjour", 7, 0, &m) == 0);
	static const char attendu[] = "From: hub@exemple.invalid\r\n"
				      "To: lucie@exemple.invalid\r\n"
				      "Subject: Sujet\r\n"
				      "Content-Transfer-Encoding: 7bit\r\n"
				      "MIME-Version: 1.0\r\n"
				      "Date: Thu, 01 Jan 1970 00:00:00 +0000\r\n"
				      "\r\n"
				      "Bonjour";
	CHECK(m.len == sizeof attendu - 1 && m.data && memcmp(m.data, attendu, m.len) == 0);
	mh_buf_free(&m);
	/* sujet avec des caractères de contrôle (lettre 0.11.26 : codés, tabulation exceptée) */
	mh_buf_init(&m, 0);
	CHECK(mh_mail_build(&de, &a, "A\x01 b\tc \x7f", 8, "x", 1, 0, &m) == 0);
	CHECK(m.data && strstr(m.data, "Subject: =?utf-8?b?QQE=?= b\tc =?utf-8?b?fw==?=\r\n"));
	mh_buf_free(&m);
	mh_mailbox_free(&de);
	mh_mailbox_free(&a);
}

/* Ligne d'en-tête de plus de 998 octets (RFC 5322) : un nom affiché d'un seul mot très long
 * (SMTP_FROM). lettre 0.11.26 écrit « <adresse> » sur la même ligne ; le C va à la ligne devant,
 * seulement quand la ligne dépasserait 998 octets (fuzz_mail, graine from-nom-long). */
static void essai_from_long(void)
{
	char src[1100];
	memset(src, 'x', 1040);
	memcpy(src + 1040, " <ub@exl.d>", 11);
	mh_mailbox de, a;
	CHECK(mh_mailbox_parse(src, 1051, &de) == 0);
	CHECK(mh_mailbox_parse("lucie@exemple.invalid", 21, &a) == 0);
	mh_buf m;
	mh_buf_init(&m, 0);
	CHECK(mh_mail_build(&de, &a, "Sujet", 5, "Bonjour", 7, 0, &m) == 0);
	/* « From: » + 1 040 x, CRLF, puis « <ub@exl.d> » sur une ligne de suite */
	CHECK(m.len > 1046 + 15 && m.data && memcmp(m.data, "From: ", 6) == 0);
	bool x = true;
	for (size_t i = 6; m.data && i < 1046; i++)
		x = x && m.data[i] == 'x';
	CHECK(x);
	CHECK(m.data && memcmp(m.data + 1046, "\r\n <ub@exl.d>\r\nTo: lucie@exemple.invalid\r\n", 41) == 0);
	mh_buf_free(&m);
	mh_mailbox_free(&de);
	/* Juste à la limite : « From: » + 981 x + « <ub@exl.d> » = 998 octets, une seule ligne (comme
	 * le Rust) ; un x de plus (999 octets) : pliage. */
	for (size_t n = 981; n <= 982; n++) {
		memset(src, 'x', n);
		memcpy(src + n, " <ub@exl.d>", 11);
		CHECK(mh_mailbox_parse(src, n + 11, &de) == 0);
		mh_buf_init(&m, 0);
		CHECK(mh_mail_build(&de, &a, "Sujet", 5, "Bonjour", 7, 0, &m) == 0);
		const char *fin = m.data ? strstr(m.data, "\r\n") : nullptr;
		CHECK(fin && (size_t)(fin - m.data) == (n == 981 ? 998 : 6 + n));
		mh_buf_free(&m);
		mh_mailbox_free(&de);
	}
	mh_mailbox_free(&a);
}

int main(void)
{
	essai_urls();
	essai_clair();
	essai_ehlo();
	essai_mime_version();
	essai_from_long();
	printf("test_mail_smtp : %d contrôles, %d échecs\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
