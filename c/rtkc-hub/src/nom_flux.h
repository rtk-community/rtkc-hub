// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef MH_NOM_FLUX_H
#define MH_NOM_FLUX_H

#include <stddef.h>

[[nodiscard]] static inline bool mh_valid_mountpoint(const char *m, size_t n)
{
	if (n == 0 || n > 100)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = m[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		      c == '_' || c == '-' || c == '.'))
			return false;
	}
	return true;
}

#endif
