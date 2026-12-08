// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// API d'administration JSON du caster actuel (docs/contrats/admin-api.md § 1 à § 3), ce que le
// hub lit et envoie : aiguillage de `/adm/api/v1/*` et de l'ancienne `/adm/net`, contrôle du
// compte d'administration, corps des POST, relevé de l'état du service, `reload` et `drop`. Le
// JSON est écrit par src/admin/api.c (fonctions pures). Les pages `metrics` et `virtual` (GET)
// restent à src/ntrip/admin.c.
//
// Identifiants (objectif 4, admin-api.md § 1) :
// - dans l'adresse (GET) ou le corps (POST), **non décodés**, comme l'actuel ; refusés si
//   `admin_url_credentials: false` ;
// - en en-tête `Authorization: Basic` ou `Bearer <mot de passe>` si `admin_header_auth: true`
//   (éteint par défaut : comme l'actuel, un Basic juste reçoit alors 404, un faux 401) ;
// - `/adm/net` : `Authorization: Basic` (forme de l'actuel), `Bearer` avec `admin_header_auth`.
// Le mot de passe n'est jamais écrit au journal ; ses copies sont effacées (OPENSSL_cleanse) ;
// comparaison en temps constant (auth_compte_correct).

#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <event2/buffer.h>
#include <math.h>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/tcp.h>
#endif

#include "acces/auth.h"
#include "admin/api.h"
#include "journal/journal.h"
#include "net/tampon.h"
#include "ntrip/interne.h"

enum {
	API_APRES_S = 60,  // après reload ou drop, la connexion reste ouverte au plus ce temps
	API_POST_MAX = 4096, // corps d'un POST de l'API (identifiants, `id`) : au-delà, 413
	MACHINE_MAX = 256, // nom de la machine (`/livesources`)
};

enum route {
	R_NET,
	R_RTCM,
	R_TABLES,
	R_SOURCES,
	R_NOEUDS,
	R_MEM,
	R_RELOAD,
	R_DROP,
	R_SYNC,
	R_METRIQUES, // POST seulement ici (le GET est à admin.c) : 405
	R_INCONNUE,
};

struct page {
	const char *nom;
	enum route route;
	bool post; // méthode attendue : POST (sinon GET)
};

static const struct page PAGES[] = {
	{"net", R_NET, false},
	{"rtcm", R_RTCM, false},
	{"sourcetables", R_TABLES, false},
	{"livesources", R_SOURCES, false},
	{"nodes", R_NOEUDS, false},
	{"mem", R_MEM, false},
	{"metrics", R_METRIQUES, false},
	{"virtual", R_METRIQUES, false},
	{"reload", R_RELOAD, true},
	{"drop", R_DROP, true},
	{"sync", R_SYNC, true},
};

// POST en attente de son corps (`Content-Length` octets, au plus http_content_length_max).
struct api_post {
	const struct page *page; // nullptr : chemin inconnu
	size_t attendu;
	size_t nb;
	char *corps;             // attendu + 1 octets ; secret (identifiants) : effacé
};

void api_liberer(struct connexion *c)
{
	struct api_post *p = c->api;
	if (p == nullptr) {
		return;
	}
	if (p->corps != nullptr) {
		OPENSSL_cleanse(p->corps, p->attendu + 1);
		free(p->corps);
	}
	free(p);
	c->api = nullptr;
}

// ---- Réponses

// Erreur (en-têtes seuls) puis fermeture ; comptée par code dans les métriques.
static void repondre(struct connexion *c, int code, bool defi)
{
	char d[REPONSE_DATE_MAX];
	char t[512];
	reponse_date(time(nullptr), d, sizeof d);
	size_t n = reponse_api_erreur(code, defi, d, t, sizeof t);
	metriques_erreur_http(&c->service->metriques, code);
	if (n == 0 || evbuffer_add(bufferevent_get_output(c->bev), t, n) != 0) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
	}
	connexion_terminer(c);
}

// Total du séjour d'une connexion laissée ouverte après reload ou drop : fermée sans réponse.
static void apres_delai_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct connexion *c = arg;
	fin_raison(c, "delai_lecture");
	connexion_fermer(c);
}

// Après `reload` et `drop`, l'actuel laisse la connexion ouverte malgré « Connection: close »
// (banc 05 a1, 06 d1 : `[DÉLAI, toujours ouverte]`) ; le hub lit selon Content-Length. Même
// chose ici, bornée : ce qui arrive ensuite est jeté, la connexion se ferme quand le client la
// ferme (journal « Connection closed (EOF) », comme l'actuel) ou au bout de API_APRES_S secondes.
static void rester_ouverte(struct connexion *c)
{
	http_requete_liberer(&c->requete); // efface l'Authorization
	c->etat = CNX_API_APRES;
	bufferevent_set_timeouts(c->bev, nullptr, nullptr);
	tampon_vider(bufferevent_get_input(c->bev));
	struct timeval tv = {.tv_sec = API_APRES_S};
	c->minuterie = evtimer_new(c->service->base, apres_delai_cb, c);
	if (c->minuterie == nullptr || evtimer_add(c->minuterie, &tv) != 0) {
		connexion_terminer(c); // mémoire épuisée : jamais une connexion gardée sans borne
	}
}

// Corps JSON (alloué, confié sans copie) avec ses en-têtes ; puis fermeture, ou connexion
// laissée ouverte (`rester`).
static void servir(struct connexion *c, char *corps, size_t n, bool rester)
{
	struct service *s = c->service;
	char d[REPONSE_DATE_MAX];
	char t[512];
	reponse_date(time(nullptr), d, sizeof d);
	size_t lt = reponse_api_tete(d, n, t, sizeof t);
	struct evbuffer *sortie = bufferevent_get_output(c->bev);
	if (lt == 0 || evbuffer_add(sortie, t, lt) != 0) {
		free(corps);
		corps = nullptr;
	}
	if (corps == nullptr || !admin_confier(sortie, corps, n)) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		connexion_fermer(c);
		return;
	}
	if (rester) {
		rester_ouverte(c);
	} else {
		connexion_terminer(c);
	}
}

static void servir_texte(struct connexion *c, const char *texte, bool rester)
{
	char *corps = strdup(texte);
	if (corps == nullptr) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
		repondre(c, 503, false);
		return;
	}
	servir(c, corps, strlen(corps), rester);
}

// ---- Contrôle du compte d'administration (auth.md § 3.3)

// Échec d'authentification : compté pour le bannissement ; écrit au journal (jamais le mot de
// passe) pour un en-tête seulement : l'actuel n'écrit rien pour des identifiants de l'adresse
// ou du corps (banc 06 e1).
static void echec(struct connexion *c, bool journal)
{
	if (journal) {
		journal_ecrire(NIVEAU_INFO, "%s administration authentication failed", c->prefixe);
	}
	acces_echec(c);
}

// `Authorization` : Basic (utilisateur et mot de passe), ou Bearer (mot de passe du compte) si
// `bearer`. 0 si juste, sinon 401.
[[nodiscard]] static int controler_entete(struct connexion *c, const char *valeur, bool bearer)
{
	struct service *s = c->service;
	if (bearer && strncasecmp(valeur, "Bearer ", 7) == 0) {
		const char *jeton = valeur + 7;
		while (*jeton == ' ') {
			jeton++;
		}
		if (!auth_compte_jeton_correct(&s->fichiers.source_auth, s->cfg.admin_user, jeton, strlen(jeton))) {
			echec(c, true);
			return 401;
		}
		return 0;
	}
	char *u;
	char *p;
	size_t lp;
	if (!http_basic_decoder(valeur, &u, &p, &lp)) {
		journal_ecrire(NIVEAU_INFO, "%s Can't decode Authorization", c->prefixe);
		return 401;
	}
	bool ok = auth_compte_correct(&s->fichiers.source_auth, s->cfg.admin_user, u, p, lp);
	http_identifiants_liberer(u, p, lp);
	if (!ok) {
		echec(c, true);
		return 401;
	}
	return 0;
}

// Identifiants de l'adresse ou du corps (`user=…&password=…`), non décodés. 0 si justes.
[[nodiscard]] static int controler_parametres(struct connexion *c, const char *u, size_t lu, const char *p, size_t lp)
{
	struct service *s = c->service;
	char *nom = strndup(u, lu);
	char *mdp = strndup(p, lp);
	bool ok = nom != nullptr && mdp != nullptr && strlen(nom) == lu && strlen(mdp) == lp &&
		  auth_compte_correct(&s->fichiers.source_auth, s->cfg.admin_user, nom, mdp, lp);
	if (nom != nullptr) {
		OPENSSL_cleanse(nom, lu);
		free(nom);
	}
	if (mdp != nullptr) {
		OPENSSL_cleanse(mdp, lp);
		free(mdp);
	}
	if (!ok) {
		echec(c, false);
		return 401;
	}
	return 0;
}

// Accès à une page de l'API. `params` : paramètres de l'adresse (GET) ou corps (POST).
// `ancienne` : `/adm/net` (Authorization seulement). 0 si admis, sinon le code de la réponse ;
// `*defi` : 401 avec WWW-Authenticate.
[[nodiscard]] static int controler(struct connexion *c, const char *params, size_t n, bool post, bool ancienne,
				   bool *defi)
{
	struct service *s = c->service;
	*defi = false;
	const char *h = c->requete.authorization;
	// En-tête admis et présent : il décide seul ; « user= » ou « password= » de l'adresse ou du
	// corps sont alors ignorés (jamais un refus pour un paramètre resté là).
	if (h != nullptr && (ancienne || s->cfg.admin_header_auth)) {
		int r = controler_entete(c, h, s->cfg.admin_header_auth);
		*defi = r != 0;
		return r;
	}
	const char *u = "";
	const char *p = "";
	size_t lu = 0;
	size_t lp = 0;
	bool a_u = !ancienne && api_parametre(params, n, "user", &u, &lu);
	bool a_p = !ancienne && api_parametre(params, n, "password", &p, &lp);
	if (a_u || a_p) {
		if (!s->cfg.admin_url_credentials) {
			journal_ecrire(NIVEAU_INFO, "%s administration credentials in the URL or body refused", c->prefixe);
			return 401;
		}
		return controler_parametres(c, u, lu, p, lp);
	}
	if (post) {
		return 400; // l'actuel : identifiants ni dans le corps, ni ailleurs (p10)
	}
	if (h == nullptr) {
		*defi = true;
		return 401;
	}
	// En-tête non admis (admin_header_auth: false) : comme l'actuel (p10), un Basic juste fait
	// chercher le chemin comme un point de montage (404), un faux reçoit 401.
	// Cherché comme un point de montage : la connexion n'est pas comptée « adm » (métriques).
	int r = controler_entete(c, h, false);
	*defi = r != 0;
	if (r == 0) {
		c->adm = false;
		return 404;
	}
	return r;
}

// Le contrôle de l'API JSON pour une page qui ne lit que l'en-tête (comme `/adm/net`) : seul
// contrôle du compte d'administration hors des pages de l'API JSON elles-mêmes (métriques et
// virtuels d'admin.c, API Protobuf d'api_pb.c). `Authorization: Basic` toujours ; `Bearer` avec
// `admin_header_auth` ; sans en-tête, 401 avec WWW-Authenticate ; identité décodable mais
// fausse : acces_echec (bannissement), journal « administration authentication failed ».
// La décision (qui est admis, ce qui est compté) est celle de `/adm/net` ; la forme du refus reste
// celle de ces pages (metrics.md § 1, admin-protobuf.md § 2) : WWW-Authenticate seulement quand
// l'en-tête manque, pas sur une identité fausse.
[[nodiscard]] int admin_controler(struct connexion *c, bool *defi)
{
	bool d;
	int code = controler(c, "", 0, false, true, &d);
	*defi = code != 0 && c->requete.authorization == nullptr;
	return code;
}

// ---- Relevé de l'état

[[nodiscard]] static int par_id(const void *a, const void *b)
{
	uint64_t x = ((const struct api_connexion *)a)->id;
	uint64_t y = ((const struct api_connexion *)b)->id;
	return (x > y) - (x < y);
}

[[nodiscard]] static int par_nom(const void *a, const void *b)
{
	return strcmp(((const struct api_base *)a)->nom, ((const struct api_base *)b)->nom);
}

static void ecrire_ip(int famille, const void *octets, char *t, size_t n)
{
	if (inet_ntop(famille, octets, t, (socklen_t)n) == nullptr) {
		(void)snprintf(t, n, "?");
	}
}

// Adresse et port locaux de la connexion (écoute qui l'a reçue).
static void local(evutil_socket_t fd, struct api_connexion *x)
{
	struct sockaddr_storage a;
	socklen_t l = sizeof a;
	(void)snprintf(x->local_ip, sizeof x->local_ip, "?");
	if (fd < 0 || getsockname(fd, (struct sockaddr *)&a, &l) != 0) {
		return;
	}
	if (a.ss_family == AF_INET) {
		const struct sockaddr_in *v4 = (const struct sockaddr_in *)&a;
		ecrire_ip(AF_INET, &v4->sin_addr, x->local_ip, sizeof x->local_ip);
		x->local_port = ntohs(v4->sin_port);
	} else if (a.ss_family == AF_INET6) {
		const struct sockaddr_in6 *v6 = (const struct sockaddr_in6 *)&a;
		ecrire_ip(AF_INET6, &v6->sin6_addr, x->local_ip, sizeof x->local_ip);
		x->local_port = ntohs(v6->sin6_port);
	}
}

static void tcp(evutil_socket_t fd, struct api_connexion *x)
{
#ifdef __linux__
	struct tcp_info i;
	memset(&i, 0, sizeof i);
	socklen_t l = sizeof i;
	if (fd >= 0 && getsockopt(fd, IPPROTO_TCP, TCP_INFO, &i, &l) == 0) {
		x->tcp_lu = true;
		x->tcp = (struct api_tcp){
			.rtt = i.tcpi_rtt,
			.rttvar = i.tcpi_rttvar,
			.snd_mss = i.tcpi_snd_mss,
			.rcv_mss = i.tcpi_rcv_mss,
			.last_data_recv = i.tcpi_last_data_recv,
			.rcv_wnd = i.tcpi_rcv_wnd,
		};
	}
#else
	(void)fd;
	(void)x;
#endif
}

// Type de `/net` : source, client (rover) ou adm ; une connexion qui n'a pas encore dit ce
// qu'elle est (requête en cours) : client (forme de l'actuel non relevée, admin-api.md § 5).
[[nodiscard]] static const char *type_net(const struct connexion *c)
{
	if (c->base != nullptr || c->src != nullptr) {
		return "source";
	}
	if (c->flux_rover) {
		return "client";
	}
	return c->adm ? "adm" : "client";
}

static void remplir(const struct service *s, const struct connexion *c, int64_t mono_ms, struct api_connexion *x)
{
	*x = (struct api_connexion){.id = c->id, .type = type_net(c), .debut_ms = c->debut_unix_ms};
	evutil_socket_t fd = c->bev != nullptr ? bufferevent_getfd(c->bev) : -1;
	local(fd, x);
	ecrire_ip(c->client.famille, c->client.octets, x->ip, sizeof x->ip);
	x->port = c->client.port;
	x->recus = c->recus;
	x->envoyes = c->flux_rover ? c->tete_envoyee + c->octets : 0; // source : 0, comme l'actuel (banc 06)
	x->joker = c->joker;
	x->user_agent = c->user_agent;
	if (c->base != nullptr) {
		x->montage = c->base->mountpoint;
	} else if (c->flux_rover) {
		x->client = true;
		x->virtuel = c->virtuel;
		// Compte accepté par le contrôle des rovers ; sans lui, nom annoncé (non vérifié).
		x->compte = c->compte != nullptr ? c->compte : c->nom_annonce;
		if (c->virtuel) {
			x->montage = c->montage_virtuel;
			if (c->vbs_sortante != nullptr && c->vbs_sortante->vbs != nullptr) {
				x->montage_servi = c->vbs_sortante->vbs->chemin + (c->vbs_sortante->vbs->chemin[0] == '/');
			} else if (c->abonnement != nullptr && !c->abonnement->vbs) {
				x->montage_servi = c->abonnement->mountpoint;
				const struct str_entree *e;
				(void)near_exclusion(s, c->abonnement, &e);
				if (c->near_calcule && e != nullptr && isfinite(e->lat) && isfinite(e->lon) &&
				    fabs(e->lat) <= 90 && fabs(e->lon) <= 360) {
					x->distance_lue = true;
					x->distance_km = near_distance(c->near_pos, (struct near_position){(float)e->lat, (float)e->lon}) /
							 1000.0f;
				}
			}
		} else if (c->abonnement != nullptr) {
			x->montage = c->abonnement->mountpoint;
		}
		if (vbs_config(s, c) != nullptr) {
			x->vbs = true;
			x->vbs_actif = c->vbs_sortante != nullptr;
			if (x->vbs_actif && c->near_choix_unix_ms > 0) {
				int64_t e = service_unix_ms() - c->near_choix_unix_ms;
				x->vbs_attache_s = e > 0 ? e / 1000 : 0;
			}
			if (c->vbs_repli_ms > mono_ms) {
				x->vbs_reessai_s = (c->vbs_repli_ms - mono_ms + 999) / 1000;
			}
		}
	}
	if (c->gga != nullptr) {
		struct gga g;
		struct near_position p;
		if (gga_lire(c->gga, strlen(c->gga), &g)) {
			g.qualite = NEAR_QUALITE_MIN; // même conversion que NEAR, quelle que soit la qualité
			if (near_position_gga(&g, &p)) {
				x->position = true;
				x->lat = p.lat;
				x->lon = p.lon;
			}
		}
		x->gga = c->gga;
		x->gga_nb = c->gga_nb;
		x->gga_faux = c->gga_faux;
		x->gga_ms = c->gga_ms;
	}
	tcp(fd, x);
}

[[nodiscard]] static bool page_net(struct service *s, char **corps, size_t *n)
{
	size_t nb = 0;
	for (const struct connexion *c = s->connexions; c != nullptr; c = c->suivante) {
		nb += c->etat != CNX_VBS; // connexions sortantes vers un caster VBS : non listées (§ 5)
	}
	struct api_connexion *t = calloc(nb > 0 ? nb : 1, sizeof *t);
	if (t == nullptr) {
		errno = ENOMEM;
		return false;
	}
	int64_t mono = service_millisecondes();
	size_t k = 0;
	for (const struct connexion *c = s->connexions; c != nullptr && k < nb; c = c->suivante) {
		if (c->etat != CNX_VBS) {
			remplir(s, c, mono, &t[k++]);
		}
	}
	qsort(t, k, sizeof *t, par_id);
	bool ok = api_ecrire_net(t, k, corps, n);
	int e = errno; // EFBIG ou ENOMEM d'api_ecrire_*, gardé à travers free
	free(t);
	errno = e;
	return ok;
}

// Bases vivantes (flux VBS exclus), rangées par nom. `*t` à libérer.
[[nodiscard]] static bool relever_bases(const struct service *s, struct api_base **t, size_t *nb)
{
	*nb = 0;
	*t = calloc(s->nb_bases > 0 ? s->nb_bases : 1, sizeof **t);
	if (*t == nullptr) {
		errno = ENOMEM;
		return false;
	}
	time_t mono = service_secondes();
	time_t unix_s = time(nullptr);
	for (size_t k = 0; k < s->nb_cases_bases; k++) {
		for (const struct base_vivante *b = s->bases[k]; b != nullptr && *nb < s->nb_bases; b = b->suivante_hachage) {
			struct api_base *x = &(*t)[(*nb)++];
			*x = (struct api_base){
				.nom = b->mountpoint,
				.paquets = b->paquets,
				.octets = b->octets,
				.dernier_paquet_s = b->paquets > 0 ? (int64_t)(unix_s - (mono - b->dernier_paquet)) : -1,
				.types = b->types,
				.nb_types = b->nb_types,
				.position_ms = b->position_unix_ms,
				.abonnes = b->nb_abonnes,
			};
			x->position = b->longueur_position > 0 &&
				      api_position_trame(b->trame_position, b->longueur_position, &x->pos);
		}
	}
	qsort(*t, *nb, sizeof **t, par_nom);
	return true;
}

[[nodiscard]] static bool page_bases(struct service *s, bool sources, char **corps, size_t *n)
{
	struct api_base *t;
	size_t nb;
	if (!relever_bases(s, &t, &nb)) {
		return false;
	}
	bool ok;
	if (sources) {
		char machine[MACHINE_MAX];
		if (gethostname(machine, sizeof machine) != 0) {
			machine[0] = '\0';
		}
		machine[sizeof machine - 1] = '\0';
		ok = api_ecrire_sources(machine, s->serie_sources, s->debut_unix_ms, t, nb, corps, n);
	} else {
		ok = api_ecrire_rtcm(t, nb, corps, n);
	}
	int e = errno; // EFBIG ou ENOMEM d'api_ecrire_*, gardé à travers free
	free(t);
	errno = e;
	return ok;
}

[[nodiscard]] static bool page_tables(struct service *s, char **corps, size_t *n)
{
	const struct sourcetable *st = &s->fichiers.sourcetable;
	struct api_str *t = calloc(st->nb_str > 0 ? st->nb_str : 1, sizeof *t);
	if (t == nullptr) {
		errno = ENOMEM;
		return false;
	}
	for (size_t k = 0; k < st->nb_str; k++) {
		const struct str_entree *e = &st->str[k];
		t[k] = (struct api_str){.nom = e->mountpoint, .ligne = e->ligne, .lat = e->lat, .lon = e->lon, .virtuel = e->virtuel};
	}
	bool ok = api_ecrire_tables(t, st->nb_str, corps, n);
	int e = errno; // EFBIG ou ENOMEM d'api_ecrire_*, gardé à travers free
	free(t);
	errno = e;
	return ok;
}

// Page GET : corps écrit puis envoyé.
static void servir_page(struct connexion *c, enum route r)
{
	struct service *s = c->service;
	char *corps = nullptr;
	size_t n = 0;
	bool ok;
	switch (r) {
	case R_NET:
		ok = page_net(s, &corps, &n);
		break;
	case R_RTCM:
		ok = page_bases(s, false, &corps, &n);
		break;
	case R_SOURCES:
		ok = page_bases(s, true, &corps, &n);
		break;
	case R_TABLES:
		ok = page_tables(s, &corps, &n);
		break;
	case R_NOEUDS:
		servir_texte(c, "{ }", false); // pas de synchronisation entre nœuds (étape 9)
		return;
	case R_MEM:
		servir_texte(c, "{\"err\": \"no malloc stats available\"}", false); // comme l'actuel (p10)
		return;
	default:
		repondre(c, 404, false);
		return;
	}
	if (!ok) {
		// Page au-delà de API_CORPS_MAX : pas une alerte mémoire (errno posé par api_ecrire_*).
		if (errno == EFBIG) {
			journal_ecrire(NIVEAU_ERR, "%s admin page too large", c->prefixe);
		} else {
			journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
		}
		repondre(c, 503, false);
		return;
	}
	servir(c, corps, n, false);
}

// ---- POST

// `drop` : la connexion `id` (pas celle-ci, ni une connexion sortante VBS) est fermée sans un mot
// au journal, comme l'actuel (banc 06 d1). Vrai si elle l'a été.
[[nodiscard]] static bool couper(struct connexion *moi, uint64_t id)
{
	for (struct connexion *c = moi->service->connexions; c != nullptr; c = c->suivante) {
		if (c->id == id) {
			if (c == moi || c->etat == CNX_VBS) {
				return false;
			}
			fin_raison(c, "coupure_admin");
			base_desabonner(c);
			connexion_fermer(c);
			return true;
		}
	}
	return false;
}

static void traiter_post(struct connexion *c)
{
	struct api_post *p = c->api;
	bool defi;
	int code = controler(c, p->corps, p->nb, true, false, &defi);
	uint64_t id = 0;
	bool id_lu = false;
	if (code == 0 && p->page != nullptr && p->page->route == R_DROP) {
		const char *v;
		size_t lv;
		id_lu = api_parametre(p->corps, p->nb, "id", &v, &lv) && api_identifiant(v, lv, &id);
	}
	const struct page *page = p->page;
	api_liberer(c); // le corps (identifiants) est effacé tout de suite
	if (code != 0) {
		repondre(c, code, defi);
		return;
	}
	if (page == nullptr) {
		repondre(c, 404, false);
		return;
	}
	if (!page->post) {
		repondre(c, 405, false);
		return;
	}
	int resultat = 0;
	if (page->route == R_RELOAD) {
		// Comme SIGHUP. Résultat : 0 accepté (banc 05), -1 si caster.yaml est refusé (forme de
		// l'actuel non relevée dans ce cas).
		resultat = service_recharger(c->service, true) ? 0 : -1;
	} else {
		resultat = id_lu && couper(c, id) ? 1 : 0;
	}
	char t[32];
	(void)snprintf(t, sizeof t, "{\"result\": %d}\n", resultat);
	servir_texte(c, t, true);
}

[[nodiscard]] bool api_lire_corps(struct connexion *c)
{
	struct api_post *p = c->api;
	struct evbuffer *e = bufferevent_get_input(c->bev);
	size_t dispo = evbuffer_get_length(e);
	size_t pris = p->attendu - p->nb < dispo ? p->attendu - p->nb : dispo;
	if (pris > 0) {
		bool lu = evbuffer_copyout(e, p->corps + p->nb, pris) == (ev_ssize_t)pris;
		tampon_effacer(e, pris);
		if (!lu || evbuffer_drain(e, pris) != 0) {
			connexion_fermer(c);
			return false;
		}
		p->nb += pris;
	}
	if (p->nb < p->attendu) {
		return true;
	}
	p->corps[p->nb] = '\0';
	traiter_post(c);
	return false;
}

void api_noter_gga(struct connexion *c, const char *ligne, size_t n)
{
	struct gga g;
	if (!gga_lire(ligne, n, &g)) {
		c->gga_faux++;
		return;
	}
	char *copie = strndup(ligne, n);
	if (copie == nullptr) {
		return; // mémoire : la GGA précédente reste montrée
	}
	free(c->gga);
	c->gga = copie;
	c->gga_nb++;
	c->gga_ms = service_unix_ms();
}

// ---- Aiguillage

[[nodiscard]] static const struct page *chercher(const char *nom)
{
	for (size_t k = 0; k < sizeof PAGES / sizeof PAGES[0]; k++) {
		if (strcmp(nom, PAGES[k].nom) == 0) {
			return &PAGES[k];
		}
	}
	return nullptr;
}

[[nodiscard]] bool api_requete(struct connexion *c, const char *chemin, bool post)
{
	static const char PREFIXE[] = "adm/api/v1/";
	bool ancienne = strcmp(chemin, "adm/net") == 0;
	if (!ancienne && strncmp(chemin, PREFIXE, sizeof PREFIXE - 1) != 0) {
		return false;
	}
	const char *nom = ancienne ? "net" : chemin + sizeof PREFIXE - 1;
	// Pages d'admin.c (métriques, virtuels) : leur GET reste à admin.c, allumées ou non.
	if (!post && !ancienne && (strcmp(nom, "metrics") == 0 || strcmp(nom, "virtual") == 0)) {
		return false;
	}
	c->adm = true;
	if (c->no_adm) {
		journal_ecrire(NIVEAU_INFO, "%s administration API refused on this listener", c->prefixe);
		repondre(c, 404, false);
		return true;
	}
	const struct page *page = chercher(nom);
	bool defi;
	if (ancienne) {
		if (post) {
			repondre(c, 405, false);
			return true;
		}
		int code = controler(c, "", 0, false, true, &defi);
		if (code != 0) {
			repondre(c, code, defi);
		} else {
			servir_page(c, R_NET);
		}
		return true;
	}
	if (!post) {
		const char *q = strchr(c->requete.uri, '?');
		const char *params = q != nullptr ? q + 1 : "";
		int code = controler(c, params, strlen(params), false, false, &defi);
		if (code != 0) {
			repondre(c, code, defi);
		} else if (page == nullptr) {
			repondre(c, 404, false);
		} else if (page->post) {
			repondre(c, 405, false);
		} else {
			servir_page(c, page->route);
		}
		return true;
	}
	if (page != nullptr && page->route == R_SYNC) {
		repondre(c, 401, false); // synchronisation entre nœuds (jeton syncer_auth) : non servie ici
		return true;
	}
	// Corps du POST (identifiants), lu en entier avant tout contrôle ; « chunked » : corps vide.
	// Borné à API_POST_MAX octets avant toute allocation : au-delà, 413 sans rien lire.
	size_t attendu = c->requete.chunked || c->requete.content_length < 0 ? 0 : (size_t)c->requete.content_length;
	if (attendu > API_POST_MAX) {
		repondre(c, 413, false);
		return true;
	}
	struct api_post *p = calloc(1, sizeof *p);
	if (p != nullptr) {
		p->corps = malloc(attendu + 1); // attendu ≤ API_POST_MAX
	}
	if (p == nullptr || p->corps == nullptr) {
		free(p);
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
		repondre(c, 503, false);
		return true;
	}
	p->page = page;
	p->attendu = attendu;
	c->api = p;
	c->etat = CNX_API_CORPS;
	// Suite attendue : le délai total de la requête court toujours (borner_requete, connexion.c).
	(void)api_lire_corps(c);
	return true;
}
