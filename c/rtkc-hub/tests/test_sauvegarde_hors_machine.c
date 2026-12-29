/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Sauvegardes seulement sur ce serveur (src/host.c, mh_host_hors_machine ; propre au hub C) :
 * l'alerte « host:backup:offsite » se lève quand aucune copie hors machine n'est réglée, quand
 * aucune n'a encore réussi ou quand la dernière est plus vieille que le seuil (72 h par défaut,
 * réglable par offsite_max_hours, écrit par deploy/host/rtkc-hub-backup.sh) ; elle se ferme quand
 * la copie est récente ; rien ne change quand l'inventaire ne dit rien de la sauvegarde.
 */
#include <stdio.h>
#include <string.h>

#include <jansson.h>

#include "host.h"

static int checks, failures;
#define CHECK(c)                                                                          \
	do {                                                                              \
		checks++;                                                                 \
		if (!(c)) {                                                               \
			failures++;                                                       \
			fprintf(stderr, "%s:%d : échec : %s\n", __FILE__, __LINE__, #c); \
		}                                                                         \
	} while (0)

/* 2026-12-22T12:00:00Z */
static const int64_t MAINTENANT = (int64_t)1797940800 * 1000000000;

/* Évalue l'inventaire écrit en JSON ; rend le résultat, copie le message dans `msg`. */
static int eval(const char *inventaire, char *msg, size_t n)
{
	json_error_t e;
	json_t *v = inventaire ? json_loads(inventaire, JSON_DECODE_ANY, &e) : nullptr;
	mh_buf m;
	mh_buf_init(&m, 0);
	int r = mh_host_hors_machine(v, MAINTENANT, &m);
	/* Toute alerte commence par le bouton de Vigie, le moyen le plus simple. */
	static const char BOUTON[] = "Dans Vigie, Système › Sauvegarde et restauration, cliquer « Sauvegarder sur mon ordinateur »";
	CHECK(r != MH_HORS_MACHINE_ALERTE || (m.data && !strncmp(m.data, BOUTON, sizeof BOUTON - 1)));
	snprintf(msg, n, "%s", m.data ? m.data : "");
	mh_buf_free(&m);
	json_decref(v);
	return r;
}

static bool contient(const char *s, const char *t)
{
	return strstr(s, t) != nullptr;
}

int main(void)
{
	char m[4096];

	/* Rien à dire : pas d'inventaire, inventaire sans clé « backup » (ancien agent, essais). */
	CHECK(eval(nullptr, m, sizeof m) == MH_HORS_MACHINE_INCONNU);
	CHECK(eval("[]", m, sizeof m) == MH_HORS_MACHINE_INCONNU);
	CHECK(eval("{}", m, sizeof m) == MH_HORS_MACHINE_INCONNU);
	CHECK(eval("{\"hostname\": \"essai\"}", m, sizeof m) == MH_HORS_MACHINE_INCONNU);

	/* Le script n'a jamais tourné (data/host/backup.json absent : null dans l'inventaire). */
	CHECK(eval("{\"backup\": null}", m, sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(contient(m, "n'existent que sur ce serveur") && contient(m, "jamais tourné") && contient(m, "Que faire"));
	CHECK(contient(m, "BACKUP_REMOTE") && contient(m, "recipients.txt"));
	CHECK(eval("{\"backup\": \"texte\"}", m, sizeof m) == MH_HORS_MACHINE_ALERTE);

	/* Non configurée (pas de clé age). */
	CHECK(eval("{\"backup\": {\"configured\": false}}", m, sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(contient(m, "n'est pas configurée") && contient(m, "recipients.txt") && contient(m, "BACKUP_DIR_OFFSITE=1"));
	CHECK(eval("{\"backup\": {}}", m, sizeof m) == MH_HORS_MACHINE_ALERTE);

	/* Configurée, archive sur ce serveur seulement (copie locale ou clé USB) : aucune copie hors machine. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": true, \"at_utc\": \"2026-12-22T03:15:00Z\", \"remote\": false,"
		   " \"local\": true, \"offsite_configured\": false, \"offsite_at_utc\": null}}",
		   m, sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(contient(m, "aucune copie hors machine n'est réglée") && contient(m, "clé USB"));
	/* Même chose avec un état écrit par un script d'avant les champs offsite_*. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": true, \"at_utc\": \"2026-12-22T03:15:00Z\", \"remote\": false}}",
		   m, sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": false, \"error\": \"archive ou chiffrement\"}}", m,
		   sizeof m) == MH_HORS_MACHINE_ALERTE);

	/* Réglée mais jamais réussie (dépôt injoignable dès le premier envoi). */
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": false, \"error\": \"envoi vers essai:depot\","
		   " \"offsite_configured\": true, \"offsite_at_utc\": null}}",
		   m, sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(contient(m, "n'a encore réussi") && contient(m, "journalctl -u rtkc-hub-backup"));
	/* Une date illisible ne vaut pas une copie. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"offsite_configured\": true, \"offsite_at_utc\": \"hier\"}}", m,
		   sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(contient(m, "n'a encore réussi"));

	/* Copie hors machine récente : alerte fermée. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": true, \"offsite_configured\": true,"
		   " \"offsite_at_utc\": \"2026-12-22T03:15:00Z\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_OK);
	/* Dernière tentative en échec mais copie hors machine d'hier encore dans le seuil : pas d'alerte
	 * hors machine (l'échec a sa propre suggestion « Sauvegarde chiffrée »). */
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": false, \"offsite_configured\": true,"
		   " \"offsite_at_utc\": \"2026-12-21T03:15:00Z\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_OK);
	/* Script d'avant offsite_at_utc : dernière sauvegarde réussie et envoyée au dépôt. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": true, \"remote\": true, \"at_utc\": \"2026-12-22T03:15:00Z\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_OK);
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": true, \"remote\": true, \"at_utc\": \"2026-12-18T03:15:00Z\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_ALERTE);
	/* Réglée sur le disque d'une autre machine (BACKUP_DIR_OFFSITE=1), sans dépôt rclone. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"ok\": true, \"remote\": false, \"offsite_configured\": true,"
		   " \"offsite_at_utc\": \"2026-12-22T03:15:00+01:00\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_OK);

	/* Seuil : 72 h par défaut, à la nanoseconde (> 72 h). */
	CHECK(eval("{\"backup\": {\"configured\": true, \"offsite_at_utc\": \"2026-12-19T12:00:00Z\"}}", m, sizeof m) ==
	      MH_HORS_MACHINE_OK);
	CHECK(eval("{\"backup\": {\"configured\": true, \"offsite_at_utc\": \"2026-12-19T11:59:59.999999999Z\"}}", m,
		   sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(contient(m, "19/12/2026 11:59 UTC") && contient(m, "plus de 72 h") &&
	      contient(m, "BACKUP_OFFSITE_MAX_HOURS"));
	/* Seuil réglé (offsite_max_hours) : 24 h. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"offsite_max_hours\": 24, \"offsite_at_utc\": \"2026-12-21T11:00:00Z\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_ALERTE);
	CHECK(contient(m, "plus de 24 h"));
	CHECK(eval("{\"backup\": {\"configured\": true, \"offsite_max_hours\": 24, \"offsite_at_utc\": \"2026-12-21T13:00:00Z\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_OK);
	/* Seuil réglé à une semaine. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"offsite_max_hours\": 168, \"offsite_at_utc\": \"2026-12-16T13:00:00Z\"}}",
		   m, sizeof m) == MH_HORS_MACHINE_OK);
	/* Seuils hors bornes ou de mauvais type : défaut de 72 h (jamais d'alerte éteinte par un seuil faux). */
	static const char *const FAUX[] = {"0", "-5", "8761", "1e9", "\"48\"", "true", "null", "24.5"};
	for (size_t i = 0; i < sizeof FAUX / sizeof FAUX[0]; i++) {
		char inv[256];
		snprintf(inv, sizeof inv,
			 "{\"backup\": {\"configured\": true, \"offsite_max_hours\": %s, \"offsite_at_utc\": \"2026-12-19T11:00:00Z\"}}",
			 FAUX[i]);
		CHECK(eval(inv, m, sizeof m) == MH_HORS_MACHINE_ALERTE);
		CHECK(contient(m, "plus de 72 h"));
		snprintf(inv, sizeof inv,
			 "{\"backup\": {\"configured\": true, \"offsite_max_hours\": %s, \"offsite_at_utc\": \"2026-12-20T13:00:00Z\"}}",
			 FAUX[i]);
		CHECK(eval(inv, m, sizeof m) == MH_HORS_MACHINE_OK);
	}
	/* Date dans le futur (horloge de l'hôte en avance) : copie récente. */
	CHECK(eval("{\"backup\": {\"configured\": true, \"offsite_at_utc\": \"2027-01-01T00:00:00Z\"}}", m, sizeof m) ==
	      MH_HORS_MACHINE_OK);

	printf("test_sauvegarde_hors_machine : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
