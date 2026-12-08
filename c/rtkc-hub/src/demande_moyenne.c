/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Demande de nouvelle moyenne par la Station (demande_moyenne.h). */
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "demande_moyenne.h"

const char *const MH_DM_MOTIFS[4] = {"antenna_moved", "antenna_replaced", "receiver_replaced", "other"};

/* Longueur de la séquence UTF-8 valide qui commence en s[i] (1 à 4), ou 0. */
static size_t utf8_seq(const unsigned char *s, size_t n, size_t i)
{
	unsigned char c = s[i];
	if (c < 0x80)
		return 1;
	size_t l;
	unsigned min, cp;
	if (c >= 0xC2 && c <= 0xDF) {
		l = 2, min = 0x80, cp = c & 0x1Fu;
	} else if (c >= 0xE0 && c <= 0xEF) {
		l = 3, min = 0x800, cp = c & 0x0Fu;
	} else if (c >= 0xF0 && c <= 0xF4) {
		l = 4, min = 0x10000, cp = c & 0x07u;
	} else {
		return 0;
	}
	if (n - i < l)
		return 0;
	for (size_t k = 1; k < l; k++) {
		if ((s[i + k] & 0xC0) != 0x80)
			return 0;
		cp = (cp << 6) | (s[i + k] & 0x3Fu);
	}
	if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
		return 0;
	return l;
}

int mh_dm_texte(const char *s, size_t n, size_t max, bool lignes)
{
	if (!s || n == 0)
		return 0;
	if (n > max)
		return -1;
	const unsigned char *u = (const unsigned char *)s;
	bool visible = false;
	for (size_t i = 0; i < n;) {
		size_t l = utf8_seq(u, n, i);
		if (!l)
			return -1;
		if (l == 1) {
			unsigned char c = u[i];
			if (c == 0x7F || (c < 0x20 && !(lignes && (c == '\n' || c == '\t'))))
				return -1;
			if (c > 0x20)
				visible = true;
		} else {
			/* C1 (U+0080 à U+009F) : caractères de commande. */
			if (l == 2 && u[i] == 0xC2 && u[i + 1] < 0xA0)
				return -1;
			visible = true;
		}
		i += l;
	}
	return visible ? 1 : 0;
}

void mh_dm_free(mh_dm_demande *d)
{
	if (!d)
		return;
	free(d->commentaire);
	*d = (mh_dm_demande){0};
}

static void nommer(char champ[65], const char *k)
{
	if (!champ)
		return;
	size_t l = strlen(k);
	if (l > 64)
		l = 64;
	memcpy(champ, k, l);
	champ[l] = 0;
}

mh_dm_err mh_dm_lire(const char *corps, size_t n, const char *mp, mh_dm_demande *d, char champ[65])
{
	*d = (mh_dm_demande){0};
	if (champ)
		champ[0] = 0;
	if (n > MH_DM_CORPS_MAX)
		return MH_DM_E_TROP_GROS;
	json_error_t je;
	json_t *v = json_loadb(corps ? corps : "", n, JSON_REJECT_DUPLICATES, &je);
	if (!v)
		return MH_DM_E_JSON;
	mh_dm_err rc = MH_DM_OK;
	if (!json_is_object(v)) {
		rc = MH_DM_E_JSON;
		goto fin;
	}
	const char *k;
	json_t *x;
	json_object_foreach(v, k, x)
	{
		if (strcmp(k, "mountpoint") != 0 && strcmp(k, "reason") != 0 && strcmp(k, "comment") != 0) {
			nommer(champ, k);
			rc = MH_DM_E_CHAMP;
			goto fin;
		}
	}
	json_t *m = json_object_get(v, "mountpoint");
	if (!mp || !json_is_string(m) || json_string_length(m) != strlen(mp) || strcmp(json_string_value(m), mp) != 0) {
		rc = MH_DM_E_IDENTITE;
		goto fin;
	}
	json_t *r = json_object_get(v, "reason");
	int motif = -1;
	for (int i = 0; json_is_string(r) && i < 4; i++)
		if (json_string_length(r) == strlen(MH_DM_MOTIFS[i]) && !strcmp(json_string_value(r), MH_DM_MOTIFS[i]))
			motif = i;
	if (motif < 0) {
		rc = MH_DM_E_MOTIF;
		goto fin;
	}
	json_t *c = json_object_get(v, "comment");
	if (c && !json_is_null(c)) {
		if (!json_is_string(c)) {
			rc = MH_DM_E_COMMENTAIRE;
			goto fin;
		}
		const char *s = json_string_value(c);
		size_t l = json_string_length(c);
		int t = mh_dm_texte(s, l, MH_DM_COMMENTAIRE_MAX, false);
		if (t < 0) {
			rc = MH_DM_E_COMMENTAIRE;
			goto fin;
		}
		if (t == 1) {
			d->commentaire = malloc(l + 1);
			if (!d->commentaire) {
				rc = MH_DM_E_MEMOIRE;
				goto fin;
			}
			memcpy(d->commentaire, s, l);
			d->commentaire[l] = 0;
			d->commentaire_len = l;
		}
	}
	d->motif = (mh_dm_motif)motif;
fin:
	json_decref(v);
	if (rc != MH_DM_OK)
		mh_dm_free(d);
	return rc;
}

const char *mh_dm_code(mh_dm_err e)
{
	switch (e) {
	case MH_DM_OK:
		return "ok";
	case MH_DM_E_TROP_GROS:
		return "payload_too_large";
	case MH_DM_E_JSON:
		return "invalid_json";
	case MH_DM_E_CHAMP:
		return "payload_fields";
	case MH_DM_E_IDENTITE:
		return "payload_identity";
	case MH_DM_E_MOTIF:
		return "invalid_reason";
	case MH_DM_E_COMMENTAIRE:
		return "invalid_comment";
	case MH_DM_E_MEMOIRE:
		return "internal";
	}
	return "internal";
}

int mh_dm_statut(mh_dm_err e)
{
	switch (e) {
	case MH_DM_OK:
		return 200;
	case MH_DM_E_TROP_GROS:
		return 413;
	case MH_DM_E_JSON:
		return 400;
	case MH_DM_E_IDENTITE:
		return 403;
	case MH_DM_E_CHAMP:
	case MH_DM_E_MOTIF:
	case MH_DM_E_COMMENTAIRE:
		return 422;
	case MH_DM_E_MEMOIRE:
		return 500;
	}
	return 500;
}

int64_t mh_dm_attente(int64_t n_heure, int64_t age_s)
{
	if (n_heure < MH_DM_PAR_HEURE)
		return 0;
	if (age_s < 0)
		age_s = 0;
	int64_t w = age_s >= 3600 ? 1 : 3600 - age_s;
	return w < 1 ? 1 : w;
}

bool mh_dm_peut_decider(mh_role role, bool agent)
{
	return !agent && role >= MH_ROLE_OPERATOR;
}

bool mh_dm_peut_lire(mh_role role, bool agent, bool proprietaire)
{
	if (agent)
		return false;
	return role >= MH_ROLE_OPERATOR || (role == MH_ROLE_OWNER && proprietaire);
}
