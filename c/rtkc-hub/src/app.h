/*
 * Types communs du hub C : application, requête en cours (contexte), réponse, routes.
 *
 * Propriété de la mémoire : le contexte d'une requête (mh_ctx) possède tout ce qu'il contient
 * (paramètres décodés, réponse) ; mh_ctx_free libère le tout à la fin de la requête. Une route ne
 * garde jamais de pointeur vers le contexte après son retour.
 */
#ifndef MH_APP_H
#define MH_APP_H

#include <jansson.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "buf.h"
#include "attentes.h"
#include "config.h"
#include "http.h"

struct mh_db_pool;

typedef struct mh_app {
	int64_t lancement_s; /* horloge monotone du processus HTTP */
	mh_config cfg;
	struct mh_db_pool *db;
	const char *version; /* comme CARGO_PKG_VERSION du hub Rust */
	char hub_instance_id[64];
	/* Politique de sécurité de contenu en mode bloquant (csp.h) : réglage du back-office s'il
	 * existe, sinon cfg.csp_bloquant (démarrage). Lu par chaque réponse, changé à chaud. */
	_Atomic bool csp_bloquant;
	mh_attentes_http attentes;
} mh_app;

typedef enum { MH_TRANSPORT_PLAIN = 0, MH_TRANSPORT_TLS = 1 } mh_transport;

typedef struct {
	int status;
	mh_buf headers; /* lignes « nom: valeur\r\n » */
	mh_buf body;
	/* Corps prêté, à la place de `body` : mémoire qui vit pendant tout le service (pages et
	 * fichiers lus au démarrage, statics.h), envoyée par référence, sans copie, au client
	 * (audit de sécurité de décembre 2026, P-02). Nul si le corps est dans `body`. */
	const char *body_ref;
	size_t body_ref_len;
	/* Pièce jointe lue par tranches, propriété transférée au serveur à l'envoi. */
	FILE *piece;
	size_t taille_piece;
	/* Après vidage du dernier bloc, hors boucle réseau ; reçoit la date des données de la pièce. */
	void (*piece_envoyee)(mh_app *, int64_t date);
	int64_t date_piece;
	bool close;     /* fermer la connexion après la réponse */
	bool bad_header; /* un en-tête refusé (retour à la ligne…) : réponse 500 à l'envoi */
} mh_resp;

#define MH_MAX_PARAMS 8

typedef struct {
	const char *name; /* nom dans le motif (statique) */
	mh_buf value;     /* valeur décodée (%XX), terminée par un zéro */
} mh_path_param;

typedef struct mh_ctx {
	mh_app *app;
	const mh_http_head *req;
	const char *body;
	size_t body_len;
	mh_transport transport;
	/* Adresse de la connexion : texte et octets (4 ou 16), telle que la socket la donne (une IPv4
	 * vue par un écouteur « [::] » reste « ::ffff:a.b.c.d », comme le ConnectInfo d'axum). */
	char peer_ip[64];
	unsigned char peer_bin[16];
	size_t peer_len;
	mh_path_param params[MH_MAX_PARAMS];
	size_t nparams;
	bool agent;	 /* compte IA : mh_resp_json protège la réponse (mh_agent_proteger) */
	bool params_bad; /* un paramètre n'est pas de l'UTF-8 valide une fois décodé */
	mh_resp resp;
	/* GET /api/v1/ws accepté (101) : la connexion passe en WebSocket après la réponse.
	 * ws_owned : bases d'un propriétaire (événements filtrés), possédées par le contexte puis
	 * cédées à la connexion par le serveur. */
	bool ws_upgrade;
	bool ws_owner;
	char **ws_owned;
	size_t ws_nowned;
	/* Passerelle des rovers (GET /api/v1/rover/ntrip/{mount}) acceptée : paramètres de la
	 * session (rover_ws.h), cédés à la connexion par le serveur avec la place réservée. */
	struct mh_rws_params *rws;
	/* Lecture longue (mh_ctx_wait) : un gestionnaire qui n'a pas encore de réponse rend son fil de
	 * travail ; le serveur le rappelle plus tard avec le même `wait_state` (nul au premier passage).
	 * Le Rust attend dans une tâche asynchrone, qui ne coûte aucun fil. */
	void *wait_state;
	void (*wait_free)(void *);
	double wait_again_s;
	/* Dépôt volumineux (route dont la limite dépasse MH_BODY_LIMIT) : le gestionnaire est appelé
	 * une première fois AVANT la lecture du corps (`body_deferred`), le temps de vérifier le compte
	 * ou le jeton ; il demande le corps par mh_body_deferred (`body_wanted`) et sera rappelé avec
	 * le corps (`body_resumed`). Audit de décembre 2026, H-02. */
	bool body_deferred;
	bool body_wanted;
	bool body_resumed;
} mh_ctx;

/* À appeler par le gestionnaire d'un dépôt volumineux à l'endroit où le Rust extrait le corps
 * (`Bytes`, après `AuthUser` ou `Device`) : vrai si le corps n'est pas encore lu ; le gestionnaire
 * sort alors sans écrire de réponse, le serveur lit le corps puis le rappelle. Un gestionnaire qui
 * répond avant (401…) laisse le corps non lu : rien n'est gardé en mémoire pour un inconnu. */
NODISCARD bool mh_body_deferred(mh_ctx *c);

/* Le gestionnaire n'a pas de réponse à donner pour l'instant : il sera rappelé dans `delai_s`
 * secondes, avec `state` dans `c->wait_state`. Il ne doit avoir écrit aucune réponse, et doit avoir
 * rendu sa connexion à la base. Quand il répond enfin sans redemander d'attente (ou si le client
 * est parti entre-temps), le serveur libère l'état par `free_fn`. */
void mh_ctx_wait(mh_ctx *c, void *state, void (*free_fn)(void *), double delai_s);

typedef void (*mh_handler)(mh_ctx *ctx);

typedef struct {
	const char *method; /* "GET", "POST"… ; GET répond aussi à HEAD, comme axum */
	const char *pattern; /* "/api/v1/bases/{mp}" ; « {*nom} » en dernier segment */
	mh_handler handler;
	size_t max_body; /* 0 : limite générale (256 Kio, RequestBodyLimitLayer du Rust) */
	const char *rust; /* fonction Rust d'origine (« core::health ») */
} mh_route;

#define MH_BODY_LIMIT ((size_t)256 * 1024)

/* ---- réponse (resp.c) ---- */
void mh_resp_init(mh_resp *r);
void mh_resp_free(mh_resp *r);
/* En-tête ajouté ; une erreur (mémoire, valeur interdite) est collante : mh_resp_serialize
 * refuse alors la réponse. */
void mh_resp_header(mh_resp *r, const char *name, const char *value);
bool mh_resp_has_header(const mh_resp *r, const char *name);
/* Corps JSON compact à clés triées (comme serde_json sans preserve_order). Prend `v`. */
void mh_resp_json(mh_ctx *c, int status, json_t *v);
void mh_resp_text(mh_ctx *c, int status, const char *content_type, const char *body, size_t n);
/* Comme mh_resp_text, mais le corps est prêté (body_ref) : `body` doit vivre pendant tout le
 * service (fichiers lus au démarrage). Pas de copie par requête : un client qui ne lit pas sa
 * réponse ne fait garder au hub que la tête. */
void mh_resp_static(mh_ctx *c, int status, const char *content_type, const char *body, size_t n);
/* Sérialise la réponse HTTP/1.1 (ou 1.0) : ligne d'état, en-têtes, content-length, date, corps.
 * Comme hyper : « connection: close » seulement si `close_header` (fermeture demandée par le
 * client en HTTP/1.1, ou erreur de protocole), « connection: keep-alive » si `ka_header`
 * (HTTP/1.0 persistante). */
NODISCARD int mh_resp_serialize(const mh_resp *r, int minor, bool head_only, bool keep_alive, bool ka_header,
		      bool close_header, mh_buf *out);
/* Idem, sans recopier un corps prêté : il est rendu dans (*ref, *ref_len) pour être envoyé par
 * référence après `out` (nul et 0 sinon, et toujours pour une réponse à HEAD). */
NODISCARD int mh_resp_serialize_ref(const mh_resp *r, int minor, bool head_only, bool keep_alive, bool ka_header,
				    bool close_header, mh_buf *out, const char **ref, size_t *ref_len);
const char *mh_status_reason(int status);

/* Erreurs au format du document 5 (station.rs : StationError) : en-têtes content-type,
 * api-version, cache-control, x-request-id. `retry_after` < 0 : pas de nouvel essai. */
void mh_station_error(mh_ctx *c, int status, const char *code, const char *msg, long retry_after);

/* Réponse JSON des API des stations et des rovers (rover_devices::reply, reports::reply) :
 * content-type, cache-control no-store, api-version, x-request-id. Prend `v`. */
void mh_station_reply(mh_ctx *c, int status, json_t *v);

/* Erreurs de error.rs (ApiError). */
typedef enum {
	MH_E_UNAUTHORIZED,
	MH_E_FORBIDDEN,
	MH_E_NOT_FOUND,
	MH_E_BAD_REQUEST,
	MH_E_CONFLICT, /* 409, avec le code donné s'il y en a un */
	MH_E_CASTER,
	MH_E_TOO_MANY,
	MH_E_INTERNAL,
	MH_E_MFA,
	MH_E_DISABLED,
	MH_E_DISQUE, /* 507 « disk_reserve », gros fichier refusé (disque_reserve.h) ; propre au hub C */
	MH_E_SANS_DISQUE, /* 503 « disk_missing » (disque_separe.h) ; propre au hub C */
} mh_api_err;
/* `msg` : texte pour BadRequest, Conflict, Caster, Mfa, Disabled ; `code` : pour Mfa, cause précise
 * d'un BadRequest ou d'un Conflict (nullptr : « bad_request », « conflict »), et pour Caster quand il
 * répond mais refuse (sans lui : « caster injoignable : … ») ;
 * `retry` : secondes pour TooMany. */
void mh_api_error(mh_ctx *c, mh_api_err e, const char *code, const char *msg, long retry);
/* Idem pour BadRequest, Conflict, Disabled, avec un message de `n` octets (octets nuls compris,
 * comme le texte d'une String du Rust, que json_string couperait). */
void mh_api_error_n(mh_ctx *c, mh_api_err e, const char *msg, size_t n);

/* Paramètre de chemin décodé (« mp » pour le motif « {mp} »), ou NULL (router.c). */
const char *mh_param(const mh_ctx *c, const char *name);
/* Idem avec la longueur décodée (un %00 donne un octet nul dans la valeur). */
const char *mh_param_len(const mh_ctx *c, const char *name, size_t *len);
void mh_ctx_free(mh_ctx *c);

#endif
