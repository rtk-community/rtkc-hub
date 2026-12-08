// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Historique des connexions en CSV, branché au service (docs/extensions/historique-gelf.md § 1).
// Sans `history_csv`, s->histo est nul et chaque fonction ne fait rien : aucune allocation, aucun
// fichier, aucune ligne de journal de plus. Une erreur (fichier, mémoire) fait perdre la ligne,
// comptée (caster_history_errors_total) ; le service NTRIP continue.

#define _POSIX_C_SOURCE 200809L

#include <event2/event.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "admin/historique.h"
#include "commun/fichier.h"
#include "evt/evt.h"
#include "journal/journal.h"
#include "ntrip/interne.h"

enum {
	MINUTERIE_S = 60, // changement de jour vu au plus une minute après minuit
	MIO = 1024 * 1024,
	AVIS_S = 60,      // une ligne WARNING par minute au plus pour les lignes perdues
};

struct historique_service {
	struct historique h;
	int64_t plafond;                       // octets (history_max_mb) ; 0 : pas de plafond
	struct event *minuterie;
	char jour_vu[HISTORIQUE_JOUR_TAILLE]; // jour du dernier effacement
	time_t dernier_avis;                   // horloge monotone (service_secondes)
	uint64_t perdues_avis;                 // lignes perdues depuis la dernière ligne WARNING
};

[[nodiscard]] static int64_t unix_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_REALTIME, &t) != 0) {
		return 0;
	}
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void plafonner(struct historique_service *v);

static void effacer_vieux(struct historique_service *v, time_t maintenant)
{
	historique_jour(maintenant, 0, v->jour_vu);
	if (v->h.retention <= 0) {
		plafonner(v);
		return;
	}
	size_t echecs;
	bool douteuse;
	size_t n = historique_effacer(v->h.chemin, maintenant, v->h.retention, &echecs, &douteuse);
	if (douteuse) {
		journal_ecrire(NIVEAU_WARNING,
			       "History: no file dated within the last %d days, clock may be wrong: old files not removed",
			       HISTORIQUE_GARDE_JOURS);
	}
	if (n > 0) {
		journal_ecrire(NIVEAU_INFO, "History: %zu file(s) older than %lld days removed", n,
			       (long long)v->h.retention);
	}
	if (echecs > 0) {
		journal_ecrire(NIVEAU_WARNING, "History: %zu old file(s) could not be removed", echecs);
	}
	plafonner(v);
}

// Plafond de taille (history_max_mb), après l'effacement par âge ; indépendant de l'horloge.
static void plafonner(struct historique_service *v)
{
	if (v->plafond <= 0) {
		return;
	}
	size_t echecs;
	size_t n = historique_plafonner(v->h.chemin, v->h.retention > 0 ? v->jour_vu : nullptr, v->plafond, &echecs);
	if (n > 0) {
		journal_ecrire(NIVEAU_INFO, "History: %zu oldest file(s) removed, total size above %lld MiB", n,
			       (long long)(v->plafond / MIO));
	}
	if (echecs > 0) {
		journal_ecrire(NIVEAU_WARNING, "History: %zu file(s) over the size cap could not be removed", echecs);
	}
}

static void minuterie_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct historique_service *v = ((struct service *)arg)->histo;
	time_t t = time(nullptr);
	char jour[HISTORIQUE_JOUR_TAILLE];
	historique_jour(t, 0, jour);
	if (strcmp(jour, v->jour_vu) != 0) {
		if (v->h.retention > 0) {
			historique_clore(&v->h); // fichier de la veille fermé ; celui du jour ouvert à la ligne suivante
		}
		effacer_vieux(v, t);
	}
}

static void perdue(struct service *s, const char *raison)
{
	struct historique_service *v = s->histo;
	s->metriques.historique_erreurs++;
	v->perdues_avis++;
	time_t t = service_secondes();
	if (v->dernier_avis == 0 || t - v->dernier_avis >= AVIS_S) {
		journal_ecrire(NIVEAU_WARNING, "History: %llu line(s) lost (%s)", (unsigned long long)v->perdues_avis,
			       raison);
		v->dernier_avis = t;
		v->perdues_avis = 0;
	}
}

void historique_arreter(struct service *s)
{
	struct historique_service *v = s->histo;
	if (v == nullptr) {
		return;
	}
	if (v->minuterie != nullptr) {
		event_free(v->minuterie);
	}
	historique_fermer(&v->h);
	free(v);
	s->histo = nullptr;
}

void historique_regler(struct service *s)
{
	const struct caster_config *cfg = &s->cfg;
	if (cfg->history_csv == nullptr) {
		if (s->histo != nullptr) {
			journal_ecrire(NIVEAU_INFO, "History: stopped");
			historique_arreter(s);
		}
		return;
	}
	char *chemin = fichier_chemin(s->chemin_config, cfg->history_csv);
	if (chemin == nullptr) {
		journal_ecrire(NIVEAU_ERR, "History: out of memory, settings unchanged");
		return;
	}
	if (s->histo != nullptr && strcmp(s->histo->h.chemin, chemin) == 0 &&
	    s->histo->h.retention == cfg->history_retention_days && s->histo->plafond == cfg->history_max_mb * MIO) {
		free(chemin);
		return;
	}
	historique_arreter(s);
	struct historique_service *v = calloc(1, sizeof *v);
	bool ok = v != nullptr && historique_init(&v->h, chemin, cfg->history_retention_days);
	free(chemin);
	if (ok) {
		v->plafond = cfg->history_max_mb * MIO; // ≤ 1 048 576 Mio : pas de débordement
		v->minuterie = event_new(s->base, -1, EV_PERSIST, minuterie_cb, s);
		struct timeval tv = {.tv_sec = MINUTERIE_S};
		ok = v->minuterie != nullptr && event_add(v->minuterie, &tv) == 0;
	}
	if (!ok) {
		journal_ecrire(NIVEAU_ERR, "History: out of memory, connection history disabled");
		if (v != nullptr) {
			if (v->minuterie != nullptr) {
				event_free(v->minuterie);
			}
			historique_fermer(&v->h);
			free(v);
		}
		return;
	}
	s->histo = v;
	if (v->h.retention > 0) {
		journal_ecrire(NIVEAU_INFO, "History: connections written to %s, one file per day, kept %lld days",
			       v->h.chemin, (long long)v->h.retention);
	} else {
		journal_ecrire(NIVEAU_INFO, "History: connections written to %s", v->h.chemin);
	}
	time_t t = time(nullptr);
	effacer_vieux(v, t);
	// Fichier ouvert tout de suite (en-tête compris), pour qu'une erreur se voie au démarrage.
	struct erreur err;
	if (!historique_ecrire(&v->h, "", 0, v->jour_vu, &err)) {
		journal_ecrire(NIVEAU_WARNING, "History: can't open the file (%s), lines lost until it can be written",
			       err.texte);
	}
}

[[nodiscard]] static struct historique_session *session(struct connexion *c)
{
	if (c->service->histo == nullptr) {
		return nullptr;
	}
	if (c->histo == nullptr) {
		c->histo = calloc(1, sizeof *c->histo);
		if (c->histo == nullptr) {
			perdue(c->service, "out of memory");
		}
	}
	return c->histo;
}

static void debut(struct connexion *c, const char *montage, bool rover)
{
	struct historique_session *h = session(c);
	if (h == nullptr) {
		return;
	}
	h->rover = rover;
	h->debut_unix_ms = unix_ms();
	h->debut_ms = service_millisecondes();
	if (montage != nullptr) {
		free(h->montage);
		h->montage = strdup(montage); // nullptr (mémoire) : champ vide
	}
}

void historique_rover_debut(struct connexion *c, const char *montage)
{
	debut(c, montage, true);
}

void historique_source_debut(struct connexion *c, const char *montage)
{
	debut(c, montage, false);
}

void historique_relais_debut(struct connexion *c, const char *montage, const char *amont)
{
	debut(c, montage, false);
	struct historique_session *h = c->histo;
	if (h == nullptr) {
		return;
	}
	h->relais = true;
	free(h->base);
	h->base = amont != nullptr ? strdup(amont) : nullptr; // nullptr (mémoire) : champ vide
}

void historique_compte_source(struct connexion *c, const char *nom, size_t n)
{
	struct historique_session *h = session(c);
	if (h != nullptr && nom != nullptr) {
		free(h->compte);
		h->compte = strndup(nom, n);
	}
}

void historique_base(struct connexion *c, const struct base_vivante *b)
{
	struct historique_session *h = c->histo;
	if (h == nullptr || !h->rover || c->service->histo == nullptr) {
		return;
	}
	char *nom = strdup(b->mountpoint);
	if (nom == nullptr) {
		return; // base d'avant gardée
	}
	free(h->base);
	h->base = nom;
}

static void ecrire(struct connexion *c, uint64_t recus, uint64_t envoyes, const char *compte)
{
	struct service *s = c->service;
	struct historique_session *h = c->histo;
	if (s->histo == nullptr || h == nullptr || h->ecrite) {
		return;
	}
	h->ecrite = true;
	char ip[ADRESSE_TEXTE_MAX];
	evt_adresse_texte(&c->client, ip, sizeof ip);
	int64_t duree = service_millisecondes() - h->debut_ms;
	struct historique_ligne l = {
		.debut_ms = h->debut_unix_ms,
		.fin_ms = unix_ms(),
		.duree_ms = duree > 0 ? duree : 0,
		.role = h->rover ? "rover" : (h->relais ? "relais" : "source"),
		.connexion = c->id,
		.montage = h->montage,
		.base = h->base,
		.utilisateur = compte,
		.adresse = ip,
		.recus = recus,
		.envoyes = envoyes,
		.raison = s->arret ? "arret" : (c->raison_fin != nullptr ? c->raison_fin : "autre"),
	};
	char ligne[HISTORIQUE_LIGNE_MAX];
	size_t n;
	if (!historique_formater(&l, ligne, sizeof ligne, &n)) {
		perdue(s, "line too long");
		return;
	}
	char jour[HISTORIQUE_JOUR_TAILLE];
	historique_jour(time(nullptr), 0, jour);
	struct erreur err;
	if (historique_ecrire(&s->histo->h, ligne, n, jour, &err)) {
		s->metriques.historique_lignes++;
	} else {
		perdue(s, err.texte);
	}
}

void historique_rover_fin(struct connexion *c)
{
	if (c->histo != nullptr && c->histo->rover) {
		ecrire(c, c->histo->recus, c->octets, c->compte);
	}
}

void historique_source_fin(struct connexion *c)
{
	if (c->histo != nullptr && !c->histo->rover) {
		ecrire(c, c->octets, 0, c->histo->compte);
	}
}

void historique_liberer(struct connexion *c)
{
	struct historique_session *h = c->histo;
	if (h == nullptr) {
		return;
	}
	free(h->montage);
	free(h->base);
	free(h->compte);
	free(h);
	c->histo = nullptr;
}
