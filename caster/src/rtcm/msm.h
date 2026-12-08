// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Conversion d'un message MSM7 en MSM4 (docs/contrats/rtcm-filtre.md § 3), comme le caster en
// service le fait pour `rtcm_filter` (`conversion: msm7_4`, et `msm7_3`, qui chez lui donne aussi
// un MSM4). Structure des MSM : norme RTCM 10403.3 § 3.5.6 (champs DF393 à DF420), vérifiée avec
// le décodeur libre pyrtcm (BSD-3, outil d'essai seulement). Fonctions pures, sans allocation.

#ifndef CASTER_RTCM_MSM_H
#define CASTER_RTCM_MSM_H

#include <stddef.h>

enum {
	RTCM_MSM_ENTETE_BITS = 169, // en-tête fixe, masques des satellites (64) et des signaux (32) compris
	RTCM_MSM_CELLULES_MAX = 64, // satellites x signaux, au plus (norme)
};

// Type MSM7 convertible : 1077 (GPS), 1087 (GLONASS), 1097 (Galileo), 1107 (SBAS), 1117 (QZSS),
// 1127 (BeiDou). 1137 (NavIC) ne l'est pas chez l'actuel (mesuré) : refusé de même.
[[nodiscard]] bool rtcm_msm7_convertible(unsigned int type);

// Indicateur de verrouillage MSM4 (DF402, 4 bits) tiré de l'indicateur étendu MSM7 (DF407,
// 10 bits) : durée minimale de verrouillage en ms, puis 0 sous 32 ms, k pour 2^(k+4) à 2^(k+5) ms,
// 15 au-delà de 524 288 ms. Les valeurs réservées (705 à 1023) donnent 15.
[[nodiscard]] unsigned int rtcm_msm_verrou4(unsigned int df407);

// Convertit la trame RTCM 3 entière `trame` (`n` octets : 0xD3, longueur, message, CRC-24Q ; le
// CRC n'est pas vérifié ici) d'un MSM7 en MSM4 dans `sortie` (`taille` octets, RTCM_TRAME_MAX
// suffisent toujours : le MSM4 est plus court que le MSM7). Rend faux, sans rien écrire d'utile,
// si la trame n'est pas un MSM7 convertible, si satellites x signaux dépasse 64 ou si le message
// est trop court pour ses masques. Les octets du message au-delà des champs sont ignorés.
[[nodiscard]] bool rtcm_msm7_vers_msm4(const unsigned char *trame, size_t n, unsigned char *sortie, size_t taille,
				       size_t *longueur);

#endif
