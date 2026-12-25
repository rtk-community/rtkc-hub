/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Escalade des alertes : réglage, règle « due » et texte du message (voir alertes_escalade.h).
 * Propre au hub C, éteinte d'origine. Aucun accès à la base ni au réseau ici.
 */
#include <inttypes.h>
#include <string.h>

#include "alertes_escalade.h"
#include "mail.h"

void mh_escalade_defaut(mh_escalade *e)
{
	*e = (mh_escalade){.enabled = false, .delai_min = MH_ESC_DELAI_DEFAUT, .critiques_seules = true};
}

/* Ni espace ni caractère de commande (octets ≤ 0x20 et 0x7f). */
static bool sans_blanc(const char *s)
{
	for (const unsigned char *p = (const unsigned char *)s; *p; p++)
		if (*p <= 0x20 || *p == 0x7f)
			return false;
	return true;
}

bool mh_escalade_courriel_valide(const char *s)
{
	size_t n = strlen(s);
	if (!n || n > MH_ESC_COURRIEL_MAX || !sans_blanc(s))
		return false;
	/* Même analyse que l'envoi (mail.c), et l'adresse seule, sans nom affiché : une adresse acceptée
	 * ici ne sera pas refusée au moment d'envoyer. */
	mh_mailbox mb;
	if (mh_mailbox_parse(s, n, &mb) != 0)
		return false;
	bool seule = !mb.name && !strcmp(mb.email, s);
	mh_mailbox_free(&mb);
	return seule;
}

bool mh_escalade_webhook_valide(const char *s, bool http_permis)
{
	size_t n = strlen(s);
	if (!n || n > MH_ESC_WEBHOOK_MAX || !sans_blanc(s))
		return false;
	const char *h = !strncmp(s, "https://", 8) ? s + 8 : http_permis && !strncmp(s, "http://", 7) ? s + 7 : nullptr;
	return h && *h && *h != '/' && *h != '?' && *h != '#' && *h != ':';
}

mh_escalade_refus mh_escalade_valider(const mh_escalade *e, bool http_permis)
{
	if (e->delai_min < MH_ESC_DELAI_MIN || e->delai_min > MH_ESC_DELAI_MAX)
		return MH_ESC_REFUS_DELAI;
	if (*e->courriel && !mh_escalade_courriel_valide(e->courriel))
		return MH_ESC_REFUS_COURRIEL;
	if (*e->webhook && !mh_escalade_webhook_valide(e->webhook, http_permis))
		return MH_ESC_REFUS_WEBHOOK;
	if (e->enabled && !*e->courriel && !*e->webhook)
		return MH_ESC_REFUS_SANS_DESTINATAIRE;
	return MH_ESC_OK;
}

const char *mh_escalade_refus_texte(mh_escalade_refus r)
{
	switch (r) {
	case MH_ESC_OK:
		return "";
	case MH_ESC_REFUS_DELAI:
		return "escalade des alertes : délai de 5 à 1440 minutes";
	case MH_ESC_REFUS_COURRIEL:
		return "escalade des alertes : adresse de courriel illisible";
	case MH_ESC_REFUS_WEBHOOK:
		return "escalade des alertes : l'adresse du webhook doit commencer par https://";
	case MH_ESC_REFUS_SANS_DESTINATAIRE:
		return "escalade des alertes : donnez un courriel ou un webhook avant d'allumer";
	}
	return "";
}

/* Copie un texte JSON dans un champ borné : faux s'il ne tient pas ou n'est pas un texte. */
static bool texte(const json_t *v, char *out, size_t cap)
{
	if (!json_is_string(v))
		return false;
	size_t n = json_string_length(v);
	const char *s = json_string_value(v);
	if (n >= cap || strlen(s) != n) /* trop long, ou octet nul dans le texte */
		return false;
	memcpy(out, s, n + 1);
	return true;
}

bool mh_escalade_lire(const char *txt, size_t n, bool http_permis, mh_escalade *e)
{
	mh_escalade lu;
	mh_escalade_defaut(&lu);
	mh_escalade_defaut(e);
	json_t *j = json_loadb(txt, n, JSON_REJECT_DUPLICATES, nullptr);
	bool ok = json_is_object(j) && json_object_size(j) == 5;
	if (ok) {
		const json_t *en = json_object_get(j, "enabled"), *d = json_object_get(j, "delay_min"),
			     *cr = json_object_get(j, "critical_only");
		ok = json_is_boolean(en) && json_is_boolean(cr) && json_is_integer(d) &&
		     json_integer_value(d) >= MH_ESC_DELAI_MIN && json_integer_value(d) <= MH_ESC_DELAI_MAX &&
		     texte(json_object_get(j, "email"), lu.courriel, sizeof lu.courriel) &&
		     texte(json_object_get(j, "webhook"), lu.webhook, sizeof lu.webhook);
		if (ok) {
			lu.enabled = json_is_true(en);
			lu.critiques_seules = json_is_true(cr);
			lu.delai_min = (int32_t)json_integer_value(d);
			ok = mh_escalade_valider(&lu, http_permis) == MH_ESC_OK;
		}
	}
	json_decref(j);
	if (ok)
		*e = lu;
	return ok;
}

json_t *mh_escalade_valeur(const mh_escalade *e)
{
	return json_pack("{s:b, s:i, s:b, s:s, s:s}", "enabled", e->enabled, "delay_min", (int)e->delai_min,
			 "critical_only", e->critiques_seules, "email", e->courriel, "webhook", e->webhook);
}

bool mh_escalade_due(const mh_escalade *e, const char *niveau, bool resolue, bool accusee, bool deja, int64_t age_s)
{
	if (!e->enabled || resolue || accusee || deja || mh_escalade_valider(e, true) != MH_ESC_OK) /* http:// : jugé à la lecture */
		return false;
	bool critique = !strcmp(niveau, "critical");
	if (!critique && (e->critiques_seules || strcmp(niveau, "warning") != 0))
		return false;
	return age_s >= (int64_t)e->delai_min * 60;
}

bool mh_escalade_permis(int64_t dernier_ms, int64_t maintenant_ms)
{
	return !dernier_ms || maintenant_ms - dernier_ms >= MH_ESC_PAUSE_MS;
}

void mh_escalade_texte(const mh_escalade_alerte *v, size_t n, int32_t delai_min, mh_buf *out)
{
	if (n == 1)
		mh_buf_putf(out, "Hub de RTK Community — escalade : 1 alerte sans réponse depuis plus de %" PRId32 " min",
			    delai_min);
	else
		mh_buf_putf(out, "Hub de RTK Community — escalade : %zu alertes sans réponse depuis plus de %" PRId32 " min",
			    n, delai_min);
	for (size_t i = 0; i < n && i < MH_ESC_LIGNES; i++) {
		mh_buf_putf(out, "\n%s %s", !strcmp(v[i].niveau, "critical") ? "🔴" : "🟠", v[i].source);
		if (v[i].base)
			mh_buf_putf(out, " [%s]", v[i].base);
		mh_buf_putf(out, " : %s (", v[i].message);
		if (v[i].niveau_s < v[i].age_s)
			mh_buf_putf(out, "%s depuis %" PRId64 " min, ",
				    !strcmp(v[i].niveau, "critical") ? "critique" : "avertissement", v[i].niveau_s / 60);
		mh_buf_putf(out, "ouverte depuis %" PRId64 " min)", v[i].age_s / 60);
	}
	if (n > MH_ESC_LIGNES)
		mh_buf_putf(out, "\n… et %zu autre%s", n - MH_ESC_LIGNES, n - MH_ESC_LIGNES > 1 ? "s" : "");
}
