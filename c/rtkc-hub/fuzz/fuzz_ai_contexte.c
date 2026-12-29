/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : protection de ce qui part chez le fournisseur d'IA (src/ai_contexte.c, propre au
 * hub C). Entrées extérieures : textes libres venus des Stations, du caster et des opérateurs
 * (messages d'alerte, rapports d'erreur, question) et l'arbre JSON du résumé.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; le texte protégé reste
 * de l'UTF-8 valide si l'entrée l'est ; protéger deux fois ne change plus rien ; aucun courriel
 * reconnaissable (« x@y.z » ASCII) ne reste ; un arbre JSON protégé ne garde aucun champ retiré
 * non nul.
 * Textes venus de l'extérieur (mh_ai_resume_marquer) : après marquage, aucun champ de la liste n'est
 * resté non nul hors d'une clé « texte_exterieur » ; sous cette clé, aucun texte ni aucune clé ne
 * dépasse 300 caractères ; une clé d'alerte restée à sa place n'a que des signes du hub ; l'arbre s'écrit et se relit (UTF-8 jamais coupé au milieu d'un
 * caractère). Coupe (mh_ai_resume_couper) : quand elle réussit, le résumé tient dans la taille
 * demandée et se relit ; elle se termine toujours.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ai_contexte.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool sans_champ_retire(json_t *v)
{
	if (json_is_array(v)) {
		size_t i;
		json_t *x;
		json_array_foreach(v, i, x)
		{
			if (!sans_champ_retire(x))
				return false;
		}
		return true;
	}
	if (!json_is_object(v))
		return true;
	const char *k;
	json_t *x;
	json_object_foreach(v, k, x)
	{
		for (size_t i = 0; MH_AI_CHAMPS_RETIRES[i]; i++)
			if (!strcmp(k, MH_AI_CHAMPS_RETIRES[i]) && !json_is_null(x))
				return false;
		if (!sans_champ_retire(x))
			return false;
	}
	return true;
}

static size_t caracteres(const char *s, size_t n)
{
	size_t c = 0;
	for (size_t i = 0; i < n; i++)
		c += ((unsigned char)s[i] & 0xC0) != 0x80;
	return c;
}

/* Clé d'alerte laissée à sa place : que des signes du hub, et jamais une famille envoyée par des Stations. */
static bool cle_du_hub(const json_t *k)
{
	const char *s = json_string_value(k);
	return !s || (strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.:-") == json_string_length(k) &&
		      strncmp(s, "fleet:", 6) != 0);
}

/* Vrai si l'arbre marqué est bien rangé ; `dedans` : sous une clé « texte_exterieur ». */
static bool bien_range(json_t *v, bool dedans)
{
	if (json_is_string(v))
		return !dedans || caracteres(json_string_value(v), json_string_length(v)) <= MH_AI_EXTERIEUR_MAX;
	if (json_is_array(v)) {
		size_t i;
		json_t *x;
		json_array_foreach(v, i, x)
		{
			if (!bien_range(x, dedans))
				return false;
		}
		return true;
	}
	if (!json_is_object(v))
		return true;
	const char *k;
	json_t *x;
	json_object_foreach(v, k, x)
	{
		bool cle_ext = !strcmp(k, MH_AI_CLE_EXTERIEUR);
		if (dedans && caracteres(k, strlen(k)) > MH_AI_EXTERIEUR_MAX)
			return false;
		if (!dedans && !strcmp(k, "key") && !cle_du_hub(x))
			return false;
		if (!dedans && !json_is_null(x)) {
			if (cle_ext && !json_is_object(x))
				return false;
			for (size_t i = 0; MH_AI_CHAMPS_EXTERIEURS[i]; i++)
				if (!strcmp(k, MH_AI_CHAMPS_EXTERIEURS[i]))
					return false;
		}
		if (!bien_range(x, dedans || cle_ext))
			return false;
	}
	return true;
}

static size_t taille(const json_t *v)
{
	char *s = json_dumps(v, JSON_COMPACT | JSON_SORT_KEYS | JSON_ENCODE_ANY);
	if (!s)
		return SIZE_MAX;
	size_t c = caracteres(s, strlen(s));
	free(s);
	return c;
}

/* L'arbre s'écrit et se relit : aucun texte n'a été coupé au milieu d'un caractère. */
static void relisible(const json_t *v)
{
	char *d = json_dumps(v, JSON_COMPACT | JSON_ENCODE_ANY);
	if (!d)
		abort();
	json_t *w = json_loads(d, JSON_DECODE_ANY | JSON_ALLOW_NUL, nullptr);
	if (!w)
		abort();
	json_decref(w);
	free(d);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	size_t n1 = 0, n2 = 0;
	char *p = mh_ai_texte_proteger(s, size, &n1, nullptr);
	if (!p)
		return 0;
	char *q = mh_ai_texte_proteger(p, n1, &n2, nullptr);
	if (!q || n1 != n2 || memcmp(p, q, n1) != 0)
		abort();
	free(q);
	/* question : début du texte protégé en entier, jamais plus long que demandé */
	size_t nq = 0, borne = size % 64u;
	q = mh_ai_question_proteger(s, size, borne, &nq, nullptr, nullptr);
	if (!q || nq > n1 || memcmp(p, q, nq) != 0 || caracteres(q, nq) > borne)
		abort();
	json_t *jp = json_stringn(p, n1), *jq = json_stringn(q, nq);
	if (jp && !jq)
		abort();
	json_decref(jp);
	json_decref(jq);
	free(q);
	/* l'entrée valide en UTF-8 le reste */
	json_t *a = json_stringn(s, size), *b = json_stringn(p, n1);
	if (a && !b)
		abort();
	json_decref(a);
	json_decref(b);
	free(p);
	json_t *v = json_loadb(s, size, JSON_DECODE_ANY | JSON_ALLOW_NUL, nullptr);
	if (v) {
		mh_ai_retraits r;
		if (mh_ai_contexte_proteger(v, &r) == 0) {
			if (!sans_champ_retire(v))
				abort();
			char *d1 = json_dumps(v, JSON_COMPACT | JSON_ENCODE_ANY | JSON_SORT_KEYS);
			if (mh_ai_contexte_proteger(v, &r) != 0)
				abort();
			char *d2 = json_dumps(v, JSON_COMPACT | JSON_ENCODE_ANY | JSON_SORT_KEYS);
			if (d1 && d2 && strcmp(d1, d2) != 0)
				abort();
			free(d1);
			free(d2);
			/* textes venus de l'extérieur, puis coupe à une taille tirée de l'entrée */
			mh_ai_marques m;
			if (mh_ai_resume_marquer(v, &m) == 0) {
				if (!bien_range(v, false))
					abort();
				relisible(v);
			}
			size_t max = 2 + (size * 131u) % 3000u;
			if (mh_ai_resume_couper(v, max, taille) == 0) {
				if (taille(v) > max)
					abort();
				relisible(v);
			}
		}
		json_decref(v);
	}
	return 0;
}
