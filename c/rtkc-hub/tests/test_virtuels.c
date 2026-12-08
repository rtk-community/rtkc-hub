/*
 * Essais du relevé des points de montage virtuels du caster (virtuels.c, propre au hub C) :
 * noms échappés par octet, lecture du JSON de GET /adm/api/v1/virtual (contrat du caster C,
 * docs/contrats/admin-api.md § 6), bornes, réponses refusées, état gardé (404 : « absent »),
 * et requête réelle à un faux caster local (en-tête Authorization: Basic, rien dans l'adresse).
 */
#include <arpa/inet.h>
#include <event2/buffer.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <event2/thread.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "json.h"
#include "mapi.h"
#include "virtuels.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

/* Nom tel que le caster l'écrit (texte JSON entre guillemets) → nom décodé, ou nullptr si refusé. */
static char *name(const char *json_text)
{
	static char out[2048];
	json_error_t e;
	json_t *v = json_loads(json_text, JSON_DECODE_ANY | JSON_ALLOW_NUL, &e);
	if (!json_is_string(v)) {
		json_decref(v);
		return nullptr;
	}
	mh_buf b;
	mh_buf_init(&b, 4096);
	int r = mh_virt_name(json_string_value(v), json_string_length(v), &b);
	json_decref(v);
	if (r != 0 || b.len >= sizeof out) {
		mh_buf_free(&b);
		return nullptr;
	}
	memcpy(out, b.data ? b.data : "", b.len);
	out[b.len] = '\0';
	mh_buf_free(&b);
	return out;
}

static bool name_is(const char *json_text, const char *want)
{
	const char *g = name(json_text);
	return g && !strcmp(g, want);
}

static void noms(void)
{
	CHECK(name_is("\"BASE2\"", "BASE2"));
	CHECK(name_is("\"\"", ""));
	/* « été » en UTF-8, échappé octet par octet */
	CHECK(name_is("\"\\u00c3\\u00a9T\\u00c3\\u00a9\"", "\xc3\xa9T\xc3\xa9"));
	/* « € » (E2 82 AC) */
	CHECK(name_is("\"\\u00e2\\u0082\\u00ac\"", "\xe2\x82\xac"));
	/* guillemet et barre oblique inverse */
	CHECK(name_is("\"a\\u0022b\\u005cc\"", "a\"b\\c"));
	/* octet nul et caractères de contrôle → U+FFFD */
	CHECK(name_is("\"A\\u0000B\"", "A\xef\xbf\xbd" "B"));
	CHECK(name_is("\"\\u001b[31m\"", "\xef\xbf\xbd[31m"));
	CHECK(name_is("\"x\\u007f\"", "x\xef\xbf\xbd"));
	/* U+0085 (C2 85) : contrôle C1 → U+FFFD */
	CHECK(name_is("\"\\u00c2\\u0085\"", "\xef\xbf\xbd"));
	/* octet seul hors UTF-8 (Latin-1 « é ») → U+FFFD ; suite coupée → U+FFFD par octet */
	CHECK(name_is("\"caf\\u00e9\"", "caf\xef\xbf\xbd"));
	CHECK(name_is("\"\\u00e2\\u0082\"", "\xef\xbf\xbd\xef\xbf\xbd"));
	/* forme trop longue de « / » (C0 AF) et moitié de paire UTF-16 encodée (ED A0 80) → U+FFFD */
	CHECK(name_is("\"\\u00c0\\u00af\"", "\xef\xbf\xbd\xef\xbf\xbd"));
	CHECK(name_is("\"\\u00ed\\u00a0\\u0080\"", "\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd"));
	/* caractère au-delà d'un octet : hors contrat, refusé */
	CHECK(name("\"\\u0100\"") == nullptr);
	CHECK(name("\"\xe2\x82\xac\"") == nullptr);
	/* 255 octets au plus */
	char big[600];
	big[0] = '"';
	memset(big + 1, 'A', 255);
	memcpy(big + 256, "\"", 2);
	CHECK(name(big) && strlen(name(big)) == 255);
	memset(big + 1, 'A', 256);
	memcpy(big + 257, "\"", 2);
	CHECK(name(big) == nullptr);
}

/* Exemple du contrat (§ 6.2), tel quel. */
static const char EXEMPLE[] =
	"{\"mountpoints\":[{\"name\":\"NEAR\",\"type\":\"near\",\"in_sourcetable\":true,\"rtcm_filter\":null,\"rovers\":2},"
	"{\"name\":\"NEAR4\",\"type\":\"near\",\"in_sourcetable\":true,\"rtcm_filter\":{\"pass\":[1005,1006],"
	"\"convert\":[{\"types\":[1077,1087],\"conversion\":\"msm7_4\"}]},\"rovers\":1},"
	"{\"name\":\"VBS\",\"type\":\"vbs\",\"in_sourcetable\":false,\"rtcm_filter\":null,\"rovers\":1}],"
	"\"mountpoints_total\":3,"
	"\"rovers\":[{\"id\":16,\"mountpoint\":\"NEAR\",\"served_by\":\"base\",\"base\":\"BASE2\",\"distance_km\":392.1,"
	"\"choice_time\":\"2026-12-02T16:40:12.338Z\",\"switches\":1,\"last_reason\":\"base_ecartee\",\"user\":null},"
	"{\"id\":18,\"mountpoint\":\"VBS\",\"served_by\":\"base\",\"base\":\"BASE2\",\"distance_km\":26.7,"
	"\"choice_time\":\"2026-12-02T16:40:12.338Z\",\"switches\":1,\"last_reason\":\"vbs_repli\",\"user\":null},"
	"{\"id\":20,\"mountpoint\":\"NEAR\",\"served_by\":\"none\",\"base\":null,\"distance_km\":null,"
	"\"choice_time\":null,\"switches\":0,\"last_reason\":null,\"user\":null}],"
	"\"rovers_total\":3,"
	"\"bases\":[{\"mountpoint\":\"BASE2\",\"near_candidate\":true,\"exclusion\":null,\"rovers\":3,\"virtual_rovers\":3},"
	"{\"mountpoint\":\"SSR1\",\"near_candidate\":false,\"exclusion\":\"ssr\",\"rovers\":0,\"virtual_rovers\":0}],"
	"\"bases_total\":2,\"truncated\":false}\n";

static const json_t *at(const json_t *o, const char *list, size_t i, const char *k)
{
	return json_object_get(json_array_get(json_object_get(o, list), i), k);
}

static bool str_is(const json_t *v, const char *s)
{
	return json_is_string(v) && !strcmp(json_string_value(v), s);
}

static void lecture(void)
{
	json_t *o;
	char err[256] = "";
	CHECK(mh_virt_parse(EXEMPLE, sizeof EXEMPLE - 1, &o, err, sizeof err) == 0);
	if (!o)
		return;
	CHECK(json_array_size(json_object_get(o, "mountpoints")) == 3);
	CHECK(json_integer_value(json_object_get(o, "mountpoints_total")) == 3);
	CHECK(str_is(at(o, "mountpoints", 1, "name"), "NEAR4"));
	CHECK(str_is(at(o, "mountpoints", 2, "type"), "vbs"));
	CHECK(json_is_false(at(o, "mountpoints", 2, "in_sourcetable")));
	CHECK(json_is_null(at(o, "mountpoints", 0, "rtcm_filter")));
	const json_t *f = at(o, "mountpoints", 1, "rtcm_filter");
	CHECK(json_integer_value(json_array_get(json_object_get(f, "pass"), 1)) == 1006);
	const json_t *cv = json_array_get(json_object_get(f, "convert"), 0);
	CHECK(str_is(json_object_get(cv, "conversion"), "msm7_4"));
	CHECK(json_integer_value(json_array_get(json_object_get(cv, "types"), 0)) == 1077);
	CHECK(json_integer_value(at(o, "mountpoints", 0, "rovers")) == 2);
	CHECK(json_array_size(json_object_get(o, "rovers")) == 3);
	CHECK(json_integer_value(at(o, "rovers", 0, "id")) == 16);
	CHECK(str_is(at(o, "rovers", 0, "base"), "BASE2"));
	CHECK(json_real_value(at(o, "rovers", 0, "distance_km")) == 392.1);
	CHECK(str_is(at(o, "rovers", 0, "choice_time"), "2026-12-02T16:40:12.338Z"));
	CHECK(str_is(at(o, "rovers", 0, "last_reason"), "base_ecartee"));
	CHECK(str_is(at(o, "rovers", 1, "last_reason"), "vbs_repli"));
	CHECK(str_is(at(o, "rovers", 2, "served_by"), "none"));
	CHECK(json_is_null(at(o, "rovers", 2, "base")) && json_is_null(at(o, "rovers", 2, "distance_km")) &&
	      json_is_null(at(o, "rovers", 2, "choice_time")) && json_is_null(at(o, "rovers", 2, "last_reason")));
	CHECK(json_is_null(at(o, "rovers", 2, "user")));
	CHECK(json_integer_value(at(o, "rovers", 2, "switches")) == 0);
	CHECK(str_is(at(o, "bases", 1, "exclusion"), "ssr"));
	CHECK(json_is_true(at(o, "bases", 0, "near_candidate")));
	CHECK(json_integer_value(at(o, "bases", 0, "virtual_rovers")) == 3);
	CHECK(json_integer_value(json_object_get(o, "bases_total")) == 2);
	CHECK(json_is_false(json_object_get(o, "truncated")));
	/* rien d'autre que les clés du contrat (aucune position, aucune adresse) */
	CHECK(json_object_size(o) == 7);
	CHECK(json_object_size(json_array_get(json_object_get(o, "rovers"), 0)) == 9);
	json_decref(o);

	/* clés inconnues ignorées (caster plus récent) ; une valeur nouvelle d'une liste fermée passe */
	static const char PLUS[] =
		"{\"mountpoints\":[],\"mountpoints_total\":0,\"rovers\":[{\"id\":1,\"mountpoint\":\"N\",\"served_by\":\"autre_mode\","
		"\"base\":null,\"distance_km\":0,\"choice_time\":\"2026-12-02T16:40:12Z\",\"switches\":0,\"last_reason\":\"nouvelle_raison\","
		"\"user\":\"j\\u00c3\\u00a9r\\u00c3\\u00b4me\",\"lat\":45.1,\"ip\":\"10.0.0.1\"}],\"rovers_total\":1,\"bases\":[],"
		"\"bases_total\":0,\"truncated\":false,\"futur\":{\"x\":1}}";
	CHECK(mh_virt_parse(PLUS, sizeof PLUS - 1, &o, err, sizeof err) == 0);
	if (o) {
		CHECK(str_is(at(o, "rovers", 0, "served_by"), "autre_mode"));
		CHECK(str_is(at(o, "rovers", 0, "user"), "j\xc3\xa9r\xc3\xb4me"));
		CHECK(!at(o, "rovers", 0, "lat") && !at(o, "rovers", 0, "ip") && !json_object_get(o, "futur"));
		CHECK(json_real_value(at(o, "rovers", 0, "distance_km")) == 0.0);
		json_decref(o);
	}
}

/* Réponse construite : `n` entrées d'une liste (les deux autres vides). */
static char *grande(const char *list, size_t n)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_putf(&b, "{\"truncated\":false");
	const char *lists[3] = {"mountpoints", "rovers", "bases"};
	for (int k = 0; k < 3; k++) {
		bool full = !strcmp(lists[k], list);
		mh_buf_putf(&b, ",\"%s_total\":%zu,\"%s\":[", lists[k], full ? n : 0, lists[k]);
		for (size_t i = 0; full && i < n; i++) {
			if (i)
				mh_buf_putc(&b, ',');
			if (k == 0)
				mh_buf_putf(&b, "{\"name\":\"N%zu\",\"type\":\"near\",\"in_sourcetable\":true,\"rtcm_filter\":null,\"rovers\":0}", i);
			else if (k == 1)
				mh_buf_putf(&b, "{\"id\":%zu,\"mountpoint\":\"NEAR\",\"served_by\":\"none\",\"base\":null,\"distance_km\":null,"
					    "\"choice_time\":null,\"switches\":0,\"last_reason\":null,\"user\":null}", i);
			else
				mh_buf_putf(&b, "{\"mountpoint\":\"B%zu\",\"near_candidate\":false,\"exclusion\":\"no_position\",\"rovers\":0,\"virtual_rovers\":0}", i);
		}
		mh_buf_putc(&b, ']');
	}
	mh_buf_putc(&b, '}');
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	size_t l;
	return mh_buf_steal(&b, &l);
}

static void bornes(void)
{
	struct {
		const char *list;
		size_t max;
	} t[] = {{"mountpoints", MH_VIRT_MAX_MP}, {"rovers", MH_VIRT_MAX_ROVERS}, {"bases", MH_VIRT_MAX_BASES}};
	char total[32];
	for (size_t k = 0; k < 3; k++) {
		for (size_t extra = 0; extra < 2; extra++) {
			char *s = grande(t[k].list, t[k].max + extra);
			json_t *o = nullptr;
			char err[256];
			CHECK(s && mh_virt_parse(s, strlen(s), &o, err, sizeof err) == 0);
			snprintf(total, sizeof total, "%s_total", t[k].list);
			CHECK(o && json_array_size(json_object_get(o, t[k].list)) == t[k].max);
			CHECK(o && (size_t)json_integer_value(json_object_get(o, total)) == t[k].max + extra);
			CHECK(o && json_is_boolean(json_object_get(o, "truncated")) &&
			      json_is_true(json_object_get(o, "truncated")) == (extra == 1));
			json_decref(o);
			free(s);
		}
	}
	/* `truncated` du caster gardé ; total plus petit que la liste : relevé à la taille de la liste */
	static const char TR[] = "{\"mountpoints\":[],\"mountpoints_total\":5000,\"rovers\":[],\"rovers_total\":0,"
				 "\"bases\":[{\"mountpoint\":\"B\",\"near_candidate\":true,\"exclusion\":null,\"rovers\":0,\"virtual_rovers\":0}],"
				 "\"bases_total\":0,\"truncated\":true}";
	json_t *o;
	char err[256];
	CHECK(mh_virt_parse(TR, sizeof TR - 1, &o, err, sizeof err) == 0);
	CHECK(o && json_is_true(json_object_get(o, "truncated")) && json_integer_value(json_object_get(o, "bases_total")) == 1 &&
	      json_integer_value(json_object_get(o, "mountpoints_total")) == 5000);
	json_decref(o);
}

/* Remplace la première occurrence de `from` dans l'exemple par `to` et lit : vrai si refusé. */
static bool refuse(const char *from, const char *to)
{
	const char *p = strstr(EXEMPLE, from);
	if (!p)
		return false;
	char s[sizeof EXEMPLE + 600];
	size_t a = (size_t)(p - EXEMPLE);
	snprintf(s, sizeof s, "%.*s%s%s", (int)a, EXEMPLE, to, p + strlen(from));
	json_t *o = nullptr;
	char err[256] = "";
	int r = mh_virt_parse(s, strlen(s), &o, err, sizeof err);
	json_decref(o);
	return r != 0 && o == nullptr && err[0] && !strstr(err, "BASE2");
}

static void illisibles(void)
{
	json_t *o = nullptr;
	char err[256];
	CHECK(mh_virt_parse("", 0, &o, err, sizeof err) != 0 && !o);
	CHECK(mh_virt_parse("<html>", 6, &o, err, sizeof err) != 0);
	CHECK(mh_virt_parse("[]", 2, &o, err, sizeof err) != 0);
	CHECK(mh_virt_parse("null", 4, &o, err, sizeof err) != 0);
	CHECK(mh_virt_parse(EXEMPLE, 100, &o, err, sizeof err) != 0); /* coupée */
	CHECK(refuse("\"mountpoints_total\":3,", ""));
	CHECK(refuse("\"truncated\":false", "\"truncated\":0"));
	CHECK(refuse("\"in_sourcetable\":true", "\"in_sourcetable\":\"yes\""));
	CHECK(refuse("\"switches\":1", "\"switches\":-1"));
	CHECK(refuse("\"switches\":1", "\"switches\":1.5"));
	CHECK(refuse("\"served_by\":\"base\"", "\"served_by\":\"Base!\""));
	CHECK(refuse("\"served_by\":\"base\"", "\"served_by\":null"));
	CHECK(refuse("\"type\":\"near\"", "\"type\":\"\""));
	CHECK(refuse("\"distance_km\":392.1", "\"distance_km\":-1"));
	CHECK(refuse("\"distance_km\":392.1", "\"distance_km\":\"392\""));
	CHECK(refuse("\"distance_km\":392.1", "\"distance_km\":1e300"));
	CHECK(refuse("\"choice_time\":\"2026-12-02T16:40:12.338Z\"", "\"choice_time\":\"hier\""));
	CHECK(refuse("\"choice_time\":\"2026-12-02T16:40:12.338Z\"", "\"choice_time\":\"2026-12-02T16:40:12.Z\""));
	CHECK(refuse("\"choice_time\":\"2026-12-02T16:40:12.338Z\"", "\"choice_time\":\"2026-12-02 16:40:12Z\""));
	CHECK(refuse("\"name\":\"NEAR\"", "\"name\":\"\\u0100\""));
	CHECK(refuse("\"name\":\"NEAR\"", "\"name\":42"));
	CHECK(refuse("\"base\":\"BASE2\"", "\"base\":[\"BASE2\"]"));
	CHECK(refuse("\"pass\":[1005,1006]", "\"pass\":[1005,4096]"));
	CHECK(refuse("\"pass\":[1005,1006]", "\"pass\":\"1005\""));
	CHECK(refuse("\"conversion\":\"msm7_4\"", "\"conversion\":\"MSM7->4\""));
	CHECK(refuse("\"rtcm_filter\":null", "\"rtcm_filter\":true"));
	CHECK(refuse("{\"id\":16,", "16,{\"id\":16,"));
	CHECK(refuse("\"rovers_total\":3", "\"rovers_total\":3,\"rovers_total\":3"));
	CHECK(refuse("\"rovers_total\":3", "\"rovers_total\":-3"));
	CHECK(refuse("\"bases\":[", "\"bases\":{\"x\":["));
}

static void releves(void)
{
	json_t *d;
	const char *t = "2026-12-02T16:40:12.338Z";
	CHECK(mh_virt_snapshot(false, 0, nullptr, 0, t, &d) == MH_VIRT_ERROR);
	CHECK(str_is(json_object_get(d, "state"), "error") && strstr(json_string_value(json_object_get(d, "error")), "injoignable") &&
	      str_is(json_object_get(d, "error_at"), t) && !json_object_get(d, "rovers") && !json_object_get(d, "at"));
	json_decref(d);
	/* 404 : fonction éteinte (virtual_api: false) ou caster ancien */
	CHECK(mh_virt_snapshot(true, 404, "{\"error\":\"not found\"}", 21, t, &d) == MH_VIRT_ABSENT);
	CHECK(str_is(json_object_get(d, "state"), "absent") && str_is(json_object_get(d, "at"), t) &&
	      json_is_null(json_object_get(d, "error")) && !json_object_get(d, "rovers"));
	json_decref(d);
	CHECK(mh_virt_snapshot(true, 401, "", 0, t, &d) == MH_VIRT_ERROR);
	CHECK(strstr(json_string_value(json_object_get(d, "error")), "401") != nullptr);
	json_decref(d);
	CHECK(mh_virt_snapshot(true, 500, "boom", 4, t, &d) == MH_VIRT_ERROR);
	CHECK(strstr(json_string_value(json_object_get(d, "error")), "500") != nullptr);
	json_decref(d);
	CHECK(mh_virt_snapshot(true, 200, "<html>ok</html>", 15, t, &d) == MH_VIRT_ERROR);
	CHECK(strstr(json_string_value(json_object_get(d, "error")), "illisible") != nullptr);
	json_decref(d);
	CHECK(mh_virt_snapshot(true, 200, EXEMPLE, sizeof EXEMPLE - 1, t, &d) == MH_VIRT_OK);
	CHECK(str_is(json_object_get(d, "state"), "ok") && str_is(json_object_get(d, "at"), t) &&
	      json_is_null(json_object_get(d, "error")) && json_array_size(json_object_get(d, "rovers")) == 3);
	/* texte écrit en base : jamais de \u0000 (refusé par jsonb), même avec un octet nul reçu */
	json_decref(d);
	char nul[sizeof EXEMPLE + 16];
	const char *p = strstr(EXEMPLE, "BASE2");
	snprintf(nul, sizeof nul, "%.*sB\\u0000SE2%s", (int)(p - EXEMPLE), EXEMPLE, p + 5);
	CHECK(mh_virt_snapshot(true, 200, nul, strlen(nul), t, &d) == MH_VIRT_OK);
	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_json_dump(d, &b) == 0 && b.data && !strstr(b.data, "\\u0000") && strstr(b.data, "B\xef\xbf\xbdSE2"));
	mh_buf_free(&b);
	json_decref(d);
}

/* ------------------------------------------------------------------ faux caster local */

static struct {
	struct event_base *base;
	int status;
	const char *body;
	char auth[256];
	char uri[256];
	int hits;
} srv;

static void handle(struct evhttp_request *req, void *arg)
{
	(void)arg;
	const char *a = evhttp_find_header(evhttp_request_get_input_headers(req), "Authorization");
	snprintf(srv.auth, sizeof srv.auth, "%s", a ? a : "");
	snprintf(srv.uri, sizeof srv.uri, "%s", evhttp_request_get_uri(req));
	srv.hits++;
	struct evbuffer *b = evbuffer_new();
	if (b && srv.body)
		evbuffer_add(b, srv.body, strlen(srv.body));
	evhttp_send_reply(req, srv.status, "X", b);
	if (b)
		evbuffer_free(b);
}

static void *serve(void *arg)
{
	(void)arg;
	event_base_dispatch(srv.base);
	return nullptr;
}

static void requete(void)
{
	CHECK(evthread_use_pthreads() == 0);
	srv.base = event_base_new();
	struct evhttp *h = srv.base ? evhttp_new(srv.base) : nullptr;
	struct evhttp_bound_socket *bs = h ? evhttp_bind_socket_with_handle(h, "127.0.0.1", 0) : nullptr;
	CHECK(bs != nullptr);
	if (!bs)
		return;
	evhttp_set_gencb(h, handle, nullptr);
	struct sockaddr_in sa;
	socklen_t sl = sizeof sa;
	CHECK(getsockname(evhttp_bound_socket_get_fd(bs), (struct sockaddr *)&sa, &sl) == 0);
	pthread_t th;
	CHECK(pthread_create(&th, nullptr, serve, nullptr) == 0);

	char host[] = "127.0.0.1", user[] = "admin", pw[] = "p\xc3\xa2ss:w0rd&x";
	mh_config cfg = {0};
	cfg.caster_host = host;
	cfg.caster_adm_port = ntohs(sa.sin_port);
	cfg.mapi_user = user;
	cfg.mapi_password = pw;
	int st;
	mh_buf b;

	/* 404 : en-tête Basic juste (« admin:pâss:w0rd&x » en base64, avec remplissage), rien dans l'adresse */
	srv.status = 404;
	srv.body = "{\"error\":\"not found\"}";
	mh_buf_init(&b, 8 * 1024 * 1024);
	CHECK(mh_mapi_get_basic(&cfg, "virtual", &st, &b) == 0 && st == 404);
	CHECK(!strcmp(srv.auth, "Basic YWRtaW46cMOic3M6dzByZCZ4"));
	CHECK(!strcmp(srv.uri, "/adm/api/v1/virtual"));
	json_t *d;
	CHECK(mh_virt_snapshot(true, st, b.data, b.len, "t", &d) == MH_VIRT_ABSENT);
	json_decref(d);
	mh_buf_free(&b);

	/* 200 : la réponse du contrat ; remplissage « = » quand la longueur n'est pas un multiple de 3 */
	srv.status = 200;
	srv.body = EXEMPLE;
	char pw2[] = "adminpw";
	cfg.mapi_password = pw2;
	mh_buf_init(&b, 8 * 1024 * 1024);
	CHECK(mh_mapi_get_basic(&cfg, "virtual", &st, &b) == 0 && st == 200 && b.len == sizeof EXEMPLE - 1);
	CHECK(!strcmp(srv.auth, "Basic YWRtaW46YWRtaW5wdw=="));
	CHECK(mh_virt_snapshot(true, st, b.data, b.len, "t", &d) == MH_VIRT_OK);
	json_decref(d);
	mh_buf_free(&b);

	/* 401 (compte refusé) */
	srv.status = 401;
	srv.body = "";
	mh_buf_init(&b, 8 * 1024 * 1024);
	CHECK(mh_mapi_get_basic(&cfg, "virtual", &st, &b) == 0 && st == 401);
	mh_buf_free(&b);
	CHECK(srv.hits == 3);

	event_base_loopexit(srv.base, nullptr);
	pthread_join(th, nullptr);
	evhttp_free(h);
	event_base_free(srv.base);

	/* plus personne n'écoute : pas de réponse */
	mh_buf_init(&b, 8 * 1024 * 1024);
	CHECK(mh_mapi_get_basic(&cfg, "virtual", &st, &b) != 0);
	mh_buf_free(&b);
}

int main(void)
{
	noms();
	lecture();
	bornes();
	illisibles();
	releves();
	requete();
	printf("test_virtuels : %d vérifications, %d échecs\n", checks, failures);
	/* verrous globaux de libevent (evthread_use_pthreads) : rendus pour valgrind */
	libevent_global_shutdown();
	return failures ? 1 : 0;
}
