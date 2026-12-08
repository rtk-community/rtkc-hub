/*
 * Tunnel WireGuard (vpn.rs) : le hub écrit la liste des pairs dans WG_DIR/peers.conf, appliquée
 * par l'hôte ; la clé privée d'une base n'est jamais gardée.
 */
#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "b64.h"
#include "sql_rust.h"
#include "http.h"
#include "text.h"
#include "vpn.h"

#include "mh_common.h"

/* std::env::var(k).ok().filter(|s| !s.trim().is_empty()) */
static const char *var(const char *k)
{
	const char *s = getenv(k);
	if (!s)
		return nullptr;
	size_t a, l;
	mh_trim_unicode(s, strlen(s), &a, &l);
	return l ? s : nullptr;
}

static void copy(char *dst, size_t cap, const char *s)
{
	snprintf(dst, cap, "%s", s);
}

void mh_vpn_from_env(mh_vpn *v)
{
	memset(v, 0, sizeof *v);
	const char *e = var("WG_ENABLE");
	v->enabled = e && (!strcmp(e, "1") || !strcmp(e, "true"));
	copy(v->dir, sizeof v->dir, var("WG_DIR") ? var("WG_DIR") : "/var/lib/hub/wireguard");
	if (var("WG_ENDPOINT")) {
		v->has_endpoint = true;
		copy(v->endpoint, sizeof v->endpoint, var("WG_ENDPOINT"));
	}
	copy(v->subnet, sizeof v->subnet, var("WG_SUBNET") ? var("WG_SUBNET") : "10.88.0");
}

bool mh_vpn_contains(const mh_vpn *v, const char *ip)
{
	size_t n = strlen(v->subnet);
	if (strncmp(ip, v->subnet, n) != 0 || ip[n] != '.')
		return false;
	const char *h = ip + n + 1;
	/* u8::from_str : « + » permis, chiffres, ≤ 255 */
	if (*h == '+')
		h++;
	if (!*h)
		return false;
	unsigned x = 0;
	for (; *h; h++) {
		if (*h < '0' || *h > '9' || (x = x * 10 + (unsigned)(*h - '0')) > 255)
			return false;
	}
	return true;
}

bool mh_vpn_server_key(const mh_vpn *v, char out[45])
{
	char path[600];
	snprintf(path, sizeof path, "%s/server.pub", v->dir);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	char buf[4096];
	size_t n = 0;
	ssize_t r;
	while (n < sizeof buf && (r = read(fd, buf + n, sizeof buf - n)) > 0)
		n += (size_t)r;
	bool more = n == sizeof buf;
	close(fd);
	if (more || !mh_utf8_valid(buf, n))
		return false;
	size_t a, l;
	mh_trim_unicode(buf, n, &a, &l);
	if (l != 44)
		return false;
	memcpy(out, buf + a, 44);
	out[44] = 0;
	return true;
}

static void b64pad(const unsigned char k[32], char out[45])
{
	size_t n = mh_b64_encode(MH_B64_STD, k, 32, out); /* 43 caractères */
	while (n < 44)
		out[n++] = '=';
	out[44] = 0;
}

int mh_vpn_keypair(char priv[45], char pub[45])
{
	EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, nullptr);
	EVP_PKEY *k = nullptr;
	unsigned char sk[32], pk[32];
	size_t sl = sizeof sk, pl = sizeof pk;
	int rc = -1;
	if (ctx && EVP_PKEY_keygen_init(ctx) == 1 && EVP_PKEY_keygen(ctx, &k) == 1 &&
	    EVP_PKEY_get_raw_private_key(k, sk, &sl) == 1 && EVP_PKEY_get_raw_public_key(k, pk, &pl) == 1 &&
	    sl == 32 && pl == 32) {
		b64pad(sk, priv);
		b64pad(pk, pub);
		rc = 0;
	}
	mh_wipe(sk, sizeof sk);
	EVP_PKEY_free(k);
	EVP_PKEY_CTX_free(ctx);
	return rc;
}

int mh_vpn_allocate(mh_db *db, const mh_vpn *v, char out[160])
{
	PGresult *r = mh_q(db, SQL_VPN_ALLOCATE, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int rc = 1;
	for (int h = 2; h <= 254 && rc == 1; h++) {
		snprintf(out, 160, "%s.%d", v->subnet, h);
		bool used = false;
		for (int i = 0; i < PQntuples(r) && !used; i++)
			used = !strcmp(PQgetvalue(r, i, 0), out);
		if (!used)
			rc = 0;
	}
	PQclear(r);
	return rc;
}

/* create_dir_all : 0, ou -1 et errno. */
static int mkdirs(const char *dir)
{
	char p[600];
	snprintf(p, sizeof p, "%s", dir);
	for (char *s = p + 1; *s; s++) {
		if (*s != '/')
			continue;
		*s = 0;
		if (mkdir(p, 0777) != 0 && errno != EEXIST)
			return -1;
		*s = '/';
	}
	if (mkdir(p, 0777) != 0 && errno != EEXIST)
		return -1;
	struct stat st;
	if (stat(p, &st) != 0)
		return -1;
	if (!S_ISDIR(st.st_mode)) {
		errno = EEXIST;
		return -1;
	}
	return 0;
}

/* Message d'une erreur io de Rust : « <strerror> (os error N) ». */
static void ioerr(char *err, size_t el)
{
	int e = errno;
	snprintf(err, el, "%s (os error %d)", strerror(e), e);
}

int mh_vpn_write_peers(mh_db *db, const mh_vpn *v, char *err, size_t el)
{
	PGresult *r = mh_q(db, SQL_VPN_PEERS, 0, nullptr,
			   nullptr);
	if (!mh_db_ok(r)) {
		snprintf(err, el, "%s", PQresultErrorMessage(r));
		PQclear(r);
		return -1;
	}
	mh_buf o;
	mh_buf_init(&o, 0);
	mh_buf_puts(&o, "# Généré par le Hub de RTK Community — appliqué par rtkc-hub-wg.path\n");
	for (int i = 0; i < PQntuples(r); i++)
		mh_buf_putf(&o, "\n# %s\n[Peer]\nPublicKey = %s\nAllowedIPs = %s/32\n", PQgetvalue(r, i, 0),
			    PQgetvalue(r, i, 2), PQgetvalue(r, i, 1));
	PQclear(r);
	int rc = -1;
	char path[600], tmp[600];
	snprintf(path, sizeof path, "%s/peers.conf", v->dir);
	snprintf(tmp, sizeof tmp, "%s/peers.tmp", v->dir);
	if (mh_buf_failed(&o)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	if (mkdirs(v->dir) != 0) {
		ioerr(err, el);
		goto out;
	}
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
	if (fd < 0) {
		ioerr(err, el);
		goto out;
	}
	size_t off = 0;
	while (off < o.len) {
		ssize_t w = write(fd, o.data + off, o.len - off);
		if (w < 0) {
			ioerr(err, el);
			close(fd);
			goto out;
		}
		off += (size_t)w;
	}
	close(fd);
	if (rename(tmp, path) != 0) {
		ioerr(err, el);
		goto out;
	}
	rc = 0;
out:
	mh_buf_free(&o);
	return rc;
}

void mh_vpn_client_config(const char *priv, const char *addr, const char *server_pub, const char *endpoint,
			  const char *server_addr, mh_buf *out)
{
	mh_buf_putf(out,
		    "# Hub de RTK Community — tunnel de la base vers le caster\n"
		    "# Installation : copier dans /etc/wireguard/hub.conf puis `sudo systemctl enable --now wg-quick@hub`\n"
		    "[Interface]\nPrivateKey = %s\nAddress = %s/32\n\n"
		    "[Peer]\nPublicKey = %s\nEndpoint = %s\nAllowedIPs = %s/32\nPersistentKeepalive = 25\n",
		    priv, addr, server_pub, endpoint, server_addr);
}
