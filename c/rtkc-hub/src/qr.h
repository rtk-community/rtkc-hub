/*
 * QR code SVG identique à la crate Rust qrcode 0.14.1 (mfa::qr_svg du hub) : voir qr.c.
 */
#ifndef MH_QR_H
#define MH_QR_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* Modules du QR code (niveau de correction ec : 0 L, 1 M, 2 Q, 3 H) : *out alloué (largeur²
 * octets, 1 = foncé, ligne par ligne), à libérer avec free. 0, ou -1 (données trop longues,
 * mémoire). Fonction pure : fuzzée. */
NODISCARD int mh_qr_modules(const unsigned char *d, size_t n, int ec, unsigned char **out, int *width);
/* mfa::qr_svg : SVG ajouté à `out` (niveau M, 200 × 200 au moins, zone calme). 0, ou -1. */
NODISCARD int mh_qr_svg(const char *text, size_t n, mh_buf *out);

#endif
