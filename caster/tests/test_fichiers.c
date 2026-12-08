// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du chargement des fichiers nommés par caster.yaml (config/fichiers.c) sur les jeux
// complets connus : banc et jeux fabriqués pour ce dépôt (tests/donnees/fabriquees/). À lancer depuis la racine du dépôt.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "commun/fichier.h"
#include "config/config.h"
#include "config/fichiers.h"
#include "harnais.h"
#include "table/filtre.h"

#define FAB "tests/donnees/fabriquees/"

static void essai_chemins(void)
{
	static const struct {
		const char *config;
		const char *nom;
		const char *attendu;
	} CAS[] = {
		{ "banc/config/rtkc/caster.yaml", "source.auth", "banc/config/rtkc/source.auth" },
		{ "/etc/rtkc/caster.yaml", "generated/blocklist", "/etc/rtkc/generated/blocklist" },
		{ "/etc/rtkc/caster.yaml", "/var/lib/x.auth", "/var/lib/x.auth" },
		{ "caster.yaml", "source.auth", "source.auth" },
		{ "./caster.yaml", "../st.dat", "./../st.dat" },
		{ "/caster.yaml", "a", "/a" },
	};
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		char *c = fichier_chemin(CAS[k].config, CAS[k].nom);
		VERIFIE_CHAINES(c, CAS[k].attendu);
		free(c);
	}
}

// Configuration du banc, ports substitués comme le fait banc.py.
static void essai_banc(void)
{
	size_t n;
	char *gabarit = harnais_lire_fichier("banc/config/rtkc/caster.yaml", &n);
	if (gabarit == nullptr) {
		return;
	}
	char texte[4096];
	size_t p = 0;
	for (size_t i = 0; i < n && p + 8 < sizeof texte;) {
		static const struct {
			const char *motif;
			const char *valeur;
		} PORTS[] = { { "@PORT@", "24100" }, { "@ADMPORT@", "24101" }, { "@PROXYPORT@", "24102" }, { "@AUX1@", "24103" } };
		bool remplace = false;
		for (size_t k = 0; k < 4; k++) {
			size_t l = strlen(PORTS[k].motif);
			if (i + l <= n && memcmp(gabarit + i, PORTS[k].motif, l) == 0) {
				memcpy(texte + p, PORTS[k].valeur, 5);
				p += 5;
				i += l;
				remplace = true;
				break;
			}
		}
		if (!remplace) {
			texte[p++] = gabarit[i++];
		}
	}
	free(gabarit);
	struct caster_config cfg;
	struct erreur err;
	VERIFIE(config_lire_texte(texte, p, &cfg, &err));
	if (cfg.listen == nullptr) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
		return;
	}
	struct caster_fichiers f;
	char *en_cause = nullptr;
	bool ok = fichiers_charger("banc/config/rtkc/caster.yaml", &cfg, &f, &en_cause, &err);
	VERIFIE(ok);
	if (ok) {
		VERIFIE_ENTIERS(f.sourcetable.nb_str, 6);
		VERIFIE_ENTIERS(f.source_auth.nb, 6);
		VERIFIE_ENTIERS(f.host_auth.nb, 0);
		VERIFIE_ENTIERS(f.blocklist.nb, 2);
		VERIFIE_ENTIERS(f.nb_filtres, 0);
		VERIFIE_CHAINES(f.chemin_blocklist, "banc/config/rtkc/blocklist");
		FILE *nul = fopen("/dev/null", "w");
		if (nul != nullptr) {
			VERIFIE_ENTIERS(fichiers_avertissements(&f, nul), 0);
			fichiers_resumer(&f, nul);
			fclose(nul);
		}
		fichiers_liberer(&f);
	} else {
		fprintf(stderr, "    %s:%lu: %s\n", en_cause ? en_cause : "?", err.ligne, err.texte);
		free(en_cause);
	}
	config_liberer(&cfg);
}

[[nodiscard]] static bool charger_jeu(const char *yaml, struct caster_config *cfg, struct caster_fichiers *f,
				      char **en_cause, struct erreur *err)
{
	*en_cause = nullptr;
	if (!config_lire_fichier(yaml, cfg, err)) {
		fprintf(stderr, "    %s:%lu: %s\n", yaml, err->ligne, err->texte);
		return false;
	}
	bool ok = fichiers_charger(yaml, cfg, f, en_cause, err);
	if (!ok) {
		config_liberer(cfg);
	}
	return ok;
}

// Jeux fabriqués pour ce dépôt : chaque configuration nomme ses fichiers (table de sources,
// comptes, liste de blocage, filtres des proxys), relatifs à son dossier, et tous se chargent ;
// config-fichier-absent.yaml nomme une table qui n'existe pas (l'actuel s'arrête aussi quand un
// fichier nommé manque) ; config-vide.yaml n'a que des commentaires.
static void essai_fabriquees(void)
{
	static const char *const BONS[] = {
		"config-complete.yaml", "config-proxys.yaml",   "config-une-base.yaml",  "config-proches.yaml",
		"config-sans-proche.yaml", "config-crlf.yaml",  "config-cles-a-venir.yaml", "config-tabulations.yaml",
		"config-journaux.yaml", "config-minimale.yaml",
	};
	for (size_t k = 0; k < sizeof BONS / sizeof BONS[0]; k++) {
		char yaml[256];
		snprintf(yaml, sizeof yaml, FAB "%s", BONS[k]);
		struct caster_config cfg;
		struct caster_fichiers f;
		char *en_cause;
		struct erreur err;
		bool ok = charger_jeu(yaml, &cfg, &f, &en_cause, &err);
		VERIFIE(ok);
		if (!ok) {
			fprintf(stderr, "    %s : %s:%lu: %s\n", yaml, en_cause ? en_cause : "?", err.ligne, err.texte);
			free(en_cause);
			continue;
		}
		if (strcmp(BONS[k], "config-proxys.yaml") == 0) {
			VERIFIE_ENTIERS(f.nb_filtres, 3);
			VERIFIE_ENTIERS(f.filtres[0].nb, 3);
			VERIFIE_ENTIERS(f.filtres[1].nb, 0);
			VERIFIE_ENTIERS(f.filtres[2].nb, 3);
			VERIFIE(auth_chercher(&f.source_auth, "*") != nullptr);
			VERIFIE_ENTIERS(f.blocklist.nb, 7);
			VERIFIE_ENTIERS(f.host_auth.nb, 2);
			VERIFIE_ENTIERS(f.sourcetable.nb_str, 3);
		}
		if (strcmp(BONS[k], "config-complete.yaml") == 0) {
			VERIFIE_ENTIERS(f.sourcetable.nb_str, 8);
			VERIFIE_ENTIERS(f.source_auth.nb, 5);
			VERIFIE_ENTIERS(f.blocklist.nb, 2);
			VERIFIE_ENTIERS(f.nb_filtres, 1);
		}
		if (strcmp(BONS[k], "config-une-base.yaml") == 0) {
			VERIFIE_ENTIERS(f.sourcetable.nb_str, 1);
		}
		if (strcmp(BONS[k], "config-crlf.yaml") == 0) {
			VERIFIE_ENTIERS(f.sourcetable.nb_str, 2);
			VERIFIE_ENTIERS(f.blocklist.nb, 5);
			VERIFIE_ENTIERS(f.source_auth.nb, 0);
		}
		fichiers_liberer(&f);
		config_liberer(&cfg);
	}
	struct caster_config cfg;
	struct caster_fichiers f;
	char *en_cause;
	struct erreur err;
	VERIFIE(!charger_jeu(FAB "config-fichier-absent.yaml", &cfg, &f, &en_cause, &err));
	VERIFIE_CHAINES(en_cause, FAB "table-absente.dat");
	VERIFIE(strstr(err.texte, "impossible d'ouvrir") != nullptr);
	free(en_cause);
	VERIFIE(!config_lire_fichier(FAB "config-vide.yaml", &cfg, &err));
	VERIFIE(strstr(err.texte, "configuration vide") != nullptr);
}

// Seuls les fichiers ordinaires sont lus : une FIFO (qui bloquerait la lecture) et un dossier
// sont refusés sans attente, avec le chemin.
static void essai_fichiers_speciaux(void)
{
	char dossier[] = "/tmp/caster-essai-XXXXXX";
	if (mkdtemp(dossier) == nullptr) {
		VERIFIE(false);
		return;
	}
	char fifo[64];
	snprintf(fifo, sizeof fifo, "%s/fifo", dossier);
	VERIFIE(mkfifo(fifo, 0600) == 0);
	char *t;
	size_t n;
	struct erreur err;
	VERIFIE(!fichier_lire(fifo, 1024, &t, &n, &err));
	VERIFIE(strstr(err.texte, "n'est pas un fichier ordinaire") != nullptr);
	VERIFIE(!fichier_lire(dossier, 1024, &t, &n, &err));
	VERIFIE(strstr(err.texte, "n'est pas un fichier ordinaire") != nullptr);
	VERIFIE(!fichier_lire("/dev/null", 1024, &t, &n, &err));
	struct sourcetable st;
	VERIFIE(!sourcetable_lire_fichier(fifo, &st, &err));
	VERIFIE(unlink(fifo) == 0);
	VERIFIE(rmdir(dossier) == 0);
	// Un fichier ordinaire se lit.
	VERIFIE(fichier_lire(FAB "comptes-sources.auth", 1 << 20, &t, &n, &err));
	fichier_liberer(t, n);
}

// Sans clé de fichier : rien n'est lu, tables vides.
static void essai_sans_fichiers(void)
{
	const char *t = "listen:\n  - ip: 127.0.0.1\n";
	struct caster_config cfg;
	struct erreur err;
	VERIFIE(config_lire_texte(t, strlen(t), &cfg, &err));
	struct caster_fichiers f;
	char *en_cause;
	VERIFIE(fichiers_charger("x/caster.yaml", &cfg, &f, &en_cause, &err));
	VERIFIE(f.sourcetable.nb_str == 0 && f.source_auth.nb == 0 && f.chemin_sourcetable == nullptr);
	fichiers_liberer(&f);
	config_liberer(&cfg);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	filtre_initialiser();
	ESSAI(essai_chemins);
	ESSAI(essai_banc);
	ESSAI(essai_fabriquees);
	ESSAI(essai_fichiers_speciaux);
	ESSAI(essai_sans_fichiers);
	return harnais_bilan();
}
