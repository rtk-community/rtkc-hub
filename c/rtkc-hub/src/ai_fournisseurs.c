/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fournisseurs d'IA : voir ai_fournisseurs.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_fournisseurs.h"

const mh_ai_fournisseur MH_AI_FOURNISSEURS[] = {
	{"anthropic", "Anthropic", "https://api.anthropic.com", "https://platform.claude.com/settings/keys", MH_AI_MESSAGES,
	 "max_tokens", true, false},
	{"mistral", "Mistral AI", "https://api.mistral.ai/v1", "https://console.mistral.ai/api-keys", MH_AI_COMPATIBLE,
	 "max_tokens", true, false},
	{"openai", "OpenAI", "https://api.openai.com/v1", "https://platform.openai.com/settings/organization/api-keys",
	 MH_AI_COMPATIBLE, "max_completion_tokens", true, false},
	{"reseau", "Une IA sur mon réseau", nullptr, nullptr, MH_AI_COMPATIBLE, "max_tokens", false, true},
	{"compatible", "Un autre fournisseur compatible OpenAI", nullptr, nullptr, MH_AI_COMPATIBLE, "max_tokens", true, false},
};
const size_t MH_AI_NB_FOURNISSEURS = sizeof MH_AI_FOURNISSEURS / sizeof MH_AI_FOURNISSEURS[0];

const mh_ai_fournisseur *mh_ai_fournisseur_de(const char *id)
{
	for (size_t i = 0; id && i < MH_AI_NB_FOURNISSEURS; i++)
		if (!strcmp(MH_AI_FOURNISSEURS[i].id, id))
			return &MH_AI_FOURNISSEURS[i];
	return nullptr;
}

const char *mh_ai_chemin_demande(mh_ai_format f)
{
	return f == MH_AI_MESSAGES ? "/v1/messages" : "/chat/completions";
}

const char *mh_ai_chemin_modeles(mh_ai_format f)
{
	return f == MH_AI_MESSAGES ? "/v1/models?limit=1000" : "/models";
}

json_t *mh_ai_corps(const mh_ai_fournisseur *f, const char *modele, int max_sortie, const char *systeme,
		    const char *message, size_t n)
{
	if (f->format == MH_AI_MESSAGES)
		return json_pack("{s:s, s:i, s:s, s:[{s:s, s:s%}]}", "model", modele, f->champ_max, max_sortie, "system",
				 systeme, "messages", "role", "user", "content", message, n);
	return json_pack("{s:s, s:i, s:[{s:s, s:s}, {s:s, s:s%}]}", "model", modele, f->champ_max, max_sortie, "messages",
			 "role", "system", "content", systeme, "role", "user", "content", message, n);
}

/* ------------------------------------------------------------------ lecture d'une réponse */

static json_t *lire(const char *body, size_t n)
{
	return json_loadb(body, n, 0, nullptr);
}

/* Message d'erreur d'un fournisseur, borné : {error:{message}}, {error:"…"}, {message}, {detail}. */
static void message_fournisseur(const json_t *v, mh_buf *out)
{
	const json_t *e = json_object_get(v, "error"), *m = nullptr;
	if (json_is_object(e))
		m = json_object_get(e, "message");
	else if (json_is_string(e))
		m = e;
	if (!json_is_string(m))
		m = json_object_get(v, "message");
	if (!json_is_string(m))
		m = json_object_get(v, "detail");
	if (!json_is_string(m))
		return;
	size_t n = json_string_length(m);
	const char *s = json_string_value(m);
	if (n > 500) {
		n = 500;
		while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
			n--;
	}
	mh_buf_puts(out, " : ");
	for (size_t i = 0; i < n; i++)
		mh_buf_putc(out, (unsigned char)s[i] < 0x20 || s[i] == 0x7f ? ' ' : s[i]);
}

static uint32_t jetons(const json_t *usage, const char *k)
{
	json_int_t v = json_integer_value(json_object_get(usage, k));
	return v < 0 ? 0 : v > INT32_MAX ? (uint32_t)INT32_MAX : (uint32_t)v;
}

/* Réponse arrivée sans texte : la raison, d'après ce que dit le fournisseur. */
static void reponse_vide(const char *raison, mh_buf *err)
{
	if (raison && (!strcmp(raison, "length") || !strcmp(raison, "max_tokens")))
		mh_buf_puts(err, "réponse vide : le modèle a tout dépensé avant de répondre, choisissez-en un autre");
	else if (raison && (!strcmp(raison, "refusal") || !strcmp(raison, "content_filter")))
		mh_buf_puts(err, "le modèle a refusé de répondre à cette question");
	else
		mh_buf_puts(err, "réponse vide du fournisseur d’IA");
}

static bool blanc(const char *s)
{
	return s[strspn(s, " \t\r\n")] == '\0';
}

static int lire_messages(int status, const char *body, size_t n, const char *modele, mh_ai_answer *a, mh_buf *err)
{
	int rc = mh_ai_parse(status, body, n, modele, a, err);
	if (rc != 0 || !blanc(a->text))
		return rc;
	json_t *v = lire(body, n);
	reponse_vide(json_string_value(json_object_get(v, "stop_reason")), err);
	json_decref(v);
	free(a->text);
	a->text = nullptr;
	a->vide = true;
	return -1;
}

/* Texte d'un message : chaîne, ou liste de morceaux {type:"text", text}. */
static void texte_message(const json_t *c, mh_buf *out)
{
	if (json_is_string(c)) {
		mh_buf_put(out, json_string_value(c), json_string_length(c));
		return;
	}
	size_t i;
	const json_t *m;
	json_array_foreach(c, i, m) {
		const char *ty = json_string_value(json_object_get(m, "type"));
		const json_t *t = json_object_get(m, "text");
		if (ty && !strcmp(ty, "text") && json_is_string(t))
			mh_buf_put(out, json_string_value(t), json_string_length(t));
	}
}

static int lire_compatible(int status, const char *body, size_t n, const char *modele, mh_ai_answer *a, mh_buf *err)
{
	*a = (mh_ai_answer){0};
	json_t *v = lire(body, n);
	int rc = -1;
	mh_buf t;
	mh_buf_init(&t, 0);
	if (status < 200 || status >= 300) {
		mh_buf_putf(err, "API fournisseur d’IA : HTTP %d", status);
		message_fournisseur(v, err);
		goto out;
	}
	const json_t *ch = json_array_get(json_object_get(v, "choices"), 0);
	const json_t *msg = json_object_get(ch, "message");
	if (!json_is_object(msg)) {
		mh_buf_puts(err, "réponse illisible du fournisseur d’IA");
		goto out;
	}
	texte_message(json_object_get(msg, "content"), &t);
	mh_buf_putc(&t, '\0');
	if (mh_buf_failed(&t)) {
		rc = -2;
		goto out;
	}
	const char *m = json_string_value(json_object_get(v, "model"));
	const json_t *u = json_object_get(v, "usage");
	a->vide = blanc(t.data);
	a->text = a->vide ? nullptr : strdup(t.data);
	a->model = strdup(m && mh_ai_modele_valide(m, strlen(m)) ? m : modele);
	a->in = jetons(u, "prompt_tokens");
	a->out = jetons(u, "completion_tokens");
	if ((!a->vide && !a->text) || !a->model) {
		free(a->text);
		free(a->model);
		*a = (mh_ai_answer){0};
		rc = -2;
	} else if (a->vide) {
		const json_t *refus = json_object_get(msg, "refusal");
		reponse_vide(json_is_string(refus) ? "refusal" : json_string_value(json_object_get(ch, "finish_reason")), err);
	} else {
		rc = 0;
	}
out:
	mh_buf_free(&t);
	json_decref(v);
	return rc;
}

int mh_ai_lire_reponse(mh_ai_format f, int status, const char *body, size_t n, const char *modele, mh_ai_answer *a,
		       mh_buf *err)
{
	return f == MH_AI_MESSAGES ? lire_messages(status, body, n, modele, a, err)
				   : lire_compatible(status, body, n, modele, a, err);
}

/* ------------------------------------------------------------------ masquage des clés */

static bool car_cle(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '*';
}

/* Longueur du morceau qui ressemble à une clé en tête de `s`, sinon 0. */
static size_t cle_ressemblante(const char *s, size_t n)
{
	static const char *const DEBUTS[] = {"sk-", "AIza"};
	for (size_t k = 0; k < sizeof DEBUTS / sizeof DEBUTS[0]; k++) {
		size_t d = strlen(DEBUTS[k]);
		if (n < d || memcmp(s, DEBUTS[k], d) != 0)
			continue;
		while (d < n && car_cle(s[d]))
			d++;
		if (d >= strlen(DEBUTS[k]) + 4)
			return d;
	}
	return 0;
}

void mh_ai_masquer(const char *s, size_t n, const char *cle, mh_buf *out)
{
	size_t cl = cle ? strlen(cle) : 0;
	for (size_t i = 0; i < n;) {
		size_t k = cl && n - i >= cl && !memcmp(s + i, cle, cl) ? cl : 0;
		if (!k && (i == 0 || !car_cle(s[i - 1])))
			k = cle_ressemblante(s + i, n - i);
		if (k) {
			mh_buf_puts(out, "[clé]");
			i += k;
		} else {
			mh_buf_putc(out, s[i++]);
		}
	}
}

/* ------------------------------------------------------------------ liste des modèles */

const char *mh_ai_essai_code(mh_ai_essai e)
{
	switch (e) {
	case MH_AI_ESSAI_OK:
		return "ok";
	case MH_AI_ESSAI_CLE_REFUSEE:
		return "cle_refusee";
	case MH_AI_ESSAI_INJOIGNABLE:
		return "injoignable";
	case MH_AI_ESSAI_ADRESSE_REFUSEE:
		return "adresse_refusee";
	case MH_AI_ESSAI_LIMITE:
		return "limite";
	case MH_AI_ESSAI_SOLDE:
		return "solde";
	case MH_AI_ESSAI_ILLISIBLE:
		return "reponse_illisible";
	case MH_AI_ESSAI_LISTE_ABSENTE:
		return "liste_absente";
	}
	return "reponse_illisible";
}

bool mh_ai_modele_valide(const char *s, size_t n)
{
	if (n == 0 || n > MH_AI_MODELE_MAX || s[0] == '/')
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("._:/@-", c)) || !c)
			return false;
		if (c == '.' && i + 1 < n && s[i + 1] == '.')
			return false;
	}
	return true;
}

/* Modèles qui ne conversent pas : ni question ni réponse en texte. */
static bool sans_conversation(const json_t *m, const char *id)
{
	static const char *const MOTS[] = {"embed",	 "whisper",    "tts",	 "dall-e",  "image",	"audio", "realtime",
					   "moderation", "transcribe", "sora",	 "davinci", "babbage",	"ocr",	 "rerank",
					   "turbo-instruct", "computer-",  "guard",	 "voxtral", "diarize",	"speech"};
	const json_t *cap = json_object_get(m, "capabilities");
	if (json_is_false(json_object_get(cap, "completion_chat")))
		return true;
	for (size_t i = 0; i < sizeof MOTS / sizeof MOTS[0]; i++)
		if (strstr(id, MOTS[i]))
			return true;
	return false;
}

/* Modèles proposés, par ordre de préférence : généralistes de milieu de gamme cités par la
 * documentation publique de chacun. Aucun n'est proposé s'il n'est pas dans la liste reçue. */
static const struct {
	const char *fournisseur, *modele;
} PROPOSES[] = {
	{"anthropic", "claude-sonnet-5-6"},   {"anthropic", "claude-sonnet-5-5"}, {"anthropic", "claude-sonnet-5"},
	{"mistral", "mistral-small-latest"}, {"mistral", "mistral-large-latest"}, {"openai", "gpt-4.1-mini"},
	{"openai", "gpt-4.1"},		      {"openai", "gpt-4o-mini"},	  {"openai", "gpt-4o"},
};

static int par_id(const void *x, const void *y)
{
	const json_t *const *a = x, *const *b = y;
	return strcmp(json_string_value(json_object_get(*a, "id")), json_string_value(json_object_get(*b, "id")));
}

/* Tableau trié par nom, sans doublon ; prend `a`. */
static json_t *trier(json_t *a)
{
	size_t n = json_array_size(a);
	json_t **v = n ? malloc(n * sizeof(json_t *)) : nullptr;
	json_t *out = json_array();
	if (n && !v) {
		json_decref(out);
		out = nullptr;
	}
	for (size_t i = 0; v && i < n; i++)
		v[i] = json_array_get(a, i);
	if (v)
		qsort(v, n, sizeof(json_t *), par_id);
	for (size_t i = 0; v && out && i < n; i++)
		if ((i == 0 || par_id(&v[i - 1], &v[i]) != 0) && json_array_append(out, v[i]) != 0) {
			json_decref(out);
			out = nullptr;
		}
	free(v);
	json_decref(a);
	return out;
}

mh_ai_essai mh_ai_lire_modeles(const mh_ai_fournisseur *f, int status, const char *body, size_t n, json_t **modeles,
			       char propose[MH_AI_MODELE_MAX + 1])
{
	*modeles = nullptr;
	propose[0] = '\0';
	if (status == 401 || status == 403)
		return MH_AI_ESSAI_CLE_REFUSEE;
	if (status == 402)
		return MH_AI_ESSAI_SOLDE;
	if (status == 429 || status == 529)
		return MH_AI_ESSAI_LIMITE;
	if (status == 404 || status == 405)
		return MH_AI_ESSAI_LISTE_ABSENTE;
	if (status >= 500)
		return MH_AI_ESSAI_INJOIGNABLE;
	if (status < 200 || status >= 300)
		return MH_AI_ESSAI_ILLISIBLE;
	json_t *v = lire(body, n);
	const json_t *data = json_is_array(v) ? v : json_object_get(v, "data");
	json_t *a = json_is_array(data) ? json_array() : nullptr;
	size_t i;
	const json_t *m;
	json_array_foreach(data, i, m) {
		const json_t *idj = json_object_get(m, "id"), *nj = json_object_get(m, "display_name");
		if (!a || json_array_size(a) >= MH_AI_MODELES_MAX)
			break;
		if (!json_is_string(idj) || !mh_ai_modele_valide(json_string_value(idj), json_string_length(idj)) ||
		    sans_conversation(m, json_string_value(idj)))
			continue;
		const json_t *nom = json_is_string(nj) && json_string_length(nj) > 0 && json_string_length(nj) <= 200 ? nj : idj;
		if (json_array_append_new(a, json_pack("{s:O, s:O}", "id", idj, "nom", nom)) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	json_decref(v);
	if (a)
		a = trier(a);
	if (!a)
		return MH_AI_ESSAI_ILLISIBLE;
	if (json_array_size(a) == 1)
		snprintf(propose, MH_AI_MODELE_MAX + 1, "%s", json_string_value(json_object_get(json_array_get(a, 0), "id")));
	for (size_t k = 0; !propose[0] && k < sizeof PROPOSES / sizeof PROPOSES[0]; k++) {
		if (strcmp(PROPOSES[k].fournisseur, f->id) != 0)
			continue;
		json_array_foreach(a, i, m)
			if (!strcmp(json_string_value(json_object_get(m, "id")), PROPOSES[k].modele))
				snprintf(propose, MH_AI_MODELE_MAX + 1, "%s", PROPOSES[k].modele);
	}
	*modeles = a;
	return MH_AI_ESSAI_OK;
}

/* ------------------------------------------------------------------ prix */

const char MH_AI_PRIX_SOURCE[] = "https://platform.claude.com/docs/en/about-claude/pricing";
const char MH_AI_PRIX_DATE[] = "2026-12-27";

/* Dollars par million de jetons, relevés à la page et à la date ci-dessus. Les autres fournisseurs n'y
 * sont pas : leur page de prix n'a pas été relevée, le hub dit « prix inconnu ». */
static const struct {
	const char *modele;
	double in, out;
	uint32_t seuil; /* au-delà de tant de jetons d'entrée, les deux prix suivants (0 : jamais) */
	double in2, out2;
} PRIX[] = {
	{"claude-fable-5-2", 8, 40, 0, 0, 0},	 {"claude-fable-5-1", 10, 50, 0, 0, 0},
	{"claude-fable-5", 10, 50, 0, 0, 0},	 {"claude-opus-5-6", 4, 20, 0, 0, 0},
	{"claude-opus-5-5", 4, 20, 0, 0, 0},	 {"claude-opus-5", 5, 25, 0, 0, 0},
	{"claude-opus-4-8", 5, 25, 0, 0, 0},	 {"claude-opus-4-7", 5, 25, 0, 0, 0},
	{"claude-opus-4-6", 5, 25, 0, 0, 0},	 {"claude-opus-4-5", 5, 25, 0, 0, 0},
	{"claude-sonnet-5-6", 2, 10, 0, 0, 0},	 {"claude-sonnet-5-5", 2, 10, 0, 0, 0},
	{"claude-sonnet-5", 2, 10, 0, 0, 0},	 {"claude-sonnet-4-6", 3, 15, 0, 0, 0},
	{"claude-haiku-5-5", 0.10, 0.50, 100000, 0.50, 2.50}, {"claude-haiku-4-5", 1, 5, 0, 0, 0},
};

/* « modele » exact, ou suivi d'une date (« -20251001 »). */
static bool meme_modele(const char *m, const char *p)
{
	size_t n = strlen(p);
	if (strncmp(m, p, n) != 0)
		return false;
	return m[n] == '\0' || (m[n] == '-' && strlen(m + n) == 9 && strspn(m + n + 1, "0123456789") == 8);
}

bool mh_ai_prix(const char *fournisseur, const char *modele, uint32_t entree, double *in, double *out)
{
	if (!fournisseur || strcmp(fournisseur, "anthropic") != 0)
		return false;
	for (size_t i = 0; i < sizeof PRIX / sizeof PRIX[0]; i++) {
		if (!meme_modele(modele, PRIX[i].modele))
			continue;
		bool haut = PRIX[i].seuil && entree > PRIX[i].seuil;
		*in = haut ? PRIX[i].in2 : PRIX[i].in;
		*out = haut ? PRIX[i].out2 : PRIX[i].out;
		return true;
	}
	return false;
}
