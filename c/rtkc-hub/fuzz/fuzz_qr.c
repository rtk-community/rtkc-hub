/*
 * Cible libFuzzer : QR code (src/qr.c, conversion de la crate qrcode 0.14.1). L'entrée du hub est
 * l'adresse otpauth (ASCII), mais l'encodeur accepte tout octet : modes numérique, alphanumérique,
 * octet et kanji (paires Shift-JIS), toutes les versions. Octet 0 : niveau de correction.
 * Propriétés : jamais de plantage ; en cas de succès, largeur d'une version normale (21 à 177,
 * pas de 4), modules 0 ou 1, motifs de repère en place ; le SVG est bien fermé.
 * Nom affiché (HUB_TOTP_ISSUER, mh_totp_issuer_valide de config.c) : un nom accepté fait 1 à 64 octets, sans
 * « : », sans octet de contrôle ASCII, sans espace en bord, et donne une adresse otpauth qui
 * commence par lui, encodé.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "mfa.h"
#include "qr.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0)
		return 0;
	int ec = data[0] & 3;
	unsigned char *m = nullptr;
	int w = 0;
	if (mh_qr_modules(data + 1, size - 1, ec, &m, &w) == 0) {
		if (w < 21 || w > 177 || (w - 17) % 4 != 0)
			abort();
		for (int i = 0; i < w * w; i++)
			if (m[i] > 1)
				abort();
		/* coin du motif de repère en haut à gauche : foncé ; séparateur : clair */
		if (m[0] != 1 || m[7] != 0 || m[(size_t)w * 7] != 0)
			abort();
		free(m);
	}
	if (ec == 1) {
		mh_buf svg;
		mh_buf_init(&svg, 0);
		if (mh_qr_svg((const char *)data + 1, size - 1, &svg) == 0 &&
		    (svg.len < 9 || memcmp(svg.data + svg.len - 9, "\"/></svg>", 9) != 0))
			abort();
		mh_buf_free(&svg);
	}
	const char *t = (const char *)data + 1;
	size_t tn = size - 1;
	if (mh_totp_issuer_valide(t, tn)) {
		if (tn == 0 || tn > MH_TOTP_ISSUER_MAX || t[0] == ' ' || t[tn - 1] == ' ')
			abort();
		for (size_t i = 0; i < tn; i++)
			if (t[i] == ':' || (unsigned char)t[i] < 0x20 || t[i] == 0x7f)
				abort();
		static const unsigned char sec[20] = {0};
		mh_buf u;
		mh_buf_init(&u, 0);
		mh_otpauth_uri(t, tn, "a@b", 3, sec, sizeof sec, &u);
		/* le premier « : » après le préfixe suit exactement le nom encodé (1 ou 3 octets par octet) */
		size_t enc = 0;
		for (size_t i = 0; i < tn; i++) {
			unsigned char c = (unsigned char)t[i];
			enc += ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				c == '-' || c == '.' || c == '_' || c == '~') ? 1 : 3;
		}
		if (mh_buf_failed(&u) || u.len < 15 + enc + 1 || memcmp(u.data, "otpauth://totp/", 15) != 0 ||
		    strcspn(u.data + 15, ":") != enc)
			abort();
		mh_buf_free(&u);
	}
	return 0;
}
