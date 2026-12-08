/*
 * Outil du banc (jamais livré) : scelle un secret TOTP comme mfa::seal, avec JWT_SECRET pris
 * dans l'environnement. Le banc l'écrit en base (totp_pending) des deux côtés : le hub Rust doit
 * ouvrir ce que le C a scellé, et inversement le C ce que le Rust a scellé.
 *   mh-outil sceller <secret en hexadécimal>
 *
 * Envoie aussi un courriel comme alerts::send_mail (SMTP_URL, SMTP_FROM dans l'environnement) :
 * sert à l'essai du chemin TLS réussi (tools/essai_smtp_tls.py), que le banc ne peut pas
 * comparer au Rust (lettre n'emploie que les autorités de webpki-roots).
 *   mh-outil courriel <destinataire>      (0 : envoyé)
 *
 * Coffre des accès DNS (dns_vault.rs) : sceller-dns <identité> <clair> écrit le scellé ;
 * ouvrir-dns <identité> <scellé> écrit le clair en hexadécimal (1 si le scellé ne s'ouvre pas).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "dns.h"
#include "log.h"
#include "mail.h"
#include "mfa.h"

#include "mh_common.h"

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "courriel")) {
		mh_config cfg = {0};
		cfg.smtp_url = getenv("SMTP_URL");
		cfg.smtp_from = getenv("SMTP_FROM");
		if (!cfg.smtp_url || !cfg.smtp_from)
			return 2;
		mh_log_init();
		return mh_mail_send(&cfg, argv[2], "Essai TLS", "Message d'essai du chemin TLS.\n") == 0 ? 0 : 1;
	}
	const char *jwt = getenv("JWT_SECRET");
	if (argc == 4 && jwt && (!strcmp(argv[1], "sceller-dns") || !strcmp(argv[1], "ouvrir-dns"))) {
		/* Coffre DNS (dns_vault.rs) : sceller-dns <identité> <clair>, ouvrir-dns <identité> <scellé>
		 * (clair écrit en hexadécimal ; 1 si le scellé ne s'ouvre pas). */
		mh_buf b;
		mh_buf_init(&b, 0);
		int rc = argv[1][0] == 's'
				 ? mh_dns_seal(jwt, argv[2], (const unsigned char *)argv[3], strlen(argv[3]), &b)
				 : mh_dns_open(jwt, argv[2], argv[3], strlen(argv[3]), &b);
		if (rc == 0 && argv[1][0] == 's')
			printf("%.*s\n", (int)b.len, b.data ? b.data : "");
		else if (rc == 0)
			for (size_t i = 0; i <= b.len; i++)
				printf(i < b.len ? "%02x" : "\n", i < b.len ? (unsigned char)b.data[i] : 0);
		if (b.data)
			mh_wipe(b.data, b.len);
		mh_buf_free(&b);
		return rc == 0 ? 0 : 1;
	}
	if (argc != 3 || strcmp(argv[1], "sceller") != 0 || !jwt) {
		fprintf(stderr, "usage : JWT_SECRET=… mh-outil sceller <hex>\n");
		return 2;
	}
	unsigned char s[128];
	size_t n = strlen(argv[2]) / 2;
	if (n == 0 || n > sizeof s || strlen(argv[2]) % 2)
		return 2;
	for (size_t i = 0; i < n; i++) {
		unsigned v;
		if (sscanf(argv[2] + 2 * i, "%2x", &v) != 1)
			return 2;
		s[i] = (unsigned char)v;
	}
	char *sealed = mh_mfa_seal(jwt, s, n);
	if (!sealed)
		return 1;
	puts(sealed);
	free(sealed);
	return 0;
}
