/*
 * Essais unitaires du socle (étape 0) : lecture HTTP, morceaux, routeur, garde du navigateur,
 * adresses, configuration, texte. Les essais Rust de garde.rs (host_attendu,
 * origine_du_hub_ou_declaree) et de clientip.rs (mandataires) sont repris un par un.
 * Compilé avec AddressSanitizer et UndefinedBehaviorSanitizer (make check).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/sha.h>

#include "config.h"
#include "mfa.h"
#include "qr.h"
#include "quotas.h"
#include "serde.h"
#include "garde.h"
#include "http.h"
#include "json.h"
#include "routes.h"
#include "text.h"
#include "securite_demarrage.h"
#include "ws.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static long parse(const char *raw, mh_http_head *h)
{
	return mh_http_parse_head(raw, strlen(raw), h);
}

static void lecture_http(void)
{
	mh_http_head h;
	const char *ok = "GET /api/v1/x?a=1 HTTP/1.1\r\nHost: hub:8080\r\nX-Y:  v  \r\n\r\nreste";
	CHECK(parse(ok, &h) == (long)(strlen(ok) - 5));
	CHECK(h.method == MH_M_GET && h.minor == 1 && h.keep_alive);
	CHECK(mh_slice_eq(h.path, "/api/v1/x") && mh_slice_eq(h.query, "a=1"));
	CHECK(h.nheaders == 2 && mh_slice_eq(h.headers[1].value, "v"));
	CHECK(mh_http_get(&h, "HOST") && mh_slice_eq(*mh_http_get(&h, "host"), "hub:8080"));
	/* incomplet */
	CHECK(parse("GET / HTTP/1.1\r\nHost: x\r\n", &h) == 0);
	CHECK(parse("GET / HT", &h) == 0);
	/* refus */
	CHECK(parse("GET / HTTP/2.0\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nBad Header: x\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nX: a\r\n folded\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n", &h) == -400);
	CHECK(parse("GET /a#b HTTP/1.1\r\n\r\n", &h) == -400);
	CHECK(parse("GET x HTTP/1.1\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nX: a\x01b\r\n\r\n", &h) == -400);
	/* acceptés */
	CHECK(parse("GET / HTTP/1.1\nHost: x\n\n", &h) > 0);
	CHECK(parse("\r\nGET / HTTP/1.1\r\n\r\n", &h) > 0);
	CHECK(parse("GET http://h/p HTTP/1.1\r\n\r\n", &h) > 0);
	CHECK(parse("OPTIONS * HTTP/1.1\r\n\r\n", &h) > 0);
	/* Content-Length : chiffres seuls, comme hyper (audit de décembre 2026, H-01). Une liste
	 * « 5, 5 » était acceptée ici alors que le hub Rust la refuse par 400 ; deux en-têtes de même
	 * valeur et des zéros de tête restent permis (hyper les accepte). */
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: 5, 5\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: 5,5\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\n", &h) > 0 && h.content_length == 5);
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: 0000000000000000000000005\r\n\r\n", &h) > 0 &&
	      h.content_length == 5);
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: +5\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nContent-Length: 18446744073709551616\r\n\r\n", &h) == -400);
	CHECK(parse("GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n", &h) > 0 &&
	      h.chunked && h.has_length);
	CHECK(parse("GET / HTTP/1.0\r\n\r\n", &h) > 0 && !h.keep_alive);
	CHECK(parse("GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n", &h) > 0 && h.keep_alive);
	CHECK(parse("GET / HTTP/1.1\r\nConnection: Upgrade, close\r\n\r\n", &h) > 0 && !h.keep_alive);
	CHECK(parse("POST / HTTP/1.1\r\nExpect: 100-continue\r\n\r\n", &h) > 0 && h.expect_continue);
	/* 101 en-têtes : refus 431 */
	{
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_buf_puts(&b, "GET / HTTP/1.1\r\n");
		for (int i = 0; i < 101; i++)
			mh_buf_putf(&b, "X%d: v\r\n", i);
		mh_buf_puts(&b, "\r\n");
		CHECK(mh_http_parse_head(b.data, b.len, &h) == -431);
		mh_buf_free(&b);
	}
}

static void morceaux(void)
{
	mh_buf out;
	mh_buf_init(&out, 0);
	size_t used = 0;
	const char *c1 = "4\r\nWiki\r\n5;x=y\r\npedia\r\n0\r\nT: v\r\n\r\nSUITE";
	CHECK(mh_http_chunked(c1, strlen(c1), 100, &out, &used) == 1);
	CHECK(out.len == 9 && !memcmp(out.data, "Wikipedia", 9) && used == strlen(c1) - 5);
	mh_buf_reset(&out);
	CHECK(mh_http_chunked("4\r\nWi", 5, 100, &out, &used) == 0 && out.len == 0);
	CHECK(mh_http_chunked("zz\r\n", 4, 100, &out, &used) == -400);
	CHECK(mh_http_chunked("A\r\n0123456789\r\n0\r\n\r\n", 20, 5, &out, &used) == -413);
	CHECK(mh_http_chunked("ffffffffffffffffff\r\n", 20, 5, &out, &used) == -400);
	CHECK(mh_http_chunked("1\r\nab\r\n", 7, 5, &out, &used) == -400);
	mh_buf_free(&out);
}

/* Décodeur au fil de l'eau (audit de décembre 2026, H-03) : `enc` est donné par tranches de
 * `pas` octets, comme le fait le serveur (ce qui n'est pas consommé est représenté avec la
 * tranche suivante). Rend le résultat final ; *presentes = total des octets présentés au
 * décodeur, *reste_max = plus grand reste non consommé après un appel. */
static int nourrir(const char *enc, size_t n, size_t pas, size_t max_body, mh_buf *out, size_t *presentes,
		   size_t *reste_max, size_t *consommes)
{
	mh_chunked st;
	mh_chunked_init(&st);
	size_t debut = 0, fin = 0;
	*presentes = *reste_max = *consommes = 0;
	int r = 0;
	while (fin < n) {
		fin = fin + pas < n ? fin + pas : n;
		for (;;) {
			size_t used = 0;
			r = mh_http_chunked_feed(&st, enc + debut, fin - debut, max_body, out, &used);
			*presentes += fin - debut;
			debut += used;
			if (r != 0 || used == 0)
				break;
		}
		if (r != 0)
			break;
		if (fin - debut > *reste_max)
			*reste_max = fin - debut;
	}
	*consommes = debut;
	CHECK(st.wire == debut);
	return r;
}

static void morceaux_au_fil_de_l_eau(void)
{
	mh_buf out, ref;
	size_t pres, reste, cons, used = 0;
	/* 1. Même résultat que le décodage en une fois, quel que soit le découpage des lectures. */
	const char *c1 = "4\r\nWiki\r\n5;x=y\r\npedia\r\nE \t;z\r\n in\r\n\r\nchunks.\r\n0\r\nT: v\r\nU: w\r\n\r\nSUITE";
	mh_buf_init(&ref, 0);
	CHECK(mh_http_chunked(c1, strlen(c1), 100, &ref, &used) == 1 && used == strlen(c1) - 5);
	CHECK(ref.len == 23 && !memcmp(ref.data, "Wikipedia in\r\n\r\nchunks.", 23));
	for (size_t pas = 1; pas <= strlen(c1); pas++) {
		mh_buf_init(&out, 0);
		CHECK(nourrir(c1, strlen(c1), pas, 100, &out, &pres, &reste, &cons) == 1);
		CHECK(cons == used && out.len == ref.len && !memcmp(out.data, ref.data, ref.len));
		mh_buf_free(&out);
	}
	mh_buf_free(&ref);
	/* 2. Coût linéaire : 2 Mio en morceaux de 1 Kio, lus par tranches de 4 Kio. Le reste non
	 * consommé ne dépasse jamais une ligne de taille incomplète : le total présenté au décodeur
	 * reste voisin de la taille du corps (l'ancien décodeur relisait tout depuis le début à
	 * chaque lecture : ~500 fois plus d'octets présentés pour ce corps). */
	mh_buf enc;
	mh_buf_init(&enc, 0);
	static char bloc[1024];
	memset(bloc, 'a', sizeof bloc);
	for (int i = 0; i < 2048; i++) {
		mh_buf_puts(&enc, "400\r\n");
		mh_buf_put(&enc, bloc, sizeof bloc);
		mh_buf_puts(&enc, "\r\n");
	}
	mh_buf_puts(&enc, "0\r\n\r\n");
	CHECK(!mh_buf_failed(&enc));
	mh_buf_init(&out, 4 * 1024 * 1024);
	CHECK(nourrir(enc.data, enc.len, 4096, 4 * 1024 * 1024, &out, &pres, &reste, &cons) == 1);
	CHECK(out.len == 2048 * 1024 && cons == enc.len);
	CHECK(reste <= 1026);
	CHECK(pres <= enc.len + enc.len / 2);
	mh_buf_free(&out);
	/* 3. Limite du corps : refus dès la ligne de taille, avant l'arrivée des données ; un corps
	 * qui grossit morceau après morceau est refusé au morceau qui dépasse. */
	mh_buf_init(&out, 0);
	CHECK(nourrir("A\r\n", 3, 3, 5, &out, &pres, &reste, &cons) == -413 && out.len == 0);
	CHECK(nourrir(enc.data, enc.len, 4096, 10 * 1024, &out, &pres, &reste, &cons) == -413);
	CHECK(out.len == 10 * 1024 && pres < 64 * 1024);
	mh_buf_free(&out);
	mh_buf_free(&enc);
	/* 4. Bornes de ce qui attend : ligne de taille incomplète de plus de 1 024 octets, remorques
	 * de plus de 16 Kio (TRAILER_LIMIT de hyper) : 400, sans jamais garder plus. */
	mh_buf_init(&enc, 0);
	mh_buf_init(&out, 0);
	mh_buf_puts(&enc, "5;");
	for (int i = 0; i < 2000; i++)
		mh_buf_putc(&enc, 'x');
	CHECK(nourrir(enc.data, enc.len, 100, 100, &out, &pres, &reste, &cons) == -400 && reste <= 1025);
	/* … et le verdict ne dépend pas du découpage : une ligne de taille de 1 024 octets passe
	 * d'un bloc comme octet par octet, une ligne de 1 025 octets est refusée dans les deux cas
	 * (cas trouvé par fuzz_http : acceptée d'un bloc, refusée par tranches). */
	for (size_t l = 1024; l <= 1025; l++) {
		mh_buf_reset(&enc);
		mh_buf_puts(&enc, "0;");
		for (size_t i = 2; i < l; i++)
			mh_buf_putc(&enc, 'x');
		mh_buf_puts(&enc, "\r\n\r\n");
		int attendu = l == 1024 ? 1 : -400;
		CHECK(nourrir(enc.data, enc.len, 1, 100, &out, &pres, &reste, &cons) == attendu);
		CHECK(nourrir(enc.data, enc.len, 7, 100, &out, &pres, &reste, &cons) == attendu);
		CHECK(nourrir(enc.data, enc.len, enc.len, 100, &out, &pres, &reste, &cons) == attendu);
		size_t u = 0;
		CHECK(mh_http_chunked(enc.data, enc.len, 100, &out, &u) == attendu);
	}
	mh_buf_reset(&enc);
	mh_buf_puts(&enc, "0\r\n");
	for (int i = 0; i < 100; i++)
		mh_buf_puts(&enc, "Remorque: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\r\n");
	size_t ok_len = enc.len;
	mh_buf_puts(&enc, "\r\n");
	CHECK(ok_len + 2 <= MH_CHUNKED_TRAILER_MAX);
	CHECK(nourrir(enc.data, enc.len, 333, 100, &out, &pres, &reste, &cons) == 1 && cons == enc.len);
	enc.len = ok_len; /* on reprend avant la ligne vide et on dépasse 16 Kio */
	for (int i = 0; i < 100; i++)
		mh_buf_puts(&enc, "Remorque: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\r\n");
	mh_buf_puts(&enc, "\r\n");
	CHECK(nourrir(enc.data, enc.len, 333, 100, &out, &pres, &reste, &cons) == -400);
	mh_buf_reset(&enc);
	mh_buf_puts(&enc, "0\r\nRemorque-sans-fin: ");
	for (int i = 0; i < 20000; i++)
		mh_buf_putc(&enc, 'x');
	CHECK(nourrir(enc.data, enc.len, 500, 100, &out, &pres, &reste, &cons) == -400 &&
	      reste <= MH_CHUNKED_TRAILER_MAX);
	/* 5. CRLF exigé dans le découpage, comme hyper : « LF seul » refusé après la taille, après
	 * les données et dans les remorques ; retour chariot isolé refusé dans une remorque. */
	CHECK(nourrir("1\na\r\n0\r\n\r\n", strlen("1\na\r\n0\r\n\r\n"), 1, 5, &out, &pres, &reste, &cons) == -400);
	CHECK(nourrir("1;x\na\r\n0\r\n\r\n", strlen("1;x\na\r\n0\r\n\r\n"), 13, 5, &out, &pres, &reste, &cons) == -400);
	CHECK(nourrir("1\r\na\n0\r\n\r\n", strlen("1\r\na\n0\r\n\r\n"), 1, 5, &out, &pres, &reste, &cons) == -400);
	CHECK(nourrir("0\r\nT: v\n\r\n", strlen("0\r\nT: v\n\r\n"), 1, 5, &out, &pres, &reste, &cons) == -400);
	CHECK(nourrir("0\r\nT: a\rb\r\n\r\n", strlen("0\r\nT: a\rb\r\n\r\n"), 14, 5, &out, &pres, &reste, &cons) == -400);
	CHECK(nourrir("0\n\n", strlen("0\n\n"), 3, 5, &out, &pres, &reste, &cons) == -400);
	mh_buf_reset(&out);
	CHECK(nourrir("1\r\na\r\n0\r\nT: v\r\n\r\n", strlen("1\r\na\r\n0\r\nT: v\r\n\r\n"), 1, 5, &out, &pres, &reste, &cons) == 1 && cons == 17 &&
	      out.len == 1);
	/* 6. Fin de morceau mal formée. */
	CHECK(nourrir("1\r\nab\r\n", 7, 1, 5, &out, &pres, &reste, &cons) == -400);
	CHECK(nourrir("1\r\na\rX", 6, 1, 5, &out, &pres, &reste, &cons) == -400);
	mh_buf_free(&enc);
	mh_buf_free(&out);
}

/* Pré-contrôle de la limite du corps (RequestBodyLimitLayer) sur une tête donnée : code de la
 * réponse écrite, ou 0 si la requête passe. */
static int limite(const char *raw)
{
	static mh_app app;
	mh_http_head h;
	mh_match m;
	long r = parse(raw, &h);
	CHECK(r > 0);
	if (r <= 0)
		return -1;
	mh_route_find(&h, &m);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.app = &app;
	c.req = &h;
	c.peer_bin[0] = 127;
	c.peer_bin[3] = 1;
	c.peer_len = 4;
	mh_resp_init(&c.resp);
	int st = mh_precheck(&c, &m) ? c.resp.status : 0;
	mh_ctx_free(&c);
	return st;
}

/* H-01 : la limite ne dépend pas de l'écriture du Content-Length (zéros de tête au-delà de 20
 * caractères : la limite n'était plus lue et le corps s'accumulait sans borne). */
static void limite_du_corps(void)
{
	CHECK(limite("POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 262144\r\n\r\n") == 0);
	CHECK(limite("POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 262145\r\n\r\n") == 413);
	CHECK(limite("POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0000000000000000000000262144\r\n\r\n") == 0);
	CHECK(limite("POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0000000000000000000000262145\r\n\r\n") == 413);
	CHECK(limite("POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0000000000000000000001073741824\r\n\r\n") == 413);
	CHECK(limite("GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 00000000000000000000000000000000999999999\r\n\r\n") == 413);
	/* route de dépôt : sa propre limite (256 Mio + 4 Kio) */
	CHECK(limite("POST /api/v1/updates/releases/upload HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0000000000000000000000268439552\r\n\r\n") == 0);
	CHECK(limite("POST /api/v1/updates/releases/upload HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0000000000000000000000268439553\r\n\r\n") == 413);
}

/* Une tête reçue octet par octet : n'analyser qu'aux moments choisis par
 * mh_http_head_a_analyser donne le même verdict, au même octet, qu'analyser à chaque octet (ce
 * que le serveur faisait, à un coût quadratique). Le nombre d'analyses reste celui des lignes. */
static void tete_par_petits_bouts(void)
{
	static char longue[20000], blanches[6000];
	size_t n = 0;
	n += (size_t)snprintf(longue, sizeof longue, "GET /health HTTP/1.1\r\nHost: h\r\n");
	for (int i = 0; i < 120; i++) /* plus de 100 en-têtes : 431 à la 101e ligne */
		n += (size_t)snprintf(longue + n, sizeof longue - n, "X-%d: %d\r\n", i, i);
	memset(blanches, '\n', 5000);
	snprintf(blanches + 5000, sizeof blanches - 5000, "GET / HTTP/1.1\r\nHost: h\r\n\r\n");
	static const char *cas[] = {
		"GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: */*\r\n\r\n",
		"GET /health HTTP/1.1\nHost: h\n\n",
		"\r\n\n\r\nGET / HTTP/1.1\r\nHost: h\r\n\r\n",
		"\r\n\rGET / HTTP/1.1\r\nHost: h\r\n\r\n", /* CR seul avant la requête : 400 */
		"\rX",
		"n'importe quoi\r\n",		     /* 400 dès la fin de la première ligne */
		"GET / HTTP/2.0\r\nHost: h\r\n\r\n", /* idem */
		"GET /a#b HTTP/1.1\r\n",
		"GET / HTTP/1.1\r\n pliée\r\n\r\n",
		"GET / HTTP/1.1\r\nSans deux-points\r\n\r\n",
		"GET / HTTP/1.1\r\nHost: h\r\n\r\nGET /suivante HTTP/1.1\r\n\r\n",
		"GET / HTTP/1.1\r\nHost: h", /* jamais finie */
		longue,
		blanches,
	};
	size_t erreurs = 0, completes = 0;
	for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
		size_t len = strlen(cas[k]), vu = 0, blanc = 0, analyses = 0, lignes = 0;
		long attendu = 0, obtenu = 0;
		size_t a_l_octet = 0, obtenu_a = 0;
		mh_http_head h;
		for (size_t i = 1; i <= len && !attendu; i++) {
			attendu = mh_http_parse_head(cas[k], i, &h);
			a_l_octet = i;
		}
		for (size_t i = 1; i <= len && !obtenu; i++) {
			lignes += cas[k][i - 1] == '\n';
			if (!mh_http_head_a_analyser(cas[k], i, &vu, &blanc))
				continue;
			analyses++;
			obtenu = mh_http_parse_head(cas[k], i, &h);
			obtenu_a = i;
		}
		if (!obtenu)
			obtenu_a = a_l_octet;
		erreurs += attendu < 0;
		completes += attendu > 0;
		if (obtenu != attendu || obtenu_a != a_l_octet || analyses > 103 || analyses > lignes + 1) {
			fprintf(stderr, "tête %zu : verdict %ld à l'octet %zu (attendu %ld à %zu), %zu analyses\n", k,
				obtenu, obtenu_a, attendu, a_l_octet, analyses);
			CHECK(false);
		}
	}
	CHECK(erreurs == 8 && completes == 5); /* les cas couvrent bien les deux issues */
	/* Même chose quand les octets arrivent par paquets de tailles variées. */
	for (size_t pas = 2; pas < 40; pas += 3) {
		const char *t = cas[2];
		size_t len = strlen(t), vu = 0, blanc = 0;
		long r = 0;
		mh_http_head h;
		for (size_t i = pas; !r; i += pas) {
			size_t n2 = i < len ? i : len;
			if (mh_http_head_a_analyser(t, n2, &vu, &blanc))
				r = mh_http_parse_head(t, n2, &h);
			if (n2 == len)
				break;
		}
		CHECK(r == (long)len);
	}
}

/* Portée d'un jeton de compte IA sur une requête donnée (méthode et cible). */
static bool portee_ia(const char *methode, const char *cible)
{
	char raw[512];
	snprintf(raw, sizeof raw, "%s %s HTTP/1.1\r\nHost: h\r\n\r\n", methode, cible);
	mh_http_head h;
	CHECK(parse(raw, &h) > 0);
	return mh_agent_in_scope(&h);
}

/* H-04 : la portée d'un compte IA est jugée sur le chemin que le routeur sert. Une cible en
 * forme absolue (« http://hôte/chemin », que le routeur ramène au chemin) échappait à la règle :
 * le journal de modération, le détail d'un rover et le flux temps réel étaient servis. Seules les
 * lectures de la liste de garde.c sont permises : une route inconnue de la liste est refusée. */
static void portee_du_compte_ia(void)
{
	static const struct {
		const char *methode, *chemin;
		bool permis;
	} cas[] = {
		{"GET", "/api/v1/bases", true},
		{"HEAD", "/api/v1/bases", true},
		{"GET", "/api/v1/rovers", false},
		{"GET", "/api/v1/rovers/", false},
		{"GET", "/api/v1/rovers/stats", true},
		{"GET", "/api/v1/rovers/stats/", true},
		{"GET", "/api/v1/rovers/12", false},
		{"GET", "/api/v1/rovers/map", false},
		{"GET", "/api/v1/moderation", false},
		{"GET", "/api/v1/moderation/journal", false},
		{"GET", "/api/v1/moderation/flags/summary", false},
		{"GET", "/api/v1/ws", false},
		{"GET", "/api/v1/ws/", false},
		/* données des rovers ajoutées côté C : fermées aux comptes IA, comme /api/v1/rovers/… */
		{"GET", "/api/v1/rover-accounts", false},
		{"GET", "/api/v1/rover-accounts/7", false},
		{"GET", "/api/v1/rover-accounts/7/connections", false},
		{"GET", "/api/v1/rover-access/journal", false},
		{"GET", "/api/v1/rover-access/usage.csv", false},
		{"GET", "/api/v1/vbs/rovers", false},
		{"GET", "/api/v1/vbs/rovers/", false},
		/* tout ce qui n'est pas dans la liste est refusé, route nouvelle comprise */
		{"GET", "/api/v1/vbs/status", false},
		{"GET", "/api/v1/rover-accountsx", false},
		{"GET", "/api/v1/route-nouvelle", false},
		{"GET", "/api/v1/basesx", false},
		{"GET", "/api/v1/bases/", true},
		{"GET", "/api/v1/bases/CT01", true},
		{"GET", "/api/v1/bases/CT01/qc", true},
		{"HEAD", "/api/v1/bases/CT01/qc/", true},
		{"GET", "/api/v1/bases//qc", false},
		{"GET", "/api/v1/bases/CT01/events", false},
		{"GET", "/api/v1/bases/CT01/qc/x", false},
		{"GET", "/api/v1/streams/CT01/health", true},
		{"GET", "/api/v1/sessions", false},
		{"GET", "/api/v1/ai/requests", false},
		{"GET", "/api/v1/agents", false},
		{"GET", "/manuel", true},
		{"GET", "/", false},
		{"POST", "/api/v1/agent/proposals", true},
		{"POST", "/api/v1/agent/proposals/", true},
		{"POST", "/api/v1/bases", false},
		{"DELETE", "/api/v1/agent/proposals", false},
		{"PUT", "/api/v1/rovers/stats", false},
	};
	static const char *const prefixes[] = {"",		 "http://h",	      "http://127.0.0.1:8080",
					       "https://hub.exemple.fr", "HTTP://H",	      "hTtPs://x"};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++)
		for (size_t k = 0; k < sizeof prefixes / sizeof prefixes[0]; k++) {
			char cible[256];
			snprintf(cible, sizeof cible, "%s%s", prefixes[k], cas[i].chemin);
			CHECK(portee_ia(cas[i].methode, cible) == cas[i].permis);
			/* La portée et le routeur lisent le même chemin. */
			char raw[512];
			snprintf(raw, sizeof raw, "%s %s HTTP/1.1\r\nHost: h\r\n\r\n", cas[i].methode, cible);
			mh_http_head h;
			CHECK(parse(raw, &h) > 0);
			mh_slice p = mh_http_request_path(&h);
			CHECK(p.n == strlen(cas[i].chemin) && !memcmp(p.p, cas[i].chemin, p.n));
		}
	/* Forme absolue sans chemin : la racine. */
	mh_http_head h;
	CHECK(parse("GET http://h HTTP/1.1\r\n\r\n", &h) > 0 && mh_slice_eq(mh_http_request_path(&h), "/"));
	CHECK(parse("GET http://h?x=1 HTTP/1.1\r\n\r\n", &h) > 0 && mh_slice_eq(mh_http_request_path(&h), "/"));
}

static void find(const char *raw, mh_match *m)
{
	mh_http_head h;
	long r = parse(raw, &h);
	CHECK(r > 0);
	mh_route_find(&h, m);
}

/* station::vpn_allowed sur l'adresse brute du pair. « ::ffff:127.0.0.1 » (client IPv4 local vu
 * par un écouteur « [::] ») n'est pas la boucle locale pour le Rust (Ipv6Addr::is_loopback) : le
 * hub C l'admettait (écart trouvé par la vérification de bout en bout, essai
 * administration_par_8443_reservee_au_tunnel de liaison_station.rs). */
static void garde_du_tunnel(void)
{
	static const struct {
		const char *ip;
		bool attendu;
	} cas[] = {
	    {"127.0.0.1", true},	 {"127.8.9.10", true},	      {"::1", true},
	    {"10.88.0.5", true},	 {"10.88.0.254", true},	      {"::ffff:10.88.0.9", true},
	    {"::ffff:127.0.0.1", false}, {"203.0.113.7", false},      {"192.168.1.64", false},
	    {"10.88.1.5", false},	 {"2001:db8::7", false},      {"::ffff:203.0.113.7", false},
	    {"::ffff:10.88.1.5", false}, {"::10.88.0.5", false},      {"10.88.0.0", true},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		unsigned char ip[16];
		size_t len = 0;
		CHECK(mh_ip_parse(cas[i].ip, strlen(cas[i].ip), ip, &len));
		CHECK(mh_peer_vpn_allowed(ip, len, "10.88.0") == cas[i].attendu);
	}
	unsigned char ip[16];
	size_t len = 0;
	CHECK(mh_ip_parse("10.88.0.5", 9, ip, &len));
	CHECK(!mh_peer_vpn_allowed(ip, len, "10.88") && !mh_peer_vpn_allowed(ip, len, "10.99.0"));
	/* Texte d'une adresse IPv6, comme Ipv6Addr::fmt du Rust (adresse gardée avec une demande d'appairage). */
	static const char *textes[][2] = {{"::ffff:10.88.0.9", "::ffff:10.88.0.9"}, {"2001:db8::7", "2001:db8::7"},
					  {"::1", "::1"}, {"::10.88.0.5", "::a58:5"}, {"2001:DB8:0:0:1:0:0:1", "2001:db8::1:0:0:1"}};
	for (size_t i = 0; i < sizeof textes / sizeof textes[0]; i++) {
		char out[64];
		CHECK(mh_ip_parse(textes[i][0], strlen(textes[i][0]), ip, &len) && len == 16);
		mh_ipv6_text(ip, out);
		CHECK(strcmp(out, textes[i][1]) == 0);
	}
}

/* Adresse abrégée des journaux et des alertes (audit de conservation, décision D4) : le dernier
 * octet d'une IPv4 et tout ce qui suit le préfixe /48 d'une IPv6 ne sortent jamais. */
static void adresse_abregee(void)
{
	static const char *cas[][2] = {
		{"198.51.100.21", "198.51.100.x"},
		{"0.0.0.0", "0.0.0.x"},
		{"255.255.255.255", "255.255.255.x"},
		{"  10.88.0.5\n", "10.88.0.x"},
		{"198.51.100.21:54321", "198.51.100.x"},
		{"192.168.77.45/32", "192.168.77.x"},
		{"2001:db8:1234:5678::9", "2001:db8:1234::x"},
		{"2001:DB8:1234:5678:9abc:def0:1234:5678", "2001:db8:1234::x"},
		{"[2001:db8:1234:5678::9]:443", "2001:db8:1234::x"},
		{"2001:db8:1234:5678::9/64", "2001:db8:1234::x"},
		{"::1", "0:0:0::x"},
		{"::ffff:198.51.100.21", "198.51.100.x"},
		{"", "adresse illisible"},
		{"jean.essai", "adresse illisible"},
		{"198.51.100", "adresse illisible"},
		{"198.51.100.21.7", "adresse illisible"},
		{"198.51.100.21:54321:7", "adresse illisible"},
		{"[2001:db8::1", "adresse illisible"},
		{"MDP-TAPE-DANS-LE-NOM-FACTICE", "adresse illisible"},
		{"2001:db8:1234:5678::9:54321:1:2:3", "adresse illisible"},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		char out[MH_IP_TRONQUEE_MAX];
		mh_ip_tronquee(cas[i][0], strlen(cas[i][0]), out);
		if (strcmp(out, cas[i][1]) != 0)
			fprintf(stderr, "adresse abrégée de « %s » : « %s », attendu « %s »\n", cas[i][0], out, cas[i][1]);
		CHECK(strcmp(out, cas[i][1]) == 0);
	}
	char out[MH_IP_TRONQUEE_MAX];
	mh_ip_tronquee(nullptr, 0, out);
	CHECK(strcmp(out, "adresse illisible") == 0);
	/* un octet nul dans le texte, un texte trop long : rien n'est recopié */
	mh_ip_tronquee("10.0.0.1\0secret", 15, out);
	CHECK(strcmp(out, "adresse illisible") == 0);
	char longue[200];
	memset(longue, '1', sizeof longue);
	mh_ip_tronquee(longue, sizeof longue, out);
	CHECK(strcmp(out, "adresse illisible") == 0);
}

static void routeur(void)
{
	mh_match m;
	find("GET /health HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "core::health") && !strcmp(m.allow, "GET,HEAD"));
	find("HEAD /health HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "core::health"));
	find("POST /health HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !m.api);
	find("DELETE /api/v1/branding HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "GET,HEAD,PUT"));
	find("GET /api/v1/nexiste HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched && m.api);
	find("GET /api/v1/ HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched && !m.api);
	find("GET /api/v1 HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched && m.api);
	/* segment fixe préféré à un paramètre : /bases/bulk (POST) contre /bases/{mp} */
	find("POST /api/v1/bases/bulk HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "bases::bulk"));
	find("GET /api/v1/bases/bulk HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !strcmp(m.allow, "POST"));
	find("GET /api/v1/bases/MP01 HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "bases::get_one") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "MP01"));
	find("GET /api/v1/bases/ HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched);
	find("GET /vendor/leaflet/images/a.png HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && m.nparams == 1 && mh_slice_eq(m.pvals[0], "images/a.png"));
	/* Routes propres au hub C (carte VBS, ROUTES_C_SEUL de tools/routes_rust.py). */
	find("GET /vendor/echarts/echarts.min.js?v=6.1.0 HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::vendor_echarts") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "echarts.min.js") && !strcmp(m.allow, "GET,HEAD") && !m.api);
	find("GET /geo/pays/FRA.json HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::geo") && mh_slice_eq(m.pvals[0], "pays/FRA.json"));
	find("HEAD /geo/index.json HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::geo"));
	find("POST /geo/index.json HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !strcmp(m.allow, "GET,HEAD"));
	/* Points de montage virtuels du caster (propre au C) : route de l'API, 405 au format JSON. */
	find("GET /api/v1/caster/status HTTP/1.1\r\n\r\n", &m);
	size_t api_body = m.max_body;
	find("GET /api/v1/caster/virtual HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::caster_virtual") && m.nparams == 0 && m.max_body == api_body);
	find("POST /api/v1/caster/virtual HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "GET,HEAD"));
	find("GET /api/v1/caster/virtual/x HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched);
	/* Réglage de la politique de sécurité de contenu et rapports de violation (propre au C,
	 * src/routes_securite.c). */
	find("GET /api/v1/security/csp HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::securite_csp_lire") && m.nparams == 0 && m.api &&
	      !strcmp(m.allow, "GET,HEAD,PUT"));
	find("PUT /api/v1/security/csp HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::securite_csp_regler") && m.max_body == api_body);
	find("POST /api/v1/security/csp HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "GET,HEAD,PUT"));
	find("POST /api/v1/security/csp-reports HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::securite_csp_rapport") && m.max_body == api_body);
	find("GET /api/v1/security/csp-reports HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "POST"));
	find("GET /api/v1/security HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched && m.api);
	/* Bases qui diffusent maintenant (propre au C, src/routes_bases_live.c) : chemin distinct de
	 * /bases/{mp}, une base nommée « bases-live » reste lisible. */
	find("GET /api/v1/bases-live?live=false HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_live") && m.nparams == 0 && m.api &&
	      m.max_body == api_body && !strcmp(m.allow, "GET,HEAD"));
	find("POST /api/v1/bases-live HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "GET,HEAD"));
	find("GET /api/v1/bases/bases-live HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "bases::get_one"));
	/* Journal des bases et réglages des données des bases (propre au C, src/routes_bases_journal.c). */
	find("GET /api/v1/bases/QVNT/events?limit=2 HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_events") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "QVNT") && m.api && !strcmp(m.allow, "GET,HEAD"));
	find("POST /api/v1/bases/QVNT/events HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "GET,HEAD"));
	find("GET /api/v1/bases-settings HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_reglages_lire") && !strcmp(m.allow, "GET,HEAD,PUT"));
	find("PUT /api/v1/bases-settings HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_reglages_regler") && m.max_body == api_body);
	/* Situation de l'antenne et données en plus des bases (propre au C, src/routes_bases_extras.c). */
	find("GET /api/v1/bases-extras?situation=roof HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_extras") && m.nparams == 0 && !strcmp(m.allow, "GET,HEAD"));
	find("PUT /api/v1/bases/QVNT/situation HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_situation") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "QVNT") && m.max_body == api_body && !strcmp(m.allow, "PUT"));
	find("GET /api/v1/bases/QVNT/situation HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !strcmp(m.allow, "PUT"));
	/* « Prévenir le propriétaire » (propre au C, src/routes_bases_avis.c). */
	find("POST /api/v1/bases/QVNT/notify-owner HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_notify_owner") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "QVNT") && m.max_body == api_body && !strcmp(m.allow, "POST"));
	/* Récepteurs de la Station d'une base (propre au C, src/routes_bases_extras.c). */
	find("GET /api/v1/bases/QVNT/receivers HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_receivers") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "QVNT") && !strcmp(m.allow, "GET,HEAD"));
	/* « Proposer au propriétaire » une mise à jour (propre au C, src/routes_bases_offres.c). */
	find("GET /api/v1/bases/QVNT/update-offers HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_offres_lire") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "QVNT") && !strcmp(m.allow, "GET,HEAD,POST"));
	find("POST /api/v1/bases/QVNT/update-offers HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bases_offres_proposer") && m.max_body == api_body);
	find("GET /api/v1/update-offers HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::offres_lire") && m.nparams == 0);
	find("POST /api/v1/update-offers/12/accept HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::offres_accepter") && m.nparams == 1 &&
	      mh_slice_eq(m.pvals[0], "12") && m.max_body == api_body);
	find("POST /api/v1/update-offers/12/refuse HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::offres_refuser"));
	find("POST /api/v1/update-offers/12/cancel HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::offres_retirer"));
	find("GET /api/v1/update-offers/summary HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::offres_bilan") && m.nparams == 0 && !strcmp(m.allow, "GET,HEAD"));
	find("GET /api/v1/update-offers/12/accept HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !strcmp(m.allow, "POST"));
	/* Fenêtres de maintenance déclarées (propre au C, src/routes_maintenance.c). */
	find("GET /api/v1/maintenance/windows HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::maintenance_list") && m.nparams == 0 &&
	      m.max_body == api_body && m.api && !strcmp(m.allow, "GET,HEAD,POST"));
	find("POST /api/v1/maintenance/windows HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::maintenance_create") && m.max_body == api_body);
	find("DELETE /api/v1/maintenance/windows HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "GET,HEAD,POST"));
	find("POST /api/v1/maintenance/windows/f-1796386200-a1b2/cancel HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::maintenance_cancel") && m.nparams == 1 &&
	      !strncmp(m.pnames[0], "{id}/", 5) && mh_slice_eq(m.pvals[0], "f-1796386200-a1b2") && m.max_body == api_body);
	find("GET /api/v1/maintenance/windows/f-1796386200-a1b2/cancel HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "POST"));
	find("GET /api/v1/maintenance/windows/f-1796386200-a1b2 HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched && m.api);
	find("GET /api/v1/maintenance HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched);
	/* Réglages du contrôle de bascule (propre au C, src/routes_bascule.c). */
	find("GET /api/v1/bascule/controle HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bascule_get") && m.nparams == 0 && m.max_body == api_body &&
	      m.api && !strcmp(m.allow, "GET,HEAD,PUT"));
	find("PUT /api/v1/bascule/controle HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::bascule_put") && m.max_body == api_body);
	find("POST /api/v1/bascule/controle HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api && !strcmp(m.allow, "GET,HEAD,PUT"));
	find("GET /api/v1/bascule/controle/x HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched);
	find("GET /api/v1/bascule HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.path_matched);
	find("GET /vendor/leaflet/echarts.min.js HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "core::vendor_leaflet"));
	find("GET http://hub/health?x HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "core::health"));
	find("POST /api/v1/rover/ppk HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && m.max_body == MH_LIMIT_ROVER_PPK);
	/* Routes déclarées hors du routeur imbriqué (mod.rs) : méthode refusée = 405 d'axum, corps
	 * vide (trouvé par la vérification de bout en bout, essai F-02 de audit_exterieur.rs). */
	find("OPTIONS /api/v1/updates/releases/upload HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !m.api && !strcmp(m.allow, "POST"));
	find("GET /api/v1/rover/ppk HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !m.api && !strcmp(m.allow, "POST"));
	find("DELETE /api/v1/receivers/firmwares/upload HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && !m.api && !strcmp(m.allow, "POST"));
	/* … mais pas leurs voisines du routeur imbriqué, ni l'appairage (limite propre, imbriqué). */
	find("DELETE /api/v1/rover/ppk/abc HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api);
	find("DELETE /api/v1/pairing HTTP/1.1\r\n\r\n", &m);
	CHECK(!m.route && m.path_matched && m.api);
	find("GET /api/v1/auth/forgot HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.allow, "GET,HEAD,POST"));
	/* Chaque route de la table a un motif lisible et une méthode connue. */
	size_t n = 0;
	for (const mh_route *r = mh_routes; r->method; r++, n++)
		CHECK(r->pattern[0] == '/' && strlen(r->method) >= 3);
	CHECK(n >= 250);
}

static mh_slice sl(const char *s)
{
	mh_slice x = {s, strlen(s)};
	return x;
}

/* garde.rs : host_attendu */
static void host_attendu(void)
{
	mh_strlist d = {0};
	CHECK(mh_strlist_push(&d, "hub.exemple.fr", 14) == 0);
	CHECK(mh_strlist_push(&d, "*.maison.lan", 12) == 0);
	const char *ok[] = {"192.168.1.7",   "192.168.1.7:8443",    "[::1]:8080",
			    "localhost:8080", "backoffice:8080",    "rtkc-hub.local",
			    "hub.exemple.fr", "HUB.exemple.fr.:443", "pi.maison.lan"};
	for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++)
		CHECK(mh_host_allowed(sl(ok[i]), &d));
	const char *ko[] = {"attaquant.example", "hub.exemple.fr.attaquant.example", ""};
	for (size_t i = 0; i < sizeof ko / sizeof ko[0]; i++)
		CHECK(!mh_host_allowed(sl(ko[i]), &d));
	mh_strlist_free(&d);
}

/* Propre au hub C : l'adresse d'un lien se reconstruit, l'en-tête Host n'est jamais recopié. */
static void host_reconstruit(void)
{
	static const struct {
		const char *host, *nom, *autorite;
	} ok[] = {
		{"192.168.1.7", "192.168.1.7", "192.168.1.7"},
		{"192.168.1.7:8080", "192.168.1.7", "192.168.1.7:8080"},
		{" HUB.Exemple.fr.:0443 ", "hub.exemple.fr", "hub.exemple.fr:443"},
		{"backoffice:65535", "backoffice", "backoffice:65535"},
		{"rtkc_hub-2.local:1", "rtkc_hub-2.local", "rtkc_hub-2.local:1"},
		{"[::1]", "::1", "[::1]"},
		{"[FD00::A]:8443", "fd00::a", "[fd00::a]:8443"},
		{"0xhub", "0xhub", "0xhub"},
	};
	static const char *const ko[] = {
		"", " ", ":80", ".", "hub:", "hub:0", "hub:65536", "hub:000080", "hub:+80", "hub:80a", "hub: 80",
		"hub:80:80", "hub:80@site.example", "[::1]@site.example", "[::1]:80@site.example", "[::1", "[]", "::1",
		"[::1]80", "[fe80::1%eth0]", "[192.168.1.7]", "[hub]", "hub@site.example", "hub/chemin", "hub?x", "hub#x",
		"hub\\x", "hub x", "hub\tx", "hub\nx", "hub%2ex", "a..b", ".hub", "-hub", "hub-", "h\u00fcb",
		"134744072", "0x8080808", "0x", "8.8.2056", "1.2.3.4.5", "010.0.0.1", "hub.0x7f",
	};
	mh_buf nom, a;
	mh_buf_init(&nom, 1024);
	mh_buf_init(&a, 1024);
	for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
		CHECK(mh_host_autorite(sl(ok[i].host), &nom, &a));
		CHECK(nom.data && !strcmp(nom.data, ok[i].nom));
		CHECK(a.data && !strcmp(a.data, ok[i].autorite));
	}
	for (size_t i = 0; i < sizeof ko / sizeof ko[0]; i++) {
		CHECK(!mh_host_autorite(sl(ko[i]), &nom, &a));
		CHECK(nom.len == 0 && a.len == 0);
	}
	/* Octet nul au milieu, partie de 64 caractères, nom de 254 caractères. */
	char longs[254];
	memset(longs, 'a', sizeof longs);
	CHECK(!mh_host_autorite((mh_slice){"hub\0x", 5}, &nom, &a));
	CHECK(mh_host_autorite((mh_slice){longs, 63}, &nom, &a));
	CHECK(!mh_host_autorite((mh_slice){longs, 64}, &nom, &a));
	for (size_t i = 49; i < sizeof longs; i += 50)
		longs[i] = '.';
	CHECK(mh_host_autorite((mh_slice){longs, 253}, &nom, &a));
	CHECK(!mh_host_autorite((mh_slice){longs, 254}, &nom, &a));
	mh_buf_free(&nom);
	mh_buf_free(&a);
}

static const char *origin(const char *raw, const mh_strlist *allowed)
{
	mh_http_head h;
	CHECK(parse(raw, &h) > 0);
	return mh_origin_allowed(&h, allowed);
}

/* garde.rs : origine_du_hub_ou_declaree */
static void origine(void)
{
	mh_strlist a = {0};
	CHECK(mh_strlist_push(&a, "https://outil.exemple.fr", 24) == 0);
	CHECK(!origin("POST / HTTP/1.1\r\nOrigin: http://192.168.1.7\r\nHost: 192.168.1.7\r\n\r\n", &a));
	CHECK(!origin("POST / HTTP/1.1\r\nOrigin: https://192.168.1.7:8443\r\nHost: 192.168.1.7:8443\r\n\r\n", &a));
	CHECK(!origin("POST / HTTP/1.1\r\nOrigin: https://outil.exemple.fr\r\nHost: 192.168.1.7\r\n\r\n", &a));
	CHECK(!origin("POST / HTTP/1.1\r\nHost: 192.168.1.7\r\n\r\n", &a));
	CHECK(origin("POST / HTTP/1.1\r\nOrigin: https://site.example\r\nHost: 192.168.1.7\r\n\r\n", &a));
	CHECK(origin("POST / HTTP/1.1\r\nOrigin: null\r\nHost: 192.168.1.7\r\n\r\n", &a));
	CHECK(origin("POST / HTTP/1.1\r\nOrigin: http://192.168.1.7:81\r\nHost: 192.168.1.7\r\n\r\n", &a));
	CHECK(origin("POST / HTTP/1.1\r\nSec-Fetch-Site: cross-site\r\nHost: 192.168.1.7\r\n\r\n", &a));
	mh_strlist_free(&a);
	mh_http_head h;
	CHECK(parse("GET / HTTP/1.1\r\nUpgrade: WebSocket\r\n\r\n", &h) > 0 && mh_is_write(&h));
	CHECK(parse("GET / HTTP/1.1\r\n\r\n", &h) > 0 && !mh_is_write(&h));
	CHECK(parse("FOO / HTTP/1.1\r\n\r\n", &h) > 0 && mh_is_write(&h));
}

static void ip(const char *s, unsigned char out[16], size_t *len)
{
	CHECK(mh_ip_parse(s, strlen(s), out, len));
	mh_ip_canonical(out, len);
}

/* clientip.rs : mandataires */
static void mandataires(void)
{
	mh_netlist t;
	CHECK(mh_netlist_parse("127.0.0.1, 172.16.0.0/12,  bad, ::1", &t) == 3);
	unsigned char peer[16], want[16], got[16];
	size_t pl, wl, gl;
	mh_http_head h;
#define RESOLVE(PEER, XFF, WANT)                                                                   \
	do {                                                                                       \
		char raw[512];                                                                     \
		snprintf(raw, sizeof raw, "GET / HTTP/1.1\r\n%s\r\n", XFF);                        \
		CHECK(parse(raw, &h) > 0);                                                         \
		ip(PEER, peer, &pl);                                                               \
		ip(WANT, want, &wl);                                                               \
		mh_client_ip(peer, pl, &h, &t, got, &gl);                                          \
		CHECK(gl == wl && !memcmp(got, want, gl));                                         \
	} while (0)
	RESOLVE("203.0.113.9", "X-Forwarded-For: 1.2.3.4\r\n", "203.0.113.9");
	RESOLVE("172.18.0.1", "X-Forwarded-For: 198.51.100.7\r\n", "198.51.100.7");
	RESOLVE("127.0.0.1", "X-Forwarded-For: 1.2.3.4, 198.51.100.7, 172.18.0.5\r\n", "198.51.100.7");
	RESOLVE("127.0.0.1", "", "127.0.0.1");
	RESOLVE("127.0.0.1", "X-Forwarded-For: pas-une-adresse\r\n", "127.0.0.1");
	RESOLVE("::ffff:172.18.0.1", "X-Forwarded-For: 198.51.100.7\r\n", "198.51.100.7");
	mh_net n;
	CHECK(!mh_net_parse("10.0.0.0/33", 11, &n));
	CHECK(mh_net_parse(" 10.0.0.0/+8 ", 13, &n) && n.prefix == 8);
	mh_netlist_free(&t);
}

static void config_et_texte(void)
{
	/* Un document qui n'a pas pu être créé (mémoire) : l'écriture échoue, sans plantage. */
	mh_buf vide;
	mh_buf_init(&vide, 1024);
	CHECK(mh_json_dump_pretty(nullptr, &vide) != 0);
	mh_buf_free(&vide);
	const char *on[] = {"on", "ON", " 1 ", "yes", "true"};
	const char *off[] = {"off", "0", "no", "False"};
	const char *bad[] = {"", "oui", "2", "enabled"};
	for (size_t i = 0; i < 5; i++)
		CHECK(mh_on_off(on[i]) == 1);
	for (size_t i = 0; i < 4; i++)
		CHECK(mh_on_off(off[i]) == 0);
	for (size_t i = 0; i < 4; i++)
		CHECK(mh_on_off(bad[i]) == -1);
	size_t a, n;
	const char *s = "\xe3\x80\x80 x y\xc2\xa0\t";
	mh_trim_unicode(s, strlen(s), &a, &n);
	CHECK(a == 4 && n == 3);
	mh_trim_unicode("   ", 3, &a, &n);
	CHECK(n == 0);
	CHECK(mh_utf8_chars("é€x", 6) == 3);
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_form_encode("a b&é", 6, &b);
	CHECK(!mh_buf_failed(&b) && !strcmp(b.data, "a+b%26%C3%A9"));
	mh_buf_free(&b);
	/* tampon borné : aucune croissance au-delà du plafond */
	mh_buf_init(&b, 4);
	mh_buf_put(&b, "abcd", 4);
	CHECK(!mh_buf_failed(&b));
	mh_buf_put(&b, "e", 1);
	CHECK(mh_buf_failed(&b) && b.len == 4);
	mh_buf_free(&b);
	mh_buf_init(&b, 0);
	CHECK(mh_pct_decode(sl("a%2Fb%zz"), &b, false) == 0 && !strcmp(b.data, "a/b%zz"));
	mh_buf_reset(&b);
	CHECK(mh_pct_decode(sl("%ff"), &b, false) == -1);
	mh_buf_free(&b);
}

/* QR code (mfa::qr_svg) : empreintes SHA-256 des SVG du hub Rust (oracle) pour quatre textes ;
 * adresse otpauth et base32 de mfa.rs. Le nom affiché des essais est « Hub essai » : un nom fixe,
 * qui ne dépend pas du nom par défaut du hub (MH_TOTP_ISSUER_DEFAUT). L'équivalence complète est mesurée par compare_mfa.py. */
static void qr_code(void)
{
	static const char *const in[4] = {
		"otpauth://totp/Hub%20essai:admin%40hub?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Hub%20essai&algorithm=SHA1&digits=6&period=30",
		"HELLO WORLD", "01234567890123456789", "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe3\x83\x86\xe3\x82\xad\xe3\x82\xb9\xe3\x83\x88"};
	static const char *const want[4] = {
		"bef4c15cd9b68837405364696a74d8c9978c28b6fc05d91c13b6c820a7bbe5bf",
		"965548ddf059fd5673b07665863a83793acaac8beb75a065a33ea1f9cc7623dc",
		"47a5e0bdea81b6fd99849c04480d29136b5461b36c8026ecdc57e8fc70380add",
		"b12eb99231b589f55bf9ab91bb207136d88c3cd67b42f6759a964c617daea696"};
	for (int k = 0; k < 4; k++) {
		mh_buf svg;
		mh_buf_init(&svg, 0);
		CHECK(mh_qr_svg(in[k], strlen(in[k]), &svg) == 0);
		unsigned char h[32];
		char hex[65];
		SHA256((const unsigned char *)svg.data, svg.len, h);
		for (int i = 0; i < 32; i++)
			snprintf(hex + 2 * i, 3, "%02x", h[i]);
		CHECK(!strcmp(hex, want[k]));
		mh_buf_free(&svg);
	}
	/* trop long pour la version 40 (2 332 octets en mode octet, niveau M) : erreur */
	char *big = malloc(2332);
	CHECK(big != nullptr);
	if (big) {
		memset(big, 'a', 2332);
		mh_buf svg;
		mh_buf_init(&svg, 0);
		CHECK(mh_qr_svg(big, 2331, &svg) == 0);
		mh_buf_reset(&svg);
		CHECK(mh_qr_svg(big, 2332, &svg) != 0);
		mh_buf_free(&svg);
		free(big);
	}
	/* Les 20 octets ASCII « 12345678901234567890 », sans zéro final (clé de la RFC 6238). */
	static const unsigned char sec[20] = {'1', '2', '3', '4', '5', '6', '7', '8', '9', '0',
					      '1', '2', '3', '4', '5', '6', '7', '8', '9', '0'};
	mh_buf u;
	mh_buf_init(&u, 0);
	mh_otpauth_uri("Hub essai", 9, "\xc3\x89lo@hub", 8, sec, sizeof sec, &u);
	CHECK(!mh_buf_failed(&u) &&
	      !strcmp(u.data, "otpauth://totp/Hub%20essai:%C3%89lo%40hub?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ&issuer=Hub%20essai&algorithm=SHA1&digits=6&period=30"));
	mh_buf_free(&u);
}

/* Nom affiché dans l'application d'authentification (HUB_TOTP_ISSUER, hub C seulement) :
 * 1 à 64 octets d'UTF-8 valide, sans « : » (il sépare le nom du compte dans l'adresse otpauth),
 * sans caractère de contrôle, sans blanc au début ni à la fin ; absent ou blanc : nom par défaut. */
static void nom_affiche_totp(void)
{
	static const char *const bons[] = {"Hub essai", MH_TOTP_ISSUER_DEFAUT, "R\xc3\xa9seau RTK du Lot",
					   "a", "x/y (2026) #1 & co"};
	for (size_t i = 0; i < sizeof bons / sizeof bons[0]; i++)
		CHECK(mh_totp_issuer_valide(bons[i], strlen(bons[i])));
	char long64[65], long65[66];
	memset(long64, 'h', 64);
	long64[64] = 0;
	memset(long65, 'h', 65);
	long65[65] = 0;
	CHECK(mh_totp_issuer_valide(long64, 64));
	CHECK(!mh_totp_issuer_valide(long65, 65));
	static const char *const mauvais[] = {"", "Hub:essai", ":", "Hub\x01", "Hub\x7f", "Hub\tessai",
					      "Hub\nessai", " Hub", "Hub ", "\xff", "\xc3", "\xe2\x80\xa8x"};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++)
		CHECK(!mh_totp_issuer_valide(mauvais[i], strlen(mauvais[i])));
	CHECK(!mh_totp_issuer_valide("Hub\0essai", 9));
	CHECK(!mh_totp_issuer_valide(nullptr, 0));

	/* lecture par la configuration (valeurs d'essai factices) */
	char err[256];
	mh_config c;
	CHECK(setenv("JWT_SECRET", "secret-factice-pour-essai-0123456789abcdef", 1) == 0);
	CHECK(setenv("DATABASE_URL", "postgres://essai:factice@127.0.0.1:1/essai", 1) == 0);
	CHECK(setenv("MAPI_PASSWORD", "mot-de-passe-factice", 1) == 0);
	CHECK(unsetenv("HUB_TOTP_ISSUER") == 0);
	CHECK(mh_config_from_env(&c, err, sizeof err) == 0);
	CHECK(c.totp_issuer && !strcmp(c.totp_issuer, MH_TOTP_ISSUER_DEFAUT));
	mh_config_free(&c);
	CHECK(setenv("HUB_TOTP_ISSUER", " \t ", 1) == 0);
	CHECK(mh_config_from_env(&c, err, sizeof err) == 0);
	CHECK(c.totp_issuer && !strcmp(c.totp_issuer, MH_TOTP_ISSUER_DEFAUT));
	mh_config_free(&c);
	CHECK(setenv("HUB_TOTP_ISSUER", "Hub essai", 1) == 0);
	CHECK(mh_config_from_env(&c, err, sizeof err) == 0);
	CHECK(c.totp_issuer && !strcmp(c.totp_issuer, "Hub essai"));
	mh_config_free(&c);
	CHECK(setenv("HUB_TOTP_ISSUER", "Hub:essai", 1) == 0);
	CHECK(mh_config_from_env(&c, err, sizeof err) != 0 && !strncmp(err, "HUB_TOTP_ISSUER : ", sizeof "HUB_TOTP_ISSUER : " - 1));
	CHECK(unsetenv("HUB_TOTP_ISSUER") == 0 && unsetenv("JWT_SECRET") == 0 && unsetenv("DATABASE_URL") == 0 &&
	      unsetenv("MAPI_PASSWORD") == 0);
}

/* Adresse du code source de la version servie (HUB_SOURCE_URL) : le dépôt public d'origine, ou celle
 * de l'exploitant, en https seulement ; toute autre arrête le démarrage, sans la recopier. */
static void adresse_du_code_source(void)
{
	char err[256];
	mh_config c;
	CHECK(setenv("JWT_SECRET", "secret-factice-pour-essai-0123456789abcdef", 1) == 0);
	CHECK(setenv("DATABASE_URL", "postgres://essai:factice@127.0.0.1:1/essai", 1) == 0);
	CHECK(setenv("MAPI_PASSWORD", "mot-de-passe-factice", 1) == 0);
	CHECK(unsetenv("HUB_SOURCE_URL") == 0);
	CHECK(mh_config_from_env(&c, err, sizeof err) == 0);
	CHECK(c.source_url && !strcmp(c.source_url, "https://github.com/rtk-community/rtkc-hub"));
	mh_config_free(&c);
	CHECK(setenv("HUB_SOURCE_URL", " ", 1) == 0);
	CHECK(mh_config_from_env(&c, err, sizeof err) == 0);
	CHECK(c.source_url && !strcmp(c.source_url, MH_SOURCE_URL_DEFAUT));
	mh_config_free(&c);
	static const char *const bonnes[] = {"https://git.exemple.org/reseau/rtkc-hub", "https://exemple.org",
					     "https://exemple.org:8443/~reseau/hub-1.0.0.tar.gz", "https://10.0.0.5/hub/"};
	for (size_t i = 0; i < sizeof bonnes / sizeof bonnes[0]; i++) {
		CHECK(setenv("HUB_SOURCE_URL", bonnes[i], 1) == 0);
		CHECK(mh_config_from_env(&c, err, sizeof err) == 0);
		CHECK(c.source_url && !strcmp(c.source_url, bonnes[i])); /* telle qu'écrite */
		mh_config_free(&c);
	}
	static const char *const mauvaises[] = {"http://exemple.org/hub", "exemple.org/hub", "javascript:alert(1)", "/source",
						"//exemple.org/hub", "https://", "https://nom:secret@exemple.org/hub",
						"https://exemple.org/hub?x=1", "https://exemple.org/\"><b>",
						"https://exemple.org/hub\r\nx: y", "https://localhost/hub", "https://127.0.0.1/hub"};
	for (size_t i = 0; i < sizeof mauvaises / sizeof mauvaises[0]; i++) {
		CHECK(setenv("HUB_SOURCE_URL", mauvaises[i], 1) == 0);
		CHECK(mh_config_from_env(&c, err, sizeof err) != 0 && !strncmp(err, "HUB_SOURCE_URL : ", sizeof "HUB_SOURCE_URL : " - 1) &&
		      !strstr(err, "exemple.org") && !strstr(err, "secret"));
	}
	CHECK(unsetenv("HUB_SOURCE_URL") == 0 && unsetenv("JWT_SECRET") == 0 && unsetenv("DATABASE_URL") == 0 &&
	      unsetenv("MAPI_PASSWORD") == 0);
	/* la route est là, sans compte à lire dans son chemin, et fermée aux comptes IA comme toute nouvelle route */
	mh_match m;
	find("GET /source HTTP/1.1\r\n\r\n", &m);
	CHECK(m.route && !strcmp(m.route->rust, "c_seul::code_source") && m.nparams == 0 && !strcmp(m.allow, "GET,HEAD"));
	CHECK(!portee_ia("GET", "/source"));
}

/* RFC 6238, annexe B (SHA-1), ramené à 6 chiffres ; secret scellé ouvert à l'identique. */
static void double_authentification(void)
{
	const unsigned char k[] = "12345678901234567890";
	CHECK(mh_totp_code_at(k, 20, 59 / 30) == 287082);
	CHECK(mh_totp_code_at(k, 20, 1111111109 / 30) == 81804);
	CHECK(mh_totp_code_at(k, 20, 1234567890 / 30) == 5924);
	int64_t step = 0;
	CHECK(mh_totp_verify(k, 20, "287 082", 7, 59, 0, &step) && step == 1);
	CHECK(!mh_totp_verify(k, 20, "287082", 6, 59, 1, &step)); /* déjà utilisé */
	CHECK(!mh_totp_verify(k, 20, "28708", 5, 59, 0, &step));
	CHECK(!mh_totp_verify(k, 20, "２87082", 8, 59, 0, &step)); /* chiffre non ASCII */
	char *sealed = mh_mfa_seal("secret-jwt-d-essai", k, 20);
	unsigned char out[64];
	size_t n = 0;
	CHECK(sealed && !strncmp(sealed, "v1:", 3));
	CHECK(sealed && mh_mfa_open("secret-jwt-d-essai", sealed, out, sizeof out, &n) == 0 && n == 20 &&
	      !memcmp(out, k, 20));
	CHECK(sealed && mh_mfa_open("autre-secret", sealed, out, sizeof out, &n) != 0);
	free(sealed);
	char codes[MH_RECOVERY_CODES][12];
	CHECK(mh_recovery_codes(codes) == 0 && strlen(codes[0]) == 11 && codes[0][5] == '-');
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_normalize_recovery("ab-cd e1", 8, &b);
	CHECK(!mh_buf_failed(&b) && !strcmp(b.data, "ABCDE1"));
	mh_buf_free(&b);
}

/* securite.rs : Lockout ; rover_devices.rs : Limiter. */
static void quotas(void)
{
	mh_counter *l = mh_logins();
	for (int i = 0; i < 5; i++)
		CHECK(mh_lockout_fail(l, "essai", 100.0) == 0);
	CHECK(mh_lockout_fail(l, "essai", 100.0) == 30);
	CHECK(mh_lockout_locked(l, "essai", 110.5) == 19);
	CHECK(mh_lockout_fail(l, "essai", 101.0) == 60);
	CHECK(mh_lockout_locked(l, "essai", 200.0) == 0);
	CHECK(mh_lockout_fail(l, "essai", 5000.0) == 0); /* oublié après une heure */
	mh_lockout_success(l, "essai");
	CHECK(mh_lockout_locked(l, "essai", 5000.0) == 0);
	mh_counter *q = mh_limiter();
	for (int i = 0; i < 10; i++)
		CHECK(mh_limiter_check(q, "login:x", 10.0, 50.0) == 0);
	CHECK(mh_limiter_check(q, "login:x", 10.0, 50.0) == 6);
	CHECK(mh_limiter_check(q, "login:x", 10.0, 56.0) == 0);
	/* Table des verrouillages remplie par des noms au hasard : le verrouillage en cours reste
	 * (avant, la table entière était vidée et le compte attaqué redevenait essayable). */
	for (int i = 0; i < 6; i++)
		(void)mh_lockout_fail(l, "cible", 6000.0);
	CHECK(mh_lockout_locked(l, "cible", 6001.0) > 0);
	char cle[32];
	for (int i = 0; i < 60000; i++) {
		snprintf(cle, sizeof cle, "bruit-%d", i);
		(void)mh_lockout_fail(l, cle, 6001.0);
	}
	CHECK(mh_lockout_locked(l, "cible", 6002.0) > 0);
	/* Limiteur : sous un afflux de clés distinctes, la table cesse de grandir (clé nouvelle
	 * refusée, 60 s), et une clé déjà connue reste servie. */
	CHECK(mh_limiter_check(q, "connue", 10.0, 60.0) == 0);
	uint64_t dernier = 0;
	for (int i = 0; i < 900000 && dernier == 0; i++) {
		snprintf(cle, sizeof cle, "afflux-%d", i);
		dernier = mh_limiter_check(q, cle, 10.0, 60.0);
	}
	CHECK(dernier == 60);
	CHECK(mh_limiter_check(q, "connue", 10.0, 60.0) == 0);
	mh_counters_free();
}

/* Messages relevés sur le hub Rust (axum 0.8, serde_json 1.0.154). */
static const char *serde_msg(const char *body, mh_buf *err)
{
	mh_field f[3] = {{.name = "username", .type = MH_T_STR},
			 {.name = "password", .type = MH_T_STR},
			 {.name = "totp", .type = MH_T_OPT_STR, .dflt = true}};
	mh_buf_reset(err);
	if (mh_serde_struct(body, strlen(body), "Login", f, 3, err) == 0) {
		mh_fields_free(f, 3);
		return "ok";
	}
	return err->data;
}

static void corps_json(void)
{
	mh_buf e;
	mh_buf_init(&e, 0);
	CHECK(!strcmp(serde_msg("{\"username\":\"x\"}", &e),
		      "Failed to deserialize the JSON body into the target type: missing field `password` at line 1 column 16"));
	CHECK(!strcmp(serde_msg("{\"username\":5,\"password\":\"y\"}", &e),
		      "Failed to deserialize the JSON body into the target type: username: invalid type: integer `5`, expected a string at line 1 column 13"));
	CHECK(!strcmp(serde_msg("{\"username\":[1],\"password\":\"y\"}", &e),
		      "Failed to deserialize the JSON body into the target type: username: invalid type: sequence, expected a string at line 1 column 12"));
	CHECK(!strcmp(serde_msg("{\"username\":\"a\",\"username\":\"b\",\"password\":\"y\"}", &e),
		      "Failed to deserialize the JSON body into the target type: duplicate field `username` at line 1 column 26"));
	CHECK(!strcmp(serde_msg("{\"username\":\"a\",", &e),
		      "Failed to parse the request body as JSON: EOF while parsing a value at line 1 column 16"));
	CHECK(!strcmp(serde_msg("xx", &e), "Failed to parse the request body as JSON: expected value at line 1 column 1"));
	CHECK(!strcmp(serde_msg("", &e), "Failed to parse the request body as JSON: EOF while parsing a value at line 1 column 0"));
	CHECK(!strcmp(serde_msg("{\"username\":\"a\",\"password\":\"b\"} x", &e),
		      "Failed to parse the request body as JSON: trailing characters at line 1 column 33"));
	CHECK(!strcmp(serde_msg("{\"username\":\"a\",\"password\":\"b\",\"totp\":5}", &e),
		      "Failed to deserialize the JSON body into the target type: totp: invalid type: integer `5`, expected a string at line 1 column 39"));
	CHECK(!strcmp(serde_msg("[\"a\",\"b\"]", &e), "ok"));
	CHECK(!strcmp(serde_msg("[\"a\"]", &e),
		      "Failed to deserialize the JSON body into the target type: invalid length 1, expected struct Login with 3 elements at line 1 column 5"));
	/* Clé propre au hub C : lue dans un objet, hors de la forme liste (celle du Rust). */
	mh_field f[2] = {{.name = "n", .type = MH_T_I64}, {.name = "plus", .type = MH_T_OPT_BOOL, .c_seul = true}};
	mh_buf_reset(&e);
	CHECK(mh_serde_struct("{\"n\":1,\"plus\":true}", 19, "S", f, 2, &e) == 0 && f[1].present && f[1].b);
	mh_field g[2] = {{.name = "n", .type = MH_T_I64}, {.name = "plus", .type = MH_T_OPT_BOOL, .c_seul = true}};
	CHECK(mh_serde_struct("[7]", 3, "S", g, 2, &e) == 0 && g[0].i == 7 && !g[1].present);
	CHECK(mh_serde_struct("[7,true]", 8, "S", g, 2, &e) != 0);
	mh_buf_free(&e);
	CHECK(mh_json_content_type("application/json; charset=utf-8", 31));
	CHECK(mh_json_content_type("Application/vnd.x+JSON", 22));
	CHECK(!mh_json_content_type("text/json", 9));
	char t[64];
	CHECK(mh_pg_ts_rfc3339("2026-11-20 03:03:00.12+00", false, t) == 0 && !strcmp(t, "2026-11-20T03:03:00.120+00:00"));
	CHECK(mh_pg_ts_rfc3339("2026-11-20 03:03:00.123456+00", true, t) == 0 && !strcmp(t, "2026-11-20T03:03:00.123456Z"));
	CHECK(mh_pg_ts_rfc3339("2026-11-20 03:03:00+00", true, t) == 0 && !strcmp(t, "2026-11-20T03:03:00Z"));
	CHECK(mh_pg_ts_rfc3339("2026-11-20 03:03:00+02", true, t) != 0);
}

/* WebSocket : clé d'acceptation (exemple de la RFC 6455), trames du client. */
static void websocket(void)
{
	char acc[29];
	mh_ws_accept("dGhlIHNhbXBsZSBub25jZQ==", 24, acc);
	CHECK(!strcmp(acc, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
	mh_ws_reader r;
	mh_ws_reader_init(&r);
	mh_ws_kind k;
	unsigned char ping[125];
	size_t pl;
	/* ping masqué « Hello » (RFC 6455, 5.7) */
	static const unsigned char p1[] = {0x89, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
	CHECK(mh_ws_read(&r, p1, sizeof p1, &k, ping, &pl) == (long)sizeof p1 && k == MH_WS_PING && pl == 5 &&
	      !memcmp(ping, "Hello", 5));
	CHECK(mh_ws_read(&r, p1, 5, &k, ping, &pl) == 0);
	/* texte non masqué : refusé (serveur) */
	static const unsigned char p2[] = {0x81, 0x05, 'H', 'e', 'l', 'l', 'o'};
	CHECK(mh_ws_read(&r, p2, sizeof p2, &k, ping, &pl) == -1);
	/* fragment masqué puis suite */
	static const unsigned char f1[] = {0x01, 0x81, 0, 0, 0, 0, 'a'}, f2[] = {0x80, 0x81, 0, 0, 0, 0, 'b'};
	CHECK(mh_ws_read(&r, f1, sizeof f1, &k, ping, &pl) == (long)sizeof f1 && k == MH_WS_NONE);
	CHECK(mh_ws_read(&r, f2, sizeof f2, &k, ping, &pl) == (long)sizeof f2 && k == MH_WS_TEXT);
	CHECK(mh_ws_read(&r, f2, sizeof f2, &k, ping, &pl) == -1); /* suite sans début */
	mh_ws_reader_free(&r);
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_ws_frame(1, "x", 1, &b);
	CHECK(b.len == 3 && (unsigned char)b.data[0] == 0x81 && b.data[1] == 1);
	mh_buf_free(&b);
}

/* Audit P-02 : corps prêté (mh_resp_static). Les octets envoyés (tête puis corps par référence)
 * sont ceux d'une réponse copiée (mh_resp_text) ; HEAD ne prête rien ; une réponse réécrite
 * ensuite (erreur JSON) ne garde pas le corps prêté. */
static void corps_prete(void)
{
	static const char page[] = "<!doctype html><title>x</title>";
	for (int head = 0; head < 2; head++) {
		mh_ctx a, b;
		memset(&a, 0, sizeof a);
		memset(&b, 0, sizeof b);
		mh_resp_init(&a.resp);
		mh_resp_init(&b.resp);
		mh_resp_text(&a, 200, "text/html; charset=utf-8", page, sizeof page - 1);
		mh_resp_static(&b, 200, "text/html; charset=utf-8", page, sizeof page - 1);
		CHECK(b.resp.body.len == 0 && b.resp.body_ref == page);
		mh_buf ca, cb;
		mh_buf_init(&ca, 0);
		mh_buf_init(&cb, 0);
		const char *ref = nullptr;
		size_t rl = 0;
		CHECK(mh_resp_serialize(&a.resp, 1, head, true, false, false, &ca) == 0);
		CHECK(mh_resp_serialize_ref(&b.resp, 1, head, true, false, false, &cb, &ref, &rl) == 0);
		CHECK(head ? (ref == nullptr && rl == 0) : (ref == page && rl == sizeof page - 1));
		mh_buf_put(&cb, ref ? ref : "", rl);
		/* Même tête (la date peut changer d'une seconde : comparée sans elle) et même corps. */
		const char *da = strstr(ca.data, "date: "), *db_ = strstr(cb.data, "date: ");
		CHECK(da && db_ && da - ca.data == db_ - cb.data && !memcmp(ca.data, cb.data, (size_t)(da - ca.data)));
		CHECK(ca.len == cb.len && !memcmp(ca.data + ca.len - (head ? 0 : sizeof page - 1),
						cb.data + cb.len - (head ? 0 : sizeof page - 1), head ? 0 : sizeof page - 1));
		/* mh_resp_serialize sur un corps prêté le recopie : mêmes octets. */
		mh_buf cc;
		mh_buf_init(&cc, 0);
		CHECK(mh_resp_serialize(&b.resp, 1, head, true, false, false, &cc) == 0 && cc.len == ca.len);
		mh_buf_free(&cc);
		mh_buf_free(&ca);
		mh_buf_free(&cb);
		/* Réponse réécrite après coup : le corps prêté est oublié. */
		mh_resp_json(&b, 500, json_pack("{s:s}", "error", "x"));
		CHECK(b.resp.body_ref == nullptr && b.resp.body_ref_len == 0 && b.resp.body.len > 0);
		mh_resp_free(&a.resp);
		mh_resp_free(&b.resp);
	}
}

/* Alertes du démarrage (securite::verifier_demarrage) : mêmes cas que l'essai Rust
 * demarrage_hors_reseau_local_ou_sans_connexion, puis la lecture de HUB_PUBLISHED_ADMIN. */
struct releve_demarrage {
	int n;
	char cles[12][96];
	bool que_faire;
};

static void note_demarrage(void *ctx, const char *cle, const char *message)
{
	struct releve_demarrage *r = ctx;
	if (r->n < 12)
		snprintf(r->cles[r->n], sizeof r->cles[0], "%s", cle);
	r->n++;
	r->que_faire = r->que_faire && strstr(message, "Cause probable") && strstr(message, "Que faire");
}

static int demarrage(bool off, const char *pub, size_t len, struct releve_demarrage *r)
{
	memset(r, 0, sizeof *r);
	r->que_faire = true;
	return mh_securite_verifier_demarrage(off, pub, len, note_demarrage, r);
}

#define DEM(off, s, r) demarrage(off, s, sizeof(s) - 1, r)

static void alertes_demarrage(void)
{
	struct releve_demarrage r;
	CHECK(DEM(false, "127.0.0.1:80,192.168.1.7:80", &r) == 0 && r.n == 0);
	CHECK(DEM(true, "0.0.0.0:80,203.0.113.4:8443,[::]:80", &r) == 4 && r.n == 4 && r.que_faire);
	CHECK(strcmp(r.cles[0], "demarrage:sans-connexion") == 0);
	CHECK(strcmp(r.cles[1], "demarrage:publication:0.0.0.0:80") == 0);
	CHECK(strcmp(r.cles[2], "demarrage:publication:203.0.113.4:8443") == 0);
	CHECK(strcmp(r.cles[3], "demarrage:publication:[::]:80") == 0);
	/* Variable absente, vide, ou UTF-8 invalide (std::env::var en erreur) : rien à publier. */
	CHECK(demarrage(false, nullptr, 0, &r) == 0 && r.n == 0);
	CHECK(demarrage(true, nullptr, 0, &r) == 1 && r.n == 1);
	CHECK(DEM(false, "", &r) == 0);
	CHECK(DEM(false, "0.0.0.0:80,\xff", &r) == 0 && r.n == 0);
	/* Morceaux vides écartés, blancs Unicode retirés (U+00A0 compris) ; la clé garde l'adresse
	 * débarrassée de ses blancs. */
	CHECK(DEM(false, " ,, \xc2\xa0" "0.0.0.0:80\t ,", &r) == 1 && strcmp(r.cles[0], "demarrage:publication:0.0.0.0:80") == 0);
	/* Adresses locales : boucle, privées, lien local, ULA, IPv4 dans IPv6, crochets multiples. */
	CHECK(DEM(false, "10.1.2.3:80,172.16.0.1:80,172.31.255.255:1,169.254.1.1:80,[::1]:80,[fd00::1]:443,[fe80::1]:80,[::ffff:192.168.0.1]:80,[[127.0.0.1]]:80", &r) == 0);
	/* Hors réseau local, ou illisibles : 172.32/12, nom de machine, « ::1 » sans crochets ni port
	 * (hôte « : »), zéros en tête, IPv4 dans IPv6 publique, adresse sans port. */
	CHECK(DEM(false, "172.32.0.1:80,hub.exemple.invalid:80,::1,010.0.0.1:80,[::ffff:8.8.8.8]:80,8.8.8.8", &r) == 6 && r.n == 6);
	CHECK(strcmp(r.cles[2], "demarrage:publication:::1") == 0);
	CHECK(strcmp(r.cles[5], "demarrage:publication:8.8.8.8") == 0);
	/* Hôte vide après le retrait des crochets : pas d'alerte (comme !host.is_empty()). */
	CHECK(DEM(false, ":80,[]:80,[]", &r) == 0);
	/* Sans port, une adresse locale reste locale. */
	CHECK(DEM(false, "192.168.1.7", &r) == 0);
	/* Lecture arrêtée au premier octet nul (comme getenv) ; hôte trop long : illisible, alerte. */
	CHECK(demarrage(false, "1.2.3.4\0,8.8.8.8:80", 18, &r) == 1 && strcmp(r.cles[0], "demarrage:publication:1.2.3.4") == 0);
	CHECK(demarrage(false, "192.168.1.7\0,8.8.8.8:80", 22, &r) == 0);
	CHECK(DEM(false, "[0000:0000:0000:0000:0000:ffff:192.168.255.255]:80", &r) == 0);
	CHECK(DEM(false, "[00000:0000:0000:0000:0000:ffff:192.168.255.255]:80", &r) == 1);
}

int main(void)
{
	websocket();
	double_authentification();
	qr_code();
	nom_affiche_totp();
	adresse_du_code_source();
	quotas();
	corps_json();
	lecture_http();
	morceaux();
	morceaux_au_fil_de_l_eau();
	limite_du_corps();
	portee_du_compte_ia();
	tete_par_petits_bouts();
	adresse_abregee();
	routeur();
	garde_du_tunnel();
	host_attendu();
	host_reconstruit();
	origine();
	mandataires();
	config_et_texte();
	corps_prete();
	alertes_demarrage();
	printf("test_socle : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
