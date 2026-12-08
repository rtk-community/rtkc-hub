/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôles de sécurité du démarrage. Voir securite_demarrage.h.
 */
#include "securite_demarrage.h"

#include <arpa/inet.h>
#include <string.h>

#include "buf.h"
#include "http.h"
#include "mh_auth.h"
#include "mh_common.h"
#include "text.h"

static const char MSG_SANS_CONNEXION[] =
	"Le hub a démarré avec HUB_AUTH=off : l'administration est ouverte sans mot de passe à tout "
	"le réseau local déclaré (HUB_ADMIN_NETWORKS). Cause probable : un réglage d'essai resté en "
	"place. Que faire : retirer HUB_AUTH=off de .env (docs/exploitation/securite-par-defaut.md), "
	"puis docker compose up -d backoffice.";

/* host.parse::<IpAddr>() puis is_private_ip(ip) && !ip.is_unspecified(). Une adresse écrite ne
 * dépasse pas 45 caractères (« 0000:…:ffff:255.255.255.255 ») : au-delà, elle ne se lit pas. */
static bool hote_local(const char *h, size_t n)
{
	char txt[48];
	if (n >= sizeof txt || memchr(h, '\0', n))
		return false;
	memcpy(txt, h, n);
	txt[n] = '\0';
	unsigned char a[16];
	size_t al;
	if (inet_pton(AF_INET, txt, a) == 1)
		al = 4;
	else if (inet_pton(AF_INET6, txt, a) == 1)
		al = 16;
	else
		return false;
	bool nul = true;
	for (size_t i = 0; i < al; i++)
		nul = nul && a[i] == 0;
	return mh_is_private_ip(a, al) && !nul;
}

/* Une adresse publiée `p` (déjà débarrassée de ses blancs) : alerte si son hôte n'est pas local. */
static int publication(const char *p, size_t n, mh_demarrage_alerte_fn fn, void *ctx)
{
	/* p.rsplit_once(':') : hôte avant le dernier « : », ou p entier sans « : ». */
	size_t hn = n;
	for (size_t i = n; i > 0; i--)
		if (p[i - 1] == ':') {
			hn = i - 1;
			break;
		}
	/* trim_matches(['[', ']']) : crochets retirés aux deux bouts, autant qu'il y en a. */
	const char *h = p;
	while (hn > 0 && (h[0] == '[' || h[0] == ']')) {
		h++;
		hn--;
	}
	while (hn > 0 && (h[hn - 1] == '[' || h[hn - 1] == ']'))
		hn--;
	if (hn == 0 || hote_local(h, hn))
		return 0;
	mh_buf cle, m;
	mh_buf_init(&cle, 0);
	mh_buf_init(&m, 0);
	mh_buf_puts(&cle, "demarrage:publication:");
	mh_buf_put(&cle, p, n);
	mh_buf_puts(&m, "L'administration du hub est publiée sur « ");
	mh_buf_put(&m, p, n);
	mh_buf_puts(&m, " », hors du réseau local déclaré (toutes les interfaces, ou une adresse "
			"publique). Cause probable : un ancien réglage HUB_HTTP_BIND, HUB_LAN_ADDR ou "
			"HUB_TLS_BIND. Que faire : publier sur l'adresse locale de la machine "
			"(HUB_LAN_ADDR), puis docker compose up -d backoffice.");
	mh_buf_putc(&cle, '\0');
	mh_buf_putc(&m, '\0');
	int rc = -1;
	if (!mh_buf_failed(&cle) && !mh_buf_failed(&m)) {
		fn(ctx, cle.data, m.data);
		rc = 1;
	}
	mh_buf_free(&cle);
	mh_buf_free(&m);
	return rc;
}

int mh_securite_verifier_demarrage(bool auth_off, const char *published, size_t len,
				   mh_demarrage_alerte_fn fn, void *ctx)
{
	int total = 0;
	if (auth_off) {
		fn(ctx, "demarrage:sans-connexion", MSG_SANS_CONNEXION);
		total++;
	}
	/* std::env::var : variable absente ou texte UTF-8 invalide → unwrap_or_default (vide). Une
	 * variable d'environnement s'arrête au premier octet nul : la lecture aussi (clés et messages
	 * passés en chaînes C, jamais tronqués en silence). */
	if (!published)
		return total;
	len = strnlen(published, len);
	if (!mh_utf8_valid(published, len))
		return total;
	size_t debut = 0;
	for (size_t i = 0; i <= len; i++) {
		if (i < len && published[i] != ',')
			continue;
		size_t s, n;
		mh_trim_unicode(published + debut, i - debut, &s, &n);
		if (n > 0) {
			int r = publication(published + debut + s, n, fn, ctx);
			if (r < 0)
				return -1;
			total += r;
		}
		debut = i + 1;
	}
	return total;
}
