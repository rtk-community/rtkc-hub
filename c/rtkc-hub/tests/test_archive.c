/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du lot C de gnss_qc : flux d'éphémérides du réseau (src/ephstream.c, essai
 * dedoublonnage_et_rediffusion de ephstream.rs) et écriture de l'archive RTCM (src/archive_w.c,
 * essais chemins_et_purge et heures_closes_compressees de archive.rs), plus les deux cas où le
 * Rust s'arrête en erreur. La comparaison au bit près avec le Rust est faite par
 * tools/compare_qc.py (oracle-qc, commandes eph, arch, purge et compresse).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "archive.h"
#include "ephstream.h"

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_time.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

/* eph_1019 de l'essai Rust : trame entière dans f (rend sa longueur). */
static size_t eph_1019(unsigned prn, unsigned iode, uint8_t *f, size_t cap)
{
	uint8_t p[32];
	gc_bitwriter w;
	gc_bw_init(&w, p, sizeof p);
	gc_bw_u(&w, 1019, 12);
	gc_bw_u(&w, prn, 6);
	gc_bw_u(&w, 2300, 10);
	gc_bw_u(&w, 0, 4);
	gc_bw_u(&w, 1, 2);
	gc_bw_u(&w, 0, 14);
	gc_bw_u(&w, iode, 8);
	gc_bw_u(&w, (uint64_t)prn * 7 + iode, 64);
	size_t n = 0;
	if (gc_encode_frame(p, gc_bw_len_bytes(&w), f, cap, &n) != GC_OK)
		return 0;
	return n;
}

static int push(mh_eph_store *s, unsigned prn, unsigned iode, int64_t ms)
{
	uint8_t f[64];
	size_t n = eph_1019(prn, iode, f, sizeof f);
	return mh_eph_push(s, f, n, ms, nullptr);
}

static size_t due(mh_eph_store *s, int64_t ms)
{
	mh_eph_frames d;
	if (mh_eph_due(s, ms, &d) != 0)
		return (size_t)-1;
	size_t n = d.n;
	mh_eph_frames_free(&d);
	return n;
}

static void dedoublonnage_et_rediffusion(void)
{
	mh_eph_store s;
	mh_eph_init(&s);
	CHECK(push(&s, 1, 10, 0) == 1);
	CHECK(push(&s, 1, 10, 100) == 0); /* même publication : doublon */
	CHECK(push(&s, 2, 20, 100) == 1);
	CHECK(push(&s, 1, 11, 200) == 1); /* nouvelle publication */
	CHECK(s.n == 2 && s.duplicates == 1 && s.received == 4);
	CHECK(due(&s, 200) == 2);
	/* rien avant la rediffusion ; puis le jeu complet */
	CHECK(due(&s, 5000) == 0);
	CHECK(due(&s, 200 + MH_EPH_REBROADCAST_S * 1000) == 2);
	/* une éphéméride nouvelle part aussitôt, seule */
	CHECK(push(&s, 3, 1, 40000) == 1);
	CHECK(due(&s, 40000) == 1);
	/* périmée après 4 h */
	CHECK(due(&s, 200 + 4 * 3600 * 1000 + 1) == 1);
	char sys[8];
	size_t cnt[8];
	CHECK(mh_eph_summary(&s, sys, cnt, 8) == 1 && sys[0] == 'G' && cnt[0] == 1);
	/* trame qui n'est pas une éphéméride : ignorée, non comptée */
	uint8_t f[16], p[2] = {0x3e, 0xd0};
	size_t n = 0;
	CHECK(gc_encode_frame(p, 2, f, sizeof f, &n) == GC_OK && mh_eph_push(&s, f, n, 0, nullptr) == 0);
	CHECK(s.received == 5);
	mh_eph_free(&s);
	mh_eph_init(&s);
	CHECK(push(&s, 1, 10, 0) == 1);
	CHECK(push(&s, 1, 11, 1000) == 1);
	CHECK(push(&s, 1, 10, 2000) == 0);
	CHECK(push(&s, 1, 11, 3000) == 0);
	CHECK(s.received == 4 && s.duplicates == 2);
	CHECK(push(&s, 1, 10, 61000) == 1);
	mh_eph_free(&s);
}

static bool exists(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0;
}

static char tmpd[256];

static const char *at(const char *rel)
{
	static char b[4][512];
	static int k;
	k = (k + 1) % 4;
	snprintf(b[k], sizeof b[k], "%s/%s", tmpd, rel);
	return b[k];
}

static int rmrf(const char *p)
{
	char cmd[600];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", p);
	return system(cmd);
}

/* 2026-11-02 07:30:00 UTC */
#define T0 1793604600LL

static void chemins_et_purge(void)
{
	mh_archiver a;
	CHECK(mh_archiver_new(&a, tmpd, "CT01"));
	mh_archiver_push(&a, "abc", 3, T0, nullptr, nullptr);
	mh_archiver_push(&a, "def", 3, T0 + 3600, nullptr, nullptr);
	CHECK(exists(at("CT01/20261102/07.rtcm3")));
	CHECK(exists(at("CT01/20261102/08.rtcm3")));
	CHECK(a.bytes == 6 && a.errors == 0);
	mh_arch_hour *h = nullptr;
	size_t nh = 0;
	CHECK(mh_archive_hours(tmpd, "CT01", T0, T0 + 40 * 60, &h, &nh) == 0 && nh == 2);
	mh_archive_hours_free(h, nh);
	int64_t old = T0 - 40 * 86400LL; /* 2026-09-23 */
	mh_archiver b;
	CHECK(mh_archiver_new(&b, tmpd, "CT01"));
	mh_archiver_push(&b, "x", 1, old, nullptr, nullptr);
	CHECK(exists(at("CT01/20260923/07.rtcm3")));
	size_t n;
	CHECK(mh_archive_purge(tmpd, 30, T0, &n) == 0 && n == 1);
	CHECK(!exists(at("CT01/20260923")));
	mh_archiver c;
	CHECK(!mh_archiver_new(&c, tmpd, "../etc"));
	mh_archiver_free(&c);
	mh_archiver_free(&a);
	mh_archiver_free(&b);
	/* Duration::days hors bornes : le Rust s'arrête en erreur */
	CHECK(mh_archive_purge(tmpd, 1000000000000000LL, T0, &n) == MH_ARCH_PANIC);
	/* borne basse de horodate (−262 143-01-01) : 96 486 051 jours avant T0 au plus */
	CHECK(mh_archive_purge(tmpd, 96486051, T0, &n) == 0);
	CHECK(mh_archive_purge(tmpd, 96486052, T0, &n) == MH_ARCH_PANIC);
	CHECK(rmrf(at("CT01")) == 0);
}

static int nwarn;

static void on_warn(void *ctx, const char *msg)
{
	(void)ctx;
	(void)msg;
	nwarn++;
}

static void heures_closes_compressees(void)
{
	int64_t now = 1793614800; /* 2026-11-02 10:20:00 UTC */
	size_t dn = 20000 * 4;
	uint8_t *data = malloc(dn);
	CHECK(data != nullptr);
	if (!data)
		return;
	for (uint32_t i = 0; i < 20000; i++) {
		uint32_t v = i % 97; /* to_le_bytes */
		memcpy(data + i * 4, (uint8_t[]){(uint8_t)v, 0, 0, 0}, 4);
	}
	mh_archiver a;
	CHECK(mh_archiver_new(&a, tmpd, "CT01"));
	for (int back = 4; back >= 0; back--)
		if (back != 2)
			mh_archiver_push(&a, data, dn, now - back * 3600, nullptr, nullptr);
	mh_archiver_free(&a);
	size_t n;
	uint64_t saved;
	CHECK(mh_archive_compress_closed(tmpd, now, &n, &saved, on_warn, nullptr) == 0);
	/* 06 h et 07 h closes depuis plus de 2 h ; 09 h (close depuis 20 min) et 10 h gardées */
	CHECK(n == 2 && saved > 0 && nwarn == 0);
	CHECK(!exists(at("CT01/20261102/06.rtcm3")) && exists(at("CT01/20261102/06.rtcm3.gz")));
	CHECK(!exists(at("CT01/20261102/07.rtcm3")) && exists(at("CT01/20261102/07.rtcm3.gz")));
	CHECK(exists(at("CT01/20261102/09.rtcm3")) && exists(at("CT01/20261102/10.rtcm3")));
	mh_arch_hour *h = nullptr;
	size_t nh = 0;
	CHECK(mh_archive_hours(tmpd, "CT01", now - 5 * 3600, now, &h, &nh) == 0 && nh == 4);
	char err[256];
	for (size_t i = 0; i < nh; i++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		CHECK(mh_archive_read_hour(h[i].path, &b, err, sizeof err) == 0 && b.len == dn && !memcmp(b.data, data, dn));
		mh_buf_free(&b);
	}
	mh_archive_hours_free(h, nh);
	/* chemin trouvé avant la compression, lu après : relu dans le .gz */
	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_archive_read_hour(at("CT01/20261102/06.rtcm3"), &b, err, sizeof err) == 0 && b.len == dn);
	mh_buf_free(&b);
	/* interrompue après le renommage : l'original restant est effacé, rien n'est perdu */
	FILE *f = fopen(at("CT01/20261102/07.rtcm3"), "wb");
	CHECK(f && fwrite(data, 1, dn, f) == dn);
	if (f)
		fclose(f);
	CHECK(mh_archive_compress_closed(tmpd, now, &n, &saved, on_warn, nullptr) == 0 && n == 0);
	CHECK(!exists(at("CT01/20261102/07.rtcm3")));
	mh_buf_init(&b, 0);
	CHECK(mh_archive_read_hour(at("CT01/20261102/07.rtcm3.gz"), &b, err, sizeof err) == 0 && b.len == dn &&
	      !memcmp(b.data, data, dn));
	mh_buf_free(&b);
	/* heure 23 du dernier jour de horodate : start + 1 h déborde, le Rust s'arrête en erreur
	 * (année signée : %Y prend tous les chiffres, le mois vient après une espace) */
	CHECK(mkdir(at("CT01/+262142 1231"), 0777) == 0);
	f = fopen(at("CT01/+262142 1231/23.rtcm3"), "wb");
	CHECK(f != nullptr);
	if (f)
		fclose(f);
	CHECK(mh_archive_compress_closed(tmpd, now, &n, &saved, on_warn, nullptr) == MH_ARCH_PANIC);
	free(data);
	CHECK(rmrf(at("CT01")) == 0);
}

/* Une heure de plus de 16 Mio (plusieurs constellations à 1 Hz, tous signaux) : elle était lue
 * dans un tampon plafonné à 16 Mio, donc jamais compressée, et illisible une fois compressée. */
static void grosse_heure(void)
{
	int64_t now = 1793614800; /* 2026-11-02 10:20:00 UTC */
	size_t dn = (size_t)20 * 1024 * 1024 + 123;
	uint8_t *data = malloc(dn);
	CHECK(data != nullptr);
	if (!data)
		return;
	uint32_t x = 2463534242u;
	for (size_t i = 0; i < dn; i++) { /* peu compressible : suite pseudo-aléatoire fixe */
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		data[i] = (uint8_t)(x >> 8);
	}
	CHECK(mkdir(at("GROS"), 0777) == 0 && mkdir(at("GROS/20261102"), 0777) == 0);
	FILE *f = fopen(at("GROS/20261102/05.rtcm3"), "wb");
	CHECK(f && fwrite(data, 1, dn, f) == dn);
	if (f)
		fclose(f);
	size_t n = 0;
	uint64_t saved = 0;
	nwarn = 0;
	CHECK(mh_archive_compress_closed(tmpd, now, &n, &saved, on_warn, nullptr) == 0);
	CHECK(n == 1 && nwarn == 0);
	CHECK(!exists(at("GROS/20261102/05.rtcm3")) && exists(at("GROS/20261102/05.rtcm3.gz")));
	char err[256] = "";
	mh_buf b;
	mh_buf_init(&b, MH_ARCHIVE_HOUR_MAX); /* le plafond des lecteurs : export et PPK */
	CHECK(mh_archive_read_hour(at("GROS/20261102/05.rtcm3.gz"), &b, err, sizeof err) == 0);
	CHECK(b.len == dn && !memcmp(b.data, data, dn));
	mh_buf_free(&b);
	free(data);
	CHECK(rmrf(at("GROS")) == 0);
}

/* Une phase GPS dont la durée de verrouillage diminue une seule fois.
 * La dernière trame, hors grille à 30 s, reste dans le tampon de fin. */
static void observation_grille(unsigned cas)
{
	const int64_t origine = 1735689600;
	char chemin[1024], err[256] = "";
	snprintf(chemin, sizeof chemin, "%s/essai.rtcm3", tmpd);
	FILE *f = fopen(chemin, "wb");
	CHECK(f != nullptr);
	if (!f)
		return;
	for (unsigned i = 0; i <= 118; i++) {
		uint8_t b[64] = {0}, tr[GC_MAX_FRAME];
		gc_bitwriter w;
		gc_bw_init(&w, b, sizeof b);
		gc_bw_u(&w, 1077, 12);
		gc_bw_u(&w, 1, 12);
		gc_bw_u(&w, (uint32_t)gc_gps_tow_ms((origine + 12 + i * 5) * 1000), 30);
		gc_bw_u(&w, 0, 19);
		gc_bw_u(&w, 1ULL << (cas == 1 && i == 54 ? 62 : 63), 64);
		gc_bw_u(&w, 1ULL << 30, 32);
		gc_bw_u(&w, 1, 1);
		gc_bw_u(&w, 71, 8);
		gc_bw_u(&w, 0, 4 + 10 + 14);
		gc_bw_u(&w, 0, 20);
		gc_bw_u(&w, cas == 2 && i == 60 ? 1u << 23 : 0, 24);
		gc_bw_u(&w, i >= 60 ? 10 : 120, 10);
		gc_bw_u(&w, 0, 1 + 10 + 15);
		size_t len = 0;
		CHECK(!w.overflow && gc_encode_frame(b, gc_bw_len_bytes(&w), tr, sizeof tr, &len) == GC_OK);
		CHECK(fwrite(tr, 1, len, f) == len);
	}
	CHECK(!fclose(f));
	mh_arch_hour h = {.path = chemin, .hour = origine};
	mh_arch_request r = {.mountpoint = "TEST", .receiver_type = "", .antenna_type = "",
			     .from_ms = origine * 1000, .to_ms = (origine + 600) * 1000,
			     .systems = {GC_GPS}, .nsystems = 1, .interval_s = 30};
	mh_arch_product p;
	for (int k = 0; k < 2; k++) {
		int rc = mh_archive_build(&h, 1, &r, &p, err, sizeof err);
		CHECK(!rc);
		if (rc)
			break;
		if (!k) {
			CHECK(p.expected == 20);
			CHECK(p.epochs == 20);
			unsigned n = 0, sauts = 0;
			for (char *l = p.obs; (l = strstr(l, "\nG0")); l += 4) {
				size_t taille = strcspn(l + 1, "\n");
				if (cas == 2 && n == 10)
					CHECK(taille < 33);
				else
					CHECK(taille == (n == (cas == 2 ? 11u : 10u) ? 34u : 33u));
				sauts += taille == 34 && l[34] == '1';
				n++;
			}
			CHECK(n == 20 && sauts == 1);
		} else {
			const char *l = strstr(p.obs, "INTERVAL");
			CHECK(l && l - p.obs >= 60 && strtod(l - 60, nullptr) == 5);
		}
		mh_arch_product_free(&p);
		r.interval_s = 1;
	}
	CHECK(!unlink(chemin));
}

int main(void)
{
	dedoublonnage_et_rediffusion();
	const char *base = getenv("TMPDIR");
	snprintf(tmpd, sizeof tmpd, "%s/test-archive-XXXXXX", base && *base ? base : "/tmp");
	if (!mkdtemp(tmpd)) {
		perror("mkdtemp");
		return 1;
	}
	observation_grille(0);
	observation_grille(1);
	observation_grille(2);
	chemins_et_purge();
	heures_closes_compressees();
	grosse_heure();
	(void)rmdir(tmpd);
	printf("test_archive : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
