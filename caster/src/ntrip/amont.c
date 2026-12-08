// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Relais amont (docs/extensions/relais-amont.md) : pour chaque élément `relay` de caster.yaml,
// une connexion sortante vers un autre caster NTRIP (client NTRIP 1 ou 2) qui demande
// `mountpoint` et, une fois le flux commencé, le sert ici sous `local_mountpoint` comme une
// source : même base vivante, mêmes rovers, mêmes journaux, événements et métriques. Quand la
// connexion se termine (fin, erreur, refus, silence de `silence_timeout` secondes), les rovers sont
// coupés comme pour une source, et un nouvel essai est prévu après une attente qui double à chaque
// échec (`retry_delay_min` à `retry_delay_max`), remise au minimum dès que des octets du flux
// sont arrivés.
//
// Le service n'attend jamais l'amont : connexion non bloquante, nom résolu par un fil à part
// (jamais dans la boucle), délais (ntripcli_default_*), réponse lue par morceaux et bornée, GGA
// relayées seulement sous AMONT_ENVOI_MAX octets en attente. Une connexion de relais compte comme
// un client dans `max_clients`. Les identifiants (fichier à part) ne sont écrits nulle part : ni
// journal, ni événement, ni résumé ; la requête qui les porte est effacée à la fin de chaque essai.

#define _POSIX_C_SOURCE 200809L

#include <event2/buffer.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "commun/fichier.h"
#include "journal/journal.h"
#include "ntrip/interne.h"

enum {
	AMONT_ENVOI_MAX = 4096,  // octets en attente vers l'amont (GGA) au-delà desquels une GGA est sautée
	AMONT_LECTURE = 4096,
};

struct resolution; // nom de l'amont résolu par un fil à part

struct relais {
	struct service *service;
	struct cfg_relay cfg;          // copie (chaînes à lui) : la configuration change au rechargement
	struct amont_identifiants id;  // vides sans credentials_file
	char hote[ADRESSE_TEXTE_MAX + 270]; // « hôte:port » de la configuration, pour le journal
	struct connexion *cnx;         // essai en cours, ou nullptr
	struct event *attente;         // essai suivant
	struct event *gga;             // GGA périodique vers l'amont (si gga_latitude)
	unsigned int echecs;           // essais de suite sans octet du flux
	bool connectee;                // essai en cours : TCP établi
	bool flux;                     // essai en cours : statut 200 lu
	bool flux_recu;                // essai en cours : des octets du flux sont arrivés
	struct amont_reponse reponse;
	struct vbs_adresses adresses;  // adresses de l'hôte pour cet essai
	size_t essai_adresse;
	struct resolution *resolution; // en cours, ou nullptr
	char requete[AMONT_REQUETE_MAX]; // secret (Authorization) : effacée à la fin de chaque essai
	size_t longueur_requete;
};

// Résolution d'un nom par un fil à part (même schéma que vbs.c) : le fil ne touche qu'à cette
// structure et prévient la boucle par un octet dans un tube.
struct resolution {
	pthread_mutex_t verrou;
	bool abandonnee; // (verrou) le relais n'en veut plus : le fil libère tout en finissant
	bool finie;      // (verrou) le fil a fini
	int tube[2];
	struct event *ev;
	char *nom;
	uint16_t port;
	struct vbs_adresses resultat;
	struct relais *relais;
};

static void essayer(struct relais *r);
static void lire_cb(struct bufferevent *bev, void *arg);
static void evenement_cb(struct bufferevent *bev, short quoi, void *arg);

[[nodiscard]] bool amont_jeton(struct service *s)
{
	unsigned char o[(AMONT_JETON_TEXTE - 1) / 2];
	if (RAND_bytes(o, (int)sizeof o) != 1) {
		return false;
	}
	for (size_t k = 0; k < sizeof o; k++) {
		(void)snprintf(s->jeton_relais + 2 * k, 3, "%02x", o[k]);
	}
	return true;
}

[[nodiscard]] bool amont_boucle(const struct service *s, const struct http_requete *r)
{
	return r->jeton_relais != nullptr && s->jeton_relais[0] != '\0' && strcmp(r->jeton_relais, s->jeton_relais) == 0;
}

[[nodiscard]] static long delai(int64_t v)
{
	return v > 0 && v <= 86400 ? (long)v : DEFAUT_DELAI_S;
}

// Adresses de `nom`:`port` (VBS_ADRESSES_MAX au plus) ; `drapeaux` : AI_NUMERICHOST pour ne
// jamais interroger un serveur de noms.
[[nodiscard]] static bool resoudre(const char *nom, uint16_t port, int drapeaux, struct vbs_adresses *sortie)
{
	*sortie = (struct vbs_adresses){};
	char p[8];
	(void)snprintf(p, sizeof p, "%u", (unsigned int)port);
	struct addrinfo indice = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_flags = drapeaux};
	struct addrinfo *res = nullptr;
	if (getaddrinfo(nom, p, &indice, &res) != 0) {
		return false;
	}
	for (const struct addrinfo *a = res; a != nullptr && sortie->nb < VBS_ADRESSES_MAX; a = a->ai_next) {
		if (a->ai_addr != nullptr && a->ai_addrlen > 0 && a->ai_addrlen <= sizeof sortie->a[0]) {
			memcpy(&sortie->a[sortie->nb], a->ai_addr, a->ai_addrlen);
			sortie->longueur[sortie->nb++] = a->ai_addrlen;
		}
	}
	freeaddrinfo(res);
	return sortie->nb > 0;
}

// ---------------------------------------------------------------------------------------------
// Attente et essais

// Prochain essai après un échec de plus.
static void planifier(struct relais *r)
{
	const struct service *s = r->service;
	if (s->arret) {
		return;
	}
	if (r->echecs < 64) {
		r->echecs++;
	}
	int64_t a = amont_attente_s(r->echecs, r->cfg.retry_delay_min, r->cfg.retry_delay_max);
	journal_ecrire(NIVEAU_INFO, "relay %s: next attempt in %lld s", r->cfg.local_mountpoint, (long long)a);
	struct timeval tv = {.tv_sec = (time_t)a};
	if (evtimer_add(r->attente, &tv) != 0) {
		journal_ecrire(NIVEAU_ERR, "relay %s: can't arm the retry timer, relay stopped", r->cfg.local_mountpoint);
	}
}

static void attente_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	essayer(arg);
}

static void gga_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct relais *r = arg;
	struct connexion *c = r->cnx;
	if (c == nullptr || c->bev == nullptr || !r->connectee) {
		return;
	}
	char g[AMONT_GGA_MAX];
	size_t n = amont_gga(r->cfg.gga_latitude, r->cfg.gga_longitude, r->cfg.gga_altitude, time(nullptr), g, sizeof g);
	struct evbuffer *sortie = bufferevent_get_output(c->bev);
	if (n > 0 && evbuffer_get_length(sortie) + n <= AMONT_ENVOI_MAX) {
		(void)evbuffer_add(sortie, g, n);
	}
}

// Connexion vers la prochaine adresse de l'hôte qui l'accepte (requête confiée à l'envoi) ; faux
// s'il n'en reste aucune.
[[nodiscard]] static bool connecter(struct connexion *c)
{
	struct relais *r = c->amont;
	struct service *s = c->service;
	while (r->essai_adresse < r->adresses.nb) {
		size_t j = r->essai_adresse++;
		if (c->bev != nullptr) {
			bufferevent_free(c->bev);
			c->bev = nullptr;
		}
		r->connectee = false;
		c->bev = bufferevent_socket_new(s->base, -1, BEV_OPT_CLOSE_ON_FREE);
		if (c->bev == nullptr) {
			return false;
		}
		if (!adresse_depuis_sockaddr((const struct sockaddr *)&r->adresses.a[j], r->adresses.longueur[j], &c->client)) {
			c->client = (struct adresse){};
		}
		adresse_normaliser(&c->client);
		bufferevent_setcb(c->bev, lire_cb, nullptr, evenement_cb, c);
		struct timeval lecture = {.tv_sec = delai(s->cfg.ntripcli_default_read_timeout)};
		struct timeval ecriture = {.tv_sec = delai(s->cfg.ntripcli_default_write_timeout)};
		bufferevent_set_timeouts(c->bev, &lecture, &ecriture);
		// La requête (identifiants compris) est envoyée depuis r->requete, sans copie dans les
		// tampons de libevent : effacée à la fin de l'essai, elle ne reste nulle part.
		struct evbuffer *sortie = bufferevent_get_output(c->bev);
		bool ok = evbuffer_add_reference(sortie, r->requete, r->longueur_requete, nullptr, nullptr) == 0;
		if (ok && !isnan(r->cfg.gga_latitude)) {
			char g[AMONT_GGA_MAX];
			size_t n = amont_gga(r->cfg.gga_latitude, r->cfg.gga_longitude, r->cfg.gga_altitude, time(nullptr), g,
					     sizeof g);
			ok = n > 0 && evbuffer_add(sortie, g, n) == 0;
		}
		if (ok && bufferevent_enable(c->bev, EV_READ | EV_WRITE) == 0 &&
		    bufferevent_socket_connect(c->bev, (struct sockaddr *)&r->adresses.a[j], (int)r->adresses.longueur[j]) == 0) {
			return true;
		}
	}
	return false;
}

// Ouvre la connexion de l'essai (adresses connues) ; en cas d'échec sur-le-champ, la connexion
// est fermée et l'essai suivant prévu (amont_connexion_finie).
static void ouvrir(struct relais *r)
{
	struct service *s = r->service;
	struct connexion *c = calloc(1, sizeof *c);
	if (c == nullptr) {
		journal_ecrire(NIVEAU_ERR, "relay %s: out of memory", r->cfg.local_mountpoint);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		planifier(r);
		return;
	}
	c->service = s;
	c->id = ++s->dernier_id;
	c->debut_unix_ms = service_unix_ms(); // `/net` de l'API JSON : ouverture
	c->etat = CNX_AMONT;
	c->no_adm = true;
	http_requete_init(&c->requete); // jamais remplie ; libérée comme celle des autres connexions
	c->amont = r;
	(void)snprintf(c->prefixe, sizeof c->prefixe, "%.*s %llu", (int)(sizeof c->prefixe - 24), r->hote,
		       (unsigned long long)c->id);
	c->suivante = s->connexions;
	if (s->connexions != nullptr) {
		s->connexions->precedente = c;
	}
	s->connexions = c;
	s->nb_connexions++;
	r->cnx = c;
	r->essai_adresse = 0;
	r->connectee = false;
	r->flux = false;
	r->flux_recu = false;
	amont_reponse_init(&r->reponse);
	journal_ecrire(NIVEAU_INFO, "%s relay %s: connecting to %s for /%s", c->prefixe, r->cfg.local_mountpoint, r->hote,
		       r->cfg.mountpoint);
	if (!connecter(c)) {
		journal_ecrire(NIVEAU_INFO, "%s relay %s: can't connect to %s", c->prefixe, r->cfg.local_mountpoint, r->hote);
		fin_raison(c, "erreur_connexion");
		connexion_fermer(c);
	}
}

static void resolution_liberer(struct resolution *x)
{
	free(x->nom);
	(void)pthread_mutex_destroy(&x->verrou);
	free(x);
}

static void *resolution_fil(void *arg) // nodiscard: non, point d'entrée du fil (pthread_create)
{
	struct resolution *x = arg;
	struct vbs_adresses a;
	(void)resoudre(x->nom, x->port, 0, &a);
	(void)pthread_mutex_lock(&x->verrou);
	bool abandonnee = x->abandonnee;
	if (!abandonnee) {
		x->resultat = a;
		char o = 1;
		ssize_t w = write(x->tube[1], &o, 1);
		(void)w;
	}
	x->finie = true;
	(void)pthread_mutex_unlock(&x->verrou);
	if (abandonnee) {
		resolution_liberer(x);
	}
	return nullptr;
}

// Abandonne la résolution en cours du relais (retiré, arrêt) : le fil, s'il attend encore le
// serveur de noms, libère tout en finissant.
static void resolution_abandonner(struct relais *r)
{
	struct resolution *x = r->resolution;
	if (x == nullptr) {
		return;
	}
	r->resolution = nullptr;
	(void)pthread_mutex_lock(&x->verrou);
	bool finie = x->finie;
	x->abandonnee = true;
	event_free(x->ev);
	(void)close(x->tube[0]);
	(void)close(x->tube[1]);
	(void)pthread_mutex_unlock(&x->verrou);
	if (finie) {
		resolution_liberer(x);
	}
}

static void resolution_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)quoi;
	struct resolution *x = arg;
	struct relais *r = x->relais;
	char o;
	ssize_t lu = read(fd, &o, 1);
	(void)lu;
	(void)pthread_mutex_lock(&x->verrou); // le fil a fini, verrou rendu compris
	(void)pthread_mutex_unlock(&x->verrou);
	r->resolution = nullptr;
	r->adresses = x->resultat;
	event_free(x->ev);
	(void)close(x->tube[0]);
	(void)close(x->tube[1]);
	resolution_liberer(x);
	if (r->adresses.nb == 0) {
		journal_ecrire(NIVEAU_WARNING, "relay %s: can't resolve %s", r->cfg.local_mountpoint, r->cfg.host);
		planifier(r);
		return;
	}
	ouvrir(r);
}

// Lance la résolution du nom par un fil à part ; faux si elle n'a pas pu l'être.
[[nodiscard]] static bool lancer_resolution(struct relais *r)
{
	struct service *s = r->service;
	struct resolution *x = calloc(1, sizeof *x);
	if (x == nullptr) {
		return false;
	}
	x->tube[0] = x->tube[1] = -1;
	x->relais = r;
	x->port = r->cfg.port;
	x->nom = strdup(r->cfg.host);
	if (x->nom == nullptr || pthread_mutex_init(&x->verrou, nullptr) != 0) {
		free(x->nom);
		free(x);
		return false;
	}
	bool ok = pipe(x->tube) == 0;
	if (ok) {
		(void)fcntl(x->tube[0], F_SETFD, FD_CLOEXEC);
		(void)fcntl(x->tube[1], F_SETFD, FD_CLOEXEC);
		x->ev = event_new(s->base, x->tube[0], EV_READ, resolution_cb, x);
		ok = x->ev != nullptr && event_add(x->ev, nullptr) == 0;
	}
	if (ok) {
		sigset_t tous;
		sigset_t avant;
		sigfillset(&tous);
		pthread_attr_t attr;
		pthread_t fil;
		bool masque = pthread_sigmask(SIG_SETMASK, &tous, &avant) == 0;
		ok = pthread_attr_init(&attr) == 0;
		if (ok) {
			ok = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) == 0 &&
			     pthread_create(&fil, &attr, resolution_fil, x) == 0;
			(void)pthread_attr_destroy(&attr);
		}
		if (masque) {
			(void)pthread_sigmask(SIG_SETMASK, &avant, nullptr);
		}
	}
	if (!ok) {
		if (x->ev != nullptr) {
			event_free(x->ev);
		}
		if (x->tube[0] >= 0) {
			(void)close(x->tube[0]);
			(void)close(x->tube[1]);
		}
		resolution_liberer(x);
		return false;
	}
	r->resolution = x;
	return true;
}

static void essayer(struct relais *r)
{
	struct service *s = r->service;
	if (s->arret || r->cnx != nullptr || r->resolution != nullptr) {
		return;
	}
	// Une connexion de relais compte comme un client (max_clients suit la limite de descripteurs).
	if (s->max_clients > 0 && s->nb_connexions >= s->max_clients) {
		evenements_alerte(s, ALERTE_MAX_CLIENTS, 1);
		journal_ecrire(NIVEAU_WARNING, "relay %s: too many connections (max %zu), not connecting",
			       r->cfg.local_mountpoint, s->max_clients);
		planifier(r);
		return;
	}
	// Nom local déjà pris par une source de ce caster : pas de connexion à l'amont pour rien
	// (demarrer_flux le revérifie : une source peut arriver pendant l'essai).
	if (base_chercher(s, r->cfg.local_mountpoint) != nullptr) {
		journal_ecrire(NIVEAU_WARNING, "relay %s: local mountpoint already in use, not connecting",
			       r->cfg.local_mountpoint);
		planifier(r);
		return;
	}
	// Quarantaine de l'API Protobuf (admin-protobuf.md § 4.1) : le nom local n'est pas servi, pas
	// de connexion à l'amont (demarrer_flux le revérifie : la quarantaine peut être posée pendant
	// l'essai).
	if (apipb_quarantaine(s, r->cfg.local_mountpoint)) {
		journal_ecrire(NIVEAU_INFO, "relay %s: local mountpoint in quarantine, not connecting", r->cfg.local_mountpoint);
		planifier(r);
		return;
	}
	struct amont_demande d = {
		.hote = r->cfg.host,
		.port = r->cfg.port,
		.montage = r->cfg.mountpoint,
		.version = (int)r->cfg.ntrip_version,
		.id = &r->id,
		.jeton = s->jeton_relais,
	};
	r->longueur_requete = amont_requete(&d, r->requete, sizeof r->requete);
	if (r->longueur_requete == 0) {
		journal_ecrire(NIVEAU_ERR, "relay %s: can't build the request (credentials too long?)", r->cfg.local_mountpoint);
		planifier(r);
		return;
	}
	if (resoudre(r->cfg.host, r->cfg.port, AI_NUMERICHOST, &r->adresses)) {
		ouvrir(r);
		return;
	}
	if (!lancer_resolution(r)) {
		OPENSSL_cleanse(r->requete, sizeof r->requete);
		journal_ecrire(NIVEAU_ERR, "relay %s: can't start name resolution", r->cfg.local_mountpoint);
		planifier(r);
	}
}

void amont_connexion_finie(struct connexion *c)
{
	struct relais *r = c->amont;
	if (r == nullptr) {
		return;
	}
	c->amont = nullptr;
	r->cnx = nullptr;
	r->connectee = false;
	if (r->gga != nullptr) {
		(void)evtimer_del(r->gga);
	}
	// La requête n'est plus lue (le tampon de libevent qui la désignait part avec la connexion).
	OPENSSL_cleanse(r->requete, sizeof r->requete);
	r->longueur_requete = 0;
	if (r->flux_recu) {
		r->echecs = 0; // l'amont a servi : on repart de l'attente minimale
	}
	planifier(r);
}

// ---------------------------------------------------------------------------------------------
// Lecture

// Le statut 200 et ses en-têtes sont lus : la base vivante est créée (ou l'essai échoue si le
// nom local est pris). Faux si la connexion a été fermée.
[[nodiscard]] static bool demarrer_flux(struct connexion *c)
{
	struct relais *r = c->amont;
	struct service *s = c->service;
	r->flux = true;
	if (base_chercher(s, r->cfg.local_mountpoint) != nullptr) {
		journal_ecrire(NIVEAU_WARNING, "%s relay %s: local mountpoint already in use, retrying later", c->prefixe,
			       r->cfg.local_mountpoint);
		connexion_fermer(c);
		return false;
	}
	if (apipb_quarantaine(s, r->cfg.local_mountpoint)) {
		journal_ecrire(NIVEAU_INFO, "%s relay %s: local mountpoint in quarantine, retrying later", c->prefixe,
			       r->cfg.local_mountpoint);
		connexion_fermer(c);
		return false;
	}
	c->src = calloc(1, sizeof *c->src);
	c->base = c->src != nullptr ? base_creer(s, r->cfg.local_mountpoint, c) : nullptr;
	if (c->base == nullptr) {
		journal_ecrire(NIVEAU_ERR, "%s relay %s: out of memory", c->prefixe, r->cfg.local_mountpoint);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		fin_raison(c, "memoire");
		connexion_fermer(c);
		return false;
	}
	c->src->chunked = r->reponse.chunked;
	chunked_init(&c->src->dechunk);
	rtcm_decoupe_init(&c->src->decoupe);
	c->src->mode_annonce = false; // flux brut : mode écrit au journal au premier envoi
	c->src->brut = false;
	journal_ecrire(NIVEAU_INFO, "%s relay %s: streaming from %s/%s (NTRIP %d%s)", c->prefixe, r->cfg.local_mountpoint,
		       r->hote, r->cfg.mountpoint, r->reponse.icy ? 1 : 2, r->reponse.chunked ? ", chunked" : "");
	evenements_source_up(c, !r->reponse.icy, r->reponse.chunked);
	historique_relais_debut(c, r->cfg.local_mountpoint, r->cfg.mountpoint);
	// Silence de l'amont : délai de lecture du flux (sans délai d'écriture plus long que le sien).
	struct timeval lecture = {.tv_sec = (time_t)r->cfg.silence_timeout};
	struct timeval ecriture = {.tv_sec = delai(s->cfg.ntripcli_default_write_timeout)};
	bufferevent_set_timeouts(c->bev, &lecture, &ecriture);
	return true;
}

// Octets du flux (avant décodage chunked) ; faux si la connexion a été fermée.
[[nodiscard]] static bool lire_flux(struct connexion *c, const unsigned char *o, size_t n)
{
	struct relais *r = c->amont;
	if (n == 0) {
		return true;
	}
	c->octets += n;
	r->flux_recu = true;
	if (!c->src->chunked) {
		base_relayer(c->service, c, o, n);
		return true;
	}
	while (n > 0) {
		size_t pris;
		struct chunked_sortie sortie;
		enum chunked_evenement ev = chunked_avancer(&c->src->dechunk, o, n, &pris, &sortie);
		o += pris;
		n -= pris;
		switch (ev) {
		case CHUNKED_BESOIN:
			return true;
		case CHUNKED_DONNEES:
			base_relayer(c->service, c, sortie.donnees, sortie.nb_donnees);
			break;
		case CHUNKED_FIN_INVALIDE:
			journal_ecrire(NIVEAU_INFO, "%s Wrong chunk trailer 0x%02x 0x%02x", c->prefixe, sortie.fin[0], sortie.fin[1]);
			break;
		case CHUNKED_TAILLE_INVALIDE:
			journal_ecrire(NIVEAU_INFO, "%s relay %s: unreadable chunk size", c->prefixe, r->cfg.local_mountpoint);
			fin_raison(c, "chunked_illisible");
			connexion_fermer(c);
			return false;
		case CHUNKED_TERMINE:
			journal_ecrire(NIVEAU_INFO, "%s relay %s: end of stream", c->prefixe, r->cfg.local_mountpoint);
			fin_raison(c, "fin_lue");
			connexion_fermer(c);
			return false;
		}
	}
	return true;
}

// Lit ce qui est arrivé ; faux si la connexion a été fermée (et libérée) pendant la lecture.
[[nodiscard]] static bool lire(struct connexion *c)
{
	struct relais *r = c->amont;
	struct evbuffer *e = bufferevent_get_input(c->bev);
	while (evbuffer_get_length(e) > 0) {
		size_t dispo = evbuffer_get_length(e);
		size_t n = dispo < AMONT_LECTURE ? dispo : AMONT_LECTURE;
		const unsigned char *o = evbuffer_pullup(e, (ev_ssize_t)n);
		if (o == nullptr) {
			fin_raison(c, "memoire");
			connexion_fermer(c);
			return false;
		}
		if (r->flux) {
			unsigned char t[AMONT_LECTURE];
			memcpy(t, o, n);
			(void)evbuffer_drain(e, n);
			c->recus += n; // `/net` de l'API JSON : tout ce qui est reçu de l'amont
			if (!lire_flux(c, t, n)) {
				return false;
			}
			continue;
		}
		size_t pris;
		enum amont_lecture l = amont_reponse_avancer(&r->reponse, o, n, &pris);
		(void)evbuffer_drain(e, pris);
		// Statut et en-têtes de la réponse comptés aussi (admin-api.md § 5 : « requête
		// comprise ») ; les octets ICY gardés en `prefixe` le sont ici, pas une seconde fois.
		c->recus += pris;
		switch (l) {
		case AMONT_ATTENTE:
			break;
		case AMONT_FLUX:
			if (!demarrer_flux(c)) {
				return false;
			}
			// ICY sans en-têtes : les octets lus en cherchant un en-tête sont le début du flux.
			if (r->reponse.prefixe > 0) {
				unsigned char debut[AMONT_NOM_ICY_MAX];
				size_t nd = r->reponse.prefixe;
				memcpy(debut, r->reponse.ligne, nd);
				r->reponse.prefixe = 0;
				if (!lire_flux(c, debut, nd)) {
					return false;
				}
			}
			break;
		case AMONT_REFUS:
			journal_ecrire(NIVEAU_WARNING, "%s relay %s: upstream refused /%s, status %d", c->prefixe,
				       r->cfg.local_mountpoint, r->cfg.mountpoint, r->reponse.code);
			evenements_relais_refus(c, r->cfg.local_mountpoint, "statut_refuse", r->reponse.code, r->echecs + 1);
			connexion_fermer(c);
			return false;
		case AMONT_TABLE:
			journal_ecrire(NIVEAU_WARNING, "%s relay %s: /%s unknown upstream (sourcetable returned)", c->prefixe,
				       r->cfg.local_mountpoint, r->cfg.mountpoint);
			evenements_relais_refus(c, r->cfg.local_mountpoint, "montage_inconnu", 0, r->echecs + 1);
			connexion_fermer(c);
			return false;
		case AMONT_ILLISIBLE:
			journal_ecrire(NIVEAU_WARNING, "%s relay %s: unreadable response from %s", c->prefixe,
				       r->cfg.local_mountpoint, r->hote);
			evenements_relais_refus(c, r->cfg.local_mountpoint, "reponse_illisible", 0, r->echecs + 1);
			connexion_fermer(c);
			return false;
		}
	}
	return true;
}

static void lire_cb(struct bufferevent *bev, void *arg)
{
	(void)bev;
	(void)lire(arg);
}

static void evenement_cb(struct bufferevent *bev, short quoi, void *arg)
{
	(void)bev;
	struct connexion *c = arg;
	struct relais *r = c->amont;
	const struct service *s = c->service;
	if (quoi & BEV_EVENT_CONNECTED) {
		r->connectee = true;
		journal_ecrire(NIVEAU_INFO, "%s relay %s: connected to %s", c->prefixe, r->cfg.local_mountpoint, r->hote);
		if (r->gga != nullptr) {
			struct timeval tv = {.tv_sec = (time_t)r->cfg.gga_period};
			(void)evtimer_add(r->gga, &tv);
		}
		return;
	}
	if (quoi & BEV_EVENT_EOF) {
		if (!lire(c)) {
			return; // ce qui restait l'a fermée (refus, fin chunked…) : déjà libérée
		}
		journal_ecrire(NIVEAU_INFO, "%s relay %s: upstream closed the connection", c->prefixe, r->cfg.local_mountpoint);
		fin_raison(c, "fin_lue");
	} else if (quoi & BEV_EVENT_TIMEOUT) {
		if (r->flux && (quoi & BEV_EVENT_READING)) {
			journal_ecrire(NIVEAU_INFO, "%s relay %s: upstream silent for %lld s", c->prefixe, r->cfg.local_mountpoint,
				       (long long)r->cfg.silence_timeout);
		} else {
			journal_ecrire(NIVEAU_INFO, "%s relay %s: ntripcli %s timeout", c->prefixe, r->cfg.local_mountpoint,
				       (quoi & BEV_EVENT_READING) ? "read" : "write");
		}
		fin_raison(c, "delai_lecture");
	} else if (quoi & BEV_EVENT_ERROR) {
		int err = EVUTIL_SOCKET_ERROR();
		journal_ecrire(NIVEAU_INFO, "%s relay %s: error on connection: %s", c->prefixe, r->cfg.local_mountpoint,
			       evutil_socket_error_to_string(err));
		fin_raison(c, "erreur_connexion");
	}
	// Pas encore connectée (refusée, délai) : l'adresse suivante de l'hôte, s'il en reste.
	if (!r->connectee && !s->arret && (quoi & (BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT)) && connecter(c)) {
		c->raison_fin = nullptr;
		return;
	}
	connexion_fermer(c);
}

// ---------------------------------------------------------------------------------------------
// Réglage

static void relais_liberer(struct relais *r)
{
	resolution_abandonner(r);
	if (r->attente != nullptr) {
		event_free(r->attente);
	}
	if (r->gga != nullptr) {
		event_free(r->gga);
	}
	amont_identifiants_liberer(&r->id);
	OPENSSL_cleanse(r->requete, sizeof r->requete);
	free(r->cfg.host);
	free(r->cfg.mountpoint);
	free(r->cfg.local_mountpoint);
	free(r->cfg.credentials_file);
	free(r);
}

// Coupe la connexion du relais (retiré par un rechargement, ou arrêt) puis le libère.
static void relais_retirer(struct relais *r, const char *raison)
{
	struct connexion *c = r->cnx;
	if (c != nullptr) {
		c->amont = nullptr; // plus d'essai suivant
		r->cnx = nullptr;
		fin_raison(c, raison);
		connexion_fermer(c);
	}
	relais_liberer(r);
}

[[nodiscard]] static bool meme_texte(const char *a, const char *b)
{
	return (a == nullptr && b == nullptr) || (a != nullptr && b != nullptr && strcmp(a, b) == 0);
}

[[nodiscard]] static bool meme_reel(double a, double b)
{
	return (isnan(a) && isnan(b)) || a == b;
}

// Mêmes clés (identifiants à part) ?
[[nodiscard]] static bool meme_relais(const struct cfg_relay *a, const struct cfg_relay *b)
{
	return strcmp(a->host, b->host) == 0 && a->port == b->port && strcmp(a->mountpoint, b->mountpoint) == 0 &&
	       strcmp(a->local_mountpoint, b->local_mountpoint) == 0 && meme_texte(a->credentials_file, b->credentials_file) &&
	       a->ntrip_version == b->ntrip_version && meme_reel(a->gga_latitude, b->gga_latitude) &&
	       meme_reel(a->gga_longitude, b->gga_longitude) && meme_reel(a->gga_altitude, b->gga_altitude) &&
	       a->gga_period == b->gga_period && a->retry_delay_min == b->retry_delay_min &&
	       a->retry_delay_max == b->retry_delay_max && a->silence_timeout == b->silence_timeout;
}

// Nouveau relais (copie de `c`, identifiants donnés à lui) ; nullptr si la mémoire manque (les
// identifiants sont alors effacés).
[[nodiscard]] static struct relais *relais_creer(struct service *s, const struct cfg_relay *c,
						 struct amont_identifiants *id)
{
	struct relais *r = calloc(1, sizeof *r);
	if (r == nullptr) {
		amont_identifiants_liberer(id);
		return nullptr;
	}
	r->service = s;
	r->id = *id;
	*id = (struct amont_identifiants){};
	r->cfg = *c;
	r->cfg.host = strdup(c->host);
	r->cfg.mountpoint = strdup(c->mountpoint);
	r->cfg.local_mountpoint = strdup(c->local_mountpoint);
	r->cfg.credentials_file = c->credentials_file != nullptr ? strdup(c->credentials_file) : nullptr;
	r->attente = evtimer_new(s->base, attente_cb, r);
	r->gga = isnan(c->gga_latitude) ? nullptr : event_new(s->base, -1, EV_PERSIST, gga_cb, r);
	if (r->cfg.host == nullptr || r->cfg.mountpoint == nullptr || r->cfg.local_mountpoint == nullptr ||
	    (c->credentials_file != nullptr && r->cfg.credentials_file == nullptr) || r->attente == nullptr ||
	    (!isnan(c->gga_latitude) && r->gga == nullptr)) {
		relais_liberer(r);
		return nullptr;
	}
	bool v6 = strchr(c->host, ':') != nullptr;
	(void)snprintf(r->hote, sizeof r->hote, "%s%s%s:%u", v6 ? "[" : "", c->host, v6 ? "]" : "", (unsigned int)c->port);
	return r;
}

// Identifiants de l'élément `c` (aucun sans credentials_file) ; faux, journal écrit, si le
// fichier ne se lit pas (le texte de l'erreur ne cite jamais son contenu).
[[nodiscard]] static bool lire_identifiants(struct service *s, const struct cfg_relay *c, struct amont_identifiants *id)
{
	*id = (struct amont_identifiants){};
	if (c->credentials_file == nullptr) {
		return true;
	}
	char *chemin = fichier_chemin(s->chemin_config, c->credentials_file);
	struct erreur err;
	bool ok = chemin != nullptr && amont_identifiants_lire(chemin, id, &err);
	if (!ok) {
		journal_ecrire(NIVEAU_ERR, "relay %s: can't read credentials_file %s (%s)", c->local_mountpoint,
			       chemin != nullptr ? chemin : c->credentials_file, chemin != nullptr ? err.texte : "out of memory");
	}
	free(chemin);
	return ok;
}

void amont_regler(struct service *s)
{
	const struct caster_config *cfg = &s->cfg;
	size_t n = cfg->nb_relay;
	struct relais **t = n > 0 ? calloc(n, sizeof *t) : nullptr;
	if (n > 0 && t == nullptr) {
		journal_ecrire(NIVEAU_ERR, "relay: out of memory, previous relays kept");
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		return;
	}
	bool *nouveau = n > 0 ? calloc(n, sizeof *nouveau) : nullptr;
	if (n > 0 && nouveau == nullptr) {
		free(t);
		journal_ecrire(NIVEAU_ERR, "relay: out of memory, previous relays kept");
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		return;
	}
	for (size_t k = 0; k < n; k++) {
		const struct cfg_relay *c = &cfg->relay[k];
		struct amont_identifiants id;
		bool lus = lire_identifiants(s, c, &id);
		// Ancien relais aux mêmes clés : gardé s'il a les mêmes identifiants, ou si le fichier ne se
		// lit plus (comme les autres fichiers relus en erreur : l'ancien est gardé).
		for (size_t j = 0; j < s->nb_relais; j++) {
			struct relais *a = s->relais[j];
			if (a != nullptr && meme_relais(&a->cfg, c) && (!lus || amont_identifiants_egaux(&a->id, &id))) {
				if (!lus) {
					journal_ecrire(NIVEAU_WARNING, "relay %s: previous credentials kept", c->local_mountpoint);
				}
				a->cfg.ligne = c->ligne;
				t[k] = a;
				s->relais[j] = nullptr;
				break;
			}
		}
		if (t[k] != nullptr) {
			amont_identifiants_liberer(&id);
			continue;
		}
		if (!lus) {
			continue; // pas de relais pour cet élément tant que son fichier ne se lit pas
		}
		t[k] = relais_creer(s, c, &id);
		if (t[k] == nullptr) {
			journal_ecrire(NIVEAU_ERR, "relay %s: out of memory, not started", c->local_mountpoint);
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
			continue;
		}
		nouveau[k] = true;
	}
	// Relais retirés ou changés : coupés d'abord (le nom local se libère pour le nouveau).
	for (size_t j = 0; j < s->nb_relais; j++) {
		if (s->relais[j] != nullptr) {
			journal_ecrire(NIVEAU_INFO, "relay %s: removed or changed by the configuration",
				       s->relais[j]->cfg.local_mountpoint);
			relais_retirer(s->relais[j], "relais_retire");
		}
	}
	free(s->relais);
	s->relais = t;
	s->nb_relais = n;
	for (size_t k = 0; k < n; k++) {
		if (nouveau[k]) {
			journal_ecrire(NIVEAU_INFO, "relay %s: from %s/%s (NTRIP %lld)", t[k]->cfg.local_mountpoint, t[k]->hote,
				       t[k]->cfg.mountpoint, (long long)t[k]->cfg.ntrip_version);
			essayer(t[k]);
		}
	}
	free(nouveau);
}

void amont_liberer(struct service *s)
{
	for (size_t k = 0; k < s->nb_relais; k++) {
		if (s->relais[k] != nullptr) {
			relais_retirer(s->relais[k], "arret");
		}
	}
	free(s->relais);
	s->relais = nullptr;
	s->nb_relais = 0;
	OPENSSL_cleanse(s->jeton_relais, sizeof s->jeton_relais);
}
