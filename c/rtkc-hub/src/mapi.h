/* Client de l'API d'administration du caster (mapi.c, par libevent). */
#ifndef MH_MAPI_H
#define MH_MAPI_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "buf.h"
#include "config.h"

#ifndef MH_VERSION
#define MH_VERSION "0.0.0"
#endif

/* Requête HTTP/1.1 simple (evhttp) : 0 et le statut et le corps si une réponse est arrivée
 * (corps ≤ 8 Mio, délai 10 s), -1 sinon. */
NODISCARD int mh_httpc(const char *host, uint16_t port, bool post, const char *uri, const char *form,
		       size_t form_len, int *status, mh_buf *body);
/* Idem avec un en-tête Authorization (nullptr : aucun ; jamais journalisé). */
NODISCARD int mh_httpc_auth(const char *host, uint16_t port, bool post, const char *uri, const char *form,
			    size_t form_len, const char *authorization, int *status, mh_buf *body);

/* Mapi::raw : GET /adm/api/v1/<what> ; 0 si réponse 2xx en UTF-8 (corps ajouté à `body` s'il
 * n'est pas nullptr). */
NODISCARD int mh_mapi_get(const mh_config *cfg, const char *what, mh_buf *body);
/* Mapi::post_form : POST /adm/api/v1/<what>, formulaire user/password puis `extra`
 * (« &id=12 ») ; 0 si réponse 2xx en UTF-8 (corps dans `body`), sinon -1 et le message du Rust
 * dans err. */
NODISCARD int mh_mapi_post_err(const mh_config *cfg, const char *what, const char *extra,
			       mh_buf *body, char *err, size_t el);

/* GET /adm/api/v1/<what> avec le compte d'administration en en-tête `Authorization: Basic`
 * seulement (rien dans l'adresse) : forme exigée par les pages récentes du caster C (métriques,
 * /virtual). Propre au hub C. 0 si une réponse est arrivée (statut et corps, quel que soit le
 * statut), -1 sinon (pas de réponse, corps de plus de 8 Mio). Le mot de passe est effacé. */
NODISCARD int mh_mapi_get_basic(const mh_config *cfg, const char *what, int *status, mh_buf *body);

/* ---- /net (Mapi::net) ---- */

/* Texte facultatif (Option<String>) : p == nullptr pour None ; peut contenir des octets nuls. */
typedef struct {
	const char *p;
	size_t n;
} mh_ostr;

/* Une session du caster (mapi::NetSession), champs lus comme serde. Les textes pointent dans la
 * valeur JSON gardée par mh_net. */
typedef struct {
	int64_t id;
	mh_ostr kind; /* « type » */
	mh_ostr ip;
	bool has_port;
	int32_t port;
	int64_t received_bytes, sent_bytes;
	mh_ostr mountpoint, user_agent, user;
	bool wildcard;
	mh_ostr start;
	bool has_tcp, has_rtt;
	int64_t rtt;
	bool has_position;
	double lat, lon;
	bool has_source_virtual, source_virtual;
	mh_ostr virtual_mountpoint;
	bool has_distance;
	double distance_km;
	bool has_gga;
	int64_t gga_count, gga_bad_count;
	mh_ostr gga_date, gga_utc;
	bool has_quality, has_nsats, has_hdop, has_alt, has_diff_age;
	int32_t quality, nsats;
	double hdop, alt, diff_age;
	bool has_vbs, vbs_active, has_attached_s, has_retry_after_s;
	int64_t attached_s, retry_after_s;
} mh_cnet_session;

typedef struct {
	json_t *root;         /* valeur lue (propriétaire des textes) */
	mh_cnet_session *v;    /* triées par id (sort_by_key, stable) */
	size_t n;
} mh_cnet;

/* Mapi::net : réponse de 64 Mio et 131 072 sessions au plus. 0 et les sessions, ou -1 et le message
 * du Rust dans err. */
NODISCARD int mh_mapi_net(const mh_config *cfg, mh_cnet *out, char *err, size_t el);
/* Lecture seule du texte de /net (fuzzée) : 0, ou -1 (JSON ou types refusés par serde, ou trop de
 * sessions). */
NODISCARD int mh_cnet_parse(const char *s, size_t n, mh_cnet *out);
void mh_cnet_free(mh_cnet *net);
/* Mapi::drop_session : POST /drop id=… ; 0 et la réponse JSON dans *out (si out, à libérer),
 * ou -1 et le message dans err. */
NODISCARD int mh_mapi_drop(const mh_config *cfg, int64_t id, json_t **out, char *err, size_t el);
/* ---- /sourcetables (Mapi::sourcetables) et /rtcm (Mapi::rtcm) ---- */

/* Une entrée de sourcetable distante (mapi::SourcetableEntry), avec sa table. */
typedef struct {
	mh_ostr host;	   /* Sourcetable.host */
	mh_ostr name;	   /* clé de `mountpoints` */
	mh_ostr str;
	double lat, lon;
	bool is_virtual;
} mh_st_entry;

typedef struct {
	json_t *root;
	mh_st_entry *v; /* tables dans l'ordre (tableau, ou objet par clé triée), entrées par clé triée */
	size_t n;
} mh_sourcetables;

/* Texte de /sourcetables lu comme le Rust (Value, puis from_value::<Sourcetable> de chaque table,
 * les tables illisibles ignorées) : 0, ou -1 si ce n'est pas du JSON. */
NODISCARD int mh_sourcetables_parse(const char *s, size_t n, mh_sourcetables *out);
void mh_sourcetables_free(mh_sourcetables *t);
NODISCARD int mh_mapi_sourcetables(const mh_config *cfg, mh_sourcetables *out, char *err, size_t el);

/* Position 1005 d'un mountpoint (/rtcm : RtcmInfo.pos, x/y/z en 0,1 mm). */
typedef struct {
	mh_ostr mp;
	int64_t x, y, z;
} mh_rtcm_pos;

typedef struct {
	json_t *root;
	mh_rtcm_pos *v; /* seulement les mountpoints qui ont une position */
	size_t n;
} mh_rtcm;

/* HashMap<String, RtcmInfo> (texte « null » : vide) : 0, ou -1 (JSON ou types refusés). */
NODISCARD int mh_rtcm_parse(const char *s, size_t n, mh_rtcm *out);
void mh_rtcm_free(mh_rtcm *r);
NODISCARD int mh_mapi_rtcm(const mh_config *cfg, mh_rtcm *out, char *err, size_t el);

/* Vrai si le texte facultatif vaut exactement `s` (de longueur n). */
NODISCARD bool mh_ostr_eq(mh_ostr a, const char *s, size_t n);

#endif
