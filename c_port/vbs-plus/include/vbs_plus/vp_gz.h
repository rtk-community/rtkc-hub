/*
 * Lecture d'un fichier gzip (RFC 1952, données « deflate » de la RFC 1951), écrite ici pour lire
 * les fichiers `.crx.gz` et `.rnx.gz` des archives publiques sans outil extérieur.
 *
 * Tout est vérifié : en-tête, tables de Huffman (ni incomplètes ni surchargées), distances qui
 * remontent avant le début, CRC-32 et longueur de chaque membre. Plusieurs membres à la suite sont
 * concaténés. La sortie est bornée par `limite` (une entrée malveillante ne peut pas faire allouer
 * plus).
 */
#ifndef VP_GZ_H
#define VP_GZ_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"

/* Vrai si les octets commencent comme un fichier gzip (1f 8b). */
bool vp_gz_est(const uint8_t *in, size_t n);
/* Décompresse `in` (n octets) dans *out (alloué, à libérer par free ; un octet nul est ajouté
 * après la fin, hors de *n_out). GC_OK ; GC_ERR_NULL ; GC_ERR_DOMAIN (fichier mal formé, tronqué,
 * CRC ou longueur faux) ; GC_ERR_BUF (sortie de plus de `limite` octets) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_gz_lire(const uint8_t *in, size_t n, size_t limite, uint8_t **out, size_t *n_out);
/* Fichier « .Z » (commande Unix `compress`, codage LZW) : vrai si les octets commencent par 1f 9d. */
bool vp_z_est(const uint8_t *in, size_t n);
/* Décompresse un fichier « .Z ». Mêmes sorties et mêmes codes que vp_gz_lire. */
[[nodiscard]] int vp_z_lire(const uint8_t *in, size_t n, size_t limite, uint8_t **out, size_t *n_out);
/* CRC-32 (polynôme de la RFC 1952) de `n` octets, à la suite de `crc` (0 au début). */
uint32_t vp_gz_crc32(uint32_t crc, const uint8_t *p, size_t n);

#endif
