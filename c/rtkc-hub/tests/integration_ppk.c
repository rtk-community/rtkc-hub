/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Contrats d’intégration du décodeur PPK, avant le calcul qui exige une archive de la base.
 * Un seul satellite fixe permet de faire varier uniquement la cadence des observations. */
#include <stdio.h>
#include <string.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_engine/ge_obs.h"
#include "ppk.h"

static bool journal(mh_buf *b, ge_epoch debut, size_t n, double pas)
{
	ge_obs_signal signal = {.sig = gc_signal_new(1, 'C'),
				.has_code = true,
				.code = 21000000.0,
				.has_phase = true,
				.phase = 21000000.0 / 0.19,
				.has_cnr = true,
				.cnr = 44.0,
				.has_lock = true,
				.lock_ms = 1000};
	ge_sat_obs sat = {.sat = gc_sat_new(GC_GPS, 5), .signals = &signal, .n_signals = 1};
	ge_epoch_obs e = {.station_id = 1, .sats = &sat, .n_sats = 1};
	for (size_t i = 0; i < n; i++) {
		e.t = ge_epoch_add_secs(debut, (double)i * pas);
		ge_payloads p = {0};
		uint8_t trame[GC_MAX_FRAME];
		size_t taille = 0;
		bool ok = ge_encode_msm7(&e, 1, &p) == GC_OK && p.n == 1 &&
			  gc_encode_frame(p.items[0].data, p.items[0].len, trame, sizeof trame, &taille) == GC_OK;
		ge_payloads_free(&p);
		if (!ok)
			return false;
		mh_buf_put(b, trame, taille);
		if (mh_buf_failed(b))
			return false;
	}
	return true;
}

static int mesurer(size_t n, double pas, bool brut)
{
	ge_epoch debut = ge_epoch_from_gps_civil(2026, 11, 5, 12, 0, 0);
	mh_buf b;
	mh_buf_init(&b, 0);
	if (!journal(&b, debut, n, pas)) {
		mh_buf_free(&b);
		return 1;
	}
	char err[256] = {0};
	mh_ppk_decoded d;
	double t = ge_epoch_to_unix_utc(debut, nullptr);
	int rc = brut ? mh_ppk_decode((const uint8_t *)b.data, b.len, t, &d)
		      : mh_ppk_decode_bounded((const uint8_t *)b.data, b.len, t, &d, err, sizeof err);
	mh_buf_free(&b);
	if (rc) {
		fprintf(stderr, "lecture PPK impossible (%s)\n", err);
		return 1;
	}
	if (d.n)
		printf("%zu %.9f\n", d.n, ge_epoch_diff(d.epochs[d.n - 1].t, d.epochs[0].t));
	size_t lus = d.n;
	mh_ppk_decoded_free(&d);
	return lus ? 0 : 1;
}

int main(int argc, char **argv)
{
	if (argc == 2) {
		if (!strcmp(argv[1], "brut"))
			return mesurer(20000, 0.002, true);
		if (!strcmp(argv[1], "1hz"))
			return mesurer(600, 1.0, false);
		if (!strcmp(argv[1], "20hz"))
			return mesurer(600, 0.05, false);
	}
	return 2;
}
