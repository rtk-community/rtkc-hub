/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */

/* Filtre du format texte de pg_dump. La structure de la base provient du hub
 * local, jamais du fichier reçu. En mode --donnees, l'appelant doit attendre
 * le succès du filtre avant de confier sa sortie à psql (ON_ERROR_STOP). */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OBJETS_MAX 4096u
#define CATALOGUE_MAX (4u * 1024u * 1024u)
#define ENTETE_MAX 16383u
#define LIGNE_MAX (64u * 1024u * 1024u)
#define SQL_MAX (UINT64_C(64) << 30)
#define PREFIXE_COPY "COPY public."
#define PREFIXE_SEQUENCE "SEQUENCE public."
#define PREFIXE_VALEUR "SELECT pg_catalog.setval('public."

struct objet {
	char nom[66]; /* 63 octets, guillemets éventuels et NUL */
	char *entete;
	bool vu, sequence;
};

struct copie {
	unsigned colonnes, version;
	enum { AUTRE, BASES, COMPTES, MIGRATIONS, JOURS } table;
};

struct filtre {
	bool inventaire, catalogue;
	bool vus[5], calendrier, pivot;
	unsigned jours;
	uint64_t bases, comptes, migration;
	size_t nombre, taille;
	struct copie copie;
	struct objet objets[OBJETS_MAX];
};

/* Les identifiants simples du schéma peuvent être entre guillemets (mots
 * réservés). Un nom cité reste un seul identifiant, sans échappement SQL. */
static const char *identifiant(const char *p)
{
	bool cite = *p == '"';
	if (cite)
		p++;
	const char *debut = p;
	while ((*p >= 'a' && *p <= 'z') || *p == '_' || (*p >= 'A' && *p <= 'Z') ||
	       (p != debut && *p >= '0' && *p <= '9'))
		p++;
	if (p == debut || p - debut > 63 || (cite && *p != '"'))
		return nullptr;
	return cite ? p + 1 : p;
}

static bool commence(const char *s, const char *prefixe)
{
	return !strncmp(s, prefixe, strlen(prefixe));
}

static bool entete(const char *s, char *nom, struct copie *c)
{
	bool sequence = commence(s, PREFIXE_SEQUENCE);
	if (!sequence && !commence(s, PREFIXE_COPY))
		return false;
	const char *debut = s + (sequence ? sizeof PREFIXE_SEQUENCE : sizeof PREFIXE_COPY) - 1;
	const char *p = identifiant(debut);
	if (!p)
		return false;
	memcpy(nom, debut, (size_t)(p - debut));
	nom[p - debut] = 0;
	if (sequence)
		return *p == 0;
	if (!commence(p, " ("))
		return false;
	p += 2;
	for (;;) {
		const char *col = p;
		p = identifiant(col);
		if (!p || ++c->colonnes > 1600)
			return false;
		if ((p - col == 7 && !memcmp(col, "version", 7)) ||
		    (p - col == 9 && !memcmp(col, "\"version\"", 9))) {
			if (c->version)
				return false;
			c->version = c->colonnes;
		}
		if (!commence(p, ", "))
			return !strcmp(p, ") FROM stdin;");
		p += 2;
	}
}

static struct objet *chercher(struct filtre *f, const char *nom)
{
	for (size_t i = 0; i < f->nombre; i++)
		if (!strcmp(f->objets[i].nom, nom))
			return &f->objets[i];
	return nullptr;
}

static bool ajouter(struct filtre *f, const char *s, size_t n)
{
	if (!n) {
		f->catalogue = false;
		return f->nombre != 0;
	}
	if (n > ENTETE_MAX || f->nombre == OBJETS_MAX || n + 1 > CATALOGUE_MAX - f->taille)
		return false;
	struct objet *o = &f->objets[f->nombre];
	struct copie c = {};
	if (!entete(s, o->nom, &c) || chercher(f, o->nom))
		return false;
	o->sequence = c.colonnes == 0;
	o->entete = malloc(n + 1);
	if (!o->entete)
		return false;
	memcpy(o->entete, s, n + 1);
	f->taille += n + 1;
	f->nombre++;
	return true;
}

static bool entier(const char *debut, const char *fin, uint64_t *valeur)
{
	if (debut == fin || fin - debut > 19 || (*debut == '0' && fin - debut != 1))
		return false;
	uint64_t v = 0;
	for (const char *p = debut; p < fin; p++) {
		if (*p < '0' || *p > '9')
			return false;
		unsigned chiffre = (unsigned)(*p - '0');
		if (v > ((uint64_t)INT64_MAX - chiffre) / 10u)
			return false;
		v = v * 10u + chiffre;
	}
	*valeur = v;
	return true;
}

static bool sequence(struct filtre *f, const char *s)
{
	if (!commence(s, PREFIXE_VALEUR))
		return false;
	const char *nom = s + sizeof PREFIXE_VALEUR - 1;
	const char *p = identifiant(nom);
	if (!p || !commence(p, "', "))
		return false;
	char cle[66] = {};
	memcpy(cle, nom, (size_t)(p - nom));
	struct objet *o = chercher(f, cle);
	if (!o || !o->sequence || o->vu)
		return false;
	const char *d = p + 3;
	const char *fin = strchr(d, ',');
	uint64_t v;
	if (!fin || !entier(d, fin, &v) || !v)
		return false;
	bool appelee = !strcmp(fin, ", true);");
	if (!appelee && strcmp(fin, ", false);"))
		return false;
	o->vu = true;
	return printf(PREFIXE_VALEUR "%s', %" PRIu64 ", %s);\n", o->nom, v, appelee ? "true" : "false") >= 0;
}

static bool ouvrir(struct filtre *f, const char *s)
{
	char nom[66];
	struct copie c = {};
	if (!entete(s, nom, &c) || !c.colonnes)
		return false;
	if (f->inventaire) {
		if (!strcmp(nom, "bases"))
			c.table = BASES;
		else if (!strcmp(nom, "users"))
			c.table = COMPTES;
		else if (f->calendrier && !strcmp(nom, "mesures_jours")) {
			if (strcmp(s, "COPY public.mesures_jours (jour, historique) FROM stdin;"))
				return false;
			c.table = JOURS;
		} else if (!strcmp(nom, "_sqlx_migrations")) {
			if (!c.version)
				return false;
			c.table = MIGRATIONS;
		}
		if (c.table != AUTRE) {
			if (f->vus[c.table])
				return false;
			f->vus[c.table] = true;
		}
	} else {
		struct objet *o = chercher(f, nom);
		if (!o || o->sequence || o->vu || strcmp(s, o->entete))
			return false;
		o->vu = true;
		if (puts(o->entete) == EOF)
			return false;
	}
	f->copie = c;
	return true;
}

/* Une ligne physique par enregistrement, des tabulations entre champs.
 * Seul un point précédé d'une barre oblique inverse et isolé sur sa ligne
 * clôt la copie. Le marqueur de valeur nulle occupe tout son champ. */
static bool donnees(struct filtre *f, const char *s)
{
	if (!strcmp(s, "\\.")) {
		f->copie = (struct copie){};
		return f->inventaire || puts("\\.") != EOF;
	}
	const char *debut = s;
	unsigned colonne = 1;
	for (const char *p = s;; p++) {
		if (*p == '\\') {
			if (p[1] == 'N') {
				if (p != debut || (p[2] && p[2] != '\t'))
					return false;
			} else if (!p[1] || !strchr("\\bfnrtv", p[1]))
				return false;
			p++;
		} else if (*p == '\t' || !*p) {
			if (f->copie.table == MIGRATIONS && colonne == f->copie.version) {
				uint64_t version;
				if (!entier(debut, p, &version))
					return false;
				if (version > f->migration)
					f->migration = version;
			}
			if (!*p)
				break;
			if (++colonne > f->copie.colonnes)
				return false;
			debut = p + 1;
		} else if (*p == '\r' || *p == '\n')
			return false;
	}
	if (colonne != f->copie.colonnes)
		return false;
	/* Seules des dates ISO et un booléen quittent ce mode de lecture.
	 * Le modèle PostgreSQL est toujours produit par les migrations locales. */
	if (f->copie.table == JOURS) {
		if (strlen(s) != 12 || s[10] != '\t' || (s[11] != 't' && s[11] != 'f') ||
		    ++f->jours > 512 || (s[11] == 't' && f->pivot))
			return false;
		for (int i = 0; i < 10; ++i)
			if ((i == 4 || i == 7) ? s[i] != '-' : s[i] < '0' || s[i] > '9')
				return false;
		f->pivot |= s[11] == 't';
		return puts(s) != EOF;
	}
	if (f->copie.table == BASES)
		f->bases++;
	else if (f->copie.table == COMPTES)
		f->comptes++;
	return f->inventaire || puts(s) != EOF;
}

static bool ligne(struct filtre *f, const char *s, size_t n)
{
	if (f->catalogue)
		return ajouter(f, s, n);
	if (f->copie.colonnes)
		return donnees(f, s);
	if (commence(s, "COPY "))
		return n <= ENTETE_MAX && ouvrir(f, s);
	if (!f->inventaire && commence(s, "SELECT pg_catalog.setval"))
		return n <= ENTETE_MAX && sequence(f, s);
	/* Les délimiteurs de pg_dump récent, les commentaires et tout le schéma
	 * sont écartés. Aucune commande de l'archive n'est rejouée. */
	return s[0] != '\\' || commence(s, "\\restrict ") || commence(s, "\\unrestrict ");
}

static bool complet(const struct filtre *f)
{
	if (f->catalogue || f->copie.colonnes)
		return false;
	if (f->inventaire) {
		if (!f->vus[BASES] || !f->vus[COMPTES] || !f->vus[MIGRATIONS])
			return false;
		if (f->calendrier)
			return f->vus[JOURS] && f->pivot;
		return printf("%" PRIu64 " %" PRIu64 " %" PRIu64 "\n", f->bases, f->comptes, f->migration) >= 0;
	}
	for (size_t i = 0; i < f->nombre; i++)
		if (!f->objets[i].vu)
			return false;
	return true;
}

/* Lire par blocs pour borner la mémoire même si aucun saut de ligne
 * n'arrive. Les NUL et CR sont refusés avant toute opération de chaîne. */
static bool filtrer(struct filtre *f)
{
	static char bloc[65536];
	size_t n, utilise = 0, capacite = 0;
	uint64_t total = 0;
	char *s = nullptr;
	bool ok = false;
	while ((n = fread(bloc, 1, sizeof bloc, stdin)) != 0) {
		if (memchr(bloc, 0, n) || memchr(bloc, '\r', n))
			goto fin;
		const char *p = bloc;
		while (n) {
			const char *lf = memchr(p, '\n', n);
			size_t len = lf ? (size_t)(lf - p) : n;
			if (len > LIGNE_MAX - utilise)
				goto fin;
			if (!f->catalogue) {
				total += len + (lf ? 1u : 0u);
				if (total > SQL_MAX)
					goto fin;
			}
			if (utilise + len + 1 > capacite) {
				capacite = utilise + len + sizeof bloc;
				char *t = realloc(s, capacite);
				if (!t)
					goto fin;
				s = t;
			}
			memcpy(s + utilise, p, len);
			utilise += len;
			if (!lf)
				break;
			s[utilise] = 0;
			if (!ligne(f, s, utilise))
				goto fin;
			utilise = 0;
			n -= len + 1;
			p = lf + 1;
		}
	}
	ok = feof(stdin) && !ferror(stdin) && !utilise && complet(f) && fflush(stdout) == 0;
fin:
	free(s);
	return ok;
}

int main(int argc, char **argv)
{
	static struct filtre f;
	if (argc != 2)
		return 2;
	f.calendrier = !strcmp(argv[1], "--jours");
	f.inventaire = f.calendrier || !strcmp(argv[1], "--inventaire");
	f.catalogue = !strcmp(argv[1], "--donnees");
	if (!f.inventaire && !f.catalogue)
		return 2;
	bool ok = filtrer(&f);
	for (size_t i = 0; i < f.nombre; i++)
		free(f.objets[i].entete);
	return ok ? 0 : 1;
}
