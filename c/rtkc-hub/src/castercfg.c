/*
 * Fichiers du caster (crates/hub/src/castercfg.rs) : sourcetable.dat, source.auth et blocklist,
 * (et rover.auth, comptes des rovers propres au hub C : rovers_comptes_db.h)
 * produits depuis la base OCTET POUR OCTET comme le Rust, réécrits seulement s'ils changent
 * (droits 0640 dès la création, préparation des quatre avant tout remplacement, retour arrière
 * en cas d'erreur de renommage, restes d'un arrêt brutal retirés), puis rechargement du caster par son API
 * d'administration. Une seule génération à la fois (verrou), rechargement dû gardé d'un appel à
 * l'autre (vrai au démarrage).
 *
 * Mots de passe de source.auth : SHA-512 crypt (« $6$sel$… », 5 000 tours, algorithme de
 * U. Drepper comme la crate sha-crypt 0.5) si CASTER_AUTH_HASH=sha512 (défaut), sel dérivé de
 * l'entrée par SHA-256.
 *
 * Fichiers de vbsd (vbs::sync, VBS allumé) : réécrits à chaque génération (vbs.c), erreur
 * journalisée sans arrêter la génération, comme le Rust. Propre au hub C : bloc « vbs: » du
 * caster.yaml effectif écrit ou retiré selon l'interrupteur du VBS (caster_yaml_vbs), puis caster
 * rechargé.
 */
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "castercfg.h"
#include "gnss_codec/gc_classify.h"
#include "gnss_codec/gc_ssr.h"
#include "noms_montages.h"
#include "http.h"
#include "json.h"
#include "log.h"
#include "mapi.h"
#include "prive.h"
#include "near.h"
#include "rovers_comptes_db.h"
#include "text.h"
#include "vbs.h"
#include "vbs_runtime.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ fonctions pures */

/* castercfg::clean : « ; », CR, LF et « : » remplacés par une espace. */
static void clean(const char *s, size_t n, mh_buf *out)
{
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		mh_buf_putc(out, (c == ';' || c == '\r' || c == '\n' || c == ':') ? ' ' : c);
	}
}

static bool controle(char c)
{
	return ((unsigned char)c < 0x20 && c != '\t') || c == 0x7F;
}

/* Texte d'une fiche dans un fichier du caster (propre au hub C) : court et sans caractère de contrôle. */
#define CHAMP_MAX 400
static void champ(const char *s, mh_buf *out)
{
	size_t n = strlen(s), debut = out->len;
	if (n > CHAMP_MAX)
		for (n = CHAMP_MAX; n && ((unsigned char)s[n] & 0xc0) == 0x80;)
			n--;
	clean(s, n, out);
	for (size_t i = debut; !mh_buf_failed(out) && i < out->len; i++)
		if (controle(out->data[i]))
			out->data[i] = ' ';
}

/* Latitude ou longitude : 0 si elle n'est pas un nombre entre -max et max. */
static double coordonnee(double v, double max)
{
	return v >= -max && v <= max ? v : 0.0;
}

void mh_str_line(const char *mp, const char *identifier, const char *network, const char *country,
		 double lat, double lon, mh_buf *out)
{
	mh_buf_putf(out, "STR;%s;", mp);
	champ(identifier, out);
	mh_buf_puts(out, ";RTCM 3.3;;2;GPS+GLO+GAL+BDS;");
	if (!*network)
		mh_buf_puts(out, "RTKC-HUB");
	else
		champ(network, out);
	mh_buf_putc(out, ';');
	if (!*country)
		mh_buf_puts(out, "FRA");
	else
		champ(country, out);
	/* {lat:.4} de Rust : arrondi exact au plus proche, égalité au pair, comme printf. */
	mh_buf_putf(out, ";%.4f;%.4f;0;0;RtkcHub;none;B;N;;", coordonnee(lat, 90.0),
		    coordonnee(lon, 180.0));
}

/* Découpe `line` sur « ; » : nombre de champs, positions dans f/fl (au plus max). */
static size_t split(const char *line, size_t n, const char **f, size_t *fl, size_t max)
{
	size_t k = 0, a = 0;
	for (size_t i = 0; i <= n && k < max; i++)
		if (i == n || line[i] == ';') {
			f[k] = line + a;
			fl[k++] = i - a;
			a = i + 1;
		}
	return k;
}

/* Champ numérique d'une ligne STR, comme le caster le lit (caster/src/commun/nombre.c). */
static bool nombre_ok(const char *s, size_t n, bool entier)
{
	char t[64];
	if (!n || n >= sizeof t)
		return false;
	memcpy(t, s, n);
	t[n] = 0;
	size_t signe = entier && (*t == '-' || *t == '+');
	if (strspn(t, entier ? "+-0123456789" : "0123456789.eE+-") != n || !strpbrk(t, "0123456789") ||
	    (entier && (n - signe > 18 || strspn(t + signe, "0123456789") != n - signe)))
		return false;
	char *fin;
	errno = 0;
	(void)strtod(t, &fin);
	return !*fin && !errno;
}

/* Ligne STR déjà enregistrée (propre au hub C) : ajoutée à out si le caster peut la lire, complétée à
 * ses 19 champs s'il n'en manque que la fin ; sinon faux, et la ligne se refait depuis la fiche. */
static bool ligne_gardee(const char *ligne, mh_buf *out)
{
	const char *f[20];
	size_t fl[20], n = strlen(ligne);
	for (size_t i = 0; i < n; i++)
		if (controle(ligne[i]))
			return false;
	size_t k = split(ligne, n, f, fl, 20);
	if (n > 8192 || k < 12 || k > 19 || !nombre_ok(f[9], fl[9], false) || !nombre_ok(f[10], fl[10], false) || !nombre_ok(f[11], fl[11], true))
		return false;
	mh_buf_put(out, ligne, n);
	for (; k < 19; k++)
		mh_buf_putc(out, ';');
	return true;
}

/* Période nominale du combiné, seulement si le réglage correspond exactement à IDF004. */
static unsigned periode_ssr_annoncee(const char *texte)
{
	char *fin;
	double valeur = strtod(texte, &fin);
	if (fin == texte || *fin)
		return 0;
	for (uint8_t i = 0; i < 16; i++) {
		unsigned secondes = gc_ssr_update_interval_seconds(i);
		if (valeur == (double)secondes)
			return secondes;
	}
	return 0;
}

void mh_mark_ssr(const char *line, size_t n, mh_buf *out)
{
	const char *f[4096];
	size_t fl[4096];
	size_t k = split(line, n, f, fl, 4096);
	bool has = false;
	if (k > 3)
		for (size_t i = 0; i + 3 <= fl[3] && !has; i++)
			has = (f[3][i] == 'S' || f[3][i] == 's') && (f[3][i + 1] == 'S' || f[3][i + 1] == 's') &&
			      (f[3][i + 2] == 'R' || f[3][i + 2] == 'r');
	for (size_t i = 0; i < k; i++) {
		if (i)
			mh_buf_putc(out, ';');
		if (i == 3 && !has)
			mh_buf_puts(out, "RTCM 3 SSR");
		else
			mh_buf_put(out, f[i], fl[i]);
	}
	if (k == 4096)
		out->failed = true;
}

void mh_mark_no_near(const char *line, size_t n, mh_buf *out)
{
	const char *f[4096];
	size_t fl[4096];
	size_t k = split(line, n, f, fl, 4096);
	for (; k < 19; k++) {
		f[k] = "";
		fl[k] = 0;
	}
	bool has = false;
	static const char W[] = "no-near";
	for (size_t i = 0; i + 7 <= fl[18] && !has; i++) {
		has = true;
		for (size_t j = 0; j < 7 && has; j++) {
			char c = f[18][i + j];
			has = (c >= 'A' && c <= 'Z' ? c + 32 : c) == W[j];
		}
	}
	for (size_t i = 0; i < k; i++) {
		if (i)
			mh_buf_putc(out, ';');
		if (i == 18 && !has) {
			size_t a, l;
			mh_trim_unicode(f[18], fl[18], &a, &l);
			if (l == 0) {
				mh_buf_puts(out, W);
			} else {
				mh_buf_put(out, f[18] + a, l);
				mh_buf_puts(out, " no-near");
			}
		} else {
			mh_buf_put(out, f[i], fl[i]);
		}
	}
	if (k == 4096)
		out->failed = true;
}

typedef struct {
	const char *s;
	size_t n;
} name_ref;

static int name_cmp(const void *a, const void *b)
{
	const name_ref *x = a, *y = b;
	if (x->n != y->n)
		return x->n < y->n ? -1 : 1;
	return memcmp(x->s, y->s, x->n);
}

/* castercfg::parse_set_aside puis mark_set_aside. */
void mh_mark_set_aside(const char *table, size_t tn, const char *list, size_t ln, mh_buf *out)
{
	/* parse_set_aside : text.lines(), trim, ni vide ni « # », valid_mountpoint ; ensemble */
	size_t cap = 0, k = 0;
	name_ref *v = nullptr;
	for (size_t a = 0; a < ln;) {
		const char *nl = memchr(list + a, '\n', ln - a);
		size_t e = nl ? (size_t)(nl - list) : ln;
		size_t ta, tl;
		mh_trim_unicode(list + a, e - a, &ta, &tl);
		const char *t = list + a + ta;
		if (tl && t[0] != '#' && mh_valid_mountpoint(t, tl)) {
			if (k == cap) {
				size_t nc = cap ? cap * 2 : 16;
				name_ref *g = realloc(v, nc * sizeof *g);
				if (!g) {
					free(v);
					out->failed = true;
					return;
				}
				v = g;
				cap = nc;
			}
			v[k++] = (name_ref){t, tl};
		}
		a = e + 1;
	}
	if (k == 0) { /* ensemble vide : la table telle quelle */
		free(v);
		mh_buf_put(out, table, tn);
		return;
	}
	qsort(v, k, sizeof *v, name_cmp);
	/* split_inclusive('\n') : chaque ligne avec sa fin */
	for (size_t a = 0; a < tn;) {
		const char *nl = memchr(table + a, '\n', tn - a);
		size_t e = nl ? (size_t)(nl - table) : tn; /* corps : sans le « \n » */
		const char *body = table + a;
		size_t bl = e - a;
		bool hit = false;
		if (bl >= 4 && !memcmp(body, "STR;", 4)) {
			const char *m = body + 4, *sc = memchr(m, ';', bl - 4);
			name_ref key = {m, sc ? (size_t)(sc - m) : bl - 4};
			hit = bsearch(&key, v, k, sizeof *v, name_cmp) != nullptr;
		}
		if (hit)
			mh_mark_no_near(body, bl, out);
		else
			mh_buf_put(out, body, bl);
		if (nl)
			mh_buf_putc(out, '\n');
		a = e + 1;
	}
	free(v);
}

/* ---- SHA-512 crypt (Drepper), comme sha_crypt::sha512_crypt_b64 ---- */

static int sha512_init(EVP_MD_CTX **c)
{
	if (!*c)
		*c = EVP_MD_CTX_new();
	return *c && EVP_DigestInit_ex(*c, EVP_sha512(), nullptr) == 1 ? 0 : -1;
}

static void upd(EVP_MD_CTX *c, const void *p, size_t n, bool *ok)
{
	*ok = *ok && EVP_DigestUpdate(c, p, n) == 1;
}

static void fin(EVP_MD_CTX *c, unsigned char out[64], bool *ok)
{
	unsigned int l = 0;
	*ok = *ok && EVP_DigestFinal_ex(c, out, &l) == 1 && l == 64;
}

/* 0 et l'empreinte (86 caractères) dans out[87], ou -1. `rounds` : 5 000 (source.auth, sans
 * « rounds= » dans l'empreinte, comme le Rust) ou le nombre de tours d'une empreinte
 * « $6$rounds=N$ » (comptes des rovers, rovers_comptes.c), borné de 1 000 à 999 999 999 comme
 * crypt(3). */
int mh_sha512_crypt(const unsigned char *pw, size_t pl, const unsigned char *salt, size_t sl, unsigned rounds,
		    char out[87])
{
	if (rounds < 1000)
		rounds = 1000;
	if (rounds > 999999999u)
		rounds = 999999999u;
	EVP_MD_CTX *c = nullptr;
	unsigned char a[64], b[64], dp[64], ds[64], cc[64];
	bool ok = true;
	unsigned char *p = nullptr, s[16];
	int rc = -1;
	if (sl > 16)
		sl = 16;
	/* B = H(pw ‖ salt ‖ pw) */
	if (sha512_init(&c))
		goto done;
	upd(c, pw, pl, &ok);
	upd(c, salt, sl, &ok);
	upd(c, pw, pl, &ok);
	fin(c, b, &ok);
	/* A = H(pw ‖ salt ‖ B[pl] ‖ bits de pl) */
	if (!ok || sha512_init(&c))
		goto done;
	upd(c, pw, pl, &ok);
	upd(c, salt, sl, &ok);
	size_t i;
	for (i = pl; i > 64; i -= 64)
		upd(c, b, 64, &ok);
	upd(c, b, i, &ok);
	for (i = pl; i > 0; i >>= 1)
		upd(c, (i & 1) ? (const void *)b : (const void *)pw, (i & 1) ? 64 : pl, &ok);
	fin(c, a, &ok);
	/* DP = H(pw × pl), P */
	if (!ok || sha512_init(&c))
		goto done;
	for (i = 0; i < pl; i++)
		upd(c, pw, pl, &ok);
	fin(c, dp, &ok);
	p = malloc(pl ? pl : 1);
	if (!p)
		goto done;
	for (i = 0; i + 64 <= pl; i += 64)
		memcpy(p + i, dp, 64);
	memcpy(p + i, dp, pl - i);
	/* DS = H(salt × (16 + A[0])), S */
	if (!ok || sha512_init(&c))
		goto done;
	for (i = 0; i < 16u + a[0]; i++)
		upd(c, salt, sl, &ok);
	fin(c, ds, &ok);
	memcpy(s, ds, sl);
	memcpy(cc, a, 64);
	for (unsigned r = 0; r < rounds && ok; r++) {
		if (sha512_init(&c)) {
			ok = false;
			break;
		}
		if (r & 1)
			upd(c, p, pl, &ok);
		else
			upd(c, cc, 64, &ok);
		if (r % 3)
			upd(c, s, sl, &ok);
		if (r % 7)
			upd(c, p, pl, &ok);
		if (r & 1)
			upd(c, cc, 64, &ok);
		else
			upd(c, p, pl, &ok);
		fin(c, cc, &ok);
	}
	if (!ok)
		goto done;
	static const char B64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	static const unsigned char ORDER[21][3] = {
		{0, 21, 42},  {22, 43, 1},  {44, 2, 23},  {3, 24, 45},  {25, 46, 4},  {47, 5, 26},
		{6, 27, 48},  {28, 49, 7},  {50, 8, 29},  {9, 30, 51},  {31, 52, 10}, {53, 11, 32},
		{12, 33, 54}, {34, 55, 13}, {56, 14, 35}, {15, 36, 57}, {37, 58, 16}, {59, 17, 38},
		{18, 39, 60}, {40, 61, 19}, {62, 20, 41}};
	size_t o = 0;
	for (int k = 0; k < 21; k++) {
		uint32_t w = ((uint32_t)cc[ORDER[k][0]] << 16) | ((uint32_t)cc[ORDER[k][1]] << 8) |
			     cc[ORDER[k][2]];
		for (int j = 0; j < 4; j++, w >>= 6)
			out[o++] = B64[w & 63];
	}
	uint32_t w = cc[63];
	out[o++] = B64[w & 63];
	out[o++] = B64[(w >> 6) & 63];
	out[o] = 0;
	rc = 0;
done:
	EVP_MD_CTX_free(c);
	if (p)
		mh_wipe(p, pl);
	free(p);
	mh_wipe(b, sizeof b);
	mh_wipe(dp, sizeof dp);
	mh_wipe(ds, sizeof ds);
	mh_wipe(s, sizeof s);
	mh_wipe(cc, sizeof cc);
	mh_wipe(a, sizeof a);
	return rc;
}

/* « $6$sel$… » ou « $6$rounds=N$sel$… » que le caster sait relire (caster/src/acces/shacrypt.c). */
static bool empreinte_ok(const char *s, size_t n)
{
	static const char ALPHA[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", TOURS[] = "rounds=";
	size_t i = 3, k;
	if (n < 3 || memcmp(s, "$6$", 3) || memchr(s, 0, n))
		return false;
	if (n - i > sizeof TOURS && !memcmp(s + i, TOURS, sizeof TOURS - 1)) {
		i += sizeof TOURS - 1;
		k = strspn(s + i, "0123456789");
		if (s[i] == '0' || k < 4 || k > 6 || strtoul(s + i, nullptr, 10) > 100000 || s[i + k] != '$')
			return false;
		i += k + 1;
	}
	k = strspn(s + i, ALPHA);
	if (!k || k > 16 || s[i + k] != '$')
		return false;
	i += k + 1;
	return n - i == 86 && strspn(s + i, ALPHA) == 86;
}

/* Mot de passe que le caster ne relirait pas tel quel en clair : son empreinte est alors écrite à la
 * place (propre au hub C). */
static bool clair_illisible(const char *s, size_t n)
{
	size_t dollars = 0;
	bool mauvais = n > 1024;
	for (size_t i = 0; i < n; i++) {
		mauvais |= controle(s[i]);
		dollars += i && s[i] == '$';
	}
	return mauvais || (n && *s == '$' && dollars >= 2);
}

void mh_auth_secret(bool hashed, const char *key, const char *user, const char *clear, mh_buf *out)
{
	mh_buf c;
	mh_buf_init(&c, 0);
	clean(clear, strlen(clear), &c);
	const char *cs = c.data ? c.data : "";
	if (empreinte_ok(cs, c.len) || (!hashed && !clair_illisible(cs, c.len))) {
		mh_buf_put(out, cs, c.len);
		goto done;
	}
	static const char ALPHA[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_puts(&m, "rtkc-hub source.auth");
	mh_buf_putc(&m, 0);
	mh_buf_puts(&m, key);
	mh_buf_putc(&m, 0);
	mh_buf_puts(&m, user);
	unsigned char d[32];
	char salt[17], h[87];
	if (mh_buf_failed(&m) || !SHA256((const unsigned char *)m.data, m.len, d)) {
		mh_buf_free(&m);
		mh_buf_put(out, cs, c.len);
		goto done;
	}
	mh_buf_free(&m);
	for (int i = 0; i < 16; i++)
		salt[i] = ALPHA[d[i] & 63];
	salt[16] = 0;
	if (mh_sha512_crypt((const unsigned char *)cs, c.len, (const unsigned char *)salt, 16, 5000, h) != 0)
		mh_buf_put(out, cs, c.len); /* comme le Rust : le clair */
	else
		mh_buf_putf(out, "$6$%s$%s", salt, h);
done:
	if (c.data)
		mh_wipe(c.data, c.len);
	mh_buf_free(&c);
}

/* Ipv4Addr/Ipv6Addr::from_str puis Display. 4 ou 16, ou 0 si illisible. */
static int parse_ip(const char *s, size_t n, unsigned char ip[16])
{
	char t[64];
	if (n == 0 || n >= sizeof t || memchr(s, 0, n))
		return 0;
	memcpy(t, s, n);
	t[n] = 0;
	if (inet_pton(AF_INET, t, ip) == 1)
		return 4;
	if (strchr(t, '%') == nullptr && inet_pton(AF_INET6, t, ip) == 1)
		return 16;
	return 0;
}

bool mh_normalize_prefix(const char *p, size_t n, mh_buf *out)
{
	size_t a, l;
	mh_trim_unicode(p, n, &a, &l);
	const char *s = p + a, *slash = memchr(s, '/', l);
	size_t il = slash ? (size_t)(slash - s) : l;
	int len = -1;
	if (slash) { /* u8::from_str : « + » permis, chiffres seulement, ≤ 255 */
		const char *q = slash + 1, *e = s + l;
		if (q < e && *q == '+')
			q++;
		if (q == e)
			return false;
		unsigned v = 0;
		for (; q < e; q++) {
			if (*q < '0' || *q > '9' || (v = v * 10 + (unsigned)(*q - '0')) > 255)
				return false;
		}
		len = (int)v;
	} else {
		mh_trim_unicode(p, n, &a, &il); /* p.trim() entier */
		s = p + a;
	}
	unsigned char ip[16];
	int k = parse_ip(s, il, ip);
	if (!k)
		return false;
	/* IPv4 écrite en IPv6 (::ffff:203.0.113.7) : le caster la compare en IPv4, on l'écrit ainsi. Plus large
	 * que /96, le réseau ne tient plus en IPv4 : refusé. */
	static const unsigned char V4_EN_V6[12] = {[10] = 0xff, [11] = 0xff};
	if (k == 16 && memcmp(ip, V4_EN_V6, sizeof V4_EN_V6) == 0) {
		if (len >= 0 && len < 96)
			return false;
		memmove(ip, ip + 12, 4);
		k = 4;
		len = len < 0 ? len : len - 96;
	}
	int max = k == 4 ? 32 : 128;
	/* Propre au hub C : 203.0.113.77/24 devient 203.0.113.0/24, les mêmes adresses. Le caster ne lit que
	 * des réseaux exacts. */
	for (int bit = len; len >= 0 && bit < max; bit++)
		ip[bit / 8] &= (unsigned char)~(0x80u >> (bit % 8));
	char txt[64];
	if (k == 4)
		snprintf(txt, sizeof txt, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
	else
		mh_ipv6_text(ip, txt);
	if (len >= 0 && (len > max || len == 0))
		return false;
	if (len >= 0 && len < max)
		mh_buf_putf(out, "%s/%d", txt, len);
	else
		mh_buf_puts(out, txt);
	return true;
}

/* prefix_contains : l'adresse `ip` (trim) appartient-elle au préfixe (normalisé ou non) ? */
bool mh_prefix_contains(const char *prefix, size_t pn, const char *ip, size_t in)
{
	mh_buf p;
	mh_buf_init(&p, 0);
	bool ok = false;
	if (!mh_normalize_prefix(prefix, pn, &p) || mh_buf_failed(&p))
		goto out;
	const char *slash = memchr(p.data, '/', p.len);
	size_t nl = slash ? (size_t)(slash - p.data) : p.len;
	unsigned len = slash ? (unsigned)strtoul(slash + 1, nullptr, 10) : (memchr(p.data, ':', p.len) ? 128u : 32u);
	unsigned char net[16], adr[16];
	mh_buf seule;
	mh_buf_init(&seule, 0);
	/* même écriture des deux côtés : une IPv4 écrite en IPv6 redevient IPv4 */
	bool lue = !memchr(ip, '/', in) && mh_normalize_prefix(ip, in, &seule) && !mh_buf_failed(&seule);
	int kn = parse_ip(p.data, nl, net), ka = lue ? parse_ip(seule.data, seule.len, adr) : 0;
	mh_buf_free(&seule);
	if (!kn || kn != ka)
		goto out;
	ok = true;
	for (unsigned bit = 0; bit < len && ok; bit++) {
		unsigned char m = (unsigned char)(0x80u >> (bit % 8));
		ok = (net[bit / 8] & m) == (adr[bit / 8] & m);
	}
out:
	mh_buf_free(&p);
	return ok;
}

/* ------------------------------------------------------------------ rendu depuis la base */

/* tokio::fs::read_to_string : contenu UTF-8 ou nullptr. À libérer. */
static char *read_text(const char *path, size_t *len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, (size_t)64 * 1024 * 1024);
	char tmp[8192];
	ssize_t r;
	while ((r = read(fd, tmp, sizeof tmp)) > 0)
		mh_buf_put(&b, tmp, (size_t)r);
	close(fd);
	if (r < 0 || mh_buf_failed(&b) || !mh_utf8_valid(b.data ? b.data : "", b.len)) {
		mh_buf_free(&b);
		return nullptr;
	}
	if (!b.data)
		mh_buf_putc(&b, 0), b.len = 0;
	return mh_buf_steal(&b, len);
}

/* str::trim_end (blancs Unicode) */
static size_t trim_end_len(const char *s, size_t n)
{
	size_t a, l;
	/* trim_unicode retire aussi le début : on ne garde que la fin retirée */
	mh_trim_unicode(s, n, &a, &l);
	return l == 0 ? 0 : a + l;
}

static bool cell(const PGresult *r, int i, int j, const char **v)
{
	if (PQgetisnull(r, i, j))
		return false;
	*v = PQgetvalue(r, i, j);
	return true;
}

static int fail(char *err, size_t el, const char *what, const PGresult *r)
{
	snprintf(err, el, "%s : %s", what, r ? PQresultErrorMessage(r) : "base injoignable");
	return -1;
}

/* La mémoire ne dispense jamais de relire les droits en base ni de comparer
 * les fichiers présents sur disque. Seul sync_impl, sous sync_lock, fournit
 * une table de destination. L'interface publique reste sans état. */
typedef struct {
	unsigned char tag[32];
	char ligne[107]; /* $6$ + 16 + $ + 86 + NUL */
} empreinte_source;

typedef struct {
	empreinte_source *v;
	size_t n, capacite;
} table_source;

static table_source precedente, avance;
static unsigned char cle_source[32];
static bool cle_prete;

static void vider_sources(table_source *t)
{
	if (t->v)
		mh_wipe(t->v, t->capacite * sizeof *t->v);
	free(t->v);
	*t = (table_source){0};
}

static int ordre_source(const void *x, const void *y)
{
	const empreinte_source *a = x, *b = y;
	return memcmp(a->tag, b->tag, sizeof a->tag);
}

static void remplacer_sources(table_source *t, table_source *nouvelle)
{
	if (nouvelle->n > 1)
		qsort(nouvelle->v, nouvelle->n, sizeof *nouvelle->v, ordre_source);
	vider_sources(t);
	*t = *nouvelle;
	*nouvelle = (table_source){0};
}

static const empreinte_source *retrouver(const table_source *t, const empreinte_source *e)
{
	return t->n ? bsearch(e, t->v, t->n, sizeof *t->v, ordre_source) : nullptr;
}

static bool index_source(empreinte_source *e, const char *nom, const char *compte, const char *mot)
{
	if (!cle_prete) {
		if (RAND_bytes(cle_source, (int)sizeof cle_source) != 1)
			return false;
		cle_prete = true;
	}
	const char *champs[] = {nom, compte, mot};
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_putc(&b, 1);
	for (size_t i = 0; i < 3; i++) {
		size_t n = strlen(champs[i]);
		mh_buf_putf(&b, "%zu:", n);
		mh_buf_put(&b, champs[i], n);
	}
	unsigned int len = 0;
	bool ok = !mh_buf_failed(&b) &&
		  HMAC(EVP_sha256(), cle_source, (int)sizeof cle_source, (const unsigned char *)b.data,
		       b.len, e->tag, &len) && len == sizeof e->tag;
	if (b.data)
		mh_wipe(b.data, b.len);
	mh_buf_free(&b);
	return ok;
}

#ifdef MH_ESSAI_SOURCES
static unsigned calculs_sources;
#endif

static void source_ligne(table_source *destination, bool h, const char *mp, const char *user,
			 const char *pw, mh_buf *out)
{
	if (!destination || !destination->v || !h || empreinte_ok(pw, strlen(pw))) {
		mh_auth_secret(h, mp, user, pw, out);
		return;
	}
	mh_buf propre;
	mh_buf_init(&propre, 0);
	clean(pw, strlen(pw), &propre);
	empreinte_source e = {0};
	const char *val = propre.data ? propre.data : "";
	bool utilise = !mh_buf_failed(&propre) && !empreinte_ok(val, propre.len) &&
		       index_source(&e, mp, user, val);
	if (propre.data)
		mh_wipe(propre.data, propre.len);
	mh_buf_free(&propre);
	const empreinte_source *trouve = utilise ? retrouver(&precedente, &e) : nullptr;
	if (utilise && !trouve)
		trouve = retrouver(&avance, &e);
	size_t debut = out->len;
	if (trouve)
		mh_buf_puts(out, trouve->ligne);
	else {
#ifdef MH_ESSAI_SOURCES
		calculs_sources++;
#endif
		mh_auth_secret(h, mp, user, pw, out);
	}
	if (utilise && !mh_buf_failed(out) && out->len - debut == sizeof e.ligne - 1 &&
	    !memcmp(out->data + debut, "$6$", 3) && destination->n < destination->capacite) {
		memcpy(e.ligne, out->data + debut, sizeof e.ligne - 1);
		destination->v[destination->n++] = e;
	}
	mh_wipe(&e, sizeof e);
}

static table_source reserver_sources(size_t n)
{
	return (table_source){.v = n ? calloc(n, sizeof(empreinte_source)) : nullptr, .capacite = n};
}

/* Une requête autonome terminée avant les calculs. Jamais de publication
 * depuis cette lecture. L'instantané sous verrou fournit les seules lignes
 * qui seront publiées, y compris si un compte vient de changer. */
static void preparer_sources(mh_db *db, const mh_config *cfg)
{
	vider_sources(&avance);
	if (!cfg->caster_hashed_auth)
		return;
	PGresult *r = mh_q(db, "SELECT mountpoint, COALESCE(source_user, mountpoint), source_password"
			      " FROM bases WHERE origin = 'local' AND state IN ('validation','active','degraded')"
			      " AND source_password IS NOT NULL UNION ALL"
			      " SELECT target_mount, 'hub', target_password FROM transform_rules WHERE enabled",
			   0, nullptr, nullptr);
	if (mh_db_ok(r)) {
		table_source t = reserver_sources((size_t)PQntuples(r));
		for (int i = 0; t.v && i < PQntuples(r); i++) {
			const char *mp = PQgetvalue(r, i, 0), *user = PQgetvalue(r, i, 1);
			if (!mh_valid_mountpoint(mp, strlen(mp)) || PQgetisnull(r, i, 2))
				continue;
			mh_buf u, ligne;
			mh_buf_init(&u, 0);
			mh_buf_init(&ligne, 0);
			champ(user, &u);
			if (!mh_buf_failed(&u))
				source_ligne(&t, true, mp, u.data ? u.data : "", PQgetvalue(r, i, 2), &ligne);
			if (ligne.data)
				mh_wipe(ligne.data, ligne.len);
			mh_buf_free(&ligne);
			mh_buf_free(&u);
		}
		remplacer_sources(&avance, &t);
	}
	PQclear(r);
}

typedef struct {
	const char *nom;
	int ligne;
} nom_source;

static int ordre_nom(const void *a, const void *b)
{
	return strcmp(((const nom_source *)a)->nom, ((const nom_source *)b)->nom);
}

static nom_source *indexer_noms(const PGresult *r)
{
	if (!mh_db_ok(r) || !PQntuples(r))
		return nullptr;
	size_t n = (size_t)PQntuples(r);
	nom_source *noms = calloc(n, sizeof *noms);
	if (noms) {
		for (int i = 0; i < PQntuples(r); i++)
			noms[i] = (nom_source){PQgetvalue(r, i, 0), i};
		qsort(noms, n, sizeof *noms, ordre_nom);
	}
	return noms;
}

static int ligne_nom(const PGresult *r, const nom_source *index, const char *nom)
{
	if (!mh_db_ok(r))
		return -1;
	if (index) {
		nom_source cle = {nom, 0};
		const nom_source *v = bsearch(&cle, index, (size_t)PQntuples(r), sizeof *index, ordre_nom);
		return v ? v->ligne : -1;
	}
	for (int i = 0; i < PQntuples(r); i++)
		if (!strcmp(PQgetvalue(r, i, 0), nom))
			return i;
	return -1;
}

/* Une fenêtre sans observations ne suffit pas à reconnaître un flux SSR.
 * L'absence temporaire de mesures se traite dans le caster, sans figer la table. */
static bool corrections_ssr(const char *texte)
{
	json_t *types = json_loads(texte, 0, nullptr);
	bool ssr = false;
	if (json_is_object(types)) {
		const char *cle;
		json_t *nombre;
		json_object_foreach(types, cle, nombre)
		{
			if (!json_is_integer(nombre) || json_integer_value(nombre) <= 0 ||
			    !*cle || strlen(cle) > 4 || strspn(cle, "0123456789") != strlen(cle))
				continue;
			unsigned t = (unsigned)strtoul(cle, nullptr, 10);
			if (gc_type_observation(t)) {
				ssr = false;
				break;
			}
			ssr = ssr || gc_type_ssr_ou_igs(t);
		}
	}
	json_decref(types);
	return ssr;
}

/* Garder la même sélection avec l'index trié ou avec la recherche
 * linéaire de repli. La table de positions accepte toutes les lignes. */
typedef struct {
	nom_source *noms;
	bool ssr_seul;
} index_noms;

static int chercher_nom(const PGresult *r, index_noms index, const char *nom)
{
	int ligne = ligne_nom(r, index.noms, nom);
	if (ligne >= 0 && index.ssr_seul && !corrections_ssr(PQgetvalue(r, ligne, 1)))
		return -1;
	return ligne;
}

static int render_sources(mh_db *db, const mh_config *cfg, mh_buf *st, mh_buf *auth, char *err, size_t el,
			  table_source *destination, mh_near_reglage *near)
{
	size_t hl = 0;
	char *header = read_text(cfg->sourcetable_header, &hl);
	index_noms refs_ssr = {.ssr_seul = true}, refs_pos = {0};
	PGresult *bases = nullptr, *ssr = nullptr, *targets = nullptr, *pos = nullptr, *x = nullptr;
	int rc = -1;
	bases = mh_q(db,
		     "SELECT mountpoint, identifier, country, network, lat, lon, str_line, source_user, source_password,"
		     " EXISTS (SELECT 1 FROM bases_en_attente a WHERE a.mountpoint=b.mountpoint)\n"
		     "           FROM bases b WHERE origin = 'local' AND state IN ('validation', 'active', 'degraded') ORDER BY mountpoint",
		     0, nullptr, nullptr);
	if (!mh_db_ok(bases)) {
		fail(err, el, "bases", bases);
		goto out;
	}
	ssr = mh_q(db,
		   "SELECT b.mountpoint, q.msg_counts::text FROM bases b CROSS JOIN LATERAL ("
		   " SELECT s.msg_counts FROM stream_qc s WHERE s.mountpoint = b.mountpoint"
		   " AND s.at > now() - interval '1 hour' ORDER BY s.at DESC LIMIT 1) q"
		   " WHERE b.origin = 'local' AND b.state IN ('validation','active','degraded') AND q.msg_counts <> '{}'::jsonb",
		   0, nullptr, nullptr); /* erreur : ensemble vide (unwrap_or_default) */
	targets = mh_q(db,
		       "SELECT source_mount, target_mount, target_password, name FROM transform_rules WHERE enabled"
		       " AND source_mount NOT IN (SELECT mountpoint FROM bases_en_attente) ORDER BY target_mount",
		       0, nullptr, nullptr);
	if (!mh_db_ok(targets)) {
		fail(err, el, "transform_rules", targets);
		goto out;
	}
	pos = mh_q(db, "SELECT mountpoint, lat, lon FROM bases", 0, nullptr, nullptr);
	if (!mh_db_ok(pos)) {
		fail(err, el, "positions", pos);
		goto out;
	}
	mh_buf_puts(st, "# Fichier généré par le Hub de RTK Community — ne pas éditer (voir sourcetable.header)\n");
	if (mh_near_lire(db, cfg->rover_max_distance_km, near)) {
		snprintf(err, el, "lecture des réglages NEAR impossible");
		goto out;
	}
	if (header)
		mh_near_entete(header, trim_end_len(header, hl), near->actif, st);
	mh_buf_putc(st, '\n');
	if (mh_vbs_actif(db, cfg) && cfg->vbs_mountpoint &&
	    mh_valid_mountpoint(cfg->vbs_mountpoint, strlen(cfg->vbs_mountpoint)))
		mh_buf_putf(st,
			    "STR;%s;VBS (station virtuelle);RTCM 3.3;1005(10),1033(10),1230(10),1077(1),1087(1),1097(1),1127(1);2;GPS+GLO+GAL+BDS;RTKC-HUB;FRA;46.000;2.000;1;0;RTK Community-VBS;none;B;N;;\n",
			    cfg->vbs_mountpoint);
	mh_buf_puts(auth, "# Fichier généré par le Hub de RTK Community — ne pas éditer\n");
	bool h = cfg->caster_hashed_auth;
	if (h && destination)
		*destination = reserver_sources((size_t)PQntuples(bases) + (size_t)PQntuples(targets));
	refs_ssr.noms = indexer_noms(ssr);
	refs_pos.noms = indexer_noms(pos);
	mh_buf_putf(auth, "%s:%s:", cfg->mapi_user, cfg->mapi_user);
	mh_auth_secret(h, cfg->mapi_user, cfg->mapi_user, cfg->mapi_password, auth);
	mh_buf_putc(auth, '\n');
	for (int i = 0; i < PQntuples(bases); i++) {
		const char *mp = PQgetvalue(bases, i, 0), *line = nullptr, *pw;
		if (mh_nom_regie(cfg, mp)) {
			mh_warn("configuration du caster : base %s ignorée, nom réservé à l'administration", mp);
			continue;
		}
		if (!mh_valid_mountpoint(mp, strlen(mp)))
			continue;
		/* L'entrée de source reste nécessaire pour recevoir les corrections. */
		if (mh_db_bool(bases, i, 9)) {
			/* Le caster demande un montage déclaré pour recevoir la source. */
			mh_buf_putf(st, "STR;%s;Observation;RTCM 3.3;;2;GPS+GLO+GAL+BDS;RTKC-HUB;;0.0000;0.0000;0;0;RtkcHub;none;B;N;;\n", mp);
		} else {
			mh_buf l;
			mh_buf_init(&l, 0);
			mh_buf want;
			mh_buf_init(&want, 0);
			mh_buf_putf(&want, "STR;%s;", mp);
			if (cell(bases, i, 6, &line) && !mh_buf_failed(&want) && strlen(line) >= want.len &&
			    !memcmp(line, want.data, want.len) && ligne_gardee(line, &l)) {
				;
			} else {
				double la = PQgetisnull(bases, i, 4) ? 0.0 : strtod(PQgetvalue(bases, i, 4), nullptr);
				double lo = PQgetisnull(bases, i, 5) ? 0.0 : strtod(PQgetvalue(bases, i, 5), nullptr);
				mh_str_line(mp, PQgetvalue(bases, i, 1), PQgetvalue(bases, i, 3),
					    PQgetvalue(bases, i, 2), la, lo, &l);
			}
			mh_buf_free(&want);
			if (chercher_nom(ssr, refs_ssr, mp) >= 0)
				mh_mark_ssr(l.data ? l.data : "", l.len, st);
			else
				mh_buf_put(st, l.data ? l.data : "", l.len);
			mh_buf_free(&l);
			mh_buf_putc(st, '\n');
		}
		if (cell(bases, i, 8, &pw)) {
			const char *user = PQgetisnull(bases, i, 7) ? mp : PQgetvalue(bases, i, 7);
			mh_buf cu;
			mh_buf_init(&cu, 0);
			champ(user, &cu);
			const char *cus = cu.data ? cu.data : "";
			mh_buf_putf(auth, "%s:%s:", mp, cus);
			source_ligne(destination, h, mp, cus, pw, auth);
			mh_buf_putc(auth, '\n');
			mh_buf_free(&cu);
		}
	}
	x = mh_q(db, "SELECT output_mountpoint, output_password, update_interval_s FROM ssr_config WHERE id = 1 AND enabled", 0,
		 nullptr, nullptr);
	if (mh_db_ok(x) && PQntuples(x) == 1 && !PQgetisnull(x, 0, 0) && !PQgetisnull(x, 0, 1)) {
		const char *mp = PQgetvalue(x, 0, 0);
		if (mh_nom_regie(cfg, mp)) {
			mh_warn("configuration du caster : flux %s ignoré, nom réservé à l'administration", mp);
		} else if (mh_valid_mountpoint(mp, strlen(mp))) {
			unsigned secondes = periode_ssr_annoncee(PQgetvalue(x, 0, 2));
			mh_buf_putf(st, "STR;%s;SSR combiné (Hub de RTK Community);IGS SSR;4076", mp);
			if (secondes)
				mh_buf_putf(st, "(%u)", secondes);
			mh_buf_puts(st, ";0;GPS+GAL+BDS;RTKC-HUB;FRA;46.000;2.000;0;0;RTK Community-Hub;none;B;N;;\n");
			mh_buf_putf(auth, "%s:hub:", mp);
			mh_auth_secret(h, mp, "hub", PQgetvalue(x, 0, 1), auth);
			mh_buf_putc(auth, '\n');
		}
	}
	PQclear(x);
	x = mh_q(db,
		 "SELECT ginan_mountpoint, ginan_password FROM ssr_config WHERE id = 1 AND ginan_enabled AND ginan_password IS NOT NULL",
		 0, nullptr, nullptr);
	if (mh_db_ok(x) && PQntuples(x) == 1 && !PQgetisnull(x, 0, 0)) {
		const char *mp = PQgetvalue(x, 0, 0);
		if (mh_nom_regie(cfg, mp)) {
			mh_warn("configuration du caster : flux %s ignoré, nom réservé à l'administration", mp);
		} else if (mh_valid_mountpoint(mp, strlen(mp))) {
			mh_buf_putf(st,
				    "STR;%s;SSR regional Ginan (Hub de RTK Community);RTCM 3 SSR;1059(30),1060(5),1242(30),1243(5),1265(30),1267(30);0;GPS+GAL;RTKC-HUB;FRA;46.000;2.000;0;0;Ginan;none;B;N;;\n",
				    mp);
			if (!cfg->ginan_managed) { /* ginan_upload_auth */
				mh_buf_putf(auth, "%s:ginan:", mp);
				mh_auth_secret(h, mp, "ginan", PQgetvalue(x, 0, 1), auth);
				mh_buf_putc(auth, '\n');
			}
		}
	}
	PQclear(x);
	x = mh_q(db,
		 "SELECT eph_mountpoint, eph_password FROM ssr_config WHERE id = 1 AND eph_enabled AND eph_password IS NOT NULL",
		 0, nullptr, nullptr);
	if (mh_db_ok(x) && PQntuples(x) == 1 && !PQgetisnull(x, 0, 0)) {
		const char *mp = PQgetvalue(x, 0, 0);
		if (mh_nom_regie(cfg, mp)) {
			mh_warn("configuration du caster : flux %s ignoré, nom réservé à l'administration", mp);
		} else if (mh_valid_mountpoint(mp, strlen(mp))) {
			mh_buf_putf(st,
				    "STR;%s;Ephemerides du reseau (Hub de RTK Community);RTCM 3.3;1019(30),1020(30),1042(30),1044(30),1045(30),1046(30);0;GPS+GLO+GAL+BDS+QZS;RTKC-HUB;FRA;46.000;2.000;0;0;RTK Community-Hub;none;B;N;;no-near\n",
				    mp);
			mh_buf_putf(auth, "%s:hub:", mp);
			mh_auth_secret(h, mp, "hub", PQgetvalue(x, 0, 1), auth);
			mh_buf_putc(auth, '\n');
		}
	}
	PQclear(x);
	x = nullptr;
	for (int i = 0; i < PQntuples(targets); i++) {
		const char *src = PQgetvalue(targets, i, 0), *tm = PQgetvalue(targets, i, 1);
		if (mh_nom_regie(cfg, tm)) {
			mh_warn("configuration du caster : flux %s ignoré, nom réservé à l'administration", tm);
			continue;
		}
		if (!mh_valid_mountpoint(tm, strlen(tm)))
			continue;
		double la = 0.0, lo = 0.0;
		int k = chercher_nom(pos, refs_pos, src);
		if (k >= 0 && !PQgetisnull(pos, k, 1) && !PQgetisnull(pos, k, 2)) {
			la = strtod(PQgetvalue(pos, k, 1), nullptr);
			lo = strtod(PQgetvalue(pos, k, 2), nullptr);
		}
		mh_buf name, l;
		mh_buf_init(&name, 0);
		mh_buf_init(&l, 0);
		mh_buf_putf(&name, "%s (corrigé)", PQgetvalue(targets, i, 3));
		mh_str_line(tm, name.data ? name.data : "", "RTKC-HUB", "FRA", la, lo, &l);
		mh_mark_no_near(l.data ? l.data : "", l.len, st);
		mh_buf_putc(st, '\n');
		mh_buf_free(&name);
		mh_buf_free(&l);
		mh_buf_putf(auth, "%s:hub:", tm);
		source_ligne(destination, h, tm, "hub", PQgetvalue(targets, i, 2), auth);
		mh_buf_putc(auth, '\n');
	}
	/* Bases mises de côté par le service VRS : plus jamais « la plus proche » tant qu'elles le
	 * sont. Relu à chaque rendu (tour du poller). Fichier absent ou illisible : aucune. */
	if (cfg->vrs_set_aside_file && !mh_buf_failed(st)) {
		size_t ll = 0;
		char *list = read_text(cfg->vrs_set_aside_file, &ll);
		mh_buf marked;
		mh_buf_init(&marked, 0);
		mh_mark_set_aside(st->data ? st->data : "", st->len, list ? list : "", list ? ll : 0, &marked);
		free(list);
		if (mh_buf_failed(&marked)) {
			mh_buf_free(&marked);
			snprintf(err, el, "mémoire");
			goto out;
		}
		mh_buf_reset(st);
		mh_buf_put(st, marked.data ? marked.data : "", marked.len);
		mh_buf_free(&marked);
	}
	if (mh_buf_failed(st) || mh_buf_failed(auth)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	rc = 0;
out:
	free(refs_pos.noms);
	free(refs_ssr.noms);
	free(header);
	PQclear(bases);
	PQclear(ssr);
	PQclear(targets);
	PQclear(pos);
	PQclear(x);
	return rc;
}

int mh_caster_render(mh_db *db, const mh_config *cfg, mh_buf *st, mh_buf *auth, char *err, size_t el)
{
	mh_near_reglage near;
	return render_sources(db, cfg, st, auth, err, el, nullptr, &near);
}

int mh_caster_render_blocklist(mh_db *db, const mh_config *cfg, mh_buf *out, char *err, size_t el)
{
	size_t bl = 0;
	char *base = read_text(cfg->blocklist_base, &bl);
	PGresult *r = mh_q(db,
			   "SELECT id, prefix, quota, reason FROM ip_blocks\n"
			   "          WHERE lifted_at IS NULL AND (expires_at IS NULL OR expires_at > now()) ORDER BY id",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		free(base);
		int rc = fail(err, el, "ip_blocks", r);
		PQclear(r);
		return rc;
	}
	mh_buf_puts(out, "# Fichier généré par le Hub de RTK Community — ne pas éditer (voir blocklist de départ)\n");
	if (base)
		mh_buf_put(out, base, trim_end_len(base, bl));
	else
		mh_buf_puts(out, "127.0.0.1 -1\n::1 -1"); /* défaut, trim_end compris */
	mh_buf_putc(out, '\n');
	free(base);
	if (PQntuples(r) > 0)
		mh_buf_puts(out, "\n# Blocages et quotas posés depuis le back-office (0 = bloqué)\n");
	for (int i = 0; i < PQntuples(r); i++) {
		mh_buf p;
		mh_buf_init(&p, 0);
		const char *pre = PQgetvalue(r, i, 1);
		if (mh_normalize_prefix(pre, strlen(pre), &p) && !mh_buf_failed(&p)) {
			mh_buf_putf(out, "# %s : ", PQgetvalue(r, i, 0));
			size_t debut = out->len;
			champ(PQgetvalue(r, i, 3), out);
			for (size_t k = debut; !mh_buf_failed(out) && k < out->len; k++)
				if (out->data[k] == '#')
					out->data[k] = ' ';
			int64_t quota = mh_db_i64(r, i, 2);
			mh_buf_putf(out, "\n%s %" PRId64 "\n", p.data, quota == MH_BLOC_SANS_LIMITE ? -1 : quota);
		}
		mh_buf_free(&p);
	}
	PQclear(r);
	if (mh_buf_failed(out)) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	return 0;
}

static int mkdir_p(const char *d)
{
	char p[4096];
	size_t n = strlen(d);
	if (n >= sizeof p)
		return -1;
	memcpy(p, d, n + 1);
	for (size_t i = 1; i <= n; i++)
		if (p[i] == '/' || p[i] == 0) {
			char c = p[i];
			p[i] = 0;
			if (mkdir(p, 0755) != 0 && errno != EEXIST)
				return -1;
			p[i] = c;
		}
	return 0;
}

/* SYNC_LOCK et RELOAD_PENDING du Rust. Le hub C a plusieurs processus (mh-backoffice, mh-poller,
 * mh-hubctl ; le Rust n'en a qu'un) : l'exclusion est un verrou de fil PLUS un verrou fcntl sur
 * « sync.lock », et « rechargement en attente » est le fichier « reload-pending » (posé au
 * démarrage de mh-backoffice comme le AtomicBool::new(true) du Rust, retiré après un rechargement
 * réussi). Les deux sont dans le dossier privé du hub (prive.h), pas dans celui du caster qu'un
 * autre conteneur écrit (audit de décembre 2026, P-06 et P-08). */
static pthread_mutex_t sync_lock = PTHREAD_MUTEX_INITIALIZER;

bool mh_caster_pending(const mh_config *cfg)
{
	char p[4200];
	return mh_prive_chemin(cfg, "reload-pending", p, sizeof p) == 0 && mh_prive_present(p);
}

static int set_marker(const mh_config *cfg, const char *name, bool on)
{
	char p[4200];
	if (mh_prive_chemin(cfg, name, p, sizeof p) != 0)
		return -1;
	if (!on)
		return unlink(p) == 0 || errno == ENOENT ? 0 : -1;
	int fd = open(p, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
	if (fd < 0)
		return -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
		close(fd);
		errno = EINVAL;
		return -1;
	}
	return close(fd);
}

static int set_pending(const mh_config *cfg, bool on)
{
	return set_marker(cfg, "reload-pending", on);
}

/* Une interruption entre deux renommages est distincte d'un simple refus du caster.
 * Un marqueur illisible ou anormal interdit aussi tout rechargement direct. */
#define INCOMPLETE "publication-incomplete"
NODISCARD static int incomplete(const mh_config *cfg)
{
	char p[4200];
	struct stat st;
	if (mh_prive_chemin(cfg, INCOMPLETE, p, sizeof p) != 0)
		return -1;
	if (lstat(p, &st) != 0)
		return errno == ENOENT ? 0 : -1;
	return S_ISREG(st.st_mode) && st.st_uid == geteuid() ? 1 : -1;
}

int mh_caster_mark_pending(const mh_config *cfg)
{
	if (mkdir_p(cfg->caster_config_dir) != 0)
		return -1;
	return set_pending(cfg, true);
}

/* Tous les noms sont fixes et relatifs au dossier partagé. Le lien de secours conserve
 * l'ancien fichier et ses droits sans recopier son contenu ni retirer son nom en service. */
typedef struct {
	const char *name;
	const mh_buf *content;
	char tmp[80], backup[80];
	bool staged, saved, published;
} caster_file;

#define RESTE_TMP ".tmp-"
#define RESTE_SECOURS ".avant-"
#define NOMS_ESSAIS 1000

/* Compare par morceaux, sans garder une autre copie de tous les comptes en mémoire. */
NODISCARD static int same_content(int dir, const caster_file *f)
{
	int fd = openat(dir, f->name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return -1;
	char buf[8192];
	size_t off = 0;
	int rc = 0;
	for (;;) {
		ssize_t n = read(fd, buf, sizeof buf);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			rc = n < 0 ? -1 : (off == f->content->len);
			break;
		}
		if ((size_t)n > f->content->len - off || memcmp(buf, f->content->data + off, (size_t)n))
			break;
		off += (size_t)n;
	}
	close(fd);
	mh_wipe(buf, sizeof buf);
	return rc;
}

/* 1 si prêt à publier, 0 si identique, -1 si erreur. Le nettoyage est commun à tout le lot. */
NODISCARD static int stage_file(int dir, caster_file *f)
{
	struct stat st;
	bool exists = fstatat(dir, f->name, &st, AT_SYMLINK_NOFOLLOW) == 0;
	if (!exists && errno != ENOENT)
		return -1;
	if (exists) {
		if (!S_ISREG(st.st_mode)) {
			errno = EINVAL;
			return -1;
		}
		int same = same_content(dir, f);
		if (same != 0)
			return same < 0 ? -1 : 0;
	}
	/* Un nom déjà pris (secours conservé d'un passage précédent) n'arrête pas le lot :
	 * le numéro suivant est essayé, sans jamais ouvrir ni remplacer l'entrée existante. */
	static atomic_ulong seq;
	int fd = -1;
	for (int essais = 0; fd < 0; essais++) {
		snprintf(f->tmp, sizeof f->tmp, RESTE_TMP "%ld-%lu", (long)getpid(), atomic_fetch_add(&seq, 1));
		fd = openat(dir, f->tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0640);
		if (fd < 0 && (errno != EEXIST || essais >= NOMS_ESSAIS))
			return -1;
	}
	f->staged = true;
	size_t off = 0;
	while (off < f->content->len) {
		ssize_t w = write(fd, f->content->data + off, f->content->len - off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			int e = w == 0 ? EIO : errno;
			close(fd);
			errno = e;
			return -1;
		}
		off += (size_t)w;
	}
	int synced = fsync(fd);
	if (close(fd) != 0 || synced != 0)
		return -1;
	if (exists) {
		for (int essais = 0;; essais++) {
			snprintf(f->backup, sizeof f->backup, RESTE_SECOURS "%ld-%lu", (long)getpid(),
				 atomic_fetch_add(&seq, 1));
			if (linkat(dir, f->name, dir, f->backup, 0) == 0)
				break;
			if (errno != EEXIST || essais >= NOMS_ESSAIS)
				return -1;
		}
		f->saved = true;
	}
	return 1;
}

/* Vrai seulement pour « <préfixe><chiffres>-<chiffres> », sans rien avant ni après. */
static bool nom_de_reste(const char *nom, const char *prefixe)
{
	size_t n = strlen(prefixe);
	if (strncmp(nom, prefixe, n) != 0)
		return false;
	const char *p = nom + n;
	for (int partie = 0; partie < 2; partie++) {
		if (*p < '0' || *p > '9')
			return false;
		while (*p >= '0' && *p <= '9')
			p++;
		if (partie == 0 && *p++ != '-')
			return false;
	}
	return *p == 0;
}

/* Un ancien caster.yaml porte la balise du bloc VBS : le Hub ne le réécrit qu'avec elle.
 * Illisible ou trop gros : compté comme tel, pour ne jamais retirer à tort. */
static bool reste_de_caster_yaml(int dir, const char *nom)
{
	enum { MAXI = 1 << 20 };
	bool oui = true;
	char *t = malloc(MAXI);
	int fd = openat(dir, nom, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	size_t n = 0;
	while (t && fd >= 0) {
		ssize_t r = read(fd, t + n, MAXI - n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0 || (r > 0 && n + (size_t)r == MAXI))
			break;
		if (r == 0) {
			static const char balise[] = MH_VBS_BLOC_DEBUT;
			oui = false;
			for (size_t i = 0; !oui && i < n;) {
				const char *nl = memchr(t + i, '\n', n - i);
				size_t fin = nl ? (size_t)(nl - t) : n;
				oui = fin - i == sizeof balise - 1 && memcmp(t + i, balise, fin - i) == 0;
				i = nl ? fin + 1 : n;
			}
			break;
		}
		n += (size_t)r;
	}
	if (fd >= 0)
		close(fd);
	if (t)
		mh_wipe(t, MAXI);
	free(t);
	return oui;
}

/* Restes d'un arrêt brutal, retirés sous les deux verrous (aucun autre publieur n'est alors
 * dans le dossier). Seuls des fichiers ordinaires au nom exact « .tmp-<n>-<n> » ou
 * « .avant-<n>-<n> » sont touchés. Un temporaire n'a jamais été en service. Un secours peut
 * être la génération précédente : il n'est retiré (secours = true) qu'après une publication
 * complète réussie, quand les quatre fichiers sont vérifiés. Si caster.yaml manque, un secours
 * qui en porte la balise en est peut-être le seul exemplaire : il reste, et le journal le dit.
 * Un reste non retiré n'arrête rien : stage_file prend un autre numéro. */
static void retirer_restes(int dir, bool secours)
{
	int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *d = fd >= 0 ? fdopendir(fd) : nullptr;
	if (!d) {
		mh_warn("restes de publication du caster non examinés : %s", strerror(errno));
		if (fd >= 0)
			close(fd);
		return;
	}
	struct stat st;
	bool yaml = fstatat(dir, "caster.yaml", &st, AT_SYMLINK_NOFOLLOW) == 0 || errno != ENOENT;
	for (struct dirent *e; (e = readdir(d));) {
		if (!nom_de_reste(e->d_name, secours ? RESTE_SECOURS : RESTE_TMP))
			continue;
		if (fstatat(dir, e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
			continue;
		if (secours && !yaml && reste_de_caster_yaml(dir, e->d_name)) {
			mh_warn("caster.yaml absent : le secours %s, qui en est peut-être le seul exemplaire, est conservé",
				e->d_name);
			continue;
		}
		if (unlinkat(dir, e->d_name, 0) != 0)
			mh_warn("reste de publication %s non retiré : %s", e->d_name, strerror(errno));
		else
			mh_info("reste de publication %s retiré", e->d_name);
	}
	closedir(d);
}

/* Sous les deux verrous. Le renommage est atomique par fichier. En cas d'arrêt brutal,
 * le prochain passage recalcule le lot avant d'honorer le rechargement en attente. */
NODISCARD static int publish(const mh_config *cfg, caster_file *files, size_t count, bool full, char *err, size_t el)
{
	int recovery = full ? incomplete(cfg) : 0;
	if (recovery < 0) {
		snprintf(err, el, "marqueur de publication du caster illisible");
		return -1;
	}
	int dir = open(cfg->caster_config_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dir < 0) {
		snprintf(err, el, "dossier du caster : %s", strerror(errno));
		return -1;
	}
	int rc = -1;
	bool changed = false;
	retirer_restes(dir, false);
	for (size_t i = 0; i < count; i++) {
		int r = stage_file(dir, &files[i]);
		if (r < 0) {
			snprintf(err, el, "%s : %s", files[i].name, strerror(errno));
			goto out;
		}
		changed |= r > 0;
	}
	if ((changed || recovery) && set_pending(cfg, true) != 0) {
		snprintf(err, el, "reload-pending : %s", strerror(errno));
		goto out;
	}
	if (full && changed && set_marker(cfg, INCOMPLETE, true) != 0) {
		snprintf(err, el, INCOMPLETE " : %s", strerror(errno));
		goto out;
	}
	for (size_t i = 0; i < count; i++) {
		caster_file *f = &files[i];
		if (!f->staged)
			continue;
		if (renameat(dir, f->tmp, dir, f->name) != 0) {
			snprintf(err, el, "%s : %s", f->name, strerror(errno));
			goto out;
		}
		f->published = true;
	}
	if ((changed || recovery) && fsync(dir) != 0) {
		snprintf(err, el, "dossier du caster : %s", strerror(errno));
		goto out;
	}
	/* Même si les quatre fichiers sont déjà à jour après un arrêt, seule leur
	 * vérification complète permet de lever l'interdiction de rechargement. */
	if (full && (changed || recovery) && set_marker(cfg, INCOMPLETE, false) != 0) {
		snprintf(err, el, INCOMPLETE " : %s", strerror(errno));
		goto out;
	}
	rc = changed ? 1 : 0;
out:
	for (size_t i = count; i > 0; i--) {
		caster_file *f = &files[i - 1];
		if (rc < 0 && f->published) {
			int r = f->saved ? renameat(dir, f->backup, dir, f->name) : unlinkat(dir, f->name, 0);
			if (r != 0) {
				mh_error("restauration de %s impossible : %s", f->name, strerror(errno));
				snprintf(err, el, "restauration de %s impossible", f->name);
			}
			continue; /* conserver le secours si la restauration elle-même a échoué */
		}
		if (f->saved && unlinkat(dir, f->backup, 0) != 0)
			mh_warn("secours de %s non retiré : %s", f->name, strerror(errno));
		if (f->staged && !f->published && unlinkat(dir, f->tmp, 0) != 0)
			mh_warn("temporaire de %s non retiré : %s", f->name, strerror(errno));
	}
	if (full && rc >= 0)
		retirer_restes(dir, true);
	close(dir);
	return rc;
}

/* Identiques aux bornes de la copie préparée (table/sourcetable.h et les trois en-têtes d'accès).
 * Vérification sur les octets rendus, jamais sur une estimation du nombre de comptes. */
enum { MIO_CASTER = 1024 * 1024, MAX_ACCES = 16 * MIO_CASTER, MAX_TABLE = 8 * MIO_CASTER };
static thread_local mh_caster_volume volume;

const mh_caster_volume *mh_caster_dernier_volume(void)
{
	return &volume;
}

static void relever_volume(const char *nom, const mh_buf *b, size_t maximum)
{
	/* Le premier octet à 80 % est l'arrondi supérieur de 4 * maximum / 5. */
	if (!mh_buf_failed(b) && b->len < maximum - maximum / 5)
		return;
	size_t pos = strlen(volume.texte);
	snprintf(volume.texte + pos, sizeof volume.texte - pos, "%s%s (%zu / %zu octets)%s",
		 pos ? ", " : "", nom, b->len, maximum, mh_buf_failed(b) ? " incomplet" : "");
	if (b->len > maximum || mh_buf_failed(b))
		volume.refus = true;
}

static void mesurer(const mh_buf *st, const mh_buf *auth, const mh_buf *bl, const mh_buf *rauth)
{
	volume = (mh_caster_volume){.mesure = true};
	relever_volume("sourcetable.dat", st, MAX_TABLE);
	relever_volume("source.auth", auth, MAX_ACCES);
	relever_volume("blocklist", bl, MAX_ACCES);
	relever_volume("rover.auth", rauth, MAX_ACCES);
}

int mh_caster_publier_lot(const mh_config *cfg, const mh_buf *st, const mh_buf *auth, const mh_buf *bl,
			  const mh_buf *rauth, char *err, size_t el)
{
	mesurer(st, auth, bl, rauth);
	if (volume.refus) {
		snprintf(err, el, "fichiers du caster trop grands ou incomplets, lot non publié : %s", volume.texte);
		return -1;
	}
	caster_file files[] = {{.name = "sourcetable.dat", .content = st},
			       {.name = "source.auth", .content = auth},
			       {.name = "blocklist", .content = bl},
			       {.name = "rover.auth", .content = rauth}};
	return publish(cfg, files, sizeof files / sizeof files[0], true, err, el);
}

/* Verrou fcntl (POSIX) sur sync.lock du dossier privé, attendu 10 s au plus. Sans lui,
 * deux processus pourraient publier des générations différentes en même temps. */
#define LOCK_WAIT_MS 10000
static int lock_dir(const mh_config *cfg)
{
	char p[4200];
	if (mh_prive_chemin(cfg, "sync.lock", p, sizeof p) != 0)
		return -1;
	int fd = open(p, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return -1;
	struct flock fl = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
	for (int ms = 0; fcntl(fd, F_SETLK, &fl) != 0; ms += 20) {
		if ((errno != EACCES && errno != EAGAIN && errno != EINTR) || ms >= LOCK_WAIT_MS) {
			mh_warn("verrou de synchronisation du caster (%s) : %s", p,
				ms >= LOCK_WAIT_MS ? "toujours pris après 10 s" : strerror(errno));
			close(fd);
			return -1;
		}
		struct timespec t = {0, 20 * 1000 * 1000};
		nanosleep(&t, nullptr);
	}
	return fd;
}

/* Fichiers du caster, sous le nom qu'il leur donne dans « kept », puis celui montré. */
static const char *const NOMS[][2] = {
	{"sourcetable", "table des bases (sourcetable.dat)"},
	{"source.auth", "mots de passe des bases (source.auth)"},
	{"host.auth", "mots de passe par nom d'hôte (host.auth)"},
	{"blocklist", "adresses bloquées (blocklist)"},
	{"rover_auth", "comptes des rovers (rover.auth)"},
	{"certificat_tls", "certificat TLS"},
};

/* Fichiers que le caster a refusés au dernier passage de ce fil (mh_caster_refuses) : en clair, et un
 * bit par ligne de NOMS (tous si on ne sait pas lesquels). */
static thread_local char refuses[400];
static thread_local size_t refus_vus;

const char *mh_caster_refuses(void)
{
	return refuses;
}

bool mh_caster_repris(int sync, const char *fichier)
{
	if (sync >= 0)
		return true;
	for (size_t k = 0; *refuses && k < sizeof NOMS / sizeof *NOMS; k++)
		if (!strcmp(fichier, NOMS[k][0]))
			return !(refus_vus >> k & 1);
	return false;
}

/* Le caster nomme dans « kept » les fichiers qu'il n'a pas pu relire : il garde les anciens. */
static void noter_refuses(const json_t *kept)
{
	bool autre = !json_is_array(kept);
	size_t i, vus = 0;
	json_t *e;
	json_array_foreach(kept, i, e) {
		const char *nom = nullptr;
		for (size_t k = 0; json_is_string(e) && k < sizeof NOMS / sizeof *NOMS; k++)
			if (!strcmp(json_string_value(e), NOMS[k][0]) && !(vus >> k & 1)) {
				nom = NOMS[k][1];
				vus |= (size_t)1 << k;
			}
		if (nom)
			snprintf(refuses + strlen(refuses), sizeof refuses - strlen(refuses), "%s%s", *refuses ? ", " : "", nom);
		else
			autre = true;
	}
	refus_vus = autre ? SIZE_MAX : vus;
	if (autre)
		snprintf(refuses + strlen(refuses), sizeof refuses - strlen(refuses), "%sautre réglage du caster",
			 *refuses ? ", " : "");
}

NODISCARD static int reload_locked(const mh_config *cfg, char *err, size_t el)
{
	*refuses = 0;
	if (incomplete(cfg) != 0) {
		snprintf(err, el, "publication du caster à vérifier : régénérer les quatre fichiers avant de recharger");
		return -1;
	}
	if (set_pending(cfg, true) != 0) {
		snprintf(err, el, "reload-pending : %s", strerror(errno));
		return -1;
	}
	mh_buf body;
	mh_buf_init(&body, 0);
	int rc = mh_mapi_post_err(cfg, "reload", nullptr, &body, err, el);
	if (rc == 0) {
		json_t *v = mh_json_parse_serde(body.data ? body.data : "", body.len);
		/* Le caster peut refuser la configuration avec HTTP 200 et result = -1.
		 * Les anciennes réponses sans champ result restent acceptées. */
		json_t *result = json_object_get(v, "result"), *kept = json_object_get(v, "kept");
		if (!json_is_object(v) || (result && !json_is_integer(result))) {
			snprintf(err, el, "invalid caster JSON response");
			rc = -1;
		} else if (result && json_integer_value(result) < 0) {
			snprintf(err, el, "rechargement refusé par le caster");
			snprintf(refuses, sizeof refuses, "réglages du caster (caster.yaml), et donc tous ses fichiers");
			refus_vus = SIZE_MAX; /* aucun fichier relu */
			rc = -1;
		} else if (kept && !(json_is_array(kept) && !json_array_size(kept))) {
			noter_refuses(kept);
			snprintf(err, el, "le caster a refusé un fichier et garde l'ancien : %s", refuses);
			rc = -1;
		} else {
			mh_info("configuration du caster régénérée et rechargée");
			if (set_pending(cfg, false) != 0)
				mh_warn("reload-pending non retiré : %s", strerror(errno));
		}
		json_decref(v);
	}
	mh_buf_free(&body);
	return rc;
}

/* La demande manuelle sans régénération attend aussi la fin de la publication. */
int mh_caster_reload(const mh_config *cfg, char *err, size_t el)
{
	pthread_mutex_lock(&sync_lock);
	int fd = lock_dir(cfg), rc = -1;
	if (fd < 0)
		snprintf(err, el, "verrou de synchronisation du caster indisponible");
	else {
		rc = reload_locked(cfg, err, el);
		close(fd);
	}
	pthread_mutex_unlock(&sync_lock);
	return rc;
}

/* La réponse à la requête ne doit pas dépendre du passage d'un autre fil entre-temps. */
static thread_local bool rover_auth_ok = true;

bool mh_caster_rover_auth_ok(void)
{
	return rover_auth_ok;
}

void mh_caster_note_reload(mh_db *db)
{
	/* Propre au hub C : heure du dernier rechargement réussi (Réseau › Caster, « Dernier
	 * rechargement ») ; rien d'autre n'est gardé. Un échec d'écriture ne fait pas échouer le
	 * rechargement, déjà fait. */
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ('caster:dernier_rechargement', '{}'::jsonb, now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r))
		mh_warn("heure du dernier rechargement du caster non gardée : %s", PQresultErrorMessage(r));
	PQclear(r);
}

/* Bloc « vbs: » du caster.yaml effectif (propre au hub C, vbs.h) : présent si le VBS est allumé
 * (réglage de Vigie, mh_vbs_actif), vide s'il est éteint, pour que le caster n'essaie jamais vbsd
 * quand celui-ci est au repos. 1 si caster.yaml a été réécrit (le caster doit être rechargé), 0
 * sinon. Rien n'arrête la génération : fichier absent (rien à faire), sans balises (caster pas
 * encore redémarré avec le nouvel entrypoint), fragment illisible, erreur d'écriture : averti une
 * fois, fichier laissé. */
static atomic_bool bloc_vbs_averti;

static void bloc_vbs_avertir(const char *quoi, const char *detail)
{
	if (!atomic_exchange(&bloc_vbs_averti, true))
		mh_warn("bloc VBS du caster non géré (%s%s%s) : le caster garde celui de son démarrage", quoi,
			detail ? " : " : "", detail ? detail : "");
}

static int caster_yaml_vbs(const mh_config *cfg, bool actif)
{
	char path[4096];
	snprintf(path, sizeof path, "%s/caster.yaml", cfg->caster_config_dir);
	size_t yl = 0, fl = 0;
	errno = 0;
	char *yaml = read_text(path, &yl);
	if (!yaml) {
		/* Absent : caster qui ne partage pas ce dossier (autre installation, essais) ; rien à
		 * faire, sans bruit. Présent mais illisible : averti une fois. */
		if (errno != ENOENT)
			bloc_vbs_avertir("caster.yaml illisible", path);
		return 0;
	}
	char *frag = nullptr;
	if (actif) {
		const char *fp = getenv("CASTER_VBS_YAML");
		if (!fp || !*fp)
			fp = MH_VBS_BLOC_FRAGMENT;
		frag = read_text(fp, &fl);
		if (!frag) {
			bloc_vbs_avertir("fragment illisible", fp);
			free(yaml);
			return 0;
		}
		/* Le caster ne cherche l'adresse du moteur qu'à son démarrage et au rechargement. Un moteur lancé
		 * ou recréé après lui resterait introuvable : sa marque change le bloc, donc recharge. */
		char marque[256];
		mh_vbs_engine_mark(cfg->vbsd_etat, marque);
		size_t ml = strlen(marque);
		if (ml) {
			bool fin = !fl || frag[fl - 1] == '\n';
			char *plus = realloc(frag, fl + ml + 3);
			if (!plus) {
				free(frag);
				free(yaml);
				return 0;
			}
			frag = plus;
			fl += (size_t)snprintf(frag + fl, ml + 3, "%s%s\n", fin ? "" : "\n", marque);
		}
	}
	int w = 0;
	mh_buf nv;
	mh_buf_init(&nv, 0);
	int r = mh_vbs_bloc_caster(yaml, yl, frag, fl, cfg->vbs_mountpoint, &nv);
	if (r == 1) {
		bloc_vbs_avertir("balises absentes ou en double", path);
	} else if (r < 0) {
		bloc_vbs_avertir("fragment ou point de montage VBS refusé", cfg->vbs_mountpoint);
	} else if (nv.len != yl || memcmp(nv.data, yaml, yl) != 0) {
		/* Relu juste avant d'écrire : si l'entrypoint du caster vient de le réécrire (caster qui
		 * redémarre), on ne remplace pas sa version ; le passage suivant (une minute) reprend. */
		size_t l2 = 0;
		char *encore = read_text(path, &l2);
		bool pareil = encore && l2 == yl && memcmp(encore, yaml, yl) == 0;
		free(encore);
		char werr[512] = "";
		if (pareil) {
			caster_file f = {.name = "caster.yaml", .content = &nv};
			w = publish(cfg, &f, 1, false, werr, sizeof werr);
			if (w < 0) {
				mh_warn("bloc VBS du caster : %s", werr);
				w = 0;
			} else if (w > 0) {
				mh_info("bloc VBS du caster %s (VBS %s dans Vigie)", actif ? "ajouté" : "retiré",
					actif ? "allumé" : "éteint");
				atomic_store(&bloc_vbs_averti, false);
			}
		}
	} else {
		atomic_store(&bloc_vbs_averti, false);
	}
	mh_buf_free(&nv);
	free(frag);
	free(yaml);
	return w;
}

/* Un résultat n'est partageable qu'entre appels déjà signalés avant
 * l'instantané, avec la même configuration immuable du processus. */
static _Atomic uint64_t demandes;
static uint64_t couvert;
static int couvert_rc;
static mh_caster_volume volume_couvert;
static const mh_config *couvert_cfg;

static int caster_yaml_near(const mh_config *cfg, double avance_m, char *err, size_t el)
{
	if (avance_m == 0.0)
		return 0;
	char path[4096];
	snprintf(path, sizeof path, "%s/caster.yaml", cfg->caster_config_dir);
	size_t n = 0, l = 0;
	char *texte = read_text(path, &n);
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = -1;
	snprintf(err, el, "bloc NEAR absent ou non modifiable");
	if (texte && !mh_near_bloc(texte, n, avance_m, &b)) {
		if (mh_near_avance(texte, n) == avance_m) {
			rc = 0;
		} else {
			char *relu = read_text(path, &l);
			if (relu && n == l && !memcmp(relu, texte, n)) {
				caster_file f = {.name = "caster.yaml", .content = &b};
				rc = publish(cfg, &f, 1, false, err, el);
			}
			free(relu);
		}
	}
	free(texte);
	mh_buf_free(&b);
	return rc;
}

/* Pose la forme `d` à la place de celle, parmi `formes`, qui suit la balise `debut`. */
static int bloc_poser(const char *yaml, size_t n, const char *debut, const char *const *formes, size_t nf, size_t d,
		      mh_buf *out)
{
	const char *bloc = strstr(yaml, debut);
	if (strlen(yaml) != n || !bloc || strstr(bloc + 1, debut))
		return 1;
	size_t l = 0;
	for (size_t i = 0; i < nf && !l; i++)
		if (!strncmp(bloc, formes[i], strlen(formes[i])))
			l = strlen(formes[i]);
	if (!l)
		return 1;
	if (!out)
		return 0;
	mh_buf_put(out, yaml, (size_t)(bloc - yaml));
	mh_buf_puts(out, formes[d]);
	mh_buf_put(out, bloc + l, n - (size_t)(bloc + l - yaml));
	return mh_buf_failed(out) ? -1 : 0;
}

int mh_caster_bloc_l2(const char *yaml, size_t n, bool allumee, mh_buf *out)
{
	static const char *const FORMES[] = {"\n" MH_L2_DEBUT "\n" MH_L2_FIN "\n",
					     "\n" MH_L2_DEBUT "\n" MH_L2_CLE "\n" MH_L2_FIN "\n"};
	return bloc_poser(yaml, n, "\n" MH_L2_DEBUT, FORMES, 2, allumee, out);
}

/* Option de retrait GPS L2 P(Y) demandée dans Vigie : 0, 1, ou -1 (base). */
static int l2_demandee(mh_db *db)
{
	PGresult *r = mh_q(db, MH_CASTREG_L2_SQL, 0, nullptr, nullptr);
	int d = mh_db_ok(r) ? PQntuples(r) > 0 : -1;
	PQclear(r);
	return d;
}

int mh_caster_bloc_journal(const char *yaml, size_t n, mh_detail d, mh_buf *out)
{
	static const char *const FORMES[] = {
		[MH_DETAIL_ETEINT] = "\n" MH_JOURNAL_DEBUT "\n" MH_JOURNAL_FIN "\n",
		[MH_DETAIL_24H] = "\n" MH_JOURNAL_DEBUT "\n" MH_JOURNAL_CLE "\n" MH_JOURNAL_FIN "\n",
		[MH_DETAIL_PERMANENT] = "\n" MH_JOURNAL_DEBUT "\n" MH_JOURNAL_CLE "\n" MH_JOURNAL_GARDER "\n" MH_JOURNAL_FIN "\n",
	};
	return bloc_poser(yaml, n, "\n" MH_JOURNAL_DEBUT, FORMES, sizeof FORMES / sizeof *FORMES, d, out);
}

int mh_caster_detail(mh_db *db)
{
	PGresult *r = mh_q(db, MH_CASTREG_DETAIL_SQL, 0, nullptr, nullptr);
	int d = -1;
	if (mh_db_ok(r)) {
		const char *v = PQntuples(r) > 0 ? PQgetvalue(r, 0, 0) : nullptr;
		d = !v ? MH_DETAIL_ETEINT : !strcmp(v, MH_DETAIL_PERMANENT_NOM) ? MH_DETAIL_PERMANENT : MH_DETAIL_24H;
	}
	PQclear(r);
	return d;
}

/* Heure UTC en suffixe des fichiers gardés, « 20261228T101500Z » : l'ordre des textes est celui des heures. */
static bool journal_heure(time_t t, char h[static 17])
{
	struct tm tm;
	return gmtime_r(&t, &tm) && strftime(h, 17, "%Y%m%dT%H%M%SZ", &tm) == 16;
}

/* Suffixe d'un fichier gardé ; nullptr pour tout autre nom. */
static const char *journal_date(const char *x)
{
	static const char forme[] = "00000000T000000Z";
	static const size_t nom = sizeof MH_JOURNAL_FICHIER - 1;
	if (strncmp(x, MH_JOURNAL_FICHIER ".", nom + 1) != 0 || strlen(x + nom + 1) != sizeof forme - 1)
		return nullptr;
	const char *h = x + nom + 1;
	for (size_t i = 0; forme[i]; i++)
		if (forme[i] == '0' ? h[i] < '0' || h[i] > '9' : h[i] != forme[i])
			return nullptr;
	return h;
}

size_t mh_caster_journal_menage(const mh_config *cfg, mh_detail d, time_t maintenant)
{
	char vieux[17], futur[17];
	bool permis = d == MH_DETAIL_PERMANENT && journal_heure(maintenant - 28 * 86400, vieux) &&
		      journal_heure(maintenant + 86400, futur);
	DIR *dir = opendir(cfg->caster_config_dir);
	if (!dir)
		return errno == ENOENT ? 0 : 1;
	size_t refus = 0;
	const struct dirent *e;
	while (permis && (e = readdir(dir))) {
		const char *h = journal_date(e->d_name);
		permis = !h || strcmp(h, futur) <= 0;
	}
	rewinddir(dir);
	while ((e = readdir(dir))) {
		const char *x = e->d_name, *h = journal_date(x);
		if (h ? permis && strcmp(h, vieux) > 0 : d == MH_DETAIL_24H || strcmp(x, MH_JOURNAL_FICHIER) != 0)
			continue;
		if (unlinkat(dirfd(dir), x, 0) != 0 && errno != ENOENT)
			refus++;
	}
	closedir(dir);
	return refus;
}

/* Écrit ce bloc selon `detail` (-1 : base illisible, rien) ; le caster change de forme en le relisant. 1 si
 * caster.yaml a changé, 0 sinon. Fichier absent (autre installation) ou réécrit pendant ce temps par le
 * démarrage du caster : le passage suivant reprend. */
static int caster_yaml_journal(const mh_config *cfg, int detail)
{
	static const char *const DIT[] = {
		[MH_DETAIL_ETEINT] = "éteint : effacé",
		[MH_DETAIL_24H] = "allumé : adresses et positions des rovers, 24 h au plus",
		[MH_DETAIL_PERMANENT] = "allumé en permanence : adresses et positions des rovers, 30 jours au plus par ligne",
	};
	static atomic_bool averti;
	char path[4096], err[512] = "bloc du journal détaillé absent ou modifié à la main";
	snprintf(path, sizeof path, "%s/caster.yaml", cfg->caster_config_dir);
	int w = 0;
	size_t n = 0, l = 0;
	char *yaml = detail < 0 ? nullptr : read_text(path, &n);
	if (!yaml)
		return 0;
	mh_buf b;
	mh_buf_init(&b, 0);
	int r = mh_caster_bloc_journal(yaml, n, (mh_detail)detail, &b);
	if (r == 0 && (b.len != n || memcmp(b.data, yaml, n) != 0)) {
		char *relu = read_text(path, &l);
		if (relu && l == n && !memcmp(relu, yaml, n)) {
			caster_file f = {.name = "caster.yaml", .content = &b};
			w = publish(cfg, &f, 1, false, err, sizeof err);
		}
		free(relu);
	}
	if (w > 0)
		mh_info("journal détaillé du caster %s", DIT[detail]);
	if ((r != 0 && detail != MH_DETAIL_ETEINT) || w < 0) {
		if (!atomic_exchange(&averti, true))
			mh_warn("journal détaillé du caster : %s", err);
	} else {
		atomic_store(&averti, false);
	}
	mh_buf_free(&b);
	free(yaml);
	return w > 0;
}

/* De même pour l’option de retrait GPS L2 P(Y) (`voulue` -1 : base illisible, rien). Le caster la suit au rechargement,
 * sans couper un flux. */
static int caster_yaml_l2(const mh_config *cfg, int voulue)
{
	static atomic_bool averti;
	char path[4096], err[512] = "bloc absent ou modifié à la main";
	snprintf(path, sizeof path, "%s/caster.yaml", cfg->caster_config_dir);
	size_t n = 0, l = 0;
	char *yaml = voulue < 0 ? nullptr : read_text(path, &n);
	if (!yaml)
		return 0;
	mh_buf b;
	mh_buf_init(&b, 0);
	int w = 0, r = mh_caster_bloc_l2(yaml, n, voulue > 0, &b);
	if (r == 0 && (b.len != n || memcmp(b.data, yaml, n) != 0)) {
		char *relu = read_text(path, &l);
		if (relu && l == n && !memcmp(relu, yaml, n)) {
			caster_file f = {.name = "caster.yaml", .content = &b};
			w = publish(cfg, &f, 1, false, err, sizeof err);
		}
		free(relu);
	}
	if (w > 0)
		mh_info("option de retrait GPS L2 P(Y) des bases UM980 %s", voulue ? "allumée" : "éteinte");
	if ((r != 0 && voulue) || w < 0) {
		if (!atomic_exchange(&averti, true))
			mh_warn("option de retrait GPS L2 P(Y) des bases UM980 : %s", err);
	} else {
		atomic_store(&averti, false);
	}
	mh_buf_free(&b);
	free(yaml);
	return w > 0;
}

static bool partage_possible(const mh_config *cfg, uint64_t numero, bool force)
{
	return !force && couvert_cfg == cfg && numero <= couvert;
}

static int sync_impl(mh_db *db, const mh_config *cfg, bool force, char *err, size_t el)
{
	uint64_t moi = atomic_fetch_add(&demandes, 1) + 1, jusqua = 0;
	pthread_mutex_lock(&sync_lock);
	int lfd = -1;
	table_source nouvelle = {0};
	bool rendu_ok = false;
	int rc = -1;
	rover_auth_ok = false;
	volume = (mh_caster_volume){};
	*refuses = 0;
	bool tx = false;
	mh_buf st, auth, bl, rauth;
	mh_buf_init(&st, 0);
	mh_buf_init(&auth, 0);
	mh_buf_init(&bl, 0);
	mh_buf_init(&rauth, 0);
	if (PQtransactionStatus(mh_db_conn(db)) != PQTRANS_IDLE) {
		snprintf(err, el, "lecture de la configuration du caster impossible");
		goto out;
	}
	if (partage_possible(cfg, moi, force)) {
		rover_auth_ok = true;
		volume = volume_couvert;
		int resultat = couvert_rc;
		pthread_mutex_unlock(&sync_lock);
		return resultat;
	}
	couvert_cfg = nullptr;
	preparer_sources(db, cfg);
	lfd = lock_dir(cfg);
	if (lfd < 0) {
		snprintf(err, el, "verrou de synchronisation du caster indisponible");
		goto out;
	}
	/* Le même instantané pour la table, les droits et les blocages. Ne jamais valider
	 * une transaction de l'appelant, ni publier ses changements non validés. */
	jusqua = atomic_load(&demandes);
	if (mh_db_begin(db) != 0) {
		snprintf(err, el, "lecture de la configuration du caster impossible");
		goto out;
	}
	tx = true;
	PGresult *r = mh_q(db, "SET TRANSACTION ISOLATION LEVEL REPEATABLE READ READ ONLY", 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok) {
		snprintf(err, el, "lecture cohérente de la configuration du caster impossible");
		goto out;
	}
	mh_near_reglage near;
	if (render_sources(db, cfg, &st, &auth, err, el, &nouvelle, &near) != 0)
		goto out;
	rendu_ok = true;
	/* Comptes des rovers (propres au hub C, rovers_comptes_db.h) : rover.auth, lu par le caster
	 * C23 si caster.yaml le nomme (rover_auth_file) ; bases réservées marquées « no-near ». Sans
	 * compte ni base réservée : « public:* », accès ouvert comme avant, sourcetable inchangée. */
	if (mh_rc_fichiers(db, cfg->ntrip_service_password, &st, &rauth, err, el) != 0)
		goto out;
	/* Bases retirées de NEAR une par une ou d'office (near.h, propre au hub C), que le réseau soit
	 * réservé ou non. */
	if (mh_near_marquer(db, &st, err, el) != 0)
		goto out;
	if (mh_buf_failed(&st)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	if (mh_caster_render_blocklist(db, cfg, &bl, err, el) != 0)
		goto out;
	if (mh_db_commit(db) != 0) {
		snprintf(err, el, "fin de lecture de la configuration du caster impossible");
		goto out;
	}
	tx = false;
	if (mkdir_p(cfg->caster_config_dir) != 0) {
		snprintf(err, el, "%s", strerror(errno));
		goto out;
	}
	/* Avant toute écriture : un disque plein n'empêche pas d'effacer. */
	int detail = mh_caster_detail(db);
	static atomic_bool garde = false;
	if (detail >= 0) {
		size_t refus = mh_caster_journal_menage(cfg, (mh_detail)detail, time(nullptr));
		if (refus && !atomic_exchange(&garde, true))
			mh_warn("journal détaillé du caster : %zu fichier(s) impossible(s) à effacer", refus);
		else if (!refus)
			atomic_store(&garde, false);
	}
	int changed = mh_caster_publier_lot(cfg, &st, &auth, &bl, &rauth, err, el);
	if (changed < 0)
		goto out;
	rover_auth_ok = true;
	rc = 0;
	{
		char verr[512];
		if (mh_vbs_sync(db, cfg, verr, sizeof verr) < 0)
			mh_warn("fichiers de vbsd : %s", verr);
	}
	int yaml = caster_yaml_vbs(cfg, mh_vbs_actif(db, cfg));
	/* Même verrou : la seconde relecture inclut le bloc VBS qui vient d'être publié. */
	static atomic_bool averti = false;
	char detail_near[512] = "";
	int bloc = caster_yaml_near(cfg, near.avance, detail_near, sizeof detail_near);
	if (bloc < 0) {
		/* La minute suivante retente ce seul bloc. Les droits et la table
		 * déjà publiés doivent quand même parvenir au caster. */
		if (!atomic_exchange(&averti, true))
			mh_warn("NEAR : %s", detail_near);
		bloc = 0;
	} else {
		atomic_store(&averti, false);
	}
	int journal = caster_yaml_journal(cfg, detail);
	int l2 = caster_yaml_l2(cfg, l2_demandee(db));
	if (force || changed || yaml || bloc || journal || l2 || mh_caster_pending(cfg)) {
		if (reload_locked(cfg, err, el) != 0) {
			rc = -1;
			goto out;
		}
		mh_caster_note_reload(db);
		rc = 1;
	}
out:
	/* Un tampon peut être arrivé au bout pendant le rendu, avant la publication.
	 * Ne jamais annoncer une réduction de taille à partir d'un lot incomplet. */
	if (!volume.mesure && (mh_buf_failed(&st) || mh_buf_failed(&auth) ||
				mh_buf_failed(&rauth) || mh_buf_failed(&bl))) {
		mesurer(&st, &auth, &bl, &rauth);
		snprintf(err, el, "lot du caster incomplet, publication refusée : %s", volume.texte);
	}
	/* Un calcul terminé reste réutilisable même si la publication doit
	 * être retentée. Seule une publication réussie couvre un autre appel. */
	if (rendu_ok)
		remplacer_sources(&precedente, &nouvelle);
	else if (avance.n)
		remplacer_sources(&precedente, &avance);
	if (rc >= 0) {
		couvert_cfg = cfg;
		couvert = jusqua;
		couvert_rc = rc;
		volume_couvert = volume;
	}
	vider_sources(&nouvelle);
	vider_sources(&avance);
	if (tx)
		mh_db_rollback(db);
	if (lfd >= 0)
		close(lfd); /* lève le verrou fcntl */
	if (auth.data)
		mh_wipe(auth.data, auth.len);
	if (rauth.data)
		mh_wipe(rauth.data, rauth.len);
	mh_buf_free(&rauth);
	mh_buf_free(&st);
	mh_buf_free(&auth);
	mh_buf_free(&bl);
	pthread_mutex_unlock(&sync_lock);
	return rc;
}

int mh_caster_sync(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	return sync_impl(db, cfg, false, err, el);
}

int mh_caster_sync_forced(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	return sync_impl(db, cfg, true, err, el);
}
