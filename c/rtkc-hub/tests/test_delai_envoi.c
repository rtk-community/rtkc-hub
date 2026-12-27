/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "../src/ntrip.c"

int main(void)
{
	mh_ntrip c = {0};
	c.base = event_base_new();
	assert(c.base);
	c.timer = evtimer_new(c.base, on_timer, &c);
	assert(c.timer);
	struct bufferevent *paire[2];
	assert(bufferevent_pair_new(c.base, 0, paire) == 0);
	c.bev = paire[0];
	char err[128] = "";
	assert(bufferevent_disable(c.bev, EV_WRITE) == 0);
	assert(bufferevent_write(c.bev, "test", 4) == 0);
	int64_t debut = mono_ms();
	assert(drain(&c, err, sizeof err) == -1);
	int64_t ms = mono_ms() - debut;
	assert(ms >= 10000 && ms < 12000 && strstr(err, "délai dépassé (envoi)"));
	assert(bufferevent_enable(paire[1], EV_READ) == 0);
	assert(bufferevent_enable(c.bev, EV_WRITE) == 0);
	assert(drain(&c, err, sizeof err) == 0);
	assert(evbuffer_get_length(bufferevent_get_input(paire[1])) == 4);
	bufferevent_free(paire[0]);
	bufferevent_free(paire[1]);
	event_free(c.timer);
	event_base_free(c.base);
	return 0;
}
