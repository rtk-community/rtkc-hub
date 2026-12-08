/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Compression gzip identique à celle du hub Rust (flate2 1.1 + miniz_oxide 0.9) : voir gz.c. */
#ifndef MH_GZ_H
#define MH_GZ_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* GzEncoder::new(Vec::new(), Compression::default()) puis write_all et finish : flux gzip ajouté
 * à `out`. 0, ou -1 (mémoire). */
NODISCARD int mh_gzip_flate2(const void *data, size_t n, mh_buf *out);

#endif
