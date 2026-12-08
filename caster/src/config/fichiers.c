// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "config/fichiers.h"

#include "amont/amont.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>

// Résout `nom` ; faux si la mémoire manque.
[[nodiscard]] static bool resoudre(const char *config, const char *nom, char **chemin, struct erreur *err)
{
	*chemin = nullptr;
	if (nom == nullptr) {
		return true;
	}
	*chemin = fichier_chemin(config, nom);
	if (*chemin == nullptr) {
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	return true;
}

// Clé TLS lisible par le groupe ou les autres : notée pour l'avertissement. Faux si la mémoire
// manque.
[[nodiscard]] static bool noter_cle_ouverte(struct caster_fichiers *f, const char *config, const char *nom,
					    unsigned int droits, struct erreur *err)
{
	char **c = realloc(f->cles_ouvertes, (f->nb_cles_ouvertes + 1) * sizeof *c);
	if (c != nullptr) {
		f->cles_ouvertes = c;
	}
	unsigned int *d = realloc(f->droits_cles_ouvertes, (f->nb_cles_ouvertes + 1) * sizeof *d);
	if (d != nullptr) {
		f->droits_cles_ouvertes = d;
	}
	char *chemin = c != nullptr && d != nullptr ? fichier_chemin(config, nom) : nullptr;
	if (chemin == nullptr) {
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	f->cles_ouvertes[f->nb_cles_ouvertes] = chemin;
	f->droits_cles_ouvertes[f->nb_cles_ouvertes] = droits;
	f->nb_cles_ouvertes++;
	return true;
}

[[nodiscard]] static bool echec(const char *chemin, char **en_cause)
{
	*en_cause = chemin != nullptr ? strdup(chemin) : nullptr;
	return false;
}

[[nodiscard]] bool fichiers_charger(const char *chemin_config, const struct caster_config *cfg,
				    struct caster_fichiers *f, char **en_cause, struct erreur *err)
{
	*f = (struct caster_fichiers){};
	*en_cause = nullptr;
	erreur_effacer(err);
	bool ok = resoudre(chemin_config, cfg->sourcetable_file, &f->chemin_sourcetable, err) &&
		  resoudre(chemin_config, cfg->source_auth_file, &f->chemin_source_auth, err) &&
		  resoudre(chemin_config, cfg->host_auth_file, &f->chemin_host_auth, err) &&
		  resoudre(chemin_config, cfg->blocklist_file, &f->chemin_blocklist, err) &&
		  resoudre(chemin_config, cfg->rover_auth_file, &f->chemin_rover_auth, err);
	if (ok && cfg->nb_proxy > 0) {
		f->filtres = calloc(cfg->nb_proxy, sizeof *f->filtres);
		f->chemin_filtres = calloc(cfg->nb_proxy, sizeof *f->chemin_filtres);
		if (f->filtres == nullptr || f->chemin_filtres == nullptr) {
			erreur_fixer(err, 0, "mémoire épuisée");
			ok = false;
		} else {
			f->nb_filtres = cfg->nb_proxy;
			for (size_t k = 0; ok && k < cfg->nb_proxy; k++) {
				ok = resoudre(chemin_config, cfg->proxy[k].filter_file, &f->chemin_filtres[k], err);
			}
		}
	}
	if (!ok) {
		fichiers_liberer(f);
		return false;
	}
	if (f->chemin_sourcetable != nullptr && !sourcetable_lire_fichier(f->chemin_sourcetable, &f->sourcetable, err)) {
		ok = echec(f->chemin_sourcetable, en_cause);
	} else if (f->chemin_source_auth != nullptr &&
		   !auth_lire_fichier(f->chemin_source_auth, &f->source_auth, err)) {
		ok = echec(f->chemin_source_auth, en_cause);
	} else if (f->chemin_host_auth != nullptr && !auth_lire_fichier(f->chemin_host_auth, &f->host_auth, err)) {
		ok = echec(f->chemin_host_auth, en_cause);
	} else if (f->chemin_blocklist != nullptr &&
		   !blocklist_lire_fichier(f->chemin_blocklist, &f->blocklist, err)) {
		ok = echec(f->chemin_blocklist, en_cause);
	} else if (f->chemin_rover_auth != nullptr &&
		   !comptes_lire_fichier(f->chemin_rover_auth, &f->rover_auth, err)) {
		ok = echec(f->chemin_rover_auth, en_cause);
	}
	for (size_t k = 0; ok && k < f->nb_filtres; k++) {
		if (f->chemin_filtres[k] != nullptr && !filtre_lire_fichier(f->chemin_filtres[k], &f->filtres[k], err)) {
			ok = echec(f->chemin_filtres[k], en_cause);
		}
	}
	// Identifiants des relais amont (extension) : vérifiés ici (démarrage, --check), puis relus par
	// le service à chaque réglage ; rien n'en est gardé.
	for (size_t k = 0; ok && k < cfg->nb_relay; k++) {
		if (cfg->relay[k].credentials_file == nullptr) {
			continue;
		}
		char *chemin = nullptr;
		struct amont_identifiants id;
		if (!resoudre(chemin_config, cfg->relay[k].credentials_file, &chemin, err)) {
			ok = false;
		} else if (!amont_identifiants_lire(chemin, &id, err)) {
			ok = echec(chemin, en_cause);
		} else {
			amont_identifiants_liberer(&id);
		}
		free(chemin);
	}
	// Certificats des écoutes TLS : un fichier illisible, une clé qui ne va pas avec le
	// certificat refusent la configuration (le caster ne démarre pas ; --check le dit).
	for (size_t k = 0; ok && k < cfg->nb_listen; k++) {
		if (cfg->listen[k].tls) {
			unsigned int droits = 0;
			SSL_CTX *ctx = fichiers_tls(chemin_config, &cfg->listen[k], en_cause, err, &droits);
			ok = ctx != nullptr;
			SSL_CTX_free(ctx);
			if (ok && droits != 0) {
				ok = noter_cle_ouverte(f, chemin_config, cfg->listen[k].tls_private_key, droits, err);
			}
		}
	}
	if (!ok) {
		fichiers_liberer(f);
	}
	return ok;
}

[[nodiscard]] SSL_CTX *fichiers_tls(const char *chemin_config, const struct cfg_listen *l, char **en_cause,
				    struct erreur *err, unsigned int *droits_cle)
{
	*en_cause = nullptr;
	if (droits_cle != nullptr) {
		*droits_cle = 0;
	}
	enum tls_version v = TLS_VERSION_1_2;
	if (l->tls_min_version != nullptr && !tls_version_lire(l->tls_min_version, &v)) {
		erreur_fixer(err, l->ligne, "« listen.tls_min_version » : « 1.2 » ou « 1.3 » attendu");
		return nullptr;
	}
	char *chaine = nullptr;
	char *cle = nullptr;
	if (!resoudre(chemin_config, l->tls_full_certificate_chain, &chaine, err) ||
	    !resoudre(chemin_config, l->tls_private_key, &cle, err)) {
		free(chaine);
		return nullptr;
	}
	if (chaine == nullptr || cle == nullptr) {
		erreur_fixer(err, l->ligne, "écoute TLS : « tls_full_certificate_chain » et « tls_private_key » obligatoires");
		free(chaine);
		free(cle);
		return nullptr;
	}
	const char *fautif = nullptr;
	SSL_CTX *ctx = tls_contexte_serveur(chaine, cle, v, &fautif, err);
	if (ctx == nullptr && fautif != nullptr) {
		*en_cause = strdup(fautif);
	}
	struct stat st;
	if (ctx != nullptr && droits_cle != nullptr && stat(cle, &st) == 0 && (st.st_mode & 077) != 0) {
		*droits_cle = (unsigned int)(st.st_mode & 0777);
	}
	free(chaine);
	free(cle);
	return ctx;
}

void fichiers_liberer(struct caster_fichiers *f)
{
	sourcetable_liberer(&f->sourcetable);
	auth_liberer(&f->source_auth);
	auth_liberer(&f->host_auth);
	blocklist_liberer(&f->blocklist);
	comptes_liberer(&f->rover_auth);
	for (size_t k = 0; k < f->nb_filtres; k++) {
		filtre_liberer(&f->filtres[k]);
		free(f->chemin_filtres[k]);
	}
	free(f->filtres);
	free(f->chemin_filtres);
	free(f->chemin_sourcetable);
	free(f->chemin_source_auth);
	free(f->chemin_host_auth);
	free(f->chemin_blocklist);
	free(f->chemin_rover_auth);
	for (size_t k = 0; k < f->nb_cles_ouvertes; k++) {
		free(f->cles_ouvertes[k]);
	}
	free(f->cles_ouvertes);
	free(f->droits_cles_ouvertes);
	*f = (struct caster_fichiers){};
}

[[nodiscard]] static size_t ecrire(const char *chemin, const struct avertissements *a, FILE *sortie)
{
	for (size_t k = 0; k < a->nb; k++) {
		fprintf(sortie, "%s: avertissement : %s\n", chemin, a->textes[k]);
	}
	return a->nb;
}

[[nodiscard]] size_t fichiers_avertissements(const struct caster_fichiers *f, FILE *sortie)
{
	size_t n = 0;
	if (f->chemin_sourcetable != nullptr) {
		n += ecrire(f->chemin_sourcetable, &f->sourcetable.avertissements, sortie);
	}
	if (f->chemin_source_auth != nullptr) {
		n += ecrire(f->chemin_source_auth, &f->source_auth.avertissements, sortie);
	}
	if (f->chemin_host_auth != nullptr) {
		n += ecrire(f->chemin_host_auth, &f->host_auth.avertissements, sortie);
	}
	if (f->chemin_blocklist != nullptr) {
		n += ecrire(f->chemin_blocklist, &f->blocklist.avertissements, sortie);
	}
	if (f->chemin_rover_auth != nullptr) {
		n += ecrire(f->chemin_rover_auth, &f->rover_auth.avertissements, sortie);
	}
	for (size_t k = 0; k < f->nb_filtres; k++) {
		if (f->chemin_filtres[k] != nullptr) {
			n += ecrire(f->chemin_filtres[k], &f->filtres[k].avertissements, sortie);
		}
	}
	for (size_t k = 0; k < f->nb_cles_ouvertes; k++) {
		fprintf(sortie, "%s: avertissement : clé privée lisible par le groupe ou les autres (droits %03o) : "
			"chmod 600 conseillé\n", f->cles_ouvertes[k], f->droits_cles_ouvertes[k]);
		n++;
	}
	return n;
}

void fichiers_resumer(const struct caster_fichiers *f, FILE *sortie)
{
	size_t virtuels = 0;
	size_t no_near = 0;
	for (size_t k = 0; k < f->sourcetable.nb_str; k++) {
		virtuels += f->sourcetable.str[k].virtuel;
		no_near += f->sourcetable.str[k].no_near;
	}
	size_t empreintes = 0;
	for (size_t k = 0; k < f->source_auth.nb; k++) {
		empreintes += f->source_auth.entrees[k].forme == AUTH_EMPREINTE;
	}
	fprintf(sortie, "Sourcetable : %zu ligne(s) STR dont %zu virtuelle(s) et %zu « no-near », %zu ligne(s) d'en-tête\n",
		f->sourcetable.nb_str, virtuels, no_near, f->sourcetable.nb_entete);
	fprintf(sortie, "source.auth : %zu entrée(s) dont %zu en empreinte\n", f->source_auth.nb, empreintes);
	fprintf(sortie, "host.auth : %zu entrée(s)\n", f->host_auth.nb);
	fprintf(sortie, "blocklist : %zu règle(s)\n", f->blocklist.nb);
	if (f->chemin_rover_auth != nullptr) {
		fprintf(sortie, "Comptes des rovers : %zu compte(s), %zu groupe(s)\n", f->rover_auth.nb,
			f->rover_auth.nb_groupes);
	}
	for (size_t k = 0; k < f->nb_filtres; k++) {
		if (f->chemin_filtres[k] != nullptr) {
			fprintf(sortie, "Filtre du proxy %zu : %zu règle(s)\n", k + 1, f->filtres[k].nb);
		}
	}
}
