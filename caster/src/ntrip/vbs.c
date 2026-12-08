// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Aiguillage VBS (docs/contrats/ntrip.md § 6 ; banc 10, sonde p14). Un rover du point de montage
// `vbs_mountpoint` dont la base candidate la plus proche est dans la fenêtre [vbs_min_km,
// vbs_max_km] est servi par le caster VBS : une connexion sortante par rover, qui demande
// « GET /<lat>/<lon>/<alt>?c=<id>.<essai> », relaie la GGA du rover et redistribue le flux reçu.
// Refus (statut autre que 200), réponse illisible, connexion refusée ou coupée, délai : repli sur
// la base la plus proche, sans VBS pendant `vbs.retry_delay` (60 s par défaut), puis nouvel essai
// à la première GGA valide qui suit (near.c), même pour un rover immobile.
//
// Le service des autres rovers n'attend jamais cette connexion : elle est non bloquante (adresses
// résolues au démarrage avant la boucle, au rechargement par un fil à part : jamais dans la
// boucle), bornée en temps (ntripcli_default_read_timeout, ntripcli_default_write_timeout), en
// mémoire (réponse lue par morceaux, en-têtes bornés, GGA relayées seulement sous VBS_ENVOI_MAX
// octets en attente, flux redistribué avec la même borne par rover que les sources) et en nombre
// (VBS_SORTANTES_MAX). Toutes les adresses de l'hôte (VBS_ADRESSES_MAX au plus) sont essayées
// dans l'ordre jusqu'à la première qui se connecte.
//
// Liaison en HTTP clair, sans authentification : la position du rover (chemin de la requête,
// GGA relayées) passe en clair jusqu'au caster VBS (docs/contrats/ntrip.md § 6).

#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <event2/buffer.h>
#include <fcntl.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "journal/journal.h"
#include "ntrip/interne.h"

enum {
	VBS_SORTANTES_MAX = 1024,     // connexions sortantes ouvertes au plus
	VBS_ENVOI_MAX = 4096,         // octets en attente vers le caster VBS (GGA relayées)
	VBS_REPLI_DEFAUT_S = 60,      // `vbs.retry_delay` absent, ou élément `vbs` retiré au rechargement
	VBS_VIDAGE_S = 30,            // rover parti : fin du serveur attendue 30 s au plus
	VBS_LECTURE = 4096,
};

// Fin du repli « pour un moment » (journal de l'ancien caster), sur l'horloge monotone : maintenant
// plus `vbs.retry_delay` de l'élément `cv` (ntrip.md § 6.1, décision du propriétaire du
// 10/12/2026). Lu à chaque repli : un rechargement vaut pour les replis qui suivent.
[[nodiscard]] static int64_t fin_repli(const struct cfg_vbs *cv)
{
	int64_t s = cv != nullptr ? cv->retry_delay : VBS_REPLI_DEFAUT_S;
	return service_millisecondes() + s * 1000; // 3 600 s au plus (config.c) : pas de débordement
}

// Un élément `vbs` de la configuration : son hôte (copié : la configuration change au
// rechargement) et ses adresses.
struct vbs_hote {
	char *nom;
	uint16_t port;
	bool numerique;               // adresse écrite en chiffres : jamais de serveur de noms
	struct vbs_adresses adresses;
};

// Résolution des noms au rechargement, par un fil à part : getaddrinfo peut attendre le serveur
// de noms plusieurs secondes, la boucle jamais. Le fil ne touche qu'à cette structure et prévient
// la boucle par un octet dans un tube. Une seule à la fois (s->vbs_resolution).
struct vbs_resolution {
	pthread_mutex_t verrou;
	bool abandonnee;              // (verrou) la boucle s'arrête : le fil libère tout en finissant
	bool finie;                   // (verrou) le fil a fini : il ne touche plus à rien
	int tube[2];
	struct event *ev;             // lecture du tube, dans la boucle
	size_t nb;
	size_t *k;                    // élément `vbs` de chaque nom
	char **noms;
	uint16_t *ports;
	struct vbs_adresses *resultats;
};

// Adresses de `nom`:`port` (dans l'ordre rendu, VBS_ADRESSES_MAX au plus) ; `drapeaux` :
// AI_NUMERICHOST pour ne jamais interroger un serveur de noms. Faux si aucune.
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

// Lignes de l'actuel pour un hôte résolu : une par adresse exemptée du quota.
static void annoncer(const struct vbs_hote *h)
{
	for (size_t j = 0; j < h->adresses.nb; j++) {
		struct adresse a;
		if (!adresse_depuis_sockaddr((const struct sockaddr *)&h->adresses.a[j], h->adresses.longueur[j], &a)) {
			continue;
		}
		adresse_normaliser(&a); // « ::ffff:a.b.c.d » : écrite comme l'IPv4 (comme exempter)
		char ip[ADRESSE_TEXTE_MAX];
		if (inet_ntop(a.famille, a.octets, ip, sizeof ip) == nullptr) {
			(void)snprintf(ip, sizeof ip, "?");
		}
		journal_ecrire(NIVEAU_INFO, "vbs: %s (%s) exempted from the connection quota", h->nom, ip);
	}
}

static void non_resolu(const struct vbs_hote *h, const char *montage)
{
	journal_ecrire(NIVEAU_WARNING, "vbs: can't resolve %s, not exempted from the connection quota", h->nom);
	journal_ecrire(NIVEAU_WARNING, "vbs: can't resolve %s, VBS disabled for %s", h->nom, montage);
}

// Hôtes VBS exemptés du quota par adresse : toutes les adresses connues (s->exemptees).
static void exempter(struct service *s)
{
	size_t n = 0;
	for (size_t k = 0; k < s->nb_vbs_hotes; k++) {
		n += s->vbs_hotes[k].adresses.nb;
	}
	struct adresse *a = n > 0 ? calloc(n, sizeof *a) : nullptr;
	if (n > 0 && a == nullptr) {
		journal_ecrire(NIVEAU_ERR, "vbs: out of memory, previous quota exemptions kept");
		return;
	}
	size_t m = 0;
	for (size_t k = 0; k < s->nb_vbs_hotes; k++) {
		const struct vbs_adresses *v = &s->vbs_hotes[k].adresses;
		for (size_t j = 0; j < v->nb; j++) {
			if (adresse_depuis_sockaddr((const struct sockaddr *)&v->a[j], v->longueur[j], &a[m])) {
				// « ::ffff:a.b.c.d » écrite dans la configuration : comparée à l'adresse des clients,
				// qui est ramenée à l'IPv4 (sans cela, l'exemption était perdue sans un mot : PR 40).
				adresse_normaliser(&a[m]);
				m++;
			}
		}
	}
	free(s->exemptees);
	s->exemptees = a;
	s->nb_exemptees = m;
}

static void resolution_liberer(struct vbs_resolution *r)
{
	for (size_t i = 0; i < r->nb; i++) {
		free(r->noms[i]);
	}
	free(r->noms);
	free(r->k);
	free(r->ports);
	free(r->resultats);
	(void)pthread_mutex_destroy(&r->verrou);
	free(r);
}

static void *resolution_fil(void *arg) // nodiscard: non, point d'entrée du fil (pthread_create)
{
	struct vbs_resolution *r = arg;
	for (size_t i = 0; i < r->nb; i++) {
		(void)resoudre(r->noms[i], r->ports[i], 0, &r->resultats[i]);
	}
	(void)pthread_mutex_lock(&r->verrou);
	bool abandonnee = r->abandonnee;
	if (!abandonnee) {
		// Un octet dans un tube vide : écrit d'un coup. S'il ne l'était pas, la boucle garderait
		// les adresses d'avant (aucune autre conséquence).
		char o = 1;
		ssize_t w = write(r->tube[1], &o, 1);
		(void)w;
	}
	r->finie = true;
	(void)pthread_mutex_unlock(&r->verrou);
	if (abandonnee) {
		resolution_liberer(r); // la boucle est partie : plus personne d'autre ne la tient
	}
	return nullptr;
}

static void lancer_resolution(struct service *s);

// Fin d'une résolution, dans la boucle.
static void resolution_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)quoi;
	struct service *s = arg;
	struct vbs_resolution *r = s->vbs_resolution;
	char o;
	ssize_t lu = read(fd, &o, 1);
	(void)lu;
	(void)pthread_mutex_lock(&r->verrou); // le fil a fini, verrou rendu compris
	(void)pthread_mutex_unlock(&r->verrou);
	s->vbs_resolution = nullptr;
	if (!s->vbs_a_resoudre) {
		for (size_t i = 0; i < r->nb && r->k[i] < s->nb_vbs_hotes; i++) {
			struct vbs_hote *h = &s->vbs_hotes[r->k[i]];
			const char *montage = s->cfg.vbs[r->k[i]].vbs_mountpoint;
			if (r->resultats[i].nb > 0) {
				h->adresses = r->resultats[i];
				annoncer(h);
			} else if (h->adresses.nb > 0) {
				journal_ecrire(NIVEAU_WARNING, "vbs: can't resolve %s, previous addresses kept for %s", h->nom,
					       montage);
			} else {
				non_resolu(h, montage);
			}
		}
		exempter(s);
	}
	event_free(r->ev);
	(void)close(r->tube[0]);
	(void)close(r->tube[1]);
	resolution_liberer(r);
	if (s->vbs_a_resoudre) {
		s->vbs_a_resoudre = false; // un rechargement est venu entre-temps : ses noms à leur tour
		lancer_resolution(s);
	}
}

// Lance la résolution des noms de la configuration en cours (une à la fois).
static void lancer_resolution(struct service *s)
{
	if (s->vbs_resolution != nullptr) {
		s->vbs_a_resoudre = true;
		return;
	}
	size_t n = 0;
	for (size_t k = 0; k < s->nb_vbs_hotes; k++) {
		n += !s->vbs_hotes[k].numerique;
	}
	if (n == 0) {
		return;
	}
	struct vbs_resolution *r = calloc(1, sizeof *r);
	bool ok = r != nullptr;
	if (ok) {
		r->tube[0] = r->tube[1] = -1;
		r->k = calloc(n, sizeof *r->k);
		r->noms = calloc(n, sizeof *r->noms);
		r->ports = calloc(n, sizeof *r->ports);
		r->resultats = calloc(n, sizeof *r->resultats);
		ok = r->k != nullptr && r->noms != nullptr && r->ports != nullptr && r->resultats != nullptr &&
		     pthread_mutex_init(&r->verrou, nullptr) == 0;
		if (!ok) {
			free(r->k);
			free(r->noms);
			free(r->ports);
			free(r->resultats);
			free(r);
			r = nullptr;
		}
	}
	for (size_t k = 0; ok && k < s->nb_vbs_hotes; k++) {
		if (!s->vbs_hotes[k].numerique) {
			r->k[r->nb] = k;
			r->ports[r->nb] = s->vbs_hotes[k].port;
			r->noms[r->nb] = strdup(s->vbs_hotes[k].nom);
			ok = r->noms[r->nb++] != nullptr;
		}
	}
	ok = ok && pipe(r->tube) == 0;
	if (ok) {
		(void)fcntl(r->tube[0], F_SETFD, FD_CLOEXEC);
		(void)fcntl(r->tube[1], F_SETFD, FD_CLOEXEC);
		r->ev = event_new(s->base, r->tube[0], EV_READ, resolution_cb, s);
		ok = r->ev != nullptr && event_add(r->ev, nullptr) == 0;
	}
	if (ok) {
		// Le fil ne reçoit aucun signal : ils restent à la boucle.
		sigset_t tous;
		sigset_t avant;
		sigfillset(&tous);
		pthread_attr_t attr;
		pthread_t fil;
		bool masque = pthread_sigmask(SIG_SETMASK, &tous, &avant) == 0;
		ok = pthread_attr_init(&attr) == 0;
		if (ok) {
			ok = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) == 0 &&
			     pthread_create(&fil, &attr, resolution_fil, r) == 0;
			(void)pthread_attr_destroy(&attr);
		}
		if (masque) {
			(void)pthread_sigmask(SIG_SETMASK, &avant, nullptr);
		}
	}
	if (!ok) {
		journal_ecrire(NIVEAU_ERR, "vbs: can't start name resolution, previous addresses kept");
		if (r != nullptr) {
			if (r->ev != nullptr) {
				event_free(r->ev);
			}
			if (r->tube[0] >= 0) {
				(void)close(r->tube[0]);
				(void)close(r->tube[1]);
			}
			resolution_liberer(r);
		}
		return;
	}
	s->vbs_resolution = r;
}

void vbs_liberer(struct service *s)
{
	struct vbs_resolution *r = s->vbs_resolution;
	if (r != nullptr) {
		// Arrêt pendant une résolution : le fil, s'il attend encore le serveur de noms, libère
		// tout en finissant ; sinon c'est fait ici.
		(void)pthread_mutex_lock(&r->verrou);
		bool finie = r->finie;
		r->abandonnee = true;
		event_free(r->ev);
		(void)close(r->tube[0]);
		(void)close(r->tube[1]);
		(void)pthread_mutex_unlock(&r->verrou);
		if (finie) {
			resolution_liberer(r);
		}
		s->vbs_resolution = nullptr;
	}
	s->vbs_a_resoudre = false;
	for (size_t k = 0; k < s->nb_vbs_hotes; k++) {
		free(s->vbs_hotes[k].nom);
	}
	free(s->vbs_hotes);
	s->vbs_hotes = nullptr;
	s->nb_vbs_hotes = 0;
}

void vbs_regler(struct service *s, bool demarrage)
{
	size_t n = s->cfg.nb_vbs;
	struct vbs_hote *h = n > 0 ? calloc(n, sizeof *h) : nullptr;
	bool ok = n == 0 || h != nullptr;
	for (size_t k = 0; ok && k < n; k++) {
		h[k].nom = strdup(s->cfg.vbs[k].host);
		h[k].port = s->cfg.vbs[k].port;
		ok = h[k].nom != nullptr;
	}
	if (!ok) {
		// Les éléments ont changé : les adresses d'avant ne leur correspondent plus.
		journal_ecrire(NIVEAU_ERR, "vbs: out of memory, VBS disabled");
		for (size_t k = 0; h != nullptr && k < n; k++) {
			free(h[k].nom);
		}
		free(h);
		vbs_liberer(s);
		exempter(s);
		return;
	}
	for (size_t k = 0; k < n; k++) {
		const char *montage = s->cfg.vbs[k].vbs_mountpoint;
		h[k].numerique = resoudre(h[k].nom, h[k].port, AI_NUMERICHOST, &h[k].adresses);
		if (h[k].numerique || (demarrage && resoudre(h[k].nom, h[k].port, 0, &h[k].adresses))) {
			annoncer(&h[k]);
			continue;
		}
		if (demarrage) {
			non_resolu(&h[k], montage);
			continue;
		}
		// Nom, au rechargement : les adresses du même hôte et du même port gardées en attendant le
		// fil de résolution.
		for (size_t j = 0; j < s->nb_vbs_hotes; j++) {
			const struct vbs_hote *a = &s->vbs_hotes[j];
			if (a->port == h[k].port && strcmp(a->nom, h[k].nom) == 0) {
				h[k].adresses = a->adresses;
				break;
			}
		}
	}
	struct vbs_resolution *r = s->vbs_resolution;
	s->vbs_resolution = nullptr; // gardée : vbs_liberer ne l'abandonne pas
	vbs_liberer(s);
	s->vbs_resolution = r;
	s->vbs_hotes = h;
	s->nb_vbs_hotes = n;
	exempter(s);
	if (!demarrage) {
		lancer_resolution(s);
	}
}

[[nodiscard]] const struct cfg_vbs *vbs_config(const struct service *s, const struct connexion *c)
{
	if (c->montage_virtuel == nullptr) {
		return nullptr;
	}
	for (size_t k = 0; k < s->cfg.nb_vbs; k++) {
		if (strcmp(s->cfg.vbs[k].vbs_mountpoint, c->montage_virtuel) == 0) {
			return &s->cfg.vbs[k];
		}
	}
	return nullptr;
}

[[nodiscard]] static long delai(int64_t v)
{
	return v > 0 && v <= 86400 ? (long)v : DEFAUT_DELAI_S;
}

// Fin de la connexion sortante : journal de l'actuel, puis fermeture (la base VBS part avec elle :
// son rover, s'il y en a un, se replie).
static void finir(struct connexion *f)
{
	struct service *s = f->service;
	struct vbs_sortie *v = f->vbs;
	size_t reste = f->bev != nullptr ? evbuffer_get_length(bufferevent_get_input(f->bev)) : 0;
	// Envoyés : confiés à l'envoi, moins ce qui attend encore (connexion refusée : rien).
	// Ni ce qui a été jeté avec un essai précédent (autre adresse de l'hôte). Essai en cours
	// jamais lancé (échec sur-le-champ) : rien de ce qu'il garde n'a été compté.
	size_t attente = f->bev != nullptr && v->essai_compte ? evbuffer_get_length(bufferevent_get_output(f->bev)) : 0;
	uint64_t partis = v->envoyes > v->perdus ? v->envoyes - v->perdus : 0;
	uint64_t envoyes = partis > attente ? partis - attente : 0;
	journal_ecrire(NIVEAU_INFO, "%s Connection closed, duration %lld ms, bytes received %llu sent %llu left %zu.",
		       f->prefixe, (long long)(service_millisecondes() - v->debut_ms), (unsigned long long)v->recus,
		       (unsigned long long)envoyes, reste);
	char fin[sizeof v->hote + 96];
	// Identifiant opaque (pas une adresse mémoire : rien de la disposition du processus au journal).
	(void)snprintf(fin, sizeof fin, "Stopping source_fetcher (0x%012llx) from %s: not running", (unsigned long long)f->id,
		 v->hote);
	s->nb_vbs_sortantes--;
	connexion_fermer(f); // base_retirer : « Unregistered livesource vbs:… type FETCHED », repli du rover
	journal_ecrire(NIVEAU_INFO, "%s", fin);
}

// Textes ci-dessous : tailles prévues pour leur contenu le plus long (port : 5 chiffres ; hôte de la
// configuration : 253 octets au plus ; numéros : 20 chiffres) ; jamais coupés.
static void lire_flux(struct connexion *f, const unsigned char *o, size_t n)
{
	const struct vbs_sortie *v = f->vbs;
	if (v->vidage || f->base == nullptr) {
		return; // rover parti : rien à redistribuer
	}
	if (!f->src->chunked) {
		base_relayer(f->service, f, o, n);
		return;
	}
	while (n > 0 && f->base != nullptr) {
		size_t pris;
		struct chunked_sortie sortie;
		enum chunked_evenement ev = chunked_avancer(&f->src->dechunk, o, n, &pris, &sortie);
		o += pris;
		n -= pris;
		if (ev == CHUNKED_DONNEES) {
			base_relayer(f->service, f, sortie.donnees, sortie.nb_donnees);
		} else if (ev == CHUNKED_TAILLE_INVALIDE || ev == CHUNKED_TERMINE) {
			return; // fin du flux : la connexion se termine à la lecture suivante (finir)
		}
	}
}

// Lit ce qui est arrivé ; faux si la connexion a été fermée (et libérée) pendant la lecture.
[[nodiscard]] static bool lire(struct connexion *f)
{
	struct vbs_sortie *v = f->vbs;
	struct evbuffer *e = bufferevent_get_input(f->bev);
	while (evbuffer_get_length(e) > 0) {
		size_t dispo = evbuffer_get_length(e);
		size_t n = dispo < VBS_LECTURE ? dispo : VBS_LECTURE;
		const unsigned char *o = evbuffer_pullup(e, (ev_ssize_t)n);
		if (o == nullptr) {
			finir(f);
			return false;
		}
		if (v->flux) {
			v->recus += n;
			lire_flux(f, o, n);
			if (f->src->chunked && (f->src->dechunk.etat == CHUNKED_ETAT_TERMINE ||
						 f->src->dechunk.etat == CHUNKED_ETAT_ERREUR)) {
				(void)evbuffer_drain(e, n);
				finir(f);
				return false;
			}
			(void)evbuffer_drain(e, n);
			continue;
		}
		size_t pris;
		enum vbs_lecture l = vbs_reponse_avancer(&v->reponse, o, n, &pris);
		(void)evbuffer_drain(e, pris);
		v->recus += pris;
		switch (l) {
		case VBS_ATTENTE:
			break;
		case VBS_FLUX:
			v->flux = true;
			if (v->reponse.chunked) {
				f->src->chunked = true;
				chunked_init(&f->src->dechunk);
			}
			if (f->base != nullptr) {
				journal_ecrire(NIVEAU_INFO, "%s starting redistribute for %s", f->prefixe, f->base->nom);
			}
			break;
		case VBS_REFUS:
			journal_ecrire(NIVEAU_INFO, "%s failed request on %s, status_code %d", f->prefixe, v->chemin,
				       v->reponse.code);
			finir(f);
			return false;
		case VBS_ILLISIBLE:
			journal_ecrire(NIVEAU_INFO, "%s failed request to %s, unreadable response", f->prefixe, v->hote);
			finir(f);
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

static void evenement_cb(struct bufferevent *bev, short quoi, void *arg);

// Connexion vers la prochaine adresse de l'hôte qui l'accepte (requête en attente d'envoi) ;
// faux s'il n'en reste aucune.
[[nodiscard]] static bool connecter(struct connexion *f)
{
	struct service *s = f->service;
	struct vbs_sortie *v = f->vbs;
	while (v->essai_adresse < v->adresses.nb) {
		size_t j = v->essai_adresse++;
		if (f->bev != nullptr) {
			// Essai précédent ; ce qui attendait encore (requête, GGA) part avec lui. Le compte des
			// octets confiés à l'envoi n'est pas diminué : il ne recule jamais (métriques). Un essai
			// qui a échoué sur-le-champ n'avait rien compté : rien n'est perdu.
			if (v->essai_compte) {
				v->perdus += evbuffer_get_length(bufferevent_get_output(f->bev));
			}
			bufferevent_free(f->bev);
		}
		v->essai_compte = false;
		f->bev = bufferevent_socket_new(s->base, -1, BEV_OPT_CLOSE_ON_FREE);
		if (f->bev == nullptr) {
			return false;
		}
		bufferevent_setcb(f->bev, lire_cb, nullptr, evenement_cb, f);
		struct timeval lecture = {.tv_sec = delai(s->cfg.ntripcli_default_read_timeout)};
		struct timeval ecriture = {.tv_sec = delai(s->cfg.ntripcli_default_write_timeout)};
		bufferevent_set_timeouts(f->bev, &lecture, &ecriture);
		if (evbuffer_add(bufferevent_get_output(f->bev), v->requete, v->longueur_requete) == 0 &&
		    bufferevent_enable(f->bev, EV_READ | EV_WRITE) == 0 &&
		    bufferevent_socket_connect(f->bev, (struct sockaddr *)&v->adresses.a[j], (int)v->adresses.longueur[j]) ==
			    0) {
			v->envoyes += v->longueur_requete;
			v->essai_compte = true;
			return true;
		}
	}
	return false;
}

static void evenement_cb(struct bufferevent *bev, short quoi, void *arg)
{
	(void)bev;
	struct connexion *f = arg;
	struct vbs_sortie *v = f->vbs;
	if (quoi & BEV_EVENT_CONNECTED) {
		v->connectee = true;
		journal_ecrire(NIVEAU_INFO, "%s Connected to %s for %s", f->prefixe, v->hote, v->chemin);
		return;
	}
	if (quoi & BEV_EVENT_EOF) {
		if (!lire(f)) {
			return; // ce qui restait l'a fermée (refus, fin chunked…) : déjà libérée
		}
		journal_ecrire(NIVEAU_INFO, "%s Server EOF", f->prefixe);
	} else if (quoi & BEV_EVENT_TIMEOUT) {
		journal_ecrire(NIVEAU_INFO, "%s ntripcli %s timeout", f->prefixe, (quoi & BEV_EVENT_READING) ? "read" : "write");
	} else if (quoi & BEV_EVENT_ERROR) {
		int err = EVUTIL_SOCKET_ERROR();
		journal_ecrire(NIVEAU_INFO, "%s Got an error on connection: %s", f->prefixe,
			       evutil_socket_error_to_string(err));
	}
	// Pas encore connectée (refusée, délai) : l'adresse suivante de l'hôte, s'il en reste.
	if (!v->connectee && !v->vidage && (quoi & (BEV_EVENT_ERROR | BEV_EVENT_TIMEOUT)) && connecter(f)) {
		return;
	}
	finir(f);
}

// Fin du vidage : le caster VBS n'a pas fermé à temps ; ou fermeture différée demandée par
// vbs_lacher (event_active).
static void vidage_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	finir(arg);
}

// Ouvre la connexion sortante pour `rover` ; rend la connexion (état CNX_VBS), ou nullptr (rien
// n'est ouvert, ligne de journal écrite).
[[nodiscard]] static struct connexion *ouvrir(struct connexion *rover, const struct cfg_vbs *cv, size_t k)
{
	struct service *s = rover->service;
	struct connexion *f = calloc(1, sizeof *f);
	struct vbs_sortie *v = calloc(1, sizeof *v);
	struct etat_source *src = calloc(1, sizeof *src);
	if (f == nullptr || v == nullptr || src == nullptr) {
		free(f);
		free(v);
		free(src);
		journal_ecrire(NIVEAU_ERR, "%s out of memory for VBS", rover->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		return nullptr;
	}
	// Minuterie de fin créée dès l'ouverture : vbs_lacher, appelé quand le rover part (parfois au
	// milieu de la diffusion d'un paquet de cette connexion), ne peut alors plus manquer de quoi
	// différer la fermeture.
	f->minuterie = evtimer_new(s->base, vidage_cb, f);
	if (f->minuterie == nullptr) {
		free(f);
		free(v);
		free(src);
		journal_ecrire(NIVEAU_ERR, "%s out of memory for VBS", rover->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		return nullptr;
	}
	rtcm_decoupe_init(&src->decoupe);
	src->mode_annonce = false; // jamais brut (nom « vbs:… »), mais lu par base_relayer
	src->brut = false;
	f->service = s;
	f->id = ++s->dernier_id;
	f->etat = CNX_VBS;
	http_requete_init(&f->requete); // jamais remplie ; libérée comme celle des autres connexions
	f->vbs = v;
	f->src = src;
	vbs_reponse_init(&v->reponse);
	v->rover = rover;
	v->debut_ms = service_millisecondes();
	(void)snprintf(v->hote, sizeof v->hote, "%s:%u", cv->host, (unsigned int)cv->port);
	rover->vbs_essais++;
	v->adresses = s->vbs_hotes[k].adresses;
	size_t lr = 0;
	if (vbs_chemin(rover->near_pos, &rover->near_gga, rover->id, rover->vbs_essais, v->chemin, sizeof v->chemin)) {
		lr = vbs_requete(v->chemin, cv->host, cv->port, v->requete, sizeof v->requete);
	}
	v->longueur_requete = lr;
	if (lr == 0) {
		journal_ecrire(NIVEAU_ERR, "%s VBS: can't build the request for %s", rover->prefixe, v->hote);
		event_free(f->minuterie);
		free(src);
		free(v);
		free(f);
		return nullptr;
	}
	// Lignes de l'actuel avant la connexion (banc 10).
	(void)snprintf(f->prefixe, sizeof f->prefixe, "- %llu", (unsigned long long)f->id);
	journal_ecrire(NIVEAU_INFO, "%s Connection: (keepalive) 0", f->prefixe);
	journal_ecrire(NIVEAU_INFO, "%s Starting source_fetcher from %s", f->prefixe, v->hote);
	(void)snprintf(f->prefixe, sizeof f->prefixe, "%.*s %llu", (int)(sizeof f->prefixe - 24), v->hote,
		 (unsigned long long)f->id);
	f->suivante = s->connexions;
	if (s->connexions != nullptr) {
		s->connexions->precedente = f;
	}
	s->connexions = f;
	s->nb_connexions++;
	s->nb_vbs_sortantes++;
	if (!connecter(f)) {
		journal_ecrire(NIVEAU_ERR, "%s VBS: can't connect to %s", rover->prefixe, v->hote);
		v->rover = nullptr;
		s->nb_vbs_sortantes--;
		connexion_fermer(f);
		return nullptr;
	}
	return f;
}

[[nodiscard]] bool vbs_choisir(struct connexion *c, const struct cfg_vbs *cv, const struct near_resultat *r)
{
	struct service *s = c->service;
	if (c->vbs_sortante != nullptr) {
		// Déjà servi par le VBS : il y reste tant que la base la plus proche n'est pas nettement
		// hors de la fenêtre (aucune base candidate : il y reste aussi).
		return r->nb == 0 || !vbs_hors_fenetre(r->d[0], cv->vbs_min_km, cv->vbs_max_km, cv->hysteresis_m);
	}
	if (r->nb == 0 || !vbs_dans_fenetre(r->d[0], cv->vbs_min_km, cv->vbs_max_km) ||
	    service_millisecondes() < c->vbs_repli_ms) {
		return false;
	}
	size_t k = (size_t)(cv - s->cfg.vbs);
	if (k >= s->nb_vbs_hotes || s->vbs_hotes[k].adresses.nb == 0) {
		return false; // hôte non résolu (journal au chargement), ou pas encore (rechargement)
	}
	// Bornes : VBS_SORTANTES_MAX connexions sortantes, et le plafond des connexions (max_clients,
	// qui suit la limite de descripteurs) : une connexion sortante y compte comme un client.
	bool plein_clients = s->max_clients > 0 && s->nb_connexions >= s->max_clients;
	if (s->nb_vbs_sortantes >= VBS_SORTANTES_MAX || plein_clients) {
		// Refus : même repli qu'après un échec de la connexion (vbs.retry_delay), sans quoi chaque
		// recalcul du rover (déplacement, base qui arrive ou part, rechargement) réessaierait et
		// compterait un refus de plus sans aucune connexion de plus (relecture de la PR 50).
		c->vbs_repli_ms = fin_repli(cv);
		if (plein_clients) {
			// Connexion refusée au plafond, comme un client entrant : comptée une fois par refus
			// (metrics.md § 4.4).
			evenements_alerte(s, ALERTE_MAX_CLIENTS, 1);
		}
		time_t t = service_secondes();
		if (t != s->dernier_vbs_plein) {
			journal_ecrire(NIVEAU_WARNING, "VBS: too many upstream connections (max %d) or connections (max %zu), nearest base served",
				       VBS_SORTANTES_MAX, s->max_clients);
			s->dernier_vbs_plein = t;
		}
		return false;
	}
	struct connexion *f = ouvrir(c, cv, k);
	if (f == nullptr) {
		// Échec sur-le-champ (aucune adresse n'a pu être essayée, mémoire) : repli comme après un
		// échec de la connexion, sans quoi chaque recalcul réessaierait (et l'écrirait au
		// journal).
		c->vbs_repli_ms = fin_repli(cv);
		return false;
	}
	char nom[48];
	(void)snprintf(nom, sizeof nom, "vbs:%llu.%u", (unsigned long long)c->id, c->vbs_essais);
	struct base_vivante *b = base_creer_vbs(nom, f->vbs->chemin + 1, f);
	if (b == nullptr) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory for VBS", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		c->vbs_repli_ms = fin_repli(cv);
		f->vbs->rover = nullptr;
		s->nb_vbs_sortantes--;
		connexion_fermer(f);
		return false;
	}
	f->base = b;
	struct base_vivante *avant = c->abonnement;
	journal_ecrire(NIVEAU_INFO, "%s Switching virtual source from %s to %s", c->prefixe,
		       avant != nullptr ? avant->nom : "(null)", b->nom);
	base_desabonner(c);
	base_abonner(b, c);
	c->vbs_sortante = f;
	c->vbs_repli_ms = 0; // servi par le VBS : plus de repli en cours (near.c)
	journal_ecrire(NIVEAU_INFO, "%s subscription done to %s", c->prefixe, b->nom);
	journal_ecrire(NIVEAU_INFO, "%s VBS: attached at %s, tile %.1f/%.1f (nearest base %.1f km)", c->prefixe,
		       f->vbs->hote, (double)c->near_pos.lat, (double)c->near_pos.lon, (double)r->d[0] / 1000);
	virtuels_noter_choix(c, "vbs");
	if (!c->evt_rover) {
		evenements_rover_connect(c, c->montage_virtuel, c->ntrip2);
	} else {
		evenements_rover_bascule(c, "vbs");
	}
	return true;
}

void vbs_lacher(struct connexion *rover)
{
	struct connexion *f = rover->vbs_sortante;
	if (f == nullptr) {
		return;
	}
	rover->vbs_sortante = nullptr;
	struct vbs_sortie *v = f->vbs;
	v->rover = nullptr;
	if (rover->abonnement == f->base) {
		base_desabonner(rover);
	}
	if (f->service->arret) {
		return; // l'arrêt ferme tout
	}
	// Plus personne à servir. Comme l'actuel (banc 10 : la connexion reste ouverte après le départ
	// du rover, puis « Server EOF » quand le caster VBS la ferme), la fin du serveur est attendue ;
	// ici au plus VBS_VIDAGE_S secondes (et le délai de lecture), ce qu'il envoie est jeté. Pas
	// encore connectée : fermée sans attendre (au tour suivant de la boucle).
	//
	// Jamais fermée ici même : le rover peut partir pendant que cette connexion diffuse un de ses
	// paquets (rover coupé pour retard ou manque de mémoire dans diffuser), qui relit ensuite la
	// connexion et sa base. La fermeture passe par la minuterie créée à l'ouverture : armée pour
	// le vidage, ou rendue active pour le tour suivant de la boucle (event_active, qui ne peut pas
	// échouer) si la connexion n'est pas établie ou si l'armement échoue (relecture de main,
	// 08ebe90 : lecture de mémoire libérée).
	v->vidage = true;
	struct timeval tv = {.tv_sec = VBS_VIDAGE_S};
	if (!v->connectee || evtimer_add(f->minuterie, &tv) != 0) {
		event_active(f->minuterie, EV_TIMEOUT, 1);
	}
}

void vbs_relayer_gga(struct connexion *rover, const char *ligne, size_t n)
{
	struct connexion *f = rover->vbs_sortante;
	if (f == nullptr || f->vbs->vidage) {
		return;
	}
	struct evbuffer *sortie = bufferevent_get_output(f->bev);
	size_t total;
	if (ckd_add(&total, n, (size_t)2) || evbuffer_get_length(sortie) + total > VBS_ENVOI_MAX) {
		return; // caster VBS qui ne lit plus : la GGA n'est pas gardée
	}
	if (evbuffer_add(sortie, ligne, n) == 0 && evbuffer_add(sortie, "\r\n", 2) == 0) {
		f->vbs->envoyes += total;
	}
}

void vbs_repli(struct connexion *rover)
{
	journal_ecrire(NIVEAU_INFO, "%s VBS: leaving (upstream refused or failed; nearest base for a while)",
		       rover->prefixe);
	rover->vbs_sortante = nullptr;
	// Élément du point de montage tel qu'il est maintenant (retiré au rechargement : défaut).
	rover->vbs_repli_ms = fin_repli(vbs_config(rover->service, rover));
}
