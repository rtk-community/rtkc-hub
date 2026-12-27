/*
 * Client de l'API d'administration du caster (crates/hub/src/mapi.rs), en HTTP clair sur le
 * réseau interne, par le client HTTP de libevent (evhttp) : comme reqwest dans le Rust, délai
 * total de 10 s, réponse UTF-8 bornée à 8 Mio (64 Mio pour la collecte /net), pas de redirection, pas de mandataire,
 * user-agent « RtkcHub/<version> ». Le mot de passe n'apparaît jamais dans un journal ni
 * dans un message d'erreur.
 *
 *   GET  /adm/api/v1/<quoi>?user=…&password=…
 *   POST /adm/api/v1/<quoi>  (formulaire user=…&password=…[&id=…])
 *
 * Chaque appel a sa propre boucle libevent (event_base), tournée dans le fil de travail de la
 * requête jusqu'à la réponse : le code de la route reste séquentiel.
 */
#include "mapi.h"

#include <event2/buffer.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "b64.h"
#include "http.h"
#include "json.h"
#include "text.h"

#include "mh_common.h"

#define MAPI_TIMEOUT_S 10
#define MAPI_MAX_BYTES ((size_t)8 * 1024 * 1024)
#define MAPI_NET_MAX_BYTES ((size_t)64 * 1024 * 1024) /* API_CORPS_MAX du caster */
#define MAPI_NET_MAX_SESSIONS 131072 /* le double de la limite de fichiers du caster (65 536) */

typedef struct {
	int status;
	mh_buf *body;
	size_t limite;
	bool echec;
	struct event_base *base;
} answer;

static void done(struct evhttp_request *req, void *arg)
{
	answer *a = arg;
	/* Fin de l'échange : la boucle s'arrête (sans attendre la fermeture de la connexion). */
	event_base_loopbreak(a->base);
	if (!req || evhttp_request_get_response_code(req) == 0) {
		a->status = -1;
		return;
	}
	a->status = evhttp_request_get_response_code(req);
	struct evbuffer *in = evhttp_request_get_input_buffer(req);
	size_t n = evbuffer_get_length(in);
	if (n > a->limite) {
		a->echec = true;
		return;
	}
	if (a->body && n) {
		unsigned char *p = evbuffer_pullup(in, -1);
		if (p)
			mh_buf_put(a->body, p, n);
		else
			a->echec = true;
	}
}

static int httpc_borne(const char *host, uint16_t port, bool post, const char *uri, const char *form,
		       size_t form_len, const char *authorization, int *status, mh_buf *body, size_t limite)
{
	int rc = -1;
	*status = 0;
	struct event_base *base = event_base_new();
	struct evhttp_connection *cn = nullptr;
	if (!base)
		return -1;
	/* Résolution sans evdns : getaddrinfo, comme reqwest (résolveur du système). */
	cn = evhttp_connection_base_new(base, nullptr, host, port);
	if (!cn)
		goto out;
	evhttp_connection_set_timeout(cn, MAPI_TIMEOUT_S);
	evhttp_connection_set_retries(cn, 0);
	evhttp_connection_set_max_body_size(cn, (ev_ssize_t)limite);
	evhttp_connection_set_max_headers_size(cn, (ev_ssize_t)MH_HTTPC_MAX_HEAD);
	answer a = {.body = body, .limite = limite, .base = base};
	struct evhttp_request *req = evhttp_request_new(done, &a);
	if (!req)
		goto out;
	struct evkeyvalq *h = evhttp_request_get_output_headers(req);
	char hostport[300], ua[64];
	snprintf(hostport, sizeof hostport, "%s:%u", host, (unsigned)port);
	snprintf(ua, sizeof ua, "RtkcHub/%s", MH_VERSION);
	if (evhttp_add_header(h, "Host", hostport) || evhttp_add_header(h, "User-Agent", ua) ||
	    evhttp_add_header(h, "Accept", "*/*") ||
	    (authorization && evhttp_add_header(h, "Authorization", authorization)) ||
	    (post && (evhttp_add_header(h, "Content-Type", "application/x-www-form-urlencoded") ||
		      evbuffer_add(evhttp_request_get_output_buffer(req), form, form_len)))) {
		evhttp_request_free(req);
		goto out;
	}
	if (evhttp_make_request(cn, req, post ? EVHTTP_REQ_POST : EVHTTP_REQ_GET, uri) != 0)
		goto out; /* req libérée par libevent */
	event_base_dispatch(base);
	if (a.status <= 0 || a.echec || (body && mh_buf_failed(body)))
		goto out;
	*status = a.status;
	rc = 0;
out:
	if (cn)
		evhttp_connection_free(cn);
	event_base_free(base);
	return rc;
}

int mh_httpc_auth(const char *host, uint16_t port, bool post, const char *uri, const char *form,
		  size_t form_len, const char *authorization, int *status, mh_buf *body)
{
	return httpc_borne(host, port, post, uri, form, form_len, authorization, status, body, MAPI_MAX_BYTES);
}

int mh_httpc(const char *host, uint16_t port, bool post, const char *uri, const char *form,
	     size_t form_len, int *status, mh_buf *body)
{
	return mh_httpc_auth(host, port, post, uri, form, form_len, nullptr, status, body);
}

/* user=…&password=… (application/x-www-form-urlencoded, comme reqwest). */
static void credentials(const mh_config *cfg, mh_buf *b)
{
	mh_buf_puts(b, "user=");
	mh_form_encode(cfg->mapi_user, strlen(cfg->mapi_user), b);
	mh_buf_puts(b, "&password=");
	mh_form_encode(cfg->mapi_password, strlen(cfg->mapi_password), b);
}

/* Messages d'erreur du Rust (anyhow : to_string du premier niveau) : reqwest sans l'URL
 * (« error sending request »), statut (« mapi /reload : HTTP 404 Not Found »), taille, encodage. */
static int requete(const mh_config *cfg, bool post, const char *what, const char *extra, mh_buf *reponse,
		   char *err, size_t el)
{
	mh_buf uri, form;
	mh_buf_init(&uri, 64 * 1024);
	mh_buf_init(&form, 64 * 1024);
	mh_buf_putf(&uri, "/adm/api/v1/%s", what);
	if (post) {
		credentials(cfg, &form);
		if (extra)
			mh_buf_puts(&form, extra);
	} else {
		mh_buf_putc(&uri, '?');
		credentials(cfg, &uri);
	}
	int st = 0, rc = -1;
	int hr = -1;
	if (!mh_buf_failed(&uri) && !mh_buf_failed(&form))
		hr = httpc_borne(cfg->caster_host, cfg->caster_adm_port, post, uri.data,
				 form.data ? form.data : "", form.len, nullptr, &st, reponse, reponse->max);
	if (hr != 0) {
		snprintf(err, el, "error sending request");
	} else if (st < 200 || st >= 300) {
		const char *reason = mh_status_reason(st);
		snprintf(err, el, "mapi /%s : HTTP %d %s", what, st, reason ? reason : "<unknown status code>");
	} else if (mh_buf_failed(reponse)) {
		snprintf(err, el, "caster response too large");
	} else if (!mh_utf8_valid(reponse->data ? reponse->data : "", reponse->len)) {
		snprintf(err, el, "invalid caster response encoding");
	} else {
		rc = 0;
	}
	mh_wipe(uri.data ? uri.data : (char[1]){0}, uri.len);
	mh_wipe(form.data ? form.data : (char[1]){0}, form.len);
	mh_buf_free(&uri);
	mh_buf_free(&form);
	return rc;
}

static int call(const mh_config *cfg, bool post, const char *what, const char *extra, mh_buf *body,
		char *err, size_t el)
{
	mh_buf tmp;
	mh_buf_init(&tmp, MAPI_MAX_BYTES);
	int rc = requete(cfg, post, what, extra, &tmp, err, el);
	if (rc == 0 && body) {
		mh_buf_put(body, tmp.data ? tmp.data : "", tmp.len);
		if (mh_buf_failed(body))
			rc = -1;
	}
	mh_buf_free(&tmp);
	return rc;
}

int mh_mapi_get(const mh_config *cfg, const char *what, mh_buf *body)
{
	char e[200];
	return call(cfg, false, what, nullptr, body, e, sizeof e);
}

int mh_mapi_post_err(const mh_config *cfg, const char *what, const char *extra, mh_buf *body,
		     char *err, size_t el)
{
	return call(cfg, true, what, extra, body, err, el);
}

int mh_mapi_get_basic(const mh_config *cfg, const char *what, int *status, mh_buf *body)
{
	*status = 0;
	const char *u = cfg->mapi_user ? cfg->mapi_user : "", *p = cfg->mapi_password ? cfg->mapi_password : "";
	size_t lu = strlen(u), lp = strlen(p), n = lu + 1 + lp, k = 0;
	unsigned char *pair = malloc(n);
	char *auth = malloc(6 + 4 * ((n + 2) / 3) + 1); /* base64 avec remplissage « = » (RFC 7617) */
	char uri[256];
	int rc = -1;
	if (pair && auth && snprintf(uri, sizeof uri, "/adm/api/v1/%s", what) < (int)sizeof uri) {
		memcpy(pair, u, lu);
		pair[lu] = ':';
		memcpy(pair + lu + 1, p, lp);
		memcpy(auth, "Basic ", 6);
		k = 6 + mh_b64_encode(MH_B64_STD, pair, n, auth + 6);
		while ((k - 6) % 4)
			auth[k++] = '=';
		auth[k] = '\0';
		rc = mh_httpc_auth(cfg->caster_host, cfg->caster_adm_port, false, uri, "", 0, auth, status, body);
	}
	if (pair)
		mh_wipe(pair, n);
	if (auth)
		mh_wipe(auth, k);
	free(pair);
	free(auth);
	return rc;
}

/* ------------------------------------------------------------------ /net (Mapi::net) */

/* Schéma d'une structure #[derive(Deserialize)] lue depuis une valeur JSON : mêmes acceptations
 * que serde_json (objet, ou liste dans l'ordre des champs ; champs inconnus ignorés ; Option :
 * absent ou null ; #[serde(default)] : absent ; f64 accepte un entier). */
typedef enum { K_I64, K_I32, K_F64, K_BOOL, K_STR, K_STRUCT } kind;
struct sdesc;
typedef struct {
	const char *name;
	kind k;
	bool opt, dflt;
	const struct sdesc *sub;
} fdesc;
typedef struct sdesc {
	const fdesc *f;
	size_t n;
} sdesc;

static bool check(const json_t *v, const sdesc *s);

static bool check_field(const json_t *x, const fdesc *f)
{
	if (f->opt && json_is_null(x))
		return true;
	switch (f->k) {
	case K_I64:
		return json_is_integer(x);
	case K_I32:
		return json_is_integer(x) && json_integer_value(x) >= INT32_MIN &&
		       json_integer_value(x) <= INT32_MAX;
	case K_F64:
		return json_is_number(x);
	case K_BOOL:
		return json_is_boolean(x);
	case K_STR:
		return json_is_string(x);
	case K_STRUCT:
		return check(x, f->sub);
	}
	return false;
}

static bool check(const json_t *v, const sdesc *s)
{
	if (json_is_object(v)) {
		for (size_t i = 0; i < s->n; i++) {
			const json_t *x = json_object_get(v, s->f[i].name);
			if (!x) {
				if (!s->f[i].opt && !s->f[i].dflt)
					return false;
			} else if (!check_field(x, &s->f[i])) {
				return false;
			}
		}
		return true;
	}
	if (json_is_array(v)) {
		size_t n = json_array_size(v);
		if (n > s->n)
			return false;
		for (size_t i = 0; i < s->n; i++) {
			if (i < n) {
				if (!check_field(json_array_get(v, i), &s->f[i]))
					return false;
			} else if (!s->f[i].dflt) {
				return false;
			}
		}
		return true;
	}
	return false;
}

/* Champ i d'une structure validée (objet ou liste) ; nullptr si absent ou null. */
static const json_t *fld(const json_t *v, const sdesc *s, size_t i)
{
	const json_t *x = json_is_object(v) ? json_object_get(v, s->f[i].name)
					    : (i < json_array_size(v) ? json_array_get(v, i) : nullptr);
	return x && !json_is_null(x) ? x : nullptr;
}

static const fdesc TCP_F[] = {{"rtt", K_I64, true, false, nullptr}};
static const sdesc TCP = {TCP_F, 1};
static const fdesc POS_F[] = {{"lat", K_F64, false, false, nullptr}, {"lon", K_F64, false, false, nullptr}};
static const sdesc POS = {POS_F, 2};
static const fdesc GGA_F[] = {
	{"count", K_I64, false, true, nullptr},	 {"bad_count", K_I64, false, true, nullptr},
	{"date", K_STR, true, false, nullptr},	 {"utc", K_STR, true, false, nullptr},
	{"quality", K_I32, true, false, nullptr}, {"nsats", K_I32, true, false, nullptr},
	{"hdop", K_F64, true, false, nullptr},	 {"alt", K_F64, true, false, nullptr},
	{"diff_age", K_F64, true, false, nullptr}};
static const sdesc GGA = {GGA_F, 9};
static const fdesc VBS_F[] = {{"active", K_BOOL, false, true, nullptr},
			      {"attached_s", K_I64, true, false, nullptr},
			      {"retry_after_s", K_I64, true, false, nullptr}};
static const sdesc VBS = {VBS_F, 3};
enum {
	N_ID, N_TYPE, N_IP, N_PORT, N_RX, N_TX, N_MP, N_UA, N_USER, N_WILD, N_START, N_TCP, N_POS,
	N_SV, N_VMP, N_DIST, N_GGA, N_VBS, N_COUNT
};
static const fdesc NET_F[N_COUNT] = {
	{"id", K_I64, false, false, nullptr},
	{"type", K_STR, false, false, nullptr},
	{"ip", K_STR, true, false, nullptr},
	{"port", K_I32, true, false, nullptr},
	{"received_bytes", K_I64, false, true, nullptr},
	{"sent_bytes", K_I64, false, true, nullptr},
	{"mountpoint", K_STR, true, false, nullptr},
	{"user_agent", K_STR, true, false, nullptr},
	{"user", K_STR, true, true, nullptr},
	{"wildcard", K_BOOL, false, true, nullptr},
	{"start", K_STR, true, false, nullptr},
	{"tcp_info", K_STRUCT, true, false, &TCP},
	{"position", K_STRUCT, true, false, &POS},
	{"source_virtual", K_BOOL, true, false, nullptr},
	{"virtual_mountpoint", K_STR, true, false, nullptr},
	{"distance_km", K_F64, true, false, nullptr},
	{"gga", K_STRUCT, true, false, &GGA},
	{"vbs", K_STRUCT, true, false, &VBS}};
static const sdesc NET = {NET_F, N_COUNT};

static mh_ostr ostr(const json_t *x)
{
	return x ? (mh_ostr){json_string_value(x), json_string_length(x)} : (mh_ostr){nullptr, 0};
}

static int64_t i64_or(const json_t *x, int64_t d)
{
	return x ? (int64_t)json_integer_value(x) : d;
}

static void fill(const json_t *v, mh_cnet_session *s)
{
	*s = (mh_cnet_session){0};
	s->id = i64_or(fld(v, &NET, N_ID), 0);
	s->kind = ostr(fld(v, &NET, N_TYPE));
	s->ip = ostr(fld(v, &NET, N_IP));
	const json_t *x;
	if ((x = fld(v, &NET, N_PORT))) {
		s->has_port = true;
		s->port = (int32_t)json_integer_value(x);
	}
	s->received_bytes = i64_or(fld(v, &NET, N_RX), 0);
	s->sent_bytes = i64_or(fld(v, &NET, N_TX), 0);
	s->mountpoint = ostr(fld(v, &NET, N_MP));
	s->user_agent = ostr(fld(v, &NET, N_UA));
	s->user = ostr(fld(v, &NET, N_USER));
	s->wildcard = (x = fld(v, &NET, N_WILD)) && json_is_true(x);
	s->start = ostr(fld(v, &NET, N_START));
	if ((x = fld(v, &NET, N_TCP))) {
		s->has_tcp = true;
		const json_t *r = fld(x, &TCP, 0);
		if (r) {
			s->has_rtt = true;
			s->rtt = (int64_t)json_integer_value(r);
		}
	}
	if ((x = fld(v, &NET, N_POS))) {
		s->has_position = true;
		s->lat = json_number_value(fld(x, &POS, 0));
		s->lon = json_number_value(fld(x, &POS, 1));
	}
	if ((x = fld(v, &NET, N_SV))) {
		s->has_source_virtual = true;
		s->source_virtual = json_is_true(x);
	}
	s->virtual_mountpoint = ostr(fld(v, &NET, N_VMP));
	if ((x = fld(v, &NET, N_DIST))) {
		s->has_distance = true;
		s->distance_km = json_number_value(x);
	}
	if ((x = fld(v, &NET, N_GGA))) {
		s->has_gga = true;
		s->gga_count = i64_or(fld(x, &GGA, 0), 0);
		s->gga_bad_count = i64_or(fld(x, &GGA, 1), 0);
		s->gga_date = ostr(fld(x, &GGA, 2));
		s->gga_utc = ostr(fld(x, &GGA, 3));
		const json_t *y;
		if ((y = fld(x, &GGA, 4))) {
			s->has_quality = true;
			s->quality = (int32_t)json_integer_value(y);
		}
		if ((y = fld(x, &GGA, 5))) {
			s->has_nsats = true;
			s->nsats = (int32_t)json_integer_value(y);
		}
		if ((y = fld(x, &GGA, 6))) {
			s->has_hdop = true;
			s->hdop = json_number_value(y);
		}
		if ((y = fld(x, &GGA, 7))) {
			s->has_alt = true;
			s->alt = json_number_value(y);
		}
		if ((y = fld(x, &GGA, 8))) {
			s->has_diff_age = true;
			s->diff_age = json_number_value(y);
		}
	}
	if ((x = fld(v, &NET, N_VBS))) {
		s->has_vbs = true;
		const json_t *y = fld(x, &VBS, 0);
		s->vbs_active = y && json_is_true(y);
		if ((y = fld(x, &VBS, 1))) {
			s->has_attached_s = true;
			s->attached_s = (int64_t)json_integer_value(y);
		}
		if ((y = fld(x, &VBS, 2))) {
			s->has_retry_after_s = true;
			s->retry_after_s = (int64_t)json_integer_value(y);
		}
	}
}

/* Trier les références avant de remplir les sessions. Le rang initial départage
 * les identifiants égaux, même lorsque qsort n'est pas stable. */
typedef struct {
	int64_t id;
	size_t rang;
	const json_t *valeur;
} reference_session;

static int comparer_session(const void *a, const void *b)
{
#ifdef MH_ESSAI_TRI
	extern size_t comparaisons_tri;
	comparaisons_tri++;
#endif
	const reference_session *x = a, *y = b;
	if (x->id != y->id)
		return (x->id > y->id) - (x->id < y->id);
	return (x->rang > y->rang) - (x->rang < y->rang);
}

/* Compte les membres de l'objet avant de construire l'arbre JSON : c'est l'arbre qui prend la
 * mémoire (près de 1 Gio pour un million de petites sessions). */
static bool trop_de_sessions(const char *s, size_t n)
{
	size_t niveau = 0, virgules = 0;
	for (size_t i = 0; i < n; i++)
		switch (s[i]) {
		case '"':
			while (++i < n && s[i] != '"')
				i += s[i] == '\\';
			break;
		case '{':
		case '[': niveau++; break;
		case '}':
		case ']': niveau -= niveau > 0; break;
		case ',':
			if (niveau == 1 && ++virgules >= MAPI_NET_MAX_SESSIONS)
				return true;
			break;
		default: break;
		}
	return false;
}

int mh_cnet_parse(const char *s, size_t n, mh_cnet *out)
{
	*out = (mh_cnet){0};
	if (trop_de_sessions(s, n))
		return -1;
	json_t *root = mh_json_parse_serde(s, n);
	if (!root || !json_is_object(root)) {
		json_decref(root);
		return -1;
	}
	size_t cnt = json_object_size(root);
	reference_session *ordre = cnt ? calloc(cnt, sizeof *ordre) : nullptr;
	if (cnt && !ordre)
		goto erreur;
	const char *k;
	json_t *x;
	size_t i = 0;
	json_object_foreach(root, k, x)
	{
		if (!check(x, &NET))
			goto erreur;
		ordre[i] = (reference_session){i64_or(fld(x, &NET, N_ID), 0), i, x};
		i++;
	}
	if (cnt > 1)
		qsort(ordre, cnt, sizeof *ordre, comparer_session);
	mh_cnet_session *v = cnt ? calloc(cnt, sizeof *v) : nullptr;
	if (cnt && !v)
		goto erreur;
	for (i = 0; i < cnt; i++)
		fill(ordre[i].valeur, &v[i]);
	free(ordre);
	*out = (mh_cnet){root, v, cnt};
	return 0;
erreur:
	free(ordre);
	json_decref(root);
	return -1;
}

void mh_cnet_free(mh_cnet *net)
{
	free(net->v);
	json_decref(net->root);
	*net = (mh_cnet){0};
}

int mh_mapi_net(const mh_config *cfg, mh_cnet *out, char *err, size_t el)
{
	*out = (mh_cnet){0};
	mh_buf b;
	/* Même plafond pour libevent et le tampon, sans recopier une seconde fois le corps. */
	mh_buf_init(&b, MAPI_NET_MAX_BYTES);
	int rc = requete(cfg, false, "net", nullptr, &b, err, el);
	if (rc == 0 && mh_cnet_parse(b.data ? b.data : "", b.len, out) != 0) {
		snprintf(err, el, "invalid caster /net response");
		rc = -1;
	}
	mh_buf_free(&b);
	return rc;
}

int mh_mapi_drop(const mh_config *cfg, int64_t id, json_t **out, char *err, size_t el)
{
	if (out)
		*out = nullptr;
	char extra[40];
	snprintf(extra, sizeof extra, "&id=%" PRId64, id);
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = call(cfg, true, "drop", extra, &b, err, el);
	if (rc == 0) {
		json_t *v = mh_json_parse_serde(b.data ? b.data : "", b.len);
		if (!v) {
			snprintf(err, el, "invalid caster JSON response");
			rc = -1;
		} else if (out) {
			*out = v;
			v = nullptr;
		}
		json_decref(v);
	}
	mh_buf_free(&b);
	return rc;
}

/* ------------------------------------------------------------------ /sourcetables, /rtcm */

static const fdesc STE_F[] = {{"str", K_STR, false, false, nullptr},
			      {"lat", K_F64, false, false, nullptr},
			      {"lon", K_F64, false, false, nullptr},
			      {"virtual", K_BOOL, false, true, nullptr}};
static const sdesc STE = {STE_F, 4};

static int key_cmp(const void *a, const void *b)
{
	const char *x = *(const char *const *)a, *y = *(const char *const *)b;
	return strcmp(x, y);
}

/* Clés d'un objet triées (BTreeMap de serde_json, HashMap trié ensuite par le Rust) ; nullptr si
 * vide ou mémoire. Les clés pointent dans l'objet. */
static const char **sorted_keys(const json_t *o, size_t *n)
{
	*n = json_object_size(o);
	if (!*n)
		return nullptr;
	const char **k = calloc(*n, sizeof *k);
	if (!k)
		return nullptr;
	size_t i = 0;
	const char *key;
	json_t *x;
	json_object_foreach((json_t *)o, key, x) k[i++] = key;
	qsort(k, *n, sizeof *k, key_cmp);
	return k;
}

/* from_value::<Sourcetable> : host (texte), port (i64), mountpoints (objet d'entrées, défaut
 * vide) ; objet ou liste. */
static bool sourcetable_ok(const json_t *t, const json_t **host, const json_t **mps)
{
	const json_t *port;
	if (json_is_object(t)) {
		*host = json_object_get(t, "host");
		port = json_object_get(t, "port");
		*mps = json_object_get(t, "mountpoints");
	} else if (json_is_array(t) && json_array_size(t) >= 2 && json_array_size(t) <= 3) {
		*host = json_array_get(t, 0);
		port = json_array_get(t, 1);
		*mps = json_array_get(t, 2);
	} else {
		return false;
	}
	if (!*host || !json_is_string(*host) || !port || !json_is_integer(port))
		return false;
	if (!*mps)
		return true;
	if (!json_is_object(*mps))
		return false;
	const char *k;
	json_t *e;
	json_object_foreach((json_t *)*mps, k, e) if (!check(e, &STE)) return false;
	return true;
}

int mh_sourcetables_parse(const char *s, size_t n, mh_sourcetables *out)
{
	*out = (mh_sourcetables){0};
	json_t *root = mh_json_parse_serde(s, n);
	if (!root)
		return -1;
	/* tables : tableau, ou valeurs d'un objet (ordre des clés) ; sinon aucune */
	size_t nt = 0;
	const json_t **tables = nullptr;
	const char **tk = nullptr;
	if (json_is_array(root)) {
		nt = json_array_size(root);
		tables = nt ? calloc(nt, sizeof *tables) : nullptr;
		for (size_t i = 0; tables && i < nt; i++)
			tables[i] = json_array_get(root, i);
	} else if (json_is_object(root)) {
		tk = sorted_keys(root, &nt);
		tables = nt ? calloc(nt, sizeof *tables) : nullptr;
		for (size_t i = 0; tables && tk && i < nt; i++)
			tables[i] = json_object_get(root, tk[i]);
	}
	free(tk);
	if (nt && !tables) {
		json_decref(root);
		return -1;
	}
	size_t total = 0;
	for (size_t i = 0; i < nt; i++) {
		const json_t *h, *m;
		if (sourcetable_ok(tables[i], &h, &m) && m)
			total += json_object_size(m);
	}
	mh_st_entry *v = total ? calloc(total, sizeof *v) : nullptr;
	if (total && !v) {
		free(tables);
		json_decref(root);
		return -1;
	}
	size_t k = 0;
	for (size_t i = 0; i < nt; i++) {
		const json_t *h, *m;
		if (!sourcetable_ok(tables[i], &h, &m) || !m)
			continue;
		size_t nk;
		const char **keys = sorted_keys(m, &nk);
		for (size_t j = 0; keys && j < nk; j++) {
			const json_t *e = json_object_get(m, keys[j]);
			mh_st_entry *x = &v[k++];
			x->host = ostr(h);
			x->name = (mh_ostr){keys[j], strlen(keys[j])};
			x->str = ostr(fld(e, &STE, 0));
			x->lat = json_number_value(fld(e, &STE, 1));
			x->lon = json_number_value(fld(e, &STE, 2));
			const json_t *vi = fld(e, &STE, 3);
			x->is_virtual = vi && json_is_true(vi);
		}
		free(keys);
	}
	free(tables);
	*out = (mh_sourcetables){root, v, k};
	return 0;
}

void mh_sourcetables_free(mh_sourcetables *t)
{
	free(t->v);
	json_decref(t->root);
	*t = (mh_sourcetables){0};
}

int mh_mapi_sourcetables(const mh_config *cfg, mh_sourcetables *out, char *err, size_t el)
{
	*out = (mh_sourcetables){0};
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = call(cfg, false, "sourcetables", nullptr, &b, err, el);
	if (rc == 0 && mh_sourcetables_parse(b.data ? b.data : "", b.len, out) != 0) {
		snprintf(err, el, "invalid caster /sourcetables response");
		rc = -1;
	}
	mh_buf_free(&b);
	return rc;
}

static const fdesc RPOS_F[] = {{"x", K_I64, false, false, nullptr},	{"y", K_I64, false, false, nullptr},
			       {"z", K_I64, false, false, nullptr},	{"lat", K_F64, true, false, nullptr},
			       {"lon", K_F64, true, false, nullptr},	{"alt", K_F64, true, false, nullptr},
			       {"date", K_STR, true, false, nullptr}};
static const sdesc RPOS = {RPOS_F, 7};
static const fdesc RTCM_F[] = {{"types", K_STR, true, false, nullptr},
			       {"pos", K_STRUCT, true, false, &RPOS},
			       {"msg_counts", K_I64, true, false, nullptr}, /* HashMap : vérifié à part */
			       {"last_1005_age_s", K_F64, true, false, nullptr},
			       {"last_packet_age_s", K_F64, true, false, nullptr}};
static const sdesc RTCM_S = {RTCM_F, 5};

/* RtcmInfo : msg_counts est un Option<HashMap<String, i64>> (objet d'entiers). */
static bool rtcm_ok(const json_t *v)
{
	const json_t *mc = json_is_object(v) ? json_object_get(v, "msg_counts")
					     : (json_is_array(v) ? json_array_get(v, 2) : nullptr);
	fdesc f[5];
	memcpy(f, RTCM_F, sizeof f);
	f[2].k = K_STR; /* neutralisé : contrôlé ci-dessous */
	f[2].opt = true;
	sdesc s = {f, 5};
	json_t *tmp = nullptr;
	if (mc && !json_is_null(mc)) {
		if (!json_is_object(mc))
			return false;
		const char *k;
		json_t *x;
		json_object_foreach((json_t *)mc, k, x) if (!json_is_integer(x)) return false;
		/* contrôle des autres champs sans msg_counts */
		tmp = json_deep_copy(v);
		if (!tmp)
			return false;
		if (json_is_object(tmp))
			json_object_del(tmp, "msg_counts");
		else
			json_array_set_new(tmp, 2, json_null());
		v = tmp;
	}
	bool ok = check(v, &s);
	json_decref(tmp);
	return ok;
}

int mh_rtcm_parse(const char *s, size_t n, mh_rtcm *out)
{
	*out = (mh_rtcm){0};
	size_t a, l;
	mh_trim_unicode(s, n, &a, &l);
	if (l == 4 && !memcmp(s + a, "null", 4))
		return 0;
	json_t *root = mh_json_parse_serde(s, n);
	if (!root || !json_is_object(root)) {
		json_decref(root);
		return -1;
	}
	size_t cnt = json_object_size(root), k = 0;
	mh_rtcm_pos *v = cnt ? calloc(cnt, sizeof *v) : nullptr;
	if (cnt && !v) {
		json_decref(root);
		return -1;
	}
	const char *key;
	json_t *x;
	json_object_foreach(root, key, x)
	{
		if (!rtcm_ok(x)) {
			free(v);
			json_decref(root);
			return -1;
		}
		const json_t *p = fld(x, &RTCM_S, 1);
		if (!p)
			continue;
		v[k++] = (mh_rtcm_pos){{key, strlen(key)},
				       (int64_t)json_integer_value(fld(p, &RPOS, 0)),
				       (int64_t)json_integer_value(fld(p, &RPOS, 1)),
				       (int64_t)json_integer_value(fld(p, &RPOS, 2))};
	}
	*out = (mh_rtcm){root, v, k};
	return 0;
}

void mh_rtcm_free(mh_rtcm *r)
{
	free(r->v);
	json_decref(r->root);
	*r = (mh_rtcm){0};
}

int mh_mapi_rtcm(const mh_config *cfg, mh_rtcm *out, char *err, size_t el)
{
	*out = (mh_rtcm){0};
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = call(cfg, false, "rtcm", nullptr, &b, err, el);
	if (rc == 0 && mh_rtcm_parse(b.data ? b.data : "", b.len, out) != 0) {
		snprintf(err, el, "invalid caster /rtcm response");
		rc = -1;
	}
	mh_buf_free(&b);
	return rc;
}

bool mh_ostr_eq(mh_ostr a, const char *s, size_t n)
{
	return a.p && a.n == n && !memcmp(a.p, s, n);
}
