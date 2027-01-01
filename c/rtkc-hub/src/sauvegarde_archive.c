/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "sauvegarde_archive.h"

#include <jansson.h>
#include <openssl/evp.h>
#include <stdlib.h>
#include <zlib.h>

#define BLOC 512u
#define NOM_MAX 256u /* USTAR : préfixe de 155, barre et nom de 100 octets */
#define MEMBRES_MAX 16384u
#define MIO UINT64_C(1048576)
#define FICHIER_MAX (4 * MIO)
#define ANTEX_MAX (128 * MIO)
#define CONFIG_MAX (512 * MIO)
#define BASE_MAX (8192 * MIO - 1) /* limite du champ octal de l’en-tête USTAR */
#define SQL_MAX (65536 * MIO)
#define MANIFESTE "manifeste.json"
#define BASE "base.sql.gz"

static bool nul(const unsigned char *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != 0)
			return false;
	return true;
}

/* Au plus onze chiffres octaux. Ni signe, ni extension binaire, ni texte
 * après le NUL : l'extracteur et le lecteur doivent voir la même taille. */
static bool octal(const unsigned char *p, size_t n, uint64_t *valeur)
{
	uint64_t v = 0;
	for (size_t i = 0; i < n; i++) {
		if (p[i] < '0' || p[i] > '7')
			return false;
		v = v * 8 + (unsigned)(p[i] - '0');
	}
	if (valeur)
		*valeur = v;
	return p[n] == 0;
}

static bool chaine(const unsigned char *s, size_t n)
{
	size_t i = 0;
	while (i < n && s[i] != 0) {
		if (s[i] < 32 || s[i] > 126)
			return false;
		i++;
	}
	return nul(s + i, n - i);
}

static bool commence(const char *nom, const char *debut)
{
	return strncmp(nom, debut, strlen(debut)) == 0;
}

static bool chemin(const char *nom)
{
	const char *debut = nom;
	for (const char *p = nom;; p++) {
		char c = *p;
		if (c == '/' || c == '\0') {
			size_t n = (size_t)(p - debut);
			if (!n || debut[0] == ' ' || p[-1] == ' ' ||
			    (n == 1 && debut[0] == '.') || (n == 2 && !memcmp(debut, "..", 2)) ||
			    (n == 6 && !memcmp(debut, "caster", 6)) ||
			    (n == 8 && !memcmp(debut, "firmware", 8)))
				return false;
			if (!c)
				break;
			debut = p + 1;
		} else if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
			   !(c >= '0' && c <= '9') && !strchr(" ._+-@", c)) {
			return false;
		}
	}
	static const char *const fichiers[] = {
		MANIFESTE, BASE, ".env", ".env.ssr", "docker-compose.override.yml",
		"etc/wireguard/hub-server.key", "data/backup/recipients.txt", "data/backup/backup.conf"
	};
	for (size_t i = 0; i < sizeof fichiers / sizeof fichiers[0]; i++)
		if (!strcmp(nom, fichiers[i]))
			return true;
	if (commence(nom, "data/antex/")) {
		const char *f = nom + sizeof "data/antex/" - 1;
		size_t n = strlen(f);
		return !strchr(f, '/') && n > 4 && !strcmp(f + n - 4, ".atx") && strcmp(f, "igs20.atx");
	}
	if (commence(nom, "data/updates/signing.key"))
		return !strchr(nom + sizeof "data/updates/" - 1, '/');
	return commence(nom, "data/tls/") || commence(nom, "data/wireguard/") ||
	       commence(nom, "data/caster-conf/") || commence(nom, "data/decipede/");
}

/* Fichiers réguliers seulement. Les champs major/minor d'un fichier sont
 * soit nuls, soit des zéros octaux, selon le producteur de l'archive. */
static bool entete(const unsigned char *b, char *nom, uint64_t *taille)
{
	uint64_t somme, mode;
	if (memcmp(b + 257, "ustar\0" "00", 8) || b[156] != '0' || !nul(b + 157, 100) ||
	    !chaine(b, 100) || !b[0] || !chaine(b + 265, 32) || !chaine(b + 297, 32) ||
	    !chaine(b + 345, 155) || !nul(b + 500, 12) ||
	    !octal(b + 100, 7, &mode) || mode > 0777 || !octal(b + 108, 7, nullptr) ||
	    !octal(b + 116, 7, nullptr) || !octal(b + 124, 11, taille) ||
	    !octal(b + 136, 11, nullptr) || !octal(b + 148, 6, &somme) || b[155] != ' ')
		return false;
	for (size_t i = 329; i < 345; i += 8)
		if (!nul(b + i, 8) && memcmp(b + i, "0000000", 8))
			return false;
	unsigned calculee = 0;
	for (size_t i = 0; i < BLOC; i++)
		calculee += i >= 148 && i < 156 ? 32u : b[i];
	if (somme != calculee)
		return false;
	size_t n = strnlen((const char *)b + 345, 155), m = strnlen((const char *)b, 100);
	if (n) {
		memcpy(nom, b + 345, n);
		nom[n++] = '/';
	}
	memcpy(nom + n, b, m);
	nom[n + m] = '\0';
	return chemin(nom);
}

/* Pour chaque nom, aucun parent ne peut aussi être un fichier. Ce contrôle
 * est indépendant de l'ordre des entrées dans le flux. */
static bool parents_libres(json_t *fichiers)
{
	const char *nom;
	json_t *v;
	json_object_foreach(fichiers, nom, v) {
		char copie[NOM_MAX + 1];
		memcpy(copie, nom, strlen(nom) + 1);
		for (char *p = copie; *p; p++) {
			if (*p == '/') {
				*p = 0;
				if (json_object_get(fichiers, copie))
					return false;
				*p = '/';
			}
		}
	}
	return true;
}

static int lire(FILE *f, unsigned char *p, size_t n)
{
	if (fread(p, 1, n, f) != n)
		return ferror(f) ? SAUVEGARDE_ERREUR : SAUVEGARDE_INCOMPLETE;
	return SAUVEGARDE_OK;
}

/* Le premier bloc nul a déjà été lu. USTAR en exige deux. Le reste
 * (alignement de l'enregistrement tar) est borné et intégralement nul. */
static int fin_archive(FILE *f)
{
	unsigned char b[BLOC];
	for (size_t n = 1;; n++) {
		size_t lus = fread(b, 1, BLOC, f);
		if (ferror(f))
			return SAUVEGARDE_ERREUR;
		if (!lus)
			return n >= 2 ? SAUVEGARDE_OK : SAUVEGARDE_INCOMPLETE;
		if (n >= MIO / BLOC)
			return SAUVEGARDE_LIMITE;
		if (lus != BLOC || !nul(b, BLOC))
			return SAUVEGARDE_INVALIDE;
	}
}

/* pg_dump en mode texte. On ne garde que le début de la ligne courante :
 * une ligne de données COPY, même longue, occupe toujours une seule ligne.
 * Les autres tables sont suivies aussi pour ne pas prendre une de leurs
 * valeurs pour un en-tête ou pour le marqueur de fin. */
struct dump {
	z_stream z;
	uint64_t longueur, bases, comptes;
	bool complet, vu_bases, vu_comptes, longue;
	bool qc, ciel, cache, doublon_mesures, partitions;
	enum { HORS_COPY, AUTRE, BASES, COMPTES } table;
	unsigned fin;
	size_t n;
	char ligne[16384];
};

static bool ligne(struct dump *d)
{
	char *s = d->ligne;
	size_t n = d->n;
	if (n && s[n - 1] == '\r')
		n--;
	s[n] = 0;
	if (d->table != HORS_COPY) {
		if (!d->longue && !strcmp(s, "\\."))
			d->table = HORS_COPY;
		else if (d->table == BASES)
			d->bases++;
		else if (d->table == COMPTES)
			d->comptes++;
		return true;
	}
	if (d->fin) {
		/* Marqueur parmi les cinq dernières lignes, comme dans restore.sh. */
		d->fin++;
		return d->fin <= 5 && !d->longue &&
		       (!n || !strcmp(s, "--") || commence(s, "\\unrestrict "));
	}
	if (!strcmp(s, "-- PostgreSQL database dump complete")) {
		d->fin = 1;
	} else if (commence(s, "COPY ")) {
		static const char fin[] = ") FROM stdin;";
		if (d->longue || n < sizeof fin - 1 || strcmp(s + n - (sizeof fin - 1), fin))
			return false;
		if (commence(s, "COPY public.bases (")) {
			if (d->vu_bases)
				return false;
			d->vu_bases = true;
			d->table = BASES;
		} else if (commence(s, "COPY public.users (")) {
			if (d->vu_comptes)
				return false;
			d->vu_comptes = true;
			d->table = COMPTES;
		} else {
			/* Avec des partitions, pg_dump nomme les tables physiques.
			 * Le catalogue local contrôle ensuite chaque jour du calendrier. */
			if (commence(s, "COPY public.stream_qc_part_") || commence(s, "COPY public.stream_sky_part_"))
				d->partitions = true;
			if (commence(s, "COPY public.stream_qc (") || commence(s, "COPY public.stream_qc_part_avant (")) {
				d->doublon_mesures |= d->qc;
				d->qc = true;
			} else if (commence(s, "COPY public.stream_sky (") || commence(s, "COPY public.stream_sky_part_avant (")) {
				d->doublon_mesures |= d->ciel;
				d->ciel = true;
			} else if (commence(s, "COPY public.watch_hour (")) {
				d->doublon_mesures |= d->cache;
				d->cache = true;
			}
			d->table = AUTRE;
		}
	}
	return true;
}

static int sql(struct dump *d, const unsigned char *p, size_t n)
{
	if (ckd_add(&d->longueur, d->longueur, n) || d->longueur > SQL_MAX)
		return SAUVEGARDE_LIMITE;
	if (memchr(p, 0, n))
		return SAUVEGARDE_INVALIDE;
	while (n) {
		const unsigned char *lf = memchr(p, '\n', n);
		size_t len = lf ? (size_t)(lf - p) : n;
		size_t place = sizeof d->ligne - 1 - d->n;
		size_t prendre = len > place ? place : len;
		memcpy(d->ligne + d->n, p, prendre);
		d->n += prendre;
		d->longue |= len > place;
		if (!lf)
			break;
		if (!ligne(d))
			return SAUVEGARDE_INVALIDE;
		d->n = 0;
		d->longue = false;
		n -= len + 1;
		p = lf + 1;
	}
	return SAUVEGARDE_OK;
}

/* Un seul flux gzip, CRC et longueur vérifiés par zlib. */
static int gonfler(struct dump *d, unsigned char *p, size_t n, unsigned char *sortie)
{
	if (d->complet)
		return SAUVEGARDE_INVALIDE;
	d->z.next_in = p;
	d->z.avail_in = (uInt)n;
	for (;;) {
		d->z.next_out = sortie;
		d->z.avail_out = 32768;
		int z = inflate(&d->z, Z_NO_FLUSH);
		if (z == Z_BUF_ERROR && !d->z.avail_in)
			return SAUVEGARDE_OK;
		if (z != Z_OK && z != Z_STREAM_END)
			return z == Z_MEM_ERROR ? SAUVEGARDE_ERREUR : SAUVEGARDE_INVALIDE;
		int r = sql(d, sortie, 32768u - d->z.avail_out);
		if (r)
			return r;
		if (z == Z_STREAM_END) {
			if (d->z.avail_in || (d->n && !ligne(d)))
				return SAUVEGARDE_INVALIDE;
			if (!d->fin || !d->vu_bases || !d->vu_comptes || d->table != HORS_COPY)
				return SAUVEGARDE_INCOMPLETE;
			d->complet = true;
			return SAUVEGARDE_OK;
		}
		if (!d->z.avail_in && d->z.avail_out)
			return SAUVEGARDE_OK;
	}
}

static int fichier(FILE *f, json_t *sommes, const char *nom, uint64_t reste, struct sauvegarde_info *info)
{
	struct dump d = {0};
	unsigned char bloc[32768], sortie[32768], somme[32];
	unsigned int longueur = 0;
	bool base = !strcmp(nom, BASE);
	if (base && inflateInit2(&d.z, MAX_WBITS + 16) != Z_OK)
		return SAUVEGARDE_ERREUR;
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	int r = SAUVEGARDE_ERREUR;
	if (!ctx || EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1)
		goto fin;
	while (reste) {
		size_t n = reste < sizeof bloc ? (size_t)reste : sizeof bloc;
		r = lire(f, bloc, n);
		if (r)
			goto fin;
		if (EVP_DigestUpdate(ctx, bloc, n) != 1) {
			r = SAUVEGARDE_ERREUR;
			goto fin;
		}
		if (base) {
			r = gonfler(&d, bloc, n, sortie);
			if (r)
				goto fin;
		}
		reste -= n;
	}
	if (base) {
		if (!d.complet) {
			r = SAUVEGARDE_INCOMPLETE;
			goto fin;
		}
		info->bases = d.bases;
		info->comptes = d.comptes;
		info->octets_sql = d.longueur;
		info->cache = d.cache;
		if (d.qc == d.ciel && !d.doublon_mesures && (!d.partitions || d.qc))
			info->mesures = d.qc ? MESURES_PRESENTES : MESURES_ABSENTES;
	}
	r = SAUVEGARDE_ERREUR;
	if (EVP_DigestFinal_ex(ctx, somme, &longueur) != 1 || longueur != sizeof somme)
		goto fin;
	static const char chiffres[] = "0123456789abcdef";
	char hex[65];
	for (size_t i = 0; i < sizeof somme; i++) {
		hex[2 * i] = chiffres[somme[i] >> 4];
		hex[2 * i + 1] = chiffres[somme[i] & 15u];
	}
	hex[64] = 0;
	if (!json_object_set_new(sommes, nom, json_string(hex)))
		r = SAUVEGARDE_OK;
fin:
	EVP_MD_CTX_free(ctx);
	if (base)
		inflateEnd(&d.z);
	mh_wipe(&d, sizeof d);
	mh_wipe(bloc, sizeof bloc);
	mh_wipe(sortie, sizeof sortie);
	return r;
}

static bool version_hub(const char *s, mh_vh_rang *rang)
{
	char etiquette[MH_VH_ETIQUETTE_MAX] = "v";
	if (!s)
		return false;
	size_t n = strnlen(s, sizeof etiquette);
	if (n >= sizeof etiquette - 1)
		return false;
	memcpy(etiquette + 1, s, n);
	return mh_vh_etiquette(etiquette, n + 1, rang);
}

static bool entier(const char *s, uint64_t *v)
{
	if (!s || !*s)
		return false;
	*v = 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9' || ckd_mul(v, *v, 10) || ckd_add(v, *v, *s - '0'))
			return false;
	}
	return true;
}

static unsigned deux(const char *p)
{
	return (unsigned)(10 * (p[0] - '0') + p[1] - '0');
}

/* AAAA-MM-JJTHH:MM:SSZ, sans normalisation d'une date impossible. */
static bool date_utc(const char *s)
{
	static const char modele[] = "0000-00-00T00:00:00Z";
	static const unsigned jours[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (!s || strlen(s) != sizeof modele - 1)
		return false;
	for (size_t i = 0; i < sizeof modele - 1; i++)
		if (modele[i] == '0' ? (s[i] < '0' || s[i] > '9') : s[i] != modele[i])
			return false;
	unsigned a = 100 * deux(s) + deux(s + 2), m = deux(s + 5), j = deux(s + 8);
	bool bissextile = a % 4 == 0 && (a % 100 != 0 || a % 400 == 0);
	return a && m && m <= 12 && j && j <= jours[m] + (m == 2 && bissextile ? 1u : 0u) &&
	       deux(s + 11) < 24 && deux(s + 14) < 60 && deux(s + 17) < 60;
}

static int manifeste(FILE *f, size_t n, json_t **doc)
{
	unsigned char *p = malloc(n);
	if (!p)
		return SAUVEGARDE_ERREUR;
	int r = lire(f, p, n);
	if (r)
		goto fin;
	/* Objet plat plus un dictionnaire de sommes. Borner avant le décodage
	 * évite les grandes structures imbriquées dans un faux manifeste. */
	r = SAUVEGARDE_INVALIDE;
	size_t objets = 0, champs = 0;
	for (size_t i = 0; i < n; i++) {
		if (!p[i] || p[i] == '[' || p[i] == ']' || (p[i] == '{' && ++objets > 2) ||
		    (p[i] == ':' && ++champs > MEMBRES_MAX + 9))
			goto fin;
	}
	*doc = json_loadb((const char *)p, n, JSON_REJECT_DUPLICATES, nullptr);
	if (json_is_object(*doc))
		r = SAUVEGARDE_OK;
fin:
	mh_wipe(p, n);
	free(p);
	return r;
}

static bool nombre(const json_t *objet, const char *cle, uint64_t *v)
{
	const json_t *x = json_object_get(objet, cle);
	if (!json_is_integer(x) || json_integer_value(x) < 0)
		return false;
	*v = (uint64_t)json_integer_value(x);
	return true;
}

static int verifier(json_t *doc, json_t *sommes, const mh_vh_rang *locale, uint64_t migration,
		    struct sauvegarde_info *info)
{
	if (!doc || !json_object_get(sommes, ".env") || !json_object_get(sommes, BASE))
		return SAUVEGARDE_INCOMPLETE;
	uint64_t format, bases, comptes;
	if (!nombre(doc, "format", &format) || format == 0)
		return SAUVEGARDE_INVALIDE;
	if (format > 1)
		return SAUVEGARDE_RECENTE;
	const char *date = json_string_value(json_object_get(doc, "date"));
	const char *version = json_string_value(json_object_get(doc, "version"));
	const json_t *sha = json_object_get(doc, "sha256");
	mh_vh_rang archive;
	const json_t *detail = json_object_get(doc, "measurements");
	if ((detail && !json_is_boolean(detail)) || json_object_size(doc) != (detail ? 8u : 7u) ||
	    !version_hub(version, &archive) || !date_utc(date) ||
	    !nombre(doc, "migration", &info->migration) || !nombre(doc, "bases", &bases) ||
	    !nombre(doc, "comptes", &comptes) || !json_is_object(sha))
		return SAUVEGARDE_INVALIDE;
	if (mh_vh_comparer(&archive, locale) > 0 || info->migration > migration)
		return SAUVEGARDE_RECENTE;
	if (!detail)
		info->mesures = MESURES_INCONNUES;
	else if (info->mesures != (json_is_true(detail) ? MESURES_PRESENTES : MESURES_ABSENTES) ||
		 info->cache != (json_is_true(detail) && info->migration >= 203))
		return SAUVEGARDE_INCOMPLETE;
	if (json_object_size(sha) > json_object_size(sommes))
		return SAUVEGARDE_INCOMPLETE;
	if (info->bases != bases || info->comptes != comptes || !json_equal(sha, sommes) ||
	    !parents_libres(sommes))
		return SAUVEGARDE_INVALIDE;
	memcpy(info->date, date, sizeof info->date);
	memcpy(info->version, version, strlen(version) + 1);
	return SAUVEGARDE_OK;
}

static int parcourir(FILE *f, json_t **doc, json_t *sommes, struct sauvegarde_info *info)
{
	unsigned char b[BLOC];
	uint64_t configuration = 0;
	bool dernier = false;
	/* Limite globale : base + configuration + manifeste + moins de deux
	 * blocs par membre (en-tête et alignement) et au plus 1 Mio de fin. */
	for (size_t i = 0;; i++) {
		int r = lire(f, b, BLOC);
		if (r)
			return r;
		if (nul(b, BLOC))
			return fin_archive(f);
		if (i >= MEMBRES_MAX)
			return SAUVEGARDE_LIMITE;
		char nom[NOM_MAX + 1];
		uint64_t taille;
		if (dernier || !entete(b, nom, &taille) || json_object_get(sommes, nom))
			return SAUVEGARDE_INVALIDE;
		uint64_t limite = commence(nom, "data/antex/") ? ANTEX_MAX : FICHIER_MAX;
		if (taille > (!strcmp(nom, BASE) ? BASE_MAX : limite))
			return SAUVEGARDE_LIMITE;
		if (!taille && (!strcmp(nom, MANIFESTE) || !strcmp(nom, BASE) || !strcmp(nom, ".env")))
			return SAUVEGARDE_INCOMPLETE;
		if (!strcmp(nom, MANIFESTE)) {
			if (*doc)
				return SAUVEGARDE_INVALIDE;
			dernier = i != 0;
			r = manifeste(f, (size_t)taille, doc);
		} else {
			if (strcmp(nom, BASE) && (ckd_add(&configuration, configuration, taille) ||
						  configuration > CONFIG_MAX))
				return SAUVEGARDE_LIMITE;
			r = fichier(f, sommes, nom, taille, info);
		}
		if (r)
			return r;
		size_t reste = (size_t)(taille % BLOC);
		if (reste) {
			r = lire(f, b, BLOC - reste);
			if (r)
				return r;
			if (!nul(b, BLOC - reste))
				return SAUVEGARDE_INVALIDE;
		}
	}
}

int sauvegarde_archive(FILE *entree, const char *version, const char *migration, struct sauvegarde_info *info)
{
	mh_vh_rang locale;
	uint64_t numero;
	if (!entree || !info || !version_hub(version, &locale) || !entier(migration, &numero))
		return SAUVEGARDE_ERREUR;
	json_t *doc = nullptr, *sommes = json_object();
	if (!sommes)
		return SAUVEGARDE_ERREUR;
	struct sauvegarde_info resultat = {0};
	int r = parcourir(entree, &doc, sommes, &resultat);
	if (!r)
		r = verifier(doc, sommes, &locale, numero, &resultat);
	if (!r)
		*info = resultat;
	json_decref(doc);
	json_decref(sommes);
	return r;
}
