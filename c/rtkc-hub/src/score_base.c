/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Score de qualité d'une base muette (score_base.h) : règle et annotation, sans base ni réseau. */
#include <string.h>

#include "score_base.h"

mh_score_etat mh_score_regle(const mh_score_entree *e)
{
	if (!e->a_score)
		return MH_SCORE_SANS;
	if (!e->vu || e->silence_s >= MH_SCORE_MUETTE_S)
		return MH_SCORE_MUETTE;
	if (!e->qc || e->qc_age_s >= MH_SCORE_MUETTE_S)
		return MH_SCORE_ANCIEN;
	return MH_SCORE_ACTUEL;
}

const char *mh_score_etat_nom(mh_score_etat e)
{
	switch (e) {
	case MH_SCORE_ACTUEL:
		return "actuel";
	case MH_SCORE_MUETTE:
		return "muette";
	case MH_SCORE_ANCIEN:
		return "ancien";
	case MH_SCORE_SANS:
		break;
	}
	return "sans_score";
}

/* Âge lu dans le relevé : entier (négatif ramené à 0), sinon absent. */
static bool age(const json_t *info, const char *cle, int64_t *out)
{
	const json_t *v = json_object_get(info, cle);
	if (!json_is_integer(v))
		return false;
	json_int_t x = json_integer_value(v);
	*out = x < 0 ? 0 : (int64_t)x;
	return true;
}

/* Copie d'une date (null si absente ou d'un autre type que texte). */
static json_t *texte_ou_null(const json_t *v)
{
	return json_is_string(v) ? json_deep_copy(v) : json_null();
}

/* json_object_set_new qui compte l'échec (valeur nulle comprise : mémoire). */
static int poser(json_t *o, const char *cle, json_t *v)
{
	return v && json_object_set_new(o, cle, v) == 0 ? 0 : -1;
}

int mh_score_annoter(json_t *o, const char *cle, const json_t *releve)
{
	if (!json_is_object(o))
		return 0;
	const char *mp = json_string_value(json_object_get(o, "mountpoint"));
	const json_t *info = mp ? json_object_get(releve, mp) : nullptr;
	if (!json_is_object(info))
		return 0;
	mh_score_entree e = {0};
	e.vu = age(info, "silence_s", &e.silence_s);
	e.qc = age(info, "qc_age_s", &e.qc_age_s);
	return mh_score_annoter_ages(o, cle, e, json_object_get(info, "vu"), json_object_get(info, "qc"));
}

int mh_score_annoter_ages(json_t *o, const char *cle, mh_score_entree e, const json_t *vu, const json_t *qc)
{
	if (!json_is_object(o))
		return 0;
	json_t *score = json_object_get(o, cle);
	e.a_score = score && !json_is_null(score);
	if (e.silence_s < 0)
		e.silence_s = 0;
	if (e.qc_age_s < 0)
		e.qc_age_s = 0;
	mh_score_etat etat = mh_score_regle(&e);
	if (poser(o, "score_etat", json_string(mh_score_etat_nom(etat))) != 0)
		return -1;
	if (etat != MH_SCORE_MUETTE && etat != MH_SCORE_ANCIEN)
		return 0;
	/* Dernier score connu, à part ; le score rendu n'est plus un nombre. */
	if (poser(o, "dernier_score", json_deep_copy(score)) != 0 || poser(o, "dernier_score_at", texte_ou_null(qc)) != 0 ||
	    poser(o, cle, json_null()) != 0)
		return -1;
	if (etat == MH_SCORE_MUETTE &&
	    (poser(o, "silence_s", e.vu ? json_integer((json_int_t)e.silence_s) : json_null()) != 0 ||
	     poser(o, "derniere_donnee", texte_ou_null(vu)) != 0))
		return -1;
	return 0;
}

int mh_score_annoter_tableau(json_t *a, const char *cle, const json_t *releve)
{
	size_t i;
	json_t *o;
	json_array_foreach(a, i, o)
	{
		if (mh_score_annoter(o, cle, releve) != 0)
			return -1;
	}
	return 0;
}

int mh_score_annoter_carte(json_t *fc, const json_t *releve)
{
	size_t i;
	json_t *f;
	json_array_foreach(json_object_get(fc, "features"), i, f)
	{
		json_t *p = json_object_get(f, "properties");
		const char *k = json_string_value(json_object_get(p, "kind"));
		if (k && strcmp(k, "base") == 0 && mh_score_annoter(p, "score", releve) != 0)
			return -1;
	}
	return 0;
}
