/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle croisé d'un enregistrement RTCM SSR : tramage, types, décodage SSR. Port de
 * crates/gnss-codec/examples/ssr_corpus.rs (outil de diagnostic, jamais livré).
 *
 *   ssr_corpus fichier.rtcm3 [taille_morceau]
 *
 * Comme le Rust : fichier absent des arguments ou illisible, le programme s'arrête comme une
 * panique de Rust (message « fichier RTCM attendu » ou « lecture: Os { … } », code 101).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "buf.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_ssr.h"
#include "ppp_cli.h"
#include "query.h"

static const char *const KINDS[8] = {"Orbit",	      "Clock",	   "CodeBias", "OrbitClock",
				     "Ura",	      "HighRateClock", "PhaseBias", "Vtec"};

/* ErrorKind de Rust (Debug) pour quelques numéros d'erreur de Linux. */
static const char *kind_of(int e)
{
	switch (e) {
	case 2:
		return "NotFound";
	case 13:
	case 1:
		return "PermissionDenied";
	case 21:
		return "IsADirectory";
	case 20:
		return "NotADirectory";
	case 40:
		return "FilesystemLoop";
	case 36:
		return "InvalidFilename";
	default:
		return "Uncategorized";
	}
}

/* Panique de Rust : emplacement de l'appel dans ssr_corpus.rs, fil principal (son numéro est
 * celui du processus). */
[[noreturn]] static void panique(const char *lieu, const char *msg)
{
	fprintf(stderr,
		"\nthread 'main' (%ld) panicked at crates/gnss-codec/examples/ssr_corpus.rs:%s:\n%s\n"
		"note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace\n",
		(long)getpid(), lieu, msg);
	exit(101);
}

typedef struct {
	uint16_t t;
	size_t n, ok;
} type_n;
typedef struct {
	uint16_t p;
	uint8_t s;
	size_t n;
} prov_n;
typedef struct {
	uint16_t p;
	uint8_t s;
	uint8_t kind;
	size_t n[256];
} iod_n;

static int cmp_type(const void *a, const void *b)
{
	const type_n *x = a, *y = b;
	return (x->t > y->t) - (x->t < y->t);
}

static int cmp_prov(const void *a, const void *b)
{
	const prov_n *x = a, *y = b;
	if (x->p != y->p)
		return (x->p > y->p) - (x->p < y->p);
	return (x->s > y->s) - (x->s < y->s);
}

static int cmp_iod(const void *a, const void *b)
{
	const iod_n *x = a, *y = b;
	if (x->p != y->p)
		return (x->p > y->p) - (x->p < y->p);
	if (x->s != y->s)
		return (x->s > y->s) - (x->s < y->s);
	return strcmp(KINDS[x->kind], KINDS[y->kind]);
}

int main(int argc, char **argv)
{
	if (argc < 2)
		panique("10:28", "fichier RTCM attendu");
	size_t chunk = 4096;
	if (argc > 2) {
		/* str::parse::<usize>() réussie, sinon 4096. */
		const char *s = argv[2];
		size_t i = s[0] == '+' && s[1] ? 1 : 0, v = 0;
		bool ok = s[i] != 0;
		for (; ok && s[i]; i++) {
			if (s[i] < '0' || s[i] > '9' || v > (SIZE_MAX - (size_t)(s[i] - '0')) / 10)
				ok = false;
			else
				v = v * 10 + (size_t)(s[i] - '0');
		}
		if (ok)
			chunk = v;
	}
	if (chunk < 1)
		chunk = 1;
	mh_buf data;
	mh_buf_init(&data, SIZE_MAX / 2);
	char err[MH_CLI_ERR];
	if (mh_cli_read(argv[1], &data, err, sizeof err) < 0) {
		/* mh_cli_read donne le Display ; le Rust affiche le Debug de io::Error. */
		int e = 0;
		char msg[MH_CLI_ERR + 128];
		char *p = strstr(err, " (os error ");
		if (p) {
			e = atoi(p + 11);
			*p = 0;
		}
		snprintf(msg, sizeof msg, "lecture: Os { code: %d, kind: %s, message: \"%s\" }", e, kind_of(e), err);
		panique("12:37", msg);
	}
	gc_framer fr;
	gc_framer_init(&fr);
	type_n *types = nullptr;
	prov_n *provs = nullptr;
	iod_n *iods = nullptr;
	size_t nt = 0, np = 0, ni = 0, ct = 0, cp = 0, ci = 0, nframes = 0, bytes = 0;
	bool oom = false;
	for (size_t off = 0; off < data.len && !oom; off += chunk) {
		size_t n = data.len - off < chunk ? data.len - off : chunk;
		if (gc_framer_push(&fr, (const uint8_t *)data.data + off, n) != GC_OK) {
			oom = true;
			break;
		}
		gc_frame f;
		while (gc_framer_next_frame(&fr, &f) == GC_OK) {
			nframes++;
			bytes += f.len;
			uint16_t t = gc_frame_msg_type(f.raw, f.len);
			size_t k = 0;
			while (k < nt && types[k].t != t)
				k++;
			if (k == nt) {
				if (nt == ct) {
					ct = ct ? ct * 2 : 16;
					type_n *a = realloc(types, ct * sizeof *a);
					if (!a) {
						oom = true;
						break;
					}
					types = a;
				}
				types[nt++] = (type_n){t, 0, 0};
			}
			types[k].n++;
			size_t po, pl;
			gc_frame_payload(f.raw, f.len, &po, &pl);
			gc_ssr_message m;
			if (gc_decode_ssr(f.raw + po, pl, &m) != GC_OK)
				continue;
			types[k].ok++;
			uint16_t pid = m.header.provider_id;
			uint8_t sid = m.header.solution_id, iod = m.header.iod_ssr, kind = (uint8_t)m.header.kind;
			gc_ssr_message_free(&m);
			size_t q = 0;
			while (q < np && !(provs[q].p == pid && provs[q].s == sid))
				q++;
			if (q == np) {
				if (np == cp) {
					cp = cp ? cp * 2 : 8;
					prov_n *a = realloc(provs, cp * sizeof *a);
					if (!a) {
						oom = true;
						break;
					}
					provs = a;
				}
				provs[np++] = (prov_n){pid, sid, 0};
			}
			provs[q].n++;
			q = 0;
			while (q < ni && !(iods[q].p == pid && iods[q].s == sid && iods[q].kind == kind))
				q++;
			if (q == ni) {
				if (ni == ci) {
					ci = ci ? ci * 2 : 8;
					iod_n *a = realloc(iods, ci * sizeof *a);
					if (!a) {
						oom = true;
						break;
					}
					iods = a;
				}
				iods[ni] = (iod_n){.p = pid, .s = sid, .kind = kind};
				ni++;
			}
			iods[q].n[iod]++;
		}
	}
	if (oom) {
		fprintf(stderr, "memory allocation failed\n");
		abort();
	}
	if (nt)
		qsort(types, nt, sizeof *types, cmp_type);
	if (np)
		qsort(provs, np, sizeof *provs, cmp_prov);
	if (ni)
		qsort(iods, ni, sizeof *iods, cmp_iod);
	printf("octets %zu ; trames %zu (%zu octets) ; CRC rejetés %llu ; octets écartés %llu\n", data.len, nframes,
	       bytes, (unsigned long long)fr.crc_errors, (unsigned long long)fr.discarded);
	for (size_t i = 0; i < nt; i++)
		printf("type %5u : %5zu trames, %5zu décodées SSR\n", types[i].t, types[i].n, types[i].ok);
	for (size_t i = 0; i < np; i++)
		printf("fournisseur %u solution %u : %zu\n", provs[i].p, provs[i].s, provs[i].n);
	for (size_t i = 0; i < ni; i++) {
		printf("IOD SSR %u/%u %-12s :", iods[i].p, iods[i].s, KINDS[iods[i].kind]);
		bool premier = true;
		for (size_t v = 0; v < 256; v++)
			if (iods[i].n[v]) {
				printf("%s%zu×%zu", premier ? " " : " ", v, iods[i].n[v]);
				premier = false;
			}
		printf("\n");
	}
	free(types);
	free(provs);
	free(iods);
	gc_framer_free(&fr);
	mh_buf_free(&data);
	return 0;
}
