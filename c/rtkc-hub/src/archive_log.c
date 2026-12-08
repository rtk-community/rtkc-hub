/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Avertissements de l'archive (archive_w.c) au journal, sous le module du Rust
 * (rtkc_hub::archive : tracing::warn! d'Archiver::push et de compress_closed). */
#include "archive.h"
#include "log.h"

void mh_archive_log_warn(void *ctx, const char *msg)
{
	(void)ctx;
	mh_warn("%s", msg);
}
