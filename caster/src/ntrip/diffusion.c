// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Bases vivantes (une source connectée par point de montage) et relais de leurs paquets vers
// les rovers abonnés, avec la file bornée par rover (docs/contrats/ntrip.md § 2.2, sondes p6, p20).

#define _POSIX_C_SOURCE 200809L

#include <event2/buffer.h>
#include <stdlib.h>
#include <stdckdint.h>
#include <string.h>

#include "journal/journal.h"
#include "ntrip/interne.h"
#include "rtcm/msm.h"

[[nodiscard]] static size_t case_de(const struct service *s, const char *m)
{
	uint64_t h = 1469598103934665603ULL;
	for (; *m != '\0'; m++) {
		h = (h ^ (unsigned char)*m) * 1099511628211ULL;
	}
	return (size_t)(h % s->nb_cases_bases);
}

[[nodiscard]] struct base_vivante *base_chercher(struct service *s, const char *mountpoint)
{
	struct base_vivante *b = s->bases[case_de(s, mountpoint)];
	while (b != nullptr && strcmp(b->mountpoint, mountpoint) != 0) {
		b = b->suivante_hachage;
	}
	return b;
}

[[nodiscard]] struct base_vivante *base_creer(struct service *s, const char *mountpoint, struct connexion *source)
{
	struct base_vivante *b = calloc(1, sizeof *b);
	if (b == nullptr) {
		return nullptr;
	}
	b->mountpoint = strdup(mountpoint);
	size_t l = strlen(mountpoint);
	size_t t;
	b->nom = ckd_mul(&t, l, (size_t)4) || ckd_add(&t, t, (size_t)1) ? nullptr : malloc(t);
	if (b->mountpoint == nullptr || b->nom == nullptr) {
		free(b->mountpoint);
		free(b->nom);
		free(b);
		return nullptr;
	}
	journal_echapper(mountpoint, l, b->nom, t);
	b->source = source;
	b->arret_urgence = apipb_arret_urgence(s, mountpoint); // tient après un redémarrage (api_pb.c)
	size_t k = case_de(s, mountpoint);
	b->suivante_hachage = s->bases[k];
	s->bases[k] = b;
	s->nb_bases++;
	s->serie_sources++;
	near_invalider(s);
	table_servie_oublier(s); // une base de plus à lister
	journal_ecrire(NIVEAU_INFO, "%s livesource %s created RUNNING", source->prefixe, b->nom);
	return b;
}

[[nodiscard]] struct base_vivante *base_creer_vbs(const char *nom, const char *nom_rtcm, struct connexion *source)
{
	struct base_vivante *b = calloc(1, sizeof *b);
	if (b == nullptr) {
		return nullptr;
	}
	b->mountpoint = strdup(nom);
	b->nom = strdup(nom);
	b->nom_rtcm = strdup(nom_rtcm);
	if (b->mountpoint == nullptr || b->nom == nullptr || b->nom_rtcm == nullptr) {
		free(b->mountpoint);
		free(b->nom);
		free(b->nom_rtcm);
		free(b);
		return nullptr;
	}
	b->vbs = true;
	b->source = source;
	return b;
}

void base_retirer(struct service *s, struct base_vivante *b)
{
	struct base_vivante **p = &s->bases[case_de(s, b->mountpoint)];
	while (*p != nullptr && *p != b) {
		p = &(*p)->suivante_hachage;
	}
	if (!b->vbs && *p == b) {
		*p = b->suivante_hachage;
		s->nb_bases--;
		s->serie_sources++;
		near_invalider(s);
		table_servie_oublier(s); // une base de moins à lister (une base VBS n'y est jamais)
	}
	// Ordre du journal de l'actuel : abonnés coupés, puis la base (sonde p20). Un rover d'un point
	// de montage virtuel n'est pas coupé : une autre base lui est choisie une fois celle-ci partie.
	size_t coupes = 0;
	struct connexion *attente = nullptr;
	while (b->abonnes != nullptr) {
		struct connexion *r = b->abonnes;
		base_desabonner(r);
		if (b->vbs && s->arret) {
			// Arrêt : la connexion sortante qui porte cette base est fermée avant son rover
			// (liste des connexions) ; le rover n'en garde pas l'adresse (vbs_lacher la relirait).
			r->vbs_sortante = nullptr;
		}
		if (r->virtuel && !s->arret) {
			r->near_attente = attente;
			attente = r;
			continue;
		}
		coupes++;
		if (!s->arret) {
			journal_ecrire(NIVEAU_INFO, "%s dropping due to closed source", r->prefixe);
			fin_raison(r, "source_partie");
			connexion_terminer(r);
		}
	}
	if (b->source != nullptr) {
		if (!s->arret) {
			journal_ecrire(NIVEAU_INFO, "%s Unregistered livesource %s type %s", b->source->prefixe, b->nom,
				       b->vbs ? "FETCHED" : "DIRECT");
		}
		if (!b->vbs) {
			evenements_source_down(b->source, b->mountpoint, coupes);
			historique_source_fin(b->source);
		}
		b->source->base = nullptr;
	}
	while (attente != nullptr) {
		struct connexion *r = attente;
		attente = r->near_attente;
		r->near_attente = nullptr;
		near_base_partie(r, b->nom);
	}
	free(b->mountpoint);
	free(b->nom);
	free(b->nom_rtcm);
	free(b->types);
	free(b);
}

[[nodiscard]] size_t base_arreter(struct service *s, struct base_vivante *b)
{
	b->arret_urgence = true;
	near_invalider(s);       // plus candidate NEAR (near_exclusion)
	table_servie_oublier(s); // plus listée comme vivante dans la sourcetable servie
	// Même ordre que base_retirer : abonnés détachés d'abord, puis les rovers des points de montage
	// virtuels envoyés vers une autre base (la base arrêtée n'est plus dans l'index).
	size_t coupes = 0;
	struct connexion *attente = nullptr;
	while (b->abonnes != nullptr) {
		struct connexion *r = b->abonnes;
		base_desabonner(r);
		if (r->virtuel) {
			r->near_attente = attente;
			attente = r;
			continue;
		}
		coupes++;
		journal_ecrire(NIVEAU_INFO, "%s dropping due to emergency stop of %s", r->prefixe, b->nom);
		fin_raison(r, "arret_urgence");
		connexion_terminer(r);
	}
	while (attente != nullptr) {
		struct connexion *r = attente;
		attente = r->near_attente;
		r->near_attente = nullptr;
		near_base_partie(r, b->nom);
	}
	return coupes;
}

void base_abonner(struct base_vivante *b, struct connexion *rover)
{
	historique_base(rover, b);
	rover->abonnement = b;
	rover->abo_precedente = nullptr;
	rover->abo_suivante = b->abonnes;
	if (b->abonnes != nullptr) {
		b->abonnes->abo_precedente = rover;
	}
	b->abonnes = rover;
	b->nb_abonnes++;
}

void base_desabonner(struct connexion *rover)
{
	struct base_vivante *b = rover->abonnement;
	if (b == nullptr) {
		return;
	}
	if (rover->abo_precedente != nullptr) {
		rover->abo_precedente->abo_suivante = rover->abo_suivante;
	} else {
		b->abonnes = rover->abo_suivante;
	}
	if (rover->abo_suivante != nullptr) {
		rover->abo_suivante->abo_precedente = rover->abo_precedente;
	}
	b->nb_abonnes--;
	rover->abonnement = nullptr;
	rover->abo_precedente = nullptr;
	rover->abo_suivante = nullptr;
}

void filtres_liberer(struct service *s)
{
	for (size_t k = 0; k < s->nb_filtres; k++) {
		rtcm_filtre_lacher(s->filtres[k]);
	}
	free(s->filtres);
	s->filtres = nullptr;
	s->nb_filtres = 0;
}

[[nodiscard]] bool filtres_regler(struct service *s)
{
	const struct caster_config *cfg = &s->cfg;
	struct rtcm_filtre **t = cfg->nb_rtcm_filter > 0 ? calloc(cfg->nb_rtcm_filter, sizeof *t) : nullptr;
	if (cfg->nb_rtcm_filter > 0 && t == nullptr) {
		return false;
	}
	for (size_t k = 0; k < cfg->nb_rtcm_filter; k++) {
		const struct cfg_rtcm_filter *c = &cfg->rtcm_filter[k];
		t[k] = rtcm_filtre_creer(c->apply);
		if (t[k] == nullptr) {
			for (size_t j = 0; j < k; j++) {
				rtcm_filtre_lacher(t[j]);
			}
			free(t);
			return false;
		}
		// `pass` d'abord : un type gardé et à convertir passe tel quel (mesuré).
		for (size_t j = 0; j < c->pass.nb; j++) {
			rtcm_filtre_regle(t[k], c->pass.types[j], RTCM_PASSER);
		}
		for (size_t i = 0; i < c->nb_convert; i++) {
			enum rtcm_action a = c->convert[i].conversion == CONVERSION_MSM7_3 ? RTCM_EN_MSM3 : RTCM_EN_MSM4;
			for (size_t j = 0; j < c->convert[i].types.nb; j++) {
				rtcm_filtre_regle(t[k], c->convert[i].types.types[j], a);
			}
		}
	}
	filtres_liberer(s);
	s->filtres = t;
	s->nb_filtres = cfg->nb_rtcm_filter;
	return true;
}

[[nodiscard]] struct rtcm_filtre *filtre_pour(struct service *s, const char *montage)
{
	for (size_t k = 0; k < s->nb_filtres; k++) {
		if (strcmp(s->filtres[k]->apply, montage) == 0) {
			rtcm_filtre_prendre(s->filtres[k]);
			return s->filtres[k];
		}
	}
	return nullptr;
}

// Conversion d'un paquet, faite au plus une fois quel que soit le nombre de rovers filtrés qui
// la demandent (msm7_3 et msm7_4 donnent la même trame : contrat § 3.4).
enum {
	// Lignes « Unable to convert » d'un même paquet, au plus ; au-delà une ligne de bilan. L'actuel
	// en écrit une par rover : une source qui envoie des MSM7 illisibles à une base suivie par
	// 10 000 rovers écrirait 10 000 lignes par trame (écart voulu, rtcm-filtre.md § 4).
	CONVERSION_LIGNES_MAX = 16,
};

struct conversion {
	int etat; // 0 : pas encore tentée ; 1 : faite ; -1 : impossible
	size_t echecs; // rovers à qui la trame n'a pas pu être envoyée convertie
	size_t longueur;
	unsigned char trame[RTCM_TRAME_MAX];
};

// Ce qu'un rover filtré reçoit du paquet `p` : rend faux s'il ne reçoit rien, sinon les octets à
// envoyer dans `*octets`, `*longueur`.
[[nodiscard]] static bool filtrer(const struct connexion *r, const struct rtcm_paquet *p, struct conversion *cv,
				  const unsigned char **octets, size_t *longueur)
{
	enum rtcm_action a = rtcm_filtre_action(r->filtre, p);
	if (a == RTCM_JETER) {
		return false;
	}
	if (a == RTCM_PASSER) {
		return true;
	}
	if (cv->etat == 0) {
		cv->etat = rtcm_msm7_vers_msm4(p->octets, p->longueur, cv->trame, sizeof cv->trame, &cv->longueur) ? 1 : -1;
	}
	if (cv->etat < 0) {
		// Une ligne par rover, comme l'actuel (mesuré), au plus CONVERSION_LIGNES_MAX par paquet.
		if (++cv->echecs <= CONVERSION_LIGNES_MAX) {
			journal_ecrire(NIVEAU_INFO, "%s Unable to convert MSM7 packet to MSM%c", r->prefixe,
				       a == RTCM_EN_MSM3 ? '3' : '4');
		}
		return false;
	}
	*octets = cv->trame;
	*longueur = cv->longueur;
	return true;
}

// Une trame de plus de ce type (`/rtcm`, admin-api.md § 2.2) : types gardés dans l'ordre où ils
// sont vus la première fois ; au-delà de API_TYPES_MAX types, ou si la mémoire manque, un type
// nouveau n'est pas compté (le flux n'en dépend pas).
static void compter_type(struct base_vivante *b, unsigned int type)
{
	for (size_t k = 0; k < b->nb_types; k++) {
		if (b->types[k].type == type) {
			b->types[k].nb++;
			return;
		}
	}
	if (b->nb_types >= API_TYPES_MAX) {
		return;
	}
	struct api_compte_type *t = realloc(b->types, (b->nb_types + 1) * sizeof *t);
	if (t == nullptr) {
		return;
	}
	b->types = t;
	b->types[b->nb_types++] = (struct api_compte_type){.type = (uint16_t)type, .nb = 1};
}

// Un paquet vers chaque abonné. Un rover dont la file dépasse backlog_evbuffer est coupé tout
// de suite (sa file est perdue) : la mémoire par rover reste bornée. Un rover filtré
// (`rtcm_filter`) reçoit le paquet tel quel, converti ou rien ; un paquet qu'il ne reçoit pas ne
// compte pas comme un envoi (idle_max_delay, comme l'actuel).
static void diffuser(struct service *s, struct base_vivante *b, const struct rtcm_paquet *p)
{
	time_t maintenant = service_secondes();
	b->paquets++;
	b->octets += p->longueur;
	b->dernier_paquet = maintenant;
	if (p->genre == RTCM_TRAME) {
		compter_type(b, p->type);
	}
	bool position = p->genre == RTCM_TRAME && (p->type == 1005 || p->type == 1006) &&
			p->longueur <= sizeof b->trame_position;
	if (position) {
		memcpy(b->trame_position, p->octets, p->longueur);
		b->longueur_position = p->longueur;
		b->position_unix_ms = service_unix_ms();
	}
	if (b->nb_abonnes > 0 && (b->paquets == 1 || b->paquets % 100 == 0)) {
		journal_ecrire(NIVEAU_INFO, "RTCM: %llu packets sent, current one to %zu subscribers for %s",
			       (unsigned long long)b->paquets, b->nb_abonnes, b->nom_rtcm != nullptr ? b->nom_rtcm : b->nom);
	}
	// Filtre WebAssembly de la base (wasm.c ; sans lui, rien) : après l'analyse du cœur ci-dessus,
	// faite sur la trame d'origine ; une seule fois par trame, quel que soit le nombre d'abonnés.
	// Une trame de position passe aussi par le filtre sans abonné : le rover NEAR qui s'abonnera
	// plus tard la reçoit d'abord (near.c), et doit la recevoir telle que le filtre l'a rendue.
	struct rtcm_paquet filtre;
	unsigned char tampon[RTCM_TRAME_MAX];
	if (s->wasm != nullptr && (b->nb_abonnes > 0 || position)) {
		// Lu avant l'appel : c'est l'état du filtre qui traite cette trame (l'appel peut le
		// mettre de côté).
		bool filtree = position && wasm_base_filtree(s, b);
		bool garde = wasm_filtrer(s, b, p, &filtre, tampon);
		if (position) {
			b->rovers_filtree = filtree;
			b->rovers_generation = s->wasm_generation;
			b->longueur_rovers = 0;
			if (garde && filtre.longueur <= sizeof b->trame_rovers) {
				memcpy(b->trame_rovers, filtre.octets, filtre.longueur);
				b->longueur_rovers = filtre.longueur;
			}
		}
		if (!garde) {
			return; // trame retirée par le module
		}
		p = &filtre;
	} else if (position) {
		memcpy(b->trame_rovers, p->octets, p->longueur);
		b->longueur_rovers = p->longueur;
		b->rovers_filtree = false;
		b->rovers_generation = s->wasm_generation;
	}
	size_t coupes = 0;
	size_t max = (size_t)s->cfg.backlog_evbuffer;
	struct conversion cv; // seuls `etat` et `echecs` sont écrits tant qu'aucun rover ne demande de conversion
	cv.etat = 0;
	cv.echecs = 0;
	struct connexion *r = b->abonnes;
	while (r != nullptr) {
		struct connexion *suivant = r->abo_suivante;
		const unsigned char *octets = p->octets;
		size_t longueur = p->longueur;
		// Un flux brut n'a pas de trames : un rover filtré (venu par NEAR, ou filtré avant un
		// rechargement qui a rendu sa base brute) le reçoit tel quel plutôt que rien (ntrip.md § 7.1).
		if (r->filtre != nullptr && p->genre != RTCM_BRUT) {
			if (!filtrer(r, p, &cv, &octets, &longueur)) {
				r = suivant;
				continue;
			}
		}
		struct evbuffer *sortie = bufferevent_get_output(r->bev);
		if (evbuffer_add(sortie, octets, longueur) != 0) {
			journal_ecrire(NIVEAU_ERR, "%s out of memory on output for %s, dropping", r->prefixe, b->nom);
			fin_raison(r, "memoire");
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
			base_desabonner(r);
			connexion_fermer(r);
		} else {
			r->dernier_envoi = maintenant;
			r->octets += longueur;
			size_t l = evbuffer_get_length(sortie);
			if (l > max) {
				journal_ecrire(NIVEAU_INFO, "%s dropping due to backlog len %zu (max %zu) on output for %s",
					       r->prefixe, l, max, b->nom);
				coupes++;
				fin_raison(r, "retard");
				base_desabonner(r);
				connexion_fermer(r);
			}
		}
		r = suivant;
	}
	if (coupes > 0) {
		journal_ecrire(NIVEAU_INFO, "RTCM: %zu backlogged clients dropped from %s", coupes, b->nom);
	}
	if (cv.echecs > CONVERSION_LIGNES_MAX) {
		journal_ecrire(NIVEAU_INFO, "RTCM: unable to convert MSM7 packet for %zu more clients of %s",
			       cv.echecs - CONVERSION_LIGNES_MAX, b->nom);
	}
}

// Vrai si la base est relayée en flux brut (raw_mountpoints : nom exact, casse comprise).
[[nodiscard]] static bool flux_brut(const struct service *s, const struct base_vivante *b)
{
	for (size_t k = 0; k < s->cfg.nb_raw_mountpoints; k++) {
		if (strcmp(s->cfg.raw_mountpoints[k], b->mountpoint) == 0) {
			return true;
		}
	}
	return false;
}

// Flux brut : chaque lecture part telle quelle, en un paquet RTCM_BRUT (ni type, ni position,
// ni filtre WebAssembly ; un rover filtré le reçoit tel quel). Des octets retenus par le découpeur
// avant un rechargement qui a rendu la base brute partent d'abord, dans l'ordre.
static void relayer_brut(struct service *s, struct connexion *source, const unsigned char *octets, size_t n)
{
	struct rtcm_decoupe *d = &source->src->decoupe;
	if (d->nb > 0) {
		struct rtcm_paquet retenus = {.octets = d->tampon, .longueur = d->nb, .genre = RTCM_BRUT};
		diffuser(s, source->base, &retenus);
		rtcm_decoupe_init(d);
	}
	if (n > 0 && source->base != nullptr) {
		struct rtcm_paquet p = {.octets = octets, .longueur = n, .genre = RTCM_BRUT};
		diffuser(s, source->base, &p);
	}
}

void base_relayer(struct service *s, struct connexion *source, const unsigned char *octets, size_t n)
{
	// n = 0 (rechargement, bases_regler_brut) : seulement le mode, et les octets retenus.
	if (source->base == nullptr) {
		return;
	}
	bool brut = flux_brut(s, source->base);
	if (!source->src->mode_annonce || brut != source->src->brut) {
		if (brut) {
			journal_ecrire(NIVEAU_INFO, "%s raw stream for %s (raw_mountpoints): bytes relayed as received, "
				       "not split into RTCM frames", source->prefixe, source->base->nom);
		} else if (source->src->mode_annonce) {
			journal_ecrire(NIVEAU_INFO, "%s %s removed from raw_mountpoints: stream split into RTCM frames again",
				       source->prefixe, source->base->nom);
		}
		source->src->mode_annonce = true;
		source->src->brut = brut;
	}
	if (brut) {
		relayer_brut(s, source, octets, n);
		return;
	}
	while (n > 0 && source->base != nullptr) {
		size_t pris;
		struct rtcm_paquet p;
		bool complet = rtcm_decoupe_avancer(&source->src->decoupe, octets, n, &pris, &p);
		octets += pris;
		n -= pris;
		if (!complet) {
			continue;
		}
		if (p.genre == RTCM_HORS_TRAME) {
			journal_ecrire(NIVEAU_INFO, "%s resending %zu bytes", source->prefixe, p.longueur);
		} else if (p.genre == RTCM_TRAME_CRC_FAUX) {
			journal_ecrire(NIVEAU_INFO, "%s RTCM: bad checksum!", source->prefixe);
		}
		diffuser(s, source->base, &p);
	}
}

// Après un rechargement : chaque base vivante prend tout de suite son mode (raw_mountpoints) ; une
// base devenue brute rend aussitôt les octets que le découpeur retenait, même si sa source se tait.
// Parcours de la table des bases : diffuser() ne ferme que des rovers, jamais une base.
void bases_regler_brut(struct service *s)
{
	for (size_t k = 0; k < s->nb_cases_bases; k++) {
		for (struct base_vivante *b = s->bases[k]; b != nullptr; b = b->suivante_hachage) {
			if (b->source != nullptr && b->source->src != nullptr && b->source->base == b) {
				base_relayer(s, b->source, nullptr, 0);
			}
		}
	}
}
