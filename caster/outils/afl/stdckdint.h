// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Pour AFL++ seulement (outils/afl.sh) : son compilateur (clang 17) n'a pas encore <stdckdint.h>
// de C23. Mêmes définitions que l'en-tête de gcc-14 : les fonctions intégrées de dépassement.
#ifndef CASTER_AFL_STDCKDINT_H
#define CASTER_AFL_STDCKDINT_H
#define ckd_add(r, a, b) __builtin_add_overflow((a), (b), (r))
#define ckd_sub(r, a, b) __builtin_sub_overflow((a), (b), (r))
#define ckd_mul(r, a, b) __builtin_mul_overflow((a), (b), (r))
#endif
