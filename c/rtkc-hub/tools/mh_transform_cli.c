/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Côté C de la comparaison du relais transformateur avec l'oracle Rust (oracle-transform) : même
 * protocole, une commande par ligne (voir oracle-transform/src/main.rs), avec src/transform.c et
 * la boucle de src/transform_main.c (run) sur des morceaux reçus à des instants donnés.
 *
 *   mh-transform-cli < commandes > réponses
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "json.h"
#include "serde.h"
#include "transform.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_geo.h"

#include "mh_common.h"

static int hexv(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

/* « - » : vide. 0, ou -1 si le texte n'est pas de l'hexadécimal. */
static int unhex(const char *s, mh_buf *out)
{
	if (!strcmp(s, "-"))
		return 0;
	size_t n = strlen(s);
	if (n % 2)
		return -1;
	for (size_t i = 0; i < n; i += 2) {
		int a = hexv(s[i]), b = hexv(s[i + 1]);
		if (a < 0 || b < 0)
			return -1;
		mh_buf_putc(out, (char)(a * 16 + b));
	}
	return mh_buf_failed(out) ? -1 : 0;
}

static void hex(const void *p, size_t n, mh_buf *out)
{
	if (!n) {
		mh_buf_putc(out, '-');
		return;
	}
	const unsigned char *b = p;
	for (size_t i = 0; i < n; i++)
		mh_buf_putf(out, "%02x", b[i]);
}

static void hs(const char *s, mh_buf *out)
{
	hex(s, strlen(s), out);
}

/* Chaîne terminée (copie) d'un texte hexadécimal ; nullptr si illisible. */
static char *text(const char *h, size_t *n)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	if (unhex(h, &b) != 0) {
		mh_buf_free(&b);
		return nullptr;
	}
	*n = b.len;
	mh_buf_putc(&b, 0);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	return mh_buf_steal(&b, nullptr);
}

static void regles(char **a, int na, mh_buf *o)
{
	size_t n;
	char *t = na >= 1 ? text(a[0], &n) : nullptr;
	if (!t) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	json_t *v = mh_json_parse_serde(t, n);
	mh_rules_fields x;
	mh_rules_fields_init(&x);
	mh_buf err;
	mh_buf_init(&err, 0);
	if (!v) {
		mh_buf_puts(o, "err ");
		hs("json : texte illisible", o);
	} else if (mh_serde_struct_value(v, "Rules", x.ru, MH_RU_N, true, &err) != 0) {
		mh_buf_puts(&err, "");
		mh_buf_putc(&err, 0);
		mh_buf_puts(o, "err ");
		hs(err.data ? err.data : "", o);
	} else {
		char vb[256];
		const char *e = mh_rules_validate(&x, vb, sizeof vb);
		mh_buf canon;
		mh_buf_init(&canon, 0);
		mh_buf_puts(o, "ok ");
		if (e)
			hs(e, o);
		else
			mh_buf_putc(o, '-');
		mh_buf_putc(o, ' ');
		if (mh_rules_text(&x, &canon) == 0)
			hex(canon.data, canon.len, o);
		mh_buf_free(&canon);
		mh_rules_fields_free(&x);
	}
	json_decref(v);
	mh_buf_free(&err);
	free(t);
}

static void flux(char **a, int na, mh_buf *o)
{
	if (na < 5) {
		mh_buf_puts(o, "commande illisible");
		return;
	}
	size_t tn;
	char *t = text(a[0], &tn);
	bool has_ref = strcmp(a[1], "-") != 0;
	double ref[3] = {0};
	if (has_ref && sscanf(a[1], "%lf,%lf,%lf", &ref[0], &ref[1], &ref[2]) != 3) {
		free(t);
		mh_buf_puts(o, "commande illisible");
		return;
	}
	size_t fn = 0;
	char *frame = strcmp(a[2], "-") ? text(a[2], &fn) : nullptr;
	/* geoid_grid() */
	ge_grille_reguliere g = {0};
	bool has_g = false;
	mh_buf gerr;
	mh_buf_init(&gerr, 0);
	if (strcmp(a[3], "-")) {
		size_t pn;
		char *path = text(a[3], &pn);
		ge_string e = {0};
		if (path && ge_grille_charger(path, &g, &e) == GC_OK) {
			has_g = true;
			mh_buf_putc(&gerr, '-');
		} else
			hex(e.s ? e.s : "", e.len, &gerr);
		ge_string_free(&e);
		free(path);
	} else
		mh_buf_putc(&gerr, '-');
	mh_buf_putc(&gerr, 0);
	mh_rules rules;
	mh_buf perr;
	mh_buf_init(&perr, 0);
	mh_transformer tr = {0};
	bool has_tr = false;
	mh_buf_putf(o, "grille %s ", gerr.data);
	if (!t || mh_rules_parse(t, tn, &rules, &perr) != 0) {
		mh_buf_puts(o, "regles ");
		hex(perr.data ? perr.data : "", perr.len, o);
		mh_buf_puts(o, " attente - init - ecart - sorties - compteurs 0,0,0,0");
		goto out_norules;
	}
	if ((rules.from_reference || rules.has_ct) && !has_ref) {
		mh_buf_puts(o, "regles - attente oui init - ecart - sorties - compteurs 0,0,0,0");
		goto out;
	}
	if (mh_transformer_init(&tr, &rules, has_ref ? ref : nullptr) != 0) {
		mh_buf_puts(o, "mémoire");
		goto out;
	}
	has_tr = true;
	if (has_ref) {
		gc_llh llh = gc_ecef_to_llh((gc_ecef){ref[0], ref[1], ref[2]});
		const char *fname = mh_ppp_frame_of(frame);
		ge_ref_frame rf = GE_FRAME_ETRF2000;
		if (ge_ref_frame_parse(fname, strlen(fname), &rf) != GC_OK)
			rf = GE_FRAME_ETRF2000;
		mh_transfo_base b = {.frame = rf, .lat = llh.lat, .lon = llh.lon, .geoid = has_g ? &g : nullptr};
		char e[1024];
		if (mh_transformer_with_transformation(&tr, &b, e, sizeof e) != 0) {
			mh_buf_puts(o, "regles - attente - init ");
			hs(e, o);
			mh_buf_puts(o, " ecart - sorties - compteurs 0,0,0,0");
			goto out;
		}
	}
	mh_buf_puts(o, "regles - attente - init - ecart ");
	double ec;
	if (mh_transformer_ecart(&tr, &ec)) {
		uint64_t bits;
		memcpy(&bits, &ec, sizeof bits);
		mh_buf_putf(o, "%016llx", (unsigned long long)bits);
	} else
		mh_buf_putc(o, '-');
	mh_buf_puts(o, " sorties ");
	gc_framer fr;
	gc_framer_init(&fr);
	bool first = true;
	if (!strcmp(a[4], "-"))
		mh_buf_putc(o, '-');
	else {
		char *save = nullptr, *m = strtok_r(a[4], ",", &save);
		for (; m; m = strtok_r(nullptr, ",", &save)) {
			char *c = strchr(m, ':');
			if (!c)
				break;
			*c = 0;
			long long now = strtoll(m, nullptr, 10);
			mh_buf b;
			mh_buf_init(&b, 0);
			if (unhex(c + 1, &b) != 0 || gc_framer_push(&fr, (const uint8_t *)(b.data ? b.data : ""), b.len) != GC_OK) {
				mh_buf_free(&b);
				break;
			}
			mh_buf_free(&b);
			mh_buf out;
			mh_buf_init(&out, 0);
			gc_frame f;
			while (gc_framer_next_frame(&fr, &f) == GC_OK)
				(void)mh_transformer_apply(&tr, f.raw, f.len, now, &out);
			char e[512];
			bool bad = mh_transformer_frames(&tr, now, &out, e, sizeof e) != 0;
			if (!first)
				mh_buf_putc(o, ',');
			first = false;
			hex(out.data, out.len, o);
			mh_buf_putc(o, ';');
			if (bad)
				hs(e, o);
			else
				mh_buf_putc(o, '-');
			mh_buf_free(&out);
		}
	}
	gc_framer_free(&fr);
	mh_buf_putf(o, " compteurs %llu,%llu,%llu,%llu", (unsigned long long)tr.passed, (unsigned long long)tr.dropped,
		    (unsigned long long)tr.rewritten, (unsigned long long)tr.transfo_sent);
out:
	if (has_tr)
		mh_transformer_free(&tr);
	mh_rules_free(&rules);
out_norules:
	mh_buf_free(&perr);
	mh_buf_free(&gerr);
	if (has_g)
		ge_grille_free(&g);
	free(frame);
	free(t);
}

int main(void)
{
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		if (line[n - 1] == '\n')
			line[--n] = 0;
		char *a[16];
		int na = 0;
		char *save = nullptr;
		for (char *p = strtok_r(line, " ", &save); p && na < 16; p = strtok_r(nullptr, " ", &save))
			a[na++] = p;
		mh_buf o;
		mh_buf_init(&o, 0);
		if (na >= 1 && !strcmp(a[0], "regles"))
			regles(a + 1, na - 1, &o);
		else if (na >= 1 && !strcmp(a[0], "flux"))
			flux(a + 1, na - 1, &o);
		else
			mh_buf_puts(&o, "commande illisible");
		printf("%.*s\n", (int)o.len, o.data ? o.data : "");
		fflush(stdout);
		mh_buf_free(&o);
	}
	free(line);
	return 0;
}
