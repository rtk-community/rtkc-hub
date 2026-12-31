/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Contrat 17. La preuve du projet accompagne le binaire pendant tout son parcours. */
#include "publication.h"

#include <openssl/evp.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "b64.h"
#include "json.h"
#include "station.h"
#include "mh_common.h"

static bool decode(const char *p, size_t n, unsigned char *dst, size_t cap, size_t *len)
{
	if (!n || n % 4)
		return false;
	if (p[n - 1] == '=')
		n--;
	if (p[n - 1] == '=')
		n--;
	return mh_b64_decode(MH_B64_STD, p, n, dst, cap, len) == 0;
}

static bool ed25519(const char *s, unsigned char *p, size_t n)
{
	size_t len;
	return s && !strncmp(s, "ed25519:", 8) && decode(s + 8, strlen(s + 8), p, n, &len) && len == n;
}

static bool verifie(const json_t *m, const char *sig)
{
	unsigned char key[32], signature[64];
	if (!ed25519(mh_publication_key(), key, sizeof key) || !ed25519(sig, signature, sizeof signature))
		return false;
	mh_buf b;
	mh_buf_init(&b, 0);
	EVP_PKEY *pk = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, key, sizeof key);
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	bool ok = pk && ctx && mh_json_dump(m, &b) == 0 &&
		  EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, pk) == 1 &&
		  EVP_DigestVerify(ctx, signature, sizeof signature, (const unsigned char *)b.data, b.len) == 1;
	EVP_MD_CTX_free(ctx);
	EVP_PKEY_free(pk);
	mh_buf_free(&b);
	return ok;
}

static bool meme(const json_t *m, const char *champ, const char *valeur)
{
	const json_t *v = json_object_get(m, champ);
	return json_is_string(v) && json_string_length(v) == strlen(valeur) &&
	       !strcmp(json_string_value(v), valeur);
}

static bool preuve(const json_t *hub)
{
	const json_t *doc = json_object_get(hub, "project");
	const json_t *m = json_object_get(doc, "manifest");
	const json_t *sig = json_object_get(doc, "signature");
	static const char *const champs[] = {"edition", "version", "arch", "sha256", "size"};
	for (size_t i = 0; i < sizeof champs / sizeof *champs; i++)
		if (!json_equal(json_object_get(m, champs[i]), json_object_get(hub, champs[i])))
			return false;
	if (!meme(m, "edition", "station") ||
	    !(meme(m, "severity", "normal") || meme(m, "severity", "security") || meme(m, "severity", "serious")))
		return false;
	for (int i = 0; i < 2; i++) {
		json_int_t n = json_integer_value(json_object_get(m, i ? "archive_size" : "size"));
		const char *hash = json_string_value(json_object_get(m, i ? "archive_sha256" : "sha256"));
		if (n < 1 || n > 128 * 1024 * 1024 || !hash || strlen(hash) != 64 ||
		    strspn(hash, "0123456789abcdef") != 64)
			return false;
		json_t *notes = json_object_get(json_object_get(m, "notes"), i ? "fr" : "en");
		if (!json_array_size(notes) || json_array_size(notes) > 3)
			return false;
		for (size_t j = 0; j < json_array_size(notes); j++) {
			const char *line = json_string_value(json_array_get(notes, j));
			if (!line || !*line || strpbrk(line, "\r\n"))
				return false;
		}
	}
	return verifie(m, json_string_value(sig));
}

bool mh_publication_attach(mh_ctx *c, json_t *manifest)
{
	unsigned char buf[6144];
	const char *p;
	size_t n, len;
	if (!mh_upd_header(c, "x-project-manifest", &p, &n) || !decode(p, n, buf, sizeof buf, &len))
		return false;
	json_t *doc = json_loadb((const char *)buf, len, JSON_REJECT_DUPLICATES, nullptr);
	return doc && json_object_set_new(manifest, "project", doc) == 0 && preuve(manifest);
}

/* Cinq colonnes contiguës décrivent le fichier. Comparer aussi les colonnes renvoyées
 * à la Station, indépendamment de la cohérence interne des deux manifestes. */
bool mh_publication_row(const PGresult *r, int row, int manifest, int version)
{
	json_t *m = mh_upd_val(r, row, manifest);
	bool ok = preuve(m) && meme(m, "version", PQgetvalue(r, row, version)) &&
		  meme(m, "edition", PQgetvalue(r, row, version + 1)) &&
		  meme(m, "arch", PQgetvalue(r, row, version + 2)) &&
		  json_integer_value(json_object_get(m, "size")) == mh_db_i64(r, row, version + 3) &&
		  meme(m, "sha256", PQgetvalue(r, row, version + 4));
	json_decref(m);
	return ok;
}

/* État indicatif du dernier appel authentifié, sans adresse ni jeton. Il disparaît
 * au redémarrage. Le transport réel reste contrôlé à chaque échange. */
typedef struct {
	char mp[96], version[49], arch[32];
	bool tunnel, https;
	time_t when;
} contact;

enum { BUCKETS = 4096, WAYS = 8 };
static contact last[BUCKETS][WAYS];
static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;

static contact observation(const char *mp, const contact *nouveau)
{
	contact lu = {0};
	if (!mp || !*mp || strlen(mp) >= sizeof lu.mp)
		return lu;
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		return lu;
	unsigned h = 0;
	for (const char *p = mp; *p; p++)
		h = h * 31 + (unsigned char)*p;
	contact *lot = last[h % BUCKETS], *place = lot;
	pthread_mutex_lock(&verrou);
	for (int i = 0; i < WAYS; i++) {
		if (!strcmp(lot[i].mp, mp)) {
			place = &lot[i];
			if (t.tv_sec - place->when < 1200)
				lu = *place;
			break;
		}
		if (lot[i].when < place->when)
			place = &lot[i];
	}
	if (nouveau) {
		*place = *nouveau;
		memcpy(place->mp, mp, strlen(mp) + 1);
		place->when = t.tv_sec;
	}
	pthread_mutex_unlock(&verrou);
	return lu;
}

static bool stable(const char *v, unsigned parts[3])
{
	if (!v || !mh_upd_version_ok(v, strlen(v)) || strchr(v, '-'))
		return false;
	for (int i = 0; i < 3; i++) {
		if (v[0] == '0' && v[1] >= '0' && v[1] <= '9')
			return false;
		char *end;
		parts[i] = (unsigned)strtoul(v, &end, 10);
		v = end + (i != 2);
	}
	return true;
}

static bool annonce(const mh_ctx *c, contact *vu)
{
	const char *p;
	size_t n;
	if (!mh_upd_header(c, "x-station-update", &p, &n) || n < 18 || n >= 128 ||
	    memcmp(p, "project-v1/", 11) || memchr(p, 0, n))
		return false;
	const char *v = p + 11, *sep = memchr(v, '/', n - 11);
	if (!sep || sep - v > 48 || p + n - sep > 32)
		return false;
	char version[49] = {0}, arch[32] = {0};
	memcpy(version, v, (size_t)(sep - v));
	memcpy(arch, sep + 1, (size_t)(p + n - sep - 1));
	unsigned parts[3];
	if (!stable(version, parts) || parts[0] < 1 ||
	    (strcmp(arch, "aarch64-musl") && strcmp(arch, "armv7-musl") && strcmp(arch, "x86_64-musl") &&
	     strcmp(arch, "aarch64-gnu") && strcmp(arch, "x86_64-gnu")))
		return false;
	memcpy(vu->arch, arch, sizeof arch);
	memcpy(vu->version, version, sizeof version);
	return true;
}

bool mh_publication_transport(mh_ctx *c, const char *mountpoint)
{
	contact vu = {.tunnel = mh_peer_tunnel(c->peer_bin, c->peer_len)};
	vu.https = c->transport == MH_TRANSPORT_TLS && annonce(c, &vu);
	(void)observation(mountpoint, &vu);
	return vu.https || vu.tunnel;
}

static bool deja_installee(const char *actuelle, const char *cible)
{
	unsigned a[3], b[3];
	if (!actuelle || !cible)
		return false;
	if (!strcmp(actuelle, cible))
		return true;
	char core[49];
	size_t n = strcspn(cible, "-");
	if (n >= sizeof core)
		return false;
	memcpy(core, cible, n);
	core[n] = 0;
	if (!stable(actuelle, a) || !stable(core, b))
		return false;
	for (int i = 0; i < 3; i++)
		if (a[i] != b[i])
			return a[i] > b[i];
	return true;
}

bool mh_publication_possible(const char *mp, const char *edition, const char *arch,
			     const char *version, const char *target, const char *target_arch, json_t *detail)
{
	contact vu = observation(mp, nullptr);
	if (vu.https) {
		edition = "station";
		arch = vu.arch;
		version = vu.version;
	}
	const char *voie = !*vu.mp ? "unknown" : vu.tunnel ? "tunnel" : vu.https ? "https" : "outside";
	const char *motif = !*vu.mp ? "pending" : !vu.tunnel && !vu.https ? "vpn_required"
		: edition && *edition && strcmp(edition, "station") ? "edition"
		: arch && *arch && strcmp(arch, target_arch) ? "architecture"
		: deja_installee(version, target) ? "current" : "ready";
	if (detail) {
		json_object_set_new(detail, "path", json_string(voie));
		json_object_set_new(detail, "reason", json_string(motif));
		json_object_set_new(detail, "version", json_string(version ? version : ""));
		json_object_set_new(detail, "arch", json_string(arch ? arch : ""));
	}
	return !strcmp(motif, "ready");
}
