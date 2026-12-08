/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fichier de flotte (port de crates/hub/src/sim_flotte/mod.rs : FichierFlotte, CasterCfg,
 * ReglagesFlotte, Groupe, GardeCfg ; lire, valider, appliquer_options, planifier). TOML lu par
 * toml_de.c et serde_toml.c (toml 1.2.3), JSON par serde.c (serde_json) : mêmes messages
 * d'erreur au caractère près.
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "query.h"
#include "serde.h"
#include "serde_toml.h"
#include "sim_flotte.h"
#include "sim_scenarios.h"
#include "text.h"
#include "toml_de.h"

/* std::f64::consts::PI */
#define FL_PI 3.14159265358979323846264338327950288

/* ---- schémas (ordre des champs de la structure Rust) ---- */

enum { C_HOTE, C_PORT, C_UTIL, C_MDP, C_NTRIP1, C_AGENT, C_N };
enum { R_GRAINE, R_ECHELLE, R_DUREE, R_CPS, R_CONC, R_PALIERS, R_PDUREE, R_RAPPORT, R_DETAIL, R_RECO, R_SILENCE,
       R_DELAI, R_N };
enum { G_ACTIF, G_MAXCPU, G_FENETRE, G_MINMEM, G_PID, G_NOM, G_RSS, G_CPU, G_PERIODE, G_N };
enum { P_NOM, P_SCEN, P_NOMBRE, P_CENTRE, P_RAYON, P_MONT, P_UTIL, P_MDP, P_GRAINE, P_DECAL, P_ETAL, P_GGA, P_SOL,
       P_N };
enum { F_CASTER, F_FLOTTE, F_GARDE, F_GROUPE, F_N };

typedef struct {
	mh_field c[C_N], r[R_N], g[G_N], p[P_N], f[F_N];
} schema;

static void schema_init(schema *s)
{
	memset(s, 0, sizeof *s);
	const struct {
		mh_field *t;
		size_t i;
		const char *nom;
		mh_field_type ty;
		bool dflt;
	} d[] = {
	    {s->c, C_HOTE, "hote", MH_T_STR, false},
	    {s->c, C_PORT, "port", MH_T_U16, false},
	    {s->c, C_UTIL, "utilisateur", MH_T_STR, true},
	    {s->c, C_MDP, "mot_de_passe", MH_T_STR, true},
	    {s->c, C_NTRIP1, "ntrip1", MH_T_BOOL, true},
	    {s->c, C_AGENT, "agent", MH_T_OPT_STR, true},
	    {s->r, R_GRAINE, "graine", MH_T_U64, true},
	    {s->r, R_ECHELLE, "echelle_temps", MH_T_F64, true},
	    {s->r, R_DUREE, "duree_max_s", MH_T_OPT_F64, true},
	    {s->r, R_CPS, "connexions_par_s", MH_T_F64, true},
	    {s->r, R_CONC, "concurrence_max", MH_T_OPT_USIZE, true},
	    {s->r, R_PALIERS, "paliers", MH_T_USIZEVEC, true},
	    {s->r, R_PDUREE, "palier_duree_s", MH_T_F64, true},
	    {s->r, R_RAPPORT, "rapport", MH_T_OPT_STR, true},
	    {s->r, R_DETAIL, "detail", MH_T_OPT_STR, true},
	    {s->r, R_RECO, "reconnexion_s", MH_T_F64, true},
	    {s->r, R_SILENCE, "silence_s", MH_T_F64, true},
	    {s->r, R_DELAI, "delai_connexion_s", MH_T_F64, true},
	    {s->g, G_ACTIF, "actif", MH_T_BOOL, true},
	    {s->g, G_MAXCPU, "max_cpu_pct", MH_T_F64, true},
	    {s->g, G_FENETRE, "fenetre_cpu_s", MH_T_F64, true},
	    {s->g, G_MINMEM, "min_mem_disponible_pct", MH_T_F64, true},
	    {s->g, G_PID, "cible_pid", MH_T_OPT_U32, true},
	    {s->g, G_NOM, "cible_nom", MH_T_OPT_STR, true},
	    {s->g, G_RSS, "cible_rss_max_mo", MH_T_OPT_F64, true},
	    {s->g, G_CPU, "cible_cpu_max_pct", MH_T_OPT_F64, true},
	    {s->g, G_PERIODE, "periode_s", MH_T_F64, true},
	    {s->p, P_NOM, "nom", MH_T_OPT_STR, true},
	    {s->p, P_SCEN, "scenario", MH_T_STR, false},
	    {s->p, P_NOMBRE, "nombre", MH_T_USIZE, true},
	    {s->p, P_CENTRE, "centre", MH_T_F64X2, false},
	    {s->p, P_RAYON, "rayon_km", MH_T_F64, true},
	    {s->p, P_MONT, "montage", MH_T_STR, false},
	    {s->p, P_UTIL, "utilisateur", MH_T_OPT_STR, true},
	    {s->p, P_MDP, "mot_de_passe", MH_T_OPT_STR, true},
	    {s->p, P_GRAINE, "graine", MH_T_OPT_U64, true},
	    {s->p, P_DECAL, "decalage_s", MH_T_F64, true},
	    {s->p, P_ETAL, "etalement_s", MH_T_F64, true},
	    {s->p, P_GGA, "gga_hz", MH_T_OPT_F64, true},
	    {s->p, P_SOL, "sol_m", MH_T_F64, true},
	    {s->f, F_CASTER, "caster", MH_T_STRUCT, false},
	    {s->f, F_FLOTTE, "flotte", MH_T_STRUCT, true},
	    {s->f, F_GARDE, "garde", MH_T_STRUCT, true},
	    {s->f, F_GROUPE, "groupe", MH_T_STRUCTVEC, true},
	};
	for (size_t k = 0; k < sizeof d / sizeof d[0]; k++) {
		mh_field *x = &d[k].t[d[k].i];
		x->name = d[k].nom;
		x->type = d[k].ty;
		x->dflt = d[k].dflt;
	}
	const struct {
		size_t i;
		mh_field *sub;
		size_t n;
		const char *nom;
	} st[] = {{F_CASTER, s->c, C_N, "CasterCfg"},
		  {F_FLOTTE, s->r, R_N, "ReglagesFlotte"},
		  {F_GARDE, s->g, G_N, "GardeCfg"},
		  {F_GROUPE, s->p, P_N, "Groupe"}};
	for (size_t k = 0; k < sizeof st / sizeof st[0]; k++) {
		s->f[st[k].i].sub = st[k].sub;
		s->f[st[k].i].nsub = st[k].n;
		s->f[st[k].i].sub_name = st[k].nom;
		s->f[st[k].i].deny = true;
	}
}

/* ---- valeurs ---- */

static int str_dup(fl_str *d, const char *p, size_t n)
{
	free(d->p);
	d->p = malloc(n + 1);
	if (!d->p) {
		d->n = 0;
		return -1;
	}
	if (n)
		memcpy(d->p, p, n);
	d->p[n] = 0;
	d->n = n;
	return 0;
}

static int str_set(fl_str *d, const char *s)
{
	return str_dup(d, s, strlen(s));
}

void fl_fichier_init(fl_fichier *f)
{
	memset(f, 0, sizeof *f);
	fl_reglages *r = &f->flotte;
	r->graine = 1;
	r->echelle_temps = 1.0;
	r->connexions_par_s = 50.0;
	r->palier_duree_s = 300.0;
	r->reconnexion_s = 5.0;
	r->silence_s = 30.0;
	r->delai_connexion_s = 10.0;
	fl_garde *g = &f->garde;
	g->actif = true;
	g->max_cpu_pct = 85.0;
	g->fenetre_cpu_s = 30.0;
	g->min_mem_disponible_pct = 15.0;
	g->periode_s = 1.0;
}

static void groupe_free(fl_groupe *g)
{
	free(g->nom.p);
	free(g->scenario.p);
	free(g->montage.p);
	free(g->utilisateur.p);
	free(g->mot_de_passe.p);
	memset(g, 0, sizeof *g);
}

void fl_fichier_free(fl_fichier *f)
{
	free(f->caster.hote.p);
	free(f->caster.utilisateur.p);
	free(f->caster.mot_de_passe.p);
	free(f->caster.agent.p);
	free(f->flotte.paliers);
	free(f->flotte.rapport.p);
	free(f->flotte.detail.p);
	free(f->garde.cible_nom.p);
	for (size_t k = 0; k < f->ngroupes; k++)
		groupe_free(&f->groupes[k]);
	free(f->groupes);
	fl_fichier_init(f);
}

/* Champ facultatif présent : copie. */
static int opt_str(const mh_field *x, bool *has, fl_str *d)
{
	*has = x->present;
	return x->present ? str_dup(d, x->s ? x->s : "", x->len) : 0;
}

static int groupe_depuis_champs(fl_fichier *f, const mh_field *p)
{
	if (f->ngroupes == f->capg) {
		size_t cap = f->capg ? f->capg * 2 : 4;
		fl_groupe *n = realloc(f->groupes, cap * sizeof *n);
		if (!n)
			return -1;
		f->groupes = n;
		f->capg = cap;
	}
	fl_groupe *g = &f->groupes[f->ngroupes];
	memset(g, 0, sizeof *g);
	f->ngroupes++;
	g->nombre = p[P_NOMBRE].present ? p[P_NOMBRE].u : 1;
	g->centre[0] = p[P_CENTRE].dv[0];
	g->centre[1] = p[P_CENTRE].dv[1];
	g->rayon_km = p[P_RAYON].present ? p[P_RAYON].d : 0.0;
	g->has_graine = p[P_GRAINE].present;
	g->graine = p[P_GRAINE].u;
	g->decalage_s = p[P_DECAL].present ? p[P_DECAL].d : 0.0;
	g->etalement_s = p[P_ETAL].present ? p[P_ETAL].d : 0.0;
	g->has_gga_hz = p[P_GGA].present;
	g->gga_hz = p[P_GGA].d;
	g->sol_m = p[P_SOL].present ? p[P_SOL].d : 100.0;
	if (opt_str(&p[P_NOM], &g->has_nom, &g->nom) || str_dup(&g->scenario, p[P_SCEN].s ? p[P_SCEN].s : "", p[P_SCEN].len) ||
	    str_dup(&g->montage, p[P_MONT].s ? p[P_MONT].s : "", p[P_MONT].len) ||
	    opt_str(&p[P_UTIL], &g->has_utilisateur, &g->utilisateur) ||
	    opt_str(&p[P_MDP], &g->has_mot_de_passe, &g->mot_de_passe))
		return -1;
	return 0;
}

static int elem_cb(const mh_field *vec, mh_field *sub, size_t nsub, void *arg)
{
	(void)vec;
	(void)nsub;
	return groupe_depuis_champs(arg, sub);
}

/* Champs lus (hors groupes) vers la structure. */
static int depuis_champs(fl_fichier *f, const schema *s)
{
	const mh_field *c = s->c;
	fl_caster *k = &f->caster;
	k->port = (uint16_t)c[C_PORT].u;
	k->ntrip1 = c[C_NTRIP1].present && c[C_NTRIP1].b;
	if (str_dup(&k->hote, c[C_HOTE].s ? c[C_HOTE].s : "", c[C_HOTE].len) ||
	    (c[C_UTIL].present ? str_dup(&k->utilisateur, c[C_UTIL].s ? c[C_UTIL].s : "", c[C_UTIL].len)
			       : str_set(&k->utilisateur, "centipede")) ||
	    (c[C_MDP].present ? str_dup(&k->mot_de_passe, c[C_MDP].s ? c[C_MDP].s : "", c[C_MDP].len)
			      : str_set(&k->mot_de_passe, "centipede")) ||
	    opt_str(&c[C_AGENT], &k->has_agent, &k->agent))
		return -1;
	const mh_field *r = s->r;
	fl_reglages *g = &f->flotte;
	if (r[R_GRAINE].present)
		g->graine = r[R_GRAINE].u;
	if (r[R_ECHELLE].present)
		g->echelle_temps = r[R_ECHELLE].d;
	g->has_duree_max = r[R_DUREE].present;
	g->duree_max_s = r[R_DUREE].d;
	if (r[R_CPS].present)
		g->connexions_par_s = r[R_CPS].d;
	g->has_concurrence = r[R_CONC].present;
	g->concurrence_max = r[R_CONC].u;
	if (r[R_PALIERS].present && r[R_PALIERS].j) {
		size_t n = json_array_size(r[R_PALIERS].j);
		g->paliers = calloc(n ? n : 1, sizeof *g->paliers);
		if (!g->paliers)
			return -1;
		for (size_t i = 0; i < n; i++) {
			json_int_t v = json_integer_value(json_array_get(r[R_PALIERS].j, i));
			memcpy(&g->paliers[i], &v, sizeof v);
		}
		g->npaliers = n;
	}
	if (r[R_PDUREE].present)
		g->palier_duree_s = r[R_PDUREE].d;
	if (opt_str(&r[R_RAPPORT], &g->has_rapport, &g->rapport) || opt_str(&r[R_DETAIL], &g->has_detail, &g->detail))
		return -1;
	if (r[R_RECO].present)
		g->reconnexion_s = r[R_RECO].d;
	if (r[R_SILENCE].present)
		g->silence_s = r[R_SILENCE].d;
	if (r[R_DELAI].present)
		g->delai_connexion_s = r[R_DELAI].d;
	const mh_field *x = s->g;
	fl_garde *d = &f->garde;
	if (x[G_ACTIF].present)
		d->actif = x[G_ACTIF].b;
	if (x[G_MAXCPU].present)
		d->max_cpu_pct = x[G_MAXCPU].d;
	if (x[G_FENETRE].present)
		d->fenetre_cpu_s = x[G_FENETRE].d;
	if (x[G_MINMEM].present)
		d->min_mem_disponible_pct = x[G_MINMEM].d;
	d->has_cible_pid = x[G_PID].present;
	d->cible_pid = (uint32_t)x[G_PID].u;
	if (opt_str(&x[G_NOM], &d->has_cible_nom, &d->cible_nom))
		return -1;
	d->has_rss_max = x[G_RSS].present;
	d->cible_rss_max_mo = x[G_RSS].d;
	d->has_cpu_max = x[G_CPU].present;
	d->cible_cpu_max_pct = x[G_CPU].d;
	if (x[G_PERIODE].present)
		d->periode_s = x[G_PERIODE].d;
	return 0;
}

/* anyhow : « contexte\n\nCaused by:\n    cause » (lignes de la cause décalées de 4 espaces). */
static void contexte(mh_buf *err, const char *ctx, const char *cause, size_t n)
{
	mh_buf_reset(err);
	mh_buf_puts(err, ctx);
	mh_buf_puts(err, "\n\nCaused by:\n    ");
	for (size_t i = 0; i < n; i++) {
		mh_buf_putc(err, cause[i]);
		if (cause[i] == '\n')
			mh_buf_puts(err, "    ");
	}
}

static void oom(mh_buf *err)
{
	mh_buf_reset(err);
	mh_buf_puts(err, "mémoire insuffisante");
}

int fl_depuis_toml(const char *s, size_t n, fl_fichier *f, mh_buf *err)
{
	toml_err te;
	mh_buf_init(&te.msg, 0);
	te.has_span = false;
	tv *root = nullptr;
	int rc = toml_parse(s, n, &root, &te);
	if (rc == 0) {
		schema sc;
		schema_init(&sc);
		rc = mh_toml_struct(root, "FichierFlotte", sc.f, F_N, true, elem_cb, f, &te);
		if (rc == 0) {
			if (depuis_champs(f, &sc)) {
				mh_fields_free(sc.f, F_N);
				tv_free(root);
				mh_buf_free(&te.msg);
				oom(err);
				return -1;
			}
			mh_fields_free(sc.f, F_N);
		}
	}
	tv_free(root);
	if (rc) {
		mh_buf r;
		mh_buf_init(&r, 0);
		toml_err_render(s, n, &te, &r);
		contexte(err, "fichier de flotte TOML illisible", r.data ? r.data : "", r.len);
		mh_buf_free(&r);
	}
	mh_buf_free(&te.msg);
	return rc;
}

/* Groupe lu en JSON (élément de MH_T_STRUCTVEC : objet {champ: valeur}). */
static int groupe_depuis_json(fl_fichier *f, const json_t *o)
{
	schema sc;
	schema_init(&sc);
	mh_field *p = sc.p;
	for (size_t k = 0; k < P_N; k++) {
		json_t *v = json_object_get(o, p[k].name);
		if (!v)
			continue;
		p[k].present = true;
		switch (p[k].type) {
		case MH_T_STR:
		case MH_T_OPT_STR:
			p[k].s = (char *)json_string_value(v);
			p[k].len = json_string_length(v);
			break;
		case MH_T_USIZE:
		case MH_T_OPT_U64: {
			json_int_t ji = json_integer_value(v);
			memcpy(&p[k].u, &ji, sizeof ji);
			break;
		}
		case MH_T_F64X2:
			p[k].dv[0] = json_real_value(json_array_get(v, 0));
			p[k].dv[1] = json_real_value(json_array_get(v, 1));
			break;
		default:
			p[k].d = json_real_value(v);
			break;
		}
	}
	return groupe_depuis_champs(f, p);
}

int fl_depuis_json(const char *s, size_t n, fl_fichier *f, mh_buf *err)
{
	schema sc;
	schema_init(&sc);
	mh_buf m;
	mh_buf_init(&m, 0);
	if (mh_serde_struct_plain(s, n, "FichierFlotte", sc.f, F_N, true, &m) != 0) {
		contexte(err, "fichier de flotte JSON illisible", m.data ? m.data : "", m.len);
		mh_buf_free(&m);
		return -1;
	}
	mh_buf_free(&m);
	int rc = depuis_champs(f, &sc);
	const json_t *a = sc.f[F_GROUPE].j;
	for (size_t i = 0; rc == 0 && a && i < json_array_size(a); i++)
		rc = groupe_depuis_json(f, json_array_get(a, i));
	mh_fields_free(sc.f, F_N);
	if (rc)
		oom(err);
	return rc;
}

/* Path::extension() == "json" */
static bool extension_json(const char *c)
{
	/* dernier composant normal (les « . » intermédiaires et les « / » de fin sont ignorés) */
	size_t n = strlen(c);
	const char *nom = nullptr;
	size_t nl = 0;
	size_t i = 0;
	bool premier = true;
	while (i < n) {
		size_t j = i;
		while (j < n && c[j] != '/')
			j++;
		size_t l = j - i;
		if (l > 0 && !(l == 1 && c[i] == '.')) {
			nom = c + i;
			nl = l;
		} else if (l == 1 && premier) {
			nom = nullptr; /* « . » en tête : CurDir */
			nl = 0;
		}
		if (l > 0)
			premier = false;
		i = j + 1;
	}
	if (!nom || (nl == 2 && nom[0] == '.' && nom[1] == '.'))
		return false;
	const char *dot = nullptr;
	for (size_t k = 0; k < nl; k++)
		if (nom[k] == '.')
			dot = nom + k;
	if (!dot || dot == nom)
		return false;
	return nl - (size_t)(dot + 1 - nom) == 4 && !memcmp(dot + 1, "json", 4);
}

int fl_lire(const char *chemin, fl_fichier *f, mh_buf *err)
{
	char ctx[64 + 4096];
	snprintf(ctx, sizeof ctx, "lecture de %s", chemin);
	FILE *fp = fopen(chemin, "rb");
	char *data = nullptr;
	size_t n = 0, cap = 0;
	int e = 0;
	if (!fp) {
		e = errno;
	} else {
		for (;;) {
			if (n == cap) {
				size_t nc = cap ? cap * 2 : 8192;
				char *x = realloc(data, nc + 1);
				if (!x) {
					free(data);
					fclose(fp);
					oom(err);
					return -1;
				}
				data = x;
				cap = nc;
			}
			size_t r = fread(data + n, 1, cap - n, fp);
			n += r;
			if (r == 0) {
				if (ferror(fp))
					e = errno ? errno : EIO;
				break;
			}
		}
		fclose(fp);
	}
	if (e) {
		free(data);
		char msg[256];
		snprintf(msg, sizeof msg, "%s (os error %d)", strerror(e), e);
		contexte(err, ctx, msg, strlen(msg));
		return -1;
	}
	if (!data) {
		data = malloc(1);
		if (!data) {
			oom(err);
			return -1;
		}
	}
	data[n] = 0;
	if (!mh_utf8_valid(data, n)) {
		free(data);
		static const char M[] = "stream did not contain valid UTF-8";
		contexte(err, ctx, M, sizeof M - 1);
		return -1;
	}
	int rc = extension_json(chemin) ? fl_depuis_json(data, n, f, err) : fl_depuis_toml(data, n, f, err);
	free(data);
	return rc;
}

uint64_t fl_nombre_rovers(const fl_fichier *f)
{
	uint64_t n = 0;
	for (size_t k = 0; k < f->ngroupes; k++)
		n += f->groupes[k].nombre; /* somme en usize, sans contrôle (profil release) */
	return n;
}

/* Ipv4Addr::from_str : quatre nombres décimaux (sans zéro de tête), 0 à 255. */
static bool ipv4(const char *s, size_t n, uint8_t o[4])
{
	size_t i = 0;
	for (int k = 0; k < 4; k++) {
		if (k > 0) {
			if (i >= n || s[i] != '.')
				return false;
			i++;
		}
		size_t d = 0;
		unsigned v = 0;
		while (i < n && s[i] >= '0' && s[i] <= '9' && d < 4) {
			v = v * 10 + (unsigned)(s[i] - '0');
			i++;
			d++;
		}
		if (d == 0 || d > 3 || v > 255 || (d > 1 && s[i - d] == '0'))
			return false;
		o[k] = (uint8_t)v;
	}
	return i == n;
}

bool fl_hote_local(const char *h, size_t n)
{
	size_t ts, tl;
	mh_trim_unicode(h, n, &ts, &tl);
	const char *p = h + ts;
	while (tl > 0 && *p == '[') {
		p++;
		tl--;
	}
	while (tl > 0 && p[tl - 1] == ']')
		tl--;
	if ((tl == 9 && !memcmp(p, "localhost", 9)) || (tl == 3 && !memcmp(p, "::1", 3)) ||
	    (!memchr(p, '.', tl) && !memchr(p, ':', tl)))
		return true;
	uint8_t o[4];
	if (!ipv4(p, tl, o))
		return false;
	return o[0] == 127 || o[0] == 10 || (o[0] == 172 && (o[1] & 0xF0) == 16) || (o[0] == 192 && o[1] == 168);
}

bool fl_hote_interdit(const char *h, size_t n)
{
	size_t ts, tl;
	mh_trim_unicode(h, n, &ts, &tl);
	const char *p = h + ts;
	while (tl > 0 && p[tl - 1] == '.')
		tl--;
	char low[16];
	/* « crtk.net » ou se finit par « .crtk.net » (casse ASCII ignorée) */
	if (tl < 8)
		return false;
	for (size_t i = 0; i < 9 && i < tl; i++) {
		char c = p[tl - 1 - i];
		low[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
	}
	static const char R[] = "ten.ktrc."; /* « .crtk.net » à l'envers */
	if (memcmp(low, R, 8) != 0)
		return false;
	return tl == 8 || low[8] == '.';
}

/* Debug de f64 : décimal entre 1e-4 et 1e16 (au moins une décimale), exposant sinon. */
void fl_f64_debug(double v, mh_buf *out)
{
	if (isnan(v)) {
		mh_buf_puts(out, "NaN");
		return;
	}
	if (isinf(v)) {
		mh_buf_puts(out, v < 0 ? "-inf" : "inf");
		return;
	}
	double a = fabs(v);
	if (a == 0 || (a >= 1e-4 && a < 1e16)) {
		size_t at = out->len;
		mh_f64_display(v, out);
		if (!memchr(out->data ? out->data + at : "", '.', out->len - at))
			mh_buf_puts(out, ".0");
		return;
	}
	char e[40];
	for (int p = 0; p < 17; p++) {
		snprintf(e, sizeof e, "%.*e", p, v);
		if (strtod(e, nullptr) == v)
			break;
	}
	/* [-]d[.ddd]e±XX → [-]d[.ddd]eX (zéros de fin retirés) */
	char *x = strchr(e, 'e');
	if (!x)
		return;
	char *m = x;
	if (memchr(e, '.', (size_t)(x - e))) {
		while (m[-1] == '0')
			m--;
		if (m[-1] == '.')
			m--;
	}
	mh_buf_put(out, e, (size_t)(m - e));
	mh_buf_putf(out, "e%d", atoi(x + 1));
}

void fl_str_debug(const char *p, size_t n, mh_buf *out)
{
	mh_buf_putc(out, '"');
	mh_str_debug(p, n, out);
	mh_buf_putc(out, '"');
}

static void err_set(mh_buf *err, const char *s, size_t n)
{
	mh_buf_reset(err);
	mh_buf_put(err, s, n);
}

int fl_valider(const fl_fichier *f, bool accord, mh_buf *err)
{
	const fl_str *h = &f->caster.hote;
	mh_buf_reset(err);
	if (fl_hote_interdit(h->p, h->n)) {
		mh_buf_puts(err, "caster refusé : ");
		mh_buf_put(err, h->p, h->n);
		mh_buf_puts(err, " n'appartient pas au propriétaire, la flotte ne s'y connecte jamais");
		return -1;
	}
	uint64_t n = fl_nombre_rovers(f);
	if (n == 0) {
		mh_buf_puts(err, "aucun rover : ajoutez au moins un [[groupe]]");
		return -1;
	}
	if (n > FL_MAX_ROVERS) {
		mh_buf_putf(err, "%llu rovers : au plus %u", (unsigned long long)n, FL_MAX_ROVERS);
		return -1;
	}
	if (!fl_hote_local(h->p, h->n) && n > FL_MAX_ROVERS_SANS_ACCORD && !accord) {
		mh_buf_putf(err, "%llu rovers vers ", (unsigned long long)n);
		mh_buf_put(err, h->p, h->n);
		mh_buf_puts(err, " : c'est un essai de charge sur un caster qui n'est pas local ; il faut l'accord "
				 "explicite du propriétaire (option --accord-proprietaire)");
		return -1;
	}
	const fl_reglages *r = &f->flotte;
	if (!(isfinite(r->echelle_temps) && r->echelle_temps > 0.0 && r->echelle_temps <= 10000.0)) {
		static const char M[] = "echelle_temps doit être dans ]0, 10 000]";
		err_set(err, M, sizeof M - 1);
		return -1;
	}
	if (!(isfinite(r->connexions_par_s) && r->connexions_par_s > 0.0)) {
		static const char M[] = "connexions_par_s doit être positif";
		err_set(err, M, sizeof M - 1);
		return -1;
	}
	if (r->has_concurrence && r->concurrence_max == 0) {
		static const char M[] = "concurrence_max doit être positif";
		err_set(err, M, sizeof M - 1);
		return -1;
	}
	for (size_t k = 0; k < f->ngroupes; k++) {
		const fl_groupe *g = &f->groupes[k];
		if (mh_scenario_parse(g->scenario.p, g->scenario.n) < 0) {
			mh_buf_puts(err, "scénario inconnu : ");
			mh_buf_put(err, g->scenario.p, g->scenario.n);
			mh_buf_puts(err, " (connus : ");
			for (int i = 0; i < MH_SC_NB; i++) {
				if (i)
					mh_buf_puts(err, ", ");
				mh_buf_puts(err, mh_scenario_nom((mh_scenario)i));
			}
			mh_buf_putc(err, ')');
			return -1;
		}
		if (!(g->centre[0] >= -90.0 && g->centre[0] <= 90.0) || !(g->centre[1] >= -180.0 && g->centre[1] <= 180.0)) {
			mh_buf_puts(err, "centre hors limites : [");
			fl_f64_debug(g->centre[0], err);
			mh_buf_puts(err, ", ");
			fl_f64_debug(g->centre[1], err);
			mh_buf_putc(err, ']');
			return -1;
		}
		if (!(isfinite(g->rayon_km) && g->rayon_km >= 0.0)) {
			mh_buf_puts(err, "rayon_km invalide");
			return -1;
		}
		bool mauvais = g->montage.n == 0;
		for (size_t i = 0; i < g->montage.n; i++) {
			unsigned char b = (unsigned char)g->montage.p[i];
			if (b <= 0x20 || b == 0x7f)
				mauvais = true;
		}
		if (mauvais) {
			mh_buf_puts(err, "point de montage invalide : ");
			fl_str_debug(g->montage.p, g->montage.n, err);
			return -1;
		}
	}
	return 0;
}

/* str::parse::<u32>() */
static bool parse_u32(const char *s, uint32_t *out)
{
	size_t i = 0, n = strlen(s);
	if (n > 0 && s[0] == '+')
		i = 1;
	if (i == n)
		return false;
	uint64_t v = 0;
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		v = v * 10 + (uint64_t)(s[i] - '0');
		if (v > UINT32_MAX)
			return false;
	}
	*out = (uint32_t)v;
	return true;
}

int fl_appliquer_options(fl_fichier *f, int na, char **a, bool *accord, mh_buf *err)
{
	*accord = false;
	int i = 0;
	while (i < na) {
		const char *o = a[i];
		const char *val = i + 1 < na ? a[i + 1] : nullptr;
		int pris = 2;
		double x = 0;
		static const char *const NOMBRE[] = {"--max-cpu",	  "--fenetre-cpu", "--max-mem",
						     "--cible-rss-max-mo", "--cible-cpu-max", "--echelle",
						     "--duree-max",	  "--connexions-par-s"};
		static const char *const TEXTE[] = {"--cible-pid", "--cible-nom", "--rapport", "--detail"};
		bool est_nombre = false, est_texte = false;
		for (size_t k = 0; k < sizeof NOMBRE / sizeof NOMBRE[0]; k++)
			est_nombre = est_nombre || !strcmp(o, NOMBRE[k]);
		for (size_t k = 0; k < sizeof TEXTE / sizeof TEXTE[0]; k++)
			est_texte = est_texte || !strcmp(o, TEXTE[k]);
		mh_buf_reset(err);
		if (est_nombre || est_texte) {
			if (!val) {
				mh_buf_putf(err, "%s attend une valeur", o);
				return -1;
			}
			if (est_nombre && mh_parse_f64(val, strlen(val), &x)) {
				mh_buf_putf(err, "%s attend un nombre", o);
				return -1;
			}
		}
		fl_garde *g = &f->garde;
		fl_reglages *r = &f->flotte;
		int rc = 0;
		if (!strcmp(o, "--max-cpu")) {
			g->max_cpu_pct = x;
		} else if (!strcmp(o, "--fenetre-cpu")) {
			g->fenetre_cpu_s = x;
		} else if (!strcmp(o, "--max-mem")) {
			g->min_mem_disponible_pct = x;
		} else if (!strcmp(o, "--cible-pid")) {
			if (!parse_u32(val, &g->cible_pid)) {
				mh_buf_puts(err, "--cible-pid : numéro attendu");
				return -1;
			}
			g->has_cible_pid = true;
		} else if (!strcmp(o, "--cible-nom")) {
			g->has_cible_nom = true;
			rc = str_set(&g->cible_nom, val);
		} else if (!strcmp(o, "--cible-rss-max-mo")) {
			g->has_rss_max = true;
			g->cible_rss_max_mo = x;
		} else if (!strcmp(o, "--cible-cpu-max")) {
			g->has_cpu_max = true;
			g->cible_cpu_max_pct = x;
		} else if (!strcmp(o, "--echelle")) {
			r->echelle_temps = x;
		} else if (!strcmp(o, "--duree-max")) {
			r->has_duree_max = true;
			r->duree_max_s = x;
		} else if (!strcmp(o, "--rapport")) {
			r->has_rapport = true;
			rc = str_set(&r->rapport, val);
		} else if (!strcmp(o, "--detail")) {
			r->has_detail = true;
			rc = str_set(&r->detail, val);
		} else if (!strcmp(o, "--connexions-par-s")) {
			r->connexions_par_s = x;
		} else if (!strcmp(o, "--sans-garde")) {
			g->actif = false;
			pris = 1;
		} else if (!strcmp(o, "--accord-proprietaire")) {
			*accord = true;
			pris = 1;
		} else {
			mh_buf_putf(err, "option inconnue : %s", o);
			return -1;
		}
		if (rc) {
			oom(err);
			return -1;
		}
		i += pris;
	}
	return 0;
}

static int plan_cmp(const void *pa, const void *pb)
{
	const fl_plan *a = pa, *b = pb;
	/* f64::total_cmp puis id */
	int64_t x, y;
	memcpy(&x, &a->depart_s, sizeof x);
	memcpy(&y, &b->depart_s, sizeof y);
	x ^= (int64_t)((uint64_t)(x >> 63) >> 1);
	y ^= (int64_t)((uint64_t)(y >> 63) >> 1);
	if (x != y)
		return x < y ? -1 : 1;
	return a->id < b->id ? -1 : a->id > b->id;
}

fl_plan *fl_planifier(const fl_fichier *f, size_t *n)
{
	uint64_t total = fl_nombre_rovers(f);
	size_t cap = total ? (size_t)total : 1, len = 0;
	fl_plan *v = malloc(cap * sizeof *v);
	if (!v)
		return nullptr;
	uint32_t id = 0;
	for (size_t gi = 0; gi < f->ngroupes; gi++) {
		const fl_groupe *g = &f->groupes[gi];
		int sc = mh_scenario_parse(g->scenario.p, g->scenario.n);
		if (sc < 0)
			continue;
		uint64_t graine_g = g->has_graine ? g->graine : mh_alea_derivee(f->flotte.graine, 1000003u * (uint64_t)gi + 17);
		for (uint64_t k = 0; k < g->nombre; k++) {
			uint64_t graine = mh_alea_derivee(graine_g, k);
			mh_alea a = mh_alea_new(graine ^ 0x5EEDu);
			double r = g->rayon_km * 1000.0 * sqrt(mh_alea_f64(&a));
			double ang = mh_alea_f64(&a) * 2.0 * FL_PI;
			double de = r * sin(ang), dn = r * cos(ang);
			double lat0 = fmin(fmax(g->centre[0] + dn / 111195.0, -89.9), 89.9);
			if (isnan(g->centre[0] + dn / 111195.0))
				lat0 = g->centre[0] + dn / 111195.0; /* clamp de Rust : NaN reste NaN */
			double c = fmax(fabs(cos(lat0 * (FL_PI / 180.0))), 0.01);
			double lon0 = g->centre[1] + de / (111195.0 * c);
			if (len == cap) {
				size_t nc = cap * 2;
				fl_plan *x = realloc(v, nc * sizeof *v);
				if (!x) {
					free(v);
					return nullptr;
				}
				v = x;
				cap = nc;
			}
			double dep = fmax(g->decalage_s, 0.0) + mh_alea_f64(&a) * fmax(g->etalement_s, 0.0);
			v[len++] = (fl_plan){id, gi, sc, lat0, lon0, graine, dep};
			id++;
		}
	}
	qsort(v, len, sizeof *v, plan_cmp);
	*n = len;
	return v;
}
