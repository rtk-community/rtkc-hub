/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * Prévisualisation hors ligne des catalogues NTRIP. Voir mh_amonts.md.
 * Seules les références numériques des lignes sortent du programme.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "mh_amonts_table.h"

#include "mh_common.h"

enum { AMONTS_MAX = 16 };

/* Déclaration sur la collecte passée. Aucun certificat n'est lu par cet outil. */
typedef enum { INCONNU, CLAIR, VERIFIE, ECHEC_TLS } tls_declare;
static const char *const declarations[] = {
	[INCONNU] = "inconnu", [CLAIR] = "clair", [VERIFIE] = "verifie", [ECHEC_TLS] = "invalide",
};

typedef struct {
	unsigned age_max;
	bool tls_strict, afficher_tls, comparaison, dater;
	time_t reference;
} politique;

typedef struct {
	const char *chemin, *precedent; /* empruntés à argv, précédent facultatif */
	unsigned priorite, age;
	bool age_auto;
	tls_declare tls;
} catalogue;

typedef struct {
	unsigned priorite;
	size_t ligne;
} origine;

typedef enum {
	RETENU, DOUBLON, CONFLIT_LOCAL, CONFLIT_AMONT, VIRTUEL, INVALIDE, OBSOLETE,
	TLS_INVALIDE, TLS_NON_CHIFFRE, TLS_NON_RENSEIGNE,
	COMPARE, DISPARU, INDISPONIBLE, PRECEDENT_INDISPONIBLE,
} statut;

typedef struct {
	char nom[NOM_MAX + 1]; /* copie du seul champ nécessaire à la fusion, terminée par zéro */
	origine source, reference;
	statut etat;
	tls_declare tls;
} decision;

typedef struct {
	decision *lignes; /* tableau de DECISIONS_MAX éléments, propriété de main */
	size_t n;
} rapport;

NODISCARD static bool entier(const char *s, unsigned *n)
{
	*n = 0;
	if (!*s)
		return false;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || ckd_mul(n, *n, 10u) || ckd_add(n, *n, (unsigned)(*s - '0')))
			return false;
	}
	return true;
}

NODISCARD static bool declaration(const char *s, tls_declare *etat)
{
	for (size_t i = 0; i < sizeof declarations / sizeof declarations[0]; i++)
		if (!strcmp(s, declarations[i])) {
			*etat = (tls_declare)i;
			return true;
		}
	return false;
}

NODISCARD static bool chemin_local(const char *s)
{
	return *s && !strstr(s, "://") && strncmp(s, "//", 2);
}

NODISCARD static bool arguments(int argc, char **argv, catalogue *c, size_t *n, politique *p)
{
	if (argc < 10 || argc > 7 + 8 * AMONTS_MAX ||
	    strcmp(argv[1], "--age-max") || !entier(argv[2], &p->age_max) || strcmp(argv[3], "--local") ||
	    !entier(argv[4], &c[0].age))
		return false;
	c[0].chemin = argv[5];
	*n = 1;
	p->tls_strict = !strcmp(argv[6], "--tls-strict");
	p->afficher_tls = p->tls_strict;
	p->comparaison = false;
	int i = p->tls_strict ? 7 : 6;
	while (i < argc) {
		if (argc - i < 4 || *n > AMONTS_MAX)
			return false;
		catalogue *a = &c[*n];
		a->age_auto = !strcmp(argv[i + 2], "auto");
		p->dater = p->dater || a->age_auto;
		if (strcmp(argv[i], "--amont") || !entier(argv[i + 1], &a->priorite) ||
		    !a->priorite || a->priorite > 65535 || (!a->age_auto && !entier(argv[i + 2], &a->age)))
			return false;
		for (size_t j = 1; j < *n; j++)
			if (a->priorite == c[j].priorite)
				return false;
		a->chemin = argv[i + 3];
		i += 4;
		if (i < argc && !strcmp(argv[i], "--tls")) {
			if (argc - i < 2 || !declaration(argv[i + 1], &a->tls))
				return false;
			p->afficher_tls = true;
			i += 2;
		}
		if (i < argc && !strcmp(argv[i], "--precedent")) {
			if (argc - i < 2 || !strncmp(argv[i + 1], "--", 2) || !chemin_local(argv[i + 1]))
				return false;
			a->precedent = argv[i + 1];
			p->comparaison = true;
			i += 2;
		}
		(*n)++;
	}
	for (size_t j = 0; j < *n; j++)
		if (!chemin_local(c[j].chemin))
			return false;
	return true;
}

/* Seule la copie courante en mode auto demande une date. L'âge porte sur le même
 * descripteur que la lecture, même si le collecteur remplace le fichier entre-temps. */
NODISCARD static statut lire(const char *chemin, char *buf, size_t *n, const politique *datation)
{
	int fd = open(chemin, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return INDISPONIBLE;
	struct stat st;
	statut etat = INDISPONIBLE;
	*n = 0;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > FICHIER_MAX)
		goto fin;
	if (datation) {
		unsigned age;
		if (st.st_mtime > datation->reference)
			goto fin;
		if (ckd_sub(&age, datation->reference, st.st_mtime) || age > datation->age_max) {
			etat = OBSOLETE;
			goto fin;
		}
	}
	for (;;) {
		ssize_t lu = read(fd, buf + *n, FICHIER_MAX + 1 - *n);
		if (lu < 0 && errno == EINTR)
			continue;
		if (lu < 0)
			goto fin;
		if (!lu)
			break;
		if (ckd_add(n, *n, (size_t)lu) || *n > FICHIER_MAX)
			goto fin;
	}
	if (*n == (size_t)st.st_size)
		etat = RETENU;
fin:
	return close(fd) == 0 ? etat : INDISPONIBLE;
}

NODISCARD static statut admissibilite(const catalogue *c, const politique *p)
{
	if (c->priorite) {
		if (c->tls == ECHEC_TLS)
			return TLS_INVALIDE;
		if (p->tls_strict && c->tls != VERIFIE)
			return c->tls == CLAIR ? TLS_NON_CHIFFRE : TLS_NON_RENSEIGNE;
	}
	return c->age > p->age_max ? OBSOLETE : RETENU;
}

/* La ligne 0 désigne un diagnostic sur l'origine. Seul DISPARU renvoie à la copie précédente. */
NODISCARD static const char *diagnostic(const catalogue *c, rapport *r, statut etat, size_t precedente)
{
	if (r->n == DECISIONS_MAX)
		return mh_amonts_limite;
	r->lignes[r->n++] = (decision){.source = {c->priorite, 0}, .etat = etat, .tls = c->tls,
				       .reference = {c->priorite, precedente}};
	return nullptr;
}

typedef struct {
	const catalogue *source;
	rapport *sortie;
} releve;

static void ajouter(void *arg, size_t numero, mh_amonts_etat etat, const char *nom)
{
	const releve *a = arg;
	const catalogue *c = a->source;
	rapport *r = a->sortie;
	decision *d = &r->lignes[r->n++];
	*d = (decision){.source = {c->priorite, numero}, .tls = c->tls,
			 .etat = etat == STR_BASE ? RETENU : etat == STR_VIRTUEL ? VIRTUEL : INVALIDE};
	memcpy(d->nom, nom, strlen(nom) + 1);
}

static const char perime[] = "copie périmée";

/* Renvoie une raison fixe ou nullptr. Aucune tranche du fichier ne survit à cet appel. */
NODISCARD static const char *lire_table(const catalogue *c, const char *chemin, char *buf, rapport *r,
					 size_t *numero, const politique *datation)
{
	*numero = 0;
	size_t n;
	statut etat = lire(chemin, buf, &n, datation);
	if (etat == OBSOLETE)
		return perime;
	if (etat != RETENU)
		return "fichier illisible, non ordinaire, trop grand, modifié ou daté dans le futur";
	mh_amonts_profil profil = !c->priorite ? TABLE_LOCALE : c->precedent ? TABLE_STRICTE : TABLE_PARTENAIRE;
	releve a = {c, r};
	return mh_amonts_table(buf, n, profil, DECISIONS_MAX - r->n, ajouter, &a, numero);
}

NODISCARD static int par_origine(const void *pa, const void *pb)
{
	const decision *a = pa, *b = pb;
	if (a->source.priorite != b->source.priorite)
		return a->source.priorite < b->source.priorite ? -1 : 1;
	if (a->source.ligne != b->source.ligne)
		return a->source.ligne < b->source.ligne ? -1 : 1;
	return a->reference.ligne < b->reference.ligne ? -1 : a->reference.ligne > b->reference.ligne;
}

NODISCARD static int par_nom(const void *pa, const void *pb)
{
	const decision *a = pa, *b = pb;
	int ordre = strcmp(a->nom, b->nom);
	return ordre ? ordre : par_origine(pa, pb);
}

/* Deux tables complètes d'une même origine, avant la fusion. Le tri puis le parcours
 * simultané évitent une recherche dans la table entière pour chaque ancien nom. */
NODISCARD static const char *comparer(const catalogue *c, rapport *r, size_t debut, rapport *ancien)
{
	size_t fin = r->n;
	const char *erreur = diagnostic(c, r, COMPARE, 0);
	if (erreur)
		return erreur;
	qsort(r->lignes + debut, fin - debut, sizeof(decision), par_nom);
	qsort(ancien->lignes, ancien->n, sizeof(decision), par_nom);
	const char *dernier = nullptr;
	size_t j = debut;
	for (size_t i = 0; i < ancien->n; i++) {
		const decision *d = &ancien->lignes[i];
		if (d->etat != RETENU || (dernier && !strcmp(dernier, d->nom)))
			continue;
		dernier = d->nom;
		while (j < fin && strcmp(r->lignes[j].nom, d->nom) < 0)
			j++;
		if (j == fin || strcmp(r->lignes[j].nom, d->nom)) {
			erreur = diagnostic(c, r, DISPARU, d->source.ligne);
			if (erreur)
				return erreur;
		}
	}
	return nullptr;
}

NODISCARD static const char *analyser(const catalogue *c, const politique *p, char *buf, rapport *r,
				      rapport *ancien, size_t *numero)
{
	*numero = 0;
	statut etat = admissibilite(c, p);
	if (etat != RETENU)
		return c->priorite ? diagnostic(c, r, etat, 0) : "catalogue local périmé";

	size_t debut = r->n;
	const char *erreur = lire_table(c, c->chemin, buf, r, numero, c->age_auto ? p : nullptr);
	if (erreur == perime)
		return diagnostic(c, r, OBSOLETE, 0);
	if (!c->precedent || erreur == mh_amonts_limite)
		return erreur;
	if (erreur) {
		/* Une table partielle ne participe ni à la fusion ni à la comparaison. */
		r->n = debut;
		return diagnostic(c, r, INDISPONIBLE, 0);
	}
	ancien->n = 0;
	erreur = lire_table(c, c->precedent, buf, ancien, numero, nullptr);
	*numero = 0;
	if (erreur)
		return diagnostic(c, r, PRECEDENT_INDISPONIBLE, 0);
	return comparer(c, r, debut, ancien);
}

static void fusionner(rapport *r)
{
	/* Le rang et le numéro de ligne départagent toutes les égalités, même avec un tri instable. */
	qsort(r->lignes, r->n, sizeof *r->lignes, par_nom);
	const decision *premiere = nullptr;
	for (size_t i = 0; i < r->n; i++) {
		decision *d = &r->lignes[i];
		if (d->etat != RETENU && !(d->etat == VIRTUEL && !d->source.priorite))
			continue;
		if (!premiere || strcmp(premiere->nom, d->nom)) {
			premiere = d;
			continue;
		}
		if (d->etat == RETENU) {
			d->reference = premiere->source;
			d->etat = d->source.priorite == d->reference.priorite ? DOUBLON :
				  d->reference.priorite == 0 ? CONFLIT_LOCAL : CONFLIT_AMONT;
		}
	}
	qsort(r->lignes, r->n, sizeof *r->lignes, par_origine);
}

NODISCARD static bool afficher(const rapport *r, bool afficher_tls)
{
	static const char *const noms[] = {
		[RETENU] = "retenu", [DOUBLON] = "doublon", [CONFLIT_LOCAL] = "conflit_local",
		[CONFLIT_AMONT] = "conflit_amont", [VIRTUEL] = "virtuel", [INVALIDE] = "invalide",
		[OBSOLETE] = "obsolete", [TLS_INVALIDE] = "tls_invalide",
		[TLS_NON_CHIFFRE] = "tls_non_chiffre", [TLS_NON_RENSEIGNE] = "tls_non_renseigne",
		[COMPARE] = "compare", [DISPARU] = "disparu", [INDISPONIBLE] = "indisponible",
		[PRECEDENT_INDISPONIBLE] = "precedent_indisponible",
	};
	if (printf("priorite\tligne\tdecision\treference_priorite\treference_ligne%s\n",
		   afficher_tls ? "\ttls_declare" : "") < 0)
		return false;
	for (size_t i = 0; i < r->n; i++) {
		const decision *d = &r->lignes[i];
		if (printf("%u\t%zu\t%s\t", d->source.priorite, d->source.ligne, noms[d->etat]) < 0)
			return false;
		if (d->reference.ligne) {
			if (printf("%u\t%zu", d->reference.priorite, d->reference.ligne) < 0)
				return false;
		} else if (fputs("-\t-", stdout) < 0)
			return false;
		if (afficher_tls && printf("\t%s", d->source.priorite ? declarations[d->tls] : "-") < 0)
			return false;
		if (putchar('\n') == EOF)
			return false;
	}
	return fflush(stdout) == 0;
}

int main(int argc, char **argv)
{
	catalogue c[AMONTS_MAX + 1] = {0};
	politique p = {0};
	size_t n;
	if (!arguments(argc, argv, c, &n, &p)) {
		if (fputs("mh-amonts --age-max SECONDES --local AGE FICHIER [--tls-strict] "
			  "--amont PRIORITE AGE|auto FICHIER [--tls inconnu|clair|verifie|invalide] "
			  "[--precedent FICHIER] [--amont ...]\n",
			  stderr) < 0)
			return 1;
		return 2;
	}
	rapport r = {.lignes = calloc(DECISIONS_MAX, sizeof(decision))};
	rapport ancien = {.lignes = p.comparaison ? calloc(DECISIONS_MAX, sizeof(decision)) : nullptr};
	char *buf = malloc(FICHIER_MAX + 1);
	const char *erreur = "mémoire insuffisante";
	unsigned priorite = 0;
	size_t ligne = 0;
	if (!r.lignes || (p.comparaison && !ancien.lignes) || !buf)
		goto fin;
	if (p.dater && (p.reference = time(nullptr)) == (time_t)-1) {
		erreur = "horloge indisponible";
		goto fin;
	}
	for (size_t i = 0; i < n; i++) {
		priorite = c[i].priorite;
		erreur = analyser(&c[i], &p, buf, &r, &ancien, &ligne);
		if (erreur)
			goto fin;
	}
	fusionner(&r);
	if (!afficher(&r, p.afficher_tls)) {
		priorite = 0;
		ligne = 0;
		erreur = "écriture du rapport impossible";
	}
fin:
	if (buf)
		mh_wipe(buf, FICHIER_MAX + 1);
	free(buf);
	if (ancien.lignes)
		mh_wipe(ancien.lignes, DECISIONS_MAX * sizeof(decision));
	free(ancien.lignes);
	if (r.lignes)
		mh_wipe(r.lignes, DECISIONS_MAX * sizeof(decision));
	free(r.lignes);
	if (erreur && fprintf(stderr, "mh-amonts (priorité %u, ligne %zu) %s\n", priorite, ligne, erreur) < 0)
		return 1;
	return erreur ? 1 : 0;
}
