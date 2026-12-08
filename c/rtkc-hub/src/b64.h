#ifndef MH_B64_H
#define MH_B64_H

#include <stddef.h>

typedef enum { MH_B64_STD, MH_B64_URL } mh_b64_alphabet;

/* Longueur encodée (sans bourrage), sans le zéro final. */
size_t mh_b64_encoded_len(size_t n);
/* Encode `n` octets ; `dst` doit tenir mh_b64_encoded_len(n) + 1 octets. Rend la longueur. */
size_t mh_b64_encode(mh_b64_alphabet a, const unsigned char *src, size_t n, char *dst);
/* Décode strictement ; -1 si invalide ou si le résultat dépasse `cap`. */
int mh_b64_decode(mh_b64_alphabet a, const char *src, size_t n, unsigned char *dst, size_t cap,
		  size_t *out_len);

#endif
