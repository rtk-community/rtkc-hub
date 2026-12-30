/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du lot C de gnss_qc. Première moitié des octets : flux d'éphémérides (EphStore), trames
 * tirées par le Framer, instants tirés des octets (sauts énormes compris), due() en route ; chaque
 * trame rendue doit être une éphéméride connue. Seconde moitié : petit arbre d'archive dont les
 * noms de jour et d'heure et le contenu viennent des octets (sous $TMPDIR), puis compress_closed,
 * purge, Archiver::push, place prise et effacement (archive_garde.h), sans plantage ni fuite (les octets du .gz sont comparés à ceux du
 * Rust par tools/compare_qc.py).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "archive.h"
#include "archive_garde.h"
#include "ephstream.h"

#include "gnss_codec/gc_frame.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void eph_part(const uint8_t *d, size_t n)
{
	mh_eph_store s;
	mh_eph_init(&s);
	gc_framer fr;
	gc_framer_init(&fr);
	int64_t now = 1793437200000;
	size_t i = 0;
	while (i < n) {
		uint8_t c = d[i++];
		size_t k = c % 71;
		if (k > n - i)
			k = n - i;
		/* addition enveloppante : les instants du Rust compilé en release */
		now = (int64_t)((uint64_t)now + (uint64_t)((c & 0x80) ? (int64_t)(c & 0x7f) * 60000 : (int64_t)c));
		if (c == 0xff)
			now = INT64_MAX - 5;
		(void)gc_framer_push(&fr, d + i, k);
		i += k;
		gc_frame f;
		while (gc_framer_next_frame(&fr, &f) == GC_OK)
			if (mh_eph_push(&s, f.raw, f.len, now, nullptr) < 0)
				abort();
		if (c % 5 == 0) {
			mh_eph_frames o;
			if (mh_eph_due(&s, now, &o) == 0) {
				for (size_t j = 0; j < o.n; j++)
					if (o.len[j] < 6 || !gc_is_ephemeris(gc_frame_msg_type(o.raw[j], o.len[j])))
						abort();
				mh_eph_frames_free(&o);
			}
		}
	}
	gc_framer_free(&fr);
	mh_eph_free(&s);
}

static void rmrf(const char *p)
{
	char cmd[512];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", p);
	if (system(cmd) != 0)
		abort();
}

/* nom tiré des octets (sans « / » ni zéro), au plus 12 octets */
static size_t name_of(const uint8_t *d, size_t n, char *out)
{
	size_t k = 0;
	while (k < n && k < 12 && d[k] != '/' && d[k] != 0 && d[k] != '\'')
		k++;
	memcpy(out, d, k);
	out[k] = 0;
	if (!k || !strcmp(out, ".") || !strcmp(out, ".."))
		snprintf(out, 16, "x");
	return k + 1;
}

static void arch_part(const uint8_t *d, size_t n)
{
	static char base[256];
	if (!*base) {
		const char *t = getenv("TMPDIR");
		snprintf(base, sizeof base, "%s/fuzz-archive-%d", t && *t ? t : "/tmp", (int)getpid());
	}
	rmrf(base);
	char p[512], day[16], hour[16];
	snprintf(p, sizeof p, "%s/CT01", base);
	if (mkdir(base, 0777) || mkdir(p, 0777))
		abort();
	size_t i = 0;
	for (int e = 0; e < 4 && i < n; e++) {
		i += name_of(d + i, n - i, day);
		i += i < n ? name_of(d + i, n - i, hour) : 0;
		snprintf(p, sizeof p, "%s/CT01/%s", base, day);
		(void)mkdir(p, 0777);
		snprintf(p, sizeof p, "%s/CT01/%s/%s", base, day, hour);
		FILE *f = fopen(p, "wb");
		if (f) {
			size_t k = i < n ? d[i] % 200 : 0;
			if (k > n - i)
				k = n - i;
			fwrite(d + i, 1, k, f);
			i += k;
			fclose(f);
		}
	}
	int64_t now = 1793437200 + (int64_t)(n ? d[0] : 0) * 86400 * 30;
	size_t cnt;
	uint64_t sv;
	(void)mh_archive_compress_closed(base, now, &cnt, &sv, nullptr, nullptr);
	(void)mh_archive_purge(base, n ? d[n - 1] % 90 : 1, now, &cnt);
	mh_archiver a;
	if (mh_archiver_new(&a, base, "CT01")) {
		mh_archiver_push(&a, d, n, now, nullptr, nullptr);
		mh_archiver_free(&a);
	}
	mh_arch_place *pl;
	size_t np;
	if (mh_archive_places(base, nullptr, now, &pl, &np) != 0 || np > 1)
		abort();
	mh_archive_places_free(pl, np);
	(void)mh_archive_effacer(base, nullptr, &sv);
	rmrf(base);
}

/* Réglage de l'enregistrement : durées toujours dans leurs bornes. */
static void reglage_part(const uint8_t *d, size_t n)
{
	char txt[400];
	n = n < sizeof txt - 1 ? n : sizeof txt - 1;
	memcpy(txt, d, n);
	txt[n] = 0;
	mh_arch_reglage r;
	mh_archive_resoudre(txt, 30, &r);
	if (!r.reglage || r.jours < 0 || r.garde < r.jours || r.garde > MH_ARCHIVE_JOURS_MAX || (r.illisible && r.garde))
		abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	reglage_part(data, size);
	eph_part(data, size / 2);
	arch_part(data + size / 2, size - size / 2);
	return 0;
}
