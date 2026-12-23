/*
 * Lecture d'une requête HTTP/1.x (sans réseau : fonctions pures, fuzzées par fuzz/fuzz_http.c).
 *
 * Remplace llhttp, prévu par architecture.md mais absent des paquets Ubuntu 24.04 : une lecture
 * stricte et bornée de ce dont le hub a besoin (ligne de requête, en-têtes, corps par
 * Content-Length ou en morceaux). Toutes les chaînes sont des tranches (pointeur, longueur) dans le
 * tampon de l'appelant, qui doit rester en vie et inchangé tant qu'on lit `mh_http_head`.
 */
#ifndef MH_HTTP_H
#define MH_HTTP_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#include "buf.h"

typedef struct {
	const char *p;
	size_t n;
} mh_slice;

typedef struct {
	mh_slice name;
	mh_slice value;
} mh_http_header;

/* Mêmes plafonds que hyper (serveur d'axum) : 100 en-têtes, tête de 8 Kio + 100 × 4 Kio. */
#define MH_HTTP_MAX_HEADERS 100
#define MH_HTTP_MAX_HEAD ((size_t)8192 + 4096 * 100)
/* Clients HTTP sortants (mapi.c, notify.c, dns.c) : tête d'une réponse (ligne d'état et en-têtes)
 * bornée comme le client hyper de reqwest (même plafond). Sans borne, libevent garde tout ce qu'un
 * serveur hostile envoie (audit de sécurité de décembre 2026, P-01). */
#define MH_HTTPC_MAX_HEAD MH_HTTP_MAX_HEAD

typedef enum {
	MH_M_OTHER = 0,
	MH_M_GET,
	MH_M_HEAD,
	MH_M_POST,
	MH_M_PUT,
	MH_M_PATCH,
	MH_M_DELETE,
	MH_M_OPTIONS,
} mh_method;

typedef struct {
	mh_method method;
	mh_slice method_str;
	mh_slice target; /* cible brute : chemin et requête */
	mh_slice path;   /* avant « ? » */
	mh_slice query;  /* après « ? » (p == NULL s'il n'y en a pas) */
	int minor;       /* HTTP/1.0 ou HTTP/1.1 */
	mh_http_header headers[MH_HTTP_MAX_HEADERS];
	size_t nheaders;
	size_t head_len; /* octets de la tête, ligne vide comprise */
	bool has_length;
	uint64_t content_length;
	bool chunked;
	bool keep_alive;
	bool expect_continue;
	bool upgrade_websocket;
} mh_http_head;

/*
 * Lit la tête d'une requête dans buf[0..len).
 *   > 0 : tête complète, longueur de la tête (= out->head_len) ;
 *     0 : incomplète, il faut plus d'octets ;
 *   < 0 : requête refusée, l'opposé du code HTTP à répondre (-400, -431, -501, -505).
 */
NODISCARD long mh_http_parse_head(const char *buf, size_t len, mh_http_head *out);
/* Faut-il appeler mh_http_parse_head sur d[0..n) ? Faux tant qu'il répondrait « incomplet »
 * comme au dernier appel. `*vu` et `*blanc` : état de la connexion, à zéro au début d'une tête. */
NODISCARD bool mh_http_head_a_analyser(const char *d, size_t n, size_t *vu, size_t *blanc);

/* Chemin de la requête : la cible, ramenée au chemin si elle est en forme absolue
 * (« http://hôte/chemin », acceptée comme par hyper). C'est le SEUL chemin sur lequel une décision
 * se prend (route, garde du navigateur, portée d'un jeton) : `path`, la cible brute, ne sert
 * qu'au journal (audit de décembre 2026, H-04). */
NODISCARD mh_slice mh_http_request_path(const mh_http_head *h);

/* Valeur du premier en-tête de ce nom (insensible à la casse), ou NULL. */
NODISCARD const mh_slice *mh_http_get(const mh_http_head *h, const char *name);
/* Nombre d'en-têtes de ce nom. */
size_t mh_http_count(const mh_http_head *h, const char *name);

/*
 * Décodeur d'un corps « Transfer-Encoding: chunked » au fil de l'eau (audit de décembre 2026,
 * H-03). Chaque appel consomme tout ce qu'il peut de buf[0..len) : les données d'un morceau sont
 * ajoutées à `out` dès qu'elles arrivent, et *consumed dit combien d'octets l'appelant retire de
 * son tampon. Rien n'est jamais relu depuis le début : le coût total est proportionnel à la taille
 * du corps, quel que soit le découpage des lectures.
 * Fins de ligne : CRLF exigé dans le découpage et les remorques, comme hyper (le « LF seul »
 * n'est toléré que dans la tête de la requête).
 * Bornes : une ligne de taille (extensions comprises) fait 1 024 octets au plus ; les remorques
 * sont limitées à 16 Kio en tout (TRAILER_LIMIT de hyper). Le verdict ne dépend jamais du
 * découpage des lectures (vérifié par fuzz/fuzz_http.c) ; `wire` compte les octets consommés depuis
 * le début du corps, pour le plafond de l'appelant.
 */
#define MH_CHUNKED_LINE_MAX ((size_t)1024)
#define MH_CHUNKED_TRAILER_MAX ((size_t)16 * 1024)
typedef struct {
	unsigned char phase; /* 0 : ligne de taille ; 1 : données ; 2 : fin de morceau ; 3 : remorques */
	uint64_t left;       /* octets de données qui restent dans le morceau en cours */
	size_t total;        /* octets de corps déjà décodés */
	size_t trailers;     /* octets de remorques déjà consommés */
	size_t wire;         /* octets consommés depuis le début du corps */
} mh_chunked;

void mh_chunked_init(mh_chunked *st);
/*
 *   1 : corps complet (fin des remorques consommée) ;
 *   0 : il faut plus d'octets ; ce qui n'est pas consommé est une ligne incomplète (ligne de
 *       taille : 1 024 octets au plus ; remorque : 16 Kio au plus) ou une fin de morceau ;
 *  -400 : mal formé ; -413 : le corps dépasse `max_body`.
 * Après une erreur, l'état ne doit plus servir.
 */
NODISCARD int mh_http_chunked_feed(mh_chunked *st, const char *buf, size_t len, size_t max_body,
				   mh_buf *out, size_t *consumed);

/*
 * Décode en une fois un corps « Transfer-Encoding: chunked » commençant à buf[0] (essais, fuzzing).
 *   1 : complet ; *consumed = octets lus (fin des remorques comprise), corps ajouté à `out` ;
 *   0 : incomplet (rien n'est ajouté à `out`) ;
 *  -400 : mal formé ; -413 : le corps dépasse `max_body`.
 */
NODISCARD int mh_http_chunked(const char *buf, size_t len, size_t max_body, mh_buf *out, size_t *consumed);

/* Comparaison insensible à la casse ASCII d'une tranche avec une chaîne littérale. */
NODISCARD bool mh_slice_ieq(mh_slice s, const char *lit);
NODISCARD bool mh_slice_eq(mh_slice s, const char *lit);
/* Décodage « %XX » d'un segment de chemin (comme percent-encoding de Rust, sans « + »).
 * Rend -1 si le résultat n'est pas de l'UTF-8 valide (axum refuse alors le paramètre). */
NODISCARD int mh_pct_decode(mh_slice s, mh_buf *out, bool plus_is_space);
NODISCARD bool mh_utf8_valid(const char *s, size_t n);

#endif
