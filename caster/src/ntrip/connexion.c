// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Une connexion servie : ligne PROXY éventuelle, requête et en-têtes bornés, puis réponse
// (sourcetable, erreur), session de source ou session de rover. Comportement et textes des
// journaux : docs/contrats/ntrip.md, journaux.md (sondes p1, p9, p15, p19 à p23 ; banc 01, 02,
// 07, 08).

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <event2/buffer.h>
#include <event2/bufferevent_ssl.h>
#include <netinet/in.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "acces/auth.h"
#include "acces/blocklist.h"
#include "journal/journal.h"
#include "net/tampon.h"
#include "ntrip/interne.h"
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

#include "net/tls.h"

static void lire_cb(struct bufferevent *bev, void *arg);
static void evenement_cb(struct bufferevent *bev, short quoi, void *arg);

static void fixer_prefixe(struct connexion *c)
{
	char a[ADRESSE_TEXTE_MAX];
	adresse_ecrire(&c->client, a, sizeof a);
	snprintf(c->prefixe, sizeof c->prefixe, "%s %llu", a, (unsigned long long)c->id);
}

static void minuterie_arreter(struct connexion *c)
{
	if (c->minuterie != nullptr) {
		event_free(c->minuterie);
		c->minuterie = nullptr;
	}
}

// Quota de connexions par adresse (blocklist) : compté sous la clé du client (adresse IPv4 ;
// préfixe /64 en IPv6, comme le bannissement : compté par adresse entière, une machine IPv6
// aurait autant de connexions qu'elle veut en changeant d'adresse dans son /64).
[[nodiscard]] static bool quota_compter(struct service *s, const struct adresse *a, uint32_t *n)
{
	struct adresse cle;
	adresse_cle(a, &cle);
	return quotas_ajouter(&s->quotas, &cle, n);
}

static void quota_rendre(struct service *s, const struct adresse *a)
{
	struct adresse cle;
	adresse_cle(a, &cle);
	quotas_retirer(&s->quotas, &cle);
}

void connexion_fermer(struct connexion *c)
{
	struct service *s = c->service;
	admin_noter_fin(c); // métriques : type, raison et octets, avant que rien ne soit défait
	vbs_lacher(c); // rover servi par le VBS : sa connexion sortante se termine
	evenements_rover_disconnect(c); // avant acces_session_fermer : le compte sert encore
	historique_rover_fin(c);        // de même
	if (c->base != nullptr) {
		struct base_vivante *b = c->base;
		base_retirer(s, b);
	}
	amont_connexion_finie(c); // relais amont : essai suivant prévu, requête effacée
	base_desabonner(c);
	minuterie_arreter(c);
	acces_session_fermer(c);
	free(c->montage_evt);
	free(c->montage_virtuel);
	historique_liberer(c); // après base_retirer : la ligne d'une source y est écrite
	free(c->user_agent);
	free(c->nom_annonce);
	api_liberer(c);
	if (c->quota_compte) {
		quota_rendre(s, &c->client);
	}
	if (c->precedente != nullptr) {
		c->precedente->suivante = c->suivante;
	} else {
		s->connexions = c->suivante;
	}
	if (c->suivante != nullptr) {
		c->suivante->precedente = c->precedente;
	}
	s->nb_connexions--;
	http_requete_liberer(&c->requete);
	free(c->gga);
	rtcm_filtre_lacher(c->filtre);
	free(c->src);
	free(c->vbs);
	free(c->ligne_montante);
	free(c->apipb_corps);
	if (c->bev != nullptr) {
		tampon_vider(bufferevent_get_input(c->bev)); // une requête non lue peut porter un secret
		if (c->tls_etablie) {
			// Fin TLS annoncée au client (close_notify), sans l'attendre ; libevent ne le fait pas.
			SSL *ssl = bufferevent_openssl_get_ssl(c->bev);
			if (ssl != nullptr) {
				(void)SSL_shutdown(ssl);
			}
		}
		bufferevent_free(c->bev);
		ERR_clear_error(); // file d'erreurs d'OpenSSL propre pour la connexion suivante
	}
	free(c);
}

// Lit et jette ce que le client a encore envoyé : fermer avec des octets non lus ferait envoyer
// un RST par le noyau, qui peut faire perdre au client la réponse déjà envoyée.
static void vider_entree(struct connexion *c)
{
	tampon_vider(bufferevent_get_input(c->bev));
	evutil_socket_t fd = bufferevent_getfd(c->bev);
	if (fd < 0) {
		return;
	}
	char poubelle[4096];
	for (int k = 0; k < 64; k++) {
		ssize_t r = recv(fd, poubelle, sizeof poubelle, MSG_DONTWAIT);
		if (r <= 0) {
			break;
		}
	}
	OPENSSL_cleanse(poubelle, sizeof poubelle);
}

static void fin_envoi_cb(struct bufferevent *bev, void *arg)
{
	(void)bev;
	struct connexion *c = arg;
	if (evbuffer_get_length(bufferevent_get_output(c->bev)) == 0) {
		vider_entree(c);
		connexion_fermer(c);
	}
}

// Délai total du vidage d'une réponse écoulé : abandonnée (rien à journaliser, comme une réponse
// non lue).
static void fin_delai_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	connexion_fermer(arg);
}

void connexion_terminer(struct connexion *c)
{
	vbs_lacher(c);
	if (c->base != nullptr) {
		base_retirer(c->service, c->base);
	}
	base_desabonner(c);
	minuterie_arreter(c);
	acces_session_rendre(c); // la place du plafond de sessions est rendue dès le début de la fin
	c->etat = CNX_FERMETURE;
	bufferevent_disable(c->bev, EV_READ);
	if (evbuffer_get_length(bufferevent_get_output(c->bev)) == 0) {
		vider_entree(c);
		connexion_fermer(c);
		return;
	}
	struct timeval tv = {.tv_sec = c->service->delai_ecriture};
	bufferevent_set_timeouts(c->bev, nullptr, &tv);
	bufferevent_setcb(c->bev, lire_cb, fin_envoi_cb, evenement_cb, c);
	bufferevent_setwatermark(c->bev, EV_WRITE, 0, 0);
	// Le délai d'écriture de libevent repart à chaque octet parti : un client qui lit sa réponse
	// au goutte-à-goutte la garderait sans fin (relecture du 02/12/2026). Délai total, en plus :
	// la réponse entière doit être partie en delai_ecriture secondes.
	c->minuterie = evtimer_new(c->service->base, fin_delai_cb, c);
	if (c->minuterie == nullptr || evtimer_add(c->minuterie, &tv) != 0) {
		connexion_fermer(c); // mémoire épuisée : jamais une réponse gardée sans borne
	}
}

[[nodiscard]] static struct timeval secondes(long s)
{
	return (struct timeval){.tv_sec = s};
}

static void envoyer(struct connexion *c, const void *octets, size_t n)
{
	if (evbuffer_add(bufferevent_get_output(c->bev), octets, n) != 0) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
	}
}

static void date_maintenant(char *d, size_t n)
{
	reponse_date(time(nullptr), d, n);
}

// Réponse d'erreur HTTP puis fermeture.
static void repondre_erreur(struct connexion *c, int code)
{
	char d[REPONSE_DATE_MAX];
	char t[512];
	date_maintenant(d, sizeof d);
	size_t n = reponse_erreur(code, d, t, sizeof t);
	metriques_erreur_http(&c->service->metriques, code);
	envoyer(c, t, n);
	connexion_terminer(c);
}

// Requête refusée avant le journal d'accès (ligne de requête, en-tête, ligne PROXY) : une ligne
// au journal général, au plus une par adresse et par minute (journaux.md § 3.1 ; écart voulu avec
// l'actuel, qui n'écrit rien : décision du propriétaire du 06/12/2026). `raison` est un texte
// fixe : aucun octet reçu n'est recopié (il peut être binaire, ou être un mot de passe).
static void refuser_requete(struct connexion *c, int code, const char *raison)
{
	uint64_t tus = 0;
	uint64_t autres = 0;
	// Horloge monotone : un réglage de l'heure du système ne rouvre pas la minute (au plus 64 lignes
	// par minute, journaux.md § 3.1).
	if (limite_refus_passer(&c->service->refus, &c->client, service_secondes(), &tus, &autres)) {
		// Une forme par cas, sans tampon intermédiaire.
		unsigned long long t = tus;
		unsigned long long o = autres;
		if (t > 0 && o > 0) {
			journal_ecrire(NIVEAU_INFO,
				       "%s bad request (%d): %s (%llu more not logged) (%llu more from other addresses not logged)",
				       c->prefixe, code, raison, t, o);
		} else if (t > 0) {
			journal_ecrire(NIVEAU_INFO, "%s bad request (%d): %s (%llu more not logged)", c->prefixe, code, raison, t);
		} else if (o > 0) {
			journal_ecrire(NIVEAU_INFO, "%s bad request (%d): %s (%llu more from other addresses not logged)",
				       c->prefixe, code, raison, o);
		} else {
			journal_ecrire(NIVEAU_INFO, "%s bad request (%d): %s", c->prefixe, code, raison);
		}
	}
	repondre_erreur(c, code);
}

// Refus d'un rover par le contrôle des rovers (401 avec WWW-Authenticate, 403) puis fermeture :
// aucun octet du flux n'est envoyé.
static void repondre_refus_rover(struct connexion *c, int code)
{
	char d[REPONSE_DATE_MAX];
	char t[512];
	date_maintenant(d, sizeof d);
	size_t n = reponse_refus_rover(code, d, t, sizeof t);
	metriques_erreur_http(&c->service->metriques, code);
	envoyer(c, t, n);
	connexion_terminer(c);
}

// Texte NTRIP 1 (« ERROR - Bad Password\r\n ») puis fermeture.
static void repondre_texte(struct connexion *c, const char *texte)
{
	envoyer(c, texte, strlen(texte));
	connexion_terminer(c);
}

[[nodiscard]] static bool vivant(const char *mountpoint, void *contexte)
{
	const struct base_vivante *b = base_chercher(contexte, mountpoint);
	return b != nullptr && !b->arret_urgence; // arrêt d'urgence (API Protobuf) : pas servie
}

static void table_lacher(struct table_servie *t)
{
	if (--t->refs == 0) {
		free(t->octets);
		free(t);
	}
}

// Appelée par libevent quand les octets confiés par référence sont partis ou abandonnés.
static void table_lacher_cb(const void *octets, size_t n, void *arg)
{
	(void)octets;
	(void)n;
	table_lacher(arg);
}

void table_servie_oublier(struct service *s)
{
	if (s->table_servie != nullptr) {
		table_lacher(s->table_servie);
		s->table_servie = nullptr;
	}
}

// Corps de la sourcetable à servir : celui du cache, construit s'il n'y est pas. Nul si la
// mémoire manque.
[[nodiscard]] static struct table_servie *table_servie_prendre(struct service *s)
{
	if (s->table_servie != nullptr) {
		return s->table_servie;
	}
	struct table_servie *t = calloc(1, sizeof *t);
	if (t == nullptr) {
		return nullptr;
	}
	if (!reponse_sourcetable_corps(&s->fichiers.sourcetable, vivant, s, &t->octets, &t->longueur)) {
		free(t);
		return nullptr;
	}
	t->refs = 1; // celle du cache
	s->table_servie = t;
	return t;
}

// Sourcetable : en-têtes propres à la réponse, puis le corps partagé, confié par référence
// (aucune copie par client : un client qui ne lit pas ne coûte que sa connexion).
static void servir_sourcetable(struct connexion *c, enum reponse_forme forme)
{
	struct service *s = c->service;
	char d[REPONSE_DATE_MAX];
	char tete[512];
	date_maintenant(d, sizeof d);
	struct table_servie *t = table_servie_prendre(s);
	struct evbuffer *sortie = bufferevent_get_output(c->bev);
	size_t lt = t != nullptr ? reponse_sourcetable_tete(forme, d, t->longueur, tete, sizeof tete) : 0;
	bool ok = lt > 0 && evbuffer_add(sortie, tete, lt) == 0;
	if (ok) {
		t->refs++;
		if (evbuffer_add_reference(sortie, t->octets, t->longueur, table_lacher_cb, t) != 0) {
			t->refs--;
			ok = false;
		}
	}
	if (!ok) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory for the sourcetable", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		connexion_fermer(c);
		return;
	}
	connexion_terminer(c);
}

// Contrôle d'inactivité d'un rover, chaque seconde (sonde p19 : coupé 4 s après le dernier envoi
// avec idle_max_delay 3).
static void minuterie_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct connexion *c = arg;
	long long ecoule = (long long)(service_secondes() - c->dernier_envoi);
	if (ecoule > c->service->delai_inactif) {
		journal_ecrire(NIVEAU_INFO, "%s last_send: %lld seconds ago, max %ld, dropping", c->prefixe, ecoule,
			       c->service->delai_inactif);
		fin_raison(c, "inactif");
		base_desabonner(c);
		connexion_fermer(c);
	}
}

// User-Agent de la requête, gardé pour `/net` (admin-api.md § 2.1) ; borné par
// http_header_max_size. Sans mémoire : absent de `/net`, rien d'autre ne change.
static void garder_user_agent(struct connexion *c)
{
	if (c->requete.user_agent != nullptr) {
		c->user_agent = strdup(c->requete.user_agent);
	}
}

// Sans contrôle des rovers : nom annoncé par `Authorization: Basic`, gardé tel quel pour `user` de
// `/net` (admin-api.md § 2.1 : nom annoncé, non vérifié ; c'est par lui que le hub relie l'appareil
// d'un rover à sa session). Le mot de passe est effacé aussitôt. Autre schéma, base64 illisible,
// sans « : », ou mémoire manquante : pas de `user`, le rover reste servi comme avant.
static void garder_nom_annonce(struct connexion *c)
{
	if (c->requete.authorization == nullptr || c->nom_annonce != nullptr) {
		return;
	}
	char *u;
	char *p;
	size_t lp;
	if (http_basic_decoder(c->requete.authorization, &u, &p, &lp)) {
		c->nom_annonce = strdup(u);
		http_identifiants_liberer(u, p, lp);
	}
}

// `virtuel` : point de montage virtuel `montage` (NEAR), sans base au départ.
[[nodiscard]] static bool demarrer_rover(struct connexion *c, struct base_vivante *b, enum reponse_forme forme,
					 const char *virtuel)
{
	// Règle d'accès en WebAssembly (wasm.c ; sans elle, rien) : appelée une fois le cœur d'accord
	// pour servir ce rover, elle ne peut qu'ajouter un refus (403). Ni compté pour le bannissement
	// (ce n'est pas une identité fausse), ni ouvert dans les sessions.
	if (wasm_regle_refuse(c, b != nullptr ? b->mountpoint : virtuel)) {
		repondre_refus_rover(c, 403);
		return false;
	}
	// Plafond de sessions du compte (contrôle des rovers) : comptée avant la réponse ; si elle ne
	// peut pas l'être (mémoire), refusée plutôt que servie hors plafond.
	if (!acces_session_ouvrir(c)) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
		repondre_refus_rover(c, 503);
		return false;
	}
	char d[REPONSE_DATE_MAX];
	char t[512];
	date_maintenant(d, sizeof d);
	size_t lt = reponse_flux(forme, true, d, t, sizeof t);
	envoyer(c, t, lt);
	c->tete_envoyee = lt; // sent_bytes de /net : en-têtes compris (banc 06)
	c->etat = CNX_ROVER;
	c->flux_rover = true;
	historique_rover_debut(c, virtuel != nullptr ? virtuel : (b != nullptr ? b->mountpoint : nullptr));
	c->dernier_envoi = service_secondes();
	c->ntrip2 = c->requete.ntrip_v2;
	if (virtuel != nullptr) {
		c->montage_virtuel = strdup(virtuel);
		if (c->montage_virtuel == nullptr) {
			journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
			evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
			connexion_fermer(c);
			return false;
		}
		c->virtuel = true;
	}
	// Filtre RTCM du point de montage demandé (NEAR4, ou un point de montage nommé) : gardé
	// jusqu'à la fin de la connexion, même si un rechargement le change (comme l'actuel).
	if (virtuel != nullptr || b != nullptr) {
		c->filtre = filtre_pour(c->service, virtuel != nullptr ? virtuel : b->mountpoint);
	}
	// Pas de délai de lecture pour un rover (sonde p19) : seule l'inactivité le coupe.
	bufferevent_set_timeouts(c->bev, nullptr, nullptr);
	c->minuterie = event_new(c->service->base, -1, EV_PERSIST, minuterie_cb, c);
	struct timeval seconde = {.tv_sec = 1};
	if (c->minuterie == nullptr || event_add(c->minuterie, &seconde) != 0) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
		connexion_fermer(c);
		return false;
	}
	if (b != nullptr) {
		base_abonner(b, c);
		journal_ecrire(NIVEAU_INFO, "%s subscription done to %s", c->prefixe, b->nom);
		evenements_rover_connect(c, b->mountpoint, c->requete.ntrip_v2);
	}
	// En-tête Ntrip-GGA : une première GGA (ntrip.md § 2.3), après la réponse.
	if (c->requete.ntrip_gga != nullptr) {
		size_t n = strlen(c->requete.ntrip_gga);
		api_noter_gga(c, c->requete.ntrip_gga, n);
		evenements_gga(c, c->requete.ntrip_gga, n);
		near_gga(c, c->requete.ntrip_gga, n);
	}
	garder_user_agent(c);
	http_requete_liberer(&c->requete); // plus utile ; efface un éventuel Authorization
	return true;
}

[[nodiscard]] static bool demarrer_source(struct connexion *c, const char *mountpoint, enum reponse_forme forme)
{
	char d[REPONSE_DATE_MAX];
	char t[512];
	date_maintenant(d, sizeof d);
	c->src = malloc(sizeof *c->src);
	c->base = c->src != nullptr ? base_creer(c->service, mountpoint, c) : nullptr;
	if (c->base == nullptr) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
		connexion_fermer(c);
		return false;
	}
	envoyer(c, t, reponse_flux(forme, false, d, t, sizeof t));
	c->etat = CNX_SOURCE;
	c->joker = auth_chercher(&c->service->fichiers.source_auth, mountpoint) == nullptr; // `/net` : wildcard
	c->src->chunked = c->requete.chunked;
	evenements_source_up(c, forme == FORME_NTRIP2, c->requete.chunked);
	historique_source_debut(c, c->base->mountpoint);
	chunked_init(&c->src->dechunk);
	rtcm_decoupe_init(&c->src->decoupe);
	c->src->mode_annonce = false; // flux brut : mode écrit au journal au premier envoi
	c->src->brut = false;
	struct timeval tv = secondes(c->service->delai_source);
	bufferevent_set_timeouts(c->bev, &tv, nullptr);
	garder_user_agent(c);
	http_requete_liberer(&c->requete); // plus utile ; efface l'Authorization
	return true;
}

// Nom qu'une source peut prendre par le joker « * » (décision du propriétaire du 03/12/2026,
// écart voulu, auth.md § 3.1) : lettres majuscules A-Z et chiffres 0-9 seulement (jeu fixe),
// de `mountpoint_name_min` à `mountpoint_name_max` caractères (caster.yaml, 3 et 5 par défaut,
// relus au rechargement). Tout autre nom (minuscules, « @ », « : », « - », « %40 »…) est
// refusé : un nom choisi par le client ne porte ainsi ni identifiants collés dans le chemin, ni
// octets à échapper. Les noms de la sourcetable ne passent pas ici.
[[nodiscard]] static bool nom_joker_admis(const struct caster_config *cfg, const char *nom)
{
	size_t n = 0;
	for (; nom[n] != '\0'; n++) {
		if ((int64_t)n >= cfg->mountpoint_name_max ||
		    !((nom[n] >= 'A' && nom[n] <= 'Z') || (nom[n] >= '0' && nom[n] <= '9'))) {
			return false;
		}
	}
	return (int64_t)n >= cfg->mountpoint_name_min;
}

// Le point de montage est-il admis pour une source : dans la sourcetable, ou accepté par le
// joker « * » (auth.md § 3.1, sonde p3), sous un nom admis par nom_joker_admis ?
[[nodiscard]] static bool montage_admis(const struct service *s, const char *mountpoint)
{
	if (mountpoint[0] == '\0') {
		return false;
	}
	if (sourcetable_chercher(&s->fichiers.sourcetable, mountpoint) != nullptr) {
		return true;
	}
	return nom_joker_admis(&s->cfg, mountpoint) && auth_chercher(&s->fichiers.source_auth, mountpoint) == nullptr &&
	       auth_chercher(&s->fichiers.source_auth, "*") != nullptr;
}

// Point de montage d'une source pour acces.refus : aucun si l'adresse demandée portait un « @ »
// (identifiants collés dans le chemin, journaux.md § 2), connu ou non.
[[nodiscard]] static const char *montage_publiable(const struct connexion *c, const char *m)
{
	return c->arobase_chemin == CHEMIN_SANS_AROBASE ? m : nullptr;
}

// Rend vrai si la connexion est devenue une source (vivante).
[[nodiscard]] static bool source_ntrip1(struct connexion *c)
{
	struct http_requete *r = &c->requete;
	if (r->nb_mots < 3) {
		repondre_erreur(c, 400);
		return false;
	}
	const char *mdp = r->uri;
	const char *m = r->protocole[0] == '/' ? r->protocole + 1 : r->protocole;
	struct service *s = c->service;
	if (!auth_source_autorisee(&s->fichiers.source_auth, m, nullptr, mdp, strlen(mdp))) {
		evenements_refus(s, c->id, &c->client, "source", montage_publiable(c, m), nullptr, 0, "mot_de_passe_faux");
		acces_echec(c);
		repondre_texte(c, "ERROR - Bad Password\r\n");
		return false;
	}
	if (apipb_quarantaine(s, m)) {
		// API Protobuf (admin-protobuf.md § 4.1) : le nom est celui d'une quarantaine, jamais un secret.
		journal_ecrire(NIVEAU_INFO, "%s source refused: %s is in quarantine", c->prefixe, m);
		evenements_refus(s, c->id, &c->client, "source", m, nullptr, 0, "quarantaine");
		repondre_texte(c, "ERROR - Mount Point Taken or Invalid\r\n");
		return false;
	}
	if (!montage_admis(s, m) || base_chercher(s, m) != nullptr) {
		evenements_refus(s, c->id, &c->client, "source", montage_publiable(c, m), nullptr, 0, "montage_pris");
		repondre_texte(c, "ERROR - Mount Point Taken or Invalid\r\n");
		return false;
	}
	return demarrer_source(c, m, FORME_NTRIP1);
}

[[nodiscard]] static bool source_ntrip2(struct connexion *c, const char *m)
{
	struct http_requete *r = &c->requete;
	struct service *s = c->service;
	if (r->authorization == nullptr) {
		evenements_refus(s, c->id, &c->client, "source", montage_publiable(c, m), nullptr, 0, "sans_identifiants");
		repondre_erreur(c, 401);
		return false;
	}
	char *u;
	char *p;
	size_t lp;
	if (!http_basic_decoder(r->authorization, &u, &p, &lp)) {
		journal_ecrire(NIVEAU_INFO, "%s Can't decode Authorization", c->prefixe);
		evenements_refus(s, c->id, &c->client, "source", montage_publiable(c, m), nullptr, 0, "authorization_illisible");
		repondre_erreur(c, 401);
		return false;
	}
	bool ok = auth_source_autorisee(&s->fichiers.source_auth, m, u, p, lp);
	int code = 0;
	if (!ok) {
		// Le nom n'est pas publié : ce pourrait être un mot de passe tapé au mauvais endroit.
		evenements_refus(s, c->id, &c->client, "source", montage_publiable(c, m), nullptr, 0, "mot_de_passe_faux");
		code = 401;
	} else if (apipb_quarantaine(s, m)) {
		journal_ecrire(NIVEAU_INFO, "%s source refused: %s is in quarantine", c->prefixe, m);
		evenements_refus(s, c->id, &c->client, "source", m, u, strlen(u), "quarantaine");
		code = 404;
	} else if (!montage_admis(s, m)) {
		evenements_refus(s, c->id, &c->client, "source", montage_publiable(c, m), u, strlen(u), "montage_pris");
		code = 404;
	} else if (base_chercher(s, m) != nullptr) {
		evenements_refus(s, c->id, &c->client, "source", montage_publiable(c, m), u, strlen(u), "montage_pris");
		code = 409;
	} else {
		evenements_noter_compte_source(c, u, strlen(u));
		historique_compte_source(c, u, strlen(u));
	}
	http_identifiants_liberer(u, p, lp);
	if (!ok) {
		acces_echec(c);
	}
	if (code != 0) {
		repondre_erreur(c, code);
		return false;
	}
	return demarrer_source(c, m, FORME_NTRIP2);
}

// Point de montage demandé (« nom » : n octets, sans « / » ni paramètres) inconnu du caster et
// qui contient « : » ou « %3A » (toute casse) : « /alice:motdepasse » est masqué au journal
// d'accès comme au journal général (décision du 03/12/2026, relecture de la PR 48). Un nom connu
// (« A:B ») reste écrit.
[[nodiscard]] static bool chemin_suspect(struct connexion *c, const char *nom, size_t n)
{
	char *m = strndup(nom, n);
	if (m == nullptr) {
		return true; // faute de mémoire : masqué
	}
	bool cache = service_montage_suspect(m) && !service_montage_connu(c->service, m);
	OPENSSL_cleanse(m, n);
	free(m);
	return cache;
}

[[nodiscard]] static bool requete_get(struct connexion *c, const char *m, enum reponse_forme forme)
{
	struct service *s = c->service;
	// Relais amont de ce caster vers lui-même (jeton de la requête) : refusé avant tout, sans quoi
	// le relais se servirait de son propre flux (docs/extensions/relais-amont.md § 4).
	if (amont_boucle(s, &c->requete)) {
		journal_ecrire(NIVEAU_WARNING, "%s relay loop: request from this caster refused", c->prefixe);
		repondre_erreur(c, 404);
		return false;
	}
	if (m[0] == '\0') {
		servir_sourcetable(c, forme); // la sourcetable reste publique, contrôle des rovers ou non
		return false;
	}
	if (admin_get(c, m)) {
		return false; // administration (admin.c : métriques, virtuels) : page servie ou refusée
	}
	// Contrôle des rovers (extension, absent de l'actuel) : compte, droit sur ce point de montage
	// et plafond de sessions vérifiés avant tout octet du flux. Un point de montage public (ligne
	// « public » du fichier des comptes) est servi sans compte, comme sans le contrôle.
	if (s->fichiers.chemin_rover_auth != nullptr && !comptes_public(&s->fichiers.rover_auth, m)) {
		int code = acces_rover(c, m);
		if (code != 0) {
			repondre_refus_rover(c, code);
			return false;
		}
	} else {
		garder_nom_annonce(c);
		// Point de montage demandé, pour revoir la session au rechargement (acces_revalider) :
		// gardée tant qu'il reste public. Mémoire épuisée : la session est servie, mais fermée
		// au prochain rechargement des comptes (jamais gardée sans droit).
		if (c->montage_compte == nullptr) {
			c->montage_compte = strdup(m);
		}
	}
	struct base_vivante *b = base_chercher(s, m);
	if (b != nullptr && b->arret_urgence) {
		// API Protobuf (admin-protobuf.md § 4.2) : servie comme une base absente.
		journal_ecrire(NIVEAU_INFO, "%s %s is under emergency stop, not served", c->prefixe, b->nom);
	} else if (b != nullptr) {
		return demarrer_rover(c, b, forme, nullptr);
	}
	// Point de montage VBS (vbs_mountpoint) : virtuel, servi même sans ligne dans la sourcetable
	// (banc 10).
	for (size_t k = 0; k < s->cfg.nb_vbs; k++) {
		if (strcmp(s->cfg.vbs[k].vbs_mountpoint, m) == 0) {
			return demarrer_rover(c, nullptr, forme, m);
		}
	}
	const struct str_entree *e = sourcetable_chercher(&s->fichiers.sourcetable, m);
	if (e != nullptr && e->virtuel) {
		// Point de montage virtuel (NEAR) : réponse immédiate ; la base est choisie à la première
		// GGA (near.c). Sans GGA, rien n'est envoyé et le rover est coupé à idle_max_delay, comme
		// l'actuel (sonde p19).
		return demarrer_rover(c, nullptr, forme, e->mountpoint);
	}
	if (forme == FORME_NTRIP1) {
		servir_sourcetable(c, forme);
	} else {
		repondre_erreur(c, 404);
	}
	return false;
}

// Longueur de « schéma:// » au début d'une URL (RFC 3986 : une lettre, puis lettres, chiffres,
// « + », « - », « . »), 0 sinon. Seul ce début est gardé avant des identifiants masqués : un
// « :// » plus loin (« /alice:pa://ss@hôte/B ») est une partie du mot de passe (relecture de la
// PR 31 : « /alice:pa:// » restait écrit).
[[nodiscard]] static size_t longueur_schema(const char *uri)
{
	if (!((uri[0] >= 'a' && uri[0] <= 'z') || (uri[0] >= 'A' && uri[0] <= 'Z'))) {
		return 0;
	}
	size_t k = 1;
	while ((uri[k] >= 'a' && uri[k] <= 'z') || (uri[k] >= 'A' && uri[k] <= 'Z') || (uri[k] >= '0' && uri[k] <= '9') ||
	       uri[k] == '+' || uri[k] == '-' || uri[k] == '.') {
		k++;
	}
	return strncmp(uri + k, "://", 3) == 0 ? k + 3 : 0;
}

// Fin des en-têtes : journal d'accès puis aiguillage selon la méthode. Rend vrai si la
// connexion est devenue une source ou un rover (vivante) ; faux si elle répond puis se ferme, ou
// est déjà libérée.
[[nodiscard]] static bool traiter_requete(struct connexion *c)
{
	struct http_requete *r = &c->requete;
	// Adresse bannie au moment où la requête est complète : fermée sans réponse, sans journal et
	// surtout sans contrôle d'identifiants (aucun calcul d'empreinte). Deux cas : une connexion
	// ouverte avant le bannissement de son adresse (jugée à l'ouverture, elle ne l'était pas
	// encore ; sans ce contrôle, une adresse qui ouvre ses connexions d'avance garde autant
	// d'essais de mot de passe qu'elle a de connexions, et reste servie pendant son
	// bannissement : relecture du 02/12/2026) ; et un mandataire de confiance qui n'a annoncé
	// aucune adresse (pas de X-Forwarded-For, PROXY UNKNOWN) : il est lui-même le client, et
	// n'est pas jugé à l'ouverture pour ne pas bloquer les clients qu'il relaie.
	if (acces_banni(c->service, &c->client)) {
		metriques_bannie(&c->service->metriques);
		connexion_fermer(c);
		return false;
	}
	bool source1 = strcmp(r->methode, "SOURCE") == 0;
	bool get = strcmp(r->methode, "GET") == 0;
	bool post = strcmp(r->methode, "POST") == 0;
	// Journal d'accès (auth.md § 3.1, journaux.md § 2) : le mot de passe NTRIP 1 masqué, les
	// paramètres retirés, les octets de contrôle échappés. Le 2ᵉ mot est masqué aussi pour toute
	// autre méthode qui pourrait être un SOURCE mal écrit (« Source pw /M », « SORUCE pw ») :
	// méthode « source » en toute casse, ligne de deux mots (protocole « HTTP/0.9 » implicite),
	// ou 3ᵉ mot qui n'est pas un protocole HTTP (écart voulu).
	size_t lu = strcspn(r->uri, "?");
	bool masquer = source1 || (!get && !post && (strcasecmp(r->methode, "SOURCE") == 0 || r->nb_mots == 2 ||
						     strncmp(r->protocole, "HTTP/", 5) != 0));
	// Mots à l'envers (« SOURCE /MOUNT motdepasse », erreur courante) : le 2ᵉ mot a la forme d'un
	// point de montage et le 3ᵉ non ; le mot de passe est alors le 3ᵉ mot, masqué lui aussi
	// (écart voulu, journaux.md § 2 : l'actuel l'écrit tel quel).
	bool inverse = masquer && r->nb_mots == 3 && r->uri[0] == '/' && r->protocole[0] != '/' &&
		       strncmp(r->protocole, "HTTP/", 5) != 0;
	// Deux autres formes où le 3ᵉ mot peut être le mot de passe (relecture de la PR 31) : les deux
	// mots en « / » (« SOURCE /MOUNT /motdepasse ») et aucun des deux (« SOURCE MOUNT
	// motdepasse ») ; masqué alors, sauf s'il est un point de montage connu du caster (« SOURCE
	// motdepasse BASE1 », sans « / », reste lisible). Une ligne à l'endroit (« SOURCE motdepasse
	// /M ») garde son point de montage, même inconnu (banc 04 : « SOURCE *** /INCONNU »).
	// Suite du masquage (03/12/2026, relecture de la PR 48) : un 3ᵉ mot inconnu du caster est
	// masqué aussi quand il contient « @ », « : », « %40 » ou « %3A », **quel que soit son
	// préfixe** (« SOURCE mdp HTTP/alice:motdepasse@hôte/BASE » : « HTTP/ » ne le protège plus) ;
	// et quand le 2ᵉ mot est un point de montage connu et que le 3ᵉ n'est pas un nom que le joker
	// admettrait (« SOURCE BASE1 /motdepasse », mots à l'envers ; « SOURCE BASE1 /JX1 », un mot de
	// passe égal à un nom connu suivi d'un nom admis, reste écrit). Un nom connu (« A:B ») reste écrit.
	const char *m3 = r->protocole[0] == '/' ? r->protocole + 1 : r->protocole;
	if (!inverse && r->nb_mots == 3 && !service_montage_connu(c->service, m3)) {
		bool http = strncmp(r->protocole, "HTTP/", 5) == 0;
		if (service_montage_suspect(r->protocole) ||
		    (masquer && !http &&
		     ((r->protocole[0] != '/' || r->uri[0] == '/') ||
		      (service_montage_connu(c->service, r->uri[0] == '/' ? r->uri + 1 : r->uri) &&
		       !nom_joker_admis(&c->service->cfg, m3))))) {
			inverse = true;
		}
	}
	char me[256];
	char ue[1024];
	char pe[256];
	journal_echapper(r->methode, strlen(r->methode), me, sizeof me);
	// Identifiants dans le chemin (« http://nom:motdepasse@hôte/BASE », ou une adresse complète
	// collée dans le champ du point de montage : « /nom:motdepasse@hôte:2101/BASE ») : tout ce qui
	// précède le dernier « @ » est masqué, sauf « schéma:// » ou le « / » de tête (écart voulu).
	// Le « @ » est cherché dans toute l'adresse, paramètres compris : un mot de passe qui contient
	// « ? » (« /nom:motde?passe@hôte/BASE ») ne laisse rien de lui avant le « ? » (relecture de la
	// PR 42). Un « @ » après le « ? » masque tout le chemin (les paramètres ne sont jamais écrits).
	// « @ » encodé « %40 » (« /alice%3Amotdepasse%40hôte/BASE ») : traité de même (relecture de
	// la PR 48).
	const char *arobase = service_dernier_arobase(r->uri);
	if (source1) {
		c->arobase_chemin = service_dernier_arobase(r->protocole) != nullptr ? CHEMIN_AROBASE_AVANT_PARAMETRES
										 : CHEMIN_SANS_AROBASE;
	} else {
		c->arobase_chemin = arobase == nullptr		 ? CHEMIN_SANS_AROBASE
				    : arobase >= r->uri + lu ? CHEMIN_AROBASE_APRES_PARAMETRES
							     : CHEMIN_AROBASE_AVANT_PARAMETRES;
	}
	if (arobase != nullptr && arobase >= r->uri + lu) {
		arobase = r->uri + lu; // rien après lui n'est écrit : « *** » remplace tout le chemin
	}
	if (masquer) {
		snprintf(ue, sizeof ue, "***"); // le 2ᵉ mot n'est jamais copié (pas même sur la pile)
	} else if (arobase != nullptr) {
		size_t schema = longueur_schema(r->uri);
		size_t garde = schema > 0 && r->uri + schema <= arobase ? schema : (r->uri[0] == '/');
		journal_echapper(r->uri, garde, ue, sizeof ue - 4);
		size_t k = strlen(ue);
		memcpy(ue + k, "***", 4);
		k += 3;
		journal_echapper(arobase, lu - (size_t)(arobase - r->uri), ue + k, sizeof ue - k);
	} else if (r->uri[0] == '/' && chemin_suspect(c, r->uri + 1, lu - 1)) {
		// Toute méthode (relecture de la PR 48 : « PUT /alice:motdepasse » et « HEAD … », refusés
		// en 501, étaient écrits en clair).
		(void)snprintf(ue, sizeof ue, "/***");
	} else {
		journal_echapper(r->uri, lu, ue, sizeof ue);
	}
	if (inverse) {
		snprintf(pe, sizeof pe, "***");
	} else {
		journal_echapper(r->protocole, strlen(r->protocole), pe, sizeof pe);
	}
	journal_acces("%s %s %s %s", c->prefixe, me, ue, pe);
	enum reponse_forme forme = reponse_forme(r->ua_ntrip, r->ntrip_v2);
	if (source1) {
		return source_ntrip1(c);
	}
	if (!get && !post) {
		repondre_erreur(c, 501);
		return false;
	}
	if (r->uri[0] != '/') {
		repondre_erreur(c, 400);
		return false;
	}
	// Point de montage : après « / », sans les paramètres (« /BASE1?x=1 » vaut « BASE1 », p1).
	char *m = strndup(r->uri + 1, lu - 1);
	if (m == nullptr) {
		connexion_fermer(c);
		return false;
	}
	// API d'administration en Protobuf (api_pb.c), si allumée : `/adm/api/pb/v1`. Puis l'API JSON
	// (api.c) : `/adm/api/v1/*` (sauf les pages d'admin.c) et `/adm/net`.
	bool flux;
	if (!apipb_requete(c, m, &flux)) {
		bool api = api_requete(c, m, post);
		flux = !api && (get ? requete_get(c, m, forme) : source_ntrip2(c, m));
	}
	OPENSSL_cleanse(m, strlen(m)); // le chemin peut porter des identifiants (« /nom:motdepasse@hôte/BASE »)
	free(m);
	return flux;
}

// Adresse annoncée (ligne PROXY, X-Forwarded-For) : quota recompté sur la nouvelle adresse.
// Faux si la connexion a été coupée (quota dépassé).
[[nodiscard]] static bool changer_adresse(struct connexion *c, const struct adresse *a)
{
	struct service *s = c->service;
	if (c->quota_compte) {
		quota_rendre(s, &c->client);
		c->quota_compte = false;
	}
	c->client = *a;
	adresse_normaliser(&c->client); // « ::ffff:a.b.c.d » annoncée : la même adresse que a.b.c.d
	c->client.port = 0;
	fixer_prefixe(c);
	// Bannissement de l'adresse annoncée (extension) : fermée sans un octet, comme un quota 0.
	if (acces_banni(s, &c->client)) {
		metriques_bannie(&s->metriques);
		connexion_fermer(c);
		return false;
	}
	uint32_t n = 0;
	if (!quota_compter(s, &c->client, &n)) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		connexion_fermer(c);
		return false;
	}
	c->quota_compte = true;
	int32_t q = blocklist_quota(&s->fichiers.blocklist, c->client.famille, c->client.octets);
	bool depasse = q >= 0 && n > (uint32_t)q && !service_exemptee(s, &c->client);
	if (depasse && service_hub(s, &c->client)) {
		// Adresse du hub (hub_addresses, auth.md § 4.3) : la liste de blocage ne lui est pas appliquée.
		journal_ecrire(NIVEAU_WARNING,
			       "%s hub address (hub_addresses) over the blocklist quota (%u connections, max %d), accepted",
			       c->prefixe, (unsigned int)n, (int)q);
	} else if (depasse) {
		journal_ecrire(NIVEAU_INFO, "%s over quota (%u connections, max %d), dropping", c->prefixe, (unsigned int)n,
			       (int)q);
		evenements_refus(s, c->id, &c->client, nullptr, nullptr, nullptr, 0, "quota_adresse");
		connexion_fermer(c);
		return false;
	}
	return true;
}

enum suite_ligne {
	LIGNE_SUIVANTE, // lire la ligne suivante
	LIGNE_ARRET,    // réponse en cours ou connexion libérée : ne plus y toucher
	LIGNE_FLUX,     // la connexion est devenue une source ou un rover
};

// Une ligne complète (`n` octets, terminée par un octet nul en plus) selon l'état.
[[nodiscard]] static enum suite_ligne traiter_ligne(struct connexion *c, char *ligne, size_t n)
{
	struct service *s = c->service;
	switch (c->etat) {
	case CNX_PROXY: {
		if (strncmp(ligne, "PROXY ", 6) != 0) {
			journal_ecrire(NIVEAU_INFO, "%s PROXY line expected on this listener", c->prefixe);
			repondre_erreur(c, 400);
			return LIGNE_ARRET;
		}
		if (!service_mandataire(s, &c->client)) {
			journal_ecrire(NIVEAU_INFO, "%s PROXY line from a peer outside trusted_http_proxy, dropping",
				       c->prefixe);
			connexion_fermer(c);
			return LIGNE_ARRET;
		}
		struct adresse a;
		enum proxy_v1 p = proxy_v1_lire(ligne, &a);
		if (p == PROXY_ADRESSE) {
			if (!changer_adresse(c, &a)) {
				return LIGNE_ARRET;
			}
		} else if (p != PROXY_INCONNU) {
			refuser_requete(c, 400, "invalid PROXY line");
			return LIGNE_ARRET;
		}
		c->proxy_vu = true;
		c->etat = CNX_REQUETE;
		return LIGNE_SUIVANTE;
	}
	case CNX_REQUETE:
		if (n == 0 || http_lire_ligne_requete(&c->requete, ligne, n) != HTTP_OK) {
			refuser_requete(c, 400, n == 0 ? "empty request line" : "invalid request line");
			return LIGNE_ARRET;
		}
		c->etat = CNX_ENTETES;
		return LIGNE_SUIVANTE;
	case CNX_ENTETES: {
		if (n == 0) {
			if (c->xff_vu) {
				// Le DERNIER X-Forwarded-For est cru (décision du propriétaire du 02/12/2026) : un
				// frontal qui ajoute son en-tête le met après ceux que le client a pu écrire.
				struct adresse a;
				if (!adresse_lire(c->xff_texte, &a)) {
					refuser_requete(c, 400, "invalid forwarded address");
					return LIGNE_ARRET;
				}
				if (!changer_adresse(c, &a)) {
					return LIGNE_ARRET;
				}
			}
			return traiter_requete(c) ? LIGNE_FLUX : LIGNE_ARRET;
		}
		const char *xff = nullptr;
		bool xff_permis = !c->proxy_protocol && s->cfg.trusted_http_ip_header != nullptr;
		enum http_resultat r = http_lire_entete(&c->requete, ligne, n, s->cfg.http_content_length_max,
							xff_permis ? s->cfg.trusted_http_ip_header : nullptr, &xff);
		switch (r) {
		case HTTP_OK:
			return LIGNE_SUIVANTE;
		case HTTP_XFF: {
			c->requete.relais_vu = true; // en-tête d'adresse configuré, de confiance ou non
			// Seulement d'un mandataire de confiance (le pair : l'adresse n'est changée qu'à la fin
			// des en-têtes). Chaque en-tête lu remplace le précédent : le dernier est appliqué ;
			// un en-tête illisible est refusé tout de suite (400).
			if (!service_mandataire(s, &c->client)) {
				return LIGNE_SUIVANTE;
			}
			struct adresse a;
			if (!http_xff_dernier(xff, c->xff_texte, sizeof c->xff_texte) || !adresse_lire(c->xff_texte, &a)) {
				refuser_requete(c, 400, "invalid forwarded address");
				return LIGNE_ARRET;
			}
			c->xff_vu = true;
			return LIGNE_SUIVANTE;
		}
		case HTTP_413:
			journal_ecrire(NIVEAU_INFO, "%s Content-Length %d: exceeds max configured value %lld", c->prefixe,
				       (int)c->requete.content_length, (long long)s->cfg.http_content_length_max);
			repondre_erreur(c, 413);
			return LIGNE_ARRET;
		case HTTP_431:
			refuser_requete(c, 431, "too many headers");
			return LIGNE_ARRET;
		case HTTP_400:
			refuser_requete(c, 400, "invalid header");
			return LIGNE_ARRET;
		}
		return LIGNE_ARRET;
	}
	case CNX_SOURCE:
	case CNX_ROVER:
	case CNX_FERMETURE:
	case CNX_VBS:
	case CNX_AMONT:
	case CNX_API_CORPS:
	case CNX_API_APRES:
	case CNX_API_PB:
		return LIGNE_ARRET;
	}
	return LIGNE_ARRET;
}

[[nodiscard]] static bool lire_source(struct connexion *c);
static void lire_rover(struct connexion *c);

// Ligne plus longue que http_header_max_size : 431 pour un en-tête, 400 sinon (ligne de requête,
// ligne PROXY).
static void refuser_ligne_longue(struct connexion *c)
{
	if (c->etat == CNX_ENTETES) {
		refuser_requete(c, 431, "header line too long");
	} else {
		refuser_requete(c, 400, c->etat == CNX_PROXY ? "PROXY line too long" : "request line too long");
	}
}

// Lignes de la requête. La borne porte sur la ligne sans sa fin : http_header_max_size octets
// acceptés, un de plus refusé (p9) ; ligne de requête trop longue : 400, en-tête : 431. Rend
// vrai si la requête attend encore sa suite (la connexion est vivante, toujours en lecture de
// requête) ; faux dans tous les autres cas (réponse en cours, flux, connexion libérée : ne plus
// y toucher).
[[nodiscard]] static bool lire_lignes(struct connexion *c)
{
	struct evbuffer *e = bufferevent_get_input(c->bev);
	size_t max = (size_t)c->service->cfg.http_header_max_size;
	for (;;) {
		size_t longueur_fin = 0;
		struct evbuffer_ptr p = evbuffer_search_eol(e, nullptr, &longueur_fin, EVBUFFER_EOL_CRLF);
		size_t dispo = evbuffer_get_length(e);
		if (p.pos < 0) {
			// Pas de fin de ligne : trop long dès qu'on sait que la ligne dépassera la borne.
			bool trop = dispo > max + 1;
			if (dispo == max + 1) {
				unsigned char dernier = 0;
				struct evbuffer_ptr q;
				if (evbuffer_ptr_set(e, &q, max, EVBUFFER_PTR_SET) == 0 &&
				    evbuffer_copyout_from(e, &q, &dernier, 1) == 1) {
					trop = dernier != '\r';
				}
			}
			if (trop) {
				refuser_ligne_longue(c);
				return false;
			}
			return true;
		}
		size_t n = (size_t)p.pos;
		if (n > max) {
			refuser_ligne_longue(c);
			return false;
		}
		size_t taille;
		char *ligne = ckd_add(&taille, n, (size_t)1) ? nullptr : malloc(taille);
		if (ligne == nullptr) {
			connexion_fermer(c);
			return false;
		}
		// Copiée puis effacée sur place dans le tampon de libevent, et effacée après usage : un
		// en-tête Authorization ou une ligne SOURCE ne reste pas dans la mémoire libérée.
		bool lu = evbuffer_copyout(e, ligne, n) == (ev_ssize_t)n;
		tampon_effacer(e, n + longueur_fin);
		if (!lu || evbuffer_drain(e, n + longueur_fin) != 0) {
			OPENSSL_cleanse(ligne, taille);
			free(ligne);
			connexion_fermer(c);
			return false;
		}
		ligne[n] = '\0';
		enum suite_ligne suite = traiter_ligne(c, ligne, n);
		OPENSSL_cleanse(ligne, taille);
		free(ligne);
		if (suite == LIGNE_ARRET) {
			return false; // la connexion a pu être libérée : ne plus y toucher
		}
		if (suite == LIGNE_FLUX) {
			// Octets arrivés avec la requête (flux d'une source, GGA d'un rover).
			if (c->etat == CNX_SOURCE) {
				(void)lire_source(c); // la connexion a pu être libérée : on s'arrête là
			} else if (c->etat == CNX_ROVER) {
				lire_rover(c);
			} else if (c->etat == CNX_API_PB) {
				// Corps de l'API Protobuf : vrai s'il en attend encore, borné alors par le même
				// délai total que la requête (lire_cb).
				return apipb_lire(c);
			}
			return false;
		}
	}
}

// Délai total de la requête (ligne PROXY, ligne de requête, en-têtes) : delai_lecture secondes
// depuis l'ouverture. Le délai de lecture de libevent repart à chaque octet reçu : seul, il
// laisse un client garder sa connexion sans fin en envoyant sa requête au goutte-à-goutte
// (relecture du 02/12/2026). Appelée quand la requête attend encore sa suite : le délai de
// lecture est ramené au temps qui reste ; s'il n'en reste pas, la connexion est fermée comme une
// connexion muette (même ligne de journal).
static void borner_requete(struct connexion *c)
{
	int64_t reste = c->limite_requete_ms - service_millisecondes();
	if (reste <= 0) {
		journal_ecrire(NIVEAU_INFO, "%s ntripsrv read timeout", c->prefixe);
		fin_raison(c, "delai_lecture");
		connexion_fermer(c);
		return;
	}
	struct timeval tv = {.tv_sec = (time_t)(reste / 1000), .tv_usec = (suseconds_t)(reste % 1000) * 1000};
	bufferevent_set_timeouts(c->bev, &tv, nullptr);
}

// Flux d'une source. Rend faux si la connexion est terminée (peut-être libérée : ne plus y
// toucher).
[[nodiscard]] static bool lire_source(struct connexion *c)
{
	struct evbuffer *e = bufferevent_get_input(c->bev);
	unsigned char tampon[4096];
	while (evbuffer_get_length(e) > 0) {
		int lu = evbuffer_remove(e, tampon, sizeof tampon);
		if (lu <= 0) {
			return true;
		}
		size_t n = (size_t)lu;
		c->octets += n;
		if (!c->src->chunked) {
			base_relayer(c->service, c, tampon, n);
			continue;
		}
		const unsigned char *p = tampon;
		while (n > 0) {
			size_t pris;
			struct chunked_sortie sortie;
			enum chunked_evenement ev = chunked_avancer(&c->src->dechunk, p, n, &pris, &sortie);
			p += pris;
			n -= pris;
			switch (ev) {
			case CHUNKED_BESOIN:
				break;
			case CHUNKED_DONNEES:
				base_relayer(c->service, c, sortie.donnees, sortie.nb_donnees);
				break;
			case CHUNKED_FIN_INVALIDE:
				journal_ecrire(NIVEAU_INFO, "%s Wrong chunk trailer 0x%02x 0x%02x", c->prefixe, sortie.fin[0],
					       sortie.fin[1]);
				break;
			case CHUNKED_TAILLE_INVALIDE: {
				// Ligne lue d'une source authentifiée, jamais un secret ; échappée et bornée.
				char t[64];
				journal_echapper(sortie.ligne, strlen(sortie.ligne), t, sizeof t);
				journal_ecrire(NIVEAU_INFO, "%s failed chunk_len: \"%s\"", c->prefixe, t);
				fin_raison(c, "chunked_illisible");
				connexion_terminer(c);
				return false;
			}
			case CHUNKED_TERMINE:
				fin_raison(c, "fin_lue"); // morceau de taille 0 : fin du flux annoncée
				connexion_terminer(c);
				return false;
			}
			if (ev == CHUNKED_BESOIN) {
				break;
			}
		}
	}
	return true;
}

// Flux montant d'un rover : lignes NMEA (GGA) d'au plus GGA_LIGNE_MAX octets. Une ligne trop
// longue : « 400 Bad Request » écrit au milieu du flux, puis fermeture, comme l'actuel (banc 03
// r5, ntrip.md § 2.3). L'écart de l'étape 3 (fermeture sans rien écrire) est retiré à l'étape 6
// faute de décision du propriétaire ; il attend sa réponse.
static void lire_rover(struct connexion *c)
{
	struct evbuffer *e = bufferevent_get_input(c->bev);
	char tampon[1024];
	while (c->etat == CNX_ROVER && evbuffer_get_length(e) > 0) {
		int lu = evbuffer_remove(e, tampon, sizeof tampon);
		if (lu <= 0) {
			return;
		}
		if (c->histo != nullptr) {
			c->histo->recus += (uint64_t)lu; // historique : octets reçus du rover
		}
		for (int k = 0; k < lu; k++) {
			char o = tampon[k];
			if (o == '\n') {
				size_t n = c->nb_montante;
				if (n > 0 && c->ligne_montante[n - 1] == '\r') {
					n--;
				}
				if (n >= 6 && c->ligne_montante[0] == '$' && strncmp(c->ligne_montante + 3, "GGA", 3) == 0) {
					api_noter_gga(c, c->ligne_montante, n);
					evenements_gga(c, c->ligne_montante, n);
					near_gga(c, c->ligne_montante, n);
				}
				c->nb_montante = 0;
			} else if (c->nb_montante >= GGA_LIGNE_MAX) {
				journal_ecrire(NIVEAU_INFO, "%s client line exceeds %d bytes", c->prefixe, GGA_LIGNE_MAX);
				fin_raison(c, "gga_trop_longue");
				base_desabonner(c);
				repondre_erreur(c, 400);
				return;
			} else {
				if (c->ligne_montante == nullptr) {
					c->ligne_montante = malloc(GGA_LIGNE_MAX);
					if (c->ligne_montante == nullptr) {
						fin_raison(c, "memoire");
						evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
						base_desabonner(c);
						connexion_fermer(c);
						return;
					}
				}
				c->ligne_montante[c->nb_montante++] = o;
			}
		}
	}
}

void connexion_compter_entree(struct evbuffer *e, const struct evbuffer_cb_info *info, void *arg)
{
	(void)e;
	struct connexion *c = arg;
	c->recus += info->n_added;
}

static void lire_cb(struct bufferevent *bev, void *arg)
{
	struct connexion *c = arg;
	switch (c->etat) {
	case CNX_PROXY:
	case CNX_REQUETE:
	case CNX_ENTETES:
		if (lire_lignes(c)) {
			borner_requete(c);
		}
		break;
	case CNX_SOURCE:
		(void)lire_source(c);
		break;
	case CNX_ROVER:
		lire_rover(c);
		break;
	case CNX_API_PB:
		if (apipb_lire(c)) {
			borner_requete(c);
		}
		break;
	case CNX_API_CORPS:
		if (api_lire_corps(c)) {
			borner_requete(c);
		}
		break;
	case CNX_FERMETURE:
	case CNX_API_APRES: // après reload ou drop : ce qui arrive est jeté (admin-api.md § 2.4)
	case CNX_VBS:       // jamais ici : la connexion sortante a ses propres fonctions (vbs.c)
	case CNX_AMONT:     // de même (amont.c)
		tampon_vider(bufferevent_get_input(bev));
		break;
	}
}

// Poignée de main TLS ratée (version refusée, client sans TLS, certificat refusé par le client,
// délai de lecture écoulé) : journal, alerte « tls_poignee » (une par seconde au plus, chaque cas
// compté dans les métriques), puis fermeture. Une connexion fermée sans un octet ou en cours de
// poignée de main sans faute de protocole (sonde TCP) n'en est pas une : « Connection closed ».
static void tls_echec(struct connexion *c, short quoi)
{
	char raison[128];
	unsigned long code = 0;
	// libevent range d'abord le code de SSL_get_error (petit nombre, sans bibliothèque), puis la
	// file d'OpenSSL : la cause est la première erreur d'OpenSSL proprement dite.
	for (unsigned long e; (e = bufferevent_get_openssl_error(c->bev)) != 0;) {
		if (code == 0 && ERR_GET_LIB(e) != 0) {
			code = e;
		}
	}
	ERR_clear_error();
	if (!(quoi & BEV_EVENT_TIMEOUT) && code == 0) {
		// Pas de faute de protocole : coupure TCP (RST) ou erreur de la prise pendant la poignée
		// de main. Ni alerte ni compte (un client qui s'en va n'attaque rien) ; errno n'est pas
		// lu (libevent ne le garde pas : il pourrait venir d'un autre appel).
		journal_ecrire(NIVEAU_INFO, "%s Connection reset during TLS handshake", c->prefixe);
		fin_raison(c, "erreur_connexion");
		connexion_fermer(c);
		return;
	}
	if (quoi & BEV_EVENT_TIMEOUT) {
		(void)snprintf(raison, sizeof raison, "timeout"); // raison de journal, tronquée au besoin
	} else {
		tls_raison(code, raison, sizeof raison);
	}
	journal_ecrire(NIVEAU_INFO, "%s TLS handshake failed: %s", c->prefixe, raison);
	fin_raison(c, "tls_poignee");
	evenements_alerte(c->service, ALERTE_TLS, 1);
	connexion_fermer(c);
}

// Délai total de la requête écoulé pendant la poignée de main TLS : le délai de lecture de
// libevent repart à chaque octet reçu, un client au goutte-à-goutte garderait sa connexion sans
// fin (même défaut que celui corrigé en clair le 02/12/2026, borner_requete).
static void tls_delai_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct connexion *c = arg;
	minuterie_arreter(c);
	tls_echec(c, BEV_EVENT_TIMEOUT);
}

static void evenement_cb(struct bufferevent *bev, short quoi, void *arg)
{
	(void)bev;
	struct connexion *c = arg;
	if (quoi & BEV_EVENT_CONNECTED) {
		// Poignée de main TLS finie (seul cas de BEV_EVENT_CONNECTED sur une connexion servie) :
		// la minuterie du délai total s'arrête, le délai de lecture est ramené au temps qui reste
		// pour la requête (borner_requete ; plus rien : fermée).
		c->tls_etablie = true;
		minuterie_arreter(c);
		if (journal_actif(NIVEAU_DEBUG)) {
			SSL *ssl = bufferevent_openssl_get_ssl(c->bev);
			journal_ecrire(NIVEAU_DEBUG, "%s TLS established (%s, %s)", c->prefixe,
				       ssl != nullptr ? SSL_get_version(ssl) : "?",
				       ssl != nullptr ? SSL_get_cipher_name(ssl) : "?");
		}
		borner_requete(c);
		return;
	}
	if (c->tls && !c->tls_etablie && (quoi & (BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT)) != 0) {
		tls_echec(c, quoi);
		return;
	}
	if (c->etat == CNX_FERMETURE) {
		connexion_fermer(c); // réponse non vidée à temps, ou client parti : rien à journaliser
		return;
	}
	if (quoi & BEV_EVENT_TIMEOUT) {
		journal_ecrire(NIVEAU_INFO, "%s ntripsrv read timeout", c->prefixe);
		fin_raison(c, "delai_lecture");
	} else if (quoi & BEV_EVENT_EOF) {
		// Ce qui est arrivé avant la fin est traité d'abord (source qui envoie puis ferme).
		if (c->etat == CNX_SOURCE && !lire_source(c)) {
			return;
		}
		journal_ecrire(NIVEAU_INFO, "%s Connection closed (EOF)", c->prefixe);
		fin_raison(c, "fin_lue");
	} else if (quoi & BEV_EVENT_ERROR) {
		int e = EVUTIL_SOCKET_ERROR();
		journal_ecrire(NIVEAU_INFO, "%s Got an error on connection: %s", c->prefixe, strerror(e));
		fin_raison(c, "erreur_connexion");
	}
	base_desabonner(c);
	connexion_fermer(c);
}

void connexion_accepter(struct ecoute *e, evutil_socket_t fd, struct sockaddr *sa, int longueur)
{
	struct service *s = e->service;
	uint64_t id = ++s->dernier_id;
	metriques_acceptee(&s->metriques);
	struct adresse a;
	if (longueur < 0 || !adresse_depuis_sockaddr(sa, (socklen_t)longueur, &a)) {
		evutil_closesocket(fd);
		return;
	}
	adresse_normaliser(&a);
	// Extensions : adresse bannie (gardée sans réponse puis fermée), plafond global (fermée sans
	// un octet). Un mandataire de confiance n'est pas jugé ici : l'adresse qu'il annonce l'est
	// (changer_adresse), ou lui-même s'il n'en annonce pas (traiter_requete).
	if (!service_mandataire(s, &a) && acces_banni(s, &a)) {
		metriques_bannie(&s->metriques);
		acces_retenir(s, fd, &a);
		return;
	}
	if (acces_plafond(s)) {
		evutil_closesocket(fd);
		return;
	}
	// Quota de la blocklist, à l'ouverture : coupée sans un octet ni « New connection » (banc 04).
	uint32_t n = 0;
	if (!quota_compter(s, &a, &n)) {
		evutil_closesocket(fd);
		return;
	}
	int32_t q = blocklist_quota(&s->fichiers.blocklist, a.famille, a.octets);
	bool depasse = q >= 0 && n > (uint32_t)q && !service_exemptee(s, &a);
	char t[ADRESSE_TEXTE_MAX];
	if (depasse && service_hub(s, &a)) {
		// Adresse du hub (hub_addresses, auth.md § 4.3) : la liste de blocage ne lui est pas appliquée.
		adresse_ecrire(&a, t, sizeof t);
		journal_ecrire(NIVEAU_WARNING,
			       "%s %llu hub address (hub_addresses) over the blocklist quota (%u connections, max %d), "
			       "accepted",
			       t, (unsigned long long)id, (unsigned int)n, (int)q);
	} else if (depasse) {
		adresse_ecrire(&a, t, sizeof t);
		journal_ecrire(NIVEAU_INFO, "%s %llu over quota (%u connections, max %d), dropping", t,
			       (unsigned long long)id, (unsigned int)n, (int)q);
		evenements_refus(s, id, &a, nullptr, nullptr, nullptr, 0, "quota_adresse");
		quota_rendre(s, &a);
		evutil_closesocket(fd);
		return;
	}
	struct connexion *c = calloc(1, sizeof *c);
	if (c == nullptr) {
		quota_rendre(s, &a);
		evutil_closesocket(fd);
		return;
	}
	c->service = s;
	c->proxy_protocol = e->proxy_protocol;
	c->no_adm = e->no_adm;
	c->tls = e->tls != nullptr;
	c->ecoute = e->numero;
	c->id = id;
	c->pair_local = (a.famille == AF_INET && a.octets[0] == 127) ||
			(a.famille == AF_INET6 && memcmp(a.octets, (const unsigned char[16]){[15] = 1}, 16) == 0);
	c->client = a;
	c->quota_compte = true;
	c->etat = e->proxy_protocol ? CNX_PROXY : CNX_REQUETE;
	c->limite_requete_ms = service_millisecondes() + (int64_t)s->delai_lecture * 1000;
	c->debut_unix_ms = service_unix_ms();
	http_requete_init(&c->requete);
	fixer_prefixe(c);
	c->suivante = s->connexions;
	if (s->connexions != nullptr) {
		s->connexions->precedente = c;
	}
	s->connexions = c;
	s->nb_connexions++;
	// Tampon d'envoi du noyau : backlog_socket (defauts.md).
	int sndbuf = s->cfg.backlog_socket > 0 && s->cfg.backlog_socket <= INT32_MAX ? (int)s->cfg.backlog_socket : 0;
	if (sndbuf > 0) {
		(void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof sndbuf);
	}
	if (c->tls) {
		// Écoute TLS : poignée de main menée par libevent (bufferevent OpenSSL) ; la requête n'est
		// lue qu'après. Le contexte de l'écoute est pris maintenant (SSL_new garde une référence) :
		// un rechargement de certificat ne touche pas cette connexion.
		SSL *ssl = SSL_new(e->tls);
		if (ssl == nullptr) {
			ERR_clear_error();
			evutil_closesocket(fd);
			connexion_fermer(c);
			return;
		}
		// Avec BEV_OPT_CLOSE_ON_FREE, libevent libère `ssl` et ferme `fd` avec le bufferevent.
		// S'il ne peut pas le créer (mémoire épuisée), ce qu'il fait de `ssl` dépend de sa
		// version : `ssl` n'est pas libéré ici (au pire perdu, jamais libéré deux fois), `fd` est
		// fermé (aucun descripteur n'a pu être ouvert entre-temps : un seul fil).
		c->bev = bufferevent_openssl_socket_new(s->base, fd, ssl, BUFFEREVENT_SSL_ACCEPTING, BEV_OPT_CLOSE_ON_FREE);
		if (c->bev == nullptr) {
			ERR_clear_error();
			evutil_closesocket(fd);
			connexion_fermer(c);
			return;
		}
		// Client qui coupe TCP sans close_notify : fin lue (« Connection closed (EOF) »), comme en
		// clair, pas une erreur.
		bufferevent_openssl_set_allow_dirty_shutdown(c->bev, 1);
	} else {
		c->bev = bufferevent_socket_new(s->base, fd, BEV_OPT_CLOSE_ON_FREE);
	}
	if (c->bev == nullptr) {
		evutil_closesocket(fd);
		connexion_fermer(c);
		return;
	}
	// Octets reçus (`/net`) : comptés par le tampon d'entrée, une addition par lecture.
	if (evbuffer_add_cb(bufferevent_get_input(c->bev), connexion_compter_entree, c) == nullptr) {
		connexion_fermer(c);
		return;
	}
	journal_ecrire(NIVEAU_INFO, "%s New connection", c->prefixe);
	bufferevent_setcb(c->bev, lire_cb, nullptr, evenement_cb, c);
	struct timeval tv = secondes(s->delai_lecture);
	bufferevent_set_timeouts(c->bev, &tv, nullptr);
	if (bufferevent_enable(c->bev, EV_READ | EV_WRITE) != 0) {
		connexion_fermer(c);
		return;
	}
	if (c->tls) {
		// Délai total jusqu'à la fin de la poignée de main (limite_requete_ms) ; ensuite
		// borner_requete prend le relais.
		struct timeval total = secondes(s->delai_lecture);
		c->minuterie = evtimer_new(s->base, tls_delai_cb, c);
		if (c->minuterie == nullptr || evtimer_add(c->minuterie, &total) != 0) {
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
			connexion_fermer(c); // jamais une poignée de main sans borne
		}
	}
}
