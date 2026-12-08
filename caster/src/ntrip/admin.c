// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Administration (étape 7) : les pages `GET /adm/api/v1/*`, un seul aiguillage ; contrôle d'accès
// par l'en-tête Authorization, celui de l'API JSON (admin_controler, src/ntrip/api.c) :
// - `metrics` : page des métriques (docs/contrats/metrics.md), clé `metrics: true` ; le texte est
//   écrit par src/admin/metriques.c, l'état instantané et les compteurs sont relevés ici ;
// - `virtual` : état des points de montage virtuels (docs/contrats/admin-api.md § 6), clé
//   `virtual_api: true` ; relevé par src/ntrip/virtuels.c, JSON écrit par src/admin/virtuels.c.
// Une page éteinte laisse la requête suivre son chemin d'avant (point de montage inconnu). Chaque
// refus (401, 404, 503) est compté par code dans les métriques, quelle que soit la page.

#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <event2/buffer.h>
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "admin/metriques.h"
#include "journal/journal.h"
#include "ntrip/interne.h"
#include "stats/clickhouse.h"

static_assert((int)EVENEMENTS_ALERTES == (int)MX_ALERTES, "alertes : même liste que src/admin/metriques.c");

// Pages de l'administration : chemin, clé qui l'allume, corps, type du contenu.
struct page_adm {
	const char *chemin;
	bool (*allumee)(const struct caster_config *cfg);
	bool (*ecrire)(struct service *s, char **corps, size_t *n);
	const char *type;
};

[[nodiscard]] static bool metriques_allumee(const struct caster_config *cfg)
{
	return cfg->metrics;
}

[[nodiscard]] static bool virtuels_allumee(const struct caster_config *cfg)
{
	return cfg->virtual_api;
}

static const struct page_adm PAGES[] = {
	{"adm/api/v1/metrics", metriques_allumee, admin_metriques, "text/plain; version=0.0.4; charset=utf-8"},
	{"adm/api/v1/virtual", virtuels_allumee, virtuels_page, "application/json"},
};

// Réponse courte (en-têtes seuls) puis fermeture ; comptée par code.
void admin_repondre(struct connexion *c, int code, bool defi)
{
	char d[REPONSE_DATE_MAX];
	char t[512];
	reponse_date(time(nullptr), d, sizeof d);
	size_t n = reponse_adm_erreur(code, defi, d, t, sizeof t);
	metriques_erreur_http(&c->service->metriques, code);
	if (evbuffer_add(bufferevent_get_output(c->bev), t, n) != 0) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
	}
	connexion_terminer(c);
}

[[nodiscard]] static uint64_t ajout(uint64_t a, uint64_t b)
{
	uint64_t r = a + b;
	return r < a ? UINT64_MAX : r;
}

// Type d'une connexion (contrat § 4.1).
[[nodiscard]] static enum metriques_type type_de(const struct connexion *c)
{
	if (c->vbs != nullptr) {
		return MX_VBS;
	}
	if (c->src != nullptr) {
		return MX_SOURCE;
	}
	if (c->flux_rover) {
		return MX_CLIENT;
	}
	return c->adm ? MX_ADM : MX_AUTRE;
}

// État instantané : un passage sur les connexions, un sur les bases. `montages` : faux si la
// mémoire manque.
[[nodiscard]] static bool remplir(struct service *s, struct metriques_etat *e)
{
	*e = (struct metriques_etat){0};
	int64_t maintenant = service_millisecondes();
	e->uptime_s = (maintenant - s->debut_ms) / 1000;
	e->debut_unix = (int64_t)s->debut_unix;
	for (const struct connexion *c = s->connexions; c != nullptr; c = c->suivante) {
		enum metriques_type t = type_de(c);
		e->ouvertes[t]++;
		switch (t) {
		case MX_SOURCE:
			e->recus_source = ajout(e->recus_source, c->octets);
			break;
		case MX_CLIENT:
			e->envoyes_client = ajout(e->envoyes_client, c->octets);
			if (c->virtuel) {
				if (c->vbs_sortante != nullptr) {
					e->virtuels_vbs++;
				} else if (c->abonnement != nullptr) {
					e->virtuels_base++;
				} else {
					e->virtuels_attente++;
				}
			}
			break;
		case MX_VBS:
			e->recus_vbs = ajout(e->recus_vbs, c->vbs->recus);
			e->envoyes_vbs = ajout(e->envoyes_vbs, c->vbs->envoyes);
			break;
		default:
			break;
		}
	}
	e->vbs_sortantes = s->nb_vbs_sortantes;
	e->bans_suivis = s->bans.nb;
	e->quotas_suivis = s->quotas.nb_entrees;
	e->max_clients = s->max_clients;
	e->rechargements = s->revision;
	e->revision_hub = apipb_revision_hub(s, &e->modifie_localement);
	evenements_compteurs(s, e);
	wasm_compteurs(s, e);
	evenements_gelf_compteurs(s, &e->gelf_envoyes, &e->gelf_jetes);
	struct clickhouse_compteurs ch;
	evenements_clickhouse(s, &e->ch_actif, &ch);
	e->ch_joignable = ch.joignable;
	e->ch_file = ch.file;
	e->ch_inseres = ch.inseres;
	e->ch_jetes = ch.jetes;
	e->ch_echecs = ch.echecs;
	e->ch_abandons = ch.abandons;
	e->ch_partitions = ch.partitions_jetees;
	if (s->nb_bases == 0) {
		return true;
	}
	e->montages = calloc(s->nb_bases, sizeof *e->montages);
	if (e->montages == nullptr) {
		return false;
	}
	time_t secondes = service_secondes();
	for (size_t k = 0; k < s->nb_cases_bases; k++) {
		for (const struct base_vivante *b = s->bases[k]; b != nullptr && e->nb_montages < s->nb_bases;
		     b = b->suivante_hachage) {
			e->montages[e->nb_montages++] = (struct metriques_montage){
				.nom = b->mountpoint,
				.clients = b->nb_abonnes,
				.paquets = b->paquets,
				.octets = b->octets,
				.age_s = b->paquets == 0 ? -1 : (int64_t)(secondes - b->dernier_paquet),
			};
		}
	}
	return true;
}

[[nodiscard]] bool admin_metriques(struct service *s, char **corps, size_t *n)
{
	*corps = nullptr;
	*n = 0;
	struct metriques_etat e;
	bool ok = remplir(s, &e) && metriques_ecrire(&e, &s->metriques, corps, n);
	free(e.montages);
	return ok;
}

// `extra` : le corps lui-même (même adresse que `corps`, sans const).
static void liberer_corps(const void *corps, size_t n, void *extra)
{
	(void)corps;
	(void)n;
	free(extra);
}

[[nodiscard]] bool admin_confier(struct evbuffer *sortie, char *corps, size_t n)
{
	if (n == 0) {
		free(corps);
		return true;
	}
	// Par référence (relecture du 03/12/2026) : une copie par evbuffer_add doublait la mémoire
	// de la réponse (8 Mio au plus) le temps de l'envoi. libevent n'appelle pas `liberer_corps`
	// quand l'ajout échoue : libéré ici.
	if (evbuffer_add_reference(sortie, corps, n, liberer_corps, corps) != 0) {
		free(corps);
		return false;
	}
	return true;
}

void admin_envoyer(struct connexion *c, const char *type, char *corps, size_t n)
{
	struct service *s = c->service;
	char d[REPONSE_DATE_MAX];
	char t[512];
	reponse_date(time(nullptr), d, sizeof d);
	size_t lt = reponse_adm_tete(type, d, n, t, sizeof t);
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
	connexion_terminer(c);
}

static void servir(struct connexion *c, const struct page_adm *p)
{
	struct service *s = c->service;
	c->adm = true;
	char *corps;
	size_t n;
	if (!p->ecrire(s, &corps, &n)) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		admin_repondre(c, 503, false);
		return;
	}
	admin_envoyer(c, p->type, corps, n);
}

[[nodiscard]] bool admin_get(struct connexion *c, const char *chemin)
{
	struct service *s = c->service;
	const struct page_adm *p = nullptr;
	for (size_t k = 0; k < sizeof PAGES / sizeof PAGES[0]; k++) {
		if (strcmp(chemin, PAGES[k].chemin) == 0) {
			p = &PAGES[k];
			break;
		}
	}
	if (p == nullptr || !p->allumee(&s->cfg)) {
		return false; // autre chemin, ou page éteinte : rien ne change (metrics.md § 1, admin-api.md § 6.1)
	}
	if (c->no_adm) {
		admin_repondre(c, 404, false);
		return true;
	}
	bool defi;
	int code = admin_controler(c, &defi);
	if (code != 0) {
		admin_repondre(c, code, defi);
		return true;
	}
	servir(c, p);
	return true;
}

void admin_noter_fin(struct connexion *c)
{
	struct service *s = c->service;
	enum metriques_type t = type_de(c);
	const char *raison = s->arret ? "arret" : c->raison_fin;
	switch (t) {
	case MX_SOURCE:
		metriques_fin(&s->metriques, t, raison, c->octets, 0);
		break;
	case MX_CLIENT:
		metriques_fin(&s->metriques, t, raison, 0, c->octets);
		break;
	case MX_VBS:
		metriques_fin(&s->metriques, t, nullptr, c->vbs->recus, c->vbs->envoyes);
		break;
	default:
		metriques_fin(&s->metriques, t, nullptr, 0, 0);
		break;
	}
}
