/*
 * Courriel (alerts::send_mail du hub Rust) : construction du message identique octet pour octet
 * à la crate lettre 0.11.26 (Cargo.lock), avec email-encoding 0.4.4, quoted_printable 0.5.2 et
 * httpdate 1.0.3, puis envoi SMTP par libevent comme AsyncSmtpTransport::from_url : smtp:// en
 * clair, ?tls=opportunistic ou ?tls=required (STARTTLS), smtps:// (TLS d'emblée), identifiants
 * de l'URL (AUTH PLAIN, sinon LOGIN).
 *
 * Message::builder().from(SMTP_FROM).to(adresse).subject(sujet).body(texte) donne :
 *   From, To, Subject, Content-Transfer-Encoding (posé par body()), MIME-Version (posé par body()
 *   depuis lettre 0.11.25, après les en-têtes déjà posés), Date (ajoutée par build())
 * dans cet ordre, chaque valeur codée et pliée comme lettre (EmailWriter : lignes de 76,
 * mots codés RFC 2047 « =?utf-8?b?…?= », chaînes entre guillemets), puis une ligne vide et le
 * corps (7bit, quoted-printable ou base64 selon email-encoding, fins de ligne CRLF).
 *
 * Adresses (C plus strict, docs/hub-c/suivi.md) : lettre lit la grammaire RFC 2822 complète
 * (nom entre guillemets, formes obsolètes, blancs autour des parties) et les domaines Unicode
 * (IDNA). Le C n'accepte que « local@domaine » ou « Nom affiché <local@domaine> » : partie locale
 * dot-atom ASCII, domaine ASCII (règles d'email_address), nom en mots atext ou UTF-8 séparés de
 * blancs. Hors de ce sous-ensemble : pas d'envoi (journalisé) là où le Rust enverrait.
 *
 * Fonctions ew_*, rfc2047 et quoted_string adaptées d'email-encoding : Copyright (c) 2021-2026 Paolo
 * Barbolini. Message d'après lettre : Copyright (c) 2014-2024 Alexis Mousset, Copyright (c) 2019-2025
 * Paolo Barbolini, Copyright (c) 2018 K. Pris sous licence MIT : texte complet dans THIRD_PARTY.md.
 * Fonctions qp_* adaptées de quoted_printable (0BSD) : Copyright (C) 2019 by Kartikaya Gupta.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/event.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <netinet/in.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "b64.h"
#include "http.h"
#include "log.h"
#include "mail.h"
#include "text.h"

#include "mh_common.h"

#define MAX_LINE_LEN 76
#define MAX_HEADER_LINE 998 /* RFC 5322 § 2.1.1, CRLF non compris */

/* ------------------------------------------------------------------ outils UTF-8 */

/* Longueur de la séquence UTF-8 qui commence en s[0] (texte supposé valide). */
static size_t u8len(unsigned char c)
{
	return c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
}

static bool is_char_boundary(const char *s, size_t n, size_t i)
{
	return i == 0 || i >= n || ((unsigned char)s[i] & 0xc0) != 0x80;
}

/* base64 standard avec « = » ajouté à `out`. */
static void b64put(const unsigned char *src, size_t n, mh_buf *out)
{
	size_t need = mh_b64_encoded_len(n); /* sans « = » (b64.c) */
	if (mh_buf_reserve(out, need + 4) != 0)
		return;
	size_t w = mh_b64_encode(MH_B64_STD, src, n, out->data + out->len);
	out->len += w;
	while (w % 4) {
		out->data[out->len++] = '=';
		w++;
	}
	out->data[out->len] = 0;
}

/* ------------------------------------------------------------------ EmailWriter */

/* EmailWriter (email-encoding 0.4.4). `lws` : line_is_white_space, la ligne en cours ne tient
 * encore que des blancs ; on ne va pas à la ligne après elle (une ligne de blancs seuls). */
typedef struct {
	mh_buf *out;
	size_t line_len, spaces;
	bool can_nl, lws;
} ew;

/* EmailWriter::new : une ligne non vide tient autre chose que des blancs (le nom de l'en-tête).
 * can_go_to_new_line_now vaut toujours faux ici (HeaderValueEncoder de lettre) : la règle de
 * email-encoding 0.4.4 (jamais de nouvelle ligne sur une ligne encore vide) ne change rien. */
static ew ew_new(mh_buf *out, size_t line_len)
{
	return (ew){out, line_len, 0, false, line_len == 0};
}

/* is_white_space (0.4.3, inchangé en 0.4.4) : rien que des espaces et des tabulations. */
static bool ew_is_ws(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (s[i] != ' ' && s[i] != '\t')
			return false;
	return true;
}

/* EmailWriter::wrote (0.4.3, inchangé en 0.4.4) */
static void ew_wrote(ew *w, bool white_space)
{
	if (!white_space)
		w->lws = false;
	if (!w->lws)
		w->can_nl = true;
}

static void ew_write_spaces(ew *w)
{
	while (w->spaces > 0) {
		mh_buf_putc(w->out, ' ');
		w->line_len++;
		w->spaces--;
	}
}

static void ew_new_line(ew *w)
{
	mh_buf_puts(w->out, "\r\n");
	w->line_len = 0;
	w->can_nl = false;
	w->lws = true;
}

static void ew_write_str(ew *w, const char *s, size_t n)
{
	ew_write_spaces(w);
	size_t k = n;
	while (k > 0 && s[k - 1] == ' ')
		k--;
	w->spaces += n - k;
	if (k > 0) {
		mh_buf_put(w->out, s, k);
		w->line_len += k;
		ew_wrote(w, ew_is_ws(s, k));
	}
}

static void ew_write_char(ew *w, const char *c, size_t clen)
{
	if (clen == 1 && c[0] == ' ') {
		w->spaces++;
	} else {
		ew_write_spaces(w);
		ew_wrote(w, clen == 1 && c[0] == '\t');
		mh_buf_put(w->out, c, clen);
		w->line_len += clen;
	}
}

/* FoldingEmailWriter::write_str (0.4.3, inchangé en 0.4.4) : pas de nouvelle ligne devant un morceau fait de
 * blancs seuls (elle pourrait finir sans rien d'autre). */
static void ew_fold_str(ew *w, const char *s, size_t n)
{
	while (n > 0) {
		if (s[0] == ' ') {
			w->spaces++;
			s++;
			n--;
			continue;
		}
		const char *sp = memchr(s, ' ', n);
		size_t start = sp ? (size_t)(sp - s) : n;
		if (w->can_nl && w->spaces >= 1 && w->line_len + w->spaces + start > MAX_LINE_LEN &&
		    !ew_is_ws(s, start))
			ew_new_line(w);
		ew_write_str(w, s, start);
		s += start;
		n -= start;
	}
}

static void ew_fold_char(ew *w, const char *c, size_t clen)
{
	if (clen == 1 && c[0] == ' ')
		w->spaces++;
	else
		ew_fold_str(w, c, clen);
}

/* ------------------------------------------------------------------ email-encoding */

static void rfc2047(const char *s, size_t n, ew *w)
{
	bool wrote = false;
	while (n > 0) {
		size_t used = 10 + 2 + w->line_len + 2;
		size_t remaining = used >= MAX_LINE_LEN ? 0 : MAX_LINE_LEN - used;
		size_t max = remaining / 4 * 3;
		if (max > n)
			max = n;
		while (!is_char_boundary(s, n, max))
			max--;
		size_t word = max;
		if (word == 0) {
			if (wrote || w->spaces >= 1) {
				ew_new_line(w);
				if (w->spaces < 1)
					w->spaces++;
				continue;
			}
			word = u8len((unsigned char)s[0]);
		}
		ew_write_str(w, "=?utf-8?b?", 10);
		mh_buf b;
		mh_buf_init(&b, 0);
		b64put((const unsigned char *)s, word, &b);
		if (mh_buf_failed(&b))
			w->out->failed = true;
		else
			ew_write_str(w, b.data ? b.data : "", b.len);
		mh_buf_free(&b);
		ew_write_str(w, "?=", 2);
		s += word;
		n -= word;
		wrote = true;
	}
}

static bool alnum(unsigned char c)
{
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static void quoted_string(const char *v, size_t n, ew *w)
{
	enum { PLAIN, QUOTED, ESCAPED, RFC2047 } st = PLAIN;
	size_t i = 0;
	for (; i < n; i++) {
		unsigned char b = (unsigned char)v[i];
		if (!alnum(b) && b != '-' && b != '_' && b != '.') {
			st = QUOTED;
			break;
		}
	}
	for (; i < n; i++) {
		unsigned char b = (unsigned char)v[i];
		if (!alnum(b) && b != ' ' && b != '-' && b != '_' && b != '.') {
			st = ESCAPED;
			break;
		}
	}
	for (; i < n; i++) {
		unsigned char b = (unsigned char)v[i];
		if (!alnum(b) && b != '\\' && b != '"' && b != ' ' && b != '-' && b != '_' && b != '.') {
			st = RFC2047;
			break;
		}
	}
	switch (st) {
	case PLAIN:
		ew_write_str(w, v, n);
		break;
	case QUOTED:
		ew_write_char(w, "\"", 1);
		ew_fold_str(w, v, n);
		ew_write_char(w, "\"", 1);
		break;
	case ESCAPED:
		ew_write_char(w, "\"", 1);
		for (size_t k = 0; k < n; k++) {
			if (v[k] == '\\')
				ew_fold_str(w, "\\\\", 2);
			else if (v[k] == '"')
				ew_fold_str(w, "\\\"", 2);
			else
				ew_fold_char(w, v + k, 1);
		}
		ew_write_char(w, "\"", 1);
		break;
	default:
		rfc2047(v, n, w);
	}
}

/* lettre HeaderValueEncoder : mots (espace final compris) ; les mots hors ASCII consécutifs sont
 * codés ensemble en RFC 2047, les autres écrits avec pliage. */
/* allowed_char (lettre 0.11.26) : ASCII imprimable, espace et tabulation. Les autres caractères de
 * contrôle (DEL compris) sont codés comme les caractères hors ASCII (avant 0.11.26, seuls NUL, LF
 * et CR l'étaient). */
static bool allowed_byte(unsigned char c)
{
	return c == '\t' || (c >= ' ' && c <= '~');
}

static void header_text(const char *name, const char *v, size_t n, mh_buf *out)
{
	mh_buf_puts(out, name);
	mh_buf_puts(out, ": ");
	ew w = ew_new(out, strlen(name) + 2);
	size_t enc_a = 0, enc_n = 0; /* mots à coder : v[enc_a, enc_a + enc_n) */
	size_t i = 0;
	while (i < n) {
		const char *sp = memchr(v + i, ' ', n - i);
		size_t end = sp ? (size_t)(sp - v) + 1 : n;
		bool ok = true;
		for (size_t k = i; k < end; k++)
			ok = ok && allowed_byte((unsigned char)v[k]);
		if (ok) {
			if (enc_n) {
				size_t p = enc_n;
				while (p > 0 && v[enc_a + p - 1] == ' ')
					p--;
				rfc2047(v + enc_a, p, &w);
				w.spaces += enc_n - p;
				enc_n = 0;
			}
			ew_fold_str(&w, v + i, end - i);
		} else {
			if (!enc_n)
				enc_a = i;
			enc_n = end - enc_a;
		}
		i = end;
	}
	if (enc_n) {
		size_t p = enc_n;
		while (p > 0 && v[enc_a + p - 1] == ' ')
			p--;
		rfc2047(v + enc_a, p, &w);
		w.spaces += enc_n - p;
	}
	ew_write_spaces(&w); /* Drop d'EmailWriter */
	mh_buf_puts(out, "\r\n");
}

/* ------------------------------------------------------------------ adresses */

static bool atext_ascii(unsigned char c)
{
	return alnum(c) || (c && strchr("!#$%&'*+-/=?^_`{|}~", c));
}

/* email_address : dot-atom de caractères atext (ici ASCII seulement). */
static bool dot_atom(const char *s, size_t n)
{
	if (n == 0 || s[0] == '.' || s[n - 1] == '.')
		return false;
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '.') {
			if (s[i + 1] == '.')
				return false;
		} else if (!atext_ascii((unsigned char)s[i])) {
			return false;
		}
	}
	return true;
}

/* EmailAddress::is_valid_domain (texte ASCII) */
static bool valid_domain(const char *s, size_t n)
{
	if (n == 0 || n > 254 || !dot_atom(s, n))
		return false;
	size_t a = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i == n || s[i] == '.') {
			size_t l = i - a;
			if (l == 0 || l > 63 || !alnum((unsigned char)s[a]) || !alnum((unsigned char)s[i - 1]))
				return false;
			a = i + 1;
		}
	}
	return true;
}

/* Espace blanc Unicode (char::is_whitespace) en tête de s[i…] : longueur, ou 0. */
static size_t ws_at(const char *s, size_t n, size_t i)
{
	uint32_t c = (unsigned char)s[i];
	size_t l = u8len((unsigned char)s[i]);
	if (i + l > n)
		return 0;
	if (l == 2)
		c = ((c & 0x1f) << 6) | ((uint32_t)(unsigned char)s[i + 1] & 0x3f);
	else if (l == 3)
		c = ((c & 0x0f) << 12) | (((uint32_t)(unsigned char)s[i + 1] & 0x3f) << 6) |
		    ((uint32_t)(unsigned char)s[i + 2] & 0x3f);
	else if (l == 4)
		return 0;
	return mh_uni_space(c) ? l : 0;
}

int mh_mailbox_parse(const char *s, size_t n, mh_mailbox *mb)
{
	memset(mb, 0, sizeof *mb);
	if (!mh_utf8_valid(s, n)) /* &str du Rust : toujours de l'UTF-8 valide */
		return -1;
	size_t a = 0, e = n, k;
	while (a < e && (k = ws_at(s, e, a)))
		a += k;
	for (;;) { /* blancs Unicode en fin */
		size_t j = e, best = 0;
		for (size_t back = 1; back <= 3 && back <= e - a; back++)
			if (is_char_boundary(s, n, e - back) && ws_at(s, e, e - back) == back)
				best = back;
		if (!best)
			break;
		e = j - best;
	}
	if (a >= e)
		return -1;
	const char *addr = s + a;
	size_t al = e - a;
	if (s[e - 1] == '>') {
		const char *lt = memchr(s + a, '<', e - a);
		if (!lt)
			return -1;
		/* nom affiché : mots (atext ASCII ou UTF-8 hors ASCII) séparés d'espaces ou tabulations */
		mh_buf name;
		mh_buf_init(&name, 4096);
		size_t i = a, end = (size_t)(lt - s);
		bool word = false, pending = false;
		while (i < end) {
			unsigned char c = (unsigned char)s[i];
			if (c == ' ' || c == '\t') {
				pending = word;
				i++;
				continue;
			}
			size_t l = u8len(c);
			if (!(c >= 0x80 || atext_ascii(c)) || i + l > end) {
				mh_buf_free(&name);
				return -1;
			}
			if (pending)
				mh_buf_putc(&name, ' ');
			pending = false;
			mh_buf_put(&name, s + i, l);
			word = true;
			i += l;
		}
		if (mh_buf_failed(&name)) {
			mh_buf_free(&name);
			return -1;
		}
		if (word)
			mb->name = mh_buf_steal(&name, &mb->name_len);
		mh_buf_free(&name);
		addr = lt + 1;
		al = (size_t)(s + e - 1 - addr);
	}
	const char *at = al ? memchr(addr, '@', al) : nullptr;
	if (!at || memchr(at + 1, '@', al - (size_t)(at - addr) - 1)) {
		mh_mailbox_free(mb);
		return -1;
	}
	size_t ll = (size_t)(at - addr), dl = al - ll - 1;
	if (ll > 64 || !dot_atom(addr, ll) || !valid_domain(at + 1, dl) || al >= sizeof mb->email) {
		mh_mailbox_free(mb);
		return -1;
	}
	memcpy(mb->email, addr, al);
	mb->email[al] = 0;
	return 0;
}

void mh_mailbox_free(mh_mailbox *mb)
{
	free(mb->name);
	mb->name = nullptr;
}

static void header_mailbox(const char *hname, const mh_mailbox *mb, mh_buf *out)
{
	mh_buf_puts(out, hname);
	mh_buf_puts(out, ": ");
	ew w = ew_new(out, strlen(hname) + 2);
	if (mb->name) {
		quoted_string(mb->name, mb->name_len, &w);
		w.spaces++;
		/* Écart voulu avec lettre 0.11.26 (Mailbox::encode écrit « <adresse> » sans pliage) :
		 * si la ligne dépasserait 998 octets (RFC 5322 § 2.1.1), on va à la ligne devant
		 * « <adresse> », seul point de pliage sûr. En deçà, rien ne change : octet pour octet
		 * comme le Rust (compare_mail.py). */
		if (w.can_nl && w.line_len + w.spaces + strlen(mb->email) + 2 > MAX_HEADER_LINE)
			ew_new_line(&w);
		ew_write_char(&w, "<", 1);
	}
	ew_write_str(&w, mb->email, strlen(mb->email));
	if (mb->name)
		ew_write_char(&w, ">", 1);
	ew_write_spaces(&w);
	mh_buf_puts(out, "\r\n");
}

/* ------------------------------------------------------------------ corps */

typedef enum { ENC_7BIT, ENC_QP, ENC_B64 } body_enc;

/* has_nul_or_bare_line_ending (email-encoding 0.4.3) d'une str : un NUL, ou un CR qui ne précède
 * pas un LF (un LF seul passe : les fins de ligne d'une str deviennent CRLF). */
static bool has_nul_or_bare_cr(const char *b, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (b[i] == '\0' || (b[i] == '\r' && (i + 1 >= n || b[i + 1] != '\n')))
			return true;
	return false;
}

/* email_encoding::body::Encoding::choose(texte UTF-8, supports_utf8 = false), 0.4.3 : à coder si
 * une ligne est trop longue, ou s'il y a un NUL ou un CR nu. */
static body_enc choose(const char *b, size_t n)
{
	bool ascii = true;
	for (size_t i = 0; i < n; i++)
		ascii = ascii && (unsigned char)b[i] < 0x80;
	bool too_long = false;
	size_t last = 0;
	for (size_t i = 0; i < n && !too_long; i++)
		if (b[i] == '\n') {
			too_long = i - last >= 76;
			last = i;
		}
	too_long = too_long || n - last >= 76;
	if (ascii && !too_long && !has_nul_or_bare_cr(b, n))
		return ENC_7BIT;
	size_t esc = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)b[i];
		esc += !(c == '\t' || (c >= ' ' && c <= '~'));
	}
	return esc <= n / 3 ? ENC_QP : ENC_B64;
}

/* quoted_printable::append */
static void qp_append(mh_buf *r, const char *t, size_t tn, size_t *on_line, size_t *backup)
{
	if (*on_line + tn > 76) {
		if (*on_line == 76) {
			*on_line = r->len - *backup;
			/* insertion de « =\r\n » à backup */
			size_t tail = r->len - *backup;
			mh_buf_put(r, "   ", 3);
			if (!mh_buf_failed(r)) {
				memmove(r->data + *backup + 3, r->data + *backup, tail);
				memcpy(r->data + *backup, "=\r\n", 3);
			}
		} else {
			mh_buf_puts(r, "=\r\n");
			*on_line = 0;
		}
	}
	mh_buf_put(r, t, tn);
	*on_line += tn;
	*backup = r->len - tn;
}

static void qp_trailing(mh_buf *r, size_t *on_line, size_t *backup)
{
	if (r->len == 0 || mh_buf_failed(r))
		return;
	char last = r->data[r->len - 1];
	if (last == ' ' || last == '\t') {
		(*on_line)--;
		r->len--;
		r->data[r->len] = 0;
		qp_append(r, last == ' ' ? "=20" : "=09", 3, on_line, backup);
	}
}

static bool qp_needs(unsigned char c)
{
	return c == '=' || !(c == '\t' || (c >= ' ' && c <= '~'));
}

/* quoted_printable::encode (mode texte, lignes de 76) */
static void qp_encode(const unsigned char *in, size_t n, mh_buf *r)
{
	static const char HEX[] = "0123456789ABCDEF";
	size_t on_line = 0, backup = 0;
	bool was_cr = false;
	for (size_t i = 0; i < n; i++) {
		unsigned char byte = in[i];
		if (was_cr) {
			if (byte == '\n') {
				qp_trailing(r, &on_line, &backup);
				mh_buf_puts(r, "\r\n");
				on_line = 0;
				was_cr = false;
				continue;
			}
			qp_append(r, "=0D", 3, &on_line, &backup);
		}
		if (byte == '\r') {
			was_cr = true;
			continue;
		}
		was_cr = false;
		if (76 - on_line >= 3 && !qp_needs(byte)) {
			size_t run = 1, max_run = 76 - on_line - 2;
			mh_buf_putc(r, (char)byte);
			while (i + 1 < n && run < max_run && !qp_needs(in[i + 1])) {
				mh_buf_putc(r, (char)in[++i]);
				run++;
			}
			on_line += run;
			backup = r->len;
			continue;
		}
		char t[3];
		if (byte == '=') {
			qp_append(r, "=3D", 3, &on_line, &backup);
		} else if (byte == '\t' || (byte >= ' ' && byte <= '~')) {
			t[0] = (char)byte;
			qp_append(r, t, 1, &on_line, &backup);
		} else {
			t[0] = '=';
			t[1] = HEX[byte >> 4];
			t[2] = HEX[byte & 15];
			qp_append(r, t, 3, &on_line, &backup);
		}
	}
	if (was_cr)
		qp_append(r, "=0D", 3, &on_line, &backup);
	else
		qp_trailing(r, &on_line, &backup);
}

static void body_crlf(const char *b, size_t n, mh_buf *out)
{
	for (size_t i = 0; i < n; i++) {
		if (b[i] == '\n' && (i == 0 || b[i - 1] != '\r'))
			mh_buf_putc(out, '\r');
		mh_buf_putc(out, b[i]);
	}
}

/* ------------------------------------------------------------------ message */

static void http_date(time_t t, mh_buf *out)
{
	static const char *DAYS[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	static const char *MON[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
				    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	struct tm tm;
	gmtime_r(&t, &tm);
	mh_buf_putf(out, "Date: %s, %02d %s %d %02d:%02d:%02d +0000\r\n", DAYS[tm.tm_wday], tm.tm_mday,
		    MON[tm.tm_mon], tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

int mh_mail_build(const mh_mailbox *from, const mh_mailbox *to, const char *subject, size_t sl,
		  const char *body, size_t bl, time_t now, mh_buf *out)
{
	if (!mh_utf8_valid(subject, sl) || !mh_utf8_valid(body, bl) ||
	    !mh_utf8_valid(from->name ? from->name : "", from->name ? from->name_len : 0))
		return -1;
	header_mailbox("From", from, out);
	header_mailbox("To", to, out);
	header_text("Subject", subject, sl, out);
	body_enc enc = choose(body, bl);
	mh_buf_putf(out, "Content-Transfer-Encoding: %s\r\n",
		    enc == ENC_7BIT ? "7bit" : enc == ENC_QP ? "quoted-printable" : "base64");
	mh_buf_puts(out, "MIME-Version: 1.0\r\n"); /* MessageBuilder::body → mime_1_0() (0.11.25) */
	http_date(now, out);
	mh_buf_puts(out, "\r\n");
	mh_buf crlf;
	mh_buf_init(&crlf, 0);
	body_crlf(body, bl, &crlf);
	if (mh_buf_failed(&crlf)) {
		mh_buf_free(&crlf);
		return -1;
	}
	const unsigned char *p = (const unsigned char *)(crlf.data ? crlf.data : "");
	if (enc == ENC_7BIT) {
		mh_buf_put(out, p, crlf.len);
	} else if (enc == ENC_QP) {
		qp_encode(p, crlf.len, out);
	} else {
		for (size_t i = 0; i < crlf.len; i += 57) {
			size_t k = crlf.len - i < 57 ? crlf.len - i : 57;
			b64put(p + i, k, out);
			if (i + 57 < crlf.len)
				mh_buf_puts(out, "\r\n");
		}
	}
	mh_buf_free(&crlf);
	return mh_buf_failed(out) ? -1 : 0;
}

/* ------------------------------------------------------------------ SMTP (libevent) */

/* Échange SMTP comme AsyncSmtpTransport de lettre (from_url, connexion, STARTTLS, AUTH, envoi),
 * par une bufferevent de libevent (TLS : bufferevent_openssl), dans une boucle propre à l'envoi
 * tournée dans le fil de travail de la requête. Chaque réponse complète du serveur (« 250-… »
 * puis « 250 … ») fait passer à l'étape suivante. Les identifiants ne sont jamais journalisés. */

typedef enum { TLS_NONE, TLS_OPPORTUNISTIC, TLS_REQUIRED, TLS_WRAPPER } smtp_tls;

typedef struct {
	char host[256];
	unsigned port;
	char hello[256];
	smtp_tls tls;
	bool creds;
	int clair; /* MH_SMTP_CLAIR_* : à dire au démarrage */
	char user[512], pass[512]; /* secrets : effacés après l'envoi */
} smtp_url_t;

typedef enum {
	S_GREET, S_EHLO, S_STARTTLS, S_HANDSHAKE, S_EHLO2, S_AUTH, S_MAIL, S_RCPT, S_DATA, S_BODY, S_QUIT, S_DONE
} smtp_stage;

typedef struct {
	struct event_base *base;
	struct bufferevent *bev;
	SSL_CTX *ctx;
	const smtp_url_t *u;
	smtp_stage stage;
	bool starttls_ok, auth_plain, auth_login, encrypted;
	bool mech_plain; /* mécanisme choisi : PLAIN, sinon LOGIN */
	int challenges; /* AUTH LOGIN : 10 au plus, comme lettre */
	char cmd[3][600]; /* MAIL, RCPT, DATA */
	const mh_buf *data;
	bool ok, failed;
	bool dit; /* cause de l'échec déjà au journal */
	/* réponse en cours : ligne lue jusqu'au CRLF, textes des lignes (bout à bout, positions et
	 * longueurs : un texte peut tenir un NUL ou un « \n » nu), code de la première ligne */
	mh_buf cur, text;
	size_t *off, *len, nl, capl;
	size_t resp_bytes;
	mh_mail_refus refus;
	bool has_code;
	int code;
} smtp_conn;

#define VOIR_DOC " (docs/exploitation/securite-par-defaut.md, § 5)"

/* Échec de l'échange : l'étape et le code reçu au journal, une fois (jamais l'URL, le mot de passe, ni le
 * texte du serveur, qui peut citer une adresse). */
static void dire_echec(smtp_conn *s)
{
	static const char *const etapes[] = {
		[S_GREET] = "connexion", [S_EHLO] = "EHLO", [S_STARTTLS] = "STARTTLS", [S_HANDSHAKE] = "chiffrement",
		[S_EHLO2] = "EHLO", [S_AUTH] = "identification", [S_MAIL] = "expéditeur (SMTP_FROM)",
		[S_RCPT] = "destinataire", [S_DATA] = "message", [S_BODY] = "message", [S_QUIT] = "fin", [S_DONE] = "fin",
	};
	if (s->dit || s->ok)
		return;
	s->dit = true;
	s->refus = s->stage == S_AUTH && s->code == 535		 ? MH_MAIL_REFUS_IDENTIFICATION
		   : s->stage == S_RCPT && s->code >= 500 ? MH_MAIL_REFUS_DESTINATAIRE
							  : MH_MAIL_AUTRE;
	if (s->code >= 400 && s->stage == S_AUTH)
		mh_warn("courriel non envoyé : identifiants refusés par le serveur (réponse %d)" VOIR_DOC, s->code);
	else if (s->code >= 400)
		mh_warn("courriel non envoyé : refus du serveur, réponse %d à « %s »" VOIR_DOC, s->code, etapes[s->stage]);
	else if (s->stage == S_GREET && s->u->tls != TLS_WRAPPER)
		mh_warn("courriel non envoyé : le serveur ne répond pas en clair ; le port 465 demande smtps://" VOIR_DOC);
	else
		mh_warn("courriel non envoyé : échange avec le serveur interrompu à « %s »" VOIR_DOC, etapes[s->stage]);
}

static void smtp_fail(smtp_conn *s)
{
	dire_echec(s);
	s->failed = true;
	event_base_loopbreak(s->base);
}

/* `try_smtp!` de lettre : QUIT avant de fermer (abort), puis fin. */
static void smtp_abort(smtp_conn *s)
{
	dire_echec(s);
	if (s->bev)
		(void)bufferevent_write(s->bev, "QUIT\r\n", 6);
	s->stage = S_DONE;
	s->failed = true;
	/* la boucle s'arrête quand le QUIT est parti (écriture vidée) ou à la fermeture */
}

static int write_str(smtp_conn *s, const char *t)
{
	return bufferevent_write(s->bev, t, strlen(t));
}

/* base64 standard avec bourrage (crate::base64::encode de lettre) */
static void b64pad(const unsigned char *src, size_t n, mh_buf *out)
{
	size_t l = mh_b64_encoded_len(n);
	if (mh_buf_reserve(out, l + 3) != 0)
		return;
	size_t w = mh_b64_encode(MH_B64_STD, src, n, out->data + out->len);
	out->len += w;
	for (; w % 4; w++)
		out->data[out->len++] = '=';
	out->data[out->len] = '\0';
}

static int send_auth(smtp_conn *s)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc;
	if (s->auth_plain) {
		/* "\0utilisateur\0mot de passe" en réponse initiale */
		mh_buf r;
		mh_buf_init(&r, 0);
		mh_buf_putc(&r, '\0');
		mh_buf_puts(&r, s->u->user);
		mh_buf_putc(&r, '\0');
		mh_buf_puts(&r, s->u->pass);
		mh_buf_puts(&b, "AUTH PLAIN ");
		if (!mh_buf_failed(&r))
			b64pad((const unsigned char *)r.data, r.len, &b);
		mh_buf_puts(&b, "\r\n");
		if (r.data)
			mh_wipe(r.data, r.len);
		mh_buf_free(&r);
	} else {
		mh_buf_puts(&b, "AUTH LOGIN\r\n");
	}
	rc = mh_buf_failed(&b) ? -1 : bufferevent_write(s->bev, b.data, b.len);
	if (b.data)
		mh_wipe(b.data, b.len);
	mh_buf_free(&b);
	return rc;
}

/* Mot suivant de s[*i, n) séparé par des blancs Unicode (str::split_whitespace) : vrai, début et
 * longueur ; faux s'il n'y en a plus. `s` : UTF-8 valide. */
static bool next_word(const char *s, size_t n, size_t *i, size_t *a, size_t *l)
{
	size_t k;
	while (*i < n && (k = ws_at(s, n, *i)))
		*i += k;
	if (*i >= n)
		return false;
	*a = *i;
	while (*i < n && !ws_at(s, n, *i))
		*i += u8len((unsigned char)s[*i]);
	*l = *i - *a;
	return true;
}

int mh_smtp_login_challenge(const char *first_line, size_t fl)
{
	/* Response::first_word : premier mot de la première ligne (blancs Unicode) */
	size_t i = 0, a, wl;
	if (!next_word(first_line, fl, &i, &a, &wl))
		return -1;
	const char *w = first_line + a;
	size_t n = wl;
	while (n && w[n - 1] == '=')
		n--;
	unsigned char dec[512];
	size_t dl;
	if (wl % 4 == 1 || mh_b64_decode(MH_B64_STD, w, n, dec, sizeof dec - 1, &dl) != 0 ||
	    !mh_utf8_valid((const char *)dec, dl))
		return -1;
	dec[dl] = '\0';
	static const char *const user_c[] = {"User Name", "Username:", "Username", "User Name\0"};
	static const char *const pass_c[] = {"Password", "Password:", "Password\0"};
	/* eq_ignore_ascii_case : même longueur ; « …\0 » compte son zéro final */
	for (size_t j = 0; j < 4; j++)
		if (dl == strlen(user_c[j]) + (j == 3) && !strncasecmp((const char *)dec, user_c[j], strlen(user_c[j])) &&
		    (j != 3 || dec[dl - 1] == 0))
			return 1;
	for (size_t j = 0; j < 3; j++)
		if (dl == strlen(pass_c[j]) + (j == 2) && !strncasecmp((const char *)dec, pass_c[j], strlen(pass_c[j])) &&
		    (j != 2 || dec[dl - 1] == 0))
			return 2;
	return -1;
}

/* Réponse au défi de AUTH LOGIN (Mechanism::Login::response) : 0, ou -1 (défi illisible). */
static int login_answer(smtp_conn *s, const char *first_line, size_t fl)
{
	int k = mh_smtp_login_challenge(first_line, fl);
	if (k < 0)
		return -1;
	const char *ans = k == 1 ? s->u->user : s->u->pass;
	mh_buf b;
	mh_buf_init(&b, 0);
	b64pad((const unsigned char *)ans, strlen(ans), &b);
	mh_buf_puts(&b, "\r\n");
	int rc = mh_buf_failed(&b) ? -1 : bufferevent_write(s->bev, b.data, b.len);
	if (b.data)
		mh_wipe(b.data, b.len);
	mh_buf_free(&b);
	return rc;
}

/* to_ascii_uppercase(mot) == mot_clé : seules les lettres ASCII changent de casse (un octet hors
 * ASCII ne vaut jamais une lettre du mot-clé), indépendamment de la locale. */
static bool ascii_upper_eq(const char *w, const char *kw, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)w[i];
		if (c >= 'a' && c <= 'z')
			c = (unsigned char)(c - 'a' + 'A');
		if (c != (unsigned char)kw[i])
			return false;
	}
	return true;
}

int mh_smtp_ehlo(const char *const *lines, const size_t *lens, size_t n, unsigned *feat)
{
	*feat = 0;
	/* ServerInfo::from_response (lettre 0.11.26) : nom = premier mot de la première ligne ; puis
	 * chaque ligne, la première comprise, lue par mots (blancs Unicode), lignes vides ou faites
	 * de blancs passées. Mots-clés et mécanismes lus sans tenir compte de la casse ASCII
	 * (to_ascii_uppercase, 0.11.26 : un « starttls » en minuscules n'est plus ignoré). */
	size_t i = 0, a, l;
	if (n == 0 || !next_word(lines[0], lens[0], &i, &a, &l))
		return -1; /* « Could not read server name » */
	for (size_t k = 0; k < n; k++) {
		const char *t = lines[k];
		i = 0;
		if (!next_word(t, lens[k], &i, &a, &l))
			continue;
		if (l == 8 && ascii_upper_eq(t + a, "STARTTLS", 8)) {
			*feat |= MH_SMTP_STARTTLS;
		} else if (l == 4 && ascii_upper_eq(t + a, "AUTH", 4)) {
			while (next_word(t, lens[k], &i, &a, &l)) {
				if (l == 5 && ascii_upper_eq(t + a, "PLAIN", 5))
					*feat |= MH_SMTP_AUTH_PLAIN;
				if (l == 5 && ascii_upper_eq(t + a, "LOGIN", 5))
					*feat |= MH_SMTP_AUTH_LOGIN;
			}
		}
	}
	return 0;
}

int mh_smtp_parse_line(const char *line, size_t n, int *code, size_t *text_at, size_t *text_len, bool *last)
{
	/* parse_line (lettre 0.11.26) d'une ligne finie par CRLF : code (2 à 5, 0 à 5, 0 à 9), puis
	 * « - » ou « » et le texte jusqu'au CRLF, ou CRLF juste après le code (RFC 5321 4.2). */
	if (n < 5 || line[n - 2] != '\r' || line[n - 1] != '\n')
		return -1;
	if (line[0] < '2' || line[0] > '5' || line[1] < '0' || line[1] > '5' || line[2] < '0' || line[2] > '9')
		return -1;
	*code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
	if (line[3] == '-' || line[3] == ' ') {
		/* take_until("\r\n") : le premier CRLF, ici celui de la fin (un CRLF finit la ligne) */
		*text_at = 4;
		*text_len = n - 6;
		*last = line[3] == ' ';
		return 0;
	}
	if (n == 5) { /* « 250\r\n » */
		*text_at = 3;
		*text_len = 0;
		*last = true;
		return 0;
	}
	return -1;
}

static void smtp_read(struct bufferevent *bev, void *arg);
static void smtp_event(struct bufferevent *bev, short what, void *arg);
static void smtp_written(struct bufferevent *bev, void *arg);

/* STARTTLS accepté : la connexion passe en TLS (filtre OpenSSL au-dessus de la socket). */
static int start_tls(smtp_conn *s, struct bufferevent *under, bool filter, evutil_socket_t fd);

/* Après EHLO (ou EHLO après TLS) : STARTTLS, AUTH ou MAIL. */
static int after_ehlo(smtp_conn *s)
{
	if (!s->encrypted && (s->u->tls == TLS_REQUIRED || (s->u->tls == TLS_OPPORTUNISTIC && s->starttls_ok))) {
		if (!s->starttls_ok) {
			mh_warn("courriel non envoyé : le serveur de SMTP_URL ne propose pas STARTTLS, exigé pour ne rien "
				"envoyer en clair" VOIR_DOC);
			s->dit = true;
			return -1; /* « STARTTLS is not supported on this server » : fin sans QUIT */
		}
		s->stage = S_STARTTLS;
		return write_str(s, "STARTTLS\r\n");
	}
	if (s->u->creds) {
		if (!s->auth_plain && !s->auth_login) {
			mh_warn("courriel non envoyé : le serveur ne propose pas d'identification sur ce port" VOIR_DOC);
			s->dit = true;
			return -1; /* « No compatible authentication mechanism was found » */
		}
		s->stage = S_AUTH;
		s->challenges = 10;
		s->mech_plain = s->auth_plain; /* get_auth_mechanism([Plain, Login]) */
		return send_auth(s);
	}
	s->stage = S_MAIL;
	return write_str(s, s->cmd[0]);
}

/* Réponse négative, ou réponse illisible (read_response en erreur), à l'étape en cours : QUIT
 * d'abord là où lettre passe par try_smtp! (abort), fin sans QUIT ailleurs. */
static void reply_error(smtp_conn *s)
{
	switch (s->stage) {
	case S_GREET: /* connect : read_response()? */
		smtp_fail(s);
		return;
	case S_AUTH: /* premier échange : command()? ; après un défi : try_smtp! */
		if (s->challenges < 10)
			smtp_abort(s);
		else
			smtp_fail(s);
		return;
	case S_QUIT: /* QUIT d'abort après l'envoi : réponse ignorée, message déjà accepté */
		s->stage = S_DONE;
		event_base_loopbreak(s->base);
		return;
	default: /* EHLO, STARTTLS, MAIL, RCPT, DATA, corps : try_smtp! */
		smtp_abort(s);
		return;
	}
}

/* Une réponse complète (code, lignes) selon l'étape. */
static void smtp_response(smtp_conn *s)
{
	int cls = s->code / 100;
	bool positive = cls == 2 || cls == 3;
	const char *first = s->text.data ? s->text.data + s->off[0] : "";
	size_t first_len = s->nl ? s->len[0] : 0;
	if (!positive && s->stage != S_QUIT) {
		reply_error(s);
		return;
	}
	switch (s->stage) {
	case S_GREET:
		s->stage = S_EHLO;
		if (write_str(s, "EHLO ") || write_str(s, s->u->hello) || write_str(s, "\r\n"))
			goto fail;
		return;
	case S_EHLO:
	case S_EHLO2: {
		/* ServerInfo::from_response */
		const char **ls = malloc(s->nl * sizeof *ls);
		if (!ls)
			goto fail;
		for (size_t i = 0; i < s->nl; i++)
			ls[i] = s->text.data + s->off[i];
		unsigned feat;
		int r = mh_smtp_ehlo(ls, s->len, s->nl, &feat);
		free(ls);
		if (r != 0) {
			smtp_abort(s);
			return;
		}
		s->starttls_ok = feat & MH_SMTP_STARTTLS;
		s->auth_plain = feat & MH_SMTP_AUTH_PLAIN;
		s->auth_login = feat & MH_SMTP_AUTH_LOGIN;
		if (after_ehlo(s) != 0)
			goto fail;
		return;
	}
	case S_STARTTLS:
		/* lettre 0.11.26 : rien ne doit suivre la réponse à STARTTLS avant la poignée de main ;
		 * des octets déjà là sont arrivés en clair (injection de réponses) : fin sans rien
		 * envoyer d'autre, sans QUIT. */
		if (evbuffer_get_length(bufferevent_get_input(s->bev)) > 0 || s->cur.len > 0)
			goto fail;
		s->stage = S_HANDSHAKE;
		if (start_tls(s, s->bev, true, -1) != 0)
			goto fail;
		return;
	case S_AUTH:
		/* while challenges > 0 && 334 : un défi de plus (PLAIN n'en attend pas : erreur) */
		if (s->code == 334 && s->challenges > 0) {
			s->challenges--;
			if (s->mech_plain || login_answer(s, first, first_len) != 0)
				goto fail;
			return;
		}
		if (s->challenges == 0)
			goto fail; /* « Unexpected number of challenges » */
		s->stage = S_MAIL;
		if (write_str(s, s->cmd[0]))
			goto fail;
		return;
	case S_MAIL:
	case S_RCPT: /* toute réponse positive : commande acceptée */
		s->stage++;
		if (write_str(s, s->cmd[s->stage == S_RCPT ? 1 : 2]))
			goto fail;
		return;
	case S_DATA:
		/* expect_reply(PositiveIntermediate) (lettre 0.11.26) : une réponse positive d'une
		 * autre classe répond à une autre commande ; fin sans QUIT. */
		if (cls != 3)
			goto fail;
		s->stage = S_BODY;
		if (bufferevent_write(s->bev, s->data->data, s->data->len))
			goto fail;
		return;
	case S_BODY:
		if (cls != 2) /* expect_reply(PositiveCompletion) : fin sans QUIT */
			goto fail;
		s->ok = true; /* message accepté */
		s->stage = S_QUIT;
		if (write_str(s, "QUIT\r\n"))
			goto fail;
		return;
	case S_QUIT: /* QUIT : réponse quelconque, envoi déjà accepté */
		s->stage = S_DONE;
		event_base_loopbreak(s->base);
		return;
	default:
		return;
	}
fail:
	smtp_fail(s);
}

static void reply_reset(smtp_conn *s)
{
	mh_buf_reset(&s->text);
	mh_buf_reset(&s->cur);
	s->nl = 0;
	s->resp_bytes = 0;
	s->has_code = false;
}

/* Une ligne finie par CRLF (ResponseParser::push) : 1 réponse complète, 0 ligne ajoutée, -1 ligne
 * illisible ou d'un autre code que la première (nom « Not »), -2 mémoire. */
static int reply_push(smtp_conn *s)
{
	int code;
	size_t ta, tl;
	bool last;
	if (mh_smtp_parse_line(s->cur.data, s->cur.len, &code, &ta, &tl, &last) != 0)
		return -1;
	if (!s->has_code) {
		s->has_code = true;
		s->code = code;
	} else if (s->code != code) {
		return -1;
	}
	if (s->nl == s->capl) {
		size_t nc = s->capl ? s->capl * 2 : 16;
		size_t *o = realloc(s->off, nc * sizeof *o);
		if (!o)
			return -2;
		s->off = o;
		size_t *l = realloc(s->len, nc * sizeof *l);
		if (!l)
			return -2;
		s->len = l;
		s->capl = nc;
	}
	s->off[s->nl] = s->text.len;
	s->len[s->nl++] = tl;
	mh_buf_put(&s->text, s->cur.data + ta, tl);
	mh_buf_reset(&s->cur);
	if (mh_buf_failed(&s->text))
		return -2;
	return last ? 1 : 0;
}

/* read_response (lettre 0.11.26) : lecture jusqu'à chaque « \n » ; seul un CRLF finit une ligne
 * (après un « \n » nu, la même ligne continue) ; chaque morceau lu doit être de l'UTF-8 valide ;
 * une réponse tient en MAX_RESPONSE_BYTES octets au plus, sans autre borne par ligne. */
#define SMTP_MAX_RESPONSE_BYTES 100000u

static void smtp_read(struct bufferevent *bev, void *arg)
{
	smtp_conn *s = arg;
	struct evbuffer *in = bufferevent_get_input(bev);
	while (!s->failed && s->stage != S_DONE && s->stage != S_HANDSHAKE) {
		size_t avail = evbuffer_get_length(in);
		if (!avail)
			return;
		size_t limit = SMTP_MAX_RESPONSE_BYTES - s->resp_bytes;
		struct evbuffer_ptr p = evbuffer_search(in, "\n", 1, nullptr);
		if (limit == 0 || (p.pos >= 0 && (size_t)p.pos >= limit) || (p.pos < 0 && avail >= limit)) {
			reply_error(s); /* « SMTP response too large » */
			return;
		}
		if (p.pos < 0)
			return; /* ligne pas encore finie */
		size_t take = (size_t)p.pos + 1, at = s->cur.len;
		if (mh_buf_reserve(&s->cur, take) != 0) {
			smtp_fail(s);
			return;
		}
		if (evbuffer_remove(in, s->cur.data + at, take) != (int)take) {
			smtp_fail(s);
			return;
		}
		s->cur.len += take;
		s->cur.data[s->cur.len] = '\0';
		s->resp_bytes += take;
		if (!mh_utf8_valid(s->cur.data + at, take)) {
			reply_error(s); /* str::from_utf8 */
			return;
		}
		if (s->cur.len < 2 || s->cur.data[s->cur.len - 2] != '\r')
			continue; /* « \n » nu : la ligne continue */
		int r = reply_push(s);
		if (r == -2) {
			smtp_fail(s);
			return;
		}
		if (r < 0) {
			reply_error(s);
			return;
		}
		if (r == 1) {
			smtp_response(s);
			reply_reset(s);
		}
	}
}

static void smtp_written(struct bufferevent *bev, void *arg)
{
	smtp_conn *s = arg;
	if (s->stage == S_DONE && s->failed && evbuffer_get_length(bufferevent_get_output(bev)) == 0)
		event_base_loopbreak(s->base); /* QUIT de l'abandon parti */
}

/* Négociation TLS en échec : la cause au journal (jamais l'URL ni le mot de passe). */
static void dire_tls_refuse(struct bufferevent *bev)
{
	const SSL *ssl = bufferevent_openssl_get_ssl(bev);
	long v = ssl ? SSL_get_verify_result(ssl) : X509_V_OK;
	const char *c;
	switch (v) {
	case X509_V_OK:
		c = ERR_reason_error_string(bufferevent_get_openssl_error(bev));
		mh_warn("courriel non envoyé : le chiffrement avec le serveur de SMTP_URL a échoué (%s)" VOIR_DOC,
			c ? c : "connexion fermée ou sans réponse");
		return;
	case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
	case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN:
	case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT:
	case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY:
	case X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE:
		c = "autorité inconnue : certificat fait maison, ou chaîne incomplète";
		break;
	case X509_V_ERR_HOSTNAME_MISMATCH:
	case X509_V_ERR_IP_ADDRESS_MISMATCH:
		c = "le nom écrit dans SMTP_URL n'y figure pas";
		break;
	case X509_V_ERR_CERT_HAS_EXPIRED:
		c = "il est périmé";
		break;
	default:
		c = X509_verify_cert_error_string(v);
	}
	mh_warn("courriel non envoyé : certificat du serveur de SMTP_URL refusé (%s)" VOIR_DOC, c);
}

static void smtp_event(struct bufferevent *bev, short what, void *arg)
{
	smtp_conn *s = arg;
	if (what & BEV_EVENT_CONNECTED) {
		/* set_nodelay(true) (lettre 0.11.26) : Nagle retiendrait le « \r\n.\r\n » final. */
		evutil_socket_t fd = bufferevent_getfd(bev);
		if (fd >= 0) {
			int one = 1;
			(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
		}
		if (s->stage == S_HANDSHAKE) { /* TLS établi après STARTTLS : EHLO de nouveau */
			s->encrypted = true;
			s->stage = S_EHLO2;
			if (write_str(s, "EHLO ") || write_str(s, s->u->hello) || write_str(s, "\r\n"))
				smtp_fail(s);
		} else if (s->u->tls == TLS_WRAPPER) {
			s->encrypted = true;
		}
		return;
	}
	if (!s->failed && (s->stage == S_HANDSHAKE || (s->u->tls == TLS_WRAPPER && !s->encrypted)))
		dire_tls_refuse(bev);
	else if (!s->failed)
		dire_echec(s);
	/* fin de connexion, erreur (TLS compris) ou délai dépassé. Échec de la négociation après
	 * STARTTLS : l'alerte TLS d'OpenSSL attend dans la bufferevent de dessous ; on lui laisse le
	 * temps de partir (rustls l'envoie aussi) avant de fermer. */
	if (s->stage == S_HANDSHAKE && (what & BEV_EVENT_ERROR)) {
		struct timeval tv = {0, 200000};
		event_base_loopexit(s->base, &tv);
	} else {
		event_base_loopbreak(s->base);
	}
	if (s->stage != S_DONE || !s->ok)
		s->failed = s->failed || !s->ok;
}

/* Contexte TLS : TLS 1.2 au moins, autorités du système, vérification du certificat et du nom
 * (adresse IP : sans SNI, comme rustls). */
static SSL *new_ssl(smtp_conn *s)
{
	if (!s->ctx) {
		s->ctx = SSL_CTX_new(TLS_client_method());
		if (!s->ctx || SSL_CTX_set_min_proto_version(s->ctx, TLS1_2_VERSION) != 1 ||
		    SSL_CTX_set_default_verify_paths(s->ctx) != 1)
			return nullptr;
		SSL_CTX_set_verify(s->ctx, SSL_VERIFY_PEER, nullptr);
	}
	SSL *ssl = SSL_new(s->ctx);
	if (!ssl)
		return nullptr;
	unsigned char ip[16];
	bool is_ip = inet_pton(AF_INET, s->u->host, ip) == 1 || inet_pton(AF_INET6, s->u->host, ip) == 1;
	int ok = is_ip ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), s->u->host)
		       : SSL_set1_host(ssl, s->u->host) == 1 && SSL_set_tlsext_host_name(ssl, s->u->host) == 1;
	if (ok != 1) {
		SSL_free(ssl);
		return nullptr;
	}
	return ssl;
}

static int start_tls(smtp_conn *s, struct bufferevent *under, bool filter, evutil_socket_t fd)
{
	SSL *ssl = new_ssl(s);
	if (!ssl)
		return -1;
	struct bufferevent *b =
		filter ? bufferevent_openssl_filter_new(s->base, under, ssl, BUFFEREVENT_SSL_CONNECTING,
							BEV_OPT_CLOSE_ON_FREE)
		       : bufferevent_openssl_socket_new(s->base, fd, ssl, BUFFEREVENT_SSL_CONNECTING,
							BEV_OPT_CLOSE_ON_FREE);
	if (!b) {
		SSL_free(ssl);
		return -1;
	}
	struct timeval tv = {10, 0};
	bufferevent_setcb(b, smtp_read, smtp_written, smtp_event, s);
	if (bufferevent_set_timeouts(b, &tv, &tv) != 0 || bufferevent_enable(b, EV_READ | EV_WRITE) != 0) {
		bufferevent_free(b);
		return -1;
	}
	s->bev = b; /* le filtre possède la bufferevent de dessous */
	return 0;
}

static int hexv(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* percent_decode_str(..).decode_utf8() : 0, ou -1 (UTF-8 invalide ou trop long). */
static int pct_decode(const char *s, size_t n, char *out, size_t cap, bool plus)
{
	size_t o = 0;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (c == '%' && i + 2 < n && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) {
			c = (char)(hexv(s[i + 1]) * 16 + hexv(s[i + 2]));
			i += 2;
		} else if (plus && c == '+') {
			c = ' ';
		}
		if (o + 1 >= cap)
			return -1;
		out[o++] = c;
	}
	out[o] = '\0';
	return mh_utf8_valid(out, o) && !memchr(out, 0, o) ? 0 : -1;
}

/* Segment de chemin que l'analyseur d'URL réduirait (« . » ou « .. », « %2e » compris). */
static bool dot_segment(const char *s, size_t n)
{
	size_t dots = 0;
	for (size_t i = 0; i < n; dots++) {
		if (s[i] == '.')
			i++;
		else if (n - i >= 3 && s[i] == '%' && s[i + 1] == '2' && (s[i + 2] == 'e' || s[i + 2] == 'E'))
			i += 3;
		else
			return false;
	}
	return dots == 1 || dots == 2;
}

/* Serveur de courriel local, où un mot de passe peut partir en clair : adresse IPv4 privée, nom sans
 * point (« localhost », service Docker), ou en « .local », « .lan », « .home.arpa » (réseaux
 * domestiques) ou « .internal » (host.docker.internal) : aucun n'existe sur internet. Un nom qui commence par un chiffre (« 134744072 » vaut 8.8.8.8) n'est pas local. */
static bool smtp_hote_local(const char *h)
{
	unsigned char a[4];
	if (inet_pton(AF_INET, h, a) == 1)
		return a[0] == 127 || a[0] == 10 || (a[0] == 172 && (a[1] & 0xf0) == 16) || (a[0] == 192 && a[1] == 168);
	if (h[0] >= '0' && h[0] <= '9')
		return false;
	const char *d = strrchr(h, '.');
	size_t n = strlen(h), arpa = strlen(".home.arpa");
	return !d || !strcasecmp(d, ".local") || !strcasecmp(d, ".lan") || !strcasecmp(d, ".internal") ||
	       (n > arpa && !strcasecmp(h + n - arpa, ".home.arpa"));
}

/* from_connection_url de lettre 0.11.26 (url, schéma non spécial) : « smtp[s]://[u:m@]hôte[:port]
 * [/nom][?tls=required|opportunistic] ». Depuis 0.11.26, refusés comme par lettre : un fragment
 * (« # »), un paramètre autre que « tls », « tls » donné deux fois. C plus strict : hôte en
 * lettres, chiffres, « . - _ » (hôte opaque encodé, IPv6 entre crochets refusés) ; caractères de
 * contrôle refusés partout (l'analyseur d'URL ôte tabulations, CR et LF ; un nom d'EHLO sur
 * plusieurs lignes serait une injection de commandes SMTP) ; dans le chemin (nom de l'EHLO),
 * refusés aussi les caractères que l'analyseur coderait (espace, « " < > ` { } », hors ASCII) et
 * les segments « . » et « .. » qu'il réduirait. 0, ou -1.
 * Écart voulu avec le Rust : vers un serveur non local, une adresse avec mot de passe exige STARTTLS,
 * sans « tls » comme avec « tls=opportunistic ». « tls=none », refusé par lettre, demande
 * explicitement le clair. */
static int smtp_url(const char *url, smtp_url_t *u)
{
	memset(u, 0, sizeof *u);
	for (const char *c = url; *c; c++)
		if ((unsigned char)*c < 0x20 || (unsigned char)*c == 0x7f || *c == '#')
			return -1; /* contrôle, ou fragment (« a fragment (`#`) isn't supported ») */
	size_t sl;
	if (!strncasecmp(url, "smtp://", 7))
		sl = 7;
	else if (!strncasecmp(url, "smtps://", 8))
		sl = 8;
	else
		return -1;
	bool smtps = sl == 8;
	const char *a = url + sl;
	size_t al = strcspn(a, "/?#");
	const char *rest = a + al;
	/* userinfo : jusqu'au dernier « @ » de l'autorité */
	const char *at = nullptr;
	for (size_t i = 0; i < al; i++)
		if (a[i] == '@')
			at = a + i;
	const char *hp = at ? at + 1 : a;
	size_t hl = (size_t)(a + al - hp);
	if (at) {
		const char *colon = memchr(a, ':', (size_t)(at - a));
		if (colon) { /* identifiants seulement avec un mot de passe */
			if (pct_decode(a, (size_t)(colon - a), u->user, sizeof u->user, false) != 0 ||
			    pct_decode(colon + 1, (size_t)(at - colon - 1), u->pass, sizeof u->pass, false) != 0)
				return -1;
			u->creds = true;
		}
	}
	const char *pc = memchr(hp, ':', hl);
	size_t hn = pc ? (size_t)(pc - hp) : hl;
	if (hn == 0 || hn >= sizeof u->host)
		return -1;
	for (size_t i = 0; i < hn; i++) {
		char c = hp[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
		      c == '-' || c == '_'))
			return -1;
	}
	memcpy(u->host, hp, hn);
	u->host[hn] = '\0';
	long port = -1;
	if (pc && pc + 1 < hp + hl) {
		port = 0;
		for (const char *q = pc + 1; q < hp + hl; q++) {
			if (*q < '0' || *q > '9' || port > 65535)
				return -1;
			port = port * 10 + (*q - '0');
		}
		if (port > 65535)
			return -1;
	}
	/* chemin → nom de l'EHLO ; requête → tls */
	const char *path = rest, *q = rest + strcspn(rest, "?#");
	size_t pl = (size_t)(q - path);
	snprintf(u->hello, sizeof u->hello, "[127.0.0.1]"); /* ClientId::default() sans « hostname » */
	for (size_t i = 0; i < pl; i++) {
		unsigned char c = (unsigned char)path[i];
		if (c <= ' ' || c >= 0x7f || strchr("\"<>`{}", c))
			return -1;
	}
	for (size_t i = 0, sa = 0; i <= pl; i++) {
		if (i == pl || path[i] == '/') {
			if (dot_segment(path + sa, i - sa))
				return -1;
			sa = i + 1;
		}
	}
	if (pl > 1) {
		size_t b = 0, e = pl;
		while (b < e && path[b] == '/')
			b++;
		while (e > b && path[e - 1] == '/')
			e--;
		if (e - b >= sizeof u->hello)
			return -1;
		memcpy(u->hello, path + b, e - b);
		u->hello[e - b] = '\0';
	}
	/* query_pairs (form_urlencoded) : morceaux séparés par « & », vides passés ; clé et valeur
	 * décodées (« + » vaut une espace). Toute clé autre que « tls », ou « tls » une seconde fois :
	 * refus. Une valeur illisible (UTF-8 invalide, trop longue) ne vaut aucune valeur admise. */
	char tls[64] = "";
	bool has_tls = false;
	if (*q == '?') {
		const char *p = q + 1, *end = p + strlen(p);
		while (p < end) {
			const char *amp = memchr(p, '&', (size_t)(end - p));
			const char *pe = amp ? amp : end;
			if (pe > p) {
				const char *eq = memchr(p, '=', (size_t)(pe - p));
				char key[8];
				if (pct_decode(p, (size_t)((eq ? eq : pe) - p), key, sizeof key, true) != 0 ||
				    strcmp(key, "tls") != 0)
					return -1; /* « unknown parameter, only `tls` is supported » */
				if (has_tls)
					return -1; /* « tls parameter set more than once » */
				if (pct_decode(eq ? eq + 1 : pe, eq ? (size_t)(pe - eq - 1) : 0, tls, sizeof tls, true) != 0)
					snprintf(tls, sizeof tls, "?");
				has_tls = true;
			}
			p = amp ? amp + 1 : end;
		}
	}
	if (smtps) {
		u->tls = TLS_WRAPPER;
		u->port = port >= 0 ? (unsigned)port : 465;
	} else if (has_tls && !strcmp(tls, "required")) {
		u->tls = TLS_REQUIRED;
		u->port = port >= 0 ? (unsigned)port : 587;
	} else if (!has_tls || !strcmp(tls, "none") || !strcmp(tls, "opportunistic")) {
		bool opp = has_tls && !strcmp(tls, "opportunistic"), none = has_tls && !opp;
		u->tls = opp ? TLS_OPPORTUNISTIC : TLS_NONE;
		if (!smtp_hote_local(u->host)) {
			u->clair = u->creds && !none ? MH_SMTP_CLAIR_REFUSE : MH_SMTP_CLAIR_OUI;
			if (u->clair == MH_SMTP_CLAIR_REFUSE)
				u->tls = TLS_REQUIRED;
		}
		u->port = port >= 0 ? (unsigned)port : opp ? 587 : 25;
	} else {
		return -1; /* « Unknown scheme … or tls parameter » */
	}
	return 0;
}

int mh_smtp_url_check(const char *url, int *tls, unsigned *port, char hello[static 256])
{
	smtp_url_t u;
	int rc = smtp_url(url, &u);
	if (rc == 0) {
		*tls = u.tls == TLS_NONE ? MH_SMTP_TLS_NONE
		       : u.tls == TLS_OPPORTUNISTIC ? MH_SMTP_TLS_OPPORTUNISTIC
		       : u.tls == TLS_REQUIRED ? MH_SMTP_TLS_REQUIRED
					       : MH_SMTP_TLS_WRAPPER;
		*port = u.port;
		memcpy(hello, u.hello, sizeof u.hello);
	}
	mh_wipe(&u, sizeof u);
	return rc;
}

int mh_smtp_clair(const char *url)
{
	smtp_url_t u;
	int r = smtp_url(url, &u) == 0 ? u.clair : MH_SMTP_CLAIR_NON;
	mh_wipe(&u, sizeof u);
	return r;
}

/* try_connect de lettre (async_net.rs, connect_tokio1) : adresses de lookup_host (getaddrinfo du
 * système, résolution bloquante comme avant) essayées dans l'ordre, chacune sous le délai de
 * connexion (10 s, celui des bufferevent de l'envoi) ; la première qui accepte est gardée. Comme
 * lettre, une prise impossible à créer (famille absente) arrête là. set_nodelay(true) ensuite
 * (lettre 0.11.26). Prise connectée (non bloquante), ou -1. Une seule adresse
 * (bufferevent_socket_connect_hostname, employé avant) échouait sur un nom donnant ::1 avant
 * 127.0.0.1 quand le serveur n'écoute qu'en IPv4. */
static evutil_socket_t smtp_tcp(const char *host, unsigned port)
{
	char ps[8];
	snprintf(ps, sizeof ps, "%u", port);
	struct addrinfo hints = {.ai_socktype = SOCK_STREAM}, *res = nullptr;
	if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) {
		mh_warn("courriel non envoyé : nom de serveur introuvable, voir SMTP_URL et le DNS de la machine" VOIR_DOC);
		return -1;
	}
	evutil_socket_t fd = -1;
	int cause = 0;
	for (const struct addrinfo *a = res; a && fd < 0; a = a->ai_next) {
		fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
		cause = errno;
		if (fd < 0)
			break;
		if (evutil_make_socket_nonblocking(fd) != 0) {
			evutil_closesocket(fd);
			fd = -1;
			break;
		}
		int r = connect(fd, a->ai_addr, a->ai_addrlen);
		cause = errno;
		if (r != 0 && cause == EINPROGRESS) {
			struct pollfd p = {.fd = fd, .events = POLLOUT};
			int k, so = 0;
			socklen_t sl = sizeof so;
			do
				k = poll(&p, 1, 10000);
			while (k < 0 && errno == EINTR);
			if (k == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &sl) == 0 && so == 0)
				r = 0;
			cause = so ? so : ETIMEDOUT;
		}
		if (r != 0) {
			evutil_closesocket(fd);
			fd = -1;
		}
	}
	freeaddrinfo(res);
	if (fd >= 0) {
		int one = 1;
		(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	} else {
		mh_warn("courriel non envoyé : connexion impossible au serveur de SMTP_URL (%s)" VOIR_DOC,
			cause == ECONNREFUSED ? "refusée" : cause == ETIMEDOUT ? "sans réponse" : strerror(cause));
	}
	return fd;
}

static int envoyer(const mh_config *cfg, const char *to_addr, const char *subject, const char *body,
		   bool utf8, mh_mail_refus *refus)
{
	if (refus)
		*refus = MH_MAIL_AUTRE;
	if (!cfg->smtp_url || !cfg->smtp_from)
		return 1;
	smtp_url_t u;
	if (smtp_url(cfg->smtp_url, &u) != 0) {
		mh_wipe(&u, sizeof u);
		mh_warn("courriel : SMTP_URL illisible (forme non reprise par le hub C)");
		return -1;
	}
	mh_mailbox from, to;
	if (mh_mailbox_parse(cfg->smtp_from, strlen(cfg->smtp_from), &from) != 0) {
		mh_wipe(&u, sizeof u);
		mh_warn("courriel : SMTP_FROM illisible pour le hub C");
		return -1;
	}
	if (mh_mailbox_parse(to_addr, strlen(to_addr), &to) != 0) {
		mh_wipe(&u, sizeof u);
		mh_mailbox_free(&from);
		mh_warn("courriel : adresse du destinataire illisible pour le hub C");
		return -1;
	}
	mh_buf msg, data;
	mh_buf_init(&msg, 0);
	mh_buf_init(&data, 0);
	int rc = -1;
	smtp_conn sc = {0};
	sc.u = &u;
	mh_buf_init(&sc.cur, 2 * SMTP_MAX_RESPONSE_BYTES);
	mh_buf_init(&sc.text, 2 * SMTP_MAX_RESPONSE_BYTES);
	/* Déclarer le jeu de caractères des nouvelles notifications. Les envois historiques
	 * conservent leur représentation octet par octet. */
	if (utf8)
		mh_buf_puts(&msg, "Content-Type: text/plain; charset=UTF-8\r\n");
	if (mh_mail_build(&from, &to, subject, strlen(subject), body, strlen(body), time(nullptr), &msg) != 0)
		goto out;
	/* ClientCodec (lettre 0.11.26) : point doublé en tête de ligne, une ligne commençant aussi
	 * après un CR ou un LF nu ; puis terminator() : « .\r\n » après un CRLF, sinon « \r\n.\r\n ». */
	enum { MIDDLE, STARTING, AFTER_BARE_LF, START } st = START;
	for (size_t i = 0; i < msg.len; i++) {
		char b = msg.data[i];
		if (b == '.' && st != MIDDLE)
			mh_buf_putc(&data, '.');
		mh_buf_putc(&data, b);
		st = b == '\r' ? STARTING : b == '\n' ? (st == STARTING ? START : AFTER_BARE_LF) : MIDDLE;
	}
	mh_buf_puts(&data, st == START ? ".\r\n" : "\r\n.\r\n");
	if (mh_buf_failed(&data))
		goto out;
	snprintf(sc.cmd[0], sizeof sc.cmd[0], "MAIL FROM:<%s>\r\n", from.email);
	snprintf(sc.cmd[1], sizeof sc.cmd[1], "RCPT TO:<%s>\r\n", to.email);
	snprintf(sc.cmd[2], sizeof sc.cmd[2], "DATA\r\n");
	sc.data = &data;
	sc.base = event_base_new();
	if (!sc.base)
		goto out;
	struct timeval tv = {10, 0};
	/* Connexion TCP d'abord (toutes les adresses dans l'ordre, voir smtp_tcp), puis la
	 * bufferevent sur la prise connectée (TLS d'emblée : négociation lancée aussitôt). */
	evutil_socket_t fd = smtp_tcp(u.host, u.port);
	if (fd < 0)
		goto out;
	if (u.tls == TLS_WRAPPER) {
		if (start_tls(&sc, nullptr, false, fd) != 0) {
			evutil_closesocket(fd);
			goto out;
		}
	} else {
		sc.bev = bufferevent_socket_new(sc.base, fd, BEV_OPT_CLOSE_ON_FREE);
		if (!sc.bev) {
			evutil_closesocket(fd);
			goto out;
		}
		bufferevent_setcb(sc.bev, smtp_read, smtp_written, smtp_event, &sc);
		if (bufferevent_set_timeouts(sc.bev, &tv, &tv) != 0 ||
		    bufferevent_enable(sc.bev, EV_READ | EV_WRITE) != 0)
			goto out;
	}
	event_base_dispatch(sc.base);
	rc = sc.ok ? 0 : -1;
	if (refus)
		*refus = sc.refus;
out:
	if (sc.bev)
		bufferevent_free(sc.bev);
	if (sc.ctx)
		SSL_CTX_free(sc.ctx);
	if (sc.base)
		event_base_free(sc.base);
	mh_buf_free(&sc.cur);
	mh_buf_free(&sc.text);
	free(sc.off);
	free(sc.len);
	mh_buf_free(&msg);
	mh_buf_free(&data);
	mh_mailbox_free(&from);
	mh_mailbox_free(&to);
	mh_wipe(&u, sizeof u);
	return rc;
}

int mh_mail_send(const mh_config *cfg, const char *to_addr, const char *subject, const char *body)
{
	return envoyer(cfg, to_addr, subject, body, false, nullptr);
}

int mh_mail_alerte(const mh_config *cfg, const char *to_addr, const char *subject, const char *body,
		   mh_mail_refus *refus)
{
	return envoyer(cfg, to_addr, subject, body, true, refus);
}
