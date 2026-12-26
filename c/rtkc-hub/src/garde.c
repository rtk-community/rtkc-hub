/*
 * Conversion de crates/hub/src/garde.rs (garde du navigateur, F-02) et clientip.rs.
 *
 * Règle commune reprise d'axum : un en-tête n'est lu que si sa valeur est en ASCII visible
 * (HeaderValue::to_str) ; sinon il est traité comme absent.
 */
#include "garde.h"

#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

/* HeaderValue::to_str : tabulation ou 0x20..0x7e seulement. */
static bool visible_ascii(mh_slice v)
{
	for (size_t i = 0; i < v.n; i++) {
		unsigned char c = (unsigned char)v.p[i];
		if (!(c == '\t' || (c >= 0x20 && c < 0x7f)))
			return false;
	}
	return true;
}

static const mh_slice *header_str(const mh_http_head *h, const char *name)
{
	const mh_slice *v = mh_http_get(h, name);
	return (v && visible_ascii(*v)) ? v : nullptr;
}

static bool is_ws(unsigned char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

static mh_slice trim(mh_slice s)
{
	while (s.n && is_ws((unsigned char)s.p[0])) {
		s.p++;
		s.n--;
	}
	while (s.n && is_ws((unsigned char)s.p[s.n - 1]))
		s.n--;
	return s;
}

static unsigned char lower(unsigned char c)
{
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
}

static bool ieq(mh_slice a, mh_slice b)
{
	if (a.n != b.n)
		return false;
	for (size_t i = 0; i < a.n; i++)
		if (lower((unsigned char)a.p[i]) != lower((unsigned char)b.p[i]))
			return false;
	return true;
}

static bool ends_with(mh_slice s, const char *suf, size_t n)
{
	return s.n >= n && memcmp(s.p + s.n - n, suf, n) == 0;
}

/* ------------------------------------------------------------------ adresses */

void mh_ip_canonical(unsigned char ip[16], size_t *len)
{
	static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	if (*len == 16 && memcmp(ip, mapped, 12) == 0) {
		memmove(ip, ip + 12, 4);
		*len = 4;
	}
}

/* Ipv6Addr::fmt de Rust : « ::ffff:a.b.c.d » pour une adresse IPv4 projetée, sinon segments
 * hexadécimaux minuscules, plus longue suite (≥ 2) de segments nuls remplacée par « :: ».
 * (inet_ntop de la glibc écrit aussi « ::a.b.c.d », que le Rust n'écrit pas.) */
void mh_ipv6_text(const unsigned char ip[16], char out[64])
{
	uint16_t seg[8];
	for (int i = 0; i < 8; i++)
		seg[i] = (uint16_t)(ip[2 * i] << 8 | ip[2 * i + 1]);
	if (!seg[0] && !seg[1] && !seg[2] && !seg[3] && !seg[4] && seg[5] == 0xffff) {
		snprintf(out, 64, "::ffff:%u.%u.%u.%u", ip[12], ip[13], ip[14], ip[15]);
		return;
	}
	int best = -1, bl = 0;
	for (int i = 0; i < 8;) {
		if (seg[i]) {
			i++;
			continue;
		}
		int j = i;
		while (j < 8 && !seg[j])
			j++;
		if (j - i > bl) {
			best = i;
			bl = j - i;
		}
		i = j;
	}
	if (bl < 2)
		best = -1;
	size_t o = 0;
	for (int i = 0; i < 8; i++) {
		if (i == best) {
			o += (size_t)snprintf(out + o, 64 - o, "::");
			i += bl - 1;
			continue;
		}
		if (i > 0 && !(best >= 0 && i == best + bl))
			out[o++] = ':';
		o += (size_t)snprintf(out + o, 64 - o, "%x", seg[i]);
	}
	out[o] = 0;
}

/* VpnConfig::contains : « <sous-réseau>.<octet> » (l'adresse écrite, privée de son préfixe, est un u8). */
static bool tunnel_contains(const char *subnet, const unsigned char ip4[4])
{
	char t[32];
	snprintf(t, sizeof t, "%u.%u.%u.%u", ip4[0], ip4[1], ip4[2], ip4[3]);
	size_t sl = strlen(subnet);
	if (strncmp(t, subnet, sl) != 0 || t[sl] != '.')
		return false;
	const char *rest = t + sl + 1;
	char *end;
	long v = strtol(rest, &end, 10);
	return *rest && *end == '\0' && v >= 0 && v <= 255;
}

bool mh_peer_vpn_allowed(const unsigned char *ip, size_t len, const char *subnet)
{
	static const unsigned char one[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	const unsigned char *v4 = nullptr;
	if (len == 4) {
		if (ip[0] == 127)
			return true;
		v4 = ip;
	} else if (len == 16) {
		if (memcmp(ip, one, 16) == 0)
			return true;
		if (memcmp(ip, mapped, 12) == 0)
			v4 = ip + 12;
	}
	return v4 && tunnel_contains(subnet, v4);
}

bool mh_ip_parse(const char *s, size_t n, unsigned char out[16], size_t *len)
{
	char tmp[64];
	if (n == 0 || n >= sizeof tmp || memchr(s, '\0', n))
		return false;
	memcpy(tmp, s, n);
	tmp[n] = '\0';
	if (inet_pton(AF_INET, tmp, out) == 1) {
		*len = 4;
		return true;
	}
	if (inet_pton(AF_INET6, tmp, out) == 1) {
		*len = 16;
		return true;
	}
	return false;
}

void mh_ip_tronquee(const char *s, size_t n, char out[MH_IP_TRONQUEE_MAX])
{
	static const char illisible[] = "adresse illisible";
	unsigned char ip[16];
	size_t len = 0;
	bool ok = false;
	memcpy(out, illisible, sizeof illisible);
	if (!s)
		return;
	while (n > 0 && (s[0] == ' ' || s[0] == '\t')) {
		s++;
		n--;
	}
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r'))
		n--;
	if (n > 0 && s[0] == '[') {
		/* « [adresse IPv6]:port » */
		const char *f = memchr(s, ']', n);
		if (f)
			ok = mh_ip_parse(s + 1, (size_t)(f - s) - 1, ip, &len);
	} else {
		ok = mh_ip_parse(s, n, ip, &len);
		if (!ok) {
			/* « adresse/masque », puis « a.b.c.d:port » (un seul « : ») */
			const char *b = memchr(s, '/', n);
			const char *p = memchr(s, ':', n);
			if (b)
				ok = mh_ip_parse(s, (size_t)(b - s), ip, &len);
			else if (p && !memchr(p + 1, ':', n - (size_t)(p - s) - 1))
				ok = mh_ip_parse(s, (size_t)(p - s), ip, &len) && len == 4;
		}
	}
	if (!ok)
		return;
	mh_ip_canonical(ip, &len);
	if (len == 4)
		snprintf(out, MH_IP_TRONQUEE_MAX, "%u.%u.%u.x", ip[0], ip[1], ip[2]);
	else
		snprintf(out, MH_IP_TRONQUEE_MAX, "%x:%x:%x::x", (unsigned)(ip[0] << 8 | ip[1]),
			 (unsigned)(ip[2] << 8 | ip[3]), (unsigned)(ip[4] << 8 | ip[5]));
}

/* Rust u8::from_str : chiffres, « + » de tête permis, pas de blanc. */
static bool parse_u8(mh_slice s, unsigned *out)
{
	if (s.n && s.p[0] == '+') {
		s.p++;
		s.n--;
	}
	if (s.n == 0)
		return false;
	unsigned v = 0;
	for (size_t i = 0; i < s.n; i++) {
		if (s.p[i] < '0' || s.p[i] > '9')
			return false;
		v = v * 10 + (unsigned)(s.p[i] - '0');
		if (v > 255)
			return false;
	}
	*out = v;
	return true;
}

bool mh_net_parse(const char *str, size_t n, mh_net *out)
{
	mh_slice s = trim((mh_slice){str, n});
	const char *slash = memchr(s.p, '/', s.n);
	mh_slice a = s;
	bool has_p = false;
	unsigned p = 0;
	if (slash) {
		a.n = (size_t)(slash - s.p);
		mh_slice ps = {slash + 1, s.n - a.n - 1};
		if (!parse_u8(ps, &p))
			return false;
		has_p = true;
	}
	memset(out, 0, sizeof *out);
	if (!mh_ip_parse(a.p, a.n, out->addr, &out->len))
		return false;
	unsigned max = out->len == 4 ? 32 : 128;
	if (!has_p)
		p = max;
	if (p > max)
		return false;
	out->prefix = p;
	return true;
}

bool mh_net_contains(const mh_net *net, const unsigned char *ip_in, size_t len)
{
	unsigned char ip[16];
	if (len != 4 && len != 16)
		return false;
	memcpy(ip, ip_in, len);
	mh_ip_canonical(ip, &len);
	if (len != net->len)
		return false;
	unsigned bits = net->prefix;
	for (size_t i = 0; i < len && bits > 0; i++) {
		unsigned take = bits >= 8 ? 8 : bits;
		unsigned char m = (unsigned char)(0xff << (8 - take));
		if ((net->addr[i] & m) != (ip[i] & m))
			return false;
		bits -= take;
	}
	return true;
}

int mh_netlist_parse(const char *s, mh_netlist *out)
{
	out->v = nullptr;
	out->n = 0;
	size_t len = strlen(s), i = 0;
	while (i <= len) {
		size_t j = i;
		while (j < len && s[j] != ',')
			j++;
		mh_slice item = trim((mh_slice){s + i, j - i});
		if (item.n) {
			mh_net net;
			if (mh_net_parse(item.p, item.n, &net)) {
				mh_net *v = realloc(out->v, (out->n + 1) * sizeof *v);
				if (!v)
					return -1;
				out->v = v;
				out->v[out->n++] = net;
			}
		}
		i = j + 1;
	}
	return (int)out->n;
}

void mh_netlist_free(mh_netlist *l)
{
	free(l->v);
	l->v = nullptr;
	l->n = 0;
}

bool mh_netlist_contains(const mh_netlist *l, const unsigned char *ip, size_t len)
{
	for (size_t i = 0; i < l->n; i++)
		if (mh_net_contains(&l->v[i], ip, len))
			return true;
	return false;
}

/* ------------------------------------------------------------------ Host */

void mh_host_name(mh_slice host, mh_buf *out)
{
	mh_slice h = trim(host), name;
	size_t colons = 0;
	for (size_t i = 0; i < h.n; i++)
		colons += h.p[i] == ':';
	if (h.n && h.p[0] == '[') {
		const char *end = memchr(h.p + 1, ']', h.n - 1);
		name.p = h.p + 1;
		name.n = end ? (size_t)(end - name.p) : h.n - 1;
	} else if (colons > 1) {
		name = h;
	} else {
		const char *c = memchr(h.p, ':', h.n);
		name.p = h.p;
		name.n = c ? (size_t)(c - h.p) : h.n;
	}
	while (name.n && name.p[name.n - 1] == '.')
		name.n--;
	mh_buf_reset(out);
	for (size_t i = 0; i < name.n; i++)
		mh_buf_putc(out, (char)lower((unsigned char)name.p[i]));
}

bool mh_host_allowed(mh_slice host, const mh_strlist *declared)
{
	mh_buf nb, db;
	mh_buf_init(&nb, 4096);
	mh_buf_init(&db, 4096);
	bool ok = false;
	mh_host_name(host, &nb);
	if (mh_buf_failed(&nb))
		goto out; /* nom trop long : refusé */
	mh_slice name = {nb.data ? nb.data : "", nb.len};
	unsigned char ip[16];
	size_t iplen;
	if (name.n == 0)
		goto out;
	if (mh_ip_parse(name.p, name.n, ip, &iplen) || !memchr(name.p, '.', name.n) ||
	    ends_with(name, ".local", 6)) {
		ok = true;
		goto out;
	}
	for (size_t i = 0; i < declared->n && !ok; i++) {
		mh_slice d = trim((mh_slice){declared->v[i], strlen(declared->v[i])});
		while (d.n && d.p[d.n - 1] == '.')
			d.n--;
		mh_buf_reset(&db);
		for (size_t k = 0; k < d.n; k++)
			mh_buf_putc(&db, (char)lower((unsigned char)d.p[k]));
		mh_slice dl = {db.data ? db.data : "", db.len};
		if (dl.n >= 2 && dl.p[0] == '*' && dl.p[1] == '.') {
			/* name.ends_with(".suffixe") */
			mh_slice suf = {dl.p + 1, dl.n - 1};
			ok = name.n >= suf.n && memcmp(name.p + name.n - suf.n, suf.p, suf.n) == 0;
		} else {
			ok = dl.n == name.n && memcmp(dl.p, name.p, name.n) == 0;
		}
	}
out:
	mh_buf_free(&nb);
	mh_buf_free(&db);
	return ok;
}

/* Nom d'hôte bien formé, en minuscules. Un nom dont la dernière partie est un nombre (décimal ou
 * « 0x… ») est refusé : un navigateur le lit comme une adresse IPv4 (« 134744072 » = 8.8.8.8), et
 * les vraies adresses IPv4 sont reconnues avant. */
static bool nom_hote_forme(const char *s, size_t n)
{
	size_t debut = 0;
	if (n == 0 || n > 253)
		return false;
	for (size_t i = 0; i <= n; i++) {
		if (i == n || s[i] == '.') {
			if (i == debut || i - debut > 63 || s[debut] == '-' || s[i - 1] == '-')
				return false;
			if (i < n)
				debut = i + 1;
			continue;
		}
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-' || s[i] == '_'))
			return false;
	}
	const char *fin = s + debut;
	size_t l = n - debut;
	bool hexa = l >= 2 && fin[0] == '0' && fin[1] == 'x';
	for (size_t i = hexa ? 2 : 0; i < l; i++)
		if (!((fin[i] >= '0' && fin[i] <= '9') || (hexa && fin[i] >= 'a' && fin[i] <= 'f')))
			return true;
	return false;
}

bool mh_host_autorite(mh_slice host, mh_buf *nom, mh_buf *out)
{
	mh_slice h = trim(host);
	mh_buf_reset(nom);
	mh_buf_reset(out);
	bool v6 = h.n && h.p[0] == '[';
	/* fin du nom : après le crochet fermant, sinon au premier « : » */
	const char *f = h.n ? memchr(h.p, v6 ? ']' : ':', h.n) : nullptr;
	if (v6 && !f)
		return false;
	size_t n = f ? (size_t)(f - h.p) + (v6 ? 1 : 0) : h.n;
	mh_slice port = {h.p + n, h.n - n};
	unsigned p = 0;
	if (port.n) {
		if (port.p[0] != ':' || port.n < 2 || port.n > 6)
			return false;
		for (size_t i = 1; i < port.n; i++) {
			if (port.p[i] < '0' || port.p[i] > '9')
				return false;
			p = p * 10 + (unsigned)(port.p[i] - '0');
		}
		if (p == 0 || p > 65535)
			return false;
	}
	mh_host_name((mh_slice){h.p, n}, nom);
	if (mh_buf_failed(nom) || nom->len == 0)
		goto refus;
	unsigned char ip[16];
	size_t iplen;
	bool est_ip = mh_ip_parse(nom->data, nom->len, ip, &iplen);
	if (v6 ? !est_ip || !memchr(nom->data, ':', nom->len) : !est_ip && !nom_hote_forme(nom->data, nom->len))
		goto refus;
	mh_buf_putf(out, v6 ? "[%s]" : "%s", nom->data);
	if (p)
		mh_buf_putf(out, ":%u", p);
	if (!mh_buf_failed(out))
		return true;
refus:
	mh_buf_reset(nom);
	mh_buf_reset(out);
	return false;
}

/* ------------------------------------------------------------------ Origin */

bool mh_is_write(const mh_http_head *h)
{
	if (!(h->method == MH_M_GET || h->method == MH_M_HEAD || h->method == MH_M_OPTIONS))
		return true;
	const mh_slice *u = header_str(h, "upgrade");
	return u && mh_slice_ieq(*u, "websocket");
}

/* origin_authority : « schéma://autorité/… » → autorité en minuscules sans port par défaut. */
static bool origin_authority(mh_slice o, mh_buf *out)
{
	o = trim(o);
	const char *sep = nullptr;
	for (size_t i = 0; i + 3 <= o.n; i++)
		if (memcmp(o.p + i, "://", 3) == 0) {
			sep = o.p + i;
			break;
		}
	if (!sep)
		return false;
	mh_slice scheme = {o.p, (size_t)(sep - o.p)};
	mh_slice rest = {sep + 3, o.n - scheme.n - 3};
	const char *slash = memchr(rest.p, '/', rest.n);
	mh_slice auth = {rest.p, slash ? (size_t)(slash - rest.p) : rest.n};
	const char *def;
	if (mh_slice_ieq(scheme, "http"))
		def = ":80";
	else if (mh_slice_ieq(scheme, "https"))
		def = ":443";
	else
		return false;
	mh_buf_reset(out);
	for (size_t i = 0; i < auth.n; i++)
		mh_buf_putc(out, (char)lower((unsigned char)auth.p[i]));
	size_t dn = strlen(def);
	if (out->len >= dn && memcmp(out->data + out->len - dn, def, dn) == 0) {
		out->len -= dn;
		out->data[out->len] = '\0';
	}
	return true;
}

static void host_authority(mh_slice h, mh_buf *out)
{
	h = trim(h);
	mh_buf_reset(out);
	for (size_t i = 0; i < h.n; i++)
		mh_buf_putc(out, (char)lower((unsigned char)h.p[i]));
	static const char *defs[] = {":80", ":443"};
	for (size_t k = 0; k < 2; k++) {
		size_t dn = strlen(defs[k]);
		if (out->len >= dn && memcmp(out->data + out->len - dn, defs[k], dn) == 0) {
			out->len -= dn;
			out->data[out->len] = '\0';
			return;
		}
	}
}

const char *mh_origin_allowed(const mh_http_head *h, const mh_strlist *allowed)
{
	const mh_slice *o = header_str(h, "origin");
	if (o) {
		mh_slice ot = trim(*o);
		for (size_t i = 0; i < allowed->n; i++) {
			mh_slice a = {allowed->v[i], strlen(allowed->v[i])};
			while (a.n && a.p[a.n - 1] == '/')
				a.n--;
			if (ieq(a, ot))
				return nullptr;
		}
		const mh_slice *host = header_str(h, "host");
		bool same = false;
		if (host) {
			mh_buf a, b;
			mh_buf_init(&a, 4096);
			mh_buf_init(&b, 4096);
			if (origin_authority(*o, &a)) {
				host_authority(*host, &b);
				same = !mh_buf_failed(&a) && !mh_buf_failed(&b) && a.len == b.len && (a.len == 0 || memcmp(a.data, b.data, a.len) == 0);
			}
			mh_buf_free(&a);
			mh_buf_free(&b);
		}
		return same ? nullptr : "origin_refused";
	}
	const mh_slice *s = header_str(h, "sec-fetch-site");
	if (s && !mh_slice_eq(*s, "same-origin") && !mh_slice_eq(*s, "none"))
		return "origin_refused";
	return nullptr;
}

/* ------------------------------------------------------------------ portée d'un compte IA */

/* Seules lectures permises à un compte IA. Écart voulu avec agent::check_scope du Rust, qui
 * n'interdisait que quelques chemins : une route nouvelle est ici refusée d'office. En ajouter une
 * demande de vérifier ce qu'elle rend et de la déclarer dans tools/essai_portee_ia.py, qui parcourt
 * toutes les routes GET du hub. « {} » : un segment quelconque, non vide. */
static const char *const LECTURES_IA[] = {
	/* outils de rtkc-mcp (mcp_tools.h) */
	"/api/v1/agent/brief", "/api/v1/agent/proposals", "/api/v1/alerts", "/api/v1/bases", "/api/v1/bases/{}",
	"/api/v1/bases/{}/hybrid", "/api/v1/bases/{}/network", "/api/v1/bases/{}/qc", "/api/v1/bases/{}/rtk",
	"/api/v1/bases/{}/sky", "/api/v1/rovers/stats", "/api/v1/search", "/api/v1/ssr", "/api/v1/stats/rtcm",
	"/api/v1/streams/{}/health", "/manuel",
	/* vue d'ensemble, caster et moteur (manuel, « Comptes IA ») ; budget de l'assistant */
	"/api/v1/ai/budget", "/api/v1/caster/status", "/api/v1/monitoring", "/api/v1/network", "/api/v1/overview",
	"/api/v1/ppp", "/api/v1/ppp/bases/{}", "/api/v1/ppp/bases/{}/history"};

static bool chemin_suit(const char *motif, const char *p, size_t n)
{
	size_t i = 0;
	while (*motif) {
		if (motif[0] == '{' && motif[1] == '}') {
			size_t debut = i;
			while (i < n && p[i] != '/')
				i++;
			if (i == debut)
				return false;
			motif += 2;
		} else if (i < n && p[i] == *motif) {
			i++;
			motif++;
		} else {
			return false;
		}
	}
	return i == n;
}

/* Le chemin jugé est celui que le routeur sert (mh_http_request_path), comme le Rust juge celui
 * d'OriginalUri : avec la cible brute, une cible en forme absolue échappait à la règle alors que le
 * routeur servait la route (audit de décembre 2026, H-04). */
bool mh_agent_in_scope(const mh_http_head *h)
{
	mh_slice path = mh_http_request_path(h);
	const char *p = path.p;
	size_t n = path.n;
	while (n && p[n - 1] == '/')
		n--;
	mh_method m = h->method;
	static const char prop[] = "/api/v1/agent/proposals";
	if (n == sizeof prop - 1 && !memcmp(p, prop, n) && m == MH_M_POST)
		return true;
	if (m != MH_M_GET && m != MH_M_HEAD)
		return false;
	for (size_t i = 0; i < sizeof LECTURES_IA / sizeof LECTURES_IA[0]; i++)
		if (chemin_suit(LECTURES_IA[i], p, n))
			return true;
	return false;
}

/* ------------------------------------------------------------------ adresse du client */

void mh_client_ip(const unsigned char *peer_in, size_t peer_len, const mh_http_head *h,
		  const mh_netlist *trusted, unsigned char out[16], size_t *out_len)
{
	unsigned char peer[16];
	memcpy(peer, peer_in, peer_len);
	mh_ip_canonical(peer, &peer_len);
	memcpy(out, peer, peer_len);
	*out_len = peer_len;
	if (!mh_netlist_contains(trusted, peer, peer_len))
		return;
	/* Chaîne de tous les X-Forwarded-For lisibles ; une seule adresse illisible l'annule. */
	unsigned char chain[64][16];
	size_t lens[64], n = 0;
	for (size_t k = 0; k < h->nheaders; k++) {
		if (!mh_slice_ieq(h->headers[k].name, "x-forwarded-for") ||
		    !visible_ascii(h->headers[k].value))
			continue;
		mh_slice v = h->headers[k].value;
		size_t i = 0;
		while (i <= v.n) {
			size_t j = i;
			while (j < v.n && v.p[j] != ',')
				j++;
			mh_slice it = trim((mh_slice){v.p + i, j - i});
			if (n >= 64 || !mh_ip_parse(it.p, it.n, chain[n], &lens[n]))
				return; /* illisible (ou chaîne trop longue) : adresse de la connexion */
			mh_ip_canonical(chain[n], &lens[n]);
			n++;
			i = j + 1;
		}
	}
	for (size_t i = n; i > 0; i--) {
		if (!mh_netlist_contains(trusted, chain[i - 1], lens[i - 1])) {
			memcpy(out, chain[i - 1], lens[i - 1]);
			*out_len = lens[i - 1];
			return;
		}
	}
}

void mh_strlist_free(mh_strlist *l)
{
	for (size_t i = 0; i < l->n; i++)
		free(l->v[i]);
	free(l->v);
	l->v = nullptr;
	l->n = 0;
}

int mh_strlist_push(mh_strlist *l, const char *s, size_t n)
{
	char **v = realloc(l->v, (l->n + 1) * sizeof *v);
	if (!v)
		return -1;
	l->v = v;
	char *c = malloc(n + 1);
	if (!c)
		return -1;
	memcpy(c, s, n);
	c[n] = '\0';
	l->v[l->n++] = c;
	return 0;
}
