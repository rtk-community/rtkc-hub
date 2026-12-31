/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Exécution de la flotte (port de crates/hub/src/sim_flotte/mod.rs : executer, rover, commande,
 * rover_seul). Le Rust lance une tâche tokio par rover ; ici une seule boucle epoll fait avancer
 * un automate par rover, dans le même ordre que les `select!` du Rust :
 *   séance : arrêt ? attente ? fin de séance ? puis ouverture (connexion, requête, en-tête) ;
 *   flux   : arrêt, puis lecture (1 Kio), puis minuterie GGA, puis silence (select biaisé).
 * Lanceur (rythme de connexions, départs, sémaphore de concurrence, paliers) et garde de sécurité
 * sont deux automates de la même boucle. Horloges : CLOCK_MONOTONIC (Instant) et CLOCK_REALTIME
 * (GGA, âge des corrections), comme tokio et std.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "chrono.h"
#include "gnss_codec/gc_nmea.h"
#include "gnss_codec/gc_time.h"
#include "sim_flotte_int.h"
#include "sim_scenarios.h"
#include "text.h"

#define NS 1000000000LL
#define LOIN (INT64_MAX / 4) /* instant « jamais » */

static int64_t mono(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * NS + t.tv_nsec;
}

/* Duration::as_secs_f64 */
static double secs_f64(int64_t ns)
{
	if (ns < 0)
		ns = 0;
	return (double)(ns / NS) + (double)(ns % NS) / 1e9;
}

/* Duration::from_secs_f64 (arrondi à la nanoseconde la plus proche ; saturé au-delà de LOIN). */
static int64_t dur(double s)
{
	if (!(s > 0))
		return 0;
	double ns = nearbyint(s * 1e9);
	if (ns >= (double)LOIN)
		return LOIN;
	return (int64_t)ns;
}

static int64_t ajoute(int64_t t, int64_t d)
{
	return d >= LOIN - t ? LOIN : t + d;
}

/* ---- contexte partagé ---- */

typedef struct {
	char *nom;
	size_t nom_n;
	const fl_str *montage, *utilisateur, *mot_de_passe;
	bool has_gga_hz;
	double gga_hz, sol_m;
} groupe_resolu;

typedef struct {
	uint64_t connexion[FL_NB_CLASSES], premier[FL_NB_CLASSES], age[FL_NB_CLASSES];
	uint64_t erreurs;
} mesures_palier;

typedef enum { R_SEANCE, R_ATTENTE, R_CONNEXION, R_ENVOI, R_ENTETE, R_FLUX, R_GGA, R_FIN } rover_etat;
typedef enum { FIN_ARRET, FIN_SESSION, FIN_RECONNECTER } fin_genre;

struct flotte;

typedef struct rover {
	struct flotte *fl;
	fl_plan plan;
	const groupe_resolu *g;
	mh_trajectoire traj;
	double fin_sim;
	const char *agent;
	size_t agent_n;
	mh_alea jitter;
	int64_t periode, attente_base;
	uint32_t echecs;
	int64_t debut;
	fl_stats st;
	bool has_attente;
	int64_t attente;
	bool deja_connecte, has_reco, arrete;
	int64_t reco_depuis;
	rover_etat etat;
	int64_t echeance; /* attente, délai de connexion ou d'en-tête */
	/* ouverture */
	int fd;
	struct addrinfo *ai, *ai_cur;
	int dernier_errno;
	int64_t t0;
	mh_buf req;
	size_t req_off;
	uint8_t *acc;
	size_t acc_n;
	/* flux */
	fl_decodeur dec;
	bool premiere, vu, actif;
	int64_t prochain, dernier_octet;
	mh_buf gga_buf;
	size_t gga_off;
	/* minuterie */
	int64_t reveil;
	size_t tas; /* place dans le tas, SIZE_MAX si absent */
	uint32_t ev;  /* événements epoll demandés */
	size_t slot;
} rover;

typedef enum { L_PALIER, L_BOUCLE, L_DEPART, L_TICK, L_PERMIS, L_PALIER_ATTENTE, L_FIN } lanceur_etat;

typedef struct flotte {
	const fl_fichier *f;
	int ep;
	/* Contexte */
	double echelle, duree_max_s, reconnexion_s;
	int64_t silence, delai;
	bool illimitees;
	groupe_resolu *groupes;
	size_t ngroupes;
	mesures_palier *mp;
	size_t nmp, palier;
	uint64_t actifs, actifs_max, actifs_a_l_arret;
	bool a_l_arret_note;
	uint64_t octets;
	/* arrêt */
	bool arret;
	char *raison;
	/* rovers */
	rover **actifs_v;
	rover **par_id; /* rover en cours par numéro (événements epoll) */
	size_t nactifs, cactifs;
	rover **tas;
	size_t ntas, ctas;
	/* lanceur */
	fl_plan *plans;
	size_t nplans;
	uint64_t *paliers;
	size_t npaliers;
	bool mode_paliers;
	size_t concurrence, lances, k;
	lanceur_etat le;
	int64_t t_depart, l_echeance, rythme_prochain, intervalle, debut_palier;
	uint64_t octets0;
	fl_palier_rapport *rapports_paliers;
	size_t nrp;
	/* garde */
	fl_garde_etat garde;
	bool garde_active;
	int64_t garde_t0, garde_prochain, garde_periode;
	bool has_pid;
	uint32_t pid;
	bool releve_cpu_has, releve_mem_has;
	double releve_cpu, releve_mem;
	/* collecte */
	fl_agregat global;
	fl_scenario_agregat par_scenario[MH_SC_NB];
	FILE *detail;
	bool oom;
} flotte;

/* ---- tas des réveils ---- */

static void tas_echange(flotte *F, size_t a, size_t b)
{
	rover *x = F->tas[a];
	F->tas[a] = F->tas[b];
	F->tas[b] = x;
	F->tas[a]->tas = a;
	F->tas[b]->tas = b;
}

static void tas_monter(flotte *F, size_t i)
{
	while (i > 0) {
		size_t p = (i - 1) / 2;
		if (F->tas[p]->reveil <= F->tas[i]->reveil)
			break;
		tas_echange(F, p, i);
		i = p;
	}
}

static void tas_descendre(flotte *F, size_t i)
{
	for (;;) {
		size_t l = 2 * i + 1, r = l + 1, m = i;
		if (l < F->ntas && F->tas[l]->reveil < F->tas[m]->reveil)
			m = l;
		if (r < F->ntas && F->tas[r]->reveil < F->tas[m]->reveil)
			m = r;
		if (m == i)
			break;
		tas_echange(F, i, m);
		i = m;
	}
}

static void tas_retirer(flotte *F, rover *R)
{
	if (R->tas == SIZE_MAX)
		return;
	size_t i = R->tas;
	R->tas = SIZE_MAX;
	F->ntas--;
	if (i == F->ntas)
		return;
	F->tas[i] = F->tas[F->ntas];
	F->tas[i]->tas = i;
	tas_monter(F, i);
	tas_descendre(F, F->tas[i]->tas);
}

static void reveiller_a(flotte *F, rover *R, int64_t t)
{
	if (t >= LOIN) {
		tas_retirer(F, R);
		return;
	}
	if (R->tas == SIZE_MAX) {
		if (F->ntas == F->ctas) {
			size_t c = F->ctas ? F->ctas * 2 : 64;
			rover **n = realloc(F->tas, c * sizeof *n);
			if (!n) {
				F->oom = true;
				return;
			}
			F->tas = n;
			F->ctas = c;
		}
		R->tas = F->ntas;
		F->tas[F->ntas++] = R;
		R->reveil = t;
		tas_monter(F, R->tas);
		return;
	}
	R->reveil = t;
	tas_monter(F, R->tas);
	tas_descendre(F, R->tas);
}

/* ---- arrêt ---- */

static void noter_arret(flotte *F)
{
	if (!F->a_l_arret_note) {
		F->a_l_arret_note = true;
		F->actifs_a_l_arret = F->actifs;
	}
}

static void demander_arret(flotte *F, const char *raison, size_t n)
{
	if (F->arret)
		return;
	F->arret = true;
	F->raison = malloc(n + 1);
	if (F->raison) {
		memcpy(F->raison, raison, n);
		F->raison[n] = 0;
	} else {
		F->oom = true;
	}
}

static mesures_palier *courant(flotte *F)
{
	size_t i = F->palier;
	size_t m = F->nmp ? F->nmp - 1 : 0;
	return &F->mp[i < m ? i : m];
}

/* ---- rover ---- */

static void ep_regler(flotte *F, rover *R, uint32_t ev)
{
	if (R->fd < 0 || R->ev == ev)
		return;
	struct epoll_event e = {.events = ev, .data.u64 = R->plan.id};
	if (R->ev == 0)
		epoll_ctl(F->ep, EPOLL_CTL_ADD, R->fd, &e);
	else if (ev == 0)
		epoll_ctl(F->ep, EPOLL_CTL_DEL, R->fd, nullptr);
	else
		epoll_ctl(F->ep, EPOLL_CTL_MOD, R->fd, &e);
	R->ev = ev;
}

static void fermer(flotte *F, rover *R)
{
	if (R->fd >= 0) {
		ep_regler(F, R, 0);
		close(R->fd);
		R->fd = -1;
	}
	R->ev = 0;
}

static void ouverture_finie(rover *R)
{
	if (R->ai)
		freeaddrinfo(R->ai);
	R->ai = R->ai_cur = nullptr;
	mh_buf_free(&R->req);
	free(R->acc);
	R->acc = nullptr;
	R->acc_n = 0;
}

static void gga_texte(const rover *R, mh_buf *out)
{
	mh_sc_echantillon e = mh_trajectoire_echantillon(&R->traj);
	double lat, lon;
	mh_trajectoire_position(&R->traj, R->plan.lat0, R->plan.lon0, &lat, &lon);
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	int64_t jour = ts.tv_sec % 86400;
	if (jour < 0)
		jour += 86400;
	gc_gga_fields g = {
	    .lat = lat,
	    .lon = lon,
	    .alt_m = e.alt_m,
	    .utc_h = (uint32_t)(jour / 3600),
	    .utc_m = (uint32_t)(jour % 3600 / 60),
	    .utc_s = (double)(jour % 60) + (double)ts.tv_nsec / 1e9,
	    .quality = e.qualite,
	    .nsats = e.nsats,
	    .hdop = e.hdop,
	    .has_diff_age = e.qualite >= 4,
	    .diff_age_s = 1.0,
	};
	char b[256];
	size_t n = 0;
	if (gc_build_gga_full(&g, b, sizeof b, &n) != 0)
		n = 0;
	mh_buf_put(out, b, n);
}

/* Erreur d'ouverture : compte, attente doublée (au plus 30 s), retour en début de séance. */
static void echec_ouverture(flotte *F, rover *R, const char *genre)
{
	fermer(F, R);
	ouverture_finie(R);
	fl_stats_erreur(&R->st, genre);
	courant(F)->erreurs++;
	uint32_t e = R->echecs < 5 ? R->echecs : 5;
	int64_t a = R->attente_base;
	for (uint32_t i = 0; i < e && a < 30 * NS; i++)
		a *= 2;
	R->has_attente = true;
	R->attente = a < 30 * NS ? a : 30 * NS;
	R->echecs++;
	R->etat = R_SEANCE;
}

static int64_t gps_tow_maintenant(void)
{
	return gc_gps_tow_ms(gc_now_unix_ms());
}

typedef struct {
	flotte *F;
	rover *R;
	bool vu;
	int64_t maintenant;
} traiter_ctx;

static void vu_cb(void *arg, const fl_trame *t)
{
	traiter_ctx *c = arg;
	fl_stats *st = &c->R->st;
	if (!t) {
		st->crc_faux++;
		return;
	}
	c->vu = true;
	fl_stats_trame(st, t->type_msg);
	if (t->type_msg == 1005 || t->type_msg == 1006)
		fl_stats_station(st, t->station, t->has_arp ? t->arp : nullptr);
	if (t->has_epoque && !(st->has_derniere_epoque && st->derniere_epoque == t->epoque_gps_ms)) {
		st->has_derniere_epoque = true;
		st->derniere_epoque = t->epoque_gps_ms;
		double age = (double)fl_age_ms(t->epoque_gps_ms, c->maintenant);
		fl_stats_age(st, age);
		courant(c->F)->age[fl_classe(age)]++;
	}
}

static int64_t fin_prevue(const flotte *F, const rover *R)
{
	return ajoute(R->debut, dur(R->fin_sim / F->echelle));
}

static bool traiter(flotte *F, rover *R, const uint8_t *d, size_t n)
{
	R->st.octets += n;
	F->octets += n;
	traiter_ctx c = {F, R, false, gps_tow_maintenant()};
	fl_decodeur_pousser(&R->dec, d, n, vu_cb, &c);
	/* Le premier bloc peut déjà contenir des trames après les en-têtes.
	 * Les octets incomplets et les CRC faux ne prouvent pas la reprise. */
	if (c.vu && R->dernier_octet <= fin_prevue(F, R))
		fl_service_trame(&R->st, R->dernier_octet);
	return c.vu;
}

static void actif_fin(flotte *F, rover *R)
{
	if (R->actif) {
		R->actif = false;
		F->actifs--;
	}
}

/* Fin d'une connexion établie (shutdown puis fermeture). */
static void fin_connexion(flotte *F, rover *R, fin_genre fin, int64_t attente)
{
	if (R->fd >= 0)
		shutdown(R->fd, SHUT_WR);
	fermer(F, R);
	actif_fin(F, R);
	mh_buf_free(&R->gga_buf);
	switch (fin) {
	case FIN_ARRET:
		R->arrete = true;
		R->etat = R_FIN;
		break;
	case FIN_SESSION:
		R->etat = R_FIN;
		break;
	case FIN_RECONNECTER:
		fl_service_perdu(&R->st);
		R->has_attente = true;
		R->attente = attente;
		R->etat = R_SEANCE;
		break;
	}
}

static int connecter_suivant(flotte *F, rover *R);

/* Adresse suivante, ou échec d'ouverture avec le genre de la dernière erreur. */
static void connexion_echouee(flotte *F, rover *R, int e)
{
	fermer(F, R);
	R->dernier_errno = e;
	R->ai_cur = R->ai_cur ? R->ai_cur->ai_next : nullptr;
	if (R->ai_cur) {
		if (connecter_suivant(F, R) == 0)
			return;
		return;
	}
	echec_ouverture(F, R, R->dernier_errno == ECONNREFUSED ? "connexion_refusee" : "reseau");
}

static void connecte(flotte *F, rover *R)
{
	int un = 1;
	setsockopt(R->fd, IPPROTO_TCP, TCP_NODELAY, &un, sizeof un);
	/* timeout(delai, écriture + en-tête) */
	R->echeance = ajoute(mono(), F->delai);
	R->req_off = 0;
	R->etat = R_ENVOI;
}

/* 0 : connexion lancée (ou finie) ; -1 : échec traité. */
static int connecter_suivant(flotte *F, rover *R)
{
	for (; R->ai_cur; R->ai_cur = R->ai_cur->ai_next) {
		struct addrinfo *a = R->ai_cur;
		int fd = socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
		if (fd < 0) {
			R->dernier_errno = errno;
			continue;
		}
		R->fd = fd;
		R->ev = 0;
		if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
			connecte(F, R);
			return 0;
		}
		if (errno == EINPROGRESS) {
			R->etat = R_CONNEXION;
			ep_regler(F, R, EPOLLOUT);
			return 0;
		}
		R->dernier_errno = errno;
		fermer(F, R);
	}
	echec_ouverture(F, R, R->dernier_errno == ECONNREFUSED ? "connexion_refusee" : "reseau");
	return -1;
}

static void ouvrir(flotte *F, rover *R)
{
	const fl_caster *c = &F->f->caster;
	const groupe_resolu *g = R->g;
	mh_buf texte;
	mh_buf_init(&texte, 0);
	gga_texte(R, &texte);
	R->t0 = mono();
	if (!fl_sain(g->montage->p, g->montage->n) || !fl_sain(g->utilisateur->p, g->utilisateur->n) ||
	    !fl_sain(g->mot_de_passe->p, g->mot_de_passe->n) || !fl_sain(R->agent, R->agent_n)) {
		mh_buf_free(&texte);
		echec_ouverture(F, R, "requete_invalide");
		return;
	}
	mh_buf_init(&R->req, 0);
	fl_requete(c->hote.p, c->hote.n, g->montage->p, g->montage->n, g->utilisateur->p, g->utilisateur->n,
		   g->mot_de_passe->p, g->mot_de_passe->n, R->agent, R->agent_n, texte.data ? texte.data : "", texte.len,
		   c->ntrip1, &R->req);
	mh_buf_free(&texte);
	if (mh_buf_failed(&R->req)) {
		F->oom = true;
		echec_ouverture(F, R, "reseau");
		return;
	}
	R->echeance = ajoute(R->t0, F->delai);
	/* TcpStream::connect((hote, port)) : résolution, puis chaque adresse dans l'ordre */
	struct addrinfo hints;
	memset(&hints, 0, sizeof hints);
	hints.ai_socktype = SOCK_STREAM;
	char port[8];
	snprintf(port, sizeof port, "%u", c->port);
	R->ai = nullptr;
	if (memchr(c->hote.p, 0, c->hote.n) || getaddrinfo(c->hote.p, port, &hints, &R->ai) != 0 || !R->ai) {
		if (R->ai)
			freeaddrinfo(R->ai);
		R->ai = nullptr;
		echec_ouverture(F, R, "reseau");
		return;
	}
	R->ai_cur = R->ai;
	R->dernier_errno = 0;
	connecter_suivant(F, R);
}

static void flux_debut(flotte *F, rover *R, bool chunked, const uint8_t *reste, size_t rn)
{
	R->echecs = 0;
	int64_t now = mono();
	double ms = secs_f64(now - R->t0) * 1000.0;
	R->st.connexions++;
	R->st.gga++;
	R->deja_connecte = true;
	if (!R->st.has_connexion_ms) {
		R->st.has_connexion_ms = true;
		R->st.connexion_ms = ms;
	}
	courant(F)->connexion[fl_classe(ms)]++;
	R->actif = true;
	F->actifs++;
	if (F->actifs > F->actifs_max)
		F->actifs_max = F->actifs;
	R->premiere = true;
	/* periode.mul_f64(jitter.f64()) */
	R->prochain = ajoute(now, dur(mh_alea_f64(&R->jitter) * secs_f64(R->periode)));
	R->dernier_octet = now;
	fl_decodeur_init(&R->dec, chunked);
	R->vu = traiter(F, R, reste, rn);
	R->etat = R_FLUX;
}

static const uint8_t *trouver(const uint8_t *h, size_t n, const char *a, size_t an)
{
	if (n < an)
		return nullptr;
	for (size_t i = 0; i + an <= n; i++)
		if (!memcmp(h + i, a, an))
			return h + i;
	return nullptr;
}

/* Lecture de l'en-tête (lire_entete) : 1 fini, 0 attendre, -1 échec traité. */
static int lire_entete(flotte *F, rover *R)
{
	for (;;) {
		uint8_t tmp[512];
		ssize_t n = recv(R->fd, tmp, sizeof tmp, 0);
		if (n < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				return 0;
			if (errno == EINTR)
				continue;
			echec_ouverture(F, R, "reseau");
			return -1;
		}
		if (n == 0) {
			echec_ouverture(F, R, R->acc_n == 0 ? "fermee_sans_reponse" : "entete_invalide");
			return -1;
		}
		uint8_t *x = realloc(R->acc, R->acc_n + (size_t)n);
		if (!x) {
			F->oom = true;
			echec_ouverture(F, R, "reseau");
			return -1;
		}
		R->acc = x;
		memcpy(R->acc + R->acc_n, tmp, (size_t)n);
		R->acc_n += (size_t)n;
		const uint8_t *a = R->acc;
		size_t an = R->acc_n;
		size_t fin = 0, tete = 0;
		bool trouve = false;
		if (an >= 7 && !memcmp(a, "ICY 200", 7)) {
			const uint8_t *p = trouver(a, an, "\r\n", 2);
			if (p) {
				size_t i = (size_t)(p - a);
				fin = an - (i + 2) >= 2 && a[i + 2] == '\r' && a[i + 3] == '\n' ? i + 4 : i + 2;
				tete = i;
				trouve = true;
			}
		} else {
			const uint8_t *p = trouver(a, an, "\r\n\r\n", 4);
			if (p) {
				tete = (size_t)(p - a);
				fin = tete + 4;
				trouve = true;
			}
		}
		if (trouve) {
			bool chunked = false;
			const char *e = fl_analyser_entete((const char *)a, tete, &chunked);
			if (e) {
				echec_ouverture(F, R, e);
				return -1;
			}
			uint8_t *reste = R->acc;
			size_t rn = an - fin;
			memmove(reste, reste + fin, rn);
			R->acc = nullptr;
			R->acc_n = 0;
			ouverture_finie(R);
			ep_regler(F, R, EPOLLIN);
			flux_debut(F, R, chunked, reste, rn);
			free(reste);
			return 1;
		}
		if (an > FL_MAX_ENTETE) {
			echec_ouverture(F, R, "entete_invalide");
			return -1;
		}
	}
}

static void rover_rapport(flotte *F, rover *R);

/* Un tour de l'automate : avance tant que rien n'est à attendre, puis fixe le réveil. */
static void rover_avancer(flotte *F, rover *R)
{
	for (;;) {
		int64_t now = mono();
		switch (R->etat) {
		case R_SEANCE:
			if (F->arret) {
				R->arrete = true;
				R->etat = R_FIN;
				continue;
			}
			if (R->has_attente) {
				R->has_attente = false;
				R->echeance = ajoute(now, R->attente);
				R->etat = R_ATTENTE;
				continue;
			}
			{
				double cible = fmin(secs_f64(now - R->debut) * F->echelle, R->fin_sim);
				mh_sc_evenements ev = {0};
				mh_trajectoire_avancer_jusqu_a(&R->traj, cible, &ev);
				bool fin_s = false;
				for (size_t i = 0; i < ev.n; i++)
					fin_s = fin_s || ev.v[i].kind == MH_EV_FIN_SESSION;
				if (ev.oom)
					F->oom = true;
				mh_sc_evenements_free(&ev);
				if ((fin_s && !F->illimitees) || cible >= R->fin_sim) {
					R->etat = R_FIN;
					continue;
				}
			}
			if (R->deja_connecte && !R->has_reco) {
				R->has_reco = true;
				R->reco_depuis = now;
			}
			ouvrir(F, R);
			continue;
		case R_ATTENTE:
			if (F->arret) {
				R->arrete = true;
				R->etat = R_FIN;
				continue;
			}
			if (now >= R->echeance) {
				R->etat = R_SEANCE;
				continue;
			}
			reveiller_a(F, R, R->echeance);
			return;
		case R_CONNEXION:
			if (F->arret) {
				fermer(F, R);
				ouverture_finie(R);
				R->arrete = true;
				R->etat = R_FIN;
				continue;
			}
			{
				/* connexion non bloquante finie quand la socket devient inscriptible */
				struct pollfd pf = {.fd = R->fd, .events = POLLOUT};
				if (poll(&pf, 1, 0) > 0) {
					int e = 0;
					socklen_t l = sizeof e;
					if (getsockopt(R->fd, SOL_SOCKET, SO_ERROR, &e, &l) != 0)
						e = errno;
					if (e != 0)
						connexion_echouee(F, R, e);
					else
						connecte(F, R);
					continue;
				}
			}
			if (now >= R->echeance) {
				fermer(F, R);
				ouverture_finie(R);
				echec_ouverture(F, R, "delai_connexion");
				continue;
			}
			ep_regler(F, R, EPOLLOUT);
			reveiller_a(F, R, R->echeance);
			return;
		case R_ENVOI:
			if (F->arret) {
				fermer(F, R);
				ouverture_finie(R);
				R->arrete = true;
				R->etat = R_FIN;
				continue;
			}
			while (R->req_off < R->req.len) {
				ssize_t n = send(R->fd, R->req.data + R->req_off, R->req.len - R->req_off, MSG_NOSIGNAL);
				if (n < 0) {
					if (errno == EINTR)
						continue;
					if (errno == EAGAIN || errno == EWOULDBLOCK)
						break;
					n = 0;
					echec_ouverture(F, R, "ecriture");
					break;
				}
				R->req_off += (size_t)n;
			}
			if (R->etat != R_ENVOI)
				continue;
			if (R->req_off < R->req.len) {
				if (now >= R->echeance) {
					echec_ouverture(F, R, "delai_entete");
					continue;
				}
				ep_regler(F, R, EPOLLOUT);
				reveiller_a(F, R, R->echeance);
				return;
			}
			R->etat = R_ENTETE;
			ep_regler(F, R, EPOLLIN);
			continue;
		case R_ENTETE:
			if (F->arret) {
				fermer(F, R);
				ouverture_finie(R);
				R->arrete = true;
				R->etat = R_FIN;
				continue;
			}
			if (lire_entete(F, R) != 0)
				continue;
			if (now >= R->echeance) {
				echec_ouverture(F, R, "delai_entete");
				continue;
			}
			reveiller_a(F, R, R->echeance);
			return;
		case R_FLUX: {
			if (R->vu && R->premiere) {
				R->premiere = false;
				double ms = secs_f64(now - R->t0) * 1000.0;
				if (!R->st.has_premier_rtcm_ms) {
					R->st.has_premier_rtcm_ms = true;
					R->st.premier_rtcm_ms = ms;
				}
				courant(F)->premier[fl_classe(ms)]++;
				if (R->has_reco) {
					R->has_reco = false;
					fl_stats_reconnexion(&R->st, secs_f64(now - R->reco_depuis) * 1000.0);
				}
			}
			R->vu = false;
			if (F->arret) {
				fin_connexion(F, R, FIN_ARRET, 0);
				continue;
			}
			uint8_t buf[1024];
			ssize_t n = recv(R->fd, buf, sizeof buf, 0);
			if (n == 0) {
				fl_stats_erreur(&R->st, "fin_flux");
				fin_connexion(F, R, FIN_RECONNECTER, R->attente_base);
				continue;
			}
			if (n > 0) {
				R->dernier_octet = mono();
				R->vu = traiter(F, R, buf, (size_t)n);
				if (fl_decodeur_termine(&R->dec)) {
					fl_stats_erreur(&R->st, "fin_flux");
					fin_connexion(F, R, FIN_RECONNECTER, R->attente_base);
				}
				continue;
			}
			if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
				fl_stats_erreur(&R->st, "lecture");
				fin_connexion(F, R, FIN_RECONNECTER, R->attente_base);
				continue;
			}
			if (errno == EINTR)
				continue;
			if (now >= R->prochain) {
				int64_t maintenant = now;
				R->prochain = ajoute(R->prochain, R->periode);
				if (R->prochain < maintenant)
					R->prochain = ajoute(maintenant, R->periode);
				double cible = fmin(secs_f64(now - R->debut) * F->echelle, R->fin_sim);
				mh_sc_evenements ev = {0};
				mh_trajectoire_avancer_jusqu_a(&R->traj, cible, &ev);
				bool decide = false;
				fin_genre fin = FIN_SESSION;
				int64_t att = 0;
				for (size_t i = 0; i < ev.n; i++) {
					switch (ev.v[i].kind) {
					case MH_EV_FIN_SESSION:
						if (!F->illimitees) {
							decide = true;
							fin = FIN_SESSION;
						}
						break;
					case MH_EV_COUPURE_RESEAU:
						if (!decide) {
							decide = true;
							fin = FIN_RECONNECTER;
							att = dur(fmax(ev.v[i].duree_s / F->echelle, 0.0));
						}
						break;
					case MH_EV_RECONNEXION:
						if (!decide) {
							decide = true;
							fin = FIN_RECONNECTER;
							att = 0;
						}
						break;
					}
				}
				if (ev.oom)
					F->oom = true;
				mh_sc_evenements_free(&ev);
				if (cible >= R->fin_sim) {
					decide = true;
					fin = FIN_SESSION;
				}
				if (decide) {
					fin_connexion(F, R, fin, att);
					continue;
				}
				if (mh_trajectoire_echantillon(&R->traj).qualite > 0) {
					mh_buf_init(&R->gga_buf, 0);
					gga_texte(R, &R->gga_buf);
					R->gga_off = 0;
					R->etat = R_GGA;
				}
				continue;
			}
			if (now >= ajoute(R->dernier_octet, F->silence)) {
				fl_stats_erreur(&R->st, "silence");
				fin_connexion(F, R, FIN_RECONNECTER, R->attente_base);
				continue;
			}
			ep_regler(F, R, EPOLLIN);
			{
				int64_t s = ajoute(R->dernier_octet, F->silence);
				reveiller_a(F, R, R->prochain < s ? R->prochain : s);
			}
			return;
		}
		case R_GGA:
			if (F->arret) {
				fin_connexion(F, R, FIN_ARRET, 0);
				continue;
			}
			/* write_all : la GGA part en entier avant toute autre chose */
			while (R->gga_off < R->gga_buf.len) {
				ssize_t n = send(R->fd, R->gga_buf.data + R->gga_off, R->gga_buf.len - R->gga_off,
						 MSG_NOSIGNAL);
				if (n < 0) {
					if (errno == EINTR)
						continue;
					if (errno == EAGAIN || errno == EWOULDBLOCK)
						break;
					fl_stats_erreur(&R->st, "ecriture");
					fin_connexion(F, R, FIN_RECONNECTER, R->attente_base);
					break;
				}
				R->gga_off += (size_t)n;
			}
			if (R->etat != R_GGA)
				continue;
			if (R->gga_off < R->gga_buf.len) {
				ep_regler(F, R, EPOLLOUT);
				reveiller_a(F, R, LOIN);
				return;
			}
			mh_buf_free(&R->gga_buf);
			R->st.gga++;
			R->etat = R_FLUX;
			continue;
		case R_FIN:
			tas_retirer(F, R);
			rover_rapport(F, R);
			return;
		}
	}
}

/* ---- collecte ---- */

static fl_agregat *agregat_de(flotte *F, int sc)
{
	fl_scenario_agregat *s = &F->par_scenario[sc];
	if (!s->a) {
		s->a = malloc(sizeof *s->a);
		if (!s->a) {
			F->oom = true;
			return nullptr;
		}
		fl_agregat_init(s->a);
		s->nom = (char *)mh_scenario_nom((mh_scenario)sc);
	}
	return s->a;
}

static void retirer_actif(flotte *F, rover *R)
{
	size_t i = R->slot;
	F->nactifs--;
	if (i != F->nactifs) {
		F->actifs_v[i] = F->actifs_v[F->nactifs];
		F->actifs_v[i]->slot = i;
	}
}

static void rover_rapport(flotte *F, rover *R)
{
	int64_t fin = mono();
	int64_t borne = fin_prevue(F, R);
	fl_service_fin(&R->st, fin < borne ? fin : borne);
	const fl_stats *st = &R->st;
	uint64_t age_n = 0;
	for (size_t i = 0; i < FL_NB_CLASSES; i++)
		age_n += st->age[i];
	double reco_max = 0;
	for (size_t i = 0; i < st->nreconnexion_ms; i++)
		reco_max = i == 0 ? st->reconnexion_ms[0] : fmax(reco_max, st->reconnexion_ms[i]);
	const mh_sc_compteurs *c = &R->traj.compteurs;
	fl_rover_rapport r = {
	    .id = R->plan.id,
	    .groupe = R->g->nom,
	    .groupe_n = R->g->nom_n,
	    .scenario = mh_scenario_nom((mh_scenario)R->plan.scenario),
	    .montage = R->g->montage->p,
	    .montage_n = R->g->montage->n,
	    .graine = R->plan.graine,
	    .lat0 = R->plan.lat0,
	    .lon0 = R->plan.lon0,
	    .session_s = R->traj.session,
	    .duree_reelle_s = secs_f64(fin - R->debut),
	    .temps_simule_s = R->traj.t,
	    .distance_km = c->distance_m / 1000.0,
	    .connexions = st->connexions,
	    .has_connexion_ms = st->has_connexion_ms,
	    .connexion_ms = st->connexion_ms,
	    .has_premier_rtcm_ms = st->has_premier_rtcm_ms,
	    .premier_rtcm_ms = st->premier_rtcm_ms,
	    .octets = st->octets,
	    .st = st,
	    .crc_faux = st->crc_faux,
	    .has_age = age_n > 0,
	    .age_moyen_ms = age_n > 0 ? st->age_somme_ms / (double)age_n : 0,
	    .age_max_ms = st->age_max_ms,
	    .ages = age_n,
	    .changements_base = st->changements_base,
	    .changements_position_base = st->changements_arp,
	    .masques = c->masques,
	    .coupures = c->coupures,
	    .coupures_reseau = c->coupures_reseau,
	    .reconnexions = st->reconnexions,
	    .has_reco_max = st->nreconnexion_ms > 0,
	    .reconnexion_ms_max = reco_max,
	    .gga_envoyees = st->gga,
	    .interrompu = R->arrete,
	};
	fl_agregat_ajouter(&F->global, &r);
	fl_agregat *a = agregat_de(F, R->plan.scenario);
	if (a)
		fl_agregat_ajouter(a, &r);
	if (F->detail) {
		mh_buf l;
		mh_buf_init(&l, 0);
		fl_rover_json(&r, &l);
		if (!mh_buf_failed(&l)) {
			fwrite(l.data, 1, l.len, F->detail);
			fputc('\n', F->detail);
		}
		mh_buf_free(&l);
	}
	fermer(F, R);
	ouverture_finie(R);
	actif_fin(F, R);
	mh_buf_free(&R->gga_buf);
	retirer_actif(F, R);
	if (R->plan.id < F->nplans)
		F->par_id[R->plan.id] = nullptr;
	free(R);
}

static void rover_lancer(flotte *F, const fl_plan *p)
{
	rover *R = calloc(1, sizeof *R);
	if (!R) {
		F->oom = true;
		free(R);
		return;
	}
	if (F->nactifs == F->cactifs) {
		size_t c = F->cactifs ? F->cactifs * 2 : 64;
		rover **n = realloc(F->actifs_v, c * sizeof *n);
		if (!n) {
			F->oom = true;
			free(R);
			return;
		}
		F->actifs_v = n;
		F->cactifs = c;
	}
	R->slot = F->nactifs;
	F->actifs_v[F->nactifs++] = R;
	if (p->id < F->nplans)
		F->par_id[p->id] = R;
	R->fl = F;
	R->plan = *p;
	R->g = &F->groupes[p->groupe];
	R->fd = -1;
	R->tas = SIZE_MAX;
	mh_trajectoire_new(&R->traj, (mh_scenario)p->scenario, p->graine, R->g->sol_m);
	if (R->g->has_gga_hz)
		mh_trajectoire_imposer_gga_hz(&R->traj, R->g->gga_hz);
	R->fin_sim = F->illimitees ? INFINITY : fmin(R->traj.session, F->duree_max_s);
	const fl_caster *c = &F->f->caster;
	if (c->has_agent) {
		R->agent = c->agent.p;
		R->agent_n = c->agent.n;
	} else {
		R->agent = R->traj.p.mavlink ? "NTRIP gnss-sim-flotte/0.1 (MAVLink GPS_RTCM_DATA)" : "NTRIP gnss-sim-flotte/0.1";
		R->agent_n = strlen(R->agent);
	}
	R->jitter = mh_alea_new(p->graine ^ 0xA5A55A5Aull);
	R->periode = dur(fmax(R->traj.gga_periode / F->echelle, 0.05));
	R->attente_base = dur(fmax(F->reconnexion_s / F->echelle, 1.0));
	R->debut = mono();
	R->etat = R_SEANCE;
	rover_avancer(F, R);
}

static void mesure_soi(bool *has_rss, double *rss, bool *has_hwm, double *hwm, bool *has_cpu, double *cpu);

/* ---- lanceur ---- */

static void palier_rapport(flotte *F)
{
	mesures_palier *m = &F->mp[F->k];
	int64_t now = mono();
	double duree = secs_f64(now - F->debut_palier);
	fl_palier_rapport p = {0};
	p.cible = F->paliers[F->k];
	p.lances = F->lances;
	p.connectes = F->a_l_arret_note ? F->actifs_a_l_arret : F->actifs;
	p.duree_s = duree;
	p.connexion_ms = fl_centiles_classes(m->connexion);
	p.premier_rtcm_ms = fl_centiles_classes(m->premier);
	p.age_correction_ms = fl_centiles_classes(m->age);
	p.erreurs = m->erreurs;
	p.octets_par_s = (double)(F->octets - F->octets0) / fmax(duree, 1e-3);
	p.has_cpu = F->releve_cpu_has;
	p.cpu_machine_pct = F->releve_cpu;
	p.has_mem = F->releve_mem_has;
	p.mem_disponible_pct = F->releve_mem;
	{
		bool hh, hc;
		double h, c;
		mesure_soi(&p.has_rss, &p.rss_simulateur_mo, &hh, &h, &hc, &c);
	}
	fl_palier_rapport *x = realloc(F->rapports_paliers, (F->nrp + 1) * sizeof *x);
	if (!x) {
		F->oom = true;
		return;
	}
	F->rapports_paliers = x;
	x[F->nrp++] = p;
}

/* tokio::time::Interval::tick (MissedTickBehavior::Delay) */
static void rythme_tick(flotte *F, int64_t now)
{
	int64_t timeout = F->rythme_prochain;
	if (now > ajoute(timeout, 5000000))
		F->rythme_prochain = ajoute(now, F->intervalle);
	else
		F->rythme_prochain = ajoute(timeout, F->intervalle);
}

/* Avance le lanceur ; rend l'échéance suivante (LOIN si rien à attendre). */
static int64_t lanceur_avancer(flotte *F)
{
	for (;;) {
		int64_t now = mono();
		switch (F->le) {
		case L_PALIER:
			if (F->k >= F->npaliers) {
				F->le = L_FIN;
				continue;
			}
			F->palier = F->k;
			F->debut_palier = now;
			F->octets0 = F->octets;
			F->le = L_BOUCLE;
			continue;
		case L_BOUCLE:
			if (F->lances < F->paliers[F->k] && F->lances < F->nplans) {
				if (!F->mode_paliers) {
					F->l_echeance = ajoute(F->t_depart, dur(F->plans[F->lances].depart_s));
					F->le = L_DEPART;
				} else {
					F->le = L_TICK;
				}
				continue;
			}
			if (F->mode_paliers) {
				F->l_echeance = ajoute(now, dur(fmax(F->f->flotte.palier_duree_s, 0.0)));
				F->le = L_PALIER_ATTENTE;
				continue;
			}
			F->k++;
			F->le = L_PALIER;
			continue;
		case L_DEPART:
			if (F->arret) {
				F->le = L_FIN;
				continue;
			}
			if (now >= F->l_echeance) {
				F->le = L_TICK;
				continue;
			}
			return F->l_echeance;
		case L_TICK:
			if (F->arret) {
				F->le = L_FIN;
				continue;
			}
			if (now >= F->rythme_prochain) {
				rythme_tick(F, now);
				F->le = L_PERMIS;
				continue;
			}
			return F->rythme_prochain;
		case L_PERMIS:
			if (F->arret) {
				F->le = L_FIN;
				continue;
			}
			if (F->nactifs < F->concurrence) {
				fl_plan p = F->plans[F->lances];
				F->lances++;
				rover_lancer(F, &p);
				F->le = L_BOUCLE;
				continue;
			}
			return LOIN; /* réveillé à la fin d'un rover */
		case L_PALIER_ATTENTE:
			if (!F->arret && now < F->l_echeance)
				return F->l_echeance;
			palier_rapport(F);
			if (F->arret) {
				F->le = L_FIN;
				continue;
			}
			F->k++;
			F->le = L_PALIER;
			continue;
		case L_FIN:
			return LOIN;
		}
	}
}

/* ---- garde ---- */

static void garde_tour(flotte *F)
{
	const fl_garde *cfg = &F->f->garde;
	if (!F->has_pid && cfg->has_cible_nom)
		F->has_pid = fl_chercher_pid(cfg->cible_nom.p, cfg->cible_nom.n, &F->pid);
	fl_lecture l;
	fl_lire_proc(secs_f64(mono() - F->garde_t0), F->has_pid, F->pid, &l);
	mh_buf raison;
	mh_buf_init(&raison, 0);
	bool r = fl_garde_observer(&F->garde, &l, &raison);
	fl_lecture_free(&l);
	F->releve_cpu_has = fl_garde_cpu_moyen(&F->garde, &F->releve_cpu);
	F->releve_mem_has = F->garde.has_mem;
	F->releve_mem = F->garde.mem_disponible_pct;
	if (cfg->actif && r) {
		noter_arret(F);
		demander_arret(F, raison.data ? raison.data : "", raison.len);
		F->garde_active = false;
	}
	mh_buf_free(&raison);
	F->garde_prochain = ajoute(mono(), F->garde_periode);
}

/* ---- mesures du processus ---- */

static void mesure_soi(bool *has_rss, double *rss, bool *has_hwm, double *hwm, bool *has_cpu, double *cpu)
{
	*has_rss = *has_hwm = *has_cpu = false;
	FILE *f = fopen("/proc/self/status", "r");
	if (f) {
		char t[8192];
		size_t n = fread(t, 1, sizeof t - 1, f);
		t[n] = 0;
		fclose(f);
		uint64_t k;
		if ((*has_rss = fl_lire_champ_kio(t, "VmRSS:", &k)))
			*rss = (double)k / 1024.0;
		if ((*has_hwm = fl_lire_champ_kio(t, "VmHWM:", &k)))
			*hwm = (double)k / 1024.0;
	}
	f = fopen("/proc/self/stat", "r");
	if (f) {
		char t[4096];
		size_t n = fread(t, 1, sizeof t - 1, f);
		t[n] = 0;
		fclose(f);
		uint64_t tics;
		if ((*has_cpu = fl_lire_pid_stat(t, &tics)))
			*cpu = (double)tics / fl_tics_par_s();
	}
}

/* verifier_descripteurs */
int fl_verifier_descripteurs(uint64_t besoin, fl_rapport *r, mh_buf *err)
{
	struct rlimit rl;
	if (getrlimit(RLIMIT_NOFILE, &rl) != 0) {
		mh_buf_reset(err);
		mh_buf_puts(err, "lecture de la limite de descripteurs (RLIMIT_NOFILE) impossible");
		return -1;
	}
	uint64_t avant = rl.rlim_cur;
	if ((uint64_t)rl.rlim_cur < besoin && rl.rlim_cur < rl.rlim_max) {
		struct rlimit n = {rl.rlim_max, rl.rlim_max};
		if (setrlimit(RLIMIT_NOFILE, &n) == 0)
			rl.rlim_cur = rl.rlim_max;
	}
	r->d_souple_avant = avant;
	r->d_souple = rl.rlim_cur;
	r->d_dur = rl.rlim_max;
	r->d_besoin = besoin;
	if (r->d_souple < besoin) {
		mh_buf_reset(err);
		mh_buf_putf(err,
			    "la flotte demande %llu descripteurs de fichier, la limite est %llu (dure : %llu). Réduisez le "
			    "nombre de rovers ou concurrence_max, ou relevez la limite (ulimit -n %llu, LimitNOFILE= pour un "
			    "service systemd).",
			    (unsigned long long)besoin, (unsigned long long)r->d_souple, (unsigned long long)r->d_dur,
			    (unsigned long long)besoin);
		return -1;
	}
	return 0;
}

static int u64_cmp(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return x < y ? -1 : x > y;
}

static void rapport_free(fl_rapport *r)
{
	free(r->caster);
	free(r->fin);
	free(r->scenarios);
	free(r->paliers);
}

/* executer : 0 et le rapport (à libérer par flotte_free), ou -1 et le message. */
static int executer(const fl_fichier *f, bool accord, flotte *F, fl_rapport *rap, mh_buf *err)
{
	memset(F, 0, sizeof *F);
	memset(rap, 0, sizeof *rap);
	F->f = f;
	F->ep = -1;
	if (fl_valider(f, accord, err))
		return -1;
	uint64_t total = fl_nombre_rovers(f);
	uint64_t conc = f->flotte.has_concurrence ? f->flotte.concurrence_max : total;
	if (conc > total)
		conc = total;
	if (conc < 1)
		conc = 1;
	if (fl_verifier_descripteurs(conc + 64, rap, err))
		return -1;
	F->plans = fl_planifier(f, &F->nplans);
	if (!F->plans) {
		mh_buf_reset(err);
		mh_buf_puts(err, "mémoire insuffisante");
		return -1;
	}
	F->par_id = calloc(F->nplans ? F->nplans : 1, sizeof *F->par_id);
	if (!F->par_id) {
		mh_buf_reset(err);
		mh_buf_puts(err, "mémoire insuffisante");
		return -1;
	}
	F->mode_paliers = f->flotte.npaliers > 0;
	F->paliers = calloc(f->flotte.npaliers + 1, sizeof *F->paliers);
	if (!F->paliers) {
		mh_buf_reset(err);
		mh_buf_puts(err, "mémoire insuffisante");
		return -1;
	}
	for (size_t i = 0; i < f->flotte.npaliers; i++) {
		uint64_t p = f->flotte.paliers[i] < total ? f->flotte.paliers[i] : total;
		if (p > 0)
			F->paliers[F->npaliers++] = p;
	}
	qsort(F->paliers, F->npaliers, sizeof *F->paliers, u64_cmp);
	size_t m = 0;
	for (size_t i = 0; i < F->npaliers; i++)
		if (m == 0 || F->paliers[m - 1] != F->paliers[i])
			F->paliers[m++] = F->paliers[i];
	F->npaliers = m;
	if (F->npaliers == 0)
		F->paliers[F->npaliers++] = total;
	F->ngroupes = f->ngroupes;
	F->groupes = calloc(f->ngroupes ? f->ngroupes : 1, sizeof *F->groupes);
	if (!F->groupes) {
		mh_buf_reset(err);
		mh_buf_puts(err, "mémoire insuffisante");
		return -1;
	}
	for (size_t i = 0; i < f->ngroupes; i++) {
		const fl_groupe *g = &f->groupes[i];
		groupe_resolu *r = &F->groupes[i];
		mh_buf nom;
		mh_buf_init(&nom, 0);
		if (g->has_nom) {
			mh_buf_put(&nom, g->nom.p, g->nom.n);
		} else {
			mh_buf_put(&nom, g->scenario.p, g->scenario.n);
			mh_buf_putf(&nom, "-%zu", i + 1);
		}
		mh_buf_putc(&nom, 0);
		r->nom_n = nom.len ? nom.len - 1 : 0;
		r->nom = mh_buf_steal(&nom, nullptr);
		if (!r->nom) {
			mh_buf_reset(err);
			mh_buf_puts(err, "mémoire insuffisante");
			return -1;
		}
		r->montage = &g->montage;
		r->utilisateur = g->has_utilisateur ? &g->utilisateur : &f->caster.utilisateur;
		r->mot_de_passe = g->has_mot_de_passe ? &g->mot_de_passe : &f->caster.mot_de_passe;
		r->has_gga_hz = g->has_gga_hz;
		r->gga_hz = g->gga_hz;
		r->sol_m = g->sol_m;
	}
	F->echelle = f->flotte.echelle_temps;
	F->duree_max_s = f->flotte.has_duree_max ? f->flotte.duree_max_s : INFINITY;
	F->reconnexion_s = fmax(f->flotte.reconnexion_s, 0.0);
	F->silence = dur(fmax(f->flotte.silence_s, 1.0));
	F->delai = dur(fmax(f->flotte.delai_connexion_s, 0.5));
	F->illimitees = F->mode_paliers;
	F->nmp = F->npaliers;
	F->mp = calloc(F->nmp, sizeof *F->mp);
	if (!F->mp) {
		mh_buf_reset(err);
		mh_buf_puts(err, "mémoire insuffisante");
		return -1;
	}
	bool has_rss0, has_hwm0, has_cpu0;
	double rss0 = 0, hwm0 = 0, cpu0 = 0;
	mesure_soi(&has_rss0, &rss0, &has_hwm0, &hwm0, &has_cpu0, &cpu0);
	{
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		char t[64];
		if (mh_chrono_ser((int64_t)ts.tv_sec, (int32_t)ts.tv_nsec, t)) {
			/* to_rfc3339() : « +00:00 » au lieu de « Z » */
			size_t l = strlen(t);
			if (l > 0 && t[l - 1] == 'Z')
				l--;
			if (l + 7 <= sizeof rap->debut) {
				memcpy(rap->debut, t, l);
				memcpy(rap->debut + l, "+00:00", 7);
			}
		}
	}
	F->t_depart = mono();
	/* garde */
	fl_garde_new(&F->garde, &f->garde, fl_tics_par_s());
	F->garde_active = true;
	F->garde_t0 = mono();
	F->garde_prochain = F->garde_t0;
	{
		double p = f->garde.periode_s;
		p = p < 0.1 ? 0.1 : p > 60.0 ? 60.0 : p;
		F->garde_periode = dur(p);
	}
	F->has_pid = f->garde.has_cible_pid;
	F->pid = f->garde.cible_pid;
	/* détail */
	if (f->flotte.has_detail) {
		F->detail = memchr(f->flotte.detail.p, 0, f->flotte.detail.n) ? nullptr : fopen(f->flotte.detail.p, "w");
		if (!F->detail) {
			int e = memchr(f->flotte.detail.p, 0, f->flotte.detail.n) ? EINVAL : errno;
			mh_buf_reset(err);
			mh_buf_puts(err, "création de ");
			mh_buf_put(err, f->flotte.detail.p, f->flotte.detail.n);
			mh_buf_puts(err, "\n\nCaused by:\n    ");
			if (e == EINVAL)
				mh_buf_puts(err, "file name contained an unexpected NUL byte");
			else
				mh_buf_putf(err, "%s (os error %d)", strerror(e), e);
			return -1;
		}
	}
	fl_agregat_init(&F->global);
	F->ep = epoll_create1(EPOLL_CLOEXEC);
	if (F->ep < 0) {
		mh_buf_reset(err);
		mh_buf_putf(err, "%s (os error %d)", strerror(errno), errno);
		return -1;
	}
	F->concurrence = (size_t)conc;
	F->intervalle = dur(1.0 / f->flotte.connexions_par_s);
	F->rythme_prochain = mono();
	F->le = L_PALIER;
	bool fini = false;
	bool attente_fin = false;
	while (!fini) {
		int64_t now = mono();
		if (F->garde_active && now >= F->garde_prochain) {
			garde_tour(F);
		}
		if (F->arret) {
			/* tous les rovers voient l'arrêt */
			while (F->nactifs > 0)
				rover_avancer(F, F->actifs_v[F->nactifs - 1]);
		}
		/* rovers dont le réveil est échu */
		while (F->ntas > 0 && F->tas[0]->reveil <= mono()) {
			rover *R = F->tas[0];
			tas_retirer(F, R);
			rover_avancer(F, R);
		}
		int64_t l = lanceur_avancer(F);
		if (F->le == L_FIN && !attente_fin) {
			attente_fin = true;
			if (F->mode_paliers && !F->arret) {
				noter_arret(F);
				static const char M[] = "fin des paliers";
				demander_arret(F, M, sizeof M - 1);
				continue;
			}
		}
		if (F->le == L_FIN && (F->nactifs == 0 || F->arret)) {
			if (F->arret && F->nactifs > 0)
				continue;
			fini = true;
			break;
		}
		int64_t prochain = l;
		if (F->garde_active && F->garde_prochain < prochain)
			prochain = F->garde_prochain;
		if (F->ntas > 0 && F->tas[0]->reveil < prochain)
			prochain = F->tas[0]->reveil;
		now = mono();
		int to = -1;
		if (prochain < LOIN) {
			int64_t d = prochain - now;
			if (d <= 0)
				to = 0;
			else {
				int64_t ms = (d + 999999) / 1000000;
				to = ms > 60000 ? 60000 : (int)ms;
			}
		}
		struct epoll_event ev[256];
		int n = epoll_wait(F->ep, ev, 256, to);
		for (int i = 0; i < n; i++) {
			uint64_t id = ev[i].data.u64;
			rover *R = id < F->nplans ? F->par_id[id] : nullptr;
			if (!R)
				continue;
			tas_retirer(F, R);
			rover_avancer(F, R);
		}
	}
	/* rapport */
	bool has_rss, has_hwm, has_cpu;
	double rss = 0, hwm = 0, cpu1 = 0;
	mesure_soi(&has_rss, &rss, &has_hwm, &hwm, &has_cpu, &cpu1);
	double duree_s = secs_f64(mono() - F->t_depart);
	mh_buf c;
	mh_buf_init(&c, 0);
	mh_buf_put(&c, f->caster.hote.p, f->caster.hote.n);
	mh_buf_putf(&c, ":%u", f->caster.port);
	mh_buf_putc(&c, 0);
	rap->caster = mh_buf_steal(&c, nullptr);
	rap->duree_s = duree_s;
	rap->echelle_temps = f->flotte.echelle_temps;
	const char *fin = F->raison ? F->raison : "normale : toutes les séances sont finies";
	rap->fin = strdup(fin);
	rap->arret_securite = F->raison && !strncmp(F->raison, "arrêt de sécurité", strlen("arrêt de sécurité"));
	rap->rovers_prevus = total;
	rap->rovers_lances = F->lances;
	rap->connectes_max = F->actifs_max;
	rap->connectes_a_l_arret = F->a_l_arret_note ? F->actifs_a_l_arret : F->actifs;
	rap->has_rss_fin = has_rss;
	rap->rss_fin_mo = rss;
	rap->has_rss_max = has_hwm;
	rap->rss_max_mo = hwm;
	rap->has_cpu_s = has_cpu && has_cpu0;
	rap->cpu_s = cpu1 - cpu0;
	rap->has_cpu_moyen = rap->has_cpu_s;
	rap->cpu_moyen_pct = 100.0 * rap->cpu_s / fmax(duree_s, 1e-3);
	rap->has_kio = has_hwm && has_rss0 && F->actifs_max > 0;
	rap->kio_par_rover = fmax(hwm - rss0, 0.0) * 1024.0 / (double)F->actifs_max;
	rap->global = &F->global;
	rap->scenarios = calloc(MH_SC_NB, sizeof *rap->scenarios);
	if (rap->scenarios) {
		/* BTreeMap<String, _> : noms triés */
		int ordre[MH_SC_NB];
		int no = 0;
		for (int i = 0; i < MH_SC_NB; i++)
			if (F->par_scenario[i].a)
				ordre[no++] = i;
		for (int i = 1; i < no; i++)
			for (int j = i; j > 0 && strcmp(mh_scenario_nom((mh_scenario)ordre[j - 1]),
							 mh_scenario_nom((mh_scenario)ordre[j])) > 0;
			     j--) {
				int t = ordre[j];
				ordre[j] = ordre[j - 1];
				ordre[j - 1] = t;
			}
		for (int i = 0; i < no; i++)
			rap->scenarios[rap->nscenarios++] = F->par_scenario[ordre[i]];
	}
	rap->paliers = F->rapports_paliers;
	rap->npaliers = F->nrp;
	F->rapports_paliers = nullptr;
	if (F->detail) {
		fclose(F->detail);
		F->detail = nullptr;
	}
	if (!rap->caster || !rap->fin || !rap->scenarios || F->oom || F->global.oom) {
		mh_buf_reset(err);
		mh_buf_puts(err, "mémoire insuffisante");
		return -1;
	}
	return 0;
}

static void flotte_free(flotte *F)
{
	while (F->nactifs > 0) {
		rover *R = F->actifs_v[F->nactifs - 1];
		fermer(F, R);
		ouverture_finie(R);
		mh_buf_free(&R->gga_buf);
		F->nactifs--;
		free(R);
	}
	free(F->actifs_v);
	free(F->par_id);
	free(F->tas);
	free(F->plans);
	free(F->paliers);
	for (size_t i = 0; i < F->ngroupes; i++)
		free(F->groupes ? F->groupes[i].nom : nullptr);
	free(F->groupes);
	free(F->mp);
	free(F->raison);
	free(F->rapports_paliers);
	fl_garde_free(&F->garde);
	fl_agregat_free(&F->global);
	for (int i = 0; i < MH_SC_NB; i++)
		if (F->par_scenario[i].a) {
			fl_agregat_free(F->par_scenario[i].a);
			free(F->par_scenario[i].a);
		}
	if (F->detail)
		fclose(F->detail);
	if (F->ep >= 0)
		close(F->ep);
}

static int ecrire(const char *chemin, const char *d, size_t n, mh_buf *err)
{
	FILE *f = fopen(chemin, "wb");
	int e = 0;
	if (!f)
		e = errno;
	else {
		if (n && fwrite(d, 1, n, f) != n)
			e = errno ? errno : EIO;
		if (fclose(f) != 0 && !e)
			e = errno;
	}
	if (e) {
		mh_buf_reset(err);
		mh_buf_putf(err, "écriture de %s\n\nCaused by:\n    %s (os error %d)", chemin, strerror(e), e);
		return -1;
	}
	return 0;
}

int mh_sim_flotte(int na, char **a, int *code, mh_buf *err)
{
	*code = 0;
	if (na < 1) {
		mh_buf_reset(err);
		mh_buf_puts(err, "usage : gnss-sim flotte <fichier.toml|.json> [--max-cpu P] [--fenetre-cpu S] [--max-mem P] "
				 "[--cible-pid N | --cible-nom NOM] [--cible-rss-max-mo N] [--cible-cpu-max P] [--sans-garde] "
				 "[--echelle X] [--duree-max S] [--connexions-par-s N] [--rapport PRÉFIXE] [--detail FICHIER] "
				 "[--accord-proprietaire]");
		return -1;
	}
	fl_fichier f;
	fl_fichier_init(&f);
	if (fl_lire(a[0], &f, err)) {
		fl_fichier_free(&f);
		return -1;
	}
	bool accord = false;
	if (fl_appliquer_options(&f, na - 1, a + 1, &accord, err)) {
		fl_fichier_free(&f);
		return -1;
	}
	mh_buf pre;
	mh_buf_init(&pre, 0);
	if (f.flotte.has_rapport)
		mh_buf_put(&pre, f.flotte.rapport.p, f.flotte.rapport.n);
	else
		mh_buf_puts(&pre, "rapport-flotte");
	mh_buf_putc(&pre, 0);
	{
		mh_buf l;
		mh_buf_init(&l, 0);
		mh_buf_putf(&l, "flotte : %llu rovers vers ", (unsigned long long)fl_nombre_rovers(&f));
		mh_buf_put(&l, f.caster.hote.p, f.caster.hote.n);
		mh_buf_putf(&l, ":%u (temps ×", f.caster.port);
		mh_f64_display(f.flotte.echelle_temps, &l);
		mh_buf_puts(&l, ", ");
		mh_f64_display(f.flotte.connexions_par_s, &l);
		mh_buf_puts(&l, " connexions/s)\n");
		fwrite(l.data ? l.data : "", 1, l.len, stderr);
		mh_buf_free(&l);
	}
	flotte F;
	fl_rapport r;
	int rc = executer(&f, accord, &F, &r, err);
	if (rc == 0) {
		mh_buf j, md;
		mh_buf_init(&j, 0);
		mh_buf_init(&md, 0);
		char *p = pre.data;
		char cj[4200], cm[4200];
		snprintf(cj, sizeof cj, "%s.json", p ? p : "");
		snprintf(cm, sizeof cm, "%s.md", p ? p : "");
		if (fl_rapport_json(&r, &j) != 0) {
			mh_buf_reset(err);
			mh_buf_puts(err, "mémoire insuffisante");
			rc = -1;
		} else {
			fl_rapport_markdown(&r, &md);
			rc = ecrire(cj, j.data, j.len, err);
			if (rc == 0)
				rc = ecrire(cm, md.data, md.len, err);
		}
		if (rc == 0) {
			fwrite(md.data ? md.data : "", 1, md.len, stdout);
			fputc('\n', stdout);
			fflush(stdout);
			fprintf(stderr, "rapport : %s.json, %s.md\n", p ? p : "", p ? p : "");
			*code = r.arret_securite ? FL_CODE_ARRET_SECURITE : 0;
		}
		mh_buf_free(&j);
		mh_buf_free(&md);
	}
	rapport_free(&r);
	flotte_free(&F);
	mh_buf_free(&pre);
	fl_fichier_free(&f);
	return rc;
}

int mh_sim_rover_seul(const char *hote, uint16_t port, const char *montage, double lat, double lon, double secs,
		      int scenario, mh_buf *err)
{
	fl_fichier f;
	fl_fichier_init(&f);
	int rc = -1;
	const char *ua = getenv("GNSS_SIM_UA");
	f.caster.port = port;
	f.flotte.has_duree_max = true;
	f.flotte.duree_max_s = secs;
	f.garde.actif = false;
	f.groupes = calloc(1, sizeof *f.groupes);
	if (!f.groupes)
		goto oom;
	f.ngroupes = f.capg = 1;
	fl_groupe *g = &f.groupes[0];
	g->nombre = 1;
	g->centre[0] = lat;
	g->centre[1] = lon;
	g->sol_m = 100.0;
	const char *sn = mh_scenario_nom((mh_scenario)scenario);
	if (!(f.caster.hote.p = strdup(hote)) || !(f.caster.utilisateur.p = strdup("centipede")) ||
	    !(f.caster.mot_de_passe.p = strdup("centipede")) || !(g->scenario.p = strdup(sn)) ||
	    !(g->montage.p = strdup(montage)))
		goto oom;
	f.caster.hote.n = strlen(hote);
	f.caster.utilisateur.n = f.caster.mot_de_passe.n = 9;
	g->scenario.n = strlen(sn);
	g->montage.n = strlen(montage);
	if (ua) {
		f.caster.has_agent = true;
		if (!(f.caster.agent.p = strdup(ua)))
			goto oom;
		f.caster.agent.n = strlen(ua);
	}
	{
		flotte F;
		fl_rapport r;
		rc = executer(&f, true, &F, &r, err);
		if (rc == 0) {
			mh_buf l;
			mh_buf_init(&l, 0);
			mh_buf_putf(&l, "rover %s (%s) : %llu octets reçus en ", montage, sn,
				    (unsigned long long)r.global->octets);
			if (isnan(r.duree_s))
				mh_buf_puts(&l, "NaN");
			else
				mh_buf_putf(&l, "%.0f", r.duree_s);
			mh_buf_putf(&l, " s ; %llu bascules de base, %llu reconnexions, erreurs {",
				    (unsigned long long)r.global->changements_base, (unsigned long long)r.global->reconnexions);
			for (size_t i = 0; i < r.global->nerreurs; i++) {
				mh_buf_puts(&l, i ? ", " : "");
				fl_str_debug(r.global->erreurs[i].cle, strlen(r.global->erreurs[i].cle), &l);
				mh_buf_putf(&l, ": %llu", (unsigned long long)r.global->erreurs[i].n);
			}
			mh_buf_puts(&l, "}\n");
			fwrite(l.data ? l.data : "", 1, l.len, stdout);
			fflush(stdout);
			mh_buf_free(&l);
			if (r.global->octets == 0) {
				mh_buf_reset(err);
				mh_buf_puts(err, "aucune correction reçue");
				rc = -1;
			}
		}
		rapport_free(&r);
		flotte_free(&F);
	}
	fl_fichier_free(&f);
	return rc;
oom:
	fl_fichier_free(&f);
	mh_buf_reset(err);
	mh_buf_puts(err, "mémoire insuffisante");
	return -1;
}
