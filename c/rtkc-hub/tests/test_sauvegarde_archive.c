/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Archive entièrement factice. --seed envoie cette archive au corpus libFuzzer. */
#include "sauvegarde_archive.h"

#include <assert.h>
#include <jansson.h>
#include <openssl/evp.h>
#include <stdlib.h>
#include <zlib.h>

#define BLOC 512u
#define MANIFESTE "manifeste.json"
#define BASE "base.sql.gz"
#define FIN "-- PostgreSQL database dump complete\n--\n\n\\unrestrict abc123\n\n"
#define BASES "COPY public.bases (id) FROM stdin;\n1\n2\n\\.\n"
#define USERS "COPY public.users (id) FROM stdin;\n3\n\\.\n"

static const char dump[] = "--\n-- PostgreSQL database dump\n--\n"
			   "COPY public.notes (texte) FROM stdin;\n"
			   "COPY public.bases (id) FROM stdin;\n\\.\n"
			   BASES USERS FIN;

struct archive {
	unsigned char octets[16384];
	size_t n, env, base, manifeste;
};

static void somme(unsigned char *b)
{
	memset(b + 148, ' ', 8);
	unsigned v = 0;
	for (size_t i = 0; i < BLOC; i++)
		v += b[i];
	assert(snprintf((char *)b + 148, 7, "%06o", v) == 6);
}

static void taille(unsigned char *b, size_t n)
{
	assert(snprintf((char *)b + 124, 12, "%011zo", n) == 11);
	somme(b);
}

static size_t ajouter(struct archive *a, const char *nom, const void *corps, size_t n, json_t *sommes)
{
	size_t position = a->n;
	size_t total = BLOC + ((n + BLOC - 1) / BLOC) * BLOC;
	assert(total <= sizeof a->octets - a->n);
	a->n += total;
	unsigned char *b = a->octets + position;
	assert(strlen(nom) <= 100);
	memcpy(b, nom, strlen(nom));
	memcpy(b + 100, "0000600", 8);
	memcpy(b + 108, "0000000", 8);
	memcpy(b + 116, "0000000", 8);
	memcpy(b + 136, "00000000000", 12);
	b[156] = '0';
	memcpy(b + 257, "ustar\0" "00", 8);
	memcpy(b + 265, "root", 4);
	memcpy(b + 297, "root", 4);
	taille(b, n);
	memcpy(b + BLOC, corps, n);
	if (sommes) {
		unsigned char md[32];
		char hexa[65];
		unsigned len = 0;
		assert(EVP_Digest(corps, n, md, &len, EVP_sha256(), nullptr) == 1 && len == 32);
		for (size_t i = 0; i < len; i++)
			assert(snprintf(hexa + 2 * i, 3, "%02x", (unsigned)md[i]) == 2);
		assert(json_object_set_new(sommes, nom, json_string(hexa)) == 0);
	}
	return position;
}

static void fabriquer(struct archive *a, const char *sql, const char *autre)
{
	memset(a, 0, sizeof *a);
	json_t *doc = json_pack("{s:i,s:s,s:i,s:s,s:i,s:i,s:{}}", "format", 1, "version", "1.0.0",
				"migration", 196, "date", "2026-12-26T00:00:00Z", "bases", 2, "comptes", 1, "sha256");
	assert(doc);
	json_t *sommes = json_object_get(doc, "sha256");
	a->env = ajouter(a, ".env", "ESSAI=1\n", 8, sommes);
	unsigned char gz[4096];
	z_stream z = {0};
	assert(deflateInit2(&z, 6, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY) == Z_OK);
	z.next_in = (unsigned char *)sql;
	z.avail_in = (uInt)strlen(sql);
	z.next_out = gz;
	z.avail_out = sizeof gz;
	assert(deflate(&z, Z_FINISH) == Z_STREAM_END);
	a->base = ajouter(a, BASE, gz, sizeof gz - z.avail_out, sommes);
	assert(deflateEnd(&z) == Z_OK);
	if (autre)
		ajouter(a, autre, "ESSAI=1\n", 8, sommes);
	char *json = json_dumps(doc, JSON_COMPACT | JSON_SORT_KEYS);
	assert(json);
	a->manifeste = ajouter(a, MANIFESTE, json, strlen(json), nullptr);
	free(json);
	json_decref(doc);
	assert(a->n + 2 * BLOC <= sizeof a->octets);
	a->n += 2 * BLOC;
}

static int verifier(void *p, size_t n, const char *version, const char *migration)
{
	FILE *f = fmemopen(p, n, "rb");
	assert(f);
	struct sauvegarde_info info = {0};
	int r = sauvegarde_archive(f, version, migration, &info);
	if (!r) {
		assert(feof(f));
		assert(!strcmp(info.version, "1.0.0"));
		assert(!strcmp(info.date, "2026-12-26T00:00:00Z"));
		assert(info.migration == 196 && info.bases == 2 && info.comptes == 1);
	} else {
		assert(!info.version[0] && !info.date[0] && !info.migration && !info.bases && !info.comptes);
	}
	assert(fclose(f) == 0);
	return r;
}

static int lire(struct archive *a)
{
	return verifier(a->octets, a->n, "1.0.0", "196");
}

static void noms(void)
{
	struct archive a;
	static const char *const oui[] = {
		".env.ssr", "docker-compose.override.yml", "data/tls/ca.pem", "data/wireguard/cle",
		"etc/wireguard/hub-server.key", "data/caster-conf/ports.txt", "data/decipede/v1/config",
		"data/backup/recipients.txt", "data/backup/backup.conf", "data/antex/antenne A.atx",
		"data/updates/signing.key", "data/updates/signing.key.pub"
	};
	static const char *const non[] = {
		"", "/.env", "./.env", "../.env", "data/tls/.", "data/tls/../a", "data/tls/./a",
		"data/tls//a", "data/tls/", "data/tls/ a", "data/tls/a ", "data/tls/a\\b",
		"data/tls/a\nb", "data/tls/a*", "data/tlsX/abc", "data/tls/caster/a",
		"data/decipede/firmware/test.bin", "data/decipede/v1/firmware/test.bin",
		"data/updates/signing.key/a", "data/updates/autre", "data/backup/autre",
		"data/antex/igs20.atx", "data/antex/extra/a.atx", "data/antex/a.txt",
		"etc/wireguard/autre.key", "data/enregistrements/a", "autre.sql.gz", "base.sql", ".env"
	};
	for (size_t i = 0; i < sizeof oui / sizeof oui[0]; i++) {
		fabriquer(&a, dump, oui[i]);
		assert(lire(&a) == SAUVEGARDE_OK);
	}
	for (size_t i = 0; i < sizeof non / sizeof non[0]; i++) {
		fabriquer(&a, dump, non[i]);
		assert(lire(&a) == SAUVEGARDE_INVALIDE);
	}

	/* Préfixe USTAR et nom court désignent ici le même fichier. */
	fabriquer(&a, dump, "data/tls/ca.pem");
	unsigned char *b = a.octets + a.manifeste - 2 * BLOC;
	memset(b, 0, 100);
	memcpy(b, "ca.pem", 6);
	memcpy(b + 345, "data/tls", 8);
	somme(b);
	assert(lire(&a) == SAUVEGARDE_OK);
	b[360] = 'x';
	somme(b);
	assert(lire(&a) == SAUVEGARDE_INVALIDE);
}

static void format_tar(void)
{
	struct archive a, b;
	fabriquer(&a, dump, nullptr);
	/* Chaque variante a une somme d'en-tête correcte, sauf la première. */
	b = a;
	b.octets[148] ^= 1u;
	assert(lire(&b) == SAUVEGARDE_INVALIDE);
	static const struct {
		size_t position;
		unsigned char octet;
	} faux[] = {
		{5, 'x'}, {100, '4'}, {103, '4'}, {107, '0'}, {108, ' '}, {116, '+'}, {124, 128},
		{125, '8'}, {136, '-'}, {156, '1'}, {156, '2'}, {156, '3'}, {156, '4'}, {156, '5'},
		{156, '6'}, {156, '7'}, {156, 'x'}, {156, 'g'}, {156, 'L'}, {156, 'K'}, {156, 'S'},
		{156, 0}, {157, 'x'}, {257, 0}, {262, ' '}, {263, '1'}, {272, 'x'}, {305, 'x'},
		{335, '1'}, {343, '1'}, {350, 'x'}, {511, 'x'}
	};
	for (size_t i = 0; i < sizeof faux / sizeof faux[0]; i++) {
		b = a;
		b.octets[faux[i].position] = faux[i].octet;
		somme(b.octets);
		assert(lire(&b) == SAUVEGARDE_INVALIDE);
	}
	b = a;
	taille(b.octets, 4194305);
	assert(lire(&b) == SAUVEGARDE_LIMITE);
	b = a;
	taille(b.octets, 0);
	assert(lire(&b) == SAUVEGARDE_INCOMPLETE);
	b = a;
	b.octets[BLOC + 8] = 1;
	assert(lire(&b) == SAUVEGARDE_INVALIDE);
	b = a;
	b.octets[a.n - 1] = 'x';
	assert(lire(&b) == SAUVEGARDE_INVALIDE);
	b = a;
	b.n -= BLOC;
	assert(lire(&b) == SAUVEGARDE_INCOMPLETE);
	b.n = a.base + BLOC + 10;
	assert(lire(&b) == SAUVEGARDE_INCOMPLETE);
	b = a;
	b.n += 1;
	assert(lire(&b) == SAUVEGARDE_INVALIDE);
	size_t trop = a.n + 1048576;
	unsigned char *longue = calloc(1, trop);
	assert(longue);
	memcpy(longue, a.octets, a.n);
	assert(verifier(longue, trop, "1.0.0", "196") == SAUVEGARDE_LIMITE);
	free(longue);

	/* Manifeste en tête, en double, absent ou entre les deux fichiers. */
	size_t fin = a.n - 2 * BLOC, n = fin - a.manifeste;
	b = a;
	memcpy(b.octets, a.octets + a.manifeste, n);
	memcpy(b.octets + n, a.octets, a.manifeste);
	assert(lire(&b) == SAUVEGARDE_OK);
	memcpy(b.octets + fin, a.octets + a.manifeste, n);
	b.n += n;
	assert(lire(&b) == SAUVEGARDE_INVALIDE);
	b = a;
	memset(b.octets + a.manifeste, 0, n);
	assert(lire(&b) == SAUVEGARDE_INCOMPLETE);
	b = a;
	memcpy(b.octets + a.base, a.octets + a.manifeste, n);
	memcpy(b.octets + a.base + n, a.octets + a.base, a.manifeste - a.base);
	assert(lire(&b) == SAUVEGARDE_INVALIDE);
	b = a;
	memmove(b.octets, b.octets + a.base, a.n - a.base);
	b.n -= a.base;
	assert(lire(&b) == SAUVEGARDE_INCOMPLETE);
	b = a;
	memmove(b.octets + b.base, b.octets + b.manifeste, a.n - a.manifeste);
	b.n -= b.manifeste - b.base;
	assert(lire(&b) == SAUVEGARDE_INCOMPLETE);
}

static void remplacer(struct archive *a, const char *avant, const char *apres, int attendu)
{
	struct archive variante = *a;
	char *json = (char *)variante.octets + variante.manifeste + BLOC;
	char *position = strstr(json, avant);
	assert(position);
	size_t n = strlen(json), m = n - strlen(avant) + strlen(apres);
	assert(m < BLOC);
	memmove(position + strlen(apres), position + strlen(avant), strlen(position + strlen(avant)) + 1);
	memcpy(position, apres, strlen(apres));
	memset(json + m, 0, BLOC - m);
	taille(variante.octets + variante.manifeste, m);
	assert(lire(&variante) == attendu);
}

static void contenu_mesures(void)
{
#define SANS "\"format\":1,\"measurements\":false"
#define AVEC "\"format\":1,\"measurements\":true"
#define FORMAT "\"format\":1"
#define QC "COPY public.stream_qc (id) FROM stdin;\n11\n\\.\n"
#define CIEL "COPY public.stream_sky (id) FROM stdin;\n22\n\\.\n"
	struct archive a;
	fabriquer(&a, dump, nullptr);
	remplacer(&a, FORMAT, SANS, SAUVEGARDE_OK);
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_INCOMPLETE);
	remplacer(&a, FORMAT, FORMAT ",\"measurements\":0", SAUVEGARDE_INVALIDE);
	remplacer(&a, FORMAT, SANS ",\"autre\":1", SAUVEGARDE_INVALIDE);
	fabriquer(&a, BASES USERS "COPY public.watch_hour (mp) FROM stdin;\nSAUV1\n\\.\n" FIN, nullptr);
	remplacer(&a, FORMAT, SANS, SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, BASES USERS QC CIEL FIN, nullptr);
	assert(lire(&a) == SAUVEGARDE_OK); /* manifeste historique */
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_OK);
	remplacer(&a, FORMAT, SANS, SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, BASES USERS QC FIN, nullptr);
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_INCOMPLETE);
	remplacer(&a, FORMAT, SANS, SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, BASES USERS CIEL FIN, nullptr);
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_INCOMPLETE);
	remplacer(&a, FORMAT, SANS, SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, BASES USERS CIEL QC QC FIN, nullptr);
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, BASES USERS CIEL QC CIEL FIN, nullptr);
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_INCOMPLETE);
#define JOUR "COPY public.stream_sky_part_20261222 (id) FROM stdin;\n22\n\\.\n"
	fabriquer(&a, BASES USERS JOUR FIN, nullptr);
	remplacer(&a, FORMAT, SANS, SAUVEGARDE_INCOMPLETE);
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, BASES USERS "COPY public.stream_qc_part_avant (id) FROM stdin;\n\\.\n"
		  "COPY public.stream_sky_part_avant (id) FROM stdin;\n\\.\n" JOUR FIN, nullptr);
	remplacer(&a, FORMAT, SANS, SAUVEGARDE_INCOMPLETE);
	remplacer(&a, FORMAT, AVEC, SAUVEGARDE_OK);
#undef JOUR
#undef CIEL
#undef QC
#undef FORMAT
#undef AVEC
#undef SANS
}

static void contenu(void)
{
	struct archive a;
	fabriquer(&a, dump, nullptr);
	assert(lire(&a) == SAUVEGARDE_OK);
	assert(verifier(a.octets, a.n, "1.1.0", "0197") == SAUVEGARDE_OK);
	assert(verifier(a.octets, a.n, "1.0.0-rc.3", "196") == SAUVEGARDE_RECENTE);
	assert(verifier(a.octets, a.n, "1.0.0", "195") == SAUVEGARDE_RECENTE);
	assert(verifier(a.octets, a.n, "x", "196") == SAUVEGARDE_ERREUR);
	assert(verifier(a.octets, a.n, "1.0.0", "-1") == SAUVEGARDE_ERREUR);
	remplacer(&a, "1.0.0", "1.0.1", SAUVEGARDE_RECENTE);
	remplacer(&a, "1.0.0", "1.0.0\\u0000", SAUVEGARDE_INVALIDE);
	remplacer(&a, "1.0.0", "1.00.0", SAUVEGARDE_INVALIDE);
	remplacer(&a, "\"format\":1", "\"format\":2", SAUVEGARDE_RECENTE);
	remplacer(&a, "\"format\":1", "\"format\":1,\"format\":1", SAUVEGARDE_INVALIDE);
	remplacer(&a, "\"format\":1", "\"format\":1,\"autre\":0", SAUVEGARDE_INVALIDE);
	remplacer(&a, "2026-12-26", "2026-02-29", SAUVEGARDE_INVALIDE);
	remplacer(&a, "\"migration\":196", "\"migration\":true", SAUVEGARDE_INVALIDE);
	remplacer(&a, "\"bases\":2", "\"bases\":1", SAUVEGARDE_INVALIDE);
	remplacer(&a, "\"comptes\":1", "\"comptes\":2", SAUVEGARDE_INVALIDE);
	remplacer(&a, "\".env\"", "\".etc\"", SAUVEGARDE_INVALIDE);
	remplacer(&a, "\".env\"", "\".env.ssr\":\"x\",\".env\"", SAUVEGARDE_INCOMPLETE);
	a.octets[a.env + BLOC] ^= 1u;
	assert(lire(&a) == SAUVEGARDE_INVALIDE);

	fabriquer(&a, BASES USERS, nullptr);
	assert(lire(&a) == SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, USERS FIN, nullptr);
	assert(lire(&a) == SAUVEGARDE_INCOMPLETE);
	fabriquer(&a, BASES USERS BASES FIN, nullptr);
	assert(lire(&a) == SAUVEGARDE_INVALIDE);
	fabriquer(&a, BASES USERS FIN "\n", nullptr);
	assert(lire(&a) == SAUVEGARDE_INVALIDE);
	fabriquer(&a, BASES USERS FIN "suite\n", nullptr);
	assert(lire(&a) == SAUVEGARDE_INVALIDE);
	fabriquer(&a, dump, nullptr);
	unsigned char *base = a.octets + a.base;
	size_t n = (size_t)strtoul((const char *)base + 124, nullptr, 8);
	assert(n > 8 && n < BLOC);
	taille(base, n + 1);
	assert(lire(&a) == SAUVEGARDE_INVALIDE);
	taille(base, n - 1);
	assert(lire(&a) == SAUVEGARDE_INCOMPLETE);
	taille(base, n);
	base[BLOC + n - 8] ^= 1u; /* CRC gzip */
	assert(lire(&a) == SAUVEGARDE_INVALIDE);

	/* Deux lignes de données, dont l'une traverse plusieurs sorties de zlib. */
	char long_dump[100000];
	memset(long_dump, 'a', sizeof long_dump);
	static const char debut[] = "COPY public.bases (id) FROM stdin;\n";
	static const char fin[] = "\n2\n\\.\n" USERS FIN;
	memcpy(long_dump, debut, sizeof debut - 1);
	memcpy(long_dump + sizeof long_dump - sizeof fin, fin, sizeof fin);
	fabriquer(&a, long_dump, nullptr);
	assert(lire(&a) == SAUVEGARDE_OK);
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--seed")) {
		struct archive a;
		fabriquer(&a, dump, nullptr);
		assert(lire(&a) == SAUVEGARDE_OK);
		return fwrite(a.octets, 1, a.n, stdout) == a.n && fflush(stdout) == 0 ? 0 : 1;
	}
	assert(argc == 1);
	noms();
	format_tar();
	contenu();
	contenu_mesures();
	puts("ok    sauvegarde : USTAR, chemins, manifeste, versions, sommes, gzip, tables et fin de pg_dump");
	return 0;
}
