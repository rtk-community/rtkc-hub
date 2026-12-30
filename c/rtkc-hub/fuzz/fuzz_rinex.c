/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Entrées des travaux RINEX et PPK des rovers et du portail RINEX : journal RTCM 3 téléversé
 * (ppk::decode_bounded, decode), heure d'archive brute ou compressée (archive::read_hour, build :
 * flux, décimation, écriture RINEX), compression gzip de flate2 (relue par zlib : doit rendre
 * l'entrée), corps JSON de POST /rover/rinex (RinexBody, serde_json en deny_unknown_fields).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include "archive.h"
#include "gz.h"
#include "ppk.h"
#include "serde.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static char dir[64];

static const char *tmpdir(void)
{
	if (!dir[0]) {
		snprintf(dir, sizeof dir, "/tmp/fuzz-rinex-%ld", (long)getpid());
		char p[128];
		snprintf(p, sizeof p, "%s/FZ/20261031", dir);
		char cmd[160];
		snprintf(cmd, sizeof cmd, "%s", p);
		for (char *s = cmd + 1; *s; s++)
			if (*s == '/') {
				*s = 0;
				(void)mkdir(cmd, 0700);
				*s = '/';
			}
		(void)mkdir(cmd, 0700);
	}
	return dir;
}

static void put(const char *path, const uint8_t *d, size_t n)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	if (n)
		(void)fwrite(d, 1, n, f);
	fclose(f);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	unsigned mode = data[0] % 5;
	const uint8_t *d = data + 1;
	size_t n = size - 1;
	if (mode == 0) {
		mh_ppk_decoded a, b;
		char err[256];
		if (mh_ppk_decode_bounded(d, n, 1793438400.0, &a, err, sizeof err) == 0)
			mh_ppk_decoded_free(&a);
		if (mh_ppk_decode(d, n, 1793438400.0, &b) == 0)
			mh_ppk_decoded_free(&b);
		/* Date du journal : paramètre near, lecture, puis contrôle par les mesures. */
		double near;
		mh_ppk_date date;
		(void)mh_ppk_near((const char *)d, n < 40 ? n : 40, 1793438400.0, &near, err, sizeof err);
		if (mh_ppk_dater(d, n, 1793438400.0, false, 0.0, &date, err, sizeof err) == 0 &&
		    mh_ppk_decode_bounded(d, n, date.debut_unix, &a, err, sizeof err) == 0) {
			const double ici[3] = {4.5e6, 2.4e5, 4.5e6};
			bool vue;
			(void)mh_ppk_date_plausible(a.epochs, a.n, &a.nav, ici, &vue);
			mh_ppk_decoded_free(&a);
		}
	} else if (mode == 1 || mode == 2) {
		const char *base = tmpdir();
		char p[160];
		snprintf(p, sizeof p, "%s/FZ/20261031/09.rtcm3", base);
		unlink(p);
		char g[170];
		snprintf(g, sizeof g, "%s.gz", p);
		unlink(g);
		put(mode == 1 ? p : g, d, n);
		mh_arch_hour h = {.path = mode == 1 ? p : g, .hour = 1793437200};
		mh_arch_request r = {.mountpoint = "FZ",
				     .from_ms = 1793437200000LL,
				     .to_ms = 1793440800000LL,
				     .interval_s = n ? 1.0 + (double)(d[0] % 30) : 1.0,
				     .systems = {GC_GPS, GC_GALILEO, GC_GLONASS, GC_BEIDOU},
				     .nsystems = 4,
				     .antenna_type = "",
				     .receiver_type = "RTCM"};
		mh_arch_product pr;
		char err[256];
		if (mh_archive_build(&h, 1, &r, &pr, err, sizeof err) == 0)
			mh_arch_product_free(&pr);
	} else if (mode == 3) {
		mh_buf g;
		mh_buf_init(&g, 0);
		if (mh_gzip_flate2(d, n, &g) == 0) {
			unsigned char *back = malloc(n + 1);
			z_stream z;
			memset(&z, 0, sizeof z);
			if (!back || inflateInit2(&z, 16 + MAX_WBITS) != Z_OK)
				__builtin_trap();
			z.next_in = (Bytef *)g.data;
			z.avail_in = (uInt)g.len;
			z.next_out = back;
			z.avail_out = (uInt)(n + 1);
			int zr = inflate(&z, Z_FINISH);
			if (zr != Z_STREAM_END || z.total_out != n || (n && memcmp(back, d, n) != 0))
				__builtin_trap();
			inflateEnd(&z);
			free(back);
		}
		mh_buf_free(&g);
	} else {
		mh_field f[6] = {
		    {.name = "mountpoint", .type = MH_T_STR},
		    {.name = "from_utc", .type = MH_T_STR},
		    {.name = "to_utc", .type = MH_T_STR},
		    {.name = "interval_s", .type = MH_T_F64, .dflt = true},
		    {.name = "systems", .type = MH_T_STRVEC, .dflt = true},
		    {.name = "format", .type = MH_T_STR, .dflt = true},
		};
		mh_buf e;
		mh_buf_init(&e, 0);
		(void)mh_serde_struct_plain((const char *)d, n, "RinexBody", f, 6, true, &e);
		mh_buf_free(&e);
		mh_fields_free(f, 6);
	}
	return 0;
}
