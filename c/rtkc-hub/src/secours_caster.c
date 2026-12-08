/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture stricte du fichier d'état de `caster-bascule` (voir secours_caster.h). Liste fermée des
 * clés, dans l'ordre où le décideur les écrit (docs/bascule.md § 4 du dépôt du caster) :
 *
 *   version 1 ; etat surveillance|basculee|suspendu ; mode observation|automatique ;
 *   bascule_1, bascule_2, heure : secondes depuis 1970, 0 à 2^40 ; decision rien|
 *   panne_minoritaire|quorum_injoignable|secours_en_echec|basculer ; quorum, voix_panne,
 *   voix_secours, voix_retour : 0 à 5 ; retour_permis, dns_actif : booléens ; dns_nom, dns_lu,
 *   dns_resultat, alerte : chaînes bornées ; observateurs : 0 à 5 objets {nom, joint, avance,
 *   panne, principal_ok, secours ok|ko|absent, tour, reussies : 0 à 10^9}.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "secours_caster.h"

#define HEURE_MAX ((json_int_t)1 << 40)
#define COMPTEUR_MAX ((json_int_t)1000000000)

static int refus(char *err, size_t errn, const char *raison, const char *cle)
{
	if (errn > 0)
		snprintf(err, errn, "%s%s%s", raison, cle ? " : " : "", cle ? cle : "");
	return -1;
}

static bool dans(const char *v, const char *const *liste)
{
	for (size_t i = 0; liste[i]; i++)
		if (!strcmp(v, liste[i]))
			return true;
	return false;
}

/* Chaîne de 0 à max octets, sans caractère de contrôle (jansson garantit déjà l'UTF-8 et
 * l'absence d'octet nul avec JSON_ALLOW_NUL absent). */
static bool chaine_sure(const json_t *j, size_t max)
{
	if (!json_is_string(j))
		return false;
	size_t n = json_string_length(j);
	const unsigned char *s = (const unsigned char *)json_string_value(j);
	if (n > max)
		return false;
	for (size_t i = 0; i < n; i++)
		if (s[i] < 0x20 || s[i] == 0x7f)
			return false;
	return true;
}

static bool chaine_classe(const json_t *j, size_t min, size_t max, const char *permis)
{
	if (!json_is_string(j))
		return false;
	size_t n = json_string_length(j);
	const char *s = json_string_value(j);
	if (n < min || n > max)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!strchr(permis, s[i]) || s[i] == '\0')
			return false;
	return true;
}

static bool entier(const json_t *j, json_int_t min, json_int_t max)
{
	return json_is_integer(j) && json_integer_value(j) >= min && json_integer_value(j) <= max;
}

static const char *const ETATS[] = {"surveillance", "basculee", "suspendu", nullptr};
static const char *const MODES[] = {"observation", "automatique", nullptr};
static const char *const DECISIONS[] = {"rien", "panne_minoritaire", "quorum_injoignable", "secours_en_echec",
					"basculer", nullptr};
static const char *const SECOURS[] = {"ok", "ko", "absent", nullptr};

#define MINUSCULES "abcdefghijklmnopqrstuvwxyz"
#define CHIFFRES "0123456789"
#define NOM_OBS MINUSCULES CHIFFRES "-_"
#define NOM_DNS MINUSCULES "ABCDEFGHIJKLMNOPQRSTUVWXYZ" CHIFFRES "-_."
#define ADRESSE CHIFFRES "abcdefABCDEF.:"

static json_t *observateur(const json_t *o, char *err, size_t errn)
{
	static const char *const CLES[] = {"nom",	   "joint",   "avance", "panne",
					   "principal_ok", "secours", "tour",   "reussies"};
	if (!json_is_object(o) || json_object_size(o) != sizeof CLES / sizeof CLES[0]) {
		refus(err, errn, "observateur mal formé", nullptr);
		return nullptr;
	}
	for (size_t i = 0; i < sizeof CLES / sizeof CLES[0]; i++)
		if (!json_object_get(o, CLES[i])) {
			refus(err, errn, "observateur : clé manquante", CLES[i]);
			return nullptr;
		}
	const json_t *nom = json_object_get(o, "nom"), *sec = json_object_get(o, "secours");
	if (!chaine_classe(nom, 1, MH_SC_NOM_MAX, NOM_OBS)) {
		refus(err, errn, "observateur : valeur refusée", "nom");
		return nullptr;
	}
	for (size_t i = 1; i <= 4; i++)
		if (!json_is_boolean(json_object_get(o, CLES[i]))) {
			refus(err, errn, "observateur : valeur refusée", CLES[i]);
			return nullptr;
		}
	if (!json_is_string(sec) || !dans(json_string_value(sec), SECOURS)) {
		refus(err, errn, "observateur : valeur refusée", "secours");
		return nullptr;
	}
	for (size_t i = 6; i <= 7; i++)
		if (!entier(json_object_get(o, CLES[i]), 0, COMPTEUR_MAX)) {
			refus(err, errn, "observateur : valeur refusée", CLES[i]);
			return nullptr;
		}
	json_t *r = json_pack("{s:s, s:b, s:b, s:b, s:b, s:s, s:I, s:I}", "nom", json_string_value(nom), "joint",
			      json_is_true(json_object_get(o, "joint")), "avance",
			      json_is_true(json_object_get(o, "avance")), "panne", json_is_true(json_object_get(o, "panne")),
			      "principal_ok", json_is_true(json_object_get(o, "principal_ok")), "secours",
			      json_string_value(sec), "tour", json_integer_value(json_object_get(o, "tour")), "reussies",
			      json_integer_value(json_object_get(o, "reussies")));
	if (!r)
		refus(err, errn, "mémoire", nullptr);
	return r;
}

int mh_sc_analyser(const char *texte, size_t n, json_t **out, char *err, size_t errn)
{
	static const char *const CLES[] = {"version",	  "etat",	   "mode",	  "bascule_1",	 "bascule_2",
					   "heure",	  "decision",	   "quorum",	  "voix_panne",	 "voix_secours",
					   "voix_retour", "retour_permis", "dns_actif",	  "dns_nom",	 "dns_lu",
					   "dns_resultat", "alerte",	   "observateurs"};
	*out = nullptr;
	if (n == 0 || n > MH_SC_FICHIER_MAX)
		return refus(err, errn, "taille refusée", nullptr);
	json_error_t je;
	json_t *d = json_loadb(texte, n, JSON_REJECT_DUPLICATES, &je);
	if (!d)
		return refus(err, errn, "JSON illisible", nullptr);
	int rc = -1;
	json_t *obs = nullptr, *r = nullptr;
	if (!json_is_object(d) || json_object_size(d) != sizeof CLES / sizeof CLES[0]) {
		refus(err, errn, "objet attendu, avec les seules clés connues", nullptr);
		goto fin;
	}
	for (size_t i = 0; i < sizeof CLES / sizeof CLES[0]; i++)
		if (!json_object_get(d, CLES[i])) {
			refus(err, errn, "clé manquante", CLES[i]);
			goto fin;
		}
#define G(k) json_object_get(d, k)
	const char *mauvaise = nullptr;
	if (!entier(G("version"), 1, 1))
		mauvaise = "version";
	else if (!json_is_string(G("etat")) || !dans(json_string_value(G("etat")), ETATS))
		mauvaise = "etat";
	else if (!json_is_string(G("mode")) || !dans(json_string_value(G("mode")), MODES))
		mauvaise = "mode";
	else if (!entier(G("bascule_1"), 0, HEURE_MAX))
		mauvaise = "bascule_1";
	else if (!entier(G("bascule_2"), 0, HEURE_MAX))
		mauvaise = "bascule_2";
	else if (!entier(G("heure"), 0, HEURE_MAX))
		mauvaise = "heure";
	else if (!json_is_string(G("decision")) || !dans(json_string_value(G("decision")), DECISIONS))
		mauvaise = "decision";
	else if (!entier(G("quorum"), 0, MH_SC_OBSERVATEURS_MAX))
		mauvaise = "quorum";
	else if (!entier(G("voix_panne"), 0, MH_SC_OBSERVATEURS_MAX))
		mauvaise = "voix_panne";
	else if (!entier(G("voix_secours"), 0, MH_SC_OBSERVATEURS_MAX))
		mauvaise = "voix_secours";
	else if (!entier(G("voix_retour"), 0, MH_SC_OBSERVATEURS_MAX))
		mauvaise = "voix_retour";
	else if (!json_is_boolean(G("retour_permis")))
		mauvaise = "retour_permis";
	else if (!json_is_boolean(G("dns_actif")))
		mauvaise = "dns_actif";
	else if (!chaine_classe(G("dns_nom"), 0, MH_SC_DNS_NOM_MAX, NOM_DNS))
		mauvaise = "dns_nom";
	else if (!chaine_classe(G("dns_lu"), 0, MH_SC_ADRESSE_MAX, ADRESSE))
		mauvaise = "dns_lu";
	else if (!chaine_sure(G("dns_resultat"), MH_SC_TEXTE_MAX))
		mauvaise = "dns_resultat";
	else if (!chaine_sure(G("alerte"), MH_SC_TEXTE_MAX))
		mauvaise = "alerte";
	else if (!json_is_array(G("observateurs")) || json_array_size(G("observateurs")) > MH_SC_OBSERVATEURS_MAX)
		mauvaise = "observateurs";
	if (mauvaise) {
		refus(err, errn, "valeur refusée", mauvaise);
		goto fin;
	}
	obs = json_array();
	if (!obs) {
		refus(err, errn, "mémoire", nullptr);
		goto fin;
	}
	size_t i;
	json_t *o;
	json_array_foreach(G("observateurs"), i, o)
	{
		json_t *c = observateur(o, err, errn);
		if (!c || json_array_append_new(obs, c) != 0)
			goto fin;
	}
	r = json_pack("{s:I, s:s, s:s, s:I, s:I, s:I, s:s, s:I, s:I, s:I, s:I, s:b, s:b, s:s, s:s, s:s, s:s, s:O}",
		      "version", json_integer_value(G("version")), "etat", json_string_value(G("etat")), "mode",
		      json_string_value(G("mode")), "bascule_1", json_integer_value(G("bascule_1")), "bascule_2",
		      json_integer_value(G("bascule_2")), "heure", json_integer_value(G("heure")), "decision",
		      json_string_value(G("decision")), "quorum", json_integer_value(G("quorum")), "voix_panne",
		      json_integer_value(G("voix_panne")), "voix_secours", json_integer_value(G("voix_secours")),
		      "voix_retour", json_integer_value(G("voix_retour")), "retour_permis",
		      json_is_true(G("retour_permis")), "dns_actif", json_is_true(G("dns_actif")), "dns_nom",
		      json_string_value(G("dns_nom")), "dns_lu", json_string_value(G("dns_lu")), "dns_resultat",
		      json_string_value(G("dns_resultat")), "alerte", json_string_value(G("alerte")), "observateurs",
		      obs);
#undef G
	if (!r) {
		refus(err, errn, "mémoire", nullptr);
		goto fin;
	}
	*out = r;
	rc = 0;
fin:
	json_decref(obs);
	json_decref(d);
	return rc;
}
