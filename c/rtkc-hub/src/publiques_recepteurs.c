/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Liste des récepteurs compatibles et son historique. Voir publiques_recepteurs.h.
 */
#include "publiques_recepteurs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const COMPAT[3] = {"compatible", "partial", "none"};
static const char *const COMPAT_FR[3] = {"compatible", "compatible en partie", "non compatible"};
static const char *const COMPAT_EN[3] = {"compatible", "partly compatible", "not compatible"};

int mh_pubr_compat(const char *s)
{
	for (int i = 0; s != nullptr && i < 3; i++)
		if (strcmp(s, COMPAT[i]) == 0)
			return i;
	return -1;
}

static bool blanc(unsigned char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Texte nettoyé (blancs du début et de la fin retirés) dans `out` (au moins max + 1 octets). Faux
 * si le texte est trop long ou contient un caractère de commande (C0, DEL ou C1). */
static bool nettoyer(const char *s, size_t max, char *out)
{
	size_t n = strlen(s), a = 0;
	while (a < n && blanc((unsigned char)s[a]))
		a++;
	while (n > a && blanc((unsigned char)s[n - 1]))
		n--;
	if (n - a > max)
		return false;
	for (size_t i = a; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20 || c == 0x7f)
			return false;
		/* commandes C1 (U+0080 à U+009F) ; le texte est déjà de l'UTF-8 valide (jansson) */
		if (c == 0xc2 && i + 1 < n && (unsigned char)s[i + 1] >= 0x80 && (unsigned char)s[i + 1] <= 0x9f)
			return false;
	}
	memcpy(out, s + a, n - a);
	out[n - a] = 0;
	return true;
}

/* Clé d'un récepteur : marque et modèle, lettres ASCII en minuscules. */
static void cle(const char *marque, const char *modele, char *out, size_t n)
{
	snprintf(out, n, "%s\x1f%s", marque, modele);
	for (char *p = out; *p != 0; p++)
		if (*p >= 'A' && *p <= 'Z')
			*p = (char)(*p - 'A' + 'a');
}

static const char *chaine(const json_t *o, const char *k)
{
	const json_t *x = json_object_get(o, k);
	return json_is_string(x) ? json_string_value(x) : "";
}

/* Un récepteur de la demande, vérifié et nettoyé, ou nul et la raison. */
static json_t *recepteur(const json_t *x, size_t i, char *raison, size_t n)
{
	if (!json_is_object(x)) {
		snprintf(raison, n, "récepteur %zu : objet attendu", i + 1);
		return nullptr;
	}
	const char *k;
	const json_t *v;
	json_object_foreach((json_t *)x, k, v)
	{
		bool connu = !strcmp(k, "brand") || !strcmp(k, "model") || !strcmp(k, "compat") || !strcmp(k, "note_fr") ||
			     !strcmp(k, "note_en");
		bool note = !strcmp(k, "note_fr") || !strcmp(k, "note_en");
		if (!connu || !(json_is_string(v) || (note && json_is_null(v)))) {
			snprintf(raison, n, "récepteur %zu : champ « %.40s » inconnu ou mal écrit", i + 1, k);
			return nullptr;
		}
	}
	char marque[MH_PUBR_NOM_MAX + 1], modele[MH_PUBR_NOM_MAX + 1], nfr[MH_PUBR_NOTE_MAX + 1], nen[MH_PUBR_NOTE_MAX + 1];
	if (!nettoyer(chaine(x, "brand"), MH_PUBR_NOM_MAX, marque) || marque[0] == 0 ||
	    !nettoyer(chaine(x, "model"), MH_PUBR_NOM_MAX, modele) || modele[0] == 0) {
		snprintf(raison, n, "récepteur %zu : marque et modèle attendus (%d octets au plus, sans caractère de commande)",
			 i + 1, MH_PUBR_NOM_MAX);
		return nullptr;
	}
	int c = mh_pubr_compat(chaine(x, "compat"));
	if (c < 0) {
		snprintf(raison, n, "récepteur %zu : compatibilité « compatible », « partial » ou « none » attendue", i + 1);
		return nullptr;
	}
	if (!nettoyer(chaine(x, "note_fr"), MH_PUBR_NOTE_MAX, nfr) || !nettoyer(chaine(x, "note_en"), MH_PUBR_NOTE_MAX, nen)) {
		snprintf(raison, n, "récepteur %zu : remarque de %d octets au plus, sans caractère de commande", i + 1,
			 MH_PUBR_NOTE_MAX);
		return nullptr;
	}
	json_t *o = json_pack("{s:s, s:s, s:s}", "brand", marque, "model", modele, "compat", COMPAT[c]);
	if (o != nullptr && nfr[0] != 0 && json_object_set_new(o, "note_fr", json_string(nfr)) != 0) {
		json_decref(o);
		return nullptr;
	}
	if (o != nullptr && nen[0] != 0 && json_object_set_new(o, "note_en", json_string(nen)) != 0) {
		json_decref(o);
		return nullptr;
	}
	if (o == nullptr)
		snprintf(raison, n, "mémoire");
	return o;
}

static const json_t *trouver(const json_t *liste, const char *k)
{
	size_t i;
	const json_t *x;
	char c[2 * MH_PUBR_NOM_MAX + 8];
	json_array_foreach((json_t *)liste, i, x)
	{
		cle(chaine(x, "brand"), chaine(x, "model"), c, sizeof c);
		if (strcmp(c, k) == 0)
			return x;
	}
	return nullptr;
}

static bool noter(json_t *nouveaux, int64_t quand, const char *fr, const char *en)
{
	json_t *h = json_pack("{s:I, s:s, s:s}", "at", (json_int_t)quand, "text_fr", fr, "text_en", en);
	return h != nullptr && json_array_append_new(nouveaux, h) == 0;
}

/* Forme écrite par noter() : une ligne gardée qui ne l'a pas (modifiée hors du hub) n'est pas reprise. */
static bool ligne_ok(const json_t *h)
{
	return json_object_size(h) == 3 && json_is_integer(json_object_get(h, "at")) &&
	       json_is_string(json_object_get(h, "text_fr")) && json_is_string(json_object_get(h, "text_en"));
}

int mh_pubr_appliquer(const json_t *avant, const json_t *demande, int64_t maintenant, json_t **apres,
		      mh_pubr_bilan *bilan, char *raison, size_t n)
{
	*apres = nullptr;
	*bilan = (mh_pubr_bilan){0};
	const json_t *liste = json_object_get(demande, "receivers");
	if (!json_is_object(demande) || json_object_size(demande) != 1 || !json_is_array(liste)) {
		snprintf(raison, n, "objet {\"receivers\": [...]} attendu");
		return -1;
	}
	if (json_array_size(liste) > MH_PUBR_MAX) {
		snprintf(raison, n, "%d récepteurs au plus", MH_PUBR_MAX);
		return -1;
	}
	const json_t *vieille = json_object_get(avant, "receivers"), *vhist = json_object_get(avant, "history");
	if (!json_is_array(vieille))
		vieille = nullptr;
	json_t *neuve = json_array(), *nouveaux = json_array();
	int rc = -1;
	if (neuve == nullptr || nouveaux == nullptr) {
		snprintf(raison, n, "mémoire");
		goto fin;
	}
	size_t i;
	const json_t *x;
	char k[2 * MH_PUBR_NOM_MAX + 8], fr[512], en[512];
	json_array_foreach((json_t *)liste, i, x)
	{
		json_t *r = recepteur(x, i, raison, n);
		if (r == nullptr)
			goto fin;
		cle(chaine(r, "brand"), chaine(r, "model"), k, sizeof k);
		if (trouver(neuve, k) != nullptr) {
			snprintf(raison, n, "récepteur %zu : « %s %s » est déjà dans la liste", i + 1, chaine(r, "brand"),
				 chaine(r, "model"));
			json_decref(r);
			goto fin;
		}
		if (json_array_append_new(neuve, r) != 0) {
			snprintf(raison, n, "mémoire");
			goto fin;
		}
	}
	bool premiere = (vieille == nullptr || json_array_size(vieille) == 0) && json_array_size(neuve) > 0;
	if (premiere) {
		bilan->ajoutes = json_array_size(neuve);
		if (!noter(nouveaux, maintenant, "Première publication de la liste.", "List first published."))
			goto memoire;
	} else {
		json_array_foreach(neuve, i, x)
		{
			const char *ma = chaine(x, "brand"), *mo = chaine(x, "model");
			cle(ma, mo, k, sizeof k);
			const json_t *v = vieille != nullptr ? trouver(vieille, k) : nullptr;
			int c = mh_pubr_compat(chaine(x, "compat")), cv = v != nullptr ? mh_pubr_compat(chaine(v, "compat")) : -1;
			if (v == nullptr) {
				bilan->ajoutes++;
				snprintf(fr, sizeof fr, "%s %s ajouté.", ma, mo);
				snprintf(en, sizeof en, "%s %s added.", ma, mo);
			} else if (cv != c && c >= 0) {
				bilan->changes++;
				snprintf(fr, sizeof fr, "%s %s : passe de « %s » à « %s ».", ma, mo, cv >= 0 ? COMPAT_FR[cv] : "?",
					 COMPAT_FR[c]);
				snprintf(en, sizeof en, "%s %s: moved from “%s” to “%s”.", ma, mo, cv >= 0 ? COMPAT_EN[cv] : "?",
					 COMPAT_EN[c]);
			} else if (strcmp(chaine(v, "note_fr"), chaine(x, "note_fr")) != 0 ||
				   strcmp(chaine(v, "note_en"), chaine(x, "note_en")) != 0) {
				bilan->changes++;
				snprintf(fr, sizeof fr, "%s %s : remarque changée.", ma, mo);
				snprintf(en, sizeof en, "%s %s: note changed.", ma, mo);
			} else {
				continue;
			}
			if (!noter(nouveaux, maintenant, fr, en))
				goto memoire;
		}
		json_array_foreach((json_t *)(vieille != nullptr ? vieille : neuve), i, x)
		{
			if (vieille == nullptr)
				break;
			const char *ma = chaine(x, "brand"), *mo = chaine(x, "model");
			cle(ma, mo, k, sizeof k);
			if (trouver(neuve, k) != nullptr)
				continue;
			bilan->retires++;
			snprintf(fr, sizeof fr, "%s %s retiré.", ma, mo);
			snprintf(en, sizeof en, "%s %s removed.", ma, mo);
			if (!noter(nouveaux, maintenant, fr, en))
				goto memoire;
		}
	}
	/* Historique : les changements de cette fois, puis l'ancien, MH_PUBR_HISTO_MAX lignes au plus. */
	if (json_is_array(vhist)) {
		json_array_foreach((json_t *)vhist, i, x)
		{
			if (json_array_size(nouveaux) >= MH_PUBR_HISTO_MAX)
				break;
			if (ligne_ok(x) && json_array_append((json_t *)nouveaux, (json_t *)x) != 0)
				goto memoire;
		}
	}
	while (json_array_size(nouveaux) > MH_PUBR_HISTO_MAX)
		json_array_remove(nouveaux, json_array_size(nouveaux) - 1);
	*apres = json_pack("{s:O, s:O}", "receivers", neuve, "history", nouveaux);
	if (*apres == nullptr)
		goto memoire;
	rc = 0;
	goto fin;
memoire:
	snprintf(raison, n, "mémoire");
fin:
	json_decref(neuve);
	json_decref(nouveaux);
	if (rc != 0)
		*bilan = (mh_pubr_bilan){0};
	return rc;
}
