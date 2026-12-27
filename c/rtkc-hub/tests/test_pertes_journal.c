/* SPDX-License-Identifier: AGPL-3.0-or-later
 * La file n'est jamais vidée par un autre fil dans cet essai. */
#include <assert.h>
#include "../src/journal.c"
int main(void)
{
	assert(!pthread_cond_init(&cv, nullptr));
	running=true;
	for (size_t i=0;i<QMAX;++i)
		hook(MH_LOG_ERROR,"poller.c","essai");
	assert(qn==QMAX && !mh_journal_perdus());
	for (int i=0;i<7;i++)
		hook(MH_LOG_ERROR,"poller.c","essai");
	assert(mh_journal_perdus()==7);
	stopping=true;
	hook(MH_LOG_ERROR,"poller.c","essai");
	assert(mh_journal_perdus()==7);
	for (size_t i=0;i<QMAX;++i) {
		free(q[i].msg);
		free(q[i].code);
	}
	assert(!pthread_cond_destroy(&cv));
	puts("Journal : 1000 places, 7 pertes exactes");
	return 0;
}
