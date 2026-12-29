/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne : ce qui doit rester vrai de TOUTE cause (src/interne_causes.c), quelles que soient les mesures. Commun
 * aux tirages au hasard (tests/test_interne_causes.c) et au fuzz (fuzz/fuzz_interne_causes.c).
 */
#ifndef INTERNE_CAUSES_INVARIANTS_H
#define INTERNE_CAUSES_INVARIANTS_H

#include <string.h>

#include "interne_causes.h"

/* nullptr si tout est vrai, sinon ce qui ne l'est pas. */
static const char *inv_cause(const mh_interne_cause *c)
{
	bool nommee = c->quoi >= MH_ITN_Q_HUB_REDEMARRE && c->quoi < MH_ITN_CAUSES;
	if ((unsigned)c->quoi >= MH_ITN_CAUSES || (unsigned)c->certitude >= MH_ITN_CERTITUDES)
		return "cause ou certitude hors de la table";
	if (nommee == (c->certitude == MH_ITN_CERT_AUCUNE))
		return "une certitude sans cause, ou une cause sans certitude";
	if (c->n_preuves > MH_ITN_PREUVES_MAX || c->n_manques > MH_ITN_MANQUES_MAX)
		return "trop de preuves";
	if (c->precision != MH_ITN_PREC_AUCUNE && c->quoi != MH_ITN_Q_STATION)
		return "précision d'une autre cause";
	for (size_t i = 0; i < c->n_preuves; i++) {
		if (!strcmp(mh_interne_preuve_str(c->preuves[i].code), "?"))
			return "preuve inconnue";
		for (size_t k = 0; k < i; k++)
			if (c->preuves[k].code == c->preuves[i].code)
				return "preuve dite deux fois";
	}
	for (size_t i = 0; i < c->n_manques; i++)
		if (!strcmp(mh_interne_manque_str(c->manques[i]), "?"))
			return "manque inconnu";
	return nullptr;
}

static bool inv_a_preuve(const mh_interne_cause *c, mh_interne_preuve p)
{
	for (size_t i = 0; i < c->n_preuves; i++)
		if (c->preuves[i].code == p)
			return true;
	return false;
}

/* Une cause cherchée chez la Station, ou un compte rendu à attendre d'elle. */
static bool inv_chez_la_station(const mh_interne_cause *c)
{
	for (size_t i = 0; i < c->n_manques; i++)
		if (c->manques[i] == MH_ITN_M_TELEMETRIE || c->manques[i] == MH_ITN_M_TELEMETRIE_VIEILLE)
			return true;
	return c->quoi == MH_ITN_Q_STATION || c->quoi == MH_ITN_Q_SORTIE || c->quoi == MH_ITN_Q_RECEPTEUR || c->quoi == MH_ITN_Q_LIAISON;
}

/* « Très probable » pour une base muette : jamais sans une mesure de la Station elle-même. */
static const char *inv_causes(const mh_interne_entree *e, const mh_interne_causes *c)
{
	const char *faute = nullptr;
	for (size_t i = 0; i < e->d->n && !faute; i++) {
		const mh_interne_cause *x = &c->dossiers[i];
		const mh_interne_dossier *d = &e->d->v[i];
		faute = inv_cause(x);
		if (!faute && x->quoi == MH_ITN_Q_AUCUNE)
			faute = "un dossier sans réponse";
		if (!faute && x->certitude == MH_ITN_CERT_TRES_PROBABLE && !x->n_preuves && d->famille != MH_ITN_F_SERVEUR &&
		    d->famille != MH_ITN_F_CORRECTIONS)
			faute = "« très probable » sans preuve";
		if (!faute && (d->sorte == MH_ITN_S_CASTER) != (x->quoi == MH_ITN_Q_CASTER && x->certitude == MH_ITN_CERT_TRES_PROBABLE))
			faute = "caster : cause fausse";
		if (!faute && d->sorte == MH_ITN_S_ANNONCE && x->quoi != MH_ITN_Q_INDECIDABLE)
			faute = "une annonce des seules Stations a fait dire une cause";
		for (size_t b = 0; b < e->nb && d->n_bases == 1 && !faute; b++)
			if (e->b[b].relayee && !strcmp(e->b[b].nom, d->bases[0]) && inv_chez_la_station(x))
				faute = "base d'un autre caster : une cause cherchée chez sa Station";
	}
	for (size_t i = 0; i < e->nb && !faute; i++) {
		const mh_interne_cause *v[MH_ITN_CAUSES_BASE], *x = &c->seules[i];
		faute = inv_cause(x);
		size_t n = mh_interne_causes_de_base(e, c, i, v, MH_ITN_CAUSES_BASE);
		if (!faute && n > MH_ITN_CAUSES_BASE)
			faute = "trop de causes pour une base";
		for (size_t k = 0; k < n && !faute; k++)
			if (v[k]->quoi == MH_ITN_Q_AUCUNE)
				faute = "une cause vide est dite";
		if (!faute && e->b[i].relayee && (inv_chez_la_station(x) || x->quoi == MH_ITN_Q_GROUPE))
			faute = "base d'un autre caster : jugée comme une base du hub";
		if (!faute && !e->b[i].relayee && e->m[i].source_ouverte != MH_ITN_OUI &&
		    ((e->b[i].etat == MH_ITN_E_QUARANTAINE && !inv_a_preuve(x, MH_ITN_PR_QUARANTAINE)) ||
		     (e->b[i].etat == MH_ITN_E_ARCHIVEE && !inv_a_preuve(x, MH_ITN_PR_ARCHIVEE))))
			faute = "le hub a retiré la base du caster, et ne le dit pas";
		if (!faute && (x->quoi == MH_ITN_Q_STATION || x->quoi == MH_ITN_Q_SORTIE) && x->certitude == MH_ITN_CERT_TRES_PROBABLE &&
		    !inv_a_preuve(x, MH_ITN_PR_TELEMETRIE_ARRETEE) && !inv_a_preuve(x, MH_ITN_PR_TELEMETRIE_FRAICHE))
			faute = "base muette : « très probable » sans compte rendu de sa Station";
		mh_interne_point t[4];
		mh_interne_constat k = mh_interne_constater(&e->b[i], &e->m[i], &c->faits[i], e->hub, &c->hub, t);
		if (!faute && ((unsigned)k >= MH_ITN_CONSTATS || !strcmp(mh_interne_constat_str(k), "?")))
			faute = "constat hors de la table";
		if (!faute && k == MH_ITN_K_OK && e->m[i].source_ouverte != MH_ITN_OUI)
			faute = "« tout va bien » sans la source";
		json_decref(mh_interne_base_json(e, c, i, i & 1)); /* un nom qui n'est pas de l'UTF-8 : nullptr, sans fuite */
	}
	return faute;
}

#endif
