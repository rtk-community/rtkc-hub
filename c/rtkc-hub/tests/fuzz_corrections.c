/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "corrections.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *s = json_loadb((const char *)data,size,JSON_REJECT_DUPLICATES,nullptr);
	json_decref(mh_corr_mounts(s));
	mh_corr_input in = {.net=json_pack("{s:O}","snapshot",s ? s : json_null()),.now_ms=1,.snapshot_ms=1};
	json_decref(mh_corr_report(&in));
	json_decref(in.net);
	json_decref(s);
	return 0;
}
