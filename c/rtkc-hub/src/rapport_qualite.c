/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rapport de qualité journalier d'une base : règles et écriture (voir rapport_qualite.h). Propre au
 * hub C ; fonctions pures.
 */
#include <math.h>
#include <string.h>

#include "rapport_qualite.h"

#include "gnss_engine/ge_sigqc.h"

static const char *const CRITERES[MH_RQ_N] = {"stream",	     "latency", "crc", "score", "announced_position", "signal",
					      "computed_position"};

const char *mh_rq_critere_nom(mh_rq_critere c)
{
	return CRITERES[c];
}

const char *mh_rq_etat_nom(mh_rq_etat e)
{
	switch (e) {
	case MH_RQ_REUSSI:
		return "passed";
	case MH_RQ_ECHOUE:
		return "failed";
	case MH_RQ_SANS_OBJET:
		return "not_checked";
	case MH_RQ_INCONNU:
		break;
	}
	return "unknown";
}

void mh_rq_jour_vide(mh_rq_jour *j)
{
	memset(j, 0, sizeof *j);
	for (int i = 0; i < MH_RQ_MINUTES; i++)
		j->m[i].latence_ms = j->m[i].crc = j->m[i].score = j->m[i].ecart_m = NAN;
	for (int h = 0; h < MH_RQ_HEURES; h++) {
		j->s[h].multitrajet_m = NAN;
		j->p[h].horizontal_m = j->p[h].vertical_m = j->p[h].part = NAN;
	}
}

static void resultat_vide(mh_rq_resultat *c, double seuil)
{
	*c = (mh_rq_resultat){.etat = MH_RQ_INCONNU, .seuil = seuil, .suite_a = -1, .pire = NAN, .pire_a = -1};
}

static void conclure(mh_rq_resultat *c, mh_rq_etat e, const char *raison)
{
	c->etat = e;
	c->raison = raison;
}

/* Part mesurée trop faible (ou rien à mesurer) : vrai, et le critère est « ne peut pas juger ». */
static bool pas_assez(mh_rq_resultat *c)
{
	if (c->mesurees <= 0)
		conclure(c, MH_RQ_INCONNU, "not_measured");
	else if ((double)c->mesurees < MH_RQ_COUVERTURE * (double)c->attendues)
		conclure(c, MH_RQ_INCONNU, "partly_measured");
	else
		return false;
	return true;
}

/* Minutes : bonne, mauvaise, ou non mesurée. Seule une minute BONNE coupe une suite de minutes
 * mauvaises : un trou de mesure entre deux mauvaises minutes ne les sépare pas. `doute` : minutes
 * mauvaises OU non mesurées ; une minute non mesurée a pu être mauvaise. */
typedef struct {
	int32_t suite, debut;
	int32_t doute, doute_suite, doute_max;
} suite;

static void douteuse(suite *s)
{
	s->doute++;
	if (++s->doute_suite > s->doute_max)
		s->doute_max = s->doute_suite;
}

static void minute(mh_rq_resultat *c, suite *s, int32_t i, bool mauvaise)
{
	if (!mauvaise) {
		s->suite = s->doute_suite = 0;
		return;
	}
	douteuse(s);
	if (s->suite++ == 0)
		s->debut = i;
	c->mauvaises++;
	if (s->suite > c->suite) {
		c->suite = s->suite;
		c->suite_a = s->debut;
	}
}

static bool trop(int32_t de_suite, int32_t total)
{
	return de_suite >= MH_RQ_SUITE_MIN || total >= MH_RQ_TOTAL_MIN;
}

/* « Réussi » seulement si le critère le serait encore avec toutes les minutes non mesurées mauvaises. */
static void conclure_minutes(mh_rq_resultat *c, const suite *s)
{
	if (trop(c->suite, c->mauvaises))
		conclure(c, MH_RQ_ECHOUE, "beyond_threshold");
	else if (pas_assez(c))
		return;
	else if (trop(s->doute_max, s->doute))
		conclure(c, MH_RQ_INCONNU, "measurement_gaps");
	else
		conclure(c, MH_RQ_REUSSI, nullptr);
}

static void juger_flux(const mh_rq_jour *j, mh_rq_resultat *c)
{
	resultat_vide(c, NAN);
	c->attendues = MH_RQ_MINUTES;
	suite s = {0};
	for (int32_t i = 0; i < MH_RQ_MINUTES; i++) {
		const mh_rq_minute *m = &j->m[i];
		if (m->muet_s > 0 || (m->hors_ligne && m->couvert_s < MH_RQ_COUVERTE_S)) {
			if (m->hors_cause) {
				douteuse(&s); /* non mesurée */
				continue;
			}
			c->mesurees++;
			minute(c, &s, i, true);
		} else if (m->couvert_s >= MH_RQ_COUVERTE_S) {
			c->mesurees++;
			minute(c, &s, i, false);
		} else {
			douteuse(&s);
		}
	}
	conclure_minutes(c, &s);
}

/* Critères lus dans les fenêtres reçues ; `sous` : mauvais sous le seuil (score), sinon au-dessus. */
static void juger_minutes(const mh_rq_jour *j, mh_rq_resultat *c, size_t champ, double seuil, bool sous)
{
	resultat_vide(c, seuil);
	suite s = {0};
	for (int32_t i = 0; i < MH_RQ_MINUTES; i++) {
		const mh_rq_minute *m = &j->m[i];
		/* Une minute sans trame valide peut avoir reçu des candidats tous rejetés. */
		if (m->couvert_s <= m->muet_s && !(champ == offsetof(mh_rq_minute, crc) && isfinite(m->crc)))
			continue;
		c->attendues++;
		double v;
		memcpy(&v, (const char *)m + champ, sizeof v);
		if (!isfinite(v)) {
			douteuse(&s);
			continue;
		}
		c->mesurees++;
		if (c->pire_a < 0 || (sous ? v < c->pire : v > c->pire)) {
			c->pire = v;
			c->pire_a = i;
		}
		minute(c, &s, i, sous ? v < seuil : v > seuil);
	}
	conclure_minutes(c, &s);
}

/* Heure mauvaise d'un critère horaire. */
static void heure(mh_rq_resultat *c, int32_t h, bool mauvaise, int32_t *courante)
{
	if (!mauvaise) {
		*courante = 0;
		return;
	}
	c->mauvaises++;
	if (++*courante > c->suite) {
		c->suite = *courante;
		c->suite_a = h - *courante + 1;
	}
}

static void pire(double v, int32_t h, bool bas, double *w, int32_t *a)
{
	if (isfinite(v) && (*a < 0 || (bas ? v < *w : v > *w))) {
		*w = v;
		*a = h;
	}
}

/* Mêmes seuils que « conforme IGS » de la page Signal (ge_sigqc.h), appliqués à chaque heure. */
static void juger_signal(const mh_rq_jour *j, mh_rq_rapport *r)
{
	mh_rq_resultat *c = &r->c[MH_RQ_SIGNAL];
	resultat_vide(c, NAN);
	r->multitrajet_m = r->sauts_1000 = r->completude = NAN;
	r->multitrajet_a = r->sauts_a = r->completude_a = -1;
	for (int32_t i = 0; i < MH_RQ_MINUTES; i++)
		c->attendues += j->m[i].couvert_s > j->m[i].muet_s;
	double minutes = 0;
	int32_t courante = 0;
	for (int32_t h = 0; h < MH_RQ_HEURES; h++) {
		const mh_rq_signal *s = &j->s[h];
		if (!(s->minutes > 0) || !(s->phases > 0) || !(s->attendues > 0) || !isfinite(s->multitrajet_m)) {
			courante = 0;
			continue;
		}
		double sauts = s->sauts * 1000.0 / s->phases, compl = s->observees / s->attendues;
		bool mauvaise = !(s->multitrajet_m < GE_MP_MAX_M) || !(sauts < GE_SLIPS_PER_1000_MAX) ||
				!(compl > GE_COMPLETENESS_MIN);
		pire(s->multitrajet_m, h, false, &r->multitrajet_m, &r->multitrajet_a);
		pire(sauts, h, false, &r->sauts_1000, &r->sauts_a);
		pire(compl, h, true, &r->completude, &r->completude_a);
		if (s->minutes < (double)MH_RQ_SIGNAL_MIN) {
			c->indecises += mauvaise; /* trop peu de minutes pour conclure, mais on ne le cache pas */
			courante = 0;
			continue;
		}
		minutes += s->minutes;
		heure(c, h, mauvaise, &courante);
	}
	c->mesurees = (int32_t)floor(minutes);
	if (c->mesurees > c->attendues)
		c->mesurees = c->attendues;
	if (c->mauvaises > 0)
		conclure(c, MH_RQ_ECHOUE, "beyond_threshold");
	else if (!pas_assez(c))
		conclure(c, c->indecises ? MH_RQ_INCONNU : MH_RQ_REUSSI, c->indecises ? "undecided" : nullptr);
}

/* Règle « antenne déplacée » de la surveillance (mh_diagnose), appliquée à chaque heure : 3 solutions,
 * médiane au-delà du seuil ET 80 % des solutions au-delà. L'une sans l'autre : on ne conclut pas. */
static void juger_calculee(const mh_rq_jour *j, double seuil, mh_rq_resultat *c)
{
	resultat_vide(c, seuil);
	if (!j->reference || !j->ppp_actif) {
		conclure(c, MH_RQ_SANS_OBJET, j->reference ? "ppp_off" : "no_reference");
		return;
	}
	c->attendues = MH_RQ_HEURES;
	int32_t courante = 0;
	for (int32_t h = 0; h < MH_RQ_HEURES; h++) {
		const mh_rq_ppp *p = &j->p[h];
		if (p->n < MH_RQ_SOLUTIONS_MIN || !isfinite(p->horizontal_m) || !isfinite(p->vertical_m) || !isfinite(p->part)) {
			courante = 0;
			continue;
		}
		c->mesurees++;
		double e = fmax(p->horizontal_m, fabs(p->vertical_m));
		pire(e, h, false, &c->pire, &c->pire_a);
		bool mediane = e > seuil, part = p->part >= MH_RQ_PART_MIN;
		c->indecises += mediane != part;
		heure(c, h, mediane && part, &courante);
	}
	if (c->mauvaises > 0)
		conclure(c, MH_RQ_ECHOUE, "beyond_threshold");
	else if (!pas_assez(c))
		conclure(c, c->indecises ? MH_RQ_INCONNU : MH_RQ_REUSSI, c->indecises ? "undecided" : nullptr);
}

void mh_rq_juger(const mh_rq_jour *j, const mh_rq_seuils *s, mh_rq_rapport *r)
{
	juger_flux(j, &r->c[MH_RQ_FLUX]);
	juger_minutes(j, &r->c[MH_RQ_LATENCE], offsetof(mh_rq_minute, latence_ms), s->latence_ms, false);
	juger_minutes(j, &r->c[MH_RQ_CRC], offsetof(mh_rq_minute, crc), MH_RQ_CRC_MAX, false);
	juger_minutes(j, &r->c[MH_RQ_SCORE], offsetof(mh_rq_minute, score), MH_RQ_SCORE_MIN, true);
	juger_minutes(j, &r->c[MH_RQ_ANNONCEE], offsetof(mh_rq_minute, ecart_m), s->annoncee_m, false);
	juger_signal(j, r);
	juger_calculee(j, s->deplacement_m, &r->c[MH_RQ_CALCULEE]);
	/* Résumé horaire déjà passé : les minutes n'existent plus, il ne reste que des moyennes d'heures.
	 * On ne juge pas dessus. */
	if (j->resume)
		for (int k = MH_RQ_FLUX; k <= MH_RQ_SIGNAL; k++) {
			resultat_vide(&r->c[k], r->c[k].seuil);
			conclure(&r->c[k], MH_RQ_INCONNU, "summarised");
		}
	if (!j->reference) {
		resultat_vide(&r->c[MH_RQ_ANNONCEE], s->annoncee_m);
		conclure(&r->c[MH_RQ_ANNONCEE], MH_RQ_SANS_OBJET, "no_reference");
	}
	r->verdict = MH_RQ_REUSSI;
	for (int k = 0; k < MH_RQ_N; k++) {
		if (r->c[k].etat == MH_RQ_ECHOUE)
			r->verdict = MH_RQ_ECHOUE;
		else if (r->c[k].etat == MH_RQ_INCONNU && r->verdict == MH_RQ_REUSSI)
			r->verdict = MH_RQ_INCONNU;
	}
}

static json_t *reel(double v)
{
	return isfinite(v) ? json_real(round(v * 10000.0) / 10000.0) : json_null();
}

static json_t *rang(int32_t v)
{
	return v >= 0 ? json_integer(v) : json_null();
}

json_t *mh_rq_json(const mh_rq_rapport *r)
{
	json_t *a = json_array();
	for (int k = 0; a && k < MH_RQ_N; k++) {
		const mh_rq_resultat *c = &r->c[k];
		/* Unité des durées et des heures du critère. */
		bool horaire = k == MH_RQ_CALCULEE || k == MH_RQ_SIGNAL;
		json_t *o = json_pack("{s:s, s:s, s:s?, s:s, s:o, s:i, s:i, s:o, s:o, s:o, s:s, s:i, s:i, s:i}", "id", CRITERES[k],
				      "result", mh_rq_etat_nom(c->etat), "reason", c->raison, "unit", horaire ? "hour" : "minute",
				      "threshold", reel(c->seuil), "bad", (int)c->mauvaises, "longest", (int)c->suite,
				      "longest_at", rang(c->suite_a), "worst", reel(c->pire), "worst_at", rang(c->pire_a),
				      "measured_unit", k == MH_RQ_CALCULEE ? "hour" : "minute", "measured", (int)c->mesurees,
				      "expected", (int)c->attendues, "undecided", (int)c->indecises);
		if (o && k == MH_RQ_SIGNAL && c->attendues > 0 && r->multitrajet_a >= 0) {
			json_t *d = json_pack("{s:{s:o, s:o, s:f}, s:{s:o, s:o, s:f}, s:{s:o, s:o, s:f}}", "multipath_m", "worst",
					      reel(r->multitrajet_m), "worst_at", rang(r->multitrajet_a), "threshold", GE_MP_MAX_M,
					      "slips_per_1000", "worst", reel(r->sauts_1000), "worst_at", rang(r->sauts_a),
					      "threshold", GE_SLIPS_PER_1000_MAX, "completeness", "worst", reel(r->completude),
					      "worst_at", rang(r->completude_a), "threshold", GE_COMPLETENESS_MIN);
			if (!d || json_object_set_new(o, "details", d) != 0) {
				json_decref(o);
				o = nullptr;
			}
		}
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	return a ? json_pack("{s:i, s:s, s:o}", "version", (int)MH_RQ_VERSION, "verdict", mh_rq_etat_nom(r->verdict), "criteria",
			     a)
		 : nullptr;
}

bool mh_rq_date_valide(const char *s, size_t n)
{
	if (!s || n != 10 || s[4] != '-' || s[7] != '-')
		return false;
	int v[3] = {0};
	for (int i = 0, k = 0; i < 10; i++) {
		if (i == 4 || i == 7) {
			k++;
			continue;
		}
		if (s[i] < '0' || s[i] > '9')
			return false;
		v[k] = v[k] * 10 + (s[i] - '0');
	}
	static const int J[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (v[0] < 2000 || v[1] < 1 || v[1] > 12 || v[2] < 1)
		return false;
	bool bissextile = (v[0] % 4 == 0 && v[0] % 100 != 0) || v[0] % 400 == 0;
	return v[2] <= J[v[1] - 1] + (v[1] == 2 && bissextile);
}

bool mh_rq_reglage_lire(const char *txt, size_t n, mh_rq_reglage *r)
{
	*r = (mh_rq_reglage){0};
	json_t *j = txt ? json_loadb(txt, n, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
	const json_t *e = json_object_get(j, "enabled"), *d = json_object_get(j, "since");
	bool ok = json_is_boolean(e) && json_is_string(d) && json_object_size(j) == 2 &&
		  mh_rq_date_valide(json_string_value(d), json_string_length(d));
	if (ok) {
		r->enabled = json_is_true(e);
		memcpy(r->depuis, json_string_value(d), 10);
	}
	json_decref(j);
	return ok;
}
