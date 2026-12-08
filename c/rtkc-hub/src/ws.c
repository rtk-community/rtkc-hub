/* WebSocket côté serveur : voir ws.h. */
#include "ws.h"

#include <openssl/evp.h>
#include <string.h>

#include "http.h"

#include "mh_common.h"

void mh_ws_accept(const char *key, size_t n, char out[29])
{
	static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	unsigned char d[EVP_MAX_MD_SIZE];
	unsigned dl = 0;
	EVP_MD_CTX *c = EVP_MD_CTX_new();
	bool ok = c && EVP_DigestInit_ex(c, EVP_sha1(), nullptr) == 1 && EVP_DigestUpdate(c, key, n) == 1 &&
		  EVP_DigestUpdate(c, GUID, sizeof GUID - 1) == 1 && EVP_DigestFinal_ex(c, d, &dl) == 1 && dl == 20;
	EVP_MD_CTX_free(c);
	if (!ok) {
		out[0] = '\0';
		return;
	}
	EVP_EncodeBlock((unsigned char *)out, d, 20);
	out[28] = '\0';
}

void mh_ws_reader_init(mh_ws_reader *r)
{
	mh_ws_reader_init_max(r, MH_WS_MAX);
}

void mh_ws_reader_init_max(mh_ws_reader *r, size_t max)
{
	mh_buf_init(&r->msg, max);
	r->frag = false;
	r->frag_text = false;
}

void mh_ws_reader_free(mh_ws_reader *r)
{
	mh_buf_free(&r->msg);
}

long mh_ws_read(mh_ws_reader *r, const unsigned char *b, size_t n, mh_ws_kind *kind, unsigned char ping[125],
		size_t *ping_len)
{
	*kind = MH_WS_NONE;
	*ping_len = 0;
	if (n < 2)
		return 0;
	bool fin = b[0] & 0x80;
	unsigned rsv = b[0] & 0x70, op = b[0] & 0x0f;
	bool masked = b[1] & 0x80;
	uint64_t len = b[1] & 0x7f;
	size_t h = 2;
	if (len == 126) {
		if (n < 4)
			return 0;
		len = (uint64_t)b[2] << 8 | b[3];
		h = 4;
	} else if (len == 127) {
		if (n < 10)
			return 0;
		len = 0;
		for (int i = 0; i < 8; i++)
			len = len << 8 | b[2 + i];
		h = 10;
	}
	/* tungstenite : taille de trame bornée avant de lire la charge ; le serveur exige des
	 * trames masquées. */
	if (len > MH_WS_MAX)
		return -1;
	if (!masked)
		return -1;
	if (n < h + 4)
		return 0;
	const unsigned char *mask = b + h;
	h += 4;
	if (n - h < len)
		return 0;
	size_t pl = (size_t)len;
	const unsigned char *p = b + h;
	if (rsv)
		return -1;
	if (op >= 8) { /* contrôle */
		if (!fin || pl > 125)
			return -1;
		if (op == 8) {
			*kind = MH_WS_CLOSE;
		} else if (op == 9) {
			for (size_t i = 0; i < pl; i++)
				ping[i] = p[i] ^ mask[i % 4];
			*ping_len = pl;
			*kind = MH_WS_PING;
		} else if (op != 10) {
			return -1; /* contrôle réservé */
		}
		return (long)(h + pl);
	}
	if (op != 0 && op != 1 && op != 2)
		return -1; /* données réservées */
	if (op == 0 && !r->frag)
		return -1; /* suite sans début */
	if (op != 0 && r->frag)
		return -1; /* nouveau message pendant un fragment */
	if (op != 0) {
		mh_buf_reset(&r->msg);
		r->frag_text = op == 1;
	}
	size_t start = r->msg.len;
	if (mh_buf_reserve(&r->msg, pl) != 0)
		return -1; /* message trop long */
	for (size_t i = 0; i < pl; i++)
		r->msg.data[start + i] = (char)(p[i] ^ mask[i % 4]);
	r->msg.len = start + pl;
	r->msg.data[r->msg.len] = '\0';
	if (!fin) {
		r->frag = true;
		return (long)(h + pl);
	}
	r->frag = false;
	if (r->frag_text && !mh_utf8_valid(r->msg.data, r->msg.len))
		return -1;
	*kind = r->frag_text ? MH_WS_TEXT : MH_WS_BINARY;
	return (long)(h + pl);
}

void mh_ws_frame(int opcode, const void *payload, size_t n, mh_buf *out)
{
	mh_buf_putc(out, (char)(0x80 | opcode));
	if (n < 126) {
		mh_buf_putc(out, (char)n);
	} else if (n <= 0xffff) {
		mh_buf_putc(out, 126);
		mh_buf_putc(out, (char)(n >> 8));
		mh_buf_putc(out, (char)n);
	} else {
		mh_buf_putc(out, 127);
		for (int i = 7; i >= 0; i--)
			mh_buf_putc(out, (char)((uint64_t)n >> (8 * i)));
	}
	mh_buf_put(out, payload, n);
}
