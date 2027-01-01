/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Import local des accès déjà distribués aux bases. Aucun secret sur la ligne de commande. */
#include "reprise_bases.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "castercfg.h"
#include "mh_common.h"
#include "nom_flux.h"
#include "noms_montages.h"
#include "text.h"

enum { BASES_MAX = 10000, SECRET_MAX = 256 };
struct source {
	char mp[101], compte[101], secret[SECRET_MAX + 1];
	unsigned ligne;
};

/* Distinguer une fin de fichier propre d'une ligne vide. Ne pas tronquer les
 * secrets, même en présence d'un octet nul ou d'une ligne trop longue. */
static int lire(char *s, size_t cap)
{
	size_t n = 0;
	int c;
	while ((c = fgetc(stdin)) != '\n' && c != EOF) {
		if (!c || n + 1 >= cap)
			return -1;
		s[n++] = (char)c;
	}
	if (ferror(stdin))
		return -1;
	if (c == EOF && n == 0)
		return 0;
	if (n && s[n - 1] == '\r' && c == '\n')
		n--;
	s[n] = 0;
	return 1;
}

/* Refuser les caractères que la publication du caster remplacerait. Un
 * mot de passe doit être donné en clair, jamais sous forme d'empreinte. */
static bool valable(const char *s, size_t max)
{
	size_t n = strlen(s);
	if (!n || n > max || !mh_utf8_valid(s, n) || s[0] == ' ' || s[n - 1] == ' ')
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 32 || c == 127 || c == ':' || c == ';')
			return false;
	}
	return true;
}

static bool analyser(char *mp, struct source *b)
{
	char *compte = strchr(mp, '\t');
	if (!compte)
		return false;
	*compte++ = 0;
	char *secret = strchr(compte, '\t');
	if (!secret)
		return false;
	*secret++ = 0;
	if (!mh_valid_mountpoint(mp, strlen(mp)) || !strcmp(mp, ".") || !strcmp(mp, "..") ||
	    !valable(compte, sizeof b->compte - 1) || strchr(compte, '*') || !valable(secret, SECRET_MAX) ||
	    (secret[0] == '$' && strchr(secret + 1, '$')))
		return false;
	memcpy(b->mp, mp, strlen(mp) + 1);
	memcpy(b->compte, compte, strlen(compte) + 1);
	memcpy(b->secret, secret, strlen(secret) + 1);
	return true;
}

static int comparer(const void *a, const void *b)
{
	const struct source *const *x = a, *const *y = b;
	int c = strcasecmp((*x)->mp, (*y)->mp);
	return c ? c : ((*x)->ligne > (*y)->ligne) - ((*x)->ligne < (*y)->ligne);
}

static int importer(mh_db *db, const mh_config *cfg, struct source *b, bool appliquer)
{
	char ligne[512];
	if (lire(ligne, sizeof ligne) != 1 || strcmp(ligne, "mountpoint\tuser\tpassword")) {
		mh_wipe(ligne, sizeof ligne);
		fputs("Ligne 1 : en-tête TSV attendu (mountpoint, user, password).\n", stderr);
		return 1;
	}
	unsigned nb = 0, erreurs = 0;
	for (;;) {
		int r = lire(ligne, sizeof ligne);
		if (!r)
			break;
		if (r < 0 || nb == BASES_MAX) {
			mh_wipe(ligne, sizeof ligne);
			fprintf(stderr, "Ligne %u : lecture impossible ou limite dépassée.\n", nb + 2);
			return 1;
		}
		b[nb].ligne = nb + 2;
		if (!analyser(ligne, &b[nb])) {
			fprintf(stderr, "Ligne %u : vérifier les trois champs et leurs caractères.\n", nb + 2);
			erreurs++;
		}
		mh_wipe(ligne, sizeof ligne);
		nb++;
	}
	if (!nb || erreurs) {
		fputs(!nb ? "Fichier vide.\n" : "Lot refusé en entier.\n", stderr);
		return 1;
	}
	const struct source **ordre = calloc(nb, sizeof *ordre);
	if (!ordre)
		return 1;
	for (unsigned i = 0; i < nb; i++)
		ordre[i] = &b[i];
	qsort(ordre, nb, sizeof *ordre, comparer);
	for (unsigned i = 1; i < nb; i++)
		if (!strcasecmp(ordre[i - 1]->mp, ordre[i]->mp)) {
			fprintf(stderr, "Ligne %u : doublon de la ligne %u.\n", ordre[i]->ligne, ordre[i - 1]->ligne);
			erreurs++;
		}
	free(ordre);
	if (erreurs)
		return 1;

	/* Ne prendre de verrou qu'après la dernière ligne. À l'application,
	 * contrôler à nouveau les noms sans laisser une création s'intercaler. */
	if (mh_db_begin(db) != 0)
		return 1;
	if (appliquer) {
		PGresult *r = mh_q(db, "LOCK TABLE bases, transform_rules, ssr_config IN SHARE ROW EXCLUSIVE MODE NOWAIT",
				   0, nullptr, nullptr);
		bool ok = mh_db_ok(r);
		PQclear(r);
		if (!ok) {
			fputs("Catalogue indisponible. Réessayer plus tard.\n", stderr);
			goto annuler;
		}
	}
	for (unsigned i = 0; i < nb; i++) {
		enum mh_nom etat = mh_nom_montage(db, cfg, b[i].mp, false, false, true);
		if (etat == MH_NOM_ERREUR)
			goto annuler;
		if (etat != MH_NOM_LIBRE) {
			fprintf(stderr, "Ligne %u : nom %s.\n", b[i].ligne, etat == MH_NOM_RESERVE ? "réservé" : "occupé");
			erreurs++;
		} else if (!appliquer)
			printf("Ligne %u : %s, à créer\n", b[i].ligne, b[i].mp);
	}
	if (erreurs)
		goto annuler;
	if (!appliquer) {
		mh_db_rollback(db);
		printf("Aperçu de %u base(s). Aucune écriture. Ajouter --apply pour confirmer.\n", nb);
		return 0;
	}
	for (unsigned i = 0; i < nb; i++) {
		const char *v[] = {b[i].mp, b[i].compte, b[i].secret};
		PGresult *r = mh_q(db, "INSERT INTO bases (mountpoint,origin,state,identifier,country,network,"
				   "qc_enabled,source_user,source_password) VALUES ($1,'local','active',$1,'','',true,$2,$3)",
				   3, v, nullptr);
		bool ok = mh_relais_modifie(r);
		PQclear(r);
		if (!ok) {
			fprintf(stderr, "Ligne %u : création refusée.\n", b[i].ligne);
			goto annuler;
		}
	}
	if (mh_db_commit(db) != 0) {
		fputs("Confirmation indisponible. Vérifier la liste des bases avant de recommencer.\n", stderr);
		return 1;
	}
	printf("%u base%s enregistrée%s.\n", nb, nb > 1 ? "s" : "", nb > 1 ? "s" : "");
	char err[512];
	if (mh_caster_sync_forced(db, cfg, err, sizeof err) < 0) {
		fputs("Bases enregistrées. Vérifier le caster puis lancer hubctl caster-sync sans réimporter.\n", stderr);
		return 3;
	}
	puts("Configuration du caster rechargée.");
	return 0;
annuler:
	mh_db_rollback(db);
	fputs("Import annulé. Aucune base ajoutée.\n", stderr);
	return 1;
}

int mh_reprise_bases(mh_db *db, const mh_config *cfg, bool appliquer)
{
	if (isatty(STDIN_FILENO)) {
		fputs("Rediriger le fichier TSV sur l'entrée standard.\n", stderr);
		return 1;
	}
	struct source *b = calloc(BASES_MAX, sizeof *b);
	if (!b)
		return 1;
	int rc = importer(db, cfg, b, appliquer);
	mh_wipe(b, BASES_MAX * sizeof *b);
	free(b);
	return rc;
}
