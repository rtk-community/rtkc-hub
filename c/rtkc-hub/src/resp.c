/*
 * Réponses HTTP et formats d'erreur du hub (error.rs : ApiError ; api/station.rs : StationError).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "app.h"
#include "disque_separe.h"
#include "log.h"
#include "mh_auth.h"

#include "json.h"

#include "mh_common.h"

void mh_resp_init(mh_resp *r)
{
	r->status = 200;
	mh_buf_init(&r->headers, 256 * 1024);
	mh_buf_init(&r->body, MH_RESP_BODY_MAX);
	r->body_ref = nullptr;
	r->body_ref_len = 0;
	r->piece = nullptr;
	r->taille_piece = 0;
	r->close = false;
	r->bad_header = false;
}

void mh_resp_free(mh_resp *r)
{
	if (r->piece)
		fclose(r->piece);
	mh_buf_free(&r->headers);
	mh_buf_free(&r->body);
}

static bool header_value_ok(const char *v)
{
	for (; *v; v++)
		if ((unsigned char)*v < 0x20 && *v != '\t')
			return false;
	return true;
}

void mh_resp_header(mh_resp *r, const char *name, const char *value)
{
	/* Une valeur avec retour à la ligne forgerait un en-tête : refusée (HeaderValue::from_str),
	 * et la réponse entière avec (erreur collante, 500 à l'envoi). */
	if (!header_value_ok(name) || !header_value_ok(value)) {
		r->bad_header = true;
		return;
	}
	mh_buf_putf(&r->headers, "%s: %s\r\n", name, value);
}

bool mh_resp_has_header(const mh_resp *r, const char *name)
{
	size_t n = strlen(name);
	const char *p = r->headers.data;
	if (!p)
		return false;
	while (*p) {
		if (!strncasecmp(p, name, n) && p[n] == ':')
			return true;
		const char *e = strstr(p, "\r\n");
		if (!e)
			break;
		p = e + 2;
	}
	return false;
}

/* ai_contexte.c ; faible : absent des autres programmes qui lient ce fichier. */
int mh_agent_proteger(json_t *v) __attribute__((weak));

void mh_resp_json(mh_ctx *c, int status, json_t *v)
{
	/* Compte IA : rien de personnel ne sort ; sans protection possible, aucune réponse. */
	if (v && c->agent && (!mh_agent_proteger || mh_agent_proteger(v) != 0)) {
		json_decref(v);
		v = nullptr;
	}
	mh_resp *r = &c->resp;
	r->status = status;
	r->body_ref = nullptr;
	r->body_ref_len = 0;
	mh_buf_reset(&r->body);
	int rc = v ? mh_json_dump(v, &r->body) : -1;
	json_decref(v);
	if (rc != 0) {
		mh_buf_reset(&r->body);
		mh_error("réponse JSON impossible à écrire (mémoire)");
		r->status = 500;
		return;
	}
	if (!mh_resp_has_header(r, "content-type"))
		mh_resp_header(r, "content-type", "application/json");
}

void mh_resp_text(mh_ctx *c, int status, const char *ct, const char *body, size_t n)
{
	c->resp.status = status;
	if (ct)
		mh_resp_header(&c->resp, "content-type", ct);
	c->resp.body_ref = nullptr;
	c->resp.body_ref_len = 0;
	mh_buf_reset(&c->resp.body);
	mh_buf_put(&c->resp.body, body, n);
}

void mh_resp_static(mh_ctx *c, int status, const char *ct, const char *body, size_t n)
{
	c->resp.status = status;
	if (ct)
		mh_resp_header(&c->resp, "content-type", ct);
	mh_buf_reset(&c->resp.body);
	c->resp.body_ref = n ? body : nullptr;
	c->resp.body_ref_len = n ? n : 0;
}

const char *mh_status_reason(int s)
{
	switch (s) {
	case 100: return "Continue";
	case 101: return "Switching Protocols";
	case 102: return "Processing";
	case 103: return "Early Hints";
	case 200: return "OK";
	case 201: return "Created";
	case 202: return "Accepted";
	case 203: return "Non Authoritative Information";
	case 204: return "No Content";
	case 205: return "Reset Content";
	case 206: return "Partial Content";
	case 207: return "Multi-Status";
	case 208: return "Already Reported";
	case 226: return "IM Used";
	case 300: return "Multiple Choices";
	case 301: return "Moved Permanently";
	case 302: return "Found";
	case 303: return "See Other";
	case 304: return "Not Modified";
	case 305: return "Use Proxy";
	case 307: return "Temporary Redirect";
	case 308: return "Permanent Redirect";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 402: return "Payment Required";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 406: return "Not Acceptable";
	case 407: return "Proxy Authentication Required";
	case 408: return "Request Timeout";
	case 409: return "Conflict";
	case 410: return "Gone";
	case 411: return "Length Required";
	case 412: return "Precondition Failed";
	case 413: return "Payload Too Large";
	case 414: return "URI Too Long";
	case 415: return "Unsupported Media Type";
	case 416: return "Range Not Satisfiable";
	case 417: return "Expectation Failed";
	case 418: return "I'm a teapot";
	case 421: return "Misdirected Request";
	case 422: return "Unprocessable Entity";
	case 423: return "Locked";
	case 424: return "Failed Dependency";
	case 425: return "Too Early";
	case 426: return "Upgrade Required";
	case 428: return "Precondition Required";
	case 429: return "Too Many Requests";
	case 431: return "Request Header Fields Too Large";
	case 451: return "Unavailable For Legal Reasons";
	case 500: return "Internal Server Error";
	case 501: return "Not Implemented";
	case 502: return "Bad Gateway";
	case 503: return "Service Unavailable";
	case 504: return "Gateway Timeout";
	case 505: return "HTTP Version Not Supported";
	case 506: return "Variant Also Negotiates";
	case 507: return "Insufficient Storage";
	case 508: return "Loop Detected";
	case 510: return "Not Extended";
	case 511: return "Network Authentication Required";
	default: return "";
	}
}

int mh_resp_serialize(const mh_resp *r, int minor, bool head_only, bool keep_alive, bool ka_header,
		      bool close_header, mh_buf *out)
{
	const char *ref;
	size_t rl;
	if (mh_resp_serialize_ref(r, minor, head_only, keep_alive, ka_header, close_header, out, &ref, &rl) != 0)
		return -1;
	if (rl)
		mh_buf_put(out, ref, rl);
	return mh_buf_failed(out) ? -1 : 0;
}

int mh_resp_serialize_ref(const mh_resp *r, int minor, bool head_only, bool keep_alive, bool ka_header,
			  bool close_header, mh_buf *out, const char **ref, size_t *ref_len)
{
	*ref = nullptr;
	*ref_len = 0;
	size_t blen = r->piece ? r->taille_piece : r->body_ref ? r->body_ref_len : r->body.len;
	char date[64];
	time_t now = time(nullptr);
	struct tm tm;
	gmtime_r(&now, &tm);
	strftime(date, sizeof date, "%a, %d %b %Y %H:%M:%S GMT", &tm);
	/* Réponse dont un en-tête ou le corps n'a pas pu s'écrire : refusée (500 par l'appelant). */
	if (mh_buf_failed(&r->headers) || mh_buf_failed(&r->body) || r->bad_header)
		return -1;
	mh_buf_putf(out, "HTTP/1.%d %d %s\r\n", minor == 0 ? 0 : 1, r->status,
		    mh_status_reason(r->status));
	if (r->headers.len)
		mh_buf_put(out, r->headers.data, r->headers.len);
	/* Comme hyper : pas de content-length pour 1xx et 204. */
	if (!(r->status == 204 || (r->status >= 100 && r->status < 200)))
		mh_buf_putf(out, "content-length: %zu\r\n", blen);
	if (!keep_alive && close_header)
		mh_buf_puts(out, "connection: close\r\n");
	else if (ka_header)
		mh_buf_puts(out, "connection: keep-alive\r\n");
	mh_buf_putf(out, "date: %s\r\n\r\n", date);
	if (!head_only && r->body_ref) {
		*ref = r->body_ref;
		*ref_len = r->body_ref_len;
	} else if (!head_only && r->body.len) {
		mh_buf_put(out, r->body.data, r->body.len);
	}
	return mh_buf_failed(out) ? -1 : 0;
}

static void request_id(char out[27])
{
	if (mh_random_token(out, 26) != 0)
		memcpy(out, "00000000000000000000000000", 27);
}

void mh_station_reply(mh_ctx *c, int status, json_t *v)
{
	char rid[27];
	request_id(rid);
	mh_resp_json(c, status, v);
	if (c->resp.status != status)
		return;
	mh_resp_header(&c->resp, "cache-control", "no-store");
	mh_resp_header(&c->resp, "api-version", "1.0");
	mh_resp_header(&c->resp, "x-request-id", rid);
}

void mh_station_error(mh_ctx *c, int status, const char *code, const char *msg, long retry_after)
{
	char rid[27];
	request_id(rid);
	mh_resp *r = &c->resp;
	mh_buf_reset(&r->headers);
	mh_resp_header(r, "content-type", "application/json");
	mh_resp_header(r, "api-version", "1.0");
	mh_resp_header(r, "cache-control", "no-store");
	mh_resp_header(r, "x-request-id", rid);
	if (retry_after >= 0) {
		char s[32];
		snprintf(s, sizeof s, "%ld", retry_after);
		mh_resp_header(r, "retry-after", s);
	}
	json_t *b = json_pack("{s:s, s:s, s:b, s:o, s:s}", "error", msg, "code", code, "retryable",
			      retry_after >= 0, "retry_after_s",
			      retry_after >= 0 ? json_integer(retry_after) : json_null(), "request_id", rid);
	mh_resp_json(c, status, b);
}

/* Message de `msg_len` octets (octets nuls compris, comme une String du Rust), ou chaîne C si
 * msg_len vaut SIZE_MAX. */
static void api_error(mh_ctx *c, mh_api_err e, const char *mcode, const char *msg, size_t msg_len, long retry);

void mh_api_error(mh_ctx *c, mh_api_err e, const char *mcode, const char *msg, long retry)
{
	api_error(c, e, mcode, msg, SIZE_MAX, retry);
}

void mh_api_error_n(mh_ctx *c, mh_api_err e, const char *msg, size_t n)
{
	api_error(c, e, nullptr, msg, n, 0);
}

static void api_error(mh_ctx *c, mh_api_err e, const char *mcode, const char *msg, size_t msg_len, long retry)
{
	int status;
	const char *code, *text;
	char buf[512];
	char *big = nullptr; /* message du caster plus long que buf (ligne d'en-tête NTRIP : 8 Kio) */
	bool retryable = false;
	long ra = -1;
	switch (e) {
	case MH_E_UNAUTHORIZED: status = 401; code = "unauthorized"; text = "authentification requise"; break;
	case MH_E_FORBIDDEN: status = 403; code = "forbidden"; text = "droits insuffisants"; break;
	case MH_E_NOT_FOUND: status = 404; code = "not_found"; text = "introuvable"; break;
	case MH_E_BAD_REQUEST: status = 400; code = mcode ? mcode : "bad_request"; text = msg; break;
	case MH_E_CONFLICT: status = 409; code = mcode ? mcode : "conflict"; text = msg; break;
	case MH_E_CASTER:
		status = 502;
		retryable = true;
		ra = 10;
		if (mcode) { /* il répond, mais refuse */
			code = mcode;
			text = msg;
			break;
		}
		code = "caster_unavailable";
		if (msg && strlen(msg) + 32 > sizeof buf && (big = malloc(strlen(msg) + 32)) != nullptr) {
			snprintf(big, strlen(msg) + 32, "caster injoignable : %s", msg);
			text = big;
		} else {
			snprintf(buf, sizeof buf, "caster injoignable : %s", msg ? msg : "");
			text = buf;
		}
		break;
	case MH_E_TOO_MANY:
		status = 429;
		code = "quota_exceeded";
		snprintf(buf, sizeof buf, "quota de requêtes atteint : réessayer dans %ld s", retry);
		text = buf;
		retryable = true;
		ra = retry;
		break;
	case MH_E_MFA:
		status = (mcode && !strcmp(mcode, "totp_required")) ? 401 : 403;
		code = mcode ? mcode : "mfa";
		text = msg;
		break;
	case MH_E_DISABLED: status = 403; code = "feature_disabled"; text = msg; break;
	case MH_E_DISQUE:
		status = 507;
		code = MH_RESERVE_CODE;
		text = MH_RESERVE_TEXTE;
		retryable = true;
		ra = MH_RESERVE_REESSAYER_S;
		break;
	case MH_E_SANS_DISQUE:
		status = 503;
		code = MH_ABSENT_CODE;
		text = MH_ABSENT_TEXTE;
		retryable = true;
		ra = MH_RESERVE_REESSAYER_S;
		break;
	case MH_E_INTERNAL:
	default:
		status = 500;
		code = "internal";
		text = "erreur interne";
		retryable = true;
		ra = 5;
		if (msg)
			mh_error("erreur interne : %s", msg);
		break;
	}
	char rid[27];
	request_id(rid);
	mh_resp *r = &c->resp;
	mh_buf_reset(&r->headers);
	mh_resp_header(r, "content-type", "application/json");
	mh_resp_header(r, "cache-control", "no-store");
	mh_resp_header(r, "x-request-id", rid);
	if (ra >= 0) {
		char s[32];
		snprintf(s, sizeof s, "%ld", ra);
		mh_resp_header(r, "retry-after", s);
	}
	/* Le message donné garde sa longueur ; les textes fixes et ceux écrits ici sont des chaînes C. */
	if (!text)
		text = "";
	size_t tl = text == msg && msg_len != SIZE_MAX ? msg_len : strlen(text);
	json_t *b = json_pack("{s:s%, s:s, s:b, s:o, s:s}", "error", text, tl, "code", code,
			      "retryable", retryable, "retry_after_s",
			      ra >= 0 ? json_integer(ra) : json_null(), "request_id", rid);
	if (b && (e == MH_E_DISQUE || e == MH_E_SANS_DISQUE))
		(void)json_object_set_new(b, "error_en",
					  json_string(e == MH_E_DISQUE ? MH_RESERVE_TEXTE_EN : MH_ABSENT_TEXTE_EN));
	free(big);
	mh_resp_json(c, status, b);
}

void mh_ctx_wait(mh_ctx *c, void *state, void (*free_fn)(void *), double delai_s)
{
	c->wait_state = state;
	c->wait_free = free_fn;
	c->wait_again_s = delai_s > 0 ? delai_s : 0.001;
}

bool mh_body_deferred(mh_ctx *c)
{
	if (!c->body_deferred)
		return false;
	c->body_wanted = true;
	return true;
}

void mh_ctx_free(mh_ctx *c)
{
	for (size_t i = 0; i < c->nparams; i++)
		mh_buf_free(&c->params[i].value);
	c->nparams = 0;
	mh_resp_free(&c->resp);
	for (size_t i = 0; i < c->ws_nowned; i++)
		free(c->ws_owned[i]);
	free(c->ws_owned);
	c->ws_owned = nullptr;
	c->ws_nowned = 0;
	free(c->rws);
	c->rws = nullptr;
}
