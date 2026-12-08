/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Assistant de la machine de secours : contrôles et vue (voir secours.h). Aucune entrée/sortie.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "secours.h"

static const char *const LIEUX[] = {"meme_hebergeur", "autre_hebergeur", "autre_pays", nullptr};
static const char *const ISOLEMENTS[] = {"boitier", "hebergeur", "aucun", nullptr};

static bool dans(const char *s, const char *const *liste)
{
	for (; *liste; liste++)
		if (!strcmp(s, *liste))
			return true;
	return false;
}

/* Nom de machine ou adresse IP (v4 ou v6, sans crochets ni port) : lettres, chiffres, « . »,
 * « - », « : » (IPv6 seulement), 253 octets au plus, ni vide, ni « - » ou « . » en tête, ni « .. ». */
static bool hote_valide(const char *s, size_t n)
{
	if (n == 0 || n > MH_SECOURS_HOTE_MAX || s[0] == '-' || s[0] == '.')
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
			  c == '-' || c == ':';
		if (!ok || (c == '.' && i + 1 < n && s[i + 1] == '.'))
			return false;
	}
	/* Avec « : », une adresse IPv6 seulement (deux « : » au moins, chiffres hexadécimaux) : pas
	 * de « nom:port ». */
	size_t deux_points = 0;
	bool hexa = true;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		deux_points += c == ':';
		hexa = hexa && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == ':' ||
				c == '.');
	}
	return deux_points == 0 || (deux_points >= 2 && hexa);
}

static bool entier_dans(const json_t *v, json_int_t min, json_int_t max)
{
	return json_is_integer(v) && json_integer_value(v) >= min && json_integer_value(v) <= max;
}

static const char *str(const json_t *o, const char *k)
{
	return json_string_value(json_object_get(o, k));
}

static bool isolement_complet(const json_t *o)
{
	const char *i = str(o, "isolation");
	if (!i)
		return false;
	if (strcmp(i, "boitier"))
		return true;
	return str(o, "device_host") && json_is_integer(json_object_get(o, "device_outlet"));
}

static bool pret_a_relire(const json_t *o)
{
	return str(o, "standby_host") && str(o, "location") && isolement_complet(o) &&
	       json_is_integer(json_object_get(o, "failure_seconds"));
}

/* Contrôle d'une valeur non nulle ; nullptr si recevable. */
static const char *refus_valeur(const char *k, const json_t *v)
{
	if (!strcmp(k, "standby_host") || !strcmp(k, "device_host"))
		return json_is_string(v) && hote_valide(json_string_value(v), json_string_length(v))
			       ? nullptr
			       : "adresse attendue : nom de machine ou adresse IP, sans port (253 caractères au plus)";
	if (!strcmp(k, "location"))
		return json_is_string(v) && dans(json_string_value(v), LIEUX) &&
				       strlen(json_string_value(v)) == json_string_length(v)
			       ? nullptr
			       : "lieu attendu : meme_hebergeur, autre_hebergeur ou autre_pays";
	if (!strcmp(k, "isolation"))
		return json_is_string(v) && dans(json_string_value(v), ISOLEMENTS) &&
				       strlen(json_string_value(v)) == json_string_length(v)
			       ? nullptr
			       : "isolement attendu : boitier, hebergeur ou aucun";
	if (!strcmp(k, "device_outlet"))
		return entier_dans(v, 1, MH_SECOURS_SORTIE_MAX) ? nullptr : "sortie attendue : entier de 1 à 16";
	if (!strcmp(k, "failure_seconds"))
		return entier_dans(v, MH_SECOURS_ECHEC_MIN, MH_SECOURS_ECHEC_MAX)
			       ? nullptr
			       : "durée attendue : entier de 30 à 300 secondes (contrôleur deploy/failover)";
	return "question inconnue";
}

const char *mh_secours_appliquer(const json_t *stock, const json_t *patch, int64_t acteur, const char *maintenant,
				 json_t **out)
{
	static const char *const CLES[] = {"standby_host", "location",	    "isolation",
					   "device_host",  "device_outlet", "failure_seconds"};
	*out = nullptr;
	if (!json_is_object(patch) || json_object_size(patch) == 0)
		return "corps attendu : {\"question\": réponse, ou null pour effacer}";
	const char *k;
	const json_t *v;
	json_object_foreach((json_t *)patch, k, v) {
		if (!strcmp(k, "reviewed")) {
			if (!json_is_boolean(v))
				return "reviewed : true ou false";
			continue;
		}
		bool connue = false;
		for (size_t i = 0; i < sizeof CLES / sizeof CLES[0]; i++)
			connue = connue || !strcmp(k, CLES[i]);
		if (!connue)
			return "question inconnue";
		if (!json_is_null(v)) {
			const char *r = refus_valeur(k, v);
			if (r)
				return r;
		}
	}
	/* Réponses gardées : seules les questions connues aux valeurs recevables sont reprises (une
	 * ligne de `settings` changée à la main ne passe pas les contrôles par ce chemin). */
	json_t *n = json_object();
	if (!n)
		return "mémoire";
	bool change = false;
	json_object_foreach((json_t *)stock, k, v) {
		bool garde = !strcmp(k, "reviewed_at") ? json_is_string(v)
			     : !strcmp(k, "reviewed_by") ? json_is_integer(v)
							 : refus_valeur(k, v) == nullptr;
		if (!garde)
			change = true;
		else if (json_object_set_new(n, k, json_deep_copy(v)) != 0) {
			json_decref(n);
			return "mémoire";
		}
	}
	json_object_foreach((json_t *)patch, k, v) {
		if (!strcmp(k, "reviewed"))
			continue;
		const json_t *avant = json_object_get(n, k);
		if (json_is_null(v)) {
			change = change || avant;
			json_object_del(n, k);
		} else {
			change = change || !json_equal(avant, v);
			if (json_object_set_new(n, k, json_deep_copy(v)) != 0) {
				json_decref(n);
				return "mémoire";
			}
		}
	}
	/* Le boîtier n'a de sens qu'avec l'isolement par boîtier. */
	const char *iso = str(n, "isolation");
	if ((!iso || strcmp(iso, "boitier")) && (json_object_get(n, "device_host") || json_object_get(n, "device_outlet"))) {
		if (json_object_get(patch, "device_host") && !json_is_null(json_object_get(patch, "device_host"))) {
			json_decref(n);
			return "adresse du boîtier : choisir d'abord l'isolement par boîtier";
		}
		if (json_object_get(patch, "device_outlet") && !json_is_null(json_object_get(patch, "device_outlet"))) {
			json_decref(n);
			return "sortie du boîtier : choisir d'abord l'isolement par boîtier";
		}
		json_object_del(n, "device_host");
		json_object_del(n, "device_outlet");
		change = true;
	}
	/* Tout changement efface la relecture ; « reviewed » ne vaut que pour l'état qui en sort. */
	const json_t *rv = json_object_get(patch, "reviewed");
	if (change || json_is_false(rv)) {
		json_object_del(n, "reviewed_at");
		json_object_del(n, "reviewed_by");
	}
	if (json_is_true(rv)) {
		if (!pret_a_relire(n)) {
			json_decref(n);
			return "relecture : répondre d'abord aux questions de la machine, du lieu, de l'isolement et de la règle";
		}
		if (json_object_set_new(n, "reviewed_at", json_string(maintenant)) != 0 ||
		    json_object_set_new(n, "reviewed_by", json_integer((json_int_t)acteur)) != 0) {
			json_decref(n);
			return "mémoire";
		}
	}
	*out = n;
	return nullptr;
}

typedef struct {
	const char *cle, *fr, *en;
} etape_nom;

static const etape_nom ETAPES[6] = {
    {"standby", "Machine de secours", "Standby machine"},
    {"copy", "Copie des données", "Data copy"},
    {"isolation", "Isolement de l’ancienne machine", "Isolating the old machine"},
    {"rule", "Règle de bascule", "Failover rule"},
    {"test", "Essai de bascule", "Failover test"},
    {"review", "Relecture et mise en route", "Review and start"},
};

/* ------------------------------------------------------------------ essais de bascule */

/* Identité de nœud du contrôleur : 1 à 64 caractères [A-Za-z0-9_-] (reporting.identity). */
static bool identite(const char *s)
{
	size_t n = s ? strlen(s) : 0;
	if (n == 0 || n > 64)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
			return false;
	}
	return true;
}

static bool cles_exactes(const json_t *o, const char *const *cles, size_t n)
{
	if (!json_is_object(o) || json_object_size(o) != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!json_object_get(o, cles[i]))
			return false;
	return true;
}

#define MS_MAX ((json_int_t)1 << 53)

/* Heure en millisecondes depuis 1970 (entier de 0 à 2^53, ou null). */
static bool heure_ms(const json_t *v)
{
	return json_is_null(v) || (json_is_integer(v) && json_integer_value(v) >= 0 && json_integer_value(v) <= MS_MAX);
}

static json_t *rfc3339(const json_t *ms)
{
	if (!json_is_integer(ms))
		return json_null();
	time_t t = (time_t)(json_integer_value(ms) / 1000);
	struct tm tm;
	char buf[40];
	if (!gmtime_r(&t, &tm) || strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm) == 0)
		return json_null();
	return json_string(buf);
}

static const char *const CLES_ESSAI[] = {"kind", "origin", "started_unix_ms", "ended_unix_ms", "result", "generation"};

static bool essai_valide(const json_t *e)
{
	static const char *const SORTES[] = {"promote", "rejoin", nullptr};
	static const char *const ORIGINES[] = {"operator", "automatic", nullptr};
	static const char *const RESULTATS[] = {"ok", "failed", nullptr};
	if (!cles_exactes(e, CLES_ESSAI, sizeof CLES_ESSAI / sizeof CLES_ESSAI[0]))
		return false;
	const char *k = str(e, "kind"), *o = str(e, "origin"), *r = str(e, "result");
	return k && o && r && dans(k, SORTES) && dans(o, ORIGINES) && dans(r, RESULTATS) &&
	       heure_ms(json_object_get(e, "started_unix_ms")) && heure_ms(json_object_get(e, "ended_unix_ms")) &&
	       entier_dans(json_object_get(e, "generation"), 0, MS_MAX);
}

/* Vue d'un essai : heures RFC 3339 et durée en secondes (null sans les deux heures, ou si la fin
 * précède le début : horloge du contrôleur reculée, la durée n'est pas connue). */
static json_t *essai_vue(const json_t *e)
{
	if (!e)
		return json_null();
	const json_t *d = json_object_get(e, "started_unix_ms"), *f = json_object_get(e, "ended_unix_ms");
	json_t *duree = json_is_integer(d) && json_is_integer(f) && json_integer_value(f) >= json_integer_value(d)
			    ? json_real((double)(json_integer_value(f) - json_integer_value(d)) / 1000.0)
			    : json_null();
	return json_pack("{s:s, s:s, s:s, s:o, s:o, s:o, s:I}", "kind", str(e, "kind"), "origin", str(e, "origin"),
			 "result", str(e, "result"), "started_at", rfc3339(d), "ended_at", rfc3339(f),
			 "duration_seconds", duree, "generation", json_integer_value(json_object_get(e, "generation")));
}

static json_t *essais_etat(const char *etat, size_t n, const json_t *dernier, const json_t *promotion)
{
	return json_pack("{s:s, s:I, s:o, s:o}", "state", etat, "count", (json_int_t)n, "last", essai_vue(dernier),
			 "last_promote", essai_vue(promotion));
}

json_t *mh_secours_essais(const char *raw, size_t n, const char *etat)
{
	if (!raw)
		return essais_etat(etat && !strcmp(etat, "unconfigured") ? "unconfigured" : "unavailable", 0, nullptr,
				   nullptr);
	json_t *v = json_loadb(raw, n, JSON_REJECT_DUPLICATES, nullptr);
	static const char *const CLES[] = {"schema", "node", "transitions"};
	const json_t *t = json_object_get(v, "transitions");
	bool ok = cles_exactes(v, CLES, 3) && entier_dans(json_object_get(v, "schema"), 1, 1) &&
		  identite(str(v, "node")) && json_is_array(t) && json_array_size(t) <= MH_SECOURS_ESSAIS_MAX;
	const json_t *dernier = nullptr, *promotion = nullptr;
	for (size_t i = 0; ok && i < json_array_size(t); i++) {
		const json_t *e = json_array_get(t, i);
		ok = essai_valide(e);
		dernier = e;
		if (ok && !strcmp(str(e, "kind"), "promote"))
			promotion = e;
	}
	json_t *r = ok ? essais_etat(json_array_size(t) ? "recorded" : "none", json_array_size(t), dernier, promotion)
		       : essais_etat("invalid", 0, nullptr, nullptr);
	json_decref(v);
	return r;
}

static json_t *opt(const json_t *o, const char *k)
{
	json_t *v = json_object_get(o, k);
	return v ? json_deep_copy(v) : json_null();
}

json_t *mh_secours_vue(const json_t *stock, const json_t *redondance, const json_t *essais)
{
	const json_t *promotion = json_object_get(essais, "last_promote");
	const char *res_promotion = str(promotion, "result");
	const json_t *rapport = json_object_get(redondance, "report");
	const json_t *hub = json_object_get(rapport, "hub");
	const char *etat_copie = str(redondance, "state");
	const json_t *lag = json_object_get(hub, "replication_lag_seconds");
	const json_t *pair = json_object_get(hub, "peer_healthy");
	bool copie_ok = etat_copie && !strcmp(etat_copie, "recent") && json_is_true(pair) && json_is_number(lag);
	bool faits[6] = {
	    str(stock, "standby_host") && str(stock, "location"),
	    copie_ok,
	    isolement_complet(stock),
	    json_is_integer(json_object_get(stock, "failure_seconds")),
	    /* essai : lancé sur les machines (deploy/failover) ; fait quand le contrôleur a enregistré
	     * une promotion réussie (transitions.json). */
	    res_promotion && !strcmp(res_promotion, "ok"),
	    str(stock, "reviewed_at") != nullptr,
	};
	/* Étape en cours : la première question sans réponse (la copie et l'essai ne sont pas des
	 * questions : ils se constatent ou se font sur les machines). */
	int en_cours = 0;
	static const int QUESTIONS[] = {0, 2, 3, 5};
	for (size_t i = 0; i < sizeof QUESTIONS / sizeof QUESTIONS[0] && !en_cours; i++)
		if (!faits[QUESTIONS[i]])
			en_cours = QUESTIONS[i] + 1;
	json_t *etapes = json_array();
	for (int i = 0; etapes && i < 6; i++) {
		const char *e = faits[i] ? "done" : i == 4 ? "outside" : en_cours == i + 1 ? "current" : "todo";
		if (json_array_append_new(etapes, json_pack("{s:i, s:s, s:s, s:s, s:s}", "n", i + 1, "key", ETAPES[i].cle,
							    "label", ETAPES[i].fr, "label_en", ETAPES[i].en, "state",
							    e)) != 0) {
			json_decref(etapes);
			etapes = nullptr;
		}
	}
	const char *iso = str(stock, "isolation");
	bool isolement_auto = iso && strcmp(iso, "aucun") && isolement_complet(stock);
	json_int_t echec = json_is_integer(json_object_get(stock, "failure_seconds"))
				   ? json_integer_value(json_object_get(stock, "failure_seconds"))
				   : MH_SECOURS_ECHEC_DEFAUT;
	json_t *vue_essais = essais ? json_deep_copy(essais) : mh_secours_essais(nullptr, 0, "unavailable");
	json_t *copie = json_pack("{s:o, s:o, s:o, s:o}", "state", etat_copie ? json_string(etat_copie) : json_null(),
				  "role", opt(hub, "role"), "peer_healthy", opt(hub, "peer_healthy"), "lag_seconds",
				  opt(hub, "replication_lag_seconds"));
	json_t *reponses = json_pack("{s:o, s:o, s:o, s:o, s:o, s:o}", "standby_host", opt(stock, "standby_host"),
				     "location", opt(stock, "location"), "isolation", opt(stock, "isolation"),
				     "device_host", opt(stock, "device_host"), "device_outlet",
				     opt(stock, "device_outlet"), "failure_seconds", opt(stock, "failure_seconds"));
	/* Fragment « hub » de deploy/failover/failover.example.json, à recopier à la main par qui
	 * installe le contrôleur ; « enabled » reste false : le hub n'active jamais la bascule. */
	json_t *proposition =
	    json_pack("{s:b, s:I, s:s}", "enabled", false, "failure_seconds", echec, "fencing_adapter",
		      isolement_auto ? "external" : "unconfigured");
	if (!etapes || !copie || !reponses || !proposition || !vue_essais) {
		json_decref(vue_essais);
		json_decref(etapes);
		json_decref(copie);
		json_decref(reponses);
		json_decref(proposition);
		return nullptr;
	}
	return json_pack(
	    "{s:b, s:s, s:s, s:b, s:o, s:o, s:i, s:o, s:o, s:f, s:I, s:I, s:I, s:I, s:o, s:o, s:o}", "automatic_failover", false,
	    "automatic_note",
	    isolement_auto ? "La bascule automatique reste coupée : elle ne s’active que sur les machines "
			     "(deploy/failover), après un essai réussi, jamais depuis le hub."
			   : "Sans moyen d’isolement choisi, la bascule automatique reste coupée. Vous serez "
			     "prévenu en cas de panne et lancerez la bascule vous-même.",
	    "automatic_note_en",
	    isolement_auto ? "Automatic failover stays off: it is only switched on on the machines "
			     "(deploy/failover), after a successful test, never from the hub."
			   : "With no isolation method chosen, automatic failover stays off. You will be notified "
			     "if the hub fails and start the failover yourself.",
	    "isolation_ready", isolement_auto, "answers", reponses, "steps", etapes, "current_step", en_cours,
	    "copy", copie, "tests", vue_essais, "observation_max_seconds", MH_SECOURS_OBSERVATION_S, "failure_seconds",
	    echec, "failure_seconds_default", (json_int_t)MH_SECOURS_ECHEC_DEFAUT, "failure_seconds_min",
	    (json_int_t)MH_SECOURS_ECHEC_MIN, "failure_seconds_max", (json_int_t)MH_SECOURS_ECHEC_MAX,
	    "controller_proposal", proposition, "reviewed_at", opt(stock, "reviewed_at"), "reviewed_by",
	    opt(stock, "reviewed_by"));
}
