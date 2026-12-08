// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// caster-reprise : reprise du dossier de configuration de l'ancien caster (docs/reprise.md).
//
//   caster-reprise [--config NOM] [--detail] ANCIEN NOUVEAU
//       lit ANCIEN (jamais modifié), écrit NOUVEAU (qui ne doit pas exister) : caster.yaml et
//       les fichiers qu'il nomme, rapport de vérification, empreintes, note et script de retour
//       arrière ;
//   caster-reprise --verifier [--config NOM] [--detail] ANCIEN NOUVEAU
//       refait seulement la vérification (rien n'est écrit), par exemple le jour de la bascule.
//
// Codes de sortie : 0 aucun écart (tout est identique ou converti au même sens) ; 1 écarts à
// décider (listés ; le nouveau dossier est écrit mais ne doit pas être mis en service avant) ;
// 2 mauvaise utilisation ; 3 reprise impossible (rien n'est laissé dans NOUVEAU).
//
// Aucun mot de passe, aucune empreinte, aucun secret de caster.yaml n'est jamais écrit sur la
// sortie, dans le rapport ni dans un message : les fichiers sont recopiés en mémoire, comparés
// en mémoire, et leurs tampons effacés.

#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <stdarg.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "acces/auth.h"
#include "acces/blocklist.h"
#include "commun/fichier.h"
#include "commun/version.h"
#include "config/config.h"
#include "config/fichiers.h"
#include "config/yaml.h"
#include "reprise/ancien.h"
#include "reprise/plan.h"
#include "reprise/rapport.h"
#include "table/filtre.h"
#include "table/sourcetable.h"

enum {
	SORTIE_OK = 0,
	SORTIE_ECARTS = 1,
	SORTIE_USAGE = 2,
	SORTIE_IMPOSSIBLE = 3,
	TAILLE_AUTRE_MAX = 16 * 1024 * 1024, // certificats, clés, filtres
};

// Taille d'une empreinte SHA-256, en octets.
#define EMPREINTE ((size_t)32)

static const char *const NOM_RAPPORT = "RAPPORT-REPRISE.txt";
static const char *const NOM_NOTE = "RETOUR-ARRIERE.txt";
static const char *const NOM_SCRIPT = "retour-arriere.sh";
static const char *const NOM_EMPREINTES_ANCIEN = "empreintes-ancien.sha256";
static const char *const NOM_EMPREINTES_NOUVEAU = "empreintes-nouveau.sha256";

// Un fichier de l'ancien dossier repris dans le nouveau (caster.yaml compris).
struct fichier_repris {
	enum fichier_genre genre;
	bool est_config;
	char *ancien;           // chemin résolu dans l'ancien
	char *nom;              // nom dans le nouveau dossier
	char *contenu;          // contenu de l'ancien (secret possible : effacé à la libération)
	size_t taille;
	unsigned char empreinte[EMPREINTE]; // de l'ancien, au début
	mode_t mode;            // droits dans l'ancien
	dev_t dev;              // identité dans l'ancien (lister_non_repris)
	ino_t ino;
	char *ecrit;            // contenu à écrire dans le nouveau (nullptr : le même)
	size_t taille_ecrit;
};

struct reprise {
	const char *nom_config;
	char *ancien_dossier;   // absolu
	char *nouveau_dossier;  // absolu ; pendant la reprise : dossier temporaire voisin du final
	char *nouveau_final;    // reprise : nom final (rename à la fin) ; --verifier : nullptr
	char *ancien_config;    // ancien_dossier/nom_config
	struct plan plan;
	struct fichier_repris *fichiers; // [0] : caster.yaml
	size_t nb_fichiers;
	char **crees;           // chemins créés dans le nouveau (pour tout retirer en cas d'échec)
	size_t nb_crees;
	struct reprise_rapport rapport;
	char date[64];
};

// Le nouveau dossier tel qu'il sera vu après la reprise (dans les textes écrits).
[[nodiscard]] static const char *dossier_annonce(const struct reprise *r)
{
	return r->nouveau_final != nullptr ? r->nouveau_final : r->nouveau_dossier;
}

[[nodiscard]] static const char *genre_nom(const struct fichier_repris *f)
{
	if (f->est_config) {
		return "caster.yaml";
	}
	switch (f->genre) {
	case FG_SOURCETABLE:
		return "sourcetable";
	case FG_SOURCE_AUTH:
		return "source.auth";
	case FG_HOST_AUTH:
		return "host.auth";
	case FG_BLOCKLIST:
		return "blocklist";
	case FG_FILTRE:
		return "filtre de sourcetable";
	case FG_TLS_CERTIFICAT:
		return "certificat TLS";
	case FG_TLS_CLE:
		return "clé privée TLS";
	}
	return "fichier";
}

[[nodiscard]] static size_t taille_max(enum fichier_genre g)
{
	switch (g) {
	case FG_SOURCETABLE:
		return SOURCETABLE_TAILLE_MAX;
	case FG_SOURCE_AUTH:
	case FG_HOST_AUTH:
		return AUTH_TAILLE_MAX;
	case FG_BLOCKLIST:
		return BLOCKLIST_TAILLE_MAX;
	case FG_FILTRE:
	case FG_TLS_CERTIFICAT:
	case FG_TLS_CLE:
		break;
	}
	return TAILLE_AUTRE_MAX;
}

static void hacher(const char *d, size_t n, unsigned char *h)
{
	unsigned int l = 0;
	if (EVP_Digest(d, n, h, &l, EVP_sha256(), nullptr) != 1 || l != EMPREINTE) {
		memset(h, 0, EMPREINTE); // jamais égal à une vraie empreinte d'un contenu lu
	}
}

static void hex(const unsigned char *h, char *s)
{
	static const char c[] = "0123456789abcdef";
	for (size_t k = 0; k < EMPREINTE; k++) {
		s[2 * k] = c[h[k] >> 4];
		s[2 * k + 1] = c[h[k] & 0x0F];
	}
	s[2 * EMPREINTE] = '\0';
}

[[nodiscard]] static char *joindre(const char *a, const char *b)
{
	size_t la = strlen(a);
	size_t lb = strlen(b);
	char *s = malloc(la + lb + 2);
	if (s != nullptr) {
		memcpy(s, a, la);
		s[la] = '/';
		memcpy(s + la + 1, b, lb);
		s[la + 1 + lb] = '\0';
	}
	return s;
}

// Chemin utilisable dans le manifeste et le script : pas de caractère de contrôle, pas de « \ ».
[[nodiscard]] static bool chemin_sur(const char *c)
{
	for (const unsigned char *p = (const unsigned char *)c; *p != '\0'; p++) {
		if (*p < 0x20 || *p == 0x7F || *p == '\\') {
			return false;
		}
	}
	return true;
}

// Nom simple pour le nouveau dossier : ASCII imprimable, sans « / » ni « \ » ni espace initiale.
[[nodiscard]] static bool nom_sur(const char *n)
{
	if (n[0] == '\0' || strcmp(n, ".") == 0 || strcmp(n, "..") == 0 || n[0] == ' ' || n[0] == '-') {
		return false;
	}
	for (const unsigned char *p = (const unsigned char *)n; *p != '\0'; p++) {
		if (*p < 0x21 || *p > 0x7E || *p == '/' || *p == '\\' || *p == '"' || *p == '\'') {
			return false;
		}
	}
	return true;
}

static void liberer(struct reprise *r)
{
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		struct fichier_repris *f = &r->fichiers[k];
		free(f->ancien);
		free(f->nom);
		fichier_liberer(f->contenu, f->taille);
		if (f->ecrit != nullptr) {
			OPENSSL_cleanse(f->ecrit, f->taille_ecrit);
		}
		free(f->ecrit);
	}
	free(r->fichiers);
	for (size_t k = 0; k < r->nb_crees; k++) {
		free(r->crees[k]);
	}
	free(r->crees);
	plan_liberer(&r->plan);
	rapport_liberer(&r->rapport);
	free(r->ancien_dossier);
	free(r->nouveau_dossier);
	free(r->nouveau_final);
	free(r->ancien_config);
}

[[gnu::format(printf, 1, 2)]] static void dire(const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	fputs("caster-reprise : ", stderr);
	vfprintf(stderr, format, ap);
	fputc('\n', stderr);
	va_end(ap);
}

static void dire_erreur(const char *chemin, const struct erreur *err)
{
	if (err->ligne > 0) {
		dire("%s:%lu: %s", chemin, err->ligne, err->texte);
	} else {
		dire("%s: %s", chemin, err->texte);
	}
}

// Lit un fichier de l'ancien et l'ajoute (ou rend celui déjà lu : même chemin, même genre).
[[nodiscard]] static struct fichier_repris *lire_ancien(struct reprise *r, const char *chemin, enum fichier_genre g,
							bool est_config)
{
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		if (!r->fichiers[k].est_config && !est_config && r->fichiers[k].genre == g &&
		    strcmp(r->fichiers[k].ancien, chemin) == 0) {
			return &r->fichiers[k];
		}
	}
	if (!chemin_sur(chemin)) {
		dire("chemin de fichier non pris en charge (caractère de contrôle ou « \\ »)");
		return nullptr;
	}
	struct fichier_repris *nv = realloc(r->fichiers, (r->nb_fichiers + 1) * sizeof *nv);
	if (nv == nullptr) {
		dire("mémoire épuisée");
		return nullptr;
	}
	r->fichiers = nv;
	struct fichier_repris *f = &r->fichiers[r->nb_fichiers];
	*f = (struct fichier_repris){ .genre = g, .est_config = est_config };
	struct stat st;
	if (stat(chemin, &st) != 0) {
		dire("%s : %s", chemin, strerror(errno));
		return nullptr;
	}
	f->mode = st.st_mode & 0777;
	f->dev = st.st_dev;
	f->ino = st.st_ino;
	struct erreur err;
	if (!fichier_lire(chemin, est_config ? YAML_TAILLE_MAX : taille_max(g), &f->contenu, &f->taille, &err)) {
		dire_erreur(chemin, &err);
		return nullptr;
	}
	f->ancien = strdup(chemin);
	if (f->ancien == nullptr) {
		fichier_liberer(f->contenu, f->taille);
		dire("mémoire épuisée");
		return nullptr;
	}
	hacher(f->contenu, f->taille, f->empreinte);
	r->nb_fichiers++;
	return f;
}

[[nodiscard]] static bool nom_pris(const struct reprise *r, const char *nom)
{
	if (strcmp(nom, NOM_RAPPORT) == 0 || strcmp(nom, NOM_NOTE) == 0 || strcmp(nom, NOM_SCRIPT) == 0 ||
	    strcmp(nom, NOM_EMPREINTES_ANCIEN) == 0 || strcmp(nom, NOM_EMPREINTES_NOUVEAU) == 0) {
		return true;
	}
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		if (r->fichiers[k].nom != nullptr && strcmp(r->fichiers[k].nom, nom) == 0) {
			return true;
		}
	}
	return false;
}

// Lit caster.yaml et les fichiers qu'il nomme ; prépare les noms et les contenus à écrire.
[[nodiscard]] static bool preparer(struct reprise *r)
{
	struct fichier_repris *cfg = lire_ancien(r, r->ancien_config, FG_SOURCETABLE, true);
	if (cfg == nullptr) {
		return false;
	}
	cfg->nom = strdup(r->nom_config);
	if (cfg->nom == nullptr) {
		dire("mémoire épuisée");
		return false;
	}
	struct erreur err;
	if (!plan_lire(cfg->contenu, cfg->taille, &r->plan, &err)) {
		dire_erreur(r->ancien_config, &err);
		dire("l'ancien caster.yaml n'est pas lisible par le nouveau caster (sous-ensemble YAML, "
		     "docs/contrats/yaml.md) : rien n'est repris");
		return false;
	}
	for (size_t k = 0; k < r->plan.nb_fichiers; k++) {
		const struct plan_fichier *pf = &r->plan.fichiers[k];
		char *chemin = fichier_chemin(r->ancien_config, pf->valeur);
		if (chemin == nullptr) {
			dire("mémoire épuisée");
			return false;
		}
		struct fichier_repris *f = lire_ancien(r, chemin, pf->genre, false);
		free(chemin);
		if (f == nullptr) {
			dire("fichier nommé par %s (ligne %lu, %s) illisible : rien n'est repris", r->nom_config, pf->ligne,
			     pf->chemin_cle);
			return false;
		}
		if (f->nom == nullptr) {
			const char *barre = strrchr(pf->valeur, '/');
			const char *base = barre != nullptr ? barre + 1 : pf->valeur;
			if (!nom_sur(base)) {
				dire("%s (ligne %lu, %s) : nom de fichier non pris en charge (ASCII imprimable sans espace, "
				     "guillemet ni « \\ » attendu) : rien n'est repris",
				     r->nom_config, pf->ligne, pf->chemin_cle);
				return false;
			}
			size_t l = strlen(base);
			char *nom = malloc(l + 24);
			if (nom == nullptr) {
				dire("mémoire épuisée");
				return false;
			}
			memcpy(nom, base, l + 1);
			for (unsigned int n = 2; nom_pris(r, nom); n++) {
				snprintf(nom, l + 24, "%s-%u", base, n);
			}
			f->nom = nom;
			if (f->genre == FG_BLOCKLIST) {
				struct ancienne_blocklist b;
				if (!ancienne_blocklist_lire(f->contenu, f->taille, &b)) {
					dire("mémoire épuisée");
					return false;
				}
				f->ecrit = ancienne_blocklist_convertir(f->contenu, f->taille, &b, &f->taille_ecrit);
				ancienne_blocklist_liberer(&b);
				if (f->ecrit == nullptr) {
					dire("mémoire épuisée");
					return false;
				}
			}
		}
		if (!plan_nommer(&r->plan, k, f->nom)) {
			dire("mémoire épuisée");
			return false;
		}
	}
	// caster.yaml : r->fichiers a pu bouger (realloc) ; on le reprend par son rang 0.
	cfg = &r->fichiers[0];
	cfg->ecrit = plan_appliquer(&r->plan, cfg->contenu, cfg->taille, &cfg->taille_ecrit, &err);
	if (cfg->ecrit == nullptr) {
		dire_erreur(r->ancien_config, &err);
		return false;
	}
	return true;
}

// --- écriture du nouveau dossier ------------------------------------------------------------------

[[nodiscard]] static bool noter_cree(struct reprise *r, const char *chemin)
{
	char **nv = realloc(r->crees, (r->nb_crees + 1) * sizeof *nv);
	if (nv == nullptr) {
		return false;
	}
	r->crees = nv;
	r->crees[r->nb_crees] = strdup(chemin);
	if (r->crees[r->nb_crees] == nullptr) {
		return false;
	}
	r->nb_crees++;
	return true;
}

static void tout_retirer(struct reprise *r)
{
	for (size_t k = r->nb_crees; k > 0; k--) {
		if (unlink(r->crees[k - 1]) != 0) {
			(void)rmdir(r->crees[k - 1]);
		}
	}
}

[[nodiscard]] static bool ecrire_fichier(struct reprise *r, const char *nom, const char *d, size_t n, mode_t mode)
{
	char *chemin = joindre(r->nouveau_dossier, nom);
	if (chemin == nullptr) {
		dire("mémoire épuisée");
		return false;
	}
	int fd = open(chemin, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
	if (fd < 0) {
		dire("%s : %s", chemin, strerror(errno));
		free(chemin);
		return false;
	}
	if (!noter_cree(r, chemin)) {
		(void)close(fd);
		(void)unlink(chemin);
		free(chemin);
		dire("mémoire épuisée");
		return false;
	}
	size_t fait = 0;
	bool ok = true;
	while (fait < n) {
		ssize_t w = write(fd, d + fait, n - fait);
		if (w < 0 && errno == EINTR) {
			continue;
		}
		if (w <= 0) {
			ok = false;
			break;
		}
		fait += (size_t)w;
	}
	// Le mode demandé a pu être réduit par l'umask : il est fixé tel quel.
	if (ok && (fchmod(fd, mode) != 0 || fsync(fd) != 0)) {
		ok = false;
	}
	if (close(fd) != 0) {
		ok = false;
	}
	if (!ok) {
		dire("%s : écriture impossible (%s)", chemin, strerror(errno));
	}
	free(chemin);
	return ok;
}

// Texte entre apostrophes pour sh (« ' » écrit « '\'' »).
static void apostrophes(FILE *f, const char *s)
{
	fputc('\'', f);
	for (; *s != '\0'; s++) {
		if (*s == '\'') {
			fputs("'\\''", f);
		} else {
			fputc(*s, f);
		}
	}
	fputc('\'', f);
}

// Écrit un texte formé en mémoire (open_memstream) dans le nouveau dossier.
[[nodiscard]] static bool ecrire_flux(struct reprise *r, const char *nom, char *d, size_t n, mode_t mode)
{
	bool ok = d != nullptr && ecrire_fichier(r, nom, d, n, mode);
	if (d == nullptr) {
		dire("mémoire épuisée");
	}
	free(d);
	return ok;
}

[[nodiscard]] static bool ecrire_retour(struct reprise *r)
{
	char *d = nullptr;
	size_t n = 0;
	FILE *f = open_memstream(&d, &n);
	if (f == nullptr) {
		dire("mémoire épuisée");
		return false;
	}
	char h[2 * EMPREINTE + 1];
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		hex(r->fichiers[k].empreinte, h);
		fprintf(f, "%s  %s\n", h, r->fichiers[k].ancien);
	}
	if (fclose(f) != 0 || !ecrire_flux(r, NOM_EMPREINTES_ANCIEN, d, n, 0600)) {
		return false;
	}

	d = nullptr;
	f = open_memstream(&d, &n);
	if (f == nullptr) {
		dire("mémoire épuisée");
		return false;
	}
	fprintf(f, "#!/bin/sh\n"
		   "# Retour arrière de la reprise du %s (docs/reprise.md, « Retour arrière »).\n"
		   "# Écrit par caster-reprise %s. Utilisation :\n"
		   "#   sh %s                                  vérifier l'ancien dossier, puis dire quoi faire\n"
		   "#   sh %s \"ARRÊT DU NOUVEAU\" \"DÉMARRAGE DE L'ANCIEN\"   vérifier, puis lancer ces deux commandes\n"
		   "set -u\n"
		   "cd \"$(dirname \"$0\")\" || exit 1\n"
		   "ANCIEN=",
		r->date, CASTER_VERSION, NOM_SCRIPT, NOM_SCRIPT);
	apostrophes(f, r->ancien_dossier);
	fprintf(f, "\nCONFIG=");
	apostrophes(f, r->ancien_config);
	fprintf(f,
		"\n"
		"echo \"Vérification de l'ancien dossier : $ANCIEN\"\n"
		"if ! sha256sum --quiet --strict -c %s; then\n"
		"  echo \"ATTENTION : l'ancien dossier a changé depuis la reprise (fichiers ci-dessus).\" >&2\n"
		"  echo \"Rien n'est lancé. Vérifier ces fichiers avant de relancer l'ancien caster.\" >&2\n"
		"  exit 1\n"
		"fi\n"
		"echo \"Ancien dossier intact : identique au jour de la reprise.\"\n"
		"if [ $# -eq 2 ]; then\n"
		"  echo \"Arrêt du nouveau caster : $1\"\n"
		"  sh -c \"$1\" || { echo \"Échec de l'arrêt du nouveau caster : rien d'autre n'est fait.\" >&2; exit 1; }\n"
		"  echo \"Démarrage de l'ancien caster : $2\"\n"
		"  sh -c \"$2\" || { echo \"Échec du démarrage de l'ancien caster.\" >&2; exit 1; }\n"
		"  echo \"Retour arrière fait.\"\n"
		"elif [ $# -eq 0 ]; then\n"
		"  echo \"Pour revenir à l'ancien caster :\"\n"
		"  echo \"  1. arrêter le nouveau caster ;\"\n"
		"  echo \"  2. relancer l'ancien caster avec sa configuration d'origine : -c $CONFIG\"\n"
		"else\n"
		"  echo \"Utilisation : sh %s [\\\"ARRÊT DU NOUVEAU\\\" \\\"DÉMARRAGE DE L'ANCIEN\\\"]\" >&2\n"
		"  exit 2\n"
		"fi\n",
		NOM_EMPREINTES_ANCIEN, NOM_SCRIPT);
	if (fclose(f) != 0 || !ecrire_flux(r, NOM_SCRIPT, d, n, 0700)) {
		return false;
	}

	d = nullptr;
	f = open_memstream(&d, &n);
	if (f == nullptr) {
		dire("mémoire épuisée");
		return false;
	}
	fprintf(f,
		"Retour arrière : revenir à l'ancien caster\n"
		"==========================================\n\n"
		"Reprise faite le %s par caster-reprise %s.\n\n"
		"Ancien dossier : %s\n"
		"Nouveau dossier : %s\n\n"
		"1. L'ancien dossier n'a pas été modifié : caster-reprise l'a seulement lu. Les empreintes\n"
		"   SHA-256 de ses fichiers, prises au début de la reprise, sont dans %s.\n"
		"2. Pour revenir en arrière (voir aussi docs/reprise.md, « Retour arrière ») :\n"
		"     sh %s/%s\n"
		"   vérifie que l'ancien dossier est toujours celui du jour de la reprise, puis dit quoi faire ;\n"
		"     sh %s/%s \"COMMANDE D'ARRÊT DU NOUVEAU\" \"COMMANDE DE DÉMARRAGE DE L'ANCIEN\"\n"
		"   fait la même vérification, puis lance ces deux commandes, dans cet ordre.\n"
		"3. Rien d'autre à défaire : le nouveau caster n'écrit jamais dans l'ancien dossier, sauf ses\n"
		"   journaux si caster.yaml leur donne un chemin absolu commun (voir le rapport, « journal »).\n"
		"4. Le nouveau dossier peut être gardé pour comprendre ce qui n'allait pas (rapport : %s).\n",
		r->date, CASTER_VERSION, r->ancien_dossier, dossier_annonce(r), NOM_EMPREINTES_ANCIEN,
		dossier_annonce(r), NOM_SCRIPT, dossier_annonce(r), NOM_SCRIPT, NOM_RAPPORT);
	if (fclose(f) != 0) {
		free(d);
		dire("mémoire épuisée");
		return false;
	}
	return ecrire_flux(r, NOM_NOTE, d, n, 0600);
}

// Fichiers qui portent des secrets : caster.yaml (jetons), comptes, filtres (mots de passe),
// clé privée TLS.
[[nodiscard]] static bool porte_secret(const struct fichier_repris *f)
{
	return f->est_config || f->genre == FG_SOURCE_AUTH || f->genre == FG_HOST_AUTH || f->genre == FG_FILTRE ||
	       f->genre == FG_TLS_CLE;
}

[[nodiscard]] static bool ecrire_nouveau(struct reprise *r)
{
	// Dossier temporaire voisin, 0700 (mkdtemp) ; renommé en nom final à la toute fin (publier).
	if (mkdtemp(r->nouveau_dossier) == nullptr) {
		dire("%s : %s", r->nouveau_dossier, strerror(errno));
		return false;
	}
	if (!noter_cree(r, r->nouveau_dossier)) {
		dire("mémoire épuisée");
		return false;
	}
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		const struct fichier_repris *f = &r->fichiers[k];
		const char *d = f->ecrit != nullptr ? f->ecrit : f->contenu;
		size_t n = f->ecrit != nullptr ? f->taille_ecrit : f->taille;
		mode_t mode = f->mode;
		if (porte_secret(f)) {
			// Mots de passe, jetons ou clé : toujours 0600, quels que soient les droits d'origine.
			mode = 0600;
			if ((f->mode & 0077) != 0) {
				rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "droits resserrés", f->nom,
						"%04o dans l'ancien dossier, 0600 dans le nouveau : le fichier porte des "
						"mots de passe, des jetons ou une clé",
						(unsigned int)f->mode);
			}
		}
		if (!ecrire_fichier(r, f->nom, d, n, mode)) {
			return false;
		}
	}
	return ecrire_retour(r);
}

// Publie le dossier temporaire sous son nom final, d'un seul rename : le dossier final n'existe
// jamais à moitié. Refuse si le nom final a été pris entre-temps (rename remplacerait un
// dossier vide).
[[nodiscard]] static bool synchroniser_dossier(const char *chemin);

[[nodiscard]] static bool publier(struct reprise *r)
{
#ifdef CASTER_ESSAIS
	// Essais (tests/reprise.py) : arrêt brutal ou échec juste avant le rename.
	const char *essai = getenv("CASTER_REPRISE_ESSAI");
	if (essai != nullptr && strcmp(essai, "arret") == 0) {
		(void)raise(SIGKILL);
	}
	if (essai != nullptr && strcmp(essai, "echec") == 0) {
		dire("%s : échec simulé (essai)", r->nouveau_final);
		return false;
	}
#endif
	struct stat st;
	if (lstat(r->nouveau_final, &st) == 0 || errno != ENOENT) {
		dire("%s existe maintenant : la reprise n'écrase rien", r->nouveau_final);
		return false;
	}
	if (rename(r->nouveau_dossier, r->nouveau_final) != 0) {
		dire("%s : %s", r->nouveau_final, strerror(errno));
		return false;
	}
	// Le rename est fait : plus rien à retirer en cas d'échec de la suite.
	for (size_t k = 0; k < r->nb_crees; k++) {
		free(r->crees[k]);
	}
	r->nb_crees = 0;
	char *parent = strdup(r->nouveau_final);
	if (parent == nullptr) {
		dire("mémoire épuisée");
		return false;
	}
	char *barre = strrchr(parent, '/');
	if (barre == parent) {
		barre[1] = '\0';
	} else if (barre != nullptr) {
		*barre = '\0';
	}
	bool ok = synchroniser_dossier(parent);
	free(parent);
	return ok;
}

// Les entrées du nouveau dossier sont écrites sur le disque (après fsync de chaque fichier).
[[nodiscard]] static bool synchroniser_dossier(const char *chemin)
{
	int fd = open(chemin, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	bool ok = fd >= 0 && fsync(fd) == 0;
	if (fd >= 0 && close(fd) != 0) {
		ok = false;
	}
	if (!ok) {
		dire("%s : écriture sur le disque impossible (%s)", chemin, strerror(errno));
	}
	return ok;
}

// Chemin absolu canonique d'un dossier (liens résolus), par fchdir + getcwd : realpath n'est
// pas dans la base POSIX visible sous _POSIX_C_SOURCE seul. Le dossier courant est rétabli.
[[nodiscard]] static char *dossier_absolu(const char *chemin)
{
	int ici = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (ici < 0) {
		return nullptr;
	}
	char *resultat = nullptr;
	int fd = open(chemin, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd >= 0 && fchdir(fd) == 0) {
		size_t taille = 256;
		for (;;) {
			char *tampon = malloc(taille);
			if (tampon == nullptr) {
				break;
			}
			if (getcwd(tampon, taille) != nullptr) {
				resultat = tampon;
				break;
			}
			free(tampon);
			if (errno != ERANGE || ckd_mul(&taille, taille, 2)) {
				break;
			}
		}
		if (fchdir(ici) != 0) {
			// Impossible de revenir : on abandonne plutôt que de travailler ailleurs.
			free(resultat);
			resultat = nullptr;
			dire("retour au dossier courant impossible (%s)", strerror(errno));
			exit(SORTIE_IMPOSSIBLE);
		}
	}
	if (fd >= 0) {
		close(fd);
	}
	close(ici);
	return resultat;
}

// --- vérification ---------------------------------------------------------------------------------

// Lit un fichier du nouveau dossier (nullptr si illisible : élément REFUSÉ ajouté).
[[nodiscard]] static char *lire_nouveau(struct reprise *r, const char *nom, size_t max, size_t *taille)
{
	char *chemin = joindre(r->nouveau_dossier, nom);
	if (chemin == nullptr) {
		r->rapport.memoire_epuisee = true;
		return nullptr;
	}
	char *t = nullptr;
	struct erreur err;
	if (!fichier_lire(chemin, max, &t, taille, &err)) {
		rapport_ajouter(&r->rapport, REPRISE_ABSENT, "fichier", nom, "illisible dans le nouveau dossier : %s", err.texte);
		t = nullptr;
	}
	free(chemin);
	return t;
}

static void verifier_comptes(struct reprise *r, const struct fichier_repris *f, const char *n, size_t tn)
{
	const char *rub = f->genre == FG_SOURCE_AUTH ? "compte source.auth" : "compte host.auth";
	struct anciens_comptes a;
	if (!ancien_auth_lire(f->contenu, f->taille, &a)) {
		r->rapport.memoire_epuisee = true;
		return;
	}
	struct table_auth t;
	struct erreur err;
	if (auth_lire_texte(n, tn, &t, &err)) {
		comparer_comptes(&a, &t, rub, &r->rapport);
		for (size_t k = 0; k < t.avertissements.nb; k++) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "avertissement du nouveau caster", f->nom, "%s",
					t.avertissements.textes[k]);
		}
		auth_liberer(&t);
	} else {
		rapport_ajouter(&r->rapport, REPRISE_REFUSE, genre_nom(f), f->nom, "fichier refusé par le nouveau caster (ligne %lu : %s)",
				err.ligne, err.texte);
		lignes_refusees(n, tn, 'a', genre_nom(f), &r->rapport);
		comparer_comptes(&a, nullptr, rub, &r->rapport);
	}
	anciens_comptes_liberer(&a);
}

static void verifier_blocklist(struct reprise *r, const struct fichier_repris *f, const char *n, size_t tn)
{
	struct ancienne_blocklist a;
	if (!ancienne_blocklist_lire(f->contenu, f->taille, &a)) {
		r->rapport.memoire_epuisee = true;
		return;
	}
	struct blocklist b;
	struct erreur err;
	if (blocklist_lire_texte(n, tn, &b, &err)) {
		comparer_blocklist(&a, &b, &r->rapport);
		for (size_t k = 0; k < b.avertissements.nb; k++) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "avertissement du nouveau caster", f->nom, "%s",
					b.avertissements.textes[k]);
		}
		blocklist_liberer(&b);
	} else {
		rapport_ajouter(&r->rapport, REPRISE_REFUSE, "blocklist", f->nom, "fichier refusé par le nouveau caster (ligne %lu : %s)",
				err.ligne, err.texte);
		lignes_refusees(n, tn, 'b', "blocklist", &r->rapport);
		comparer_blocklist(&a, nullptr, &r->rapport);
	}
	ancienne_blocklist_liberer(&a);
}

static void verifier_table(struct reprise *r, const struct fichier_repris *f, const char *n, size_t tn)
{
	struct ancienne_table a;
	if (!ancienne_table_lire(f->contenu, f->taille, &a)) {
		r->rapport.memoire_epuisee = true;
		return;
	}
	struct sourcetable st;
	struct erreur err;
	if (sourcetable_lire_texte(n, tn, &st, &err)) {
		comparer_table(&a, &st, &r->rapport);
		for (size_t k = 0; k < st.avertissements.nb; k++) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "avertissement du nouveau caster", f->nom, "%s",
					st.avertissements.textes[k]);
		}
		sourcetable_liberer(&st);
	} else {
		rapport_ajouter(&r->rapport, REPRISE_REFUSE, "sourcetable", f->nom, "fichier refusé par le nouveau caster (ligne %lu : %s)",
				err.ligne, err.texte);
		lignes_refusees(n, tn, 's', "sourcetable", &r->rapport);
		comparer_table(&a, nullptr, &r->rapport);
	}
	ancienne_table_liberer(&a);
}

// Chargement complet du nouveau dossier, comme le fera le nouveau caster (`caster --check`).
static void verifier_chargement(struct reprise *r)
{
	char *chemin = joindre(r->nouveau_dossier, r->nom_config);
	if (chemin == nullptr) {
		r->rapport.memoire_epuisee = true;
		return;
	}
	struct caster_config cfg;
	struct erreur err;
	if (!config_lire_fichier(chemin, &cfg, &err)) {
		rapport_ajouter(&r->rapport, REPRISE_REFUSE, "chargement", r->nom_config,
				"le nouveau caster refuse ce caster.yaml (ligne %lu : %s) ; corriger puis relancer "
				"caster-reprise --verifier",
				err.ligne, err.texte);
		free(chemin);
		return;
	}
	for (size_t k = 0; k < cfg.nb_avertissements; k++) {
		rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "avertissement du nouveau caster", r->nom_config, "%s",
				cfg.avertissements[k]);
	}
	struct caster_fichiers fichiers;
	char *en_cause = nullptr;
	if (!fichiers_charger(chemin, &cfg, &fichiers, &en_cause, &err)) {
		const char *base = en_cause != nullptr && strrchr(en_cause, '/') != nullptr ? strrchr(en_cause, '/') + 1 : "?";
		rapport_ajouter(&r->rapport, REPRISE_REFUSE, "chargement", base,
				"le nouveau caster refuse ce fichier (ligne %lu : %s) : il ne démarrerait pas", err.ligne,
				err.texte);
		free(en_cause);
	} else {
		rapport_ajouter(&r->rapport, REPRISE_IDENTIQUE, "chargement", r->nom_config,
				"le nouveau caster lit ce dossier sans erreur (comme « caster --check »)");
		// Comportements du nouveau caster, actifs par défaut, que l'ancien n'avait pas.
		if (cfg.ban_failures > 0) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "défaut du nouveau caster", "ban_failures",
					"bannissement actif : une adresse est bannie après %lld mots de passe faux en %lld s "
					"(l'ancien ne bannissait pas) ; « ban_failures: 0 » pour l'ancien comportement",
					(long long)cfg.ban_failures, (long long)cfg.ban_window);
		}
		if (cfg.log_retention_days > 0 && (cfg.log != nullptr || cfg.access_log != nullptr)) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "défaut du nouveau caster", "log_retention_days",
					"journaux tournés chaque jour, effacés pour qu'aucune ligne ne dépasse %lld jours, ou au-delà de %lld Mio "
					"(l'ancien ne les effaçait pas) ; « log_retention_days: 0 » pour l'ancien comportement",
					(long long)cfg.log_retention_days, (long long)cfg.log_max_mb);
		}
		if (auth_chercher(&fichiers.source_auth, "*") != nullptr) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "défaut du nouveau caster", "mountpoint_name_min/max",
					"source.auth a une entrée « * » : le nouveau caster ne l'admet que pour un nom de lettres "
					"A-Z et chiffres, de %lld à %lld caractères (auth.md § 3.1) ; l'ancien admettait tout nom",
					(long long)cfg.mountpoint_name_min, (long long)cfg.mountpoint_name_max);
		}
		fichiers_liberer(&fichiers);
	}
	config_liberer(&cfg);
	free(chemin);
}

static void verifier(struct reprise *r)
{
	// caster.yaml, valeur par valeur.
	size_t tn = 0;
	char *n = lire_nouveau(r, r->nom_config, YAML_TAILLE_MAX, &tn);
	if (n != nullptr) {
		struct erreur err;
		struct yaml_noeud *arbre = yaml_lire(n, tn, &err);
		if (arbre == nullptr) {
			rapport_ajouter(&r->rapport, REPRISE_REFUSE, "caster.yaml", r->nom_config, "illisible (ligne %lu : %s)",
					err.ligne, err.texte);
		} else {
			plan_comparer(&r->plan, arbre, &r->rapport);
			yaml_liberer(arbre);
		}
		fichier_liberer(n, tn);
	}
	// Fichiers nommés, entrée par entrée.
	for (size_t k = 1; k < r->nb_fichiers; k++) {
		const struct fichier_repris *f = &r->fichiers[k];
		n = lire_nouveau(r, f->nom, f->genre == FG_BLOCKLIST ? (size_t)TAILLE_AUTRE_MAX : taille_max(f->genre), &tn);
		if (n == nullptr) {
			continue;
		}
		switch (f->genre) {
		case FG_SOURCE_AUTH:
		case FG_HOST_AUTH:
			verifier_comptes(r, f, n, tn);
			break;
		case FG_BLOCKLIST:
			verifier_blocklist(r, f, n, tn);
			break;
		case FG_SOURCETABLE:
			verifier_table(r, f, n, tn);
			break;
		case FG_FILTRE:
		case FG_TLS_CERTIFICAT:
		case FG_TLS_CLE: {
			unsigned char h[EMPREINTE];
			hacher(n, tn, h);
			if (CRYPTO_memcmp(h, f->empreinte, EMPREINTE) == 0) {
				rapport_ajouter(&r->rapport, REPRISE_IDENTIQUE, genre_nom(f), f->nom,
						"copie à l'octet près de %s (même empreinte SHA-256)", f->ancien);
			} else {
				rapport_ajouter(&r->rapport, REPRISE_DIFFERENT, genre_nom(f), f->nom,
						"différent de %s (empreinte SHA-256 différente)", f->ancien);
			}
			break;
		}
		}
		fichier_liberer(n, tn);
	}
	verifier_chargement(r);
}

// Relit chaque fichier écrit dans le nouveau dossier : son empreinte doit être celle du contenu
// prévu (copie de l'ancien, ou conversion).
static void verifier_nouveau_disque(struct reprise *r, bool verification)
{
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		const struct fichier_repris *f = &r->fichiers[k];
		unsigned char attendu[EMPREINTE];
		unsigned char lu[EMPREINTE];
		if (f->ecrit != nullptr) {
			hacher(f->ecrit, f->taille_ecrit, attendu);
		} else {
			memcpy(attendu, f->empreinte, EMPREINTE);
		}
		size_t n = 0;
		char *t = lire_nouveau(r, f->nom, f->est_config ? YAML_TAILLE_MAX : (size_t)TAILLE_AUTRE_MAX, &n);
		if (t == nullptr) {
			continue;
		}
		hacher(t, n, lu);
		fichier_liberer(t, n);
		if (CRYPTO_memcmp(attendu, lu, EMPREINTE) == 0) {
			rapport_ajouter(&r->rapport, REPRISE_IDENTIQUE, "nouveau dossier", f->nom, "%s",
					f->ecrit != nullptr ? "écrit tel que converti (empreinte relue sur le disque)"
							    : "copie à l'octet près de l'ancien (empreinte relue sur le disque)");
		} else if (verification) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "nouveau dossier", f->nom,
					"différent de ce que la reprise écrirait aujourd'hui (corrigé à la main depuis ?) : "
					"les comparaisons portent sur ce qui est sur le disque");
		} else {
			rapport_ajouter(&r->rapport, REPRISE_DIFFERENT, "nouveau dossier", f->nom,
					"relu sur le disque, différent de ce qui a été écrit");
		}
	}
}

// Relit l'ancien dossier : chaque fichier doit avoir l'empreinte du début.
static void verifier_ancien_intact(struct reprise *r, const char *quand)
{
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		const struct fichier_repris *f = &r->fichiers[k];
		char *t = nullptr;
		size_t n = 0;
		struct erreur err;
		unsigned char h[EMPREINTE];
		if (!fichier_lire(f->ancien, f->est_config ? YAML_TAILLE_MAX : taille_max(f->genre), &t, &n, &err)) {
			rapport_ajouter(&r->rapport, REPRISE_DIFFERENT, "ancien dossier", f->ancien, "illisible %s : %s", quand,
					err.texte);
			continue;
		}
		hacher(t, n, h);
		fichier_liberer(t, n);
		if (CRYPTO_memcmp(h, f->empreinte, EMPREINTE) == 0) {
			rapport_ajouter(&r->rapport, REPRISE_IDENTIQUE, "ancien dossier", f->ancien, "inchangé %s (même empreinte)",
					quand);
		} else {
			rapport_ajouter(&r->rapport, REPRISE_DIFFERENT, "ancien dossier", f->ancien,
					"modifié %s : refaire la reprise", quand);
		}
	}
}

// --verifier : l'ancien a-t-il changé depuis la reprise (empreintes-ancien.sha256) ?
static void comparer_empreintes_reprise(struct reprise *r)
{
	size_t n = 0;
	char *t = lire_nouveau(r, NOM_EMPREINTES_ANCIEN, (size_t)1024 * 1024, &n);
	if (t == nullptr) {
		return;
	}
	char h[2 * EMPREINTE + 1];
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		const struct fichier_repris *f = &r->fichiers[k];
		hex(f->empreinte, h);
		size_t lc = strlen(f->ancien);
		bool trouve = false;
		bool meme = false;
		struct lignes l;
		const char *d;
		size_t m;
		lignes_debut(&l, t, n);
		while (lignes_suivante(&l, &d, &m)) {
			if (m == 2 * EMPREINTE + 2 + lc && memcmp(d + 2 * EMPREINTE + 2, f->ancien, lc) == 0) {
				trouve = true;
				meme = memcmp(d, h, 2 * EMPREINTE) == 0;
			}
		}
		if (!trouve) {
			rapport_ajouter(&r->rapport, REPRISE_EN_PLUS, "ancien dossier", f->ancien,
					"fichier nommé aujourd'hui par caster.yaml, absent des empreintes de la reprise");
		} else if (!meme) {
			rapport_ajouter(&r->rapport, REPRISE_DIFFERENT, "ancien dossier", f->ancien,
					"modifié depuis la reprise : refaire la reprise (ou reporter le changement à la main)");
		} else {
			rapport_ajouter(&r->rapport, REPRISE_IDENTIQUE, "ancien dossier", f->ancien, "inchangé depuis la reprise");
		}
	}
	fichier_liberer(t, n);
}

static void ecrire_entete(const struct reprise *r, FILE *f, bool verification)
{
	size_t ecarts = rapport_ecarts(&r->rapport);
	fprintf(f, "%s de l'ancien caster (caster-reprise %s)\n", verification ? "Vérification de la reprise" : "Reprise",
		CASTER_VERSION);
	fprintf(f, "Date : %s\n", r->date);
	fprintf(f, "Ancien dossier : %s (lu seulement, jamais modifié)\n", r->ancien_dossier);
	fprintf(f, "Nouveau dossier : %s\n", dossier_annonce(r));
	if (ecarts == 0) {
		fprintf(f, "Verdict : AUCUN ÉCART. Tout est repris à l'identique ou converti au même sens.\n");
	} else {
		fprintf(f, "Verdict : %zu ÉCART(S) À DÉCIDER. Ne pas mettre le nouveau dossier en service avant de les "
			   "avoir réglés (docs/reprise.md).\n",
			ecarts);
	}
	fprintf(f, "\nTotaux :\n");
	rapport_totaux(&r->rapport, f);
}

[[nodiscard]] static bool ecrire_rapport(struct reprise *r)
{
	char *d = nullptr;
	size_t n = 0;
	FILE *f = open_memstream(&d, &n);
	if (f == nullptr) {
		dire("mémoire épuisée");
		return false;
	}
	ecrire_entete(r, f, false);
	char h[2 * EMPREINTE + 1];
	fprintf(f, "\nEmpreintes SHA-256 de l'ancien dossier, au début (aussi dans %s) :\n", NOM_EMPREINTES_ANCIEN);
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		hex(r->fichiers[k].empreinte, h);
		fprintf(f, "  %s  %s\n", h, r->fichiers[k].ancien);
	}
	fprintf(f, "\nEmpreintes SHA-256 du nouveau dossier (aussi dans %s) :\n", NOM_EMPREINTES_NOUVEAU);
	char *m = nullptr;
	size_t mn = 0;
	FILE *mf = open_memstream(&m, &mn);
	if (mf == nullptr) {
		fclose(f);
		free(d);
		dire("mémoire épuisée");
		return false;
	}
	for (size_t k = 0; k < r->nb_fichiers; k++) {
		const struct fichier_repris *fr = &r->fichiers[k];
		unsigned char e[EMPREINTE];
		if (fr->ecrit != nullptr) {
			hacher(fr->ecrit, fr->taille_ecrit, e);
		} else {
			memcpy(e, fr->empreinte, EMPREINTE);
		}
		hex(e, h);
		fprintf(f, "  %s  %s%s\n", h, fr->nom, fr->ecrit != nullptr ? " (converti)" : " (copie à l'octet près)");
		fprintf(mf, "%s  %s\n", h, fr->nom);
	}
	fprintf(f, "\nDétail (un élément par réglage, compte, point de montage, règle et fichier) :\n");
	rapport_ecrire(&r->rapport, f, true);
	bool ok = fclose(mf) == 0 && ecrire_flux(r, NOM_EMPREINTES_NOUVEAU, m, mn, 0600);
	if (fclose(f) != 0) {
		free(d);
		dire("mémoire épuisée");
		return false;
	}
	return ok && ecrire_flux(r, NOM_RAPPORT, d, n, 0600);
}

// Fichiers de l'ancien dossier que caster.yaml ne nomme pas : listés, jamais copiés.
static void lister_non_repris(struct reprise *r)
{
	DIR *dir = opendir(r->ancien_dossier);
	if (dir == nullptr) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(dir)) != nullptr) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
			continue;
		}
		char *c = joindre(r->ancien_dossier, e->d_name);
		if (c == nullptr) {
			r->rapport.memoire_epuisee = true;
			break;
		}
		// Même fichier (même identité), quelle que soit l'écriture du chemin (« ./source.auth »).
		bool repris = false;
		struct stat st;
		if (stat(c, &st) == 0) {
			for (size_t k = 0; k < r->nb_fichiers && !repris; k++) {
				repris = r->fichiers[k].dev == st.st_dev && r->fichiers[k].ino == st.st_ino;
			}
		}
		bool dossier = lstat(c, &st) == 0 && S_ISDIR(st.st_mode);
		free(c);
		if (dossier) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "dossier non repris", e->d_name,
					"sous-dossier de l'ancien dossier : seuls les fichiers nommés par caster.yaml en sont repris");
		} else if (!repris) {
			rapport_ajouter(&r->rapport, REPRISE_REMARQUE, "fichier non repris", e->d_name,
					"dans l'ancien dossier, non nommé par caster.yaml : ni lu ni copié (journal, sauvegarde…)");
		}
	}
	closedir(dir);
}

static void usage(FILE *f)
{
	fprintf(f, "Utilisation :\n"
		   "  caster-reprise [--config NOM] [--detail] ANCIEN NOUVEAU\n"
		   "      reprend le dossier ANCIEN (jamais modifié) dans NOUVEAU (qui ne doit pas exister)\n"
		   "  caster-reprise --verifier [--config NOM] [--detail] ANCIEN NOUVEAU\n"
		   "      refait seulement la vérification, sans rien écrire\n"
		   "  --config NOM  nom du fichier de configuration dans ANCIEN (défaut : caster.yaml)\n"
		   "  --detail      écrire aussi les éléments identiques sur la sortie\n"
		   "  --version, -h, --help\n"
		   "Sortie : 0 aucun écart ; 1 écarts à décider ; 2 mauvaise utilisation ; 3 reprise impossible.\n"
		   "Voir docs/reprise.md.\n");
}

int main(int argc, char **argv) // nodiscard: non, point d'entrée du programme
{
	filtre_initialiser();
	struct reprise r = { .nom_config = "caster.yaml" };
	bool verification = false;
	bool detail = false;
	const char *positionnels[2] = {};
	size_t nb_pos = 0;
	for (int k = 1; k < argc; k++) {
		const char *a = argv[k];
		if (strcmp(a, "--verifier") == 0) {
			verification = true;
		} else if (strcmp(a, "--detail") == 0) {
			detail = true;
		} else if (strcmp(a, "--config") == 0) {
			if (k + 1 >= argc) {
				usage(stderr);
				return SORTIE_USAGE;
			}
			r.nom_config = argv[++k];
		} else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
			usage(stdout);
			return SORTIE_OK;
		} else if (strcmp(a, "--version") == 0) {
			printf("caster-reprise %s\n", CASTER_VERSION);
			return SORTIE_OK;
		} else if (a[0] == '-' && a[1] != '\0') {
			dire("option inconnue : %s", a);
			usage(stderr);
			return SORTIE_USAGE;
		} else if (nb_pos < 2) {
			positionnels[nb_pos++] = a;
		} else {
			usage(stderr);
			return SORTIE_USAGE;
		}
	}
	if (nb_pos != 2 || !nom_sur(r.nom_config)) {
		if (nb_pos == 2) {
			dire("--config : un nom de fichier simple est attendu (sans « / »)");
		}
		usage(stderr);
		return SORTIE_USAGE;
	}
	if (!chemin_sur(positionnels[0]) || !chemin_sur(positionnels[1])) {
		dire("chemin non pris en charge (caractère de contrôle ou « \\ »)");
		return SORTIE_USAGE;
	}

	time_t maintenant = time(nullptr);
	struct tm tm;
	if (localtime_r(&maintenant, &tm) == nullptr ||
	    strftime(r.date, sizeof r.date, "%Y-%m-%d %H:%M:%S %z", &tm) == 0) {
		snprintf(r.date, sizeof r.date, "(date inconnue)");
	}

	int code = SORTIE_IMPOSSIBLE;
	r.ancien_dossier = dossier_absolu(positionnels[0]);
	struct stat st;
	if (r.ancien_dossier == nullptr || stat(r.ancien_dossier, &st) != 0 || !S_ISDIR(st.st_mode)) {
		dire("%s : dossier de l'ancien caster introuvable", positionnels[0]);
		goto fin;
	}
	if (!chemin_sur(r.ancien_dossier)) {
		dire("chemin de l'ancien dossier non pris en charge");
		goto fin;
	}
	if (verification) {
		r.nouveau_dossier = dossier_absolu(positionnels[1]);
		if (r.nouveau_dossier == nullptr) {
			dire("%s : nouveau dossier introuvable", positionnels[1]);
			goto fin;
		}
	} else {
		if (lstat(positionnels[1], &st) == 0 || errno != ENOENT) {
			dire("%s existe déjà : la reprise écrit toujours dans un dossier neuf (rien n'est écrasé)",
			     positionnels[1]);
			goto fin;
		}
		// Dossier parent existant ; nouveau dossier = parent absolu + nom.
		char *copie = strdup(positionnels[1]);
		if (copie == nullptr) {
			dire("mémoire épuisée");
			goto fin;
		}
		size_t l = strlen(copie);
		while (l > 1 && copie[l - 1] == '/') {
			copie[--l] = '\0';
		}
		char *barre = strrchr(copie, '/');
		const char *nom = barre != nullptr ? barre + 1 : copie;
		const char *parent = barre == nullptr ? "." : (barre == copie ? "/" : copie);
		if (barre != nullptr && barre != copie) {
			*barre = '\0';
		}
		char *parent_abs = nom_sur(nom) ? dossier_absolu(parent) : nullptr;
		if (parent_abs == nullptr) {
			dire("%s : dossier parent introuvable, ou nom non pris en charge", positionnels[1]);
			free(copie);
			goto fin;
		}
		r.nouveau_dossier = strcmp(parent_abs, "/") == 0 ? joindre("", nom) : joindre(parent_abs, nom);
		free(parent_abs);
		free(copie);
		if (r.nouveau_dossier == nullptr) {
			dire("mémoire épuisée");
			goto fin;
		}
	}
	size_t la = strlen(r.ancien_dossier);
	if (strcmp(r.nouveau_dossier, r.ancien_dossier) == 0 ||
	    (strncmp(r.nouveau_dossier, r.ancien_dossier, la) == 0 &&
	     (r.nouveau_dossier[la] == '/' || strcmp(r.ancien_dossier, "/") == 0))) {
		dire("le nouveau dossier ne peut pas être dans l'ancien (l'ancien ne doit jamais être modifié)");
		goto fin;
	}
	if (!verification) {
		// Tout s'écrit dans « PARENT/.NOM.reprise-XXXXXX », renommé en NOUVEAU à la fin.
		r.nouveau_final = r.nouveau_dossier;
		r.nouveau_dossier = nullptr;
		const char *barre = strrchr(r.nouveau_final, '/');
		size_t lp = (size_t)(barre - r.nouveau_final);
		const char *nom = barre + 1;
		size_t taille = lp + strlen(nom) + sizeof "/..reprise-XXXXXX";
		r.nouveau_dossier = malloc(taille);
		if (r.nouveau_dossier == nullptr) {
			dire("mémoire épuisée");
			goto fin;
		}
		(void)snprintf(r.nouveau_dossier, taille, "%.*s/.%s.reprise-XXXXXX", (int)lp, r.nouveau_final, nom);
	}
	r.ancien_config = joindre(r.ancien_dossier, r.nom_config);
	if (r.ancien_config == nullptr) {
		dire("mémoire épuisée");
		goto fin;
	}
	if (!preparer(&r)) {
		goto fin;
	}
	if (!verification) {
		if (!ecrire_nouveau(&r)) {
			tout_retirer(&r);
			dire("reprise abandonnée : le nouveau dossier est retiré, l'ancien n'a pas été touché");
			goto fin;
		}
	} else {
		comparer_empreintes_reprise(&r);
	}
	lister_non_repris(&r);
	verifier_nouveau_disque(&r, verification);
	verifier(&r);
	verifier_ancien_intact(&r, verification ? "pendant la vérification" : "pendant la reprise");
	if (!verification && (!ecrire_rapport(&r) || !synchroniser_dossier(r.nouveau_dossier) || !publier(&r))) {
		tout_retirer(&r);
		dire("reprise abandonnée : le nouveau dossier est retiré, l'ancien n'a pas été touché");
		goto fin;
	}
	ecrire_entete(&r, stdout, verification);
	printf("\n%s :\n", detail ? "Détail" : "Éléments à lire (tout sauf IDENTIQUE)");
	rapport_ecrire(&r.rapport, stdout, detail);
	if (!verification) {
		printf("\nRapport complet : %s/%s\nRetour arrière : %s/%s (et %s)\n", r.nouveau_final, NOM_RAPPORT,
		       r.nouveau_final, NOM_NOTE, NOM_SCRIPT);
	}
	code = rapport_ecarts(&r.rapport) == 0 ? SORTIE_OK : SORTIE_ECARTS;
fin:
	if (fflush(stdout) != 0 && code == SORTIE_OK) {
		code = SORTIE_IMPOSSIBLE;
	}
	liberer(&r);
	return code;
}
