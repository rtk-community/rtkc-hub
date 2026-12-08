/*
 * Cible libFuzzer : courriel (src/mail.c). Entrée : expéditeur \0 destinataire \0 sujet \0 corps
 * (le hub lit SMTP_FROM, l'adresse d'un compte en base, ses sujets et ses textes).
 * Propriétés : jamais de plantage ; un message construit est en ASCII, a ses lignes d'en-tête
 * terminées par CRLF, une ligne vide avant le corps, et aucune ligne d'en-tête de plus de 998 octets
 * qui offre un point de pliage (lettre ne coupe qu'aux espaces, et jamais devant des blancs seuls
 * depuis email-encoding 0.4.3 : un sujet ASCII d'un seul mot de 1 000 octets reste sur une ligne,
 * comme dans le Rust ; défaut noté dans suivi.md).
 * La même entrée sert aussi aux lectures des réponses du serveur SMTP (ligne de réponse, EHLO,
 * défi de AUTH LOGIN) : jamais de plantage, code entre 200 et 559, texte dans la ligne ; et à la
 * lecture de SMTP_URL (lettre 0.11.26) : une URL acceptée donne un port, un mode TLS connu et un nom
 * d'EHLO sans caractère de contrôle ni espace (jamais une commande SMTP sur plusieurs lignes).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "mail.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static const char *part(const uint8_t **p, size_t *n, size_t *len)
{
	const uint8_t *z = memchr(*p, 0, *n);
	const char *s = (const char *)*p;
	*len = z ? (size_t)(z - *p) : *n;
	*p += z ? *len + 1 : *len;
	*n -= z ? *len + 1 : *len;
	return s;
}

static void reponses_smtp(const uint8_t *data, size_t size)
{
	int code;
	size_t ta, tl;
	bool last;
	if (mh_smtp_parse_line((const char *)data, size, &code, &ta, &tl, &last) == 0 &&
	    (code < 200 || code > 559 || ta + tl + 2 != size))
		abort();
	/* Textes de lignes : l'entrée découpée sur les « \r\n » (UTF-8 valide seulement, comme
	 * les morceaux lus par read_response). */
	if (!mh_utf8_valid((const char *)data, size))
		return;
	const char *ls[64];
	size_t lens[64], n = 0, a = 0;
	for (size_t i = 0; i + 1 < size && n < 63; i++)
		if (data[i] == '\r' && data[i + 1] == '\n') {
			ls[n] = (const char *)data + a;
			lens[n++] = i - a;
			a = i + 2;
			i++;
		}
	ls[n] = (const char *)data + a;
	lens[n++] = size - a;
	unsigned feat;
	if (mh_smtp_ehlo(ls, lens, n, &feat) == 0 && feat > 7)
		abort();
	int k = mh_smtp_login_challenge(ls[0], lens[0]);
	if (k != -1 && k != 1 && k != 2)
		abort();
}

static void url_smtp(const uint8_t *data, size_t size)
{
	char *u = malloc(size + 1);
	if (!u)
		return;
	memcpy(u, data, size);
	u[size] = '\0'; /* une variable d'environnement s'arrête au premier zéro */
	int tls;
	unsigned port;
	char hello[256];
	if (mh_smtp_url_check(u, &tls, &port, hello) == 0) {
		if (port > 65535 || tls < MH_SMTP_TLS_NONE || tls > MH_SMTP_TLS_WRAPPER ||
		    !memchr(hello, 0, sizeof hello))
			abort();
		for (const char *c = hello; *c; c++)
			if ((unsigned char)*c <= ' ' || (unsigned char)*c >= 0x7f)
				abort();
	}
	free(u);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	reponses_smtp(data, size);
	url_smtp(data, size);
	const uint8_t *p = data;
	size_t n = size, fl, tl, sl, bl;
	const char *f = part(&p, &n, &fl), *t = part(&p, &n, &tl), *s = part(&p, &n, &sl);
	const char *b = (const char *)p;
	bl = n;
	mh_mailbox from, to;
	if (mh_mailbox_parse(f, fl, &from) != 0)
		return 0;
	if (mh_mailbox_parse(t, tl, &to) != 0) {
		mh_mailbox_free(&from);
		return 0;
	}
	mh_buf m;
	mh_buf_init(&m, 0);
	if (mh_mail_build(&from, &to, s, sl, b, bl, 1795000000, &m) == 0) {
		const char *end = nullptr; /* première ligne vide (memmem est une extension GNU) */
		for (size_t i = 0; i + 4 <= m.len && !end; i++)
			if (!memcmp(m.data + i, "\r\n\r\n", 4))
				end = m.data + i;
		if (!end)
			abort();
		for (size_t i = 0; i < m.len; i++)
			if ((unsigned char)m.data[i] >= 0x80)
				abort(); /* tout est codé : message ASCII */
		const char *debut = m.data;
		for (const char *q = m.data; q <= end; q++) {
			if (q < end && *q == '\n' && (q == m.data || q[-1] != '\r'))
				abort();
			if (q < end && *q != '\r')
				continue;
			/* Ligne [debut, q). Comme lettre (pliage aux espaces seulement, email-encoding
			 * 0.4.3), une ligne de plus de 998 octets n'est admise que si elle n'offre aucun
			 * point de pliage : aucun mot (morceau entre espaces) qui ne soit pas fait que de
			 * tabulations, précédé d'une espace, finissant au-delà de la colonne 76, après un
			 * premier mot qui permet d'aller à la ligne (n'importe lequel sur la ligne du nom
			 * de l'en-tête, un mot qui ne soit pas fait que de blancs sur une ligne de suite). */
			if ((size_t)(q - debut) > 998) {
				const char *a = debut, *z = q;
				bool premiere = *a != ' ';
				const char *dp = memchr(a, ':', (size_t)(z - a));
				if (premiere && dp)
					a = dp + 1;
				bool peut = false;
				for (const char *w = a; w < z;) {
					while (w < z && *w == ' ')
						w++;
					if (w >= z)
						break;
					const char *e = w;
					bool blancs = true;
					for (; e < z && *e != ' '; e++)
						blancs = blancs && *e == '\t';
					if (peut && !blancs && w[-1] == ' ' && (size_t)(e - debut) > 76)
						abort();
					peut = peut || premiere || !blancs;
					w = e;
				}
			}
			if (q < end)
				debut = q + 2;
			q++;
		}
	}
	mh_buf_free(&m);
	mh_mailbox_free(&from);
	mh_mailbox_free(&to);
	return 0;
}
