/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * PEM et base64 comme les crates du hub Rust : pem 4.0.0 (pem::parse, pem::encode_config en fins
 * de ligne LF, comme rcgen les écrit) sur base64 0.23.1 (engine STANDARD : bourrage canonique,
 * bits de fin nuls). Mêmes acceptations, mêmes refus, mêmes messages au caractère près
 * (PemError et DecodeError : « malformedframing », « invalid data: Invalid symbol 61, offset 3. »…).
 */
#ifndef MH_PEM_H
#define MH_PEM_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

typedef struct {
	char *tag;          /* étiquette (« CERTIFICATE »), allouée */
	unsigned char *der; /* contenu décodé (alloué, non nul même vide) */
	size_t len;
} mh_pem;

/* pem::parse sur un texte (UTF-8, peut contenir \0) : 0 et `p` rempli (mh_pem_free), ou -1 et le
 * texte de PemError dans `err`. */
NODISCARD int mh_pem_parse(const char *s, size_t n, mh_pem *p, mh_buf *err);
void mh_pem_free(mh_pem *p);
/* base64::engine::general_purpose::STANDARD.decode : 0 et les octets ajoutés à `out`, ou -1 et le
 * texte de DecodeError dans `err`. */
NODISCARD int mh_b64_std_decode_ex(const unsigned char *in, size_t n, mh_buf *out, mh_buf *err);
/* pem::encode_config(Pem::new(tag, der), LF) : lignes de 64 caractères. */
void mh_pem_encode(const char *tag, const unsigned char *der, size_t n, mh_buf *out);
/* tls::fingerprint : pem::parse puis SHA-256 du contenu, « AA:BB:… » (95 caractères). */
NODISCARD bool mh_pem_fingerprint(const char *t, size_t n, char out[100]);

#endif
