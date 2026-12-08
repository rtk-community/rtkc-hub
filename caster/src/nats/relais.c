// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// caster-nats, partie sans réseau : voir relais.h.

#define _POSIX_C_SOURCE 200809L

#include "nats/relais.h"

#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <openssl/crypto.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "commun/fichier.h"
#include "commun/nombre.h"
#include "config/yaml.h"
#include "evt/evt.h"

[[nodiscard]] const char *relais_nom_verdict(enum relais_verdict v)
{
	switch (v) {
	case RELAIS_OK:
		return "ok";
	case RELAIS_TROP_GROS:
		return "too large";
	case RELAIS_ILLISIBLE:
		return "not a JSON object";
	case RELAIS_AUTRE_NOM:
		return "other caster name";
	case RELAIS_TYPE:
		return "unknown type";
	case RELAIS_NB_VERDICTS:
		break;
	}
	return "?";
}

// ---------------------------------------------------------------------------------------------
// Configuration.

void relais_config_liberer(struct relais_config *cfg)
{
	free(cfg->socket);
	free(cfg->name);
	free(cfg->url);
	free(cfg->ca_file);
	free(cfg->credentials_file);
	free(cfg->cert_file);
	free(cfg->key_file);
	*cfg = (struct relais_config){};
}

// « tls://hôte:port » : hôte sans « @ » (jamais d'identifiants dans l'adresse), port 1 à 65535.
[[nodiscard]] static bool url_admise(const char *u)
{
	if (strncmp(u, "tls://", 6) != 0) {
		return false;
	}
	const char *h = u + 6;
	const char *dp = strrchr(h, ':');
	if (dp == nullptr || dp == h || strchr(h, '@') != nullptr || strchr(h, '/') != nullptr ||
	    strchr(h, ',') != nullptr) {
		return false;
	}
	for (const char *p = h; p < dp; p++) {
		if (*p == ' ' || (unsigned char)*p < 0x21 || (unsigned char)*p > 0x7e) {
			return false;
		}
	}
	int64_t port;
	return nombre_lire_entier(dp + 1, &port) == NOMBRE_OK && port >= 1 && port <= 65535 && dp[1] != '+' &&
	       dp[1] != '-';
}

[[nodiscard]] bool relais_config_lire_texte(const char *texte, size_t n, struct relais_config *cfg,
					    struct erreur *err)
{
	*cfg = (struct relais_config){.queue_max = RELAIS_FILE_DEFAUT};
	erreur_effacer(err);
	struct yaml_noeud *racine = yaml_lire(texte, n, err);
	if (racine == nullptr) {
		return false;
	}
	bool ok = true;
	if (racine->genre != YAML_CORRESPONDANCE) {
		erreur_fixer(err, racine->ligne, "correspondance « clé: valeur » attendue");
		ok = false;
	}
	static const char *const TEXTES[] = {"socket",	   "name",	"url",	   "ca_file",
					     "credentials_file", "cert_file", "key_file"};
	char **champs[] = {&cfg->socket,	   &cfg->name,	    &cfg->url,	    &cfg->ca_file,
			   &cfg->credentials_file, &cfg->cert_file, &cfg->key_file};
	for (size_t k = 0; ok && k < racine->nb_paires; k++) {
		const struct yaml_paire *p = &racine->paires[k];
		const struct yaml_noeud *v = p->valeur;
		size_t i = 0;
		while (i < sizeof TEXTES / sizeof TEXTES[0] && strcmp(TEXTES[i], p->cle) != 0) {
			i++;
		}
		if (i < sizeof TEXTES / sizeof TEXTES[0]) {
			if (v->genre != YAML_SCALAIRE || v->longueur == 0) {
				erreur_fixer(err, p->ligne, "« %s » : texte non vide attendu", TEXTES[i]);
				ok = false;
			} else {
				*champs[i] = strdup(v->texte);
				if (*champs[i] == nullptr) {
					erreur_fixer(err, p->ligne, "mémoire épuisée");
					ok = false;
				}
			}
		} else if (strcmp(p->cle, "queue_max") == 0) {
			if (v->genre != YAML_SCALAIRE || nombre_lire_entier(v->texte, &cfg->queue_max) != NOMBRE_OK ||
			    cfg->queue_max < 1 || cfg->queue_max > RELAIS_FILE_MAX) {
				erreur_fixer(err, p->ligne, "« queue_max » : entier de 1 à %d attendu", RELAIS_FILE_MAX);
				ok = false;
			}
		} else {
			// Nom de clé : déjà limité par le lecteur YAML à [A-Za-z0-9_.-].
			erreur_fixer(err, p->ligne, "clé inconnue « %s »", p->cle);
			ok = false;
		}
	}
	unsigned long l = racine->ligne;
	yaml_liberer(racine);
	if (ok && (cfg->socket == nullptr || cfg->name == nullptr || cfg->url == nullptr || cfg->ca_file == nullptr)) {
		erreur_fixer(err, l, "« socket », « name », « url » et « ca_file » sont obligatoires");
		ok = false;
	}
	if (ok && !evt_nom_valide(cfg->name)) {
		erreur_fixer(err, l, "« name » : 1 à 32 caractères a-z, 0-9, « _ », « - » attendus");
		ok = false;
	}
	if (ok && !url_admise(cfg->url)) {
		erreur_fixer(err, l, "« url » : « tls://hôte:port » attendu (TLS seulement, sans identifiants)");
		ok = false;
	}
	if (ok && (cfg->cert_file == nullptr) != (cfg->key_file == nullptr)) {
		erreur_fixer(err, l, "« cert_file » et « key_file » vont ensemble");
		ok = false;
	}
	if (!ok) {
		relais_config_liberer(cfg);
	}
	return ok;
}

[[nodiscard]] bool relais_config_lire(const char *chemin, struct relais_config *cfg, struct erreur *err)
{
	*cfg = (struct relais_config){};
	char *t;
	size_t n;
	if (!fichier_lire(chemin, YAML_TAILLE_MAX, &t, &n, err)) {
		return false;
	}
	bool ok = relais_config_lire_texte(t, n, cfg, err);
	fichier_liberer(t, n);
	return ok;
}

// ---------------------------------------------------------------------------------------------
// Contrôle d'un message.

[[nodiscard]] enum relais_verdict relais_sujet(const char *message, size_t n, const char *nom,
					       char sujet[RELAIS_SUJET_MAX])
{
	sujet[0] = '\0';
	if (n > RELAIS_MESSAGE_MAX) {
		return RELAIS_TROP_GROS;
	}
	json_error_t je;
	json_t *o = json_loadb(message, n, JSON_REJECT_DUPLICATES, &je);
	if (o == nullptr || !json_is_object(o)) {
		json_decref(o);
		return RELAIS_ILLISIBLE;
	}
	const char *caster = json_string_value(json_object_get(o, "caster"));
	const char *type = json_string_value(json_object_get(o, "type"));
	enum relais_verdict v = RELAIS_OK;
	if (caster == nullptr || strcmp(caster, nom) != 0) {
		v = RELAIS_AUTRE_NOM;
	} else {
		v = RELAIS_TYPE;
		for (int t = 0; t < EVT_NB_TYPES; t++) {
			const char *nt = evt_nom_type((enum evt_type)t);
			if (type != nullptr && nt != nullptr && strcmp(type, nt) == 0) {
				v = RELAIS_OK;
			}
		}
	}
	if (v == RELAIS_OK) {
		size_t ln = strlen(nom);
		size_t lt = strlen(type);
		// « caster. » (7) + nom (32 au plus) + « . » + type (16 au plus) + octet nul : 57 ≤ 64.
		memcpy(sujet, "caster.", 7);
		memcpy(sujet + 7, nom, ln);
		sujet[7 + ln] = '.';
		memcpy(sujet + 8 + ln, type, lt + 1);
	}
	json_decref(o);
	return v;
}

// ---------------------------------------------------------------------------------------------
// File bornée.

[[nodiscard]] bool relais_file_init(struct relais_file *f, size_t capacite)
{
	*f = (struct relais_file){};
	if (capacite == 0 || capacite > RELAIS_FILE_MAX) {
		return false;
	}
	f->cases = calloc(capacite, sizeof *f->cases);
	f->capacite = capacite;
	return f->cases != nullptr;
}

void relais_file_retirer(struct relais_file *f)
{
	if (f->nb == 0) {
		return;
	}
	free(f->cases[f->debut]);
	f->cases[f->debut] = nullptr;
	f->debut = (f->debut + 1) % f->capacite;
	f->nb--;
}

void relais_file_liberer(struct relais_file *f)
{
	while (f->nb > 0) {
		relais_file_retirer(f);
	}
	free(f->cases);
	*f = (struct relais_file){};
}

[[nodiscard]] bool relais_file_ajouter(struct relais_file *f, const char *sujet, const char *octets, size_t n)
{
	size_t taille;
	size_t ls = strlen(sujet);
	if (n > RELAIS_MESSAGE_MAX || ls >= RELAIS_SUJET_MAX ||
	    ckd_add(&taille, sizeof(struct relais_element), n)) {
		f->jetes++;
		return false;
	}
	struct relais_element *e = malloc(taille);
	if (e == nullptr) {
		f->jetes++;
		return false;
	}
	memcpy(e->sujet, sujet, ls + 1);
	e->n = n;
	memcpy(e->octets, octets, n);
	if (f->nb == f->capacite) {
		relais_file_retirer(f); // pleine : le plus ancien laisse sa place
		f->jetes++;
	}
	f->cases[(f->debut + f->nb) % f->capacite] = e;
	f->nb++;
	return true;
}

[[nodiscard]] const struct relais_element *relais_file_tete(const struct relais_file *f)
{
	return f->nb > 0 ? f->cases[f->debut] : nullptr;
}

[[nodiscard]] struct relais_element *relais_file_prendre(struct relais_file *f)
{
	if (f->nb == 0) {
		return nullptr;
	}
	struct relais_element *e = f->cases[f->debut];
	f->cases[f->debut] = nullptr;
	f->debut = (f->debut + 1) % f->capacite;
	f->nb--;
	return e;
}

void relais_file_remettre(struct relais_file *f, struct relais_element *e)
{
	if (e == nullptr) {
		return;
	}
	if (f->nb == f->capacite) {
		free(e); // le plus ancien de tous : jeté, comme à l'ajout dans une file pleine
		f->jetes++;
		return;
	}
	f->debut = (f->debut + f->capacite - 1) % f->capacite;
	f->cases[f->debut] = e;
	f->nb++;
}

// ---------------------------------------------------------------------------------------------
// Identifiants.

void relais_identifiants_liberer(char *utilisateur, char *mdp)
{
	if (utilisateur != nullptr) {
		OPENSSL_cleanse(utilisateur, strlen(utilisateur));
		free(utilisateur);
	}
	if (mdp != nullptr) {
		OPENSSL_cleanse(mdp, strlen(mdp));
		free(mdp);
	}
}

[[nodiscard]] bool relais_identifiants_lire_texte(const char *texte, size_t n, char **utilisateur, char **mdp,
						  struct erreur *err)
{
	*utilisateur = nullptr;
	*mdp = nullptr;
	erreur_effacer(err);
	if (n > 0 && texte[n - 1] == '\n') {
		n--;
	}
	const char *dp = memchr(texte, ':', n);
	if (n == 0 || dp == nullptr || dp == texte || (size_t)(dp - texte) + 1 == n) {
		erreur_fixer(err, 1, "une ligne « utilisateur:mot de passe » attendue");
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		unsigned char o = (unsigned char)texte[k];
		if (o < 0x20 || o == 0x7f) {
			erreur_fixer(err, 1, "caractère de contrôle (une seule ligne, sans \\r)");
			return false;
		}
	}
	*utilisateur = strndup(texte, (size_t)(dp - texte));
	*mdp = strndup(dp + 1, n - (size_t)(dp - texte) - 1);
	if (*utilisateur == nullptr || *mdp == nullptr) {
		relais_identifiants_liberer(*utilisateur, *mdp);
		*utilisateur = nullptr;
		*mdp = nullptr;
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	return true;
}

[[nodiscard]] bool relais_identifiants_lire(const char *chemin, char **utilisateur, char **mdp, struct erreur *err)
{
	*utilisateur = nullptr;
	*mdp = nullptr;
	erreur_effacer(err);
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		erreur_fixer(err, 0, "ouverture impossible : %s", strerror(errno));
		return false;
	}
	struct stat st;
	char t[RELAIS_IDENTIFIANTS_MAX + 1];
	size_t total = 0;
	bool ok = false;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		erreur_fixer(err, 0, "pas un fichier ordinaire");
	} else if (st.st_uid != geteuid() || (st.st_mode & 077) != 0) {
		erreur_fixer(err, 0, "doit appartenir à l'utilisateur de caster-nats, droits 0600");
	} else {
		ssize_t lu;
		do {
			lu = read(fd, t + total, sizeof t - total);
			if (lu > 0) {
				total += (size_t)lu;
			}
		} while ((lu > 0 && total < sizeof t) || (lu < 0 && errno == EINTR));
		if (lu < 0) {
			erreur_fixer(err, 0, "lecture impossible : %s", strerror(errno));
		} else if (total > RELAIS_IDENTIFIANTS_MAX) {
			erreur_fixer(err, 0, "fichier trop gros");
		} else {
			ok = relais_identifiants_lire_texte(t, total, utilisateur, mdp, err);
		}
	}
	OPENSSL_cleanse(t, sizeof t);
	close(fd);
	return ok;
}
