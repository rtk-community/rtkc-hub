// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la partie sans réseau de caster-nats (src/nats/relais.c) : configuration (TLS
// seulement, clés obligatoires, clé inconnue), contrôle des messages et sujet NATS, file bornée
// (les plus anciens jetés), fichier des identifiants (forme, droits). Mot de passe d'essai
// visiblement factice.

#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "harnais.h"
#include "nats/relais.h"

#define BASE "socket: evt/prise\nname: essai\nurl: tls://127.0.0.1:4222\nca_file: ca.pem\n"

[[nodiscard]] static bool lire(const char *texte, struct relais_config *c, struct erreur *err)
{
	return relais_config_lire_texte(texte, strlen(texte), c, err);
}

static void refuse(const char *texte, const char *fragment)
{
	struct relais_config c;
	struct erreur err;
	VERIFIE(!lire(texte, &c, &err));
	VERIFIE(c.socket == nullptr && c.url == nullptr); // rien de gardé
	VERIFIE(strstr(err.texte, fragment) != nullptr);
	if (strstr(err.texte, fragment) == nullptr) {
		printf("   message : %s\n", err.texte);
	}
}

static void essai_configuration(void)
{
	struct relais_config c;
	struct erreur err;
	VERIFIE(lire(BASE, &c, &err));
	VERIFIE_CHAINES(c.socket, "evt/prise");
	VERIFIE_CHAINES(c.name, "essai");
	VERIFIE_CHAINES(c.url, "tls://127.0.0.1:4222");
	VERIFIE_CHAINES(c.ca_file, "ca.pem");
	VERIFIE(c.credentials_file == nullptr && c.cert_file == nullptr);
	VERIFIE_ENTIERS(c.queue_max, RELAIS_FILE_DEFAUT);
	relais_config_liberer(&c);
	VERIFIE(lire(BASE "credentials_file: nats.auth\ncert_file: c.pem\nkey_file: c.key\nqueue_max: 5\n", &c, &err));
	VERIFIE_CHAINES(c.credentials_file, "nats.auth");
	VERIFIE_ENTIERS(c.queue_max, 5);
	relais_config_liberer(&c);
	VERIFIE(lire("socket: p\nname: n\nurl: tls://nats.exemple.invalid:4443\nca_file: a\n", &c, &err));
	relais_config_liberer(&c);
	VERIFIE(lire("socket: p\nname: n\nurl: tls://[::1]:4222\nca_file: a\n", &c, &err));
	relais_config_liberer(&c);

	refuse("socket: p\nname: n\nurl: nats://127.0.0.1:4222\nca_file: a\n", "TLS seulement");
	refuse("socket: p\nname: n\nurl: tls://u:mdp-factice@127.0.0.1:4222\nca_file: a\n", "sans identifiants");
	refuse("socket: p\nname: n\nurl: tls://127.0.0.1\nca_file: a\n", "tls://hôte:port");
	refuse("socket: p\nname: n\nurl: tls://127.0.0.1:0\nca_file: a\n", "tls://hôte:port");
	refuse("socket: p\nname: n\nurl: tls://127.0.0.1:65536\nca_file: a\n", "tls://hôte:port");
	refuse("socket: p\nname: n\nurl: tls://127.0.0.1:+42\nca_file: a\n", "tls://hôte:port");
	refuse("socket: p\nname: n\nurl: tls://a:1,tls://b:2\nca_file: a\n", "tls://hôte:port");
	refuse("socket: p\nname: n\nurl: tls://h/x:1\nca_file: a\n", "tls://hôte:port");
	refuse("socket: p\nname: n\nurl: tls://:4222\nca_file: a\n", "tls://hôte:port");
	refuse("socket: p\nname: n\nurl: tls://127.0.0.1:4222\n", "obligatoires");
	refuse("name: n\nurl: tls://127.0.0.1:4222\nca_file: a\n", "obligatoires");
	refuse(BASE "inconnue: 1\n", "clé inconnue « inconnue »");
	refuse(BASE "queue_max: 0\n", "queue_max");
	refuse(BASE "queue_max: 100001\n", "queue_max");
	refuse(BASE "queue_max: x\n", "queue_max");
	refuse(BASE "cert_file: c.pem\n", "vont ensemble");
	refuse(BASE "key_file: c.key\n", "vont ensemble");
	refuse("socket: p\nname: Majuscule\nurl: tls://127.0.0.1:4222\nca_file: a\n", "« name »");
	refuse(BASE "ca_file: b\n", "double");
	refuse(BASE "socket: x\n", "double"); // clé en double : refusée par le lecteur YAML
	refuse("socket:\nname: n\nurl: tls://127.0.0.1:4222\nca_file: a\n", "texte non vide");
	refuse("- a\n", "correspondance");
	// La valeur d'une clé n'est jamais recopiée dans le message.
	refuse("socket: p\nname: n\nurl: nats://secret-factice:4222\nca_file: a\n", "TLS");
	struct relais_config c2;
	VERIFIE(!lire("socket: p\nname: n\nurl: nats://secret-factice:4222\nca_file: a\n", &c2, &err));
	VERIFIE(strstr(err.texte, "secret-factice") == nullptr);
}

static void essai_sujets(void)
{
	char s[RELAIS_SUJET_MAX];
	const char *m = "{\"v\":1,\"type\":\"rover.connect\",\"caster\":\"essai\",\"seq\":1}";
	VERIFIE(relais_sujet(m, strlen(m), "essai", s) == RELAIS_OK);
	VERIFIE_CHAINES(s, "caster.essai.rover.connect");
	static const char *const TYPES[] = {"source.up",   "source.down", "rover.connect",   "rover.disconnect",
					    "acces.refus", "acces.ban",	  "acces.unban",     "config.revision",
					    "alerte",      "rovers.totaux"};
	for (size_t k = 0; k < sizeof TYPES / sizeof TYPES[0]; k++) {
		char t[128];
		snprintf(t, sizeof t, "{\"type\":\"%s\",\"caster\":\"abcdefghijklmnopqrstuvwxyz012345\"}", TYPES[k]);
		VERIFIE(relais_sujet(t, strlen(t), "abcdefghijklmnopqrstuvwxyz012345", s) == RELAIS_OK);
		VERIFIE(strlen(s) < RELAIS_SUJET_MAX && strncmp(s, "caster.abcdefghijklmnopqrstuvwxyz012345.", 40) == 0);
	}
	const char *autre = "{\"type\":\"alerte\",\"caster\":\"autre\"}";
	VERIFIE(relais_sujet(autre, strlen(autre), "essai", s) == RELAIS_AUTRE_NOM && s[0] == '\0');
	const char *sans = "{\"type\":\"alerte\"}";
	VERIFIE(relais_sujet(sans, strlen(sans), "essai", s) == RELAIS_AUTRE_NOM);
	const char *type = "{\"type\":\"alerte.>\",\"caster\":\"essai\"}";
	VERIFIE(relais_sujet(type, strlen(type), "essai", s) == RELAIS_TYPE);
	const char *nombre = "{\"type\":7,\"caster\":\"essai\"}";
	VERIFIE(relais_sujet(nombre, strlen(nombre), "essai", s) == RELAIS_TYPE);
	const char *double_ = "{\"type\":\"alerte\",\"caster\":\"essai\",\"caster\":\"autre\"}";
	VERIFIE(relais_sujet(double_, strlen(double_), "essai", s) == RELAIS_ILLISIBLE); // clés en double
	VERIFIE(relais_sujet("[1]", 3, "essai", s) == RELAIS_ILLISIBLE);
	VERIFIE(relais_sujet("{", 1, "essai", s) == RELAIS_ILLISIBLE);
	VERIFIE(relais_sujet("", 0, "essai", s) == RELAIS_ILLISIBLE);
	char gros[RELAIS_MESSAGE_MAX + 2];
	memset(gros, ' ', sizeof gros);
	gros[0] = '{';
	gros[sizeof gros - 1] = '}';
	VERIFIE(relais_sujet(gros, sizeof gros, "essai", s) == RELAIS_TROP_GROS);
	VERIFIE(relais_sujet(gros, RELAIS_MESSAGE_MAX + 1, "essai", s) == RELAIS_TROP_GROS);
	VERIFIE_CHAINES(relais_nom_verdict(RELAIS_TYPE), "unknown type");
}

static void essai_file(void)
{
	struct relais_file f;
	VERIFIE(!relais_file_init(&f, 0));
	VERIFIE(relais_file_init(&f, 3));
	VERIFIE(relais_file_tete(&f) == nullptr);
	char t[8];
	for (int k = 0; k < 10; k++) {
		snprintf(t, sizeof t, "m%d", k);
		VERIFIE(relais_file_ajouter(&f, "caster.e.alerte", t, strlen(t)));
	}
	VERIFIE_ENTIERS(f.nb, 3);
	VERIFIE_ENTIERS(f.jetes, 7);
	for (int k = 7; k < 10; k++) {
		const struct relais_element *e = relais_file_tete(&f);
		snprintf(t, sizeof t, "m%d", k);
		VERIFIE(e != nullptr && e->n == strlen(t) && memcmp(e->octets, t, e->n) == 0);
		VERIFIE(e != nullptr && strcmp(e->sujet, "caster.e.alerte") == 0);
		relais_file_retirer(&f);
	}
	VERIFIE(relais_file_tete(&f) == nullptr);
	relais_file_retirer(&f); // vide : sans effet
	char gros[RELAIS_MESSAGE_MAX + 1] = {};
	VERIFIE(!relais_file_ajouter(&f, "s", gros, sizeof gros));
	VERIFIE(relais_file_ajouter(&f, "s", gros, RELAIS_MESSAGE_MAX));
	VERIFIE(relais_file_ajouter(&f, "s", gros, 0));
	relais_file_liberer(&f); // libère ce qui reste

	// Prendre, remettre en tête (publication ratée), file pleine entre-temps.
	VERIFIE(relais_file_init(&f, 2));
	VERIFIE(relais_file_prendre(&f) == nullptr);
	VERIFIE(relais_file_ajouter(&f, "s", "a", 1));
	VERIFIE(relais_file_ajouter(&f, "s", "b", 1));
	struct relais_element *e = relais_file_prendre(&f);
	VERIFIE(e != nullptr && e->octets[0] == 'a' && f.nb == 1);
	relais_file_remettre(&f, e); // de nouveau en tête, ordre gardé
	const struct relais_element *t0 = relais_file_tete(&f);
	VERIFIE(f.nb == 2 && t0 != nullptr && t0->octets[0] == 'a');
	e = relais_file_prendre(&f);
	VERIFIE(relais_file_ajouter(&f, "s", "c", 1)); // pleine pendant la publication
	uint64_t avant = f.jetes;
	relais_file_remettre(&f, e);                  // le plus ancien : jeté, compté
	VERIFIE_ENTIERS(f.jetes, avant + 1);
	t0 = relais_file_tete(&f);
	VERIFIE(f.nb == 2 && t0 != nullptr && t0->octets[0] == 'b');
	relais_file_remettre(&f, nullptr);
	relais_file_liberer(&f);
}

static void essai_identifiants(void)
{
	char *u;
	char *p;
	struct erreur err;
	VERIFIE(relais_identifiants_lire_texte("essai:mdp-factice\n", 18, &u, &p, &err));
	VERIFIE_CHAINES(u, "essai");
	VERIFIE_CHAINES(p, "mdp-factice");
	relais_identifiants_liberer(u, p);
	VERIFIE(relais_identifiants_lire_texte("essai:a:b", 9, &u, &p, &err)); // « : » dans le mot de passe
	VERIFIE_CHAINES(p, "a:b");
	relais_identifiants_liberer(u, p);
	VERIFIE(!relais_identifiants_lire_texte("essai", 5, &u, &p, &err));
	VERIFIE(u == nullptr && p == nullptr);
	VERIFIE(!relais_identifiants_lire_texte(":mdp", 4, &u, &p, &err));
	VERIFIE(!relais_identifiants_lire_texte("essai:", 6, &u, &p, &err));
	VERIFIE(!relais_identifiants_lire_texte("essai:mdp\r\n", 11, &u, &p, &err));
	VERIFIE(!relais_identifiants_lire_texte("a:b\nc:d\n", 8, &u, &p, &err));
	VERIFIE(!relais_identifiants_lire_texte("", 0, &u, &p, &err));
	VERIFIE(strstr(err.texte, "mdp") == nullptr);

	char d[] = "/tmp/caster-essai-relais-XXXXXX";
	VERIFIE(mkdtemp(d) != nullptr);
	char f[128];
	snprintf(f, sizeof f, "%s/nats.auth", d);
	int fd = open(f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	VERIFIE(fd >= 0);
	if (fd >= 0) {
		VERIFIE(write(fd, "essai:mdp-factice\n", 18) == 18);
		close(fd);
	}
	VERIFIE(relais_identifiants_lire(f, &u, &p, &err));
	relais_identifiants_liberer(u, p);
	VERIFIE(chmod(f, 0640) == 0);
	VERIFIE(!relais_identifiants_lire(f, &u, &p, &err));
	VERIFIE(strstr(err.texte, "0600") != nullptr);
	VERIFIE(unlink(f) == 0);
	VERIFIE(!relais_identifiants_lire(f, &u, &p, &err)); // absent
	VERIFIE(!relais_identifiants_lire(d, &u, &p, &err)); // dossier
	VERIFIE(rmdir(d) == 0);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_configuration);
	ESSAI(essai_sujets);
	ESSAI(essai_file);
	ESSAI(essai_identifiants);
	return harnais_bilan();
}
