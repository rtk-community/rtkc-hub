// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Point d'entrée du caster : lit et vérifie la configuration et les fichiers qu'elle nomme
// (sourcetable, identifiants, blocklist, filtres), puis sert (étape 3 : NTRIP en clair), ou
// s'arrête après la vérification (--check) ou le résumé (--resume, --yaml-seul) ; --schema écrit
// le schéma des réglages et s'arrête.
//
// Codes de sortie : 0 configuration valide, ou arrêt normal du service ; 1 configuration
// invalide ou service impossible à démarrer ; 2 mauvaise utilisation.

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "commun/version.h"
#include "config/config.h"
#include "config/fichiers.h"
#include "config/schema.h"
#include "ntrip/service.h"
#include "table/filtre.h"


static void afficher_erreur(const char *chemin, const struct erreur *err)
{
	if (err->ligne > 0 && err->colonne > 0) {
		fprintf(stderr, "%s:%lu:%lu: erreur : %s\n", chemin, err->ligne, err->colonne, err->texte);
	} else if (err->ligne > 0) {
		fprintf(stderr, "%s:%lu: erreur : %s\n", chemin, err->ligne, err->texte);
	} else {
		fprintf(stderr, "%s: erreur : %s\n", chemin, err->texte);
	}
}

// Entrée, sortie et sortie d'erreur fermées au lancement (« 2>&- », lanceur négligent) : rouvertes
// sur /dev/null. Sinon le premier fichier ou la première connexion prendrait leur numéro, et ce
// qui est écrit sur la sortie d'erreur irait dans un journal ou chez un client.
static void proteger_descripteurs(void)
{
	for (int fd = 0; fd <= 2; fd++) {
		if (fcntl(fd, F_GETFD) < 0 && errno == EBADF) {
			int n = open("/dev/null", O_RDWR); // le plus petit numéro libre : `fd`
			if (n > 2) {
				(void)close(n); // jamais : les numéros plus petits sont pris
			}
		}
	}
}

static void usage(FILE *f)
{
	fprintf(f,
		"Utilisation : caster -c FICHIER [--check | --resume] [--yaml-seul]\n"
		"              caster --schema\n"
		"  -c FICHIER   configuration (caster.yaml) ; sans autre option : servir\n"
		"  --check      vérifier la configuration et les fichiers qu'elle nomme, puis s'arrêter\n"
		"  --resume     afficher un résumé de la configuration (sans secret), puis s'arrêter\n"
		"  --yaml-seul  ne pas lire les fichiers nommés (sourcetable, *.auth, blocklist, filtres) ;\n"
		"               implique --resume sans --check\n"
		"  --schema     écrire le schéma des réglages (JSON) sur la sortie standard, puis s'arrêter\n"
		"  --version    version\n"
		"  -h, --help   cette aide\n"
		"Signaux : SIGHUP recharge la configuration et ses fichiers ; SIGTERM, SIGINT arrêtent.\n");
}

int main(int argc, char **argv) // nodiscard: non, point d'entrée du programme
{
	proteger_descripteurs();
	// Réglages globaux des bibliothèques, avant tout autre usage (table/filtre.h).
	filtre_initialiser();

	const char *chemin = nullptr;
	bool verifier_seulement = false;
	bool yaml_seul = false;
	bool resume = false;

	for (int k = 1; k < argc; k++) {
		const char *a = argv[k];
		if (strcmp(a, "-c") == 0) {
			if (k + 1 >= argc) {
				fprintf(stderr, "caster : « -c » demande un nom de fichier\n");
				usage(stderr);
				return 2;
			}
			if (chemin != nullptr) {
				fprintf(stderr, "caster : « -c » donné deux fois\n");
				return 2;
			}
			chemin = argv[++k];
		} else if (strcmp(a, "--check") == 0) {
			verifier_seulement = true;
		} else if (strcmp(a, "--resume") == 0) {
			resume = true;
		} else if (strcmp(a, "--yaml-seul") == 0) {
			yaml_seul = true;
		} else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
			usage(stdout);
			return 0;
		} else if (strcmp(a, "--schema") == 0) {
			// Schéma des réglages pour le back-office (docs/contrats/caster-yaml.md) ; seul.
			if (argc != 2) {
				(void)fprintf(stderr, "caster : « --schema » s'emploie seul\n");
				usage(stderr);
				return 2;
			}
			struct erreur err;
			if (!schema_ecrire(stdout, &err) || fflush(stdout) != 0) {
				(void)fprintf(stderr, "caster : %s\n", err.texte[0] != '\0' ? err.texte : "écriture impossible");
				return 1;
			}
			return 0;
		} else if (strcmp(a, "--version") == 0) {
			printf("%s %s\n", CASTER_NOM, CASTER_VERSION);
			return 0;
		} else {
			fprintf(stderr, "caster : option inconnue « %s »\n", a);
			usage(stderr);
			return 2;
		}
	}
	if (chemin == nullptr) {
		fprintf(stderr, "caster : fichier de configuration manquant (-c FICHIER)\n");
		usage(stderr);
		return 2;
	}
	if (!verifier_seulement && !resume && !yaml_seul) {
		// Service : SIGHUP, SIGTERM et SIGINT bloqués jusqu'à ce que leurs gestionnaires soient
		// en place (service_executer les débloque) ; un signal reçu pendant le démarrage, même
		// après l'ouverture des écoutes, attend, puis recharge ou arrête proprement. --check,
		// --resume et --yaml-seul gardent l'action par défaut : interrompus tout de suite.
		sigset_t bloques;
		sigemptyset(&bloques);
		sigaddset(&bloques, SIGHUP);
		sigaddset(&bloques, SIGTERM);
		sigaddset(&bloques, SIGINT);
		(void)sigprocmask(SIG_BLOCK, &bloques, nullptr);
	}

	struct caster_config cfg;
	struct erreur err;
	if (!config_lire_fichier(chemin, &cfg, &err)) {
		afficher_erreur(chemin, &err);
		fprintf(stderr, "caster : configuration invalide\n");
		return 1;
	}
	for (size_t k = 0; k < cfg.nb_avertissements; k++) {
		fprintf(stderr, "%s: avertissement : %s\n", chemin, cfg.avertissements[k]);
	}
	struct caster_fichiers fichiers = {};
	if (!yaml_seul) {
		char *en_cause = nullptr;
		if (!fichiers_charger(chemin, &cfg, &fichiers, &en_cause, &err)) {
			afficher_erreur(en_cause != nullptr ? en_cause : chemin, &err);
			fprintf(stderr, "caster : configuration invalide\n");
			free(en_cause);
			config_liberer(&cfg);
			return 1;
		}
		(void)fichiers_avertissements(&fichiers, stderr);
	}
	if (verifier_seulement) {
		printf("%s : configuration valide%s\n", chemin, yaml_seul ? " (caster.yaml seul)" : "");
	} else if (resume || yaml_seul) {
		printf("Configuration %s :\n", chemin);
		config_resumer(&cfg, stdout);
		fichiers_resumer(&fichiers, stdout);
	} else {
		return service_executer(chemin, &cfg, &fichiers);
	}
	fichiers_liberer(&fichiers);
	config_liberer(&cfg);
	return 0;
}
