/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fournisseurs d'IA (src/ai_fournisseurs.c) : table neutre et triée, corps des deux formats, lecture des
 * réponses et des erreurs, masquage des clés, listes de modèles, prix. Clés manifestement fictives.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_fournisseurs.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static const mh_ai_fournisseur *de(const char *id)
{
	const mh_ai_fournisseur *f = mh_ai_fournisseur_de(id);
	if (!f) {
		fprintf(stderr, "fournisseur absent : %s\n", id);
		exit(1);
	}
	return f;
}

static void table(void)
{
	CHECK(MH_AI_NB_FOURNISSEURS == 5);
	for (size_t i = 1; i < MH_AI_NB_FOURNISSEURS - 2; i++)
		CHECK(strcmp(MH_AI_FOURNISSEURS[i - 1].nom, MH_AI_FOURNISSEURS[i].nom) < 0);
	for (size_t i = 0; i < MH_AI_NB_FOURNISSEURS; i++) {
		const mh_ai_fournisseur *f = &MH_AI_FOURNISSEURS[i];
		CHECK(!f->adresse || !strncmp(f->adresse, "https://", 8));
		CHECK((f->adresse != nullptr) == (f->lien_cle != nullptr));
		CHECK(!f->lien_cle || !strncmp(f->lien_cle, "https://", 8));
		CHECK(f->cle_requise != f->reseau);
	}
	CHECK(!strcmp(MH_AI_FOURNISSEURS[3].id, "reseau") && !strcmp(MH_AI_FOURNISSEURS[4].id, "compatible"));
	CHECK(!mh_ai_fournisseur_de("google") && !mh_ai_fournisseur_de("") && !mh_ai_fournisseur_de(nullptr));
}

static void corps(void)
{
	static const struct {
		const char *id, *attendu;
	} cas[] = {
		{"anthropic", "{\"model\":\"m\",\"max_tokens\":50,\"system\":\"S\",\"messages\":[{\"role\":\"user\",\"content\":\"Q\"}]}"},
		{"openai", "{\"model\":\"m\",\"max_completion_tokens\":50,\"messages\":[{\"role\":\"system\",\"content\":\"S\"},"
			   "{\"role\":\"user\",\"content\":\"Q\"}]}"},
		{"mistral", "{\"model\":\"m\",\"max_tokens\":50,\"messages\":[{\"role\":\"system\",\"content\":\"S\"},"
			    "{\"role\":\"user\",\"content\":\"Q\"}]}"},
		{"reseau", "{\"model\":\"m\",\"max_tokens\":50,\"messages\":[{\"role\":\"system\",\"content\":\"S\"},"
			   "{\"role\":\"user\",\"content\":\"Q\"}]}"},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		json_t *v = mh_ai_corps(de(cas[i].id), "m", 50, "S", "Qx", 1);
		char *s = json_dumps(v, JSON_COMPACT);
		CHECK(s && !strcmp(s, cas[i].attendu));
		free(s);
		json_decref(v);
	}
	CHECK(!strcmp(mh_ai_chemin_demande(MH_AI_MESSAGES), "/v1/messages"));
	CHECK(!strcmp(mh_ai_chemin_demande(MH_AI_COMPATIBLE), "/chat/completions"));
	CHECK(!strcmp(mh_ai_chemin_modeles(MH_AI_COMPATIBLE), "/models"));
}

/* Lit une réponse : `texte` attendu, ou nullptr et `dans` attendu dans l'erreur. */
static void reponse(mh_ai_format f, int st, const char *body, const char *texte, const char *dans, uint32_t in, uint32_t out)
{
	mh_ai_answer a;
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_ai_lire_reponse(f, st, body, strlen(body), "modele-demande", &a, &err);
	mh_buf_putc(&err, '\0');
	bool ok = texte ? rc == 0 && !strcmp(a.text, texte) && a.in == in && a.out == out && a.model[0]
			: rc == -1 && strstr(err.data, dans) != nullptr;
	if (!ok)
		fprintf(stderr, "réponse « %s » → %d, « %s »\n", body, rc, err.data);
	CHECK(ok);
	/* « vide » seulement pour une réponse sans texte ; tout autre échec laisse `a` à zéro */
	CHECK(rc == 0 ? !a.vide : a.vide ? !a.text && a.model : !a.text && !a.model && a.in == 0 && a.out == 0);
	free(a.text);
	free(a.model);
	mh_buf_free(&err);
}

/* Réponse sans texte : un échec qui dit pourquoi, mais facturé ; le modèle et les jetons sont rendus. */
static void vide(mh_ai_format f, const char *body, const char *dans, const char *modele, uint32_t in, uint32_t out)
{
	mh_ai_answer a;
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_ai_lire_reponse(f, 200, body, strlen(body), "modele-demande", &a, &err);
	mh_buf_putc(&err, '\0');
	CHECK(rc == -1 && a.vide && !a.text && strstr(err.data, dans) != nullptr);
	CHECK(a.model && !strcmp(a.model, modele) && a.in == in && a.out == out);
	free(a.text);
	free(a.model);
	mh_buf_free(&err);
}

static void reponses(void)
{
	const mh_ai_format A = MH_AI_MESSAGES, O = MH_AI_COMPATIBLE;
	reponse(A, 200, "{\"content\":[{\"type\":\"text\",\"text\":\"oui\"}],\"usage\":{\"input_tokens\":3,\"output_tokens\":4}}", "oui",
		nullptr, 3, 4);
	reponse(A, 200, "{\"content\":[],\"stop_reason\":\"max_tokens\"}", nullptr, "tout dépensé", 0, 0);
	reponse(A, 200, "{\"content\":[],\"stop_reason\":\"refusal\"}", nullptr, "refusé de répondre", 0, 0);
	reponse(A, 401, "{\"error\":{\"message\":\"invalid x-api-key\"}}", nullptr, "invalid x-api-key", 0, 0);
	reponse(O, 200,
		"{\"model\":\"m-1\",\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"oui\"},\"finish_reason\":\"stop\"}],"
		"\"usage\":{\"prompt_tokens\":7,\"completion_tokens\":8}}",
		"oui", nullptr, 7, 8);
	/* sans « usage » ni « model » : une IA locale peut les oublier */
	reponse(O, 200, "{\"choices\":[{\"message\":{\"content\":\"oui\"}}]}", "oui", nullptr, 0, 0);
	reponse(O, 200, "{\"choices\":[{\"message\":{\"content\":[{\"type\":\"thinking\",\"thinking\":[]},{\"type\":\"text\",\"text\":\"o\"},"
			"{\"type\":\"text\",\"text\":\"k\"}]}}]}", "ok", nullptr, 0, 0);
	reponse(O, 200, "{\"choices\":[{\"message\":{\"content\":\"\"},\"finish_reason\":\"length\"}]}", nullptr, "tout dépensé", 0, 0);
	reponse(O, 200, "{\"choices\":[{\"message\":{\"content\":null,\"refusal\":\"non\"}}]}", nullptr, "refusé de répondre", 0, 0);
	reponse(O, 200, "{\"choices\":[]}", nullptr, "illisible", 0, 0);
	reponse(O, 200, "<html>", nullptr, "illisible", 0, 0);
	reponse(O, 302, "", nullptr, "HTTP 302", 0, 0);
	reponse(O, 401, "{\"detail\":\"Unauthorized\"}", nullptr, "HTTP 401 : Unauthorized", 0, 0);
	reponse(O, 404, "{\"error\":\"model not found\"}", nullptr, "HTTP 404 : model not found", 0, 0);
	reponse(O, 400, "{\"error\":{\"message\":\"a\\nb\"}}", nullptr, "HTTP 400 : a b", 0, 0);
	reponse(O, 200, "{\"choices\":[{\"message\":{\"content\":\"x\"}}],\"usage\":{\"prompt_tokens\":-5,\"completion_tokens\":99999999999}}",
		"x", nullptr, 0, INT32_MAX);
	vide(A, "{\"model\":\"m-1\",\"content\":[],\"stop_reason\":\"max_tokens\",\"usage\":{\"input_tokens\":900,\"output_tokens\":2000}}",
	     "tout dépensé", "m-1", 900, 2000);
	vide(A, "{\"content\":[{\"type\":\"text\",\"text\":\" \\n\"}],\"stop_reason\":\"refusal\",\"usage\":{\"input_tokens\":9,\"output_tokens\":1}}",
	     "refusé de répondre", "modele-demande", 9, 1);
	vide(A, "{\"content\":[],\"usage\":{}}", "réponse vide du fournisseur", "modele-demande", 0, 0);
	vide(O, "{\"model\":\"m-2\",\"choices\":[{\"message\":{\"content\":\"\"},\"finish_reason\":\"length\"}],"
		"\"usage\":{\"prompt_tokens\":7,\"completion_tokens\":8000}}",
	     "tout dépensé", "m-2", 7, 8000);
	vide(O, "{\"choices\":[{\"message\":{\"content\":null,\"refusal\":\"non\"}}]}", "refusé de répondre", "modele-demande", 0, 0);
}

static void masquage(void)
{
	static const char CLE[] = "cle-factice-0123456789";
	static const struct {
		const char *e, *s;
	} cas[] = {
		{"clé cle-factice-0123456789 refusée", "clé [clé] refusée"},
		{"Incorrect API key provided: sk-fict****WXYZ.", "Incorrect API key provided: [clé]."},
		{"AIzaFactice_00-11 et sk-ant-factice", "[clé] et [clé]"},
		{"risk-based, sk-, un mot", "risk-based, sk-, un mot"},
		{"", ""},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_ai_masquer(cas[i].e, strlen(cas[i].e), CLE, &b);
		mh_buf_putc(&b, '\0');
		if (strcmp(b.data, cas[i].s) != 0)
			fprintf(stderr, "« %s » → « %s »\n", cas[i].e, b.data);
		CHECK(!strcmp(b.data, cas[i].s));
		mh_buf_free(&b);
	}
}

static void liste(const char *id, int st, const char *body, mh_ai_essai attendu, size_t n, const char *propose)
{
	json_t *m;
	char p[MH_AI_MODELE_MAX + 1];
	mh_ai_essai e = mh_ai_lire_modeles(de(id), st, body, strlen(body), &m, p);
	if (e != attendu || json_array_size(m) != n || strcmp(p, propose) != 0)
		fprintf(stderr, "liste « %.80s » → %s, %zu, « %s »\n", body, mh_ai_essai_code(e), json_array_size(m), p);
	CHECK(e == attendu && json_array_size(m) == n && !strcmp(p, propose));
	CHECK((m != nullptr) == (e == MH_AI_ESSAI_OK));
	json_decref(m);
}

static void modeles(void)
{
	liste("anthropic", 200,
	      "{\"data\":[{\"id\":\"claude-opus-5-6\",\"display_name\":\"Opus\"},{\"id\":\"claude-sonnet-5-6\",\"display_name\":\"S\"}]}",
	      MH_AI_ESSAI_OK, 2, "claude-sonnet-5-6");
	/* les modèles qui ne conversent pas sont écartés ; doublons retirés */
	liste("openai", 200,
	      "{\"data\":[{\"id\":\"whisper-1\"},{\"id\":\"text-embedding-3-small\"},{\"id\":\"gpt-4.1-mini\"},{\"id\":\"gpt-4.1-mini\"},"
	      "{\"id\":\"gpt-4o-audio-preview\"},{\"id\":\"gpt-4.1\"}]}",
	      MH_AI_ESSAI_OK, 2, "gpt-4.1-mini");
	/* rien de connu dans la liste : aucun choix n'est proposé, aucun nom n'est inventé */
	liste("openai", 200, "{\"data\":[{\"id\":\"nouveau-a\"},{\"id\":\"nouveau-b\"}]}", MH_AI_ESSAI_OK, 2, "");
	liste("mistral", 200,
	      "{\"data\":[{\"id\":\"mistral-large-latest\",\"capabilities\":{\"completion_chat\":true}},"
	      "{\"id\":\"autre\",\"capabilities\":{\"completion_chat\":false}},{\"id\":\"b\"}]}",
	      MH_AI_ESSAI_OK, 2, "mistral-large-latest");
	liste("reseau", 200, "{\"data\":[{\"id\":\"llama3.2:3b\"}]}", MH_AI_ESSAI_OK, 1, "llama3.2:3b");
	liste("reseau", 200, "{\"data\":[{\"id\":\"a b\"},{\"id\":\"../x\"},{\"id\":5},{}]}", MH_AI_ESSAI_OK, 0, "");
	liste("compatible", 200, "[{\"id\":\"x/y\"}]", MH_AI_ESSAI_OK, 1, "x/y");
	liste("openai", 401, "{}", MH_AI_ESSAI_CLE_REFUSEE, 0, "");
	liste("openai", 403, "{}", MH_AI_ESSAI_CLE_REFUSEE, 0, "");
	liste("mistral", 402, "{}", MH_AI_ESSAI_SOLDE, 0, "");
	liste("mistral", 429, "{}", MH_AI_ESSAI_LIMITE, 0, "");
	liste("compatible", 404, "{}", MH_AI_ESSAI_LISTE_ABSENTE, 0, "");
	liste("compatible", 503, "{}", MH_AI_ESSAI_INJOIGNABLE, 0, "");
	liste("compatible", 302, "", MH_AI_ESSAI_ILLISIBLE, 0, "");
	liste("compatible", 200, "<html>", MH_AI_ESSAI_ILLISIBLE, 0, "");
	/* au plus 500 modèles */
	json_t *a = json_array();
	for (int i = 0; i < 700; i++) {
		char id[32];
		snprintf(id, sizeof id, "m-%d", i);
		json_array_append_new(a, json_pack("{s:s}", "id", id));
	}
	char *s = json_dumps(a, 0);
	liste("compatible", 200, s, MH_AI_ESSAI_OK, MH_AI_MODELES_MAX, "");
	free(s);
	json_decref(a);
	char long_[MH_AI_MODELE_MAX + 2];
	memset(long_, 'a', sizeof long_);
	CHECK(mh_ai_modele_valide(long_, MH_AI_MODELE_MAX) && !mh_ai_modele_valide(long_, MH_AI_MODELE_MAX + 1));
	CHECK(!mh_ai_modele_valide("a\0b", 3) && !mh_ai_modele_valide("", 0) && !mh_ai_modele_valide("/a", 2));
}

static bool proche(double a, double b)
{
	return a - b < 1e-9 && b - a < 1e-9;
}

static void prix(void)
{
	double i = 0, o = 0;
	CHECK(mh_ai_prix("anthropic", "claude-sonnet-5-5", 0, &i, &o) && proche(i, 2) && proche(o, 10));
	CHECK(mh_ai_prix("anthropic", "claude-haiku-4-5-20251001", 0, &i, &o) && proche(i, 1) && proche(o, 5));
	CHECK(mh_ai_prix("anthropic", "claude-haiku-5-5", 100000, &i, &o) && proche(i, 0.10));
	CHECK(mh_ai_prix("anthropic", "claude-haiku-5-5", 100001, &i, &o) && proche(i, 0.50) && proche(o, 2.50));
	/* jamais de prix deviné : modèle nouveau, autre fournisseur, IA locale */
	CHECK(!mh_ai_prix("anthropic", "claude-sonnet-6", 0, &i, &o));
	CHECK(!mh_ai_prix("anthropic", "claude-sonnet-5-55", 0, &i, &o));
	CHECK(!mh_ai_prix("compatible", "claude-sonnet-5-5", 0, &i, &o));
	CHECK(!mh_ai_prix("openai", "gpt-4.1", 0, &i, &o) && !mh_ai_prix(nullptr, "x", 0, &i, &o));
}

int main(void)
{
	table();
	corps();
	reponses();
	masquage();
	modeles();
	prix();
	printf("test_ai_fournisseurs : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
