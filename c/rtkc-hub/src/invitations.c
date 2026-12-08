/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Invitations de comptes (propres au hub C) : voir invitations.h. */
#include "invitations.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";

bool mh_inv_forme(const char *s, size_t n, size_t attendu)
{
	if (!s || n != attendu)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!s[i] || !strchr(ALPHABET, s[i]))
			return false;
	return true;
}

static bool hex64(const json_t *v)
{
	if (!json_is_string(v) || json_string_length(v) != 64)
		return false;
	const char *s = json_string_value(v);
	for (size_t i = 0; i < 64; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
			return false;
	return true;
}

static bool role_ok(const char *s, size_t n)
{
	static const char *const R[4] = {"viewer", "owner", "operator", "admin"};
	for (size_t i = 0; i < 4; i++)
		if (n == strlen(R[i]) && !memcmp(s, R[i], n))
			return true;
	return false;
}

/* Identifiant : 1 à 64 octets, sans espace aux bouts, sans caractère de contrôle (jansson garantit
 * l'UTF-8 et refuse l'octet nul dans un json_string). */
static bool nom_ok(const char *s, size_t n)
{
	if (n == 0 || n > 64 || s[0] == ' ' || s[n - 1] == ' ')
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (ch < 0x20 || ch == 0x7f)
			return false;
	}
	return true;
}

static bool entier_ou_nul(const json_t *v)
{
	return json_is_null(v) || (json_is_integer(v) && json_integer_value(v) >= 0);
}

static bool element_ok(const json_t *e)
{
	const json_t *id = json_object_get(e, "id"), *nom = json_object_get(e, "username"),
		     *role = json_object_get(e, "role");
	return json_is_object(e) && json_is_string(id) &&
	       mh_inv_forme(json_string_value(id), json_string_length(id), MH_INV_ID_LEN) && json_is_string(nom) &&
	       nom_ok(json_string_value(nom), json_string_length(nom)) && json_is_string(role) &&
	       role_ok(json_string_value(role), json_string_length(role)) &&
	       hex64(json_object_get(e, "token_sha256")) && json_is_integer(json_object_get(e, "created_by")) &&
	       json_is_integer(json_object_get(e, "created_at")) && json_is_integer(json_object_get(e, "expires_at")) &&
	       json_integer_value(json_object_get(e, "created_at")) >= 0 &&
	       json_integer_value(json_object_get(e, "expires_at")) >= 0 && entier_ou_nul(json_object_get(e, "revoked_at")) &&
	       entier_ou_nul(json_object_get(e, "used_at")) && entier_ou_nul(json_object_get(e, "user_id"));
}

json_t *mh_inv_liste(const json_t *stock)
{
	json_t *l = json_array();
	const json_t *items = json_object_get(stock, "items");
	size_t i;
	const json_t *e;
	json_array_foreach(items, i, e)
	{
		if (json_array_size(l) >= 4 * MH_INV_MAX)
			break;
		if (element_ok(e))
			json_array_append_new(l, json_deep_copy(e));
	}
	return l;
}

json_t *mh_inv_stock(const json_t *liste)
{
	return json_pack("{s:i, s:O}", "v", 1, "items", liste);
}

static int64_t ent(const json_t *e, const char *k)
{
	const json_t *v = json_object_get(e, k);
	return json_is_integer(v) ? (int64_t)json_integer_value(v) : -1;
}

const char *mh_inv_etat(const json_t *e, int64_t now)
{
	if (ent(e, "used_at") >= 0)
		return "used";
	if (ent(e, "revoked_at") >= 0)
		return "revoked";
	if (now >= ent(e, "expires_at"))
		return "expired";
	return "pending";
}

/* Fin d'une invitation finie, ou -1 si elle est en attente. */
static int64_t fin(const json_t *e, int64_t now)
{
	const char *s = mh_inv_etat(e, now);
	if (!strcmp(s, "used"))
		return ent(e, "used_at");
	if (!strcmp(s, "revoked"))
		return ent(e, "revoked_at");
	if (!strcmp(s, "expired"))
		return ent(e, "expires_at");
	return -1;
}

size_t mh_inv_purger(json_t *liste, int64_t now)
{
	size_t n = 0;
	for (size_t i = json_array_size(liste); i-- > 0;) {
		int64_t f = fin(json_array_get(liste, i), now);
		if (f >= 0 && now - f > MH_INV_GARDE_S) {
			json_array_remove(liste, i);
			n++;
		}
	}
	return n;
}

static size_t en_attente(const json_t *liste, int64_t now)
{
	size_t n = 0, i;
	const json_t *e;
	json_array_foreach(liste, i, e) n += !strcmp(mh_inv_etat(e, now), "pending");
	return n;
}

const char *mh_inv_creer(json_t *liste, const json_t *corps, int64_t createur, int64_t now,
			 const char *empreinte, const char *id, json_t **ajoute)
{
	*ajoute = nullptr;
	if (!json_is_object(corps))
		return "corps attendu : {username, role, days}";
	const char *k;
	const json_t *v;
	json_object_foreach((json_t *)corps, k, v)
	{
		if (strcmp(k, "username") && strcmp(k, "role") && strcmp(k, "days"))
			return "champ inconnu";
	}
	const json_t *nom = json_object_get(corps, "username"), *role = json_object_get(corps, "role"),
		     *jours = json_object_get(corps, "days");
	if (!json_is_string(nom) || !nom_ok(json_string_value(nom), json_string_length(nom)))
		return "identifiant invalide : 1 à 64 caractères, sans espace aux bouts ni caractère de contrôle";
	if (!json_is_string(role) || !role_ok(json_string_value(role), json_string_length(role)))
		return "rôle inconnu";
	json_int_t j = MH_INV_JOURS_DEFAUT;
	if (jours && !json_is_null(jours)) {
		if (!json_is_integer(jours) || json_integer_value(jours) < 1 ||
		    json_integer_value(jours) > MH_INV_JOURS_MAX)
			return "durée : 1 à 30 jours";
		j = json_integer_value(jours);
	}
	if (now < 0 || createur < 0 || !empreinte || !id || !mh_inv_forme(id, strlen(id), MH_INV_ID_LEN))
		return "invitation invalide";
	json_t *tmp = json_string(empreinte);
	bool eok = hex64(tmp);
	json_decref(tmp);
	if (!eok)
		return "invitation invalide";
	if (en_attente(liste, now) >= MH_INV_MAX)
		return "trop d'invitations en attente (100 au plus) : révoquez-en d'abord";
	size_t i;
	const json_t *e;
	json_array_foreach(liste, i, e)
	{
		if (!strcmp(mh_inv_etat(e, now), "pending") && json_equal(json_object_get(e, "username"), nom))
			return "cet identifiant a déjà une invitation en attente";
		const json_t *eid = json_object_get(e, "id");
		if (json_is_string(eid) && !strcmp(json_string_value(eid), id))
			return "invitation invalide";
	}
	json_t *n = json_pack("{s:s, s:O, s:O, s:s, s:I, s:I, s:I, s:n, s:n, s:n}", "id", id, "username", nom, "role",
			      role, "token_sha256", empreinte, "created_by", (json_int_t)createur, "created_at",
			      (json_int_t)now, "expires_at", (json_int_t)(now + j * 86400), "revoked_at", "used_at",
			      "user_id");
	if (!n || json_array_append_new(liste, n) != 0)
		return "mémoire";
	*ajoute = n;
	return nullptr;
}

const char *mh_inv_revoquer(json_t *liste, const char *id, size_t idl, int64_t now)
{
	size_t i;
	json_t *e;
	json_array_foreach(liste, i, e)
	{
		const json_t *v = json_object_get(e, "id");
		if (json_is_string(v) && json_string_length(v) == idl && !memcmp(json_string_value(v), id, idl)) {
			if (strcmp(mh_inv_etat(e, now), "pending"))
				return "invitation déjà finie (utilisée, révoquée ou expirée)";
			json_object_set_new(e, "revoked_at", json_integer((json_int_t)now));
			return nullptr;
		}
	}
	return "invitation inconnue";
}

const char *mh_inv_corps_acceptation(const json_t *corps, const char **jeton, size_t *jl, const char **mdp,
				     size_t *ml)
{
	*jeton = *mdp = nullptr;
	*jl = *ml = 0;
	if (!json_is_object(corps) || json_object_size(corps) != 2)
		return "corps attendu : {token, password}";
	const json_t *t = json_object_get(corps, "token"), *p = json_object_get(corps, "password");
	if (!json_is_string(t) || !json_is_string(p))
		return "corps attendu : {token, password}";
	if (!mh_inv_forme(json_string_value(t), json_string_length(t), MH_INV_JETON_LEN))
		return "lien d'invitation invalide";
	if (json_string_length(p) < MH_INV_MDP_MIN)
		return "10 caractères minimum";
	if (json_string_length(p) > MH_INV_MDP_MAX)
		return "1024 caractères au plus";
	*jeton = json_string_value(t);
	*jl = json_string_length(t);
	*mdp = json_string_value(p);
	*ml = json_string_length(p);
	return nullptr;
}

long mh_inv_trouver(const json_t *liste, const char *empreinte, int64_t now)
{
	size_t i;
	const json_t *e;
	json_array_foreach(liste, i, e)
	{
		const json_t *h = json_object_get(e, "token_sha256");
		/* comparaison sans arrêt anticipé : l'empreinte d'un jeton deviné ne se trouve pas octet
		 * par octet */
		unsigned diff = 0;
		const char *s = json_is_string(h) ? json_string_value(h) : "";
		if (strlen(s) != 64)
			continue;
		for (size_t k = 0; k < 64; k++)
			diff |= (unsigned)(s[k] ^ empreinte[k]);
		if (diff == 0)
			return strcmp(mh_inv_etat(e, now), "pending") ? -1 : (long)i;
	}
	return -1;
}

void mh_inv_utilisee(json_t *liste, size_t i, int64_t now, int64_t user_id)
{
	json_t *e = json_array_get(liste, i);
	if (!e)
		return;
	json_object_set_new(e, "used_at", json_integer((json_int_t)now));
	json_object_set_new(e, "user_id", json_integer((json_int_t)user_id));
}

static json_t *date(int64_t t)
{
	if (t < 0)
		return json_null();
	time_t tt = (time_t)t;
	struct tm tm;
	char b[32];
	if (!gmtime_r(&tt, &tm) || strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", &tm) == 0)
		return json_null();
	return json_string(b);
}

static int plus_recent(const void *a, const void *b)
{
	int64_t x = ent(*(json_t *const *)a, "created_at"), y = ent(*(json_t *const *)b, "created_at");
	return x < y ? 1 : x > y ? -1 : 0;
}

json_t *mh_inv_vue(const json_t *liste, int64_t now)
{
	size_t n = json_array_size(liste);
	json_t **t = calloc(n ? n : 1, sizeof *t);
	json_t *out = json_array();
	if (!t || !out) {
		free(t);
		json_decref(out);
		return nullptr;
	}
	for (size_t i = 0; i < n; i++)
		t[i] = json_array_get(liste, i);
	qsort(t, n, sizeof *t, plus_recent);
	for (size_t i = 0; i < n; i++) {
		const json_t *e = t[i];
		int64_t uid = ent(e, "user_id");
		json_array_append_new(out, json_pack("{s:O, s:O, s:O, s:s, s:I, s:o, s:o, s:o, s:o}", "id",
						     json_object_get(e, "id"), "username",
						     json_object_get(e, "username"), "role", json_object_get(e, "role"),
						     "state", mh_inv_etat(e, now), "created_by",
						     (json_int_t)ent(e, "created_by"), "created_at",
						     date(ent(e, "created_at")), "expires_at", date(ent(e, "expires_at")),
						     "ended_at", date(fin(e, now)), "user_id",
						     uid >= 0 ? json_integer((json_int_t)uid) : json_null()));
	}
	free(t);
	return out;
}
