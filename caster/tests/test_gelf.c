// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la sortie GELF des événements (src/evt/gelf.c ; docs/extensions/historique-gelf.md
// § 2) : adresse de la clé events_gelf, message GELF 1.1 tiré d'un événement (champs, niveaux,
// ASCII seul, borne de taille à l'octet près), envoi UDP réel sur 127.0.0.1, rien n'attend.

#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <fcntl.h>
#include <jansson.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "evt/gelf.h"
#include "harnais.h"

// Événement du contrat (evenements.md § 6, avec des clés factices).
static const char EVT_ROVER[] =
	"{\"v\":1,\"type\":\"rover.connect\",\"caster\":\"essai\",\"instance\":\"0123456789abcdef\",\"seq\":42,"
	"\"heure\":\"2026-12-01T10:00:00.123Z\",\"source_module\":\"ntrip\",\"reason_code\":\"rover_abonne\","
	"\"connexion\":7,\"montage\":\"BASE1\",\"protocole\":\"ntrip2\",\"adresse\":"
	"\"7db054c4a216821261558fe529298e5d33a8d3d5e54d420de5d3d52d8bd79521\",\"cle\":\"20261201\",\"preuve\":"
	"\"a2013d471d48a1bcbcf5793441fb8440543c7eabd904d142a7bd66bdb241453a\"}";

static void essai_adresses(void)
{
	struct sockaddr_storage sa;
	socklen_t lg;
	VERIFIE(gelf_adresse_lire("127.0.0.1:12201", &sa, &lg));
	VERIFIE(sa.ss_family == AF_INET && lg == sizeof(struct sockaddr_in));
	VERIFIE(ntohs(((struct sockaddr_in *)&sa)->sin_port) == 12201);
	VERIFIE(gelf_adresse_lire("[::1]:1", &sa, &lg));
	VERIFIE(sa.ss_family == AF_INET6 && lg == sizeof(struct sockaddr_in6));
	VERIFIE(ntohs(((struct sockaddr_in6 *)&sa)->sin6_port) == 1);
	VERIFIE(gelf_adresse_lire("[2001:db8::1]:65535", &sa, &lg));
	VERIFIE(gelf_adresse_lire("192.0.2.1:00080", &sa, &lg));
	static const char *const FAUSSES[] = {
		"", "127.0.0.1", "127.0.0.1:", "127.0.0.1:0", "127.0.0.1:65536", "127.0.0.1:123456", "127.0.0.1:+1",
		"127.0.0.1:-1", "127.0.0.1:12 ", " 127.0.0.1:1", ":12201", "localhost:12201", "graylog.invalid:12201",
		"::1:12201", "[::1]12201", "[::1]:", "[::1", "[127.0.0.1]:1", "1.2.3:1", "256.0.0.1:1", "[::1]:1x",
		"0x7f.0.0.1:1",
		"[0000:0000:0000:0000:0000:0000:0000:0000:0000:0000:0000:0000:0000]:1", // 64 octets et plus
	};
	for (size_t k = 0; k < sizeof FAUSSES / sizeof FAUSSES[0]; k++) {
		bool lu = gelf_adresse_lire(FAUSSES[k], &sa, &lg);
		if (lu) {
			(void)fprintf(stderr, "adresse admise à tort : « %s »\n", FAUSSES[k]);
		}
		VERIFIE(!lu);
	}
}

[[nodiscard]] static json_t *lire_json(const char *t, size_t n)
{
	json_error_t e;
	json_t *j = json_loadb(t, n, JSON_REJECT_DUPLICATES, &e);
	VERIFIE(j != nullptr && json_is_object(j));
	return j;
}

static void essai_message(void)
{
	char m[GELF_TAILLE_MAX];
	size_t lg;
	VERIFIE(gelf_construire(EVT_ROVER, strlen(EVT_ROVER), "essai", 1764849600123, m, sizeof m, &lg));
	VERIFIE(lg > 0 && lg < sizeof m);
	// Champs obligatoires de GELF 1.1 en tête, puis l'événement champ par champ, dans son ordre.
	const char *debut = "{\"version\":\"1.1\",\"host\":\"essai\",\"short_message\":\"rover.connect rover_abonne\","
			    "\"timestamp\":1764849600.123,\"level\":6,\"_v\":1,\"_type\":\"rover.connect\","
			    "\"_caster\":\"essai\",";
	VERIFIE(lg > strlen(debut) && strncmp(m, debut, strlen(debut)) == 0);
	json_t *j = lire_json(m, lg);
	if (j != nullptr) {
		VERIFIE_CHAINES(json_string_value(json_object_get(j, "_montage")), "BASE1");
		VERIFIE(json_integer_value(json_object_get(j, "_connexion")) == 7);
		VERIFIE(json_integer_value(json_object_get(j, "_seq")) == 42);
		VERIFIE(json_object_get(j, "montage") == nullptr && json_object_get(j, "_id") == nullptr);
		VERIFIE_ENTIERS(json_object_size(j), 5 + 14); // 5 champs GELF, 14 de l'événement
		json_decref(j);
	}
	VERIFIE(memchr(m, '\n', lg) == nullptr);
}

static void essai_niveaux_et_types(void)
{
	char m[GELF_TAILLE_MAX + 1];
	size_t lg = 0;
	const char *alerte = "{\"type\":\"alerte\",\"reason_code\":\"memoire\",\"nombre\":3}";
	VERIFIE(gelf_construire(alerte, strlen(alerte), "c", 0, m, GELF_TAILLE_MAX, &lg));
	m[lg] = '\0'; // le message n'a pas d'octet nul
	VERIFIE(strstr(m, "\"level\":4,") != nullptr && strstr(m, "\"timestamp\":0.0,") != nullptr);
	const char *refus = "{\"type\":\"acces.refus\",\"reason_code\":\"mot_de_passe_faux\"}";
	VERIFIE(gelf_construire(refus, strlen(refus), "c", 0, m, GELF_TAILLE_MAX, &lg));
	m[lg] = '\0'; // le message n'a pas d'octet nul
	VERIFIE(strstr(m, "\"level\":5,") != nullptr);
	const char *ban = "{\"type\":\"acces.ban\",\"reason_code\":\"echecs_repetes\"}";
	VERIFIE(gelf_construire(ban, strlen(ban), "c", 0, m, GELF_TAILLE_MAX, &lg));
	m[lg] = '\0'; // le message n'a pas d'octet nul
	VERIFIE(strstr(m, "\"level\":5,") != nullptr);
	// Booléen : 0 ou 1 ; liste : textes joints ; texte non ASCII : « \u00XX » (ASCII seul).
	const char *up = "{\"type\":\"source.up\",\"reason_code\":\"source_acceptee\",\"chunked\":true,\"montage\":"
			 "\"B\\u00e9\",\"fichiers_gardes\":[\"sourcetable\",\"blocklist\"],\"vide\":[],\"x\":null,"
			 "\"o\":{\"a\":1},\"id\":5}";
	VERIFIE(gelf_construire(up, strlen(up), "c", 1000, m, GELF_TAILLE_MAX, &lg));
	m[lg] = '\0'; // le message n'a pas d'octet nul
	VERIFIE(strstr(m, "\"_chunked\":1") != nullptr);
	VERIFIE(strstr(m, "\"_montage\":\"B\\u00E9\"") != nullptr);
	VERIFIE(strstr(m, "\"_fichiers_gardes\":\"sourcetable,blocklist\"") != nullptr);
	VERIFIE(strstr(m, "\"_vide\":\"\"") != nullptr);
	VERIFIE(strstr(m, "\"_x\"") == nullptr && strstr(m, "\"_o\"") == nullptr && strstr(m, "\"_id\"") == nullptr);
	VERIFIE(strstr(m, "\"timestamp\":1.0,") != nullptr);
	for (size_t k = 0; k < lg; k++) {
		VERIFIE((unsigned char)m[k] >= 0x20 && (unsigned char)m[k] < 0x7F);
	}
	const char *faux = "{\"type\":\"source.up\",\"reason_code\":\"s\",\"fichiers_gardes\":[1]}";
	VERIFIE(gelf_construire(faux, strlen(faux), "c", 0, m, GELF_TAILLE_MAX, &lg));
	m[lg] = '\0'; // le message n'a pas d'octet nul
	VERIFIE(strstr(m, "_fichiers_gardes") == nullptr);
}

static void essai_refus(void)
{
	char m[GELF_TAILLE_MAX];
	size_t lg = 9;
	static const char *const MAUVAIS[] = {
		"", "{", "[]", "{\"type\":\"a\"}", "{\"reason_code\":\"r\"}", "{\"type\":1,\"reason_code\":\"r\"}",
		"{\"type\":\"a\",\"reason_code\":\"r\",\"type\":\"b\"}", // clé en double
	};
	for (size_t k = 0; k < sizeof MAUVAIS / sizeof MAUVAIS[0]; k++) {
		VERIFIE(!gelf_construire(MAUVAIS[k], strlen(MAUVAIS[k]), "c", 0, m, sizeof m, &lg));
		VERIFIE_ENTIERS(lg, 0);
	}
	// Hôte qui n'est pas de l'UTF-8 : refusé (jamais un JSON invalide).
	VERIFIE(!gelf_construire(EVT_ROVER, strlen(EVT_ROVER), "\xff", 0, m, sizeof m, &lg));
}

// Borne de taille à l'octet près ; au-delà de GELF_TAILLE_MAX, le message est refusé.
static void essai_taille(void)
{
	char m[GELF_TAILLE_MAX];
	size_t lg;
	VERIFIE(gelf_construire(EVT_ROVER, strlen(EVT_ROVER), "essai", 5, m, sizeof m, &lg));
	size_t juste = lg;
	char n[GELF_TAILLE_MAX];
	VERIFIE(gelf_construire(EVT_ROVER, strlen(EVT_ROVER), "essai", 5, n, juste, &lg));
	VERIFIE_ENTIERS(lg, juste);
	VERIFIE(memcmp(m, n, juste) == 0);
	VERIFIE(!gelf_construire(EVT_ROVER, strlen(EVT_ROVER), "essai", 5, n, juste - 1, &lg));
	// Événement de 9 000 octets (jamais produit par le caster, borné à 2 048) : refusé.
	static char gros[9100];
	int r = snprintf(gros, sizeof gros, "{\"type\":\"alerte\",\"reason_code\":\"r\",\"t\":\"%09000d\"}", 0);
	VERIFIE(r > 9000 && (size_t)r < sizeof gros);
	VERIFIE(!gelf_construire(gros, (size_t)r, "essai", 5, m, sizeof m, &lg));
}

static void essai_envoi(void)
{
	int r = socket(AF_INET, SOCK_DGRAM, 0);
	VERIFIE(r >= 0);
	if (r < 0) {
		return;
	}
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t la = sizeof a;
	VERIFIE(bind(r, (struct sockaddr *)&a, sizeof a) == 0);
	VERIFIE(getsockname(r, (struct sockaddr *)&a, &la) == 0);
	char adresse[32];
	snprintf(adresse, sizeof adresse, "127.0.0.1:%u", (unsigned)ntohs(a.sin_port));
	struct gelf g;
	struct erreur err;
	VERIFIE(gelf_ouvrir(&g, adresse, &err));
	VERIFIE(gelf_envoyer(&g, EVT_ROVER, strlen(EVT_ROVER), "essai", 1764849600123));
	VERIFIE(!gelf_envoyer(&g, "{", 1, "essai", 0)); // illisible : jeté, compté
	VERIFIE(g.envoyes == 1 && g.jetes == 1);
	char attendu[GELF_TAILLE_MAX];
	size_t lg;
	VERIFIE(gelf_construire(EVT_ROVER, strlen(EVT_ROVER), "essai", 1764849600123, attendu, sizeof attendu, &lg));
	char recu[GELF_TAILLE_MAX + 1];
	ssize_t n = recv(r, recu, sizeof recu, 0);
	VERIFIE(n == (ssize_t)lg && memcmp(recu, attendu, lg) == 0);
	// Personne n'écoute plus : l'envoi ne bloque pas, le service n'est jamais arrêté (le message
	// part ou est jeté ; un ICMP éventuel ne rend pas la socket inutilisable).
	close(r);
	for (int k = 0; k < 3; k++) {
		(void)gelf_envoyer(&g, EVT_ROVER, strlen(EVT_ROVER), "essai", 0);
	}
	VERIFIE(g.envoyes + g.jetes == 5);
	gelf_fermer(&g);
	VERIFIE(g.fd == -1);
	VERIFIE(!gelf_envoyer(&g, EVT_ROVER, strlen(EVT_ROVER), "essai", 0)); // fermée : jeté
	VERIFIE(!gelf_ouvrir(&g, "localhost:12201", &err));
	VERIFIE(erreur_presente(&err));
	VERIFIE(g.fd == -1);
	gelf_fermer(&g);
	// IPv6 : socket ouverte (envoi non vérifié : ::1 peut manquer dans un conteneur).
	if (gelf_ouvrir(&g, "[::1]:9", &err)) {
		gelf_fermer(&g);
	}
}

// File d'envoi pleine : rien n'attend, les messages en trop sont jetés et comptés.
static void essai_file_pleine(void)
{
	int r = socket(AF_INET, SOCK_DGRAM, 0);
	VERIFIE(r >= 0);
	if (r < 0) {
		return;
	}
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t la = sizeof a;
	int petit = 1;
	(void)setsockopt(r, SOL_SOCKET, SO_RCVBUF, &petit, sizeof petit);
	VERIFIE(bind(r, (struct sockaddr *)&a, sizeof a) == 0);
	VERIFIE(getsockname(r, (struct sockaddr *)&a, &la) == 0);
	char adresse[32];
	snprintf(adresse, sizeof adresse, "127.0.0.1:%u", (unsigned)ntohs(a.sin_port));
	struct gelf g;
	struct erreur err;
	VERIFIE(gelf_ouvrir(&g, adresse, &err));
	(void)setsockopt(g.fd, SOL_SOCKET, SO_SNDBUF, &petit, sizeof petit);
	// Socket non bloquante : un envoi ne peut pas attendre une file pleine.
	int drapeaux = fcntl(g.fd, F_GETFL);
	VERIFIE(drapeaux >= 0 && (drapeaux & O_NONBLOCK) != 0);
	struct timespec t0;
	struct timespec t1;
	VERIFIE(clock_gettime(CLOCK_MONOTONIC, &t0) == 0);
	for (int k = 0; k < 20000; k++) {
		(void)gelf_envoyer(&g, EVT_ROVER, strlen(EVT_ROVER), "essai", 0);
	}
	VERIFIE(clock_gettime(CLOCK_MONOTONIC, &t1) == 0);
	VERIFIE(g.envoyes + g.jetes == 20000);
	// Rien n'attend le lecteur, qui ne lit rien : la boucle rend la main vite (sous valgrind
	// compris ; un envoi bloquant ne finirait jamais).
	double s = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
	VERIFIE(s < 20.0);
	gelf_fermer(&g);
	close(r);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_adresses);
	ESSAI(essai_message);
	ESSAI(essai_niveaux_et_types);
	ESSAI(essai_refus);
	ESSAI(essai_taille);
	ESSAI(essai_envoi);
	ESSAI(essai_file_pleine);
	return harnais_bilan();
}
