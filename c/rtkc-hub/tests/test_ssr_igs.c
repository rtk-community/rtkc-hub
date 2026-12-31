/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Messages IGS SSR (RTCM 4076) jugés contre la norme IGS SSR v1.00, et non contre notre propre codage : chaque
 * message est écrit ici champ par champ, dans l'ordre des tableaux 8 à 27, puis lu par le codec et réécrit ; les
 * octets doivent être les mêmes. Tous les genres (IGM01 à IGM07), les six constellations et le VTEC (IM201).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_rtcm_full.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_ssr.h"

static int echecs;
#define EXIGER(c, ...)                                      \
	do {                                                \
		if (!(c)) {                                 \
			echecs++;                           \
			fprintf(stderr, "ÉCHEC " __VA_ARGS__); \
			fputc('\n', stderr);                \
		}                                           \
	} while (0)

/* ------------------------------------------------------------------ écriture des bits */

typedef struct {
	uint8_t o[1100];
	size_t n;
} bits;

static void u(bits *b, uint32_t v, unsigned n)
{
	for (unsigned k = n; k-- > 0; b->n++)
		if (v >> k & 1u)
			b->o[b->n / 8] |= (uint8_t)(0x80u >> b->n % 8);
}

static void s(bits *b, int32_t v, unsigned n)
{
	u(b, (uint32_t)v & (n < 32 ? (1u << n) - 1 : UINT32_MAX), n);
}

/* ------------------------------------------------------------------ messages */

enum { EPOQUE = 345678, UDI = 3, IOD = 9, FOURNISSEUR = 0xA5C3, SOLUTION = 6, N_SAT = 3, N_SIGNAUX = 4 };

static const struct {
	gc_constellation c;
	uint8_t base;
	uint8_t id[N_SAT], prn[N_SAT];
	uint8_t signal[4]; /* indices définis par la norme (IDF024) ; le RTCM n'emploie que les deux premiers */
	const char *nom[4];
} CONST[] = {
	{GC_GPS, 20, {1, 17, 32}, {1, 17, 32}, {0, 11, 5, 6}, {"1C", "2W", "2C", "2D"}},
	{GC_GLONASS, 40, {1, 13, 27}, {1, 13, 27}, {1, 2, 6, 9}, {"1P", "2C", "6A", "3Q"}},
	{GC_GALILEO, 60, {2, 19, 36}, {2, 19, 36}, {2, 6, 8, 16}, {"1C", "5Q", "7I", "6C"}},
	{GC_QZSS, 80, {1, 4, 10}, {1, 4, 10}, {0, 17, 3, 10}, {"1C", "6E", "2S", "6L"}},
	{GC_BEIDOU, 100, {1, 35, 63}, {1, 35, 63}, {0, 12, 7, 18}, {"2I", "5D", "7Q", "6A"}},
	{GC_SBAS, 120, {1, 20, 39}, {20, 39, 58}, {0, 1, 2, 2}, {"1C", "5I", "5Q", "5Q"}},
};
static const struct {
	uint8_t n;
	gc_ssr_kind k;
	const char *nom;
} GENRE[] = {{1, GC_SSR_ORBIT, "orbit"},
	     {2, GC_SSR_CLOCK, "clock"},
	     {3, GC_SSR_ORBIT_CLOCK, "orbit_clock"},
	     {4, GC_SSR_HIGH_RATE_CLOCK, "high_rate_clock"},
	     {5, GC_SSR_CODE_BIAS, "code_bias"},
	     {6, GC_SSR_PHASE_BIAS, "phase_bias"},
	     {7, GC_SSR_URA, "ura"}};

static void entete(bits *b, uint8_t message, bool repere)
{
	u(b, 4076, 12);
	u(b, 1, 3);
	u(b, message, 8);
	u(b, EPOQUE, 20);
	u(b, UDI, 4);
	u(b, 1, 1);
	u(b, IOD, 4);
	u(b, FOURNISSEUR, 16);
	u(b, SOLUTION, 4);
	if (repere)
		u(b, 1, 1);
}

static int32_t valeur(size_t sat, int champ, int32_t max)
{
	return ((int32_t)sat * 7919 + champ * 104729 + 13) % max * (champ % 2 ? -1 : 1);
}

static void ecrire(bits *b, size_t c, size_t g, uint32_t n_signaux)
{
	*b = (bits){0};
	uint8_t n = GENRE[g].n;
	entete(b, (uint8_t)(CONST[c].base + n), n == 1 || n == 3);
	if (n == 6)
		u(b, 2, 2); /* cohérence dispersive oui, Melbourne-Wübbena non */
	u(b, N_SAT, 6);
	for (size_t k = 0; k < N_SAT; k++) {
		u(b, CONST[c].id[k], 6);
		if (n == 1 || n == 3) {
			static const unsigned W[] = {22, 20, 20, 21, 19, 19};
			u(b, 200u + (uint32_t)k, 8);
			for (int j = 0; j < 6; j++)
				s(b, valeur(k, j, 1 << (W[j] - 1)), W[j]);
		}
		if (n == 2 || n == 3) {
			s(b, valeur(k, 6, 1 << 21), 22);
			s(b, valeur(k, 7, 1 << 20), 21);
			s(b, valeur(k, 8, 1 << 26), 27);
		}
		if (n == 4)
			s(b, valeur(k, 9, 1 << 21), 22);
		if (n == 5 || n == 6)
			u(b, n_signaux, 5);
		if (n == 6) {
			u(b, 300u + (uint32_t)k, 9);
			s(b, -5, 8);
		}
		for (int j = 0; j < (int)n_signaux && (n == 5 || n == 6); j++) {
			u(b, CONST[c].signal[j], 5);
			if (n == 5) {
				s(b, valeur(k, j, 1 << 13), 14);
			} else {
				u(b, 1, 1);
				u(b, 2, 2);
				u(b, 11, 4);
				s(b, valeur(k, j, 1 << 19), 20);
			}
		}
		if (n == 7)
			u(b, 40u + (uint32_t)k, 6);
	}
}

static bool pres(double lu, int32_t brut, double pas)
{
	return fabs(lu - brut * pas) < pas * 1e-3;
}

static bool est(bool a, gc_signal lu, const char *nom)
{
	gc_signal x;
	return a && gc_signal_parse(nom, 2, &x) == GC_OK && gc_signal_eq(lu, x);
}

static void corps(const gc_ssr_message *m, size_t c, size_t g)
{
	const gc_ssr_body *b = &m->body;
	uint8_t n = GENRE[g].n;
	bool ok = b->n == N_SAT;
	for (size_t k = 0; ok && k < N_SAT; k++) {
		uint8_t prn = 0;
		ok = gc_ssr_body_prn_at(b, k, &prn) == GC_OK && prn == CONST[c].prn[k];
		const gc_orbit_corr *o = n == 1 ? &b->v.orbit[k] : n == 3 ? &b->v.orbit_clock[k].orbit : nullptr;
		const gc_clock_corr *h = n == 2 ? &b->v.clock[k] : n == 3 ? &b->v.orbit_clock[k].clock : nullptr;
		if (o)
			ok = ok && o->iod == 200u + k && pres(o->radial, valeur(k, 0, 1 << 21), 1e-4) &&
			     pres(o->along, valeur(k, 1, 1 << 19), 4e-4) && pres(o->cross, valeur(k, 2, 1 << 19), 4e-4) &&
			     pres(o->dot_radial, valeur(k, 3, 1 << 20), 1e-6) &&
			     pres(o->dot_along, valeur(k, 4, 1 << 18), 4e-6) && pres(o->dot_cross, valeur(k, 5, 1 << 18), 4e-6);
		if (h)
			ok = ok && pres(h->c0, valeur(k, 6, 1 << 21), 1e-4) && pres(h->c1, valeur(k, 7, 1 << 20), 1e-6) &&
			     pres(h->c2, valeur(k, 8, 1 << 26), 2e-8);
		if (n == 4)
			ok = ok && pres(b->v.high_rate_clock[k].dclk, valeur(k, 9, 1 << 21), 1e-4);
		if (n == 7)
			ok = ok && b->v.ura[k].ura_raw == 40u + k;
		if (n == 6)
			ok = ok && pres(b->v.phase_bias[k].yaw_deg, 300 + (int32_t)k, 180.0 / 256) &&
			     pres(b->v.phase_bias[k].yaw_rate_deg_s, -5, 180.0 / 8192);
		for (size_t j = 0; ok && j < N_SIGNAUX && n == 5; j++) {
			const gc_code_bias *x = &b->v.code_bias[k].biases[j];
			ok = b->v.code_bias[k].n_biases == N_SIGNAUX && est(x->has_signal, x->signal, CONST[c].nom[j]) &&
			     pres(x->bias, valeur(k, (int)j, 1 << 13), 0.01);
		}
		for (size_t j = 0; ok && j < N_SIGNAUX && n == 6; j++) {
			const gc_phase_bias *x = &b->v.phase_bias[k].biases[j];
			ok = b->v.phase_bias[k].n_biases == N_SIGNAUX && est(x->has_signal, x->signal, CONST[c].nom[j]) &&
			     x->integer_indicator && x->wl_integer_indicator == 2 && x->discontinuity_counter == 11 &&
			     pres(x->bias, valeur(k, (int)j, 1 << 19), 1e-4);
		}
	}
	EXIGER(ok, "IM%03u : corps mal lu", CONST[c].base + n);
}

/* Le message `b` lu par les trois lecteurs du dépôt, puis réécrit. `genre` : nom JSON. */
static void relire(const bits *b, unsigned message, const char *genre, size_t c, size_t g)
{
	size_t n = (b->n + 7) / 8;
	bool repere = message != 201 && (message % 20 == 1 || message % 20 == 3), phase = message != 201 && message % 20 == 6;
	gc_igs_ssr_header h;
	EXIGER(gc_decode_igs_ssr_header(b->o, n, &h) == GC_OK && h.version == 1 && h.subtype == message &&
		       h.epoch_s == EPOQUE && h.update_interval == UDI && h.multiple_message && h.iod_ssr == IOD &&
		       h.provider_id == FOURNISSEUR && h.solution_id == SOLUTION && h.has_regional_crs == repere &&
		       h.regional_crs == repere && h.dispersive_bias_consistency == phase && !h.mw_consistency &&
		       (message == 201 || h.n_satellites == N_SAT),
	       "IM%03u : en-tête seul mal lu", message);

	uint8_t trame[1200];
	size_t lt = 0;
	EXIGER(gc_encode_frame(b->o, n, trame, sizeof trame, &lt) == GC_OK, "IM%03u : trame", message);
	json_t *j = gc_decode_full_json(trame, lt, nullptr), *x = json_object_get(j, "IgsSsr");
	json_t *r = json_object_get(x, "regional_crs");
	EXIGER(x && !strcmp(json_string_value(json_object_get(x, "kind")), genre) &&
		       json_integer_value(json_object_get(x, "iod_ssr")) == IOD &&
		       json_integer_value(json_object_get(x, "provider_id")) == FOURNISSEUR &&
		       json_integer_value(json_object_get(x, "solution_id")) == SOLUTION &&
		       (repere ? json_is_true(r) : json_is_null(r)) &&
		       (message == 201 || json_integer_value(json_object_get(x, "n_satellites")) == N_SAT),
	       "IM%03u : en-tête mal montré par l'inspecteur RTCM", message);
	json_decref(j);

	gc_ssr_message m;
	if (gc_decode_ssr(b->o, n, &m) != GC_OK) {
		EXIGER(false, "IM%03u : refusé", message);
		return;
	}
	const gc_ssr_header *e = &m.header;
	EXIGER(e->format.igs && e->format.version == 1 && e->epoch_s == EPOQUE && e->update_interval == UDI &&
		       e->multiple_message && e->iod_ssr == IOD && e->provider_id == FOURNISSEUR &&
		       e->solution_id == SOLUTION && e->has_regional_crs == repere && e->regional_crs == repere &&
		       e->dispersive_bias_consistency == phase && !e->mw_consistency,
	       "IM%03u : en-tête mal lu", message);
	if (message != 201)
		corps(&m, c, g);
	uint8_t *q = calloc(1, GC_SSR_MAX_LEN);
	size_t lq = 0;
	gc_ssr_encode_error err;
	EXIGER(q && gc_encode_ssr_igs(&m, q, GC_SSR_MAX_LEN, &lq, &err) == GC_OK && lq == n && !memcmp(q, b->o, n),
	       "IM%03u : réécrit autrement", message);
	free(q);
	gc_ssr_message_free(&m);
}

static void essai_messages(void)
{
	bits b;
	for (size_t c = 0; c < sizeof CONST / sizeof *CONST; c++)
		for (size_t g = 0; g < sizeof GENRE / sizeof *GENRE; g++) {
			ecrire(&b, c, g, N_SIGNAUX);
			relire(&b, CONST[c].base + GENRE[g].n, GENRE[g].nom, c, g);
		}
}

/* VTEC : qualité, nombre de couches moins un, puis par couche hauteur, degré et ordre moins un, cosinus et sinus. */
static void essai_vtec(void)
{
	bits b = {0};
	entete(&b, 201, false);
	u(&b, 77, 9);
	u(&b, 1, 2);
	for (int c = 0; c < 2; c++) {
		u(&b, 45u + (uint32_t)c, 8);
		u(&b, 2, 4); /* degré 3 */
		u(&b, 1, 4); /* ordre 2 */
		for (int k = 0; k < 14; k++)
			s(&b, valeur((size_t)k, c, 32767), 16);
	}
	relire(&b, 201, "vtec", 0, 0);
}

/* ------------------------------------------------------------------ RTCM inchangé */

/* Mêmes champs dans les messages SSR du RTCM (1057 à 1068, 1240 à 1270) : leur codage ne doit pas bouger d'un bit.
 * Somme FNV-1a de toutes les trames, relevée avant l'alignement du 4076 sur la norme. */
static void essai_rtcm(void)
{
	static const uint64_t ATTENDU = 15906712559463441600u;
	uint64_t f = 14695981039346656037u;
	size_t messages = 0;
	uint8_t *q = malloc(GC_SSR_MAX_LEN), *q2 = malloc(GC_SSR_MAX_LEN);
	for (size_t c = 0; q && q2 && c < sizeof CONST / sizeof *CONST; c++)
		for (size_t g = 0; g < sizeof GENRE / sizeof *GENRE; g++) {
			bits b;
			uint16_t t;
			gc_ssr_message m, m2;
			gc_ssr_encode_error e;
			size_t n = 0, n2 = 0;
			ecrire(&b, c, g, 2);
			if (gc_rtcm_ssr_msg(CONST[c].c, GENRE[g].k, &t) != GC_OK || gc_decode_ssr(b.o, (b.n + 7) / 8, &m) != GC_OK)
				continue;
			/* L'en-tête vient d'ici, pas de la lecture du 4076. */
			m.header.iod_ssr = IOD;
			m.header.provider_id = FOURNISSEUR;
			m.header.solution_id = SOLUTION;
			m.header.regional_crs = m.header.has_regional_crs;
			if (CONST[c].c == GC_GLONASS)
				m.header.epoch_s = 54321;
			int rc = gc_encode_ssr_rtcm(&m, q, GC_SSR_MAX_LEN, &n, &e);
			EXIGER(rc == GC_OK && (((unsigned)q[0] << 4) | q[1] >> 4) == t, "RTCM %u : refusé", t);
			for (size_t k = 0; rc == GC_OK && k < n; k++)
				f = (f ^ q[k]) * 1099511628211u;
			EXIGER(rc == GC_OK && gc_decode_ssr(q, n, &m2) == GC_OK, "RTCM %u : illisible", t);
			if (rc == GC_OK) {
				EXIGER(m2.header.iod_ssr == IOD && m2.header.provider_id == FOURNISSEUR &&
					       gc_encode_ssr_rtcm(&m2, q2, GC_SSR_MAX_LEN, &n2, &e) == GC_OK && n2 == n &&
					       !memcmp(q, q2, n),
				       "RTCM %u : relu autrement", t);
				gc_ssr_message_free(&m2);
			}
			gc_ssr_message_free(&m);
			messages++;
		}
	free(q);
	free(q2);
	EXIGER(messages == 42 && f == ATTENDU, "RTCM : %zu messages, somme %llu", messages, (unsigned long long)f);
}

/* ------------------------------------------------------------------ signaux (IDF024) */

/* Tables de la norme, indice par indice ; « -- » : réservé ou absent. */
static void essai_signaux(void)
{
	static const struct {
		gc_constellation c;
		const char *t;
	} T[] = {
		{GC_GPS, "1C 1P 1W 1S 1L 2C 2D 2S 2L -- 2P 2W -- -- 5I 5Q"},
		{GC_GLONASS, "1C 1P 2C 2P 4A 4B 6A 6B 3I 3Q"},
		{GC_GALILEO, "1A 1B 1C -- -- 5I 5Q -- 7I 7Q -- -- -- -- 6A 6B 6C"},
		{GC_QZSS, "1C 1S 1L 2S 2L -- 5I 5Q -- 6S 6L -- -- -- -- -- -- 6E"},
		{GC_BEIDOU, "2I 2Q -- 6I 6Q -- 7I 7Q -- 1D 1P -- 5D 5P -- 1A -- -- 6A"},
		{GC_SBAS, "1C 5I 5Q"},
	};
	for (size_t k = 0; k < sizeof T / sizeof *T; k++)
		for (uint8_t i = 0; i < 32; i++) {
			const char *nom = 3u * i < strlen(T[k].t) ? T[k].t + 3u * i : "--";
			gc_signal lu, attendu;
			uint8_t j = 255;
			int rc = gc_igs_signal(T[k].c, i, &lu);
			if (gc_signal_parse(nom, 2, &attendu) != GC_OK) {
				EXIGER(rc == GC_NONE, "constellation %d, indice %u : réservé par la norme", (int)T[k].c, i);
				continue;
			}
			EXIGER(rc == GC_OK && gc_signal_eq(lu, attendu), "constellation %d, indice %u : %.2s attendu",
			       (int)T[k].c, i, nom);
			EXIGER(gc_igs_signal_indicator(T[k].c, attendu, &j) == GC_OK && j == i,
			       "constellation %d, %.2s : indice %u, attendu %u", (int)T[k].c, nom, j, i);
		}
}

/* Les 43 messages de la norme, en trames, pour un décodeur extérieur (tools/controle_rtklib_ssr.py). */
static int ecrire_trames(const char *chemin)
{
	FILE *f = fopen(chemin, "wb");
	bool ok = f;
	for (size_t c = 0; c < sizeof CONST / sizeof *CONST; c++)
		for (size_t g = 0; g < sizeof GENRE / sizeof *GENRE; g++) {
			bits b;
			uint8_t t[1200];
			size_t n = 0;
			ecrire(&b, c, g, N_SIGNAUX);
			ok = ok && gc_encode_frame(b.o, (b.n + 7) / 8, t, sizeof t, &n) == GC_OK && fwrite(t, 1, n, f) == n;
		}
	return f && !fclose(f) && ok ? 0 : 1;
}

/* IDF012 : numéro d'éphéméride, 8 bits de poids faible, sauf BeiDou (toe/720 modulo 240). */
static void essai_iod(void)
{
	static const struct {
		gc_constellation c;
		uint32_t age;
		double toe;
		size_t n;
		uint32_t iod;
	} t[] = {
		{GC_GPS, 87, 7200, 1, 87},	       {GC_GALILEO, 0x3a5, 600, 1, 0xa5},
		{GC_GLONASS, 77, 0, 1, 77},	       {GC_QZSS, 200, 100, 1, 200},
		{GC_BEIDOU, 1, 0, 1, 0},	       {GC_BEIDOU, 1, 3600, 1, 5},
		{GC_BEIDOU, 1, 172080, 1, 239},    {GC_BEIDOU, 1, 172800, 1, 0},
		{GC_BEIDOU, 31, 604080, 1, 119},   {GC_BEIDOU, 5, 3608, 0, 0},
		{GC_BEIDOU, 5, 604800, 0, 0},    {GC_BEIDOU, 5, -720, 0, 0},
	};
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
		uint32_t v[3] = {0};
		size_t n = gc_igs_iod(t[i].c, t[i].age, t[i].toe, v);
		EXIGER(n == t[i].n && (!n || v[0] == t[i].iod), "numéro d'éphéméride, cas %zu : %zu, %u", i, n, (unsigned)v[0]);
	}
}

/* IGS SSR v1.00, tableau 7 : IDF001 = 7 est réservé à une extension de version. */
static void essai_version_enveloppe(void)
{
	bits b;
	ecrire(&b, 0, 0, N_SIGNAUX);
	size_t n = (b.n + 7) / 8;
	uint8_t trame[1200], sortie[1100];
	size_t lt = 0, ls = 0;
	gc_ssr_message m;
	int lecture = gc_decode_ssr(b.o, n, &m);
	EXIGER(lecture == GC_OK, "IM021 v1 : base de l’essai");
	if (lecture == GC_OK) {
		m.header.format.version = 7;
		EXIGER(gc_encode_ssr_igs(&m, sortie, sizeof sortie, &ls, nullptr) == GC_ERR_DOMAIN,
		       "IM021 : la version réservée 7 est émise");
		gc_ssr_encoded morceaux;
		int rc = gc_encode_ssr_igs_split(&m, &morceaux);
		EXIGER(rc == GC_OK && morceaux.has_error && !morceaux.n_payloads,
		       "IM021 : la publication découpée émet la version 7");
		gc_ssr_encoded_free(&morceaux);
		gc_ssr_message_free(&m);
	}

	EXIGER(gc_encode_frame(b.o, n, trame, sizeof trame, &lt) == GC_OK, "IM021 v1 : trame de l’essai");
	json_t *doc = gc_decode_full_json(trame, lt - 1, nullptr);
	const char *erreur = json_string_value(json_object_get(doc, "error"));
	EXIGER(erreur && !strcmp(erreur, "Incomplete"), "IM021 : le CRC tronqué est accepté");
	json_decref(doc);
	trame[lt - 1] ^= 1;
	doc = gc_decode_full_json(trame, lt, nullptr);
	erreur = json_string_value(json_object_get(doc, "error"));
	EXIGER(erreur && !strcmp(erreur, "NotValid"), "IM021 : le CRC incorrect est accepté");
	json_decref(doc);
	trame[lt - 1] ^= 1;
	trame[0] = 0xd2;
	doc = gc_decode_full_json(trame, lt, nullptr);
	erreur = json_string_value(json_object_get(doc, "error"));
	EXIGER(erreur && !strcmp(erreur, "NotValid"), "IM021 : le préambule incorrect est accepté");
	json_decref(doc);

	b.o[1] = (uint8_t)(b.o[1] | 0x0e);
	gc_igs_ssr_header h;
	EXIGER(gc_decode_igs_ssr_header(b.o, n, &h) == GC_NONE, "IM021 : version 7 décodée comme en-tête courant");
	lecture = gc_decode_ssr(b.o, n, &m);
	EXIGER(lecture == GC_NONE, "IM021 : version 7 décodée comme corps courant");
	if (lecture == GC_OK)
		gc_ssr_message_free(&m);
	EXIGER(gc_encode_frame(b.o, n, trame, sizeof trame, &lt) == GC_OK, "IM021 v7 : trame de l’essai");
	doc = gc_decode_full_json(trame, lt, nullptr);
	EXIGER(json_integer_value(json_object_get(doc, "Unsupported")) == 4076,
	       "IM021 : version 7 présentée comme décodée");
	json_decref(doc);
}

/* IGS SSR v1.00, tableau 7 : IDF003 est un temps de semaine de 0 à 604799 s. */
static void essai_epoque_semaine(void)
{
	static const uint32_t cas[] = {0, 604799, 604800, 1048575};
	for (size_t i = 0; i < sizeof cas / sizeof *cas; i++) {
		bits b;
		ecrire(&b, 0, 0, N_SIGNAUX);
		uint8_t trame[1200], sortie[1100];
		size_t n = (b.n + 7) / 8, lt = 0, ls = 0;
		gc_ssr_message m;
		int lecture = gc_decode_ssr(b.o, n, &m);
		EXIGER(lecture == GC_OK, "IM021 : base de l’essai de l’époque");
		bool valide = i < 2;
		if (lecture == GC_OK) {
			m.header.epoch_s = cas[i];
			int rc = gc_encode_ssr_igs(&m, sortie, sizeof sortie, &ls, nullptr);
			EXIGER(rc == (valide ? GC_OK : GC_ERR_DOMAIN), "IM021 : encodage de l’époque %u", cas[i]);
			gc_ssr_encoded morceaux;
			rc = gc_encode_ssr_igs_split(&m, &morceaux);
			EXIGER(rc == GC_OK && morceaux.has_error != valide && (morceaux.n_payloads > 0) == valide,
			       "IM021 : publication découpée à l’époque %u", cas[i]);
			gc_ssr_encoded_free(&morceaux);
			gc_ssr_message_free(&m);
		}
		for (unsigned j = 0; j < 20; j++) {
			unsigned pos = 23 + j;
			uint8_t masque = (uint8_t)(0x80u >> (pos % 8));
			b.o[pos / 8] &= (uint8_t)~masque;
		}
		b.n = 23;
		u(&b, cas[i], 20);
		gc_igs_ssr_header h;
		int rc = gc_decode_igs_ssr_header(b.o, n, &h);
		EXIGER(valide ? rc == GC_OK && h.epoch_s == cas[i] : rc == GC_NONE,
		       "IM021 : lecture de l’en-tête à l’époque %u", cas[i]);
		rc = gc_decode_ssr(b.o, n, &m);
		EXIGER(valide ? rc == GC_OK && m.header.epoch_s == cas[i] : rc == GC_NONE,
		       "IM021 : lecture du corps à l’époque %u", cas[i]);
		if (rc == GC_OK)
			gc_ssr_message_free(&m);
		EXIGER(gc_encode_frame(b.o, n, trame, sizeof trame, &lt) == GC_OK, "IM021 : trame pour l’époque %u", cas[i]);
		json_t *doc = gc_decode_full_json(trame, lt, nullptr);
		json_t *j = json_object_get(doc, "IgsSsr");
		EXIGER(valide ? j && json_integer_value(json_object_get(j, "epoch_s")) == cas[i] :
			       json_integer_value(json_object_get(doc, "Unsupported")) == 4076,
		       "IM021 : inspecteur à l’époque %u", cas[i]);
		json_decref(doc);
	}
}

int main(int argc, char **argv)
{
	if (argc == 2)
		return ecrire_trames(argv[1]);
	essai_iod();
	essai_signaux();
	essai_messages();
	essai_vtec();
	essai_rtcm();
	essai_version_enveloppe();
	essai_epoque_semaine();
	printf("test_ssr_igs : 43 messages IGS SSR et contrôles d’en-tête, %d échec(s)\n", echecs);
	return echecs ? 1 : 0;
}
