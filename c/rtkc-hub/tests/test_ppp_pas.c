/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <assert.h>
#include "../src/ppp_post.c"

int main(void)
{
	static run_state st;
	static const post_args options = {.has_dec = true, .dec = 0.2};
	st.args = &options;
	for (int i = 0; i < 100; i++) {
		ge_epoch t = {.sec = 100 + i / 10, .frac = (i % 10) / 10.0};
		assert(keep(&st, t) == (i % 2 == 0));
	}
	return 0;
}
