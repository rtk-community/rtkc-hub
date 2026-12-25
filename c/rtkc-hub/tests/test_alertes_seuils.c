/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page Vigie « Alertes › Seuils et escalade », parties pures (propres au hub C) :
 *  - src/alertes_seuils.c : seuils d'alerte réglés par l'environnement (valeur d'origine, valeur en
 *    vigueur, variable hors bornes ramenée à la borne, variable illisible dite illisible) ;
 *  - src/alertes_escalade.c : réglage de l'escalade (éteinte d'origine, lecture stricte), règle
 *    « alerte due », texte du message.
 * « --table » : écrit la table des seuils, une ligne par seuil (lue par
 * tools/essai_alertes_seuils_table.py, qui la compare aux sources).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alertes_escalade.h"
#include "alertes_seuils.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* ------------------------------------------------------------------ seuils */

typedef struct {
	const char *k, *v;
} paire;

static const char *chercher(void *ctx, const char *k)
{
	for (const paire *p = ctx; p->k; p++)
		if (!strcmp(p->k, k))
			return p->v;
	return nullptr;
}

static const mh_seuil_env *seuil(const char *groupe, const char *id)
{
	const mh_seuil_env *t;
	size_t n = mh_seuils_env_table(&t);
	for (size_t i = 0; i < n; i++)
		if (!strcmp(t[i].groupe, groupe) && !strcmp(t[i].id, id))
			return &t[i];
	return nullptr;
}

static const json_t *ligne(const json_t *doc, const char *groupe, const char *id)
{
	size_t i;
	json_t *o;
	json_array_foreach (json_object_get(doc, "items"), i, o)
		if (!strcmp(json_string_value(json_object_get(o, "group")), groupe) &&
		    !strcmp(json_string_value(json_object_get(o, "id")), id))
			return o;
	return nullptr;
}

static bool vaut(const json_t *o, double valeur, const char *etat)
{
	return o && json_is_real(json_object_get(o, "value")) && json_real_value(json_object_get(o, "value")) == valeur &&
	       !strcmp(json_string_value(json_object_get(o, "state")), etat);
}

static void seuils(void)
{
	const mh_seuil_env *t;
	CHECK(mh_seuils_env_table(&t) == 30);
	const mh_seuil_env *lat = seuil("controle", "latency_warn_ms"), *sats = seuil("controle", "min_sats"),
			   *apres = seuil("controle", "raise_after");
	CHECK(lat && sats && apres);
	if (!lat || !sats || !apres)
		return;
	uint64_t v = 0;
	/* absente, vide ou blanche : valeur d'origine */
	CHECK(mh_seuil_controle_lire(lat, nullptr, &v) == MH_SEUIL_ORIGINE && v == 2000);
	CHECK(mh_seuil_controle_lire(lat, "", &v) == MH_SEUIL_ORIGINE && v == 2000);
	CHECK(mh_seuil_controle_lire(lat, " \t ", &v) == MH_SEUIL_ORIGINE && v == 2000);
	/* lue telle quelle, espaces et « + » permis */
	CHECK(mh_seuil_controle_lire(lat, "3500", &v) == MH_SEUIL_REGLE && v == 3500);
	CHECK(mh_seuil_controle_lire(lat, " +3500 ", &v) == MH_SEUIL_REGLE && v == 3500);
	/* égale à la valeur d'origine (docker-compose.yml la donne toujours) : personne n'y a touché */
	CHECK(mh_seuil_controle_lire(lat, "2000", &v) == MH_SEUIL_ORIGINE && v == 2000);
	CHECK(mh_seuil_controle_lire(sats, " +8", &v) == MH_SEUIL_ORIGINE && v == 8);
	/* hors bornes : ramenée à la borne, et dit */
	CHECK(mh_seuil_controle_lire(lat, "5", &v) == MH_SEUIL_BORNE && v == 100);
	CHECK(mh_seuil_controle_lire(lat, "999999999", &v) == MH_SEUIL_BORNE && v == 600000);
	CHECK(mh_seuil_controle_lire(sats, "0", &v) == MH_SEUIL_REGLE && v == 0);
	CHECK(mh_seuil_controle_lire(sats, "201", &v) == MH_SEUIL_BORNE && v == 200);
	CHECK(mh_seuil_controle_lire(apres, "0", &v) == MH_SEUIL_BORNE && v == 1);
	/* pas un entier : illisible */
	CHECK(mh_seuil_controle_lire(lat, "deux", &v) == MH_SEUIL_ILLISIBLE);
	CHECK(mh_seuil_controle_lire(lat, "-5", &v) == MH_SEUIL_ILLISIBLE);
	CHECK(mh_seuil_controle_lire(lat, "2000.5", &v) == MH_SEUIL_ILLISIBLE);
	CHECK(mh_seuil_controle_lire(lat, "+", &v) == MH_SEUIL_ILLISIBLE);
	CHECK(mh_seuil_controle_lire(lat, "99999999999999999999999", &v) == MH_SEUIL_ILLISIBLE);

	/* Document : rien de réglé → tout à la valeur d'origine. */
	mh_seuils_flux origine = {60, 2000.0, 0.05};
	paire vide[] = {{nullptr, nullptr}};
	json_t *d = mh_seuils_env_json(&origine, chercher, vide);
	CHECK(d && json_array_size(json_object_get(d, "items")) == 30);
	if (d) {
		CHECK(vaut(ligne(d, "flux", "silent_after_s"), 60, "default"));
		CHECK(vaut(ligne(d, "flux", "latency_warn_ms"), 2000, "default"));
		CHECK(vaut(ligne(d, "flux", "position_warn_m"), 0.05, "default"));
		CHECK(vaut(ligne(d, "controle", "first_frame_warn_ms"), 5000, "default"));
		CHECK(vaut(ligne(d, "controle", "latency_warn_ms"), 2000, "default"));
		CHECK(vaut(ligne(d, "controle", "min_sats"), 8, "default"));
		CHECK(vaut(ligne(d, "controle", "raise_after"), 3, "default"));
		CHECK(vaut(ligne(d, "controle", "resolve_after"), 2, "default"));
		CHECK(vaut(ligne(d, "controle", "crc_ratio_warn"), 0.01, "fixed"));
		CHECK(vaut(ligne(d, "flux", "crc_ratio_warn"), 0.01, "fixed"));
		CHECK(vaut(ligne(d, "flux", "score_min"), 50, "fixed"));
		CHECK(vaut(ligne(d, "surveillance", "offline_min_s"), 600, "fixed"));
		CHECK(vaut(ligne(d, "serveur", "cert_crit_days"), 7, "fixed"));
		CHECK(vaut(ligne(d, "serveur", "offsite_backup_h"), 72, "fixed"));
		CHECK(vaut(ligne(d, "flux", "bench_spread_m"), 0.05, "fixed"));
		const json_t *o = ligne(d, "controle", "min_sats");
		CHECK(o && !strcmp(json_string_value(json_object_get(o, "variable")), "SERVICE_PROBE_MIN_SATS") &&
		      json_real_value(json_object_get(o, "min")) == 0 && json_real_value(json_object_get(o, "max")) == 200 &&
		      json_real_value(json_object_get(o, "default")) == 8);
		/* les seuils « flux » n'ont pas de bornes */
		CHECK(!json_object_get(ligne(d, "flux", "silent_after_s"), "min"));
		json_decref(d);
	}
	/* Document : valeurs réglées, une hors bornes, une illisible. Les deux « latence » ne se mêlent pas. */
	mh_seuils_flux regle = {120, 1500.0, 0.05};
	paire env[] = {{"SERVICE_PROBE_LATENCY_MS", "4000"},
		       {"SERVICE_PROBE_MIN_SATS", "500"},
		       {"SERVICE_PROBE_RAISE_AFTER", "trois"},
		       {"ALERT_LATENCY_MS", "9999"}, /* jamais relue ici : la valeur vient du programme */
		       {nullptr, nullptr}};
	d = mh_seuils_env_json(&regle, chercher, env);
	CHECK(d != nullptr);
	if (d) {
		CHECK(vaut(ligne(d, "flux", "silent_after_s"), 120, "set"));
		CHECK(vaut(ligne(d, "flux", "latency_warn_ms"), 1500, "set"));
		CHECK(vaut(ligne(d, "flux", "position_warn_m"), 0.05, "default"));
		CHECK(vaut(ligne(d, "controle", "latency_warn_ms"), 4000, "set"));
		CHECK(vaut(ligne(d, "controle", "min_sats"), 200, "clamped"));
		const json_t *o = ligne(d, "controle", "raise_after");
		CHECK(o && json_is_null(json_object_get(o, "value")) &&
		      !strcmp(json_string_value(json_object_get(o, "state")), "unreadable"));
		CHECK(vaut(ligne(d, "controle", "resolve_after"), 2, "default"));
		json_decref(d);
	}
	/* Installation Docker à laquelle personne n'a touché : les cinq variables sont là, avec la valeur
	 * d'origine ; tout est dit « valeur d'origine ». */
	paire docker[] = {{"SERVICE_PROBE_FIRST_FRAME_MS", "5000"}, {"SERVICE_PROBE_LATENCY_MS", "2000"},
			  {"SERVICE_PROBE_MIN_SATS", "8"},	    {"SERVICE_PROBE_RAISE_AFTER", "3"},
			  {"SERVICE_PROBE_RESOLVE_AFTER", "2"},	    {nullptr, nullptr}};
	d = mh_seuils_env_json(&origine, chercher, docker);
	CHECK(d != nullptr);
	size_t reglees = 0, i;
	json_t *o;
	json_array_foreach (json_object_get(d, "items"), i, o)
		reglees += !strcmp(json_string_value(json_object_get(o, "state")), "set");
	CHECK(reglees == 0);
	json_decref(d);
	/* Sans fonction de lecture : valeurs d'origine. */
	d = mh_seuils_env_json(&origine, nullptr, nullptr);
	CHECK(d && vaut(ligne(d, "controle", "min_sats"), 8, "default"));
	json_decref(d);
}

/* ------------------------------------------------------------------ escalade */

static bool lit(const char *s, mh_escalade *e)
{
	return mh_escalade_lire(s, strlen(s), false, e);
}

static mh_escalade reglage(bool on, int32_t delai, bool crit, const char *courriel, const char *webhook)
{
	mh_escalade e;
	mh_escalade_defaut(&e);
	e.enabled = on;
	e.delai_min = delai;
	e.critiques_seules = crit;
	snprintf(e.courriel, sizeof e.courriel, "%s", courriel);
	snprintf(e.webhook, sizeof e.webhook, "%s", webhook);
	return e;
}

static void escalade(void)
{
	mh_escalade e;
	/* D'origine : éteinte, 30 minutes, critiques seulement, personne. */
	mh_escalade_defaut(&e);
	CHECK(!e.enabled && e.delai_min == 30 && e.critiques_seules && !*e.courriel && !*e.webhook);
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_OK);
	/* Éteinte : jamais due, quoi qu'il arrive. */
	CHECK(!mh_escalade_due(&e, "critical", false, false, false, 86400));

	/* Adresses */
	CHECK(mh_escalade_courriel_valide("astreinte@exemple.org"));
	CHECK(!mh_escalade_courriel_valide(""));
	CHECK(!mh_escalade_courriel_valide("astreinte"));
	CHECK(!mh_escalade_courriel_valide("@exemple.org"));
	CHECK(!mh_escalade_courriel_valide("astreinte@"));
	CHECK(!mh_escalade_courriel_valide("a@b@c"));
	CHECK(!mh_escalade_courriel_valide("a b@exemple.org"));
	CHECK(!mh_escalade_courriel_valide("a@exemple.org\r\nBcc: x@exemple.org")); /* pas d'en-tête glissé */
	/* Adresses que l'envoi refuse (mail.c) : elles seraient réglées, et aucun courriel ne partirait. */
	static const char *const JAMAIS_ENVOYEES[] = {"prénom@exemple.org", "nuit@exemple,org",	  "a..b@exemple.org",
						      "x@exemple.org.",	    "x@exemple..org",	  ".x@exemple.org",
						      "x@-exemple.org",	    "Nuit<x@exemple.org>", "<x@exemple.org>"};
	for (size_t i = 0; i < sizeof JAMAIS_ENVOYEES / sizeof JAMAIS_ENVOYEES[0]; i++) {
		if (mh_escalade_courriel_valide(JAMAIS_ENVOYEES[i]))
			fprintf(stderr, "acceptée à tort : %s\n", JAMAIS_ENVOYEES[i]);
		CHECK(!mh_escalade_courriel_valide(JAMAIS_ENVOYEES[i]));
	}
	/* Longueur : 254 octets passent, 255 non (partie locale de 64 octets, étiquettes de 63 au plus). */
	char long_[400];
	memset(long_, 'a', sizeof long_);
	long_[64] = '@';
	long_[65 + 63] = long_[65 + 63 + 64] = '.';
	long_[254] = 0;
	CHECK(strlen(long_) == 254 && mh_escalade_courriel_valide(long_));
	memcpy(long_ + 254, "a", 2);
	CHECK(strlen(long_) == 255 && !mh_escalade_courriel_valide(long_));
	memset(long_, 'a', 65);
	memcpy(long_ + 65, "@b.c", 5);
	CHECK(!mh_escalade_courriel_valide(long_)); /* partie locale de 65 octets : l'envoi la refuse */
	CHECK(mh_escalade_webhook_valide("https://passerelle.exemple.org/sms?cle=1", false));
	/* http:// : le texte des alertes partirait en clair ; permis seulement avec ALERT_WEBHOOK_PRIVE=1 */
	CHECK(!mh_escalade_webhook_valide("http://127.0.0.1:8099/x", false));
	CHECK(mh_escalade_webhook_valide("http://127.0.0.1:8099/x", true)); /* la forme seulement : le filtre des adresses est à l'envoi */
	CHECK(!mh_escalade_webhook_valide("ftp://exemple.org/", true));
	CHECK(!mh_escalade_webhook_valide("", false));
	CHECK(!mh_escalade_webhook_valide("ftp://exemple.org/", false));
	CHECK(!mh_escalade_webhook_valide("https://", false));
	CHECK(!mh_escalade_webhook_valide("https:///chemin", false));
	CHECK(!mh_escalade_webhook_valide("https://exemple.org/a b", false));
	CHECK(!mh_escalade_webhook_valide("javascript:alert(1)", false));

	/* Contrôle du réglage */
	e = reglage(true, 30, true, "", "");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_REFUS_SANS_DESTINATAIRE);
	e = reglage(false, 30, true, "", "");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_OK); /* éteinte : aucun destinataire exigé */
	e = reglage(true, 4, true, "a@b.c", "");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_REFUS_DELAI);
	e = reglage(true, 1441, true, "a@b.c", "");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_REFUS_DELAI);
	e = reglage(true, 5, true, "a@b.c", "");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_OK);
	e = reglage(true, 1440, true, "", "https://x.exemple/");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_OK);
	e = reglage(false, 30, true, "pas une adresse", "");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_REFUS_COURRIEL);
	e = reglage(false, 30, true, "", "exemple.org");
	CHECK(mh_escalade_valider(&e, false) == MH_ESC_REFUS_WEBHOOK);
	for (int r = MH_ESC_REFUS_DELAI; r <= MH_ESC_REFUS_SANS_DESTINATAIRE; r++)
		CHECK(strstr(mh_escalade_refus_texte((mh_escalade_refus)r), "escalade des alertes") != nullptr);

	/* Lecture stricte de la valeur en base ; aller-retour avec la valeur écrite. */
	e = reglage(true, 45, false, "astreinte@exemple.org", "https://x.exemple/h");
	json_t *val = mh_escalade_valeur(&e);
	char *txt = val ? json_dumps(val, JSON_COMPACT) : nullptr;
	mh_escalade lu;
	CHECK(txt && lit(txt, &lu) && lu.enabled && lu.delai_min == 45 && !lu.critiques_seules &&
	      !strcmp(lu.courriel, "astreinte@exemple.org") && !strcmp(lu.webhook, "https://x.exemple/h"));
	free(txt);
	json_decref(val);
	static const char *const ILLISIBLES[] = {
		"",
		"null",
		"true",
		"[]",
		"{}",
		"{\"enabled\": true}",
		/* allumée sans destinataire */
		"{\"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": \"\", \"webhook\": \"\"}",
		/* délai hors bornes, ou pas un entier */
		"{\"enabled\": true, \"delay_min\": 1, \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\"}",
		"{\"enabled\": true, \"delay_min\": 30.5, \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\"}",
		"{\"enabled\": true, \"delay_min\": \"30\", \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\"}",
		/* booléen écrit autrement */
		"{\"enabled\": 1, \"delay_min\": 30, \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\"}",
		"{\"enabled\": \"true\", \"delay_min\": 30, \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\"}",
		/* champ en trop, champ manquant, champ en double */
		"{\"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\", \"x\": 1}",
		"{\"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": \"a@b.c\"}",
		"{\"enabled\": false, \"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\"}",
		/* adresses refusées */
		"{\"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": \"sans arobase\", \"webhook\": \"\"}",
		"{\"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": \"\", \"webhook\": \"exemple.org\"}",
		"{\"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": null, \"webhook\": \"\"}",
		/* texte après la valeur */
		"{\"enabled\": true, \"delay_min\": 30, \"critical_only\": true, \"email\": \"a@b.c\", \"webhook\": \"\"} x",
	};
	for (size_t i = 0; i < sizeof ILLISIBLES / sizeof ILLISIBLES[0]; i++) {
		lu = reglage(true, 99, false, "reste@exemple.org", "https://reste.exemple/");
		bool ok = lit(ILLISIBLES[i], &lu);
		if (ok)
			fprintf(stderr, "lu à tort : %s\n", ILLISIBLES[i]);
		/* illisible : éteinte, et rien ne reste de ce qui précédait */
		CHECK(!ok && !lu.enabled && lu.delai_min == 30 && lu.critiques_seules && !*lu.courriel && !*lu.webhook);
	}
	/* Éteinte et sans destinataire : lisible (c'est ce que l'interface écrit en éteignant). */
	CHECK(lit("{\"enabled\": false, \"delay_min\": 30, \"critical_only\": true, \"email\": \"\", \"webhook\": \"\"}", &lu) &&
	      !lu.enabled);

	/* Règle « due » */
	e = reglage(true, 30, true, "astreinte@exemple.org", "");
	CHECK(!mh_escalade_due(&e, "critical", false, false, false, 30 * 60 - 1)); /* trop tôt */
	CHECK(mh_escalade_due(&e, "critical", false, false, false, 30 * 60));      /* à l'heure */
	CHECK(mh_escalade_due(&e, "critical", false, false, false, 86400));
	CHECK(!mh_escalade_due(&e, "critical", true, false, false, 86400));  /* résolue */
	CHECK(!mh_escalade_due(&e, "critical", false, true, false, 86400));  /* quelqu'un a répondu */
	CHECK(!mh_escalade_due(&e, "critical", false, false, true, 86400));  /* déjà escaladée */
	CHECK(!mh_escalade_due(&e, "warning", false, false, false, 86400));  /* critiques seulement */
	CHECK(!mh_escalade_due(&e, "info", false, false, false, 86400));
	CHECK(!mh_escalade_due(&e, "", false, false, false, 86400));
	e.critiques_seules = false;
	CHECK(mh_escalade_due(&e, "warning", false, false, false, 30 * 60));
	CHECK(mh_escalade_due(&e, "critical", false, false, false, 30 * 60));
	CHECK(!mh_escalade_due(&e, "info", false, false, false, 86400)); /* jamais « info » */
	CHECK(!mh_escalade_due(&e, "autre", false, false, false, 86400));
	e.enabled = false;
	CHECK(!mh_escalade_due(&e, "critical", false, false, false, 86400)); /* éteinte */
	e = reglage(true, 30, true, "", ""); /* réglage refusé (personne à prévenir) : jamais due */
	CHECK(!mh_escalade_due(&e, "critical", false, false, false, 86400));
	e = reglage(true, 1440, true, "", "https://x.exemple/");
	CHECK(!mh_escalade_due(&e, "critical", false, false, false, 1440 * 60 - 1));
	CHECK(mh_escalade_due(&e, "critical", false, false, false, 1440 * 60));

	/* Un message au plus toutes les 5 minutes, réussi ou non. */
	CHECK(mh_escalade_permis(0, 1));
	CHECK(!mh_escalade_permis(1000, 1000 + 5 * 60 * 1000 - 1));
	CHECK(mh_escalade_permis(1000, 1000 + 5 * 60 * 1000));

	/* Texte du message */
	mh_escalade_alerte une[1] = {{"critical", "caster", nullptr, "caster injoignable", 31 * 60 + 5, 31 * 60 + 5}};
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_escalade_texte(une, 1, 30, &b);
	mh_buf_putc(&b, 0);
	CHECK(!mh_buf_failed(&b) &&
	      !strcmp(b.data, "Hub de RTK Community — escalade : 1 alerte sans réponse depuis plus de 30 min\n"
			      "🔴 caster : caster injoignable (ouverte depuis 31 min)"));
	mh_buf_free(&b);
	/* Alerte montée : le message dit depuis quand elle est à ce niveau, et depuis quand elle est ouverte. */
	mh_escalade_alerte montee[2] = {{"critical", "caster", nullptr, "x", 151 * 60, 31 * 60},
					{"warning", "caster", nullptr, "y", 151 * 60, 32 * 60}};
	mh_buf_init(&b, 0);
	mh_escalade_texte(montee, 2, 30, &b);
	mh_buf_putc(&b, 0);
	CHECK(!mh_buf_failed(&b) &&
	      strstr(b.data, " : x (critique depuis 31 min, ouverte depuis 151 min)") != nullptr &&
	      strstr(b.data, " : y (avertissement depuis 32 min, ouverte depuis 151 min)") != nullptr);
	mh_buf_free(&b);
	mh_escalade_alerte v[13];
	for (size_t i = 0; i < 13; i++)
		v[i] = (mh_escalade_alerte){i ? "warning" : "critical", "surveillance", "BASE1", "hors ligne", 3600, 3600};
	mh_buf_init(&b, 0);
	mh_escalade_texte(v, 13, 45, &b);
	mh_buf_putc(&b, 0);
	CHECK(!mh_buf_failed(&b));
	if (!mh_buf_failed(&b)) {
		CHECK(strstr(b.data, "13 alertes sans réponse depuis plus de 45 min") != nullptr);
		CHECK(strstr(b.data, "\n🔴 surveillance [BASE1] : hors ligne (ouverte depuis 60 min)") != nullptr);
		CHECK(strstr(b.data, "\n🟠 surveillance [BASE1] : hors ligne (ouverte depuis 60 min)") != nullptr);
		size_t lignes = 0;
		for (const char *p = b.data; (p = strchr(p, '\n')) != nullptr; p++)
			lignes++;
		CHECK(lignes == 11); /* 10 alertes détaillées et la ligne « … et 3 autres » */
		CHECK(strstr(b.data, "\n… et 3 autres") != nullptr && !strstr(b.data, "autres\n"));
	}
	mh_buf_free(&b);
	mh_buf_init(&b, 0);
	mh_escalade_texte(v, 11, 45, &b);
	mh_buf_putc(&b, 0);
	CHECK(!mh_buf_failed(&b) && strstr(b.data, "\n… et 1 autre") != nullptr && !strstr(b.data, "autres"));
	mh_buf_free(&b);
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--table")) {
		const mh_seuil_env *t;
		size_t n = mh_seuils_env_table(&t);
		for (size_t i = 0; i < n; i++)
			printf("%s %s %s %.17g %d %.17g %.17g\n", t[i].groupe, t[i].id, *t[i].variable ? t[i].variable : "-",
			       t[i].origine, t[i].borne ? 1 : 0, t[i].min, t[i].max);
		return 0;
	}
	seuils();
	escalade();
	printf("test_alertes_seuils : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
