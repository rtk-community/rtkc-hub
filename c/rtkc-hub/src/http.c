/*
 * Lecture stricte d'une requête HTTP/1.x. Règles reprises de httparse/hyper (serveur d'axum) :
 * fin de ligne CRLF ou LF seul, nom d'en-tête en caractères « token », pas de blanc avant « : »,
 * pas de ligne repliée, 100 en-têtes au plus, Content-Length en chiffres seuls (en-tête répété
 * permis si la valeur est la même ; liste « 5, 5 » refusée), Transfer-Encoding dont le dernier
 * codage est « chunked ».
 * Content-Length et Transfer-Encoding ensemble : le corps est lu en morceaux et la connexion
 * fermée après la réponse, comme hyper (pas de contrebande de requête possible).
 */
#include "http.h"

#include <string.h>
#include <strings.h>

#include "mh_common.h"

static bool is_tchar(unsigned char c)
{
	if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
		return true;
	return c != 0 && strchr("!#$%&'*+-.^_`|~", c) != nullptr;
}

static bool is_vchar_or_ws(unsigned char c)
{
	/* httparse : HTAB, espace, caractères visibles et octets ≥ 0x80 (obs-text). */
	return c == '\t' || (c >= 0x20 && c != 0x7f);
}

static unsigned char lower(unsigned char c)
{
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
}

bool mh_slice_ieq(mh_slice s, const char *lit)
{
	size_t n = strlen(lit);
	if (s.n != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (lower((unsigned char)s.p[i]) != lower((unsigned char)lit[i]))
			return false;
	return true;
}

bool mh_slice_eq(mh_slice s, const char *lit)
{
	size_t n = strlen(lit);
	return s.n == n && (n == 0 || memcmp(s.p, lit, n) == 0);
}

/* Fin de la ligne commençant à `i` : rend l'indice du premier octet de la ligne suivante, ou 0
 * si la ligne n'est pas complète ; *end = indice du CR ou LF qui la termine. */
static size_t line_end(const char *b, size_t len, size_t i, size_t *end)
{
	const char *lf = memchr(b + i, '\n', len - i);
	if (!lf)
		return 0;
	size_t e = (size_t)(lf - b);
	*end = (e > i && b[e - 1] == '\r') ? e - 1 : e;
	return e + 1;
}

static mh_method method_of(mh_slice m)
{
	static const struct {
		const char *s;
		mh_method m;
	} t[] = {{"GET", MH_M_GET},       {"HEAD", MH_M_HEAD},     {"POST", MH_M_POST},
		 {"PUT", MH_M_PUT},       {"PATCH", MH_M_PATCH},   {"DELETE", MH_M_DELETE},
		 {"OPTIONS", MH_M_OPTIONS}};
	for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
		if (mh_slice_eq(m, t[i].s))
			return t[i].m;
	return MH_M_OTHER;
}

static mh_slice trim_ows(const char *p, size_t n)
{
	while (n && (p[0] == ' ' || p[0] == '\t')) {
		p++;
		n--;
	}
	while (n && (p[n - 1] == ' ' || p[n - 1] == '\t'))
		n--;
	mh_slice s = {p, n};
	return s;
}

/* Liste séparée par des virgules : vrai si un des éléments vaut `tok` (casse ignorée). */
static bool list_has(mh_slice v, const char *tok)
{
	size_t i = 0;
	while (i <= v.n) {
		size_t j = i;
		while (j < v.n && v.p[j] != ',')
			j++;
		if (mh_slice_ieq(trim_ows(v.p + i, j - i), tok))
			return true;
		i = j + 1;
	}
	return false;
}

/* Dernier élément d'une liste séparée par des virgules. */
static mh_slice list_last(mh_slice v)
{
	size_t i = v.n;
	while (i > 0 && v.p[i - 1] != ',')
		i--;
	return trim_ows(v.p + i, v.n - i);
}

static int parse_u64(mh_slice s, uint64_t *out)
{
	if (s.n == 0)
		return -1;
	uint64_t v = 0;
	for (size_t i = 0; i < s.n; i++) {
		unsigned char c = (unsigned char)s.p[i];
		/* longueur lue dans la requête : arithmétique vérifiée (compat.h) */
		if (c < '0' || c > '9' || ckd_mul(&v, v, (uint64_t)10) ||
		    ckd_add(&v, v, (uint64_t)(c - '0')))
			return -1;
	}
	*out = v;
	return 0;
}

/* Faut-il analyser la tête maintenant ? `d[0..n)` est ce qui est reçu, `*vu` ce qui a déjà été
 * examiné sans rien donner, `*blanc` les lignes vides de début déjà passées.
 *
 * mh_http_parse_head ne rend un verdict (requête complète ou erreur) qu'à la fin d'une ligne : tant
 * qu'aucun saut de ligne nouveau n'est arrivé, il répondrait « incomplet » comme la fois d'avant.
 * Le serveur ne l'appelle donc qu'à chaque ligne finie (100 en-têtes au plus), et les lignes vides
 * de début, sans limite de nombre, sont passées ici une seule fois. Avant, chaque petit bout
 * faisait relire toute la tête : coût quadratique sur le seul fil réseau. Les réponses ne changent
 * pas. */
bool mh_http_head_a_analyser(const char *d, size_t n, size_t *vu, size_t *blanc)
{
	size_t j = *blanc;
	while (j < n) {
		if (d[j] == '\n')
			j++;
		else if (d[j] == '\r' && j + 1 < n && d[j + 1] == '\n')
			j += 2;
		else if (d[j] == '\r' && j + 1 < n)
			return true; /* « CR » seul avant la requête : 400, tout de suite */
		else
			break;
	}
	*blanc = j;
	bool ligne = j < n && *vu < n && memchr(d + *vu, '\n', n - *vu) != nullptr;
	*vu = n;
	return ligne;
}

long mh_http_parse_head(const char *b, size_t len, mh_http_head *h)
{
	memset(h, 0, sizeof *h);
	size_t scan = len < MH_HTTP_MAX_HEAD ? len : MH_HTTP_MAX_HEAD;
	size_t i = 0, end = 0, next;

	/* Lignes vides avant la requête : tolérées (RFC 9112, 2.2), comme httparse. */
	for (;;) {
		if (i >= scan)
			return len >= MH_HTTP_MAX_HEAD ? -431 : 0;
		if (b[i] == '\n') {
			i++;
			continue;
		}
		if (b[i] == '\r') {
			if (i + 1 >= scan)
				return len >= MH_HTTP_MAX_HEAD ? -431 : 0;
			if (b[i + 1] != '\n')
				return -400;
			i += 2;
			continue;
		}
		break;
	}

	next = line_end(b, scan, i, &end);
	if (!next)
		return len >= MH_HTTP_MAX_HEAD ? -431 : 0;
	/* Ligne de requête : MÉTHODE SP CIBLE SP HTTP/1.x */
	size_t p = i;
	while (p < end && is_tchar((unsigned char)b[p]))
		p++;
	if (p == i || p >= end || b[p] != ' ')
		return -400;
	h->method_str.p = b + i;
	h->method_str.n = p - i;
	h->method = method_of(h->method_str);
	size_t t0 = ++p;
	while (p < end && (unsigned char)b[p] > 0x20 && (unsigned char)b[p] < 0x7f)
		p++;
	if (p == t0 || p >= end || b[p] != ' ')
		return -400;
	h->target.p = b + t0;
	h->target.n = p - t0;
	p++;
	/* Version : HTTP/1.0 ou HTTP/1.1 ; toute autre est refusée par 400, comme httparse. */
	if (end - p != 8 || memcmp(b + p, "HTTP/1.", 7) != 0)
		return -400;
	if (b[p + 7] == '0')
		h->minor = 0;
	else if (b[p + 7] == '1')
		h->minor = 1;
	else
		return -400;
	/* Cible : forme « origine » (/chemin?requête), forme absolue (http://hôte/chemin, acceptée
	 * par hyper ; le routeur n'en garde que le chemin) ; « * » seulement pour OPTIONS. */
	if (h->target.p[0] != '/') {
		bool abs = (h->target.n > 7 && !strncasecmp(h->target.p, "http://", 7)) ||
			   (h->target.n > 8 && !strncasecmp(h->target.p, "https://", 8));
		if (!abs && !(h->target.n == 1 && h->target.p[0] == '*' && h->method == MH_M_OPTIONS))
			return -400;
	}
	const char *q = memchr(h->target.p, '?', h->target.n);
	h->path.p = h->target.p;
	h->path.n = q ? (size_t)(q - h->target.p) : h->target.n;
	if (q) {
		h->query.p = q + 1;
		h->query.n = h->target.n - h->path.n - 1;
	}
	/* Fragment interdit dans une requête. */
	if (memchr(h->target.p, '#', h->target.n))
		return -400;

	/* En-têtes */
	i = next;
	for (;;) {
		next = line_end(b, scan, i, &end);
		if (!next)
			return len >= MH_HTTP_MAX_HEAD ? -431 : 0;
		if (end == i) {
			i = next;
			break;
		}
		if (b[i] == ' ' || b[i] == '\t')
			return -400; /* ligne repliée (obs-fold) */
		if (h->nheaders >= MH_HTTP_MAX_HEADERS)
			return -431;
		size_t c = i;
		while (c < end && is_tchar((unsigned char)b[c]))
			c++;
		if (c == i || c >= end || b[c] != ':')
			return -400;
		for (size_t k = c + 1; k < end; k++)
			if (!is_vchar_or_ws((unsigned char)b[k]))
				return -400;
		mh_http_header *hd = &h->headers[h->nheaders++];
		hd->name.p = b + i;
		hd->name.n = c - i;
		hd->value = trim_ows(b + c + 1, end - c - 1);
		i = next;
	}
	h->head_len = i;

	/* Corps : Content-Length ou chunked. */
	bool has_te = false;
	for (size_t k = 0; k < h->nheaders; k++) {
		mh_http_header *hd = &h->headers[k];
		if (mh_slice_ieq(hd->name, "content-length")) {
			/* Chiffres seuls, comme hyper (from_digits) : une liste « 5, 5 » est refusée. Deux
			 * en-têtes sont permis s'ils portent la même valeur. */
			uint64_t n;
			if (parse_u64(hd->value, &n) != 0)
				return -400;
			if (h->has_length && n != h->content_length)
				return -400;
			h->has_length = true;
			h->content_length = n;
		} else if (mh_slice_ieq(hd->name, "transfer-encoding")) {
			has_te = true;
			h->chunked = mh_slice_ieq(list_last(hd->value), "chunked");
		}
	}
	if (has_te) {
		if (h->minor == 0)
			return -400;
		if (!h->chunked)
			return -400;
		/* Avec Content-Length : celui-ci est ignoré et la connexion fermée après la réponse
		 * (RFC 9112, 6.3 ; comme hyper). C'est à l'appelant de fermer (has_length reste vrai). */
	}

	/* Connexion persistante. */
	h->keep_alive = h->minor == 1;
	for (size_t k = 0; k < h->nheaders; k++) {
		mh_http_header *hd = &h->headers[k];
		if (mh_slice_ieq(hd->name, "connection")) {
			if (list_has(hd->value, "close"))
				h->keep_alive = false;
			else if (list_has(hd->value, "keep-alive"))
				h->keep_alive = true;
		} else if (mh_slice_ieq(hd->name, "expect")) {
			if (h->minor == 1 && mh_slice_ieq(hd->value, "100-continue"))
				h->expect_continue = true;
		} else if (mh_slice_ieq(hd->name, "upgrade")) {
			if (mh_slice_ieq(hd->value, "websocket"))
				h->upgrade_websocket = true;
		}
	}
	return (long)h->head_len;
}

mh_slice mh_http_request_path(const mh_http_head *h)
{
	mh_slice p = h->path;
	for (int k = 0; k < 2; k++) {
		const char *sch = k ? "https://" : "http://";
		size_t n = strlen(sch);
		if (p.n >= n && !strncasecmp(p.p, sch, n)) {
			const char *slash = memchr(p.p + n, '/', p.n - n);
			if (!slash) {
				mh_slice root = {"/", 1};
				return root;
			}
			p.n -= (size_t)(slash - p.p);
			p.p = slash;
			return p;
		}
	}
	return p;
}

const mh_slice *mh_http_get(const mh_http_head *h, const char *name)
{
	for (size_t k = 0; k < h->nheaders; k++)
		if (mh_slice_ieq(h->headers[k].name, name))
			return &h->headers[k].value;
	return nullptr;
}

size_t mh_http_count(const mh_http_head *h, const char *name)
{
	size_t n = 0;
	for (size_t k = 0; k < h->nheaders; k++)
		if (mh_slice_ieq(h->headers[k].name, name))
			n++;
	return n;
}

static int hexval(unsigned char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = lower(c);
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

void mh_chunked_init(mh_chunked *st)
{
	memset(st, 0, sizeof *st);
}

int mh_http_chunked_feed(mh_chunked *st, const char *b, size_t len, size_t max_body, mh_buf *out,
			 size_t *consumed)
{
	size_t i = 0, end;
	int ret = 0;
	for (;;) {
		if (st->phase == 0) {
			/* Ligne de taille : « hexadécimal[ blancs][;extensions] » */
			size_t next = line_end(b, len, i, &end);
			if (!next) {
				/* Incomplète : au plus MH_CHUNKED_LINE_MAX octets et un retour chariot. */
				ret = (len - i > MH_CHUNKED_LINE_MAX + 1) ? -400 : 0;
				break;
			}
			/* CRLF exigé, comme hyper : une fin de ligne « LF seul » est refusée dans le
			 * découpage en morceaux (elle n'est tolérée que dans la tête de la requête).
			 * Ligne de MH_CHUNKED_LINE_MAX octets au plus, qu'elle arrive d'un bloc ou non :
			 * le verdict ne dépend pas du découpage des lectures. */
			if (end + 2 != next || end - i > MH_CHUNKED_LINE_MAX) {
				ret = -400;
				break;
			}
			size_t p = i;
			uint64_t sz = 0;
			while (p < end && hexval((unsigned char)b[p]) >= 0) {
				if (ckd_mul(&sz, sz, (uint64_t)16) ||
				    ckd_add(&sz, sz, (uint64_t)hexval((unsigned char)b[p]))) {
					ret = -400;
					goto fin;
				}
				p++;
			}
			if (p == i) {
				ret = -400;
				break;
			}
			/* Extensions de morceau (« ;nom=valeur ») ignorées, blancs tolérés avant. */
			while (p < end && (b[p] == ' ' || b[p] == '\t'))
				p++;
			if (p < end && b[p] != ';') {
				ret = -400;
				break;
			}
			for (size_t k = p; k < end; k++)
				if (!is_vchar_or_ws((unsigned char)b[k])) {
					ret = -400;
					goto fin;
				}
			size_t after;
			if (sz > max_body || ckd_add(&after, st->total, (size_t)sz) || after > max_body) {
				ret = -413;
				break;
			}
			i = next;
			st->left = sz;
			st->phase = sz == 0 ? 3 : 1;
		} else if (st->phase == 1) {
			/* Données : prises dès qu'elles arrivent, sans attendre la fin du morceau. */
			size_t n = len - i;
			if ((uint64_t)n > st->left)
				n = (size_t)st->left;
			if (n == 0)
				break;
			mh_buf_put(out, b + i, n);
			if (mh_buf_failed(out)) {
				ret = -413;
				break;
			}
			st->total += n;
			st->left -= n;
			i += n;
			if (st->left == 0)
				st->phase = 2;
		} else if (st->phase == 2) {
			/* Fin du morceau : CRLF exigé, comme hyper. */
			if (len - i < 1)
				break;
			if (b[i] != '\r') {
				ret = -400;
				break;
			}
			if (len - i < 2)
				break;
			if (b[i + 1] != '\n') {
				ret = -400;
				break;
			}
			i += 2;
			st->phase = 0;
		} else {
			/* Remorques jusqu'à la ligne vide, 16 Kio au plus en tout. */
			size_t next = line_end(b, len, i, &end);
			if (!next) {
				ret = (len - i > MH_CHUNKED_TRAILER_MAX - st->trailers) ? -400 : 0;
				break;
			}
			/* CRLF exigé, aucun retour chariot isolé dans la ligne (comme hyper). */
			if (next - i > MH_CHUNKED_TRAILER_MAX - st->trailers || end + 2 != next ||
			    memchr(b + i, '\r', end - i)) {
				ret = -400;
				break;
			}
			st->trailers += next - i;
			bool vide = end == i;
			i = next;
			if (vide) {
				ret = 1;
				break;
			}
		}
	}
fin:
	st->wire += i;
	*consumed = i;
	return ret;
}

int mh_http_chunked(const char *b, size_t len, size_t max_body, mh_buf *out, size_t *consumed)
{
	mh_chunked st;
	mh_chunked_init(&st);
	size_t start_len = out->len, used = 0;
	int ret = mh_http_chunked_feed(&st, b, len, max_body, out, &used);
	if (ret == 1) {
		*consumed = used;
		return 1;
	}
	/* Incomplet ou erreur : rien d'ajouté. */
	out->len = start_len;
	if (out->data)
		out->data[out->len] = '\0';
	return ret;
}

bool mh_utf8_valid(const char *s, size_t n)
{
	const unsigned char *u = (const unsigned char *)s;
	size_t i = 0;
	while (i < n) {
		unsigned char c = u[i];
		if (c < 0x80) {
			i++;
			continue;
		}
		size_t k;
		uint32_t cp;
		if (c >= 0xc2 && c <= 0xdf) {
			k = 1;
			cp = c & 0x1f;
		} else if (c >= 0xe0 && c <= 0xef) {
			k = 2;
			cp = c & 0x0f;
		} else if (c >= 0xf0 && c <= 0xf4) {
			k = 3;
			cp = c & 0x07;
		} else
			return false;
		if (n - i <= k)
			return false;
		for (size_t j = 1; j <= k; j++) {
			if ((u[i + j] & 0xc0) != 0x80)
				return false;
			cp = (cp << 6) | (u[i + j] & 0x3f);
		}
		if ((k == 2 && cp < 0x800) || (k == 3 && (cp < 0x10000 || cp > 0x10ffff)) ||
		    (cp >= 0xd800 && cp <= 0xdfff))
			return false;
		i += k + 1;
	}
	return true;
}

int mh_pct_decode(mh_slice s, mh_buf *out, bool plus_is_space)
{
	for (size_t i = 0; i < s.n; i++) {
		char c = s.p[i];
		if (c == '%' && i + 2 < s.n && hexval((unsigned char)s.p[i + 1]) >= 0 &&
		    hexval((unsigned char)s.p[i + 2]) >= 0) {
			c = (char)(hexval((unsigned char)s.p[i + 1]) * 16 +
				   hexval((unsigned char)s.p[i + 2]));
			i += 2;
		} else if (c == '+' && plus_is_space) {
			c = ' ';
		}
		mh_buf_putc(out, c);
	}
	if (mh_buf_failed(out))
		return -1;
	return mh_utf8_valid(out->data ? out->data : "", out->len) ? 0 : -1;
}
