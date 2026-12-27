/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_NOM_TLS_H
#define MH_NOM_TLS_H
#include <string.h>

static inline bool mh_tls_nom_dns(const char *s)
{
	size_t n = strlen(s), label = 0;
	bool lettre = false, point = false;
	if (n > 253)
		return false;
	for (size_t i = 0; i < n; ++i) {
		char ch = s[i];
		if (ch == '.') {
			if (!label || s[i - 1] == '-')
				return false;
			label = 0;
			lettre = false;
			point = true;
			continue;
		}
		if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))
			lettre = true;
		else if (!(ch >= '0' && ch <= '9') && !(ch == '-' && label))
			return false;
		if (++label > 63)
			return false;
	}
	return point && lettre && s[n - 1] != '-';
}

#endif
