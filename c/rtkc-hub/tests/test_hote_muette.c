// SPDX-License-Identifier: AGPL-3.0-or-later
#include "hote_muette.h"
#include <stdio.h>
int main(void)
{
	if (mh_hote_muette(true, true, 600000, 600.001) != 1 ||
	    mh_hote_muette(true, true, 600000, 600) != 0 ||
	    mh_hote_muette(true, true, 599999, 601) != -1 ||
	    mh_hote_muette(true, true, 0, 601) != -1 ||
	    mh_hote_muette(true, true, 0, 0) != 0 ||
	    mh_hote_muette(true, true, 800000, -1) != 0 ||
	    mh_hote_muette(false, true, 800000, 900) != 0 ||
	    mh_hote_muette(true, false, 800000, 900) != 2 ||
	    mh_hote_muette(true, false, 599999, 900) != -1 ||
	    mh_hote_muette(true, false, 800000, 5) != 0 ||
	    mh_hote_muette(false, false, 800000, 900) != 0)
		return 1;
	puts("Agent de la machine : 11 décisions vérifiées");
	return 0;
}
