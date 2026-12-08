// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Générateur de charge NTRIP (étape 10, docs/banc-charge.md ; outil retenu le 01/12/2026,
// docs/outils-retenus.md). Programme à part, jamais lié au caster : il ne connaît du caster que
// le réseau et, s'il tourne sur la même machine, /proc/PID.
//
//   charge-ntrip --ecrire-config DOSSIER [--sources N] [--port P] [--vbs-port V] …
//   charge-ntrip [--hote IP] --port P [--sources N] [--rovers M] [--montee S] [--duree S] …
//
// Lance N sources (trames RTCM 3 à 1 Hz : MSM7 de quatre constellations, 1005, 1033 et 1230
// toutes les 10 s, NTRIP 1 `SOURCE`, NTRIP 2 `POST`, NTRIP 2 `chunked`) puis M rovers en montée
// progressive (NTRIP 1 et 2 ; bases nommées, `NEAR` et `VBS` avec GGA, dans le flux ou en en-tête
// `Ntrip-GGA`) ; un caster VBS simulé répond aux connexions du caster. Chaque trame porte sa
// source, son numéro et son heure d'envoi : chaque rover compte les trames perdues, en désordre,
// d'une autre base que la sienne, et la latence source → rover de chacune. Mesure aussi le
// processeur, la mémoire et les descripteurs du caster (/proc/PID). Sortie : une ligne CSV par
// seconde, puis un résumé ; code de sortie 1 si un critère (--max-…) n'est pas tenu.
//
// Sécurité (AGENTS.md § 4) : adresse IP littérale seulement (aucun nom résolu) ; par défaut
// 127.0.0.1, et toute adresse qui n'est pas de bouclage est refusée sans --hors-boucle.

#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "charge_outils.h"

enum {
	ENTETE_MAX = 4096,             // réponse d'en-têtes lue au plus
	SOURCES_MAX = 100000,
	ROVERS_MAX = 1000000,
	TOP_MS = 50,                   // période de la minuterie de montée et des GGA
	SOURCE_RETARD_MAX = 1 << 20,   // octets en attente vers le caster au-delà : source « bloquée »
};

enum genre { NOMME, NEAR, VBS };
enum etat { ATTENTE, CONNEXION, ENTETES, FLUX, FINI, ECHEC };

struct options {
	const char *hote;
	const char *ecoute;           // --ecrire-config : adresse d'écoute du caster
	const char *dossier;          // --ecrire-config
	const char *csv;
	const char *vbs_hote;
	uint16_t port;
	uint16_t vbs_port;
	bool hors_boucle;
	uint32_t sources;
	uint32_t rovers;
	double attente;               // secondes entre les sources et le premier rover
	double montee;
	double duree;                 // palier, après la montée
	double vidange;
	double part_v1;
	double part_near;
	double part_vbs;
	double periode_gga;
	long pid;
	double max_p99_ms;
	double max_connexion_p99_ms;
	uint64_t max_pertes;
	uint64_t max_erreurs;
};

// Une source : base du caster (id = rang) ou flux du caster VBS simulé (id ≥ CHARGE_VBS_ID).
struct flux {
	struct bufferevent *bev;
	struct event *minuterie;
	uint32_t id;
	int forme;                    // 0 SOURCE, 1 POST, 2 POST chunked ; -1 VBS simulé
	enum etat etat;
	uint32_t numero;              // dernier numéro de trame envoyé
	uint32_t epoque;
	uint64_t prochaine_ns;
	bool bloquee;
	bool libre;                   // VBS : place rendue (pile `libres`)
	uint32_t generation;          // VBS : réemplois de la place
	bool position_lue;            // VBS : position du chemin de la requête
	double lat, lon;
};

struct rover {
	struct bufferevent *bev;
	uint32_t rang;
	uint32_t base;
	enum genre genre;
	enum etat etat;
	bool v1;
	bool entete_gga;
	double lat, lon;
	uint64_t debut_ns, entete_ns, gga_ns;
	struct charge_suivi suivi;
	bool ligne_vide_possible;     // NTRIP 1 : « ICY 200 OK\r\n » reçu seul
	bool chunked;                 // NTRIP 2 : réponse en Transfer-Encoding: chunked
	struct charge_chunk chunk;
	struct evbuffer *donnees;     // flux décodé (chunked)
};

struct compteurs {
	uint64_t trames_envoyees, octets_envoyes;
	uint64_t trames_recues, octets_recus;
	uint64_t pertes_fin, crc_faux, non_marquees;
	uint64_t octets_hors_trame, anciennes, chunked_erreurs, chunked_rovers;
	uint64_t sources_acceptees, sources_refusees, sources_coupees, sources_bloquees;
	uint64_t rovers_acceptes, rovers_refuses, rovers_coupes, rovers_echec_connexion, rovers_sans_donnees;
	uint64_t vbs_connexions, vbs_refus, gga_envoyees;
};

struct proc {
	uint64_t tops;
	uint64_t rss_kio, hwm_kio;
	uint64_t fd;
	bool lu;
};

static struct options opt = {
	.hote = "127.0.0.1",
	.ecoute = "127.0.0.1",
	.vbs_hote = "127.0.0.1",
	.port = 0,
	.sources = 10,
	.rovers = 100,
	.attente = 1.0,
	.montee = 10.0,
	.duree = 20.0,
	.vidange = 3.0,
	.part_v1 = 0.3,
	.part_near = 0.3,
	.part_vbs = 0.0,
	.periode_gga = 5.0,
};

static struct event_base *base;
static struct sockaddr_storage cible;
static socklen_t cible_longueur;
static struct flux *sources;
// Flux du caster VBS simulé : cap_vbs places (2^20 au plus), n_vbs déjà servies, places rendues
// dans `libres`. Identifiant : CHARGE_VBS_ID | génération (10 bits) << 20 | place.
enum { VBS_PLACES_MAX = 1 << 20 };
static struct flux *vbs;
static uint32_t n_vbs, cap_vbs;
static uint32_t *libres;
static uint32_t n_libres;
static struct rover *rovers;
static uint32_t rovers_lances;
static struct compteurs cpt;
static struct charge_bilan bilan;   // trous, désordre, bascules, autre base : tous les rovers
static struct charge_histo *latence, *latence_seconde, *connexion;
static uint64_t t0_ns, fin_envoi_ns, debut_palier_ns;
static FILE *csv;
static struct evconnlistener *auditeur_vbs;
static bool envoi_fini, palier_lu;
static struct event *top, *seconde, *arret, *signal_int;
static struct proc caster_avant, caster_palier, caster_fin, outil_palier, outil_fin;
static double caster_cpu_max;
static uint64_t caster_fd_max, caster_rss_max;
static struct proc derniere_caster, derniere_outil;
static uint64_t derniere_ns;
static uint64_t derniers_octets_recus;

[[nodiscard]] static uint64_t maintenant_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ULL + (uint64_t)t.tv_nsec;
}

[[nodiscard]] static struct timeval duree_tv(uint64_t ns)
{
	return (struct timeval){.tv_sec = (time_t)(ns / 1000000000ULL), .tv_usec = (suseconds_t)(ns % 1000000000ULL / 1000)};
}

[[nodiscard]] static uint64_t secondes_ns(double s)
{
	return (uint64_t)llround(s * 1e9);
}

static void nom_base(char *t, size_t n, uint32_t i)
{
	(void)snprintf(t, n, "CH%05u", (unsigned)i);
}

// ---------------------------------------------------------------------------------------------
// Lecture de /proc

[[nodiscard]] static bool lire_petit_fichier(const char *chemin, char *t, size_t cap)
{
	int fd = open(chemin, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return false;
	}
	size_t lu = 0;
	while (lu + 1 < cap) {
		ssize_t r = read(fd, t + lu, cap - 1 - lu);
		if (r < 0 && errno == EINTR) {
			continue;
		}
		if (r <= 0) {
			break;
		}
		lu += (size_t)r;
	}
	t[lu] = '\0';
	(void)close(fd);
	return lu > 0;
}

[[nodiscard]] static struct proc lire_proc(long pid)
{
	struct proc p = {0};
	char dossier[32];
	char chemin[64];
	char t[4096];
	int l = pid == 0 ? snprintf(dossier, sizeof dossier, "/proc/self") : snprintf(dossier, sizeof dossier, "/proc/%ld", pid);
	if (l < 0 || (size_t)l >= sizeof dossier) {
		return p;
	}
	(void)snprintf(chemin, sizeof chemin, "%s/stat", dossier);
	if (!lire_petit_fichier(chemin, t, sizeof t) || !charge_stat_cpu(t, &p.tops)) {
		return p;
	}
	(void)snprintf(chemin, sizeof chemin, "%s/status", dossier);
	if (lire_petit_fichier(chemin, t, sizeof t)) {
		(void)charge_status_kio(t, "VmRSS", &p.rss_kio);
		(void)charge_status_kio(t, "VmHWM", &p.hwm_kio);
	}
	(void)snprintf(chemin, sizeof chemin, "%s/fd", dossier);
	DIR *d = opendir(chemin);
	if (d != nullptr) {
		for (struct dirent *e = readdir(d); e != nullptr; e = readdir(d)) {
			if (e->d_name[0] != '.') {
				p.fd++;
			}
		}
		(void)closedir(d);
	}
	p.lu = true;
	return p;
}

// Part d'un cœur (%) entre deux relevés espacés de ns nanosecondes.
[[nodiscard]] static double part_cpu(const struct proc *a, const struct proc *b, uint64_t ns)
{
	if (!a->lu || !b->lu || ns == 0 || b->tops < a->tops) {
		return 0;
	}
	long tops = sysconf(_SC_CLK_TCK);
	if (tops <= 0) {
		return 0;
	}
	return 100.0 * (double)(b->tops - a->tops) / (double)tops / ((double)ns / 1e9);
}

// ---------------------------------------------------------------------------------------------
// Sources (bases et flux du caster VBS simulé)

// Une époque : MSM7 GPS, GLONASS, Galileo, BeiDou à chaque seconde ; 1005, 1033, 1230 toutes les
// 10 s (tailles de charge utile proches d'une base réelle à 30 satellites, environ 1,5 Kio/s).
static const struct {
	uint16_t type;
	uint16_t charge;
	bool lent;
} profil[] = {
	{1005, 20, true}, {1033, 40, true}, {1230, 20, true},
	{1077, 420, false}, {1087, 300, false}, {1097, 360, false}, {1127, 330, false},
};

static void envoyer_epoque(struct flux *f)
{
	uint8_t paquet[sizeof profil / sizeof profil[0] * CHARGE_TRAME_MAX];
	size_t n = 0;
	uint64_t heure = maintenant_ns();
	uint64_t trames = 0;
	for (size_t k = 0; k < sizeof profil / sizeof profil[0]; k++) {
		if (profil[k].lent && f->epoque % 10 != 0) {
			continue;
		}
		f->numero++;
		struct charge_marque m = {.source = f->id, .numero = f->numero, .heure_ns = heure};
		size_t l = charge_trame(paquet + n, profil[k].type, profil[k].charge, &m);
		n += l;
		trames++;
	}
	f->epoque++;
	struct evbuffer *sortie = bufferevent_get_output(f->bev);
	if (evbuffer_get_length(sortie) > SOURCE_RETARD_MAX && !f->bloquee) {
		f->bloquee = true;
		cpt.sources_bloquees++;
	}
	int r = 0;
	if (f->forme == 2) {
		r = evbuffer_add_printf(sortie, "%zx\r\n", n) < 0 ? -1 : 0;
		r |= evbuffer_add(sortie, paquet, n);
		r |= evbuffer_add(sortie, "\r\n", 2);
	} else {
		r = evbuffer_add(sortie, paquet, n);
	}
	if (r == 0) {
		cpt.trames_envoyees += trames;
		cpt.octets_envoyes += n;
	}
}

static void fermer_flux(struct flux *f)
{
	if (f->minuterie != nullptr) {
		event_free(f->minuterie);
		f->minuterie = nullptr;
	}
	if (f->bev != nullptr) {
		bufferevent_free(f->bev);
		f->bev = nullptr;
	}
}

static void minuterie_flux_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct flux *f = arg;
	if (envoi_fini || f->etat != FLUX) {
		return;
	}
	envoyer_epoque(f);
	f->prochaine_ns += 1000000000ULL;
	uint64_t t = maintenant_ns();
	uint64_t attente = f->prochaine_ns > t ? f->prochaine_ns - t : 0;
	struct timeval tv = duree_tv(attente);
	(void)event_add(f->minuterie, &tv);
}

// Démarre l'envoi à 1 Hz, première époque à `premier` (heure absolue).
static void demarrer_flux(struct flux *f, uint64_t premier)
{
	f->etat = FLUX;
	f->minuterie = evtimer_new(base, minuterie_flux_cb, f);
	if (f->minuterie == nullptr) {
		f->etat = ECHEC;
		return;
	}
	f->prochaine_ns = premier;
	uint64_t t = maintenant_ns();
	struct timeval tv = duree_tv(premier > t ? premier - t : 0);
	(void)event_add(f->minuterie, &tv);
}

// Cherche `motif` dans les n premiers octets de p ; rend sa position ou -1.
[[nodiscard]] static long chercher(const uint8_t *p, size_t n, const char *motif)
{
	size_t l = strlen(motif);
	for (size_t i = 0; i + l <= n; i++) {
		if (memcmp(p + i, motif, l) == 0) {
			return (long)i;
		}
	}
	return -1;
}

static void source_lire_cb(struct bufferevent *bev, void *arg)
{
	struct flux *f = arg;
	struct evbuffer *entree = bufferevent_get_input(bev);
	if (f->etat != ENTETES) {
		(void)evbuffer_drain(entree, evbuffer_get_length(entree));
		return;
	}
	size_t n = evbuffer_get_length(entree);
	const uint8_t *p = evbuffer_pullup(entree, (ssize_t)n);
	size_t fin;
	bool chunked, ligne_vide;
	enum charge_reponse rep = charge_fin_entete(p, n, &fin, &chunked, &ligne_vide);
	if (rep == CHARGE_REPONSE_REFUS || (rep == CHARGE_REPONSE_BESOIN && n > ENTETE_MAX)) {
		cpt.sources_refusees++;
		f->etat = ECHEC;
		fermer_flux(f);
		return;
	}
	if (rep == CHARGE_REPONSE_BESOIN) {
		return;
	}
	(void)evbuffer_drain(entree, n);   // la suite (ligne vide de NTRIP 1 comprise) est jetée en FLUX
	cpt.sources_acceptees++;
	// Époques réparties sur la seconde, d'une base à l'autre, à partir de t0 + 1 s.
	uint64_t phase = opt.sources > 0 ? 1000000000ULL * f->id / opt.sources : 0;
	uint64_t premier = t0_ns + 1000000000ULL + phase;
	uint64_t t = maintenant_ns();
	while (premier < t) {
		premier += 1000000000ULL;
	}
	demarrer_flux(f, premier);
}

static void source_evenement_cb(struct bufferevent *bev, short quoi, void *arg)
{
	struct flux *f = arg;
	if ((quoi & BEV_EVENT_CONNECTED) != 0) {
		char nom[16];
		nom_base(nom, sizeof nom, f->id);
		char mdp[32];
		(void)snprintf(mdp, sizeof mdp, "essai-charge-%05u", (unsigned)f->id);
		int r;
		if (f->forme == 0) {
			r = evbuffer_add_printf(bufferevent_get_output(bev),
						"SOURCE %s /%s\r\nSource-Agent: NTRIP charge-ntrip\r\n\r\n", mdp, nom);
		} else {
			char id[64];
			char b64[96];
			int l = snprintf(id, sizeof id, "ch%05u:%s", (unsigned)f->id, mdp);
			if (l < 0 || (size_t)l >= sizeof id) {
				return;
			}
			// Base64 de « utilisateur:mot de passe ».
			static const char alpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			size_t o = 0;
			for (size_t i = 0; i < (size_t)l; i += 3) {
				uint32_t v = (uint32_t)(unsigned char)id[i] << 16;
				if (i + 1 < (size_t)l) {
					v |= (uint32_t)(unsigned char)id[i + 1] << 8;
				}
				if (i + 2 < (size_t)l) {
					v |= (unsigned char)id[i + 2];
				}
				b64[o++] = alpha[v >> 18 & 63];
				b64[o++] = alpha[v >> 12 & 63];
				b64[o] = '=';
				b64[o + 1] = '=';
				if (i + 1 < (size_t)l) {
					b64[o] = alpha[v >> 6 & 63];
				}
				if (i + 2 < (size_t)l) {
					b64[o + 1] = alpha[v & 63];
				}
				o += 2;
			}
			b64[o] = '\0';
			r = evbuffer_add_printf(bufferevent_get_output(bev),
						"POST /%s HTTP/1.1\r\nHost: %s\r\nNtrip-Version: Ntrip/2.0\r\n"
						"Authorization: Basic %s\r\nUser-Agent: NTRIP charge-ntrip\r\n%s\r\n",
						nom, opt.hote, b64, f->forme == 2 ? "Transfer-Encoding: chunked\r\n" : "");
		}
		f->etat = r < 0 ? ECHEC : ENTETES;
		return;
	}
	if ((quoi & (BEV_EVENT_EOF | BEV_EVENT_ERROR)) != 0) {
		if (f->etat == FLUX && !envoi_fini) {
			cpt.sources_coupees++;
		} else if (f->etat == CONNEXION || f->etat == ENTETES) {
			cpt.sources_refusees++;
		}
		f->etat = ECHEC;
		fermer_flux(f);
	}
}

[[nodiscard]] static bool connecter(struct bufferevent **bev, void (*lire)(struct bufferevent *, void *),
				    void (*evenement)(struct bufferevent *, short, void *), void *arg)
{
	*bev = bufferevent_socket_new(base, -1, BEV_OPT_CLOSE_ON_FREE);
	if (*bev == nullptr) {
		return false;
	}
	bufferevent_setcb(*bev, lire, nullptr, evenement, arg);
	if (bufferevent_enable(*bev, EV_READ | EV_WRITE) != 0 ||
	    bufferevent_socket_connect(*bev, (struct sockaddr *)&cible, (int)cible_longueur) != 0) {
		bufferevent_free(*bev);
		*bev = nullptr;
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Caster VBS simulé : répond 200 à « GET /lat/lon/alt… », puis envoie un flux marqué à 1 Hz.

static void rendre_vbs(struct flux *f)
{
	fermer_flux(f);
	if (!f->libre) {
		f->libre = true;
		libres[n_libres++] = (uint32_t)(f - vbs);
	}
}

// Flux VBS d'identifiant id, s'il est encore à sa place (nullptr sinon).
[[nodiscard]] static struct flux *flux_vbs(uint32_t id)
{
	uint32_t k = id & (VBS_PLACES_MAX - 1);
	return id >= CHARGE_VBS_ID && k < n_vbs && vbs[k].id == id ? &vbs[k] : nullptr;
}

static void vbs_lire_cb(struct bufferevent *bev, void *arg)
{
	struct flux *f = arg;
	struct evbuffer *entree = bufferevent_get_input(bev);
	size_t n = evbuffer_get_length(entree);
	if (f->etat != ENTETES) {
		(void)evbuffer_drain(entree, n);   // GGA relayées par le caster
		return;
	}
	const uint8_t *p = evbuffer_pullup(entree, (ssize_t)n);
	long fin = chercher(p, n, "\r\n\r\n");
	if (fin < 0) {
		if (n > ENTETE_MAX) {
			cpt.vbs_refus++;
			f->etat = ECHEC;
			rendre_vbs(f);
		}
		return;
	}
	bool get = n >= 5 && memcmp(p, "GET /", 5) == 0;
	f->position_lue = charge_chemin_vbs(p, n, &f->lat, &f->lon);
	(void)evbuffer_drain(entree, n);
	if (!get) {
		cpt.vbs_refus++;
		(void)evbuffer_add_printf(bufferevent_get_output(bev), "HTTP/1.1 400 Bad Request\r\n\r\n");
		f->etat = FINI;
		return;
	}
	(void)evbuffer_add_printf(bufferevent_get_output(bev),
				  "HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n"
				  "Connection: close\r\n\r\n");
	cpt.vbs_connexions++;
	demarrer_flux(f, maintenant_ns() + 100000000ULL);
}

static void vbs_evenement_cb(struct bufferevent *bev, short quoi, void *arg)
{
	(void)bev;
	struct flux *f = arg;
	if ((quoi & (BEV_EVENT_EOF | BEV_EVENT_ERROR)) != 0) {
		f->etat = FINI;
		rendre_vbs(f);
	}
}

static void vbs_accepter_cb(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int longueur, void *arg)
{
	(void)l;
	(void)sa;
	(void)longueur;
	(void)arg;
	uint32_t k;
	if (n_libres > 0) {
		k = libres[--n_libres];
	} else if (n_vbs < cap_vbs) {
		k = n_vbs++;
	} else {
		(void)close(fd);
		cpt.vbs_refus++;
		return;
	}
	struct flux *f = &vbs[k];
	uint32_t generation = f->id == 0 ? 0 : f->generation + 1;
	*f = (struct flux){.generation = generation, .forme = -1, .etat = ENTETES};
	f->id = CHARGE_VBS_ID | (generation & 0x3FFU) << 20 | k;
	f->bev = bufferevent_socket_new(base, fd, BEV_OPT_CLOSE_ON_FREE);
	if (f->bev == nullptr) {
		(void)close(fd);
		f->etat = ECHEC;
		f->libre = true;
		libres[n_libres++] = k;
		return;
	}
	bufferevent_setcb(f->bev, vbs_lire_cb, nullptr, vbs_evenement_cb, f);
	(void)bufferevent_enable(f->bev, EV_READ | EV_WRITE);
}

// Dernier numéro envoyé par la source id (0 si inconnue).
[[nodiscard]] static uint32_t dernier_envoye(uint32_t id)
{
	if (id >= CHARGE_VBS_ID) {
		const struct flux *f = flux_vbs(id);
		return f != nullptr ? f->numero : 0;   // place réemployée : pertes de fin non comptées
	}
	return id < opt.sources ? sources[id].numero : 0;
}

// ---------------------------------------------------------------------------------------------
// Rovers

static void fermer_rover(struct rover *r, enum etat e)
{
	r->etat = e;
	if (r->donnees != nullptr) {
		evbuffer_free(r->donnees);
		r->donnees = nullptr;
	}
	if (r->bev != nullptr) {
		bufferevent_free(r->bev);
		r->bev = nullptr;
	}
}

static void envoyer_gga(struct rover *r)
{
	char g[128];
	size_t l = charge_gga(g, sizeof g, r->lat, r->lon, 100.0);
	if (l == 0 || evbuffer_add_printf(bufferevent_get_output(r->bev), "%s\r\n", g) < 0) {
		return;
	}
	cpt.gga_envoyees++;
	r->gga_ns = maintenant_ns() + secondes_ns(opt.periode_gga);
}

static void trame_recue(struct rover *r, const struct charge_marque *m, uint64_t t)
{
	if (m->heure_ns < r->entete_ns) {
		cpt.anciennes++;   // envoyée avant l'en-tête : 1005 gardée par le caster (NEAR), ou trame en route
		return;
	}
	uint64_t us = (t - m->heure_ns) / 1000;
	charge_histo_ajouter(latence, us);
	charge_histo_ajouter(latence_seconde, us);
	bool attendue = m->source == r->base;
	if (r->genre == VBS) {
		// Le flux VBS dont la requête portait la position de ce rover (positions toutes
		// différentes : preparer_rover).
		const struct flux *f = flux_vbs(m->source);
		attendue = f != nullptr && f->position_lue && fabs(f->lat - r->lat) < 2e-5 && fabs(f->lon - r->lon) < 2e-5;
	}
	charge_suivre(&r->suivi, m, attendue, &bilan);
}

static void rover_flux(struct rover *r, struct evbuffer *entree)
{
	size_t n = evbuffer_get_length(entree);
	if (n == 0) {
		return;
	}
	const uint8_t *p = evbuffer_pullup(entree, (ssize_t)n);
	uint64_t t = maintenant_ns();
	size_t o = 0;
	while (o < n) {
		size_t lu;
		bool juste;
		enum charge_decoupe d = charge_decouper(p + o, n - o, &lu, &juste);
		if (d == CHARGE_BESOIN) {
			break;
		}
		if (d == CHARGE_HORS) {
			cpt.octets_hors_trame += lu;
		} else if (!juste) {
			cpt.crc_faux++;
		} else {
			uint16_t type;
			struct charge_marque m;
			cpt.trames_recues++;
			if (charge_lire_marque(p + o, lu, &type, &m)) {
				trame_recue(r, &m, t);
			} else {
				cpt.non_marquees++;
			}
		}
		o += lu;
	}
	cpt.octets_recus += o;
	(void)evbuffer_drain(entree, o);
}

// Octets reçus après les en-têtes : ligne vide en retard de NTRIP 1, décodage chunked de NTRIP 2,
// puis découpage du flux.
static void rover_recevoir(struct rover *r, struct evbuffer *entree)
{
	if (r->ligne_vide_possible) {
		size_t n = evbuffer_get_length(entree);
		const uint8_t *p = evbuffer_pullup(entree, n < 2 ? (ssize_t)n : 2);
		if (n == 0 || (n == 1 && p[0] == '\r')) {
			return;
		}
		r->ligne_vide_possible = false;
		if (p[0] == '\r' && p[1] == '\n') {
			(void)evbuffer_drain(entree, 2);
		}
	}
	if (!r->chunked) {
		rover_flux(r, entree);
		return;
	}
	uint8_t lu[8192];
	uint8_t decode[8192];
	for (;;) {
		int k = evbuffer_remove(entree, lu, sizeof lu);
		if (k <= 0) {
			break;
		}
		size_t nd = 0;
		int e = charge_dechunk(&r->chunk, lu, (size_t)k, decode, &nd);
		if (nd > 0 && evbuffer_add(r->donnees, decode, nd) != 0) {
			e = -1;
		}
		if (e != 0) {
			rover_flux(r, r->donnees);
			if (e < 0) {
				cpt.chunked_erreurs++;
			} else {
				cpt.rovers_coupes++;   // fin du flux chunked : le caster a fini ce rover
			}
			fermer_rover(r, ECHEC);
			return;
		}
	}
	rover_flux(r, r->donnees);
}

static void rover_lire_cb(struct bufferevent *bev, void *arg)
{
	struct rover *r = arg;
	struct evbuffer *entree = bufferevent_get_input(bev);
	if (r->etat == FLUX) {
		rover_recevoir(r, entree);
		return;
	}
	if (r->etat != ENTETES) {
		(void)evbuffer_drain(entree, evbuffer_get_length(entree));
		return;
	}
	size_t n = evbuffer_get_length(entree);
	const uint8_t *p = evbuffer_pullup(entree, (ssize_t)n);
	size_t fin;
	bool chunked, ligne_vide;
	enum charge_reponse rep = charge_fin_entete(p, n, &fin, &chunked, &ligne_vide);
	if (rep == CHARGE_REPONSE_REFUS || (rep == CHARGE_REPONSE_BESOIN && n > ENTETE_MAX)) {
		cpt.rovers_refuses++;
		fermer_rover(r, ECHEC);
		return;
	}
	if (rep == CHARGE_REPONSE_BESOIN) {
		return;
	}
	(void)evbuffer_drain(entree, fin);
	if (chunked) {
		r->donnees = evbuffer_new();
		if (r->donnees == nullptr) {
			cpt.rovers_refuses++;
			fermer_rover(r, ECHEC);
			return;
		}
		cpt.chunked_rovers++;
	}
	r->chunked = chunked;
	r->ligne_vide_possible = ligne_vide;
	r->entete_ns = maintenant_ns();
	charge_histo_ajouter(connexion, (r->entete_ns - r->debut_ns) / 1000);
	cpt.rovers_acceptes++;
	r->etat = FLUX;
	if (r->genre != NOMME && !r->entete_gga) {
		envoyer_gga(r);
	} else if (r->genre != NOMME) {
		r->gga_ns = r->entete_ns + secondes_ns(opt.periode_gga);
	}
	rover_recevoir(r, entree);
}

static void rover_evenement_cb(struct bufferevent *bev, short quoi, void *arg)
{
	struct rover *r = arg;
	if ((quoi & BEV_EVENT_CONNECTED) != 0) {
		char nom[16];
		if (r->genre == NEAR) {
			(void)snprintf(nom, sizeof nom, "NEAR");
		} else if (r->genre == VBS) {
			(void)snprintf(nom, sizeof nom, "VBS");
		} else {
			nom_base(nom, sizeof nom, r->base);
		}
		struct evbuffer *s = bufferevent_get_output(bev);
		int e;
		if (r->v1) {
			e = evbuffer_add_printf(s, "GET /%s HTTP/1.0\r\nUser-Agent: NTRIP charge-ntrip\r\n\r\n", nom);
		} else {
			char g[128] = "";
			if (r->entete_gga && charge_gga(g, sizeof g, r->lat, r->lon, 100.0) == 0) {
				g[0] = '\0';
			}
			e = evbuffer_add_printf(s,
						"GET /%s HTTP/1.1\r\nHost: %s\r\nNtrip-Version: Ntrip/2.0\r\n"
						"User-Agent: NTRIP charge-ntrip\r\n%s%s%sConnection: close\r\n\r\n",
						nom, opt.hote, g[0] != '\0' ? "Ntrip-GGA: " : "", g, g[0] != '\0' ? "\r\n" : "");
		}
		r->etat = e < 0 ? ECHEC : ENTETES;
		return;
	}
	if ((quoi & (BEV_EVENT_EOF | BEV_EVENT_ERROR)) != 0) {
		if (r->etat == CONNEXION) {
			cpt.rovers_echec_connexion++;
		} else if (r->etat == ENTETES) {
			cpt.rovers_refuses++;
		} else if (r->etat == FLUX) {
			cpt.rovers_coupes++;
		}
		fermer_rover(r, ECHEC);
	}
}

static void lancer_rover(struct rover *r)
{
	r->debut_ns = maintenant_ns();
	r->etat = CONNEXION;
	if (!connecter(&r->bev, rover_lire_cb, rover_evenement_cb, r)) {
		cpt.rovers_echec_connexion++;
		r->etat = ECHEC;
	}
}

// Rover j : genre, version et position tirés de j (suites à faible écart : les parts demandées
// sont tenues à 1/M près, réparties sur toute la montée).
static void preparer_rover(struct rover *r, uint32_t j)
{
	double x = fmod(((double)j + 0.5) * 0.6180339887498949, 1.0);
	double y = fmod(((double)j + 0.5) * 0.4142135623730950, 1.0);
	r->rang = j;
	r->base = opt.sources > 0 ? j % opt.sources : 0;
	r->genre = x < opt.part_near ? NEAR : x < opt.part_near + opt.part_vbs ? VBS : NOMME;
	r->v1 = y < opt.part_v1;
	r->entete_gga = !r->v1 && r->genre != NOMME && j % 2 == 0;
	charge_position_base(r->base, opt.sources, &r->lat, &r->lon);
	// NEAR : 1,1 km au nord de sa base (servie directement, en deçà de vbs_min_km = 5) ;
	// VBS : 11,1 km au nord (dans la fenêtre 5-60 km ; voisine du nord à 15 km au moins).
	r->lat += r->genre == VBS ? 0.1 : 0.01;
	// Position propre à chaque rover (0,0002° de longitude, 13 m environ, par rover de la même
	// base) : le flux VBS reçu se rattache à son rover par la position de sa requête.
	uint32_t rang_meme_base = opt.sources > 0 ? j / opt.sources : 0;   // division entière voulue
	r->lon += 0.0002 * (double)rang_meme_base;
}

// ---------------------------------------------------------------------------------------------
// Minuteries : montée, GGA, relevés par seconde, fin

static void ecrire_csv(uint64_t t)
{
	struct proc c = opt.pid > 0 ? lire_proc(opt.pid) : (struct proc){0};
	struct proc o = lire_proc(0);
	double cpu_c = part_cpu(&derniere_caster, &c, t - derniere_ns);
	double cpu_o = part_cpu(&derniere_outil, &o, t - derniere_ns);
	if (cpu_c > caster_cpu_max && t > debut_palier_ns) {
		caster_cpu_max = cpu_c;
	}
	if (c.fd > caster_fd_max) {
		caster_fd_max = c.fd;
	}
	if (c.rss_kio > caster_rss_max) {
		caster_rss_max = c.rss_kio;
	}
	uint64_t connectes = 0, en_cours = 0, sources_flux = 0;
	for (uint32_t j = 0; j < rovers_lances; j++) {
		connectes += rovers[j].etat == FLUX;
		en_cours += rovers[j].etat == CONNEXION || rovers[j].etat == ENTETES;
	}
	for (uint32_t i = 0; i < opt.sources; i++) {
		sources_flux += sources[i].etat == FLUX;
	}
	double ecart_s = (double)(t - derniere_ns) / 1e9;
	double debit = ecart_s > 0 ? (double)(cpt.octets_recus - derniers_octets_recus) * 8.0 / 1000.0 / ecart_s : 0;
	if (csv != nullptr) {
		(void)fprintf(csv, "%.1f,%llu,%llu,%llu,%llu,%llu,%llu,%.0f,%.3f,%.3f,%.3f,%llu,%.1f,%llu,%llu,%.1f\n",
			      (double)(t - t0_ns) / 1e9, (unsigned long long)sources_flux, (unsigned long long)connectes,
			      (unsigned long long)en_cours, (unsigned long long)cpt.trames_envoyees,
			      (unsigned long long)cpt.trames_recues, (unsigned long long)cpt.octets_recus, debit,
			      (double)charge_histo_quantile(latence_seconde, 0.5) / 1000.0,
			      (double)charge_histo_quantile(latence_seconde, 0.99) / 1000.0,
			      (double)latence_seconde->max / 1000.0, (unsigned long long)bilan.trous + (unsigned long long)bilan.retards + (unsigned long long)bilan.doubles,
			      cpu_c, (unsigned long long)c.rss_kio, (unsigned long long)c.fd, cpu_o);
		(void)fflush(csv);
	}
	memset(latence_seconde, 0, sizeof *latence_seconde);
	derniere_caster = c;
	derniere_outil = o;
	derniere_ns = t;
	derniers_octets_recus = cpt.octets_recus;
}

static void seconde_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	(void)arg;
	ecrire_csv(maintenant_ns());
}

static void top_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	(void)arg;
	uint64_t t = maintenant_ns();
	uint64_t debut = t0_ns + secondes_ns(opt.attente);
	if (t >= debut && rovers_lances == 0 && opt.pid > 0) {
		caster_avant = lire_proc(opt.pid);
	}
	if (t >= debut) {
		double ecoule = (double)(t - debut) / 1e9;
		uint64_t voulus = opt.montee <= 0 ? opt.rovers : (uint64_t)((double)opt.rovers * ecoule / opt.montee);
		if (voulus > opt.rovers) {
			voulus = opt.rovers;
		}
		while (rovers_lances < voulus && !envoi_fini) {
			lancer_rover(&rovers[rovers_lances]);
			rovers_lances++;
		}
	}
	if (t >= debut_palier_ns && !palier_lu) {
		palier_lu = true;
		caster_palier = opt.pid > 0 ? lire_proc(opt.pid) : (struct proc){0};
		outil_palier = lire_proc(0);
	}
	for (uint32_t j = 0; j < rovers_lances; j++) {
		struct rover *r = &rovers[j];
		if (r->etat == FLUX && r->genre != NOMME && t >= r->gga_ns) {
			envoyer_gga(r);
		}
	}
	if (t >= fin_envoi_ns && !envoi_fini) {
		envoi_fini = true;
		caster_fin = opt.pid > 0 ? lire_proc(opt.pid) : (struct proc){0};
		outil_fin = lire_proc(0);
		struct timeval tv = duree_tv(secondes_ns(opt.vidange));
		(void)event_add(arret, &tv);
	}
}

static void arret_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	(void)arg;
	uint64_t t = maintenant_ns();
	if (t > derniere_ns + 500000000ULL) {
		ecrire_csv(t);
	}
	(void)event_base_loopexit(base, nullptr);
}

static void signal_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	(void)arg;
	if (!envoi_fini) {
		fin_envoi_ns = maintenant_ns();
	} else {
		(void)event_base_loopexit(base, nullptr);
	}
}

// ---------------------------------------------------------------------------------------------
// Résumé

[[nodiscard]] static int resumer(void)
{
	// Pertes de fin : trames envoyées par la source d'un rover après la dernière qu'il a reçue.
	for (uint32_t j = 0; j < rovers_lances; j++) {
		struct rover *r = &rovers[j];
		if (r->etat != FLUX) {
			continue;
		}
		if (!r->suivi.a_source) {
			// Aucune trame : erreur, sauf rover arrivé dans les 2 dernières secondes d'envoi.
			if (r->entete_ns + 2000000000ULL < fin_envoi_ns) {
				cpt.rovers_sans_donnees++;
			}
			continue;
		}
		cpt.pertes_fin += charge_pertes_fin(&r->suivi, dernier_envoye(r->suivi.source));
	}
	uint64_t pertes = bilan.trous + cpt.pertes_fin;
	uint64_t erreurs = cpt.sources_refusees + cpt.sources_coupees + cpt.rovers_refuses + cpt.rovers_coupes +
			   cpt.rovers_echec_connexion + cpt.rovers_sans_donnees + bilan.autre_base + cpt.crc_faux +
			   cpt.non_marquees + bilan.retards + bilan.doubles + cpt.vbs_refus + cpt.sources_bloquees +
			   cpt.octets_hors_trame + cpt.chunked_erreurs;
	uint64_t palier_ns = fin_envoi_ns > debut_palier_ns ? fin_envoi_ns - debut_palier_ns : 0;
	double cpu_caster = part_cpu(&caster_palier, &caster_fin, palier_ns);
	double cpu_outil = part_cpu(&outil_palier, &outil_fin, palier_ns);
	double kio_rover = cpt.rovers_acceptes > 0 && caster_fin.rss_kio > caster_avant.rss_kio
				   ? (double)(caster_fin.rss_kio - caster_avant.rss_kio) / (double)cpt.rovers_acceptes
				   : 0;
	double duree_s = (double)(fin_envoi_ns - t0_ns) / 1e9;
	(void)printf("== charge-ntrip : résumé\n");
	(void)printf("cible                 = %s:%u\n", opt.hote, (unsigned)opt.port);
	(void)printf("sources               = %u demandées, %llu acceptées, %llu refusées, %llu coupées, %llu bloquées\n",
	       (unsigned)opt.sources, (unsigned long long)cpt.sources_acceptees, (unsigned long long)cpt.sources_refusees,
	       (unsigned long long)cpt.sources_coupees, (unsigned long long)cpt.sources_bloquees);
	(void)printf("rovers                = %u demandés, %u lancés, %llu acceptés, %llu refusés, %llu coupés, "
	       "%llu connexions échouées, %llu sans données\n",
	       (unsigned)opt.rovers, (unsigned)rovers_lances, (unsigned long long)cpt.rovers_acceptes,
	       (unsigned long long)cpt.rovers_refuses, (unsigned long long)cpt.rovers_coupes,
	       (unsigned long long)cpt.rovers_echec_connexion, (unsigned long long)cpt.rovers_sans_donnees);
	(void)printf("vbs                   = %llu connexions du caster servies, %llu refusées\n",
	       (unsigned long long)cpt.vbs_connexions, (unsigned long long)cpt.vbs_refus);
	(void)printf("gga_envoyees          = %llu\n", (unsigned long long)cpt.gga_envoyees);
	(void)printf("trames_envoyees       = %llu (%llu octets)\n", (unsigned long long)cpt.trames_envoyees,
	       (unsigned long long)cpt.octets_envoyes);
	(void)printf("trames_recues         = %llu (%llu octets, %.2f Mbit/s en moyenne)\n",
	       (unsigned long long)cpt.trames_recues, (unsigned long long)cpt.octets_recus,
	       duree_s > 0 ? (double)cpt.octets_recus * 8 / 1e6 / duree_s : 0.0);
	(void)printf("pertes                = %llu (trous %llu, fin %llu)\n", (unsigned long long)pertes,
	       (unsigned long long)bilan.trous, (unsigned long long)cpt.pertes_fin);
	(void)printf("anomalies             = retards %llu, doubles %llu, autre base %llu, bascules %llu, crc faux %llu, "
	       "non marquées %llu, octets hors trame %llu, erreurs chunked %llu (%llu rovers chunked), "
	       "d'avant l'en-tête %llu\n",
	       (unsigned long long)bilan.retards, (unsigned long long)bilan.doubles, (unsigned long long)bilan.autre_base, (unsigned long long)bilan.bascules,
	       (unsigned long long)cpt.crc_faux, (unsigned long long)cpt.non_marquees,
	       (unsigned long long)cpt.octets_hors_trame, (unsigned long long)cpt.chunked_erreurs,
	       (unsigned long long)cpt.chunked_rovers, (unsigned long long)cpt.anciennes);
	(void)printf("latence_ms            = p50 %.3f, p90 %.3f, p99 %.3f, p99.9 %.3f, max %.3f (%llu trames)\n",
	       (double)charge_histo_quantile(latence, 0.5) / 1000.0, (double)charge_histo_quantile(latence, 0.9) / 1000.0,
	       (double)charge_histo_quantile(latence, 0.99) / 1000.0,
	       (double)charge_histo_quantile(latence, 0.999) / 1000.0, (double)latence->max / 1000.0,
	       (unsigned long long)latence->n);
	(void)printf("connexion_ms          = p50 %.3f, p99 %.3f, max %.3f (%llu rovers)\n",
	       (double)charge_histo_quantile(connexion, 0.5) / 1000.0,
	       (double)charge_histo_quantile(connexion, 0.99) / 1000.0, (double)connexion->max / 1000.0,
	       (unsigned long long)connexion->n);
	if (opt.pid > 0) {
		(void)printf("caster_cpu_pct        = %.1f en moyenne au palier, %.1f au plus sur une seconde\n", cpu_caster,
		       caster_cpu_max);
		(void)printf("caster_memoire_kio    = %llu avant les rovers, %llu à la fin, pic %llu ; %.2f Kio par rover\n",
		       (unsigned long long)caster_avant.rss_kio, (unsigned long long)caster_fin.rss_kio,
		       (unsigned long long)(caster_fin.hwm_kio > caster_rss_max ? caster_fin.hwm_kio : caster_rss_max),
		       kio_rover);
		(void)printf("caster_descripteurs   = %llu au plus\n", (unsigned long long)caster_fd_max);
	}
	(void)printf("outil_cpu_pct         = %.1f en moyenne au palier\n", cpu_outil);
	(void)printf("erreurs               = %llu\n", (unsigned long long)erreurs);
	bool ok = true;
	if (pertes > opt.max_pertes) {
		(void)printf("ÉCHEC : %llu trames perdues (au plus %llu)\n", (unsigned long long)pertes,
		       (unsigned long long)opt.max_pertes);
		ok = false;
	}
	if (erreurs > opt.max_erreurs) {
		(void)printf("ÉCHEC : %llu erreurs (au plus %llu)\n", (unsigned long long)erreurs, (unsigned long long)opt.max_erreurs);
		ok = false;
	}
	if (cpt.rovers_acceptes < opt.rovers || cpt.sources_acceptees < opt.sources) {
		(void)printf("ÉCHEC : %llu rovers et %llu sources acceptés sur %u et %u\n", (unsigned long long)cpt.rovers_acceptes,
		       (unsigned long long)cpt.sources_acceptees, (unsigned)opt.rovers, (unsigned)opt.sources);
		ok = false;
	}
	if (latence->n == 0 && opt.rovers > 0) {
		(void)printf("ÉCHEC : aucune trame reçue\n");
		ok = false;
	}
	double p99 = (double)charge_histo_quantile(latence, 0.99) / 1000.0;
	if (opt.max_p99_ms > 0 && p99 > opt.max_p99_ms) {
		(void)printf("ÉCHEC : latence p99 %.3f ms (au plus %.3f)\n", p99, opt.max_p99_ms);
		ok = false;
	}
	double c99 = (double)charge_histo_quantile(connexion, 0.99) / 1000.0;
	if (opt.max_connexion_p99_ms > 0 && c99 > opt.max_connexion_p99_ms) {
		(void)printf("ÉCHEC : connexion p99 %.3f ms (au plus %.3f)\n", c99, opt.max_connexion_p99_ms);
		ok = false;
	}
	(void)printf("resultat              = %s\n", ok ? "RÉUSSI" : "ÉCHEC");
	return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------
// Fichiers de configuration du caster (famille rtkc : ce caster ou l'actuel)

[[nodiscard]] static FILE *ouvrir(const char *dossier, const char *nom)
{
	char chemin[4096];
	int l = snprintf(chemin, sizeof chemin, "%s/%s", dossier, nom);
	if (l < 0 || (size_t)l >= sizeof chemin) {
		return nullptr;
	}
	return fopen(chemin, "w");
}

[[nodiscard]] static int ecrire_config(void)
{
	FILE *y = ouvrir(opt.dossier, "caster.yaml");
	FILE *st = ouvrir(opt.dossier, "sourcetable.dat");
	FILE *au = ouvrir(opt.dossier, "source.auth");
	FILE *h = ouvrir(opt.dossier, "host.auth");
	FILE *b = ouvrir(opt.dossier, "blocklist");
	bool ok = y != nullptr && st != nullptr && au != nullptr && h != nullptr && b != nullptr;
	if (ok) {
		(void)fprintf(y,
			      "# Écrit par charge-ntrip --ecrire-config (docs/banc-charge.md). Clés communes\n"
			      "# à ce caster et à l'actuel.\n"
			      "listen:\n  - port: %u\n    ip: %s\n    queue_size: 4000\n"
			      "source_auth_file: source.auth\nsourcetable_file: sourcetable.dat\n"
			      "host_auth_file: host.auth\nblocklist_file: blocklist\naccess_log: access.log\n"
			      "log: caster.log\nlog_level: INFO\nidle_max_delay: 60\nsource_read_timeout: 60\n",
			      (unsigned)opt.port, opt.ecoute);
		if (opt.vbs_port != 0) {
			(void)fprintf(y,
				      "vbs:\n  - host: %s\n    port: %u\n    vbs_min_km: 5\n    vbs_max_km: 60\n"
				      "    vbs_mountpoint: VBS\n",
				      opt.vbs_hote, (unsigned)opt.vbs_port);
		}
		for (uint32_t i = 0; i < opt.sources; i++) {
			char nom[16];
			double lat, lon;
			nom_base(nom, sizeof nom, i);
			charge_position_base(i, opt.sources, &lat, &lon);
			(void)fprintf(st,
				      "STR;%s;Charge;RTCM 3.3;1005(10),1033(10),1077(1),1087(1),1097(1),1127(1),1230(10);2;"
				      "GPS+GLO+GAL+BDS;CHARGE;FRA;%.4f;%.4f;0;0;charge-ntrip;none;B;N;12000;\n",
				      nom, lat, lon);
			(void)fprintf(au, "%s:ch%05u:essai-charge-%05u\n", nom, (unsigned)i, (unsigned)i);
		}
		(void)fprintf(st, "STR;NEAR;Base la plus proche;RTCM 3.3;1005(10),1077(1);2;GPS;CHARGE;FRA;46.00;2.00;1;0;"
				  "charge-ntrip;none;B;N;12000;\n");
	}
	FILE *tous[] = {y, st, au, h, b};
	for (size_t k = 0; k < sizeof tous / sizeof tous[0]; k++) {
		if (tous[k] != nullptr && fclose(tous[k]) != 0) {
			ok = false;
		}
	}
	if (!ok) {
		(void)fprintf(stderr, "charge-ntrip : écriture impossible dans %s\n", opt.dossier);
		return 1;
	}
	return 0;
}

// ---------------------------------------------------------------------------------------------
// Options

[[nodiscard]] static bool lire_entier(const char *t, unsigned long long max, unsigned long long *v)
{
	if (t == nullptr || *t < '0' || *t > '9') {
		return false;
	}
	char *fin = nullptr;
	errno = 0;
	unsigned long long x = strtoull(t, &fin, 10);
	if (errno != 0 || *fin != '\0' || x > max) {
		return false;
	}
	*v = x;
	return true;
}

[[nodiscard]] static bool lire_reel(const char *t, double min, double max, double *v)
{
	if (t == nullptr) {
		return false;
	}
	char *fin = nullptr;
	errno = 0;
	double x = strtod(t, &fin);
	if (errno != 0 || fin == t || *fin != '\0' || !(x >= min && x <= max)) {
		return false;
	}
	*v = x;
	return true;
}

static void usage(void)
{
	(void)fprintf(stderr,
		"usage : charge-ntrip --ecrire-config DOSSIER --port P [--sources N] [--ecoute IP] [--vbs-port V]\n"
		"                     [--vbs-hote IP]\n"
		"        charge-ntrip --port P [--hote IP] [--hors-boucle] [--sources N] [--rovers M]\n"
		"                     [--attente S] [--montee S] [--duree S] [--vidange S] [--part-v1 F]\n"
		"                     [--part-near F] [--part-vbs F] [--vbs-port V] [--periode-gga S]\n"
		"                     [--pid PID] [--csv FICHIER] [--max-p99-ms X] [--max-connexion-p99-ms X]\n"
		"                     [--max-pertes N] [--max-erreurs N]\n"
		"Voir docs/banc-charge.md.\n");
}

[[nodiscard]] static bool lire_options(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		const char *o = argv[i];
		if (strcmp(o, "--hors-boucle") == 0) {
			opt.hors_boucle = true;
			continue;
		}
		if (i + 1 >= argc) {
			return false;
		}
		const char *v = argv[++i];
		unsigned long long e = 0;
		bool ok = true;
		if (strcmp(o, "--hote") == 0) {
			opt.hote = v;
		} else if (strcmp(o, "--ecoute") == 0) {
			opt.ecoute = v;
		} else if (strcmp(o, "--vbs-hote") == 0) {
			opt.vbs_hote = v;
		} else if (strcmp(o, "--ecrire-config") == 0) {
			opt.dossier = v;
		} else if (strcmp(o, "--csv") == 0) {
			opt.csv = v;
		} else if (strcmp(o, "--port") == 0) {
			ok = lire_entier(v, 65535, &e) && e > 0;
			opt.port = (uint16_t)e;
		} else if (strcmp(o, "--vbs-port") == 0) {
			ok = lire_entier(v, 65535, &e) && e > 0;
			opt.vbs_port = (uint16_t)e;
		} else if (strcmp(o, "--sources") == 0) {
			ok = lire_entier(v, SOURCES_MAX, &e) && e > 0;
			opt.sources = (uint32_t)e;
		} else if (strcmp(o, "--rovers") == 0) {
			ok = lire_entier(v, ROVERS_MAX, &e);
			opt.rovers = (uint32_t)e;
		} else if (strcmp(o, "--pid") == 0) {
			ok = lire_entier(v, 1U << 30, &e) && e > 0;
			opt.pid = (long)e;
		} else if (strcmp(o, "--max-pertes") == 0) {
			ok = lire_entier(v, UINT64_MAX, &e);
			opt.max_pertes = e;
		} else if (strcmp(o, "--max-erreurs") == 0) {
			ok = lire_entier(v, UINT64_MAX, &e);
			opt.max_erreurs = e;
		} else if (strcmp(o, "--attente") == 0) {
			ok = lire_reel(v, 0, 3600, &opt.attente);
		} else if (strcmp(o, "--montee") == 0) {
			ok = lire_reel(v, 0, 86400, &opt.montee);
		} else if (strcmp(o, "--duree") == 0) {
			ok = lire_reel(v, 1, 864000, &opt.duree);
		} else if (strcmp(o, "--vidange") == 0) {
			ok = lire_reel(v, 0, 600, &opt.vidange);
		} else if (strcmp(o, "--part-v1") == 0) {
			ok = lire_reel(v, 0, 1, &opt.part_v1);
		} else if (strcmp(o, "--part-near") == 0) {
			ok = lire_reel(v, 0, 1, &opt.part_near);
		} else if (strcmp(o, "--part-vbs") == 0) {
			ok = lire_reel(v, 0, 1, &opt.part_vbs);
		} else if (strcmp(o, "--periode-gga") == 0) {
			ok = lire_reel(v, 0.1, 3600, &opt.periode_gga);
		} else if (strcmp(o, "--max-p99-ms") == 0) {
			ok = lire_reel(v, 0, 1e9, &opt.max_p99_ms);
		} else if (strcmp(o, "--max-connexion-p99-ms") == 0) {
			ok = lire_reel(v, 0, 1e9, &opt.max_connexion_p99_ms);
		} else {
			ok = false;
		}
		if (!ok) {
			(void)fprintf(stderr, "charge-ntrip : valeur refusée pour %s : %s\n", o, v);
			return false;
		}
	}
	if (opt.port == 0) {
		(void)fprintf(stderr, "charge-ntrip : --port est obligatoire\n");
		return false;
	}
	if (opt.part_near + opt.part_vbs > 1) {
		(void)fprintf(stderr, "charge-ntrip : --part-near + --part-vbs dépasse 1\n");
		return false;
	}
	if (opt.part_vbs > 0 && opt.vbs_port == 0) {
		(void)fprintf(stderr, "charge-ntrip : --part-vbs demande --vbs-port (caster VBS simulé)\n");
		return false;
	}
	return true;
}

[[nodiscard]] static bool preparer_cible(void)
{
	memset(&cible, 0, sizeof cible);
	struct sockaddr_in *a4 = (struct sockaddr_in *)&cible;
	struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&cible;
	if (inet_pton(AF_INET, opt.hote, &a4->sin_addr) == 1) {
		a4->sin_family = AF_INET;
		a4->sin_port = htons(opt.port);
		cible_longueur = sizeof *a4;
	} else if (inet_pton(AF_INET6, opt.hote, &a6->sin6_addr) == 1) {
		a6->sin6_family = AF_INET6;
		a6->sin6_port = htons(opt.port);
		cible_longueur = sizeof *a6;
	} else {
		(void)fprintf(stderr, "charge-ntrip : --hote attend une adresse IP écrite en chiffres : %s\n", opt.hote);
		return false;
	}
	if (!charge_adresse_boucle(opt.hote) && !opt.hors_boucle) {
		(void)fprintf(stderr,
			"charge-ntrip : %s n'est pas une adresse de bouclage ; une autre machine ne se charge\n"
			"qu'avec --hors-boucle, et seulement avec l'accord de son exploitant (AGENTS.md § 4)\n",
			opt.hote);
		return false;
	}
	return true;
}

[[nodiscard]] static bool ouvrir_vbs(void)
{
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(opt.vbs_port)};
	if (!charge_adresse_boucle(opt.vbs_hote) && !opt.hors_boucle) {
		(void)fprintf(stderr, "charge-ntrip : --vbs-hote %s n'est pas une adresse de bouclage (--hors-boucle)\n",
			      opt.vbs_hote);
		return false;
	}
	if (inet_pton(AF_INET, opt.vbs_hote, &a.sin_addr) != 1) {
		(void)fprintf(stderr, "charge-ntrip : --vbs-hote attend une adresse IPv4 écrite en chiffres\n");
		return false;
	}
	auditeur_vbs = evconnlistener_new_bind(base, vbs_accepter_cb, nullptr, LEV_OPT_CLOSE_ON_FREE | LEV_OPT_REUSEABLE,
					       1024, (struct sockaddr *)&a, (int)sizeof a);
	if (auditeur_vbs == nullptr) {
		(void)fprintf(stderr, "charge-ntrip : écoute du caster VBS simulé impossible sur %s:%u\n", opt.vbs_hote,
			(unsigned)opt.vbs_port);
		return false;
	}
	return true;
}

static void liberer(void)
{
	for (uint32_t i = 0; sources != nullptr && i < opt.sources; i++) {
		fermer_flux(&sources[i]);
	}
	for (uint32_t k = 0; vbs != nullptr && k < n_vbs; k++) {
		fermer_flux(&vbs[k]);
	}
	for (uint32_t j = 0; rovers != nullptr && j < opt.rovers; j++) {
		fermer_rover(&rovers[j], FINI);
	}
	if (auditeur_vbs != nullptr) {
		evconnlistener_free(auditeur_vbs);
	}
	struct event *ev[] = {top, seconde, arret, signal_int};
	for (size_t k = 0; k < sizeof ev / sizeof ev[0]; k++) {
		if (ev[k] != nullptr) {
			event_free(ev[k]);
		}
	}
	free(sources);
	free(vbs);
	free(libres);
	free(rovers);
	free(latence);
	free(latence_seconde);
	free(connexion);
	if (csv != nullptr) {
		(void)fclose(csv);
	}
	if (base != nullptr) {
		event_base_free(base);
	}
}

int main(int argc, char **argv) // nodiscard: non, point d'entrée du programme
{
	if (!lire_options(argc, argv)) {
		usage();
		return 2;
	}
	if (opt.dossier != nullptr) {
		return ecrire_config();
	}
	if (!preparer_cible()) {
		return 2;
	}
	(void)signal(SIGPIPE, SIG_IGN);
	// Descripteurs : sources, rovers, connexions VBS (une par rover VBS au plus), marge.
	size_t besoin = 0;
	if (ckd_add(&besoin, (size_t)opt.sources, (size_t)opt.rovers) || ckd_mul(&besoin, besoin, 2) ||
	    ckd_add(&besoin, besoin, 256)) {
		return 2;
	}
	struct rlimit lim;
	if (getrlimit(RLIMIT_NOFILE, &lim) == 0 && lim.rlim_cur < besoin) {
		lim.rlim_cur = besoin < lim.rlim_max ? besoin : lim.rlim_max;
		if (setrlimit(RLIMIT_NOFILE, &lim) != 0 || lim.rlim_cur < besoin) {
			(void)fprintf(stderr, "charge-ntrip : %zu descripteurs nécessaires, %llu permis (ulimit -n)\n", besoin,
				(unsigned long long)lim.rlim_cur);
		}
	}
	base = event_base_new();
	sources = calloc(opt.sources, sizeof *sources);
	rovers = calloc(opt.rovers > 0 ? opt.rovers : 1, sizeof *rovers);
	cap_vbs = opt.rovers < VBS_PLACES_MAX - 16 ? opt.rovers + 16 : VBS_PLACES_MAX;
	vbs = calloc(cap_vbs, sizeof *vbs);
	libres = calloc(cap_vbs, sizeof *libres);
	latence = calloc(1, sizeof *latence);
	latence_seconde = calloc(1, sizeof *latence_seconde);
	connexion = calloc(1, sizeof *connexion);
	top = base != nullptr ? event_new(base, -1, EV_PERSIST, top_cb, nullptr) : nullptr;
	seconde = base != nullptr ? event_new(base, -1, EV_PERSIST, seconde_cb, nullptr) : nullptr;
	arret = base != nullptr ? evtimer_new(base, arret_cb, nullptr) : nullptr;
	signal_int = base != nullptr ? evsignal_new(base, SIGINT, signal_cb, nullptr) : nullptr;
	if (base == nullptr || sources == nullptr || rovers == nullptr || vbs == nullptr || libres == nullptr || latence == nullptr ||
	    latence_seconde == nullptr || connexion == nullptr || top == nullptr || seconde == nullptr ||
	    arret == nullptr || signal_int == nullptr) {
		(void)fprintf(stderr, "charge-ntrip : mémoire\n");
		liberer();
		return 2;
	}
	if (opt.csv != nullptr) {
		csv = fopen(opt.csv, "w");
		if (csv == nullptr) {
			(void)fprintf(stderr, "charge-ntrip : %s : %s\n", opt.csv, strerror(errno));
			liberer();
			return 2;
		}
		(void)fprintf(csv, "t_s,sources,rovers_connectes,rovers_en_cours,trames_envoyees,trames_recues,octets_recus,"
				   "debit_kbit_s,latence_p50_ms,latence_p99_ms,latence_max_ms,pertes_trous_retards_doubles,"
				   "caster_cpu_pct,caster_rss_kio,caster_fd,outil_cpu_pct\n");
	}
	if (opt.vbs_port != 0 && !ouvrir_vbs()) {
		liberer();
		return 2;
	}
	t0_ns = maintenant_ns();
	debut_palier_ns = t0_ns + secondes_ns(opt.attente + opt.montee);
	fin_envoi_ns = debut_palier_ns + secondes_ns(opt.duree);
	derniere_ns = t0_ns;
	derniere_caster = opt.pid > 0 ? lire_proc(opt.pid) : (struct proc){0};
	derniere_outil = lire_proc(0);
	for (uint32_t i = 0; i < opt.sources; i++) {
		struct flux *f = &sources[i];
		f->id = i;
		f->forme = (int)(i % 3);
		f->etat = CONNEXION;
		if (!connecter(&f->bev, source_lire_cb, source_evenement_cb, f)) {
			cpt.sources_refusees++;
			f->etat = ECHEC;
		}
	}
	for (uint32_t j = 0; j < opt.rovers; j++) {
		preparer_rover(&rovers[j], j);
	}
	struct timeval tv_top = duree_tv((uint64_t)TOP_MS * 1000000ULL);
	struct timeval tv_s = duree_tv(1000000000ULL);
	if (event_add(top, &tv_top) != 0 || event_add(seconde, &tv_s) != 0 || event_add(signal_int, nullptr) != 0) {
		liberer();
		return 2;
	}
	(void)event_base_dispatch(base);
	int code = resumer();
	liberer();
	return code;
}
