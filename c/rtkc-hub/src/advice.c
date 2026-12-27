/*
 * Règles pures partagées par la route stream_advice et par mh-poller (station::advice_watch).
 * API des stations v1, document 10 : constats sur le flux (crates/hub/src/api/station.rs :
 * stream_advice, advice_findings, telemetry_findings, sigqc_findings, signal_variants).
 * Lecture seule ; les seuils sont ceux du Rust (gnss_engine::sigqc pour la qualité par signal).
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gnss_codec/gc_classify.h"

#include "json.h"
#include "advice.h"
#include "text.h"

#include "mh_common.h"

#define EPOCH_TOLERANCE_S 0.02
#define HALF_CYCLE_SHARE 0.05
#define SWITCHES_PER_HOUR_MAX 3
#define MP_MAX_M 0.30
#define SLIPS_PER_1000_MAX 1.0
#define COMPLETENESS_MIN 0.95

/* ---- serde_json::Value ---- */
static json_t *idx(json_t *v, const char *k)
{
	json_t *x = json_is_object(v) ? json_object_get(v, k) : nullptr;
	return x ? x : json_null();
}

static bool as_u64(json_t *v, uint64_t *out)
{
	if (!json_is_integer(v) || json_integer_value(v) < 0)
		return false;
	*out = (uint64_t)json_integer_value(v);
	return true;
}

static bool as_f64(json_t *v, double *out)
{
	if (!json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static bool is_str(json_t *v, const char *s)
{
	return json_is_string(v) && json_string_length(v) == strlen(s) && !strcmp(json_string_value(v), s);
}

static void push(json_t *out, json_t *f)
{
	if (f)
		json_array_append_new(out, f);
	else
		json_array_clear(out); /* mémoire : la réponse sera refusée plus loin */
}

/* u16::from_str : « + » facultatif, chiffres, sans débordement. */
static bool parse_u16(const char *s, uint16_t *out)
{
	size_t i = s[0] == '+' ? 1 : 0;
	if (!s[i])
		return false;
	uint32_t v = 0;
	for (; s[i]; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		v = v * 10 + (uint32_t)(s[i] - '0');
		if (v > 65535)
			return false;
	}
	*out = (uint16_t)v;
	return true;
}

typedef struct {
	uint16_t t[512];
	size_t n;
} types_t;

static bool has(const types_t *t, uint16_t v)
{
	for (size_t i = 0; i < t->n; i++)
		if (t->t[i] == v)
			return true;
	return false;
}

/* Décode un caractère UTF-8 (texte valide). */
static uint32_t utf8_at(const unsigned char *s, size_t n, size_t i, size_t *w)
{
	unsigned char b = s[i];
	if (b < 0x80) {
		*w = 1;
		return b;
	}
	size_t k = b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
	if (k > n - i)
		k = n - i;
	uint32_t c = b & (k == 2 ? 0x1F : k == 3 ? 0x0F : 0x07);
	for (size_t j = 1; j < k; j++)
		c = (c << 6) | (s[i + j] & 0x3F);
	*w = k;
	return c;
}

/* Mots de str::split_whitespace (blancs Unicode), en majuscules ASCII : tableau de chaînes. */
static json_t *words_upper(const char *s, size_t n)
{
	json_t *a = json_array();
	const unsigned char *u = (const unsigned char *)s;
	size_t i = 0;
	while (a && i < n) {
		size_t w;
		while (i < n && mh_uni_space(utf8_at(u, n, i, &w)))
			i += w;
		if (i >= n)
			break;
		size_t st = i;
		while (i < n && !mh_uni_space(utf8_at(u, n, i, &w)))
			i += w;
		char *t = malloc(i - st + 1);
		if (!t) {
			json_decref(a);
			return nullptr;
		}
		for (size_t j = st; j < i; j++)
			t[j - st] = (char)(s[j] >= 'a' && s[j] <= 'z' ? s[j] - 'a' + 'A' : s[j]);
		t[i - st] = '\0';
		json_array_append_new(a, json_stringn(t, i - st));
		free(t);
	}
	return a;
}

static bool ieq_ascii(const char *a, size_t n, const char *lit)
{
	if (n != strlen(lit))
		return false;
	for (size_t i = 0; i < n; i++) {
		char x = a[i], y = lit[i];
		if (x >= 'a' && x <= 'z')
			x = (char)(x - 'a' + 'A');
		if (y >= 'a' && y <= 'z')
			y = (char)(y - 'a' + 'A');
		if (x != y)
			return false;
	}
	return true;
}

/* str::trim().to_ascii_uppercase() d'une valeur texte (sinon ""), alloué. */
static char *trim_upper(json_t *v, size_t *len)
{
	const char *s = json_is_string(v) ? json_string_value(v) : "";
	size_t n = json_is_string(v) ? json_string_length(v) : 0, a, l;
	mh_trim_unicode(s, n, &a, &l);
	char *o = malloc(l + 1);
	if (!o)
		return nullptr;
	for (size_t i = 0; i < l; i++)
		o[i] = (char)(s[a + i] >= 'a' && s[a + i] <= 'z' ? s[a + i] - 'a' + 'A' : s[a + i]);
	o[l] = '\0';
	*len = l;
	return o;
}

/* ---- signal_variants ---- */

typedef struct {
	char code[4]; /* 3 octets */
} sig;

static int cmpsig(const void *a, const void *b)
{
	return memcmp(((const sig *)a)->code, ((const sig *)b)->code, 3);
}

/* codes : signaux de 3 octets, triés, sans doublon (BTreeSet<String>). */
static size_t codes(json_t *v, sig **out)
{
	*out = nullptr;
	json_t *a = idx(v, "signals");
	if (!json_is_array(a) || !json_array_size(a))
		return 0;
	sig *s = calloc(json_array_size(a), sizeof *s);
	if (!s)
		return 0;
	size_t n = 0, i;
	json_t *x;
	json_array_foreach(a, i, x)
	{
		if (json_is_string(x) && json_string_length(x) == 3)
			memcpy(s[n++].code, json_string_value(x), 3);
	}
	if (n)
		qsort(s, n, sizeof *s, cmpsig);
	size_t k = 0;
	for (size_t j = 0; j < n; j++)
		if (!k || memcmp(s[k - 1].code, s[j].code, 3))
			s[k++] = s[j];
	*out = s;
	return k;
}

/* c.chars().nth(2) d'un texte de 3 octets : le troisième caractère, sinon ' '. Rendu en point de
 * code. Faux si c[..2] coupe un caractère (le Rust panique : signal écarté ici). */
static bool split_sig(const char *c, uint32_t *attr)
{
	const unsigned char *u = (const unsigned char *)c;
	if ((u[2] & 0xC0) == 0x80)
		return false; /* c[..2] hors d'une frontière de caractère */
	size_t w0, w1;
	utf8_at(u, 3, 0, &w0);
	if (w0 >= 3) {
		*attr = ' ';
		return true;
	}
	utf8_at(u, 3, w0, &w1);
	*attr = w0 + w1 < 3 ? utf8_at(u, 3, w0 + w1, &w1) : ' ';
	return true;
}

typedef struct {
	char key[3];
	uint32_t attr;
	size_t n;
} vote;

static json_t *signal_variants(json_t *suite, json_t *const *others, size_t nothers)
{
	sig *mine = nullptr;
	size_t nm = codes(suite, &mine);
	json_t *res = nullptr;
	vote *v = nullptr;
	size_t nv = 0, cap = 0;
	mh_buf differ, paired;
	mh_buf_init(&differ, 0);
	mh_buf_init(&paired, 0);
	if (!nm)
		goto out;
	for (size_t o = 0; o < nothers; o++) {
		sig *cs = nullptr;
		size_t nc = codes(others[o], &cs);
		for (size_t i = 0; i < nc; i++) {
			uint32_t attr;
			if (!split_sig(cs[i].code, &attr))
				continue;
			size_t j = 0;
			for (; j < nv; j++)
				if (!memcmp(v[j].key, cs[i].code, 2) && v[j].attr == attr)
					break;
			if (j == nv) {
				if (nv == cap) {
					size_t ncap = cap ? cap * 2 : 32;
					vote *nvv = realloc(v, ncap * sizeof *nvv);
					if (!nvv) {
						free(cs);
						goto out;
					}
					v = nvv;
					cap = ncap;
				}
				memcpy(v[nv].key, cs[i].code, 2);
				v[nv].attr = attr;
				v[nv].n = 0;
				nv++;
			}
			v[j].n++;
		}
		free(cs);
	}
	size_t ndiff = 0;
	for (size_t i = 0; i < nm; i++) {
		uint32_t attr;
		if (!split_sig(mine[i].code, &attr))
			continue;
		bool key_seen = false, shared = false;
		for (size_t j = 0; j < nv; j++)
			if (!memcmp(v[j].key, mine[i].code, 2)) {
				key_seen = true;
				if (v[j].attr == attr)
					shared = true;
			}
		if (!key_seen)
			continue;
		/* une de mes variantes de cette bande partagée par une autre base */
		for (size_t m = 0; !shared && m < nm; m++) {
			uint32_t a2;
			if (memcmp(mine[m].code, mine[i].code, 2) || !split_sig(mine[m].code, &a2))
				continue;
			for (size_t j = 0; j < nv; j++)
				if (!memcmp(v[j].key, mine[i].code, 2) && v[j].attr == a2)
					shared = true;
		}
		if (shared)
			continue;
		/* max_by_key : le dernier maximum dans l'ordre croissant des attributs */
		uint32_t best = 0;
		size_t bn = 0;
		uint32_t prev = 0;
		bool started = false;
		for (;;) {
			bool found = false;
			uint32_t a = 0;
			size_t an = 0;
			for (size_t j = 0; j < nv; j++)
				if (!memcmp(v[j].key, mine[i].code, 2) && (!started || v[j].attr > prev) &&
				    (!found || v[j].attr < a)) {
					found = true;
					a = v[j].attr;
					an = v[j].n;
				}
			if (!found)
				break;
			if (an >= bn) {
				bn = an;
				best = a;
			}
			prev = a;
			started = true;
		}
		if (bn >= 2) {
			char enc[5];
			size_t el;
			if (best < 0x80) {
				enc[0] = (char)best;
				el = 1;
			} else if (best < 0x800) {
				enc[0] = (char)(0xC0 | (best >> 6));
				enc[1] = (char)(0x80 | (best & 0x3F));
				el = 2;
			} else {
				enc[0] = (char)(0xE0 | (best >> 12));
				enc[1] = (char)(0x80 | ((best >> 6) & 0x3F));
				enc[2] = (char)(0x80 | (best & 0x3F));
				el = 3;
			}
			if (ndiff) {
				mh_buf_putc(&differ, ' ');
				mh_buf_putc(&paired, ' ');
			}
			mh_buf_put(&differ, mine[i].code, 3);
			mh_buf_put(&paired, mine[i].code, 3);
			mh_buf_putc(&paired, '/');
			mh_buf_put(&paired, enc, el);
			ndiff++;
		}
	}
	if (!ndiff || mh_buf_failed(&differ) || mh_buf_failed(&paired))
		goto out;
	res = json_pack("{s:s, s:s, s:{s:s%, s:s%, s:I}, s:s, s:n}", "code", "signal_variants", "severity", "info",
			"evidence", "signals", differ.data, differ.len, "paired_as", paired.data, paired.len, "other_bases",
			(json_int_t)nothers, "effect",
			"aucun : variantes appariées avec celles des voisines (hypothèse de traitement, pas une équivalence physique)",
			"rtkbase_action");
out:
	free(mine);
	free(v);
	mh_buf_free(&differ);
	mh_buf_free(&paired);
	return res;
}

/* ---- sigqc_findings ---- */

static void sigqc_findings(json_t *q, json_t *out)
{
	uint64_t ep = 0;
	if (!as_u64(idx(q, "epochs"), &ep) || ep < 20)
		return;
	json_t *mp = idx(q, "mp_rms_m");
	json_t *high = json_object();
	double worst = 0.0;
	if (high && json_is_object(mp)) {
		const char *k;
		json_t *x;
		json_object_foreach(mp, k, x)
		{
			double f;
			if (as_f64(x, &f) && f > MP_MAX_M) {
				json_object_set(high, k, x);
				worst = fmax(worst, f);
			}
		}
	}
	if (high && json_object_size(high)) {
		push(out, json_pack("{s:s, s:s, s:{s:O, s:f}, s:s, s:s}", "code", "multipath_high", "severity",
				    worst > 2.0 * MP_MAX_M ? "warning" : "info", "evidence", "mp_rms_m", high, "igs_max_m", MP_MAX_M,
				    "effect",
				    "pseudodistances bruitées : fixations plus lentes pour les rovers, positions code dégradées",
				    "rtkbase_action",
				    "vérifier l'environnement de l'antenne (réflecteurs, murs, toit métallique), sa hauteur et son plan de masse ; masque d'élévation 5 à 10°"));
	}
	json_decref(high);
	uint64_t phases = 0;
	if (!as_u64(idx(q, "phases"), &phases))
		phases = 0;
	double slips;
	if (as_f64(idx(q, "slips_per_1000"), &slips) && phases >= 1000 && slips > SLIPS_PER_1000_MAX)
		push(out, json_pack("{s:s, s:s, s:{s:f, s:O, s:I, s:f}, s:s, s:s}", "code", "cycle_slips_frequent", "severity",
				    slips > 5.0 * SLIPS_PER_1000_MAX ? "warning" : "info", "evidence", "slips_per_1000", slips,
				    "slips", idx(q, "slips"), "phases", (json_int_t)phases, "igs_max", SLIPS_PER_1000_MAX, "effect",
				    "ambiguïtés réinitialisées : fixations interrompues chez les rovers et dans le contrôle RTK",
				    "rtkbase_action",
				    "vérifier le câble et les connecteurs d'antenne, l'alimentation, les interférences proches (émetteurs, LTE), le dégagement du ciel"));
	double cpl;
	uint64_t expd = 0;
	if (as_f64(idx(q, "completeness"), &cpl) && as_u64(idx(q, "expected"), &expd) && expd >= 100 &&
	    cpl < COMPLETENESS_MIN)
		push(out, json_pack("{s:s, s:s, s:{s:f, s:O, s:O, s:f}, s:s, s:s}", "code", "completeness_low", "severity",
				    "info", "evidence", "completeness", cpl, "observed", idx(q, "observed"), "expected",
				    idx(q, "expected"), "igs_min", COMPLETENESS_MIN, "effect",
				    "observations manquantes au-dessus de 10° : moins de satellites utiles pour les rovers",
				    "rtkbase_action",
				    "vérifier le masque d'élévation et le suivi de toutes les bandes dans le récepteur, puis le dégagement du ciel"));
}

/* ---- advice_findings ---- */

static const char EFFECT_GENERIC[] = "calibration d'antenne non établie : centres de phase non corrigés par le hub";
static const char ACTION_GENERIC[] = "facultatif : déclarer le type IGS de l'antenne et son radôme, repris dans la 1033";

void mh_advice_findings(json_t *receiver, json_t *declared, json_t *suite, json_t *sats, json_t *const *others,
			    size_t nothers, json_t *out)
{
	types_t ty = {.n = 0};
	json_t *tm = idx(suite, "types");
	if (json_is_object(tm)) {
		const char *k;
		json_t *x;
		json_object_foreach(tm, k, x)
		{
			uint16_t t;
			if (ty.n < 512 && parse_u16(k, &t))
				ty.t[ty.n++] = t;
		}
	}
	json_t *av = idx(receiver, "antenna");
	const char *as = json_is_string(av) ? json_string_value(av) : "";
	size_t an = json_is_string(av) ? json_string_length(av) : 0, a0, al;
	mh_trim_unicode(as, an, &a0, &al);
	const char *ant = as + a0;
	if (!has(&ty, 1033) && al == 0) {
		push(out, json_pack("{s:s, s:s, s:{s:s}, s:s, s:s}", "code", "antenna_generic", "severity", "info", "evidence",
				    "rtcm_1033", "absente", "effect", EFFECT_GENERIC, "rtkbase_action", ACTION_GENERIC));
	} else if (al == 0 || ieq_ascii(ant, al, "ADVNULLANTENNA") || ieq_ascii(ant, al, "NONE")) {
		push(out, json_pack("{s:s, s:s, s:{s:s%}, s:s, s:s}", "code", "antenna_generic", "severity", "info", "evidence",
				    "rtcm_1033_antenna", al ? ant : "vide", al ? al : (size_t)4, "effect", EFFECT_GENERIC,
				    "rtkbase_action", ACTION_GENERIC));
	}
	if (declared && !json_is_null(declared)) {
		json_t *d = idx(declared, "antenna");
		size_t dtl, drl;
		char *dt = trim_upper(idx(d, "igs_type"), &dtl), *dr = trim_upper(idx(d, "radome"), &drl);
		json_t *words = words_upper(ant, al);
		if (dt && dr && words) {
			const char *drs = drl ? dr : "NONE";
			size_t nw = json_array_size(words);
			const char *w0 = nw ? json_string_value(json_array_get(words, 0)) : "";
			bool generic = !nw || !strcmp(w0, "ADVNULLANTENNA") || !strcmp(w0, "NONE");
			if (dtl && !generic) {
				const char *rr = nw > 1 ? json_string_value(json_array_get(words, nw - 1)) : "NONE";
				if (strcmp(w0, dt) || strcmp(rr, drs)) {
					mh_buf decl;
					mh_buf_init(&decl, 0);
					mh_buf_puts(&decl, dt);
					mh_buf_putc(&decl, ' ');
					mh_buf_puts(&decl, drs);
					push(out, mh_buf_failed(&decl)
							  ? nullptr
							  : json_pack("{s:s, s:s, s:{s:s%, s:s}, s:s, s:s}", "code", "antenna_mismatch",
								      "severity", "warning", "evidence", "rtcm_1033_antenna", ant, al,
								      "declared", decl.data, "effect",
								      "le hub retient la 1033 ; si elle est fausse, centres de phase mal corrigés",
								      "rtkbase_action",
								      "corriger la 1033 ou les métadonnées déclarées pour qu'elles concordent"));
					mh_buf_free(&decl);
				}
			}
		}
		free(dt);
		free(dr);
		json_decref(words);
	}
	if (!has(&ty, 1005) && !has(&ty, 1006))
		push(out, json_pack("{s:s, s:s, s:{s:[i, i]}, s:s, s:s}", "code", "reference_msg_missing", "severity", "warning",
				    "evidence", "missing", 1005, 1006, "effect",
				    "position de la station inconnue des rovers et du hub", "rtkbase_action",
				    "rétablir 1005 ou 1006 (toutes les 10 s)"));
	json_t *ids = idx(suite, "station_ids");
	if (json_is_array(ids) && json_array_size(ids) >= 2)
		push(out, json_pack("{s:s, s:s, s:{s:O}, s:s, s:s}", "code", "station_ids_mixed", "severity", "warning",
				    "evidence", "station_ids", ids, "effect",
				    "observations de plusieurs stations dans le même point de montage : un rover RTK reçoit un mélange incohérent ; le hub n'analyse que le premier identifiant vu",
				    "rtkbase_action",
				    "une seule source par point de montage, ou le même identifiant de station (1005/MSM) si c'est voulu (complément de constellations)"));
	bool msm = false;
	for (size_t i = 0; i < ty.n; i++)
		if (gc_type_msm(ty.t[i]))
			msm = true;
	static const int LEG[8] = {1001, 1002, 1003, 1004, 1009, 1010, 1011, 1012};
	json_t *legacy = json_array();
	for (size_t i = 0; legacy && i < 8; i++)
		if (has(&ty, (uint16_t)LEG[i]))
			json_array_append_new(legacy, json_integer(LEG[i]));
	if (legacy && json_array_size(legacy) && msm)
		push(out, json_pack("{s:s, s:s, s:{s:O}, s:s, s:s, s:{s:s, s:O}}", "code", "legacy_obs_duplicate", "severity",
				    "info", "evidence", "types", legacy, "effect", "observations émises deux fois (ancien format et MSM)",
				    "rtkbase_action", "aucune obligation : utile seulement si d'anciens rovers en dépendent",
				    "station_patch", "op", "drop_types", "types", legacy));
	else if (legacy && json_array_size(legacy))
		push(out, json_pack("{s:s, s:s, s:{s:O}, s:s, s:s}", "code", "legacy_obs_only", "severity", "warning",
				    "evidence", "types", legacy, "effect", "le contrôle RTK et le PPP du hub lisent les MSM seulement",
				    "rtkbase_action", "émettre des MSM4 ou MSM7"));
	json_decref(legacy);
	/* constellations vues : premier octet de « sat » s'il est un caractère entier */
	bool seen[128] = {false};
	if (json_is_array(sats)) {
		size_t i;
		json_t *s;
		json_array_foreach(sats, i, s)
		{
			json_t *x = idx(s, "sat");
			if (json_is_string(x) && json_string_length(x) >= 1) {
				unsigned char c0 = (unsigned char)json_string_value(x)[0];
				if (c0 < 0x80)
					seen[c0] = true;
			}
		}
	}
	static const struct {
		char sys;
		uint16_t eph[2];
		const char *name;
	} EPH[4] = {{'G', {1019, 0}, "1019"}, {'R', {1020, 0}, "1020"}, {'E', {1045, 1046}, "1045/1046"},
		    {'C', {1042, 0}, "1042"}};
	for (size_t i = 0; i < 4; i++) {
		bool any = has(&ty, EPH[i].eph[0]) || (EPH[i].eph[1] && has(&ty, EPH[i].eph[1]));
		if (seen[(unsigned char)EPH[i].sys] && !any) {
			char sys[2] = {EPH[i].sys, 0}, act[48];
			snprintf(act, sizeof act, "ajouter %s", EPH[i].name);
			push(out, json_pack("{s:s, s:s, s:{s:s, s:s}, s:s, s:s}", "code", "ephemeris_missing", "severity", "info",
					    "evidence", "constellation", sys, "missing", EPH[i].name, "effect",
					    "éphémérides prises sur d'autres flux par le hub ; rovers isolés privés de cette constellation",
					    "rtkbase_action", act));
		}
	}
	bool glo = false;
	for (uint16_t t = 1081; t <= 1087; t++)
		glo = glo || has(&ty, t);
	for (uint16_t t = 1009; t <= 1012; t++)
		glo = glo || has(&ty, t);
	if (seen['R'] && !has(&ty, 1230) && glo)
		push(out, json_pack("{s:s, s:s, s:{s:s, s:i}, s:s, s:s, s:{s:s, s:s}}", "code", "glonass_bias_missing",
				    "severity", "info", "evidence", "rtcm_1230", "absente", "window_s", 60, "effect",
				    "RTK GLONASS moins fiable pour les rovers d'une autre marque que la base (biais code-phase inconnus)",
				    "rtkbase_action",
				    "activer la 1230 dans le récepteur ; avec Station de RTK Community et un récepteur qui aligne ses observations, « glonass_biases = \"aligned\" »",
				    "station_patch", "op", "glonass_biases", "value", "aligned"));
	double j;
	if (as_f64(idx(suite, "jitter_s"), &j) && j > 0.2)
		push(out, json_pack("{s:s, s:s, s:{s:f, s:O}, s:s, s:s}", "code", "rate_irregular", "severity", "info",
				    "evidence", "jitter_s", round(j * 1000.0) / 1000.0, "cadence_s", idx(suite, "cadence_s"),
				    "effect", "cadence irrégulière des salves de messages", "rtkbase_action",
				    "vérifier la charge de l'hôte et le débit série"));
	double off, grid;
	if (as_f64(idx(suite, "epoch_off_grid_s"), &off) && as_f64(idx(suite, "epoch_grid_s"), &grid) &&
	    fabs(off) > 0.0005) {
		bool warn = fabs(off) > EPOCH_TOLERANCE_S;
		push(out, json_pack("{s:s, s:s, s:{s:O, s:f, s:f, s:f}, s:s, s:o}", "code", "epoch_off_grid", "severity",
				    warn ? "warning" : "info", "evidence", "fraction_s", idx(suite, "epoch_fraction_s"), "offset_s",
				    off, "grid_s", grid, "tolerated_s", EPOCH_TOLERANCE_S, "effect",
				    warn ? "époques non appariables avec celles des voisines : contrôle RTK et réseau dégradés"
					 : "aucun : époques appariées à la grille la plus proche par le hub",
				    "rtkbase_action",
				    warn ? json_string("régler la datation du récepteur sur la seconde ronde") : json_null()));
	}
	uint64_t phases = 0, half = 0;
	if (!as_u64(idx(suite, "phases"), &phases))
		phases = 0;
	if (!as_u64(idx(suite, "half_cycles"), &half))
		half = 0;
	if (phases >= 100 && (double)half > HALF_CYCLE_SHARE * (double)phases)
		push(out, json_pack("{s:s, s:s, s:{s:f, s:I, s:I}, s:s, s:s}", "code", "half_cycle_frequent", "severity", "info",
				    "evidence", "share", round((double)half / (double)phases * 1000.0) / 1000.0, "phases",
				    (json_int_t)phases, "half_cycles", (json_int_t)half, "effect",
				    "ambiguïtés plus lentes à fixer pour les rovers et le contrôle RTK", "rtkbase_action",
				    "vérifier le micrologiciel du récepteur ou le niveau MSM (MSM7 conseillé)"));
	json_t *sv = signal_variants(suite, others, nothers);
	if (sv)
		push(out, sv);
	sigqc_findings(idx(suite, "sigqc"), out);
}

/* ---- telemetry_findings ---- */

void mh_telemetry_findings(json_t *tel, json_t *out)
{
	if (!tel)
		return;
	json_t *r = idx(tel, "receiver");
	uint64_t lh = 0;
	if (!as_u64(idx(r, "switches_last_hour"), &lh))
		lh = 0;
	if (lh > SWITCHES_PER_HOUR_MAX)
		push(out, json_pack("{s:s, s:s, s:{s:I, s:O, s:O, s:i}, s:s, s:s}", "code", "switches_frequent", "severity",
				    "warning", "evidence", "switches_last_hour", (json_int_t)lh, "switches", idx(r, "switches"),
				    "inputs", idx(r, "inputs"), "max_per_hour", SWITCHES_PER_HOUR_MAX, "effect",
				    "chaque bascule change de récepteur en cours de session : ambiguïtés réinitialisées chez les rovers",
				    "rtkbase_action",
				    "vérifier le récepteur principal (câble, alimentation, port série ou liaison TCP) plutôt que de laisser le secours prendre le relais"));
	json_t *h = idx(r, "health");
	json_t *antv = idx(h, "antenna");
	const char *ant = json_is_string(antv) ? json_string_value(antv) : "";
	size_t antl = json_is_string(antv) ? json_string_length(antv) : 0;
	if (is_str(antv, "short") || is_str(antv, "open") ||
	    (is_str(antv, "no_current") && json_is_true(idx(h, "antenna_seen_ok"))))
		push(out, json_pack("{s:s, s:s, s:{s:s%}, s:s, s:s}", "code", "receiver_antenna_fault", "severity", "warning",
				    "evidence", "antenna", ant, antl, "effect",
				    "le récepteur voit l'antenne en défaut : signaux perdus ou dégradés, base inutilisable pour les rovers",
				    "rtkbase_action",
				    "vérifier le câble d'antenne (écrasé, coupé, connecteur humide), le séparateur et l'antenne"));
	double t;
	if (as_f64(idx(h, "temperature_c"), &t) && t >= 75.0)
		push(out, json_pack("{s:s, s:s, s:{s:f}, s:s, s:s}", "code", "receiver_hot", "severity",
				    t >= 85.0 ? "warning" : "info", "evidence", "temperature_c", t, "effect",
				    "au-delà de 85 °C le récepteur sort de sa plage de fonctionnement", "rtkbase_action",
				    "ombrer ou aérer le boîtier du récepteur"));
	if (json_is_true(idx(h, "cpu_overload")))
		push(out, json_pack("{s:s, s:s, s:{s:O}, s:s, s:s}", "code", "receiver_cpu_overload", "severity", "info",
				    "evidence", "cpu_load_pct", idx(h, "cpu_load_pct"), "effect",
				    "processeur du récepteur surchargé : époques perdues possibles", "rtkbase_action",
				    "alléger la sortie du récepteur (messages, cadence, signaux inutiles)"));
	json_t *cc = idx(r, "crosscheck");
	if (json_is_array(cc)) {
		size_t i;
		json_t *f;
		json_array_foreach(cc, i, f)
		{
			if (!is_str(idx(f, "level"), "warn"))
				continue;
			json_t *k = idx(f, "kind");
			mh_buf code;
			mh_buf_init(&code, 0);
			mh_buf_puts(&code, "crosscheck_");
			if (json_is_string(k))
				mh_buf_put(&code, json_string_value(k), json_string_length(k));
			else
				mh_buf_puts(&code, "crosscheck");
			push(out, mh_buf_failed(&code)
					  ? nullptr
					  : json_pack("{s:s%, s:s, s:{s:O}, s:s, s:s}", "code", code.data, code.len, "severity",
						      "info", "evidence", "message", idx(f, "message"), "effect",
						      "les récepteurs d'un même groupe d'antenne ne voient pas la même chose : l'un d'eux est à vérifier",
						      "rtkbase_action",
						      "comparer les réglages des récepteurs du groupe (bandes, masque, constellations) ; vérifier le répartiteur d'antenne"));
			mh_buf_free(&code);
		}
	}
}

