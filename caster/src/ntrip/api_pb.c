// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// API d'administration en Protobuf (docs/contrats/admin-protobuf.md ;
// docs/extensions/modules-externes.md § 3) : `POST /adm/api/pb/v1`, branchée sur le service.
// Contrôles (dans l'ordre du contrat § 2), lecture bornée du corps, opérations (quarantaine,
// arrêt d'urgence, révision de configuration), fichier d'état, événements `admin.action`.
// Sans `protobuf_api`, s->api_pb est nul : chaque fonction rend « rien à faire » et le service se
// comporte exactement comme avant.

#define _POSIX_C_SOURCE 200809L

#include <event2/buffer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#include <openssl/rand.h>

#include "api/pb.h"
#include "commun/fichier.h"
#include "evt/evt.h"
#include "journal/journal.h"
#include "ntrip/interne.h"

static const char CHEMIN[] = "adm/api/pb/v1";
static const char TYPE[] = "application/x-protobuf";

struct apipb_service {
	char *chemin_etat;          // fichier d'état (relatif au dossier de caster.yaml)
	struct api_etat etat;       // quarantaines et arrêts d'urgence en vigueur
	struct api_journal journal; // révisions de configuration depuis le démarrage
	uint64_t demarrage;         // identifiant de ce démarrage (hasard, jamais 0) : avec la
	                            // révision, qui repart de 0, il nomme une configuration
};

[[nodiscard]] bool apipb_demarrer(struct service *s)
{
	s->api_pb = nullptr;
	if (!s->cfg.protobuf_api) {
		return true;
	}
	struct apipb_service *a = calloc(1, sizeof *a);
	char *chemin = fichier_chemin(s->chemin_config, s->cfg.protobuf_api_state_file);
	if (a == nullptr || chemin == nullptr) {
		free(a);
		free(chemin);
		journal_ecrire(NIVEAU_ERR, "Protobuf API: out of memory, refusing to start");
		(void)fprintf(stderr, "caster : API Protobuf : mémoire épuisée\n");
		return false;
	}
	uint8_t h[8];
	if (RAND_bytes(h, sizeof h) != 1) {
		free(a);
		free(chemin);
		journal_ecrire(NIVEAU_ERR, "Protobuf API: no random source, refusing to start");
		(void)fprintf(stderr, "caster : API Protobuf : pas de hasard\n");
		return false;
	}
	for (size_t k = 0; k < sizeof h; k++) {
		a->demarrage = (a->demarrage << 8) | h[k];
	}
	a->demarrage &= INT64_MAX; // entier de 0 à 2⁶³ − 1 (JSON, journaux) ; jamais 0
	if (a->demarrage == 0) {
		a->demarrage = 1;
	}
	struct erreur err;
	bool absent;
	if (!api_etat_lire(chemin, &a->etat, &absent, &err)) {
		// Fichier illisible : le caster ne sait plus quels flux étaient arrêtés. Lecture prudente
		// (contrat § 5.3) : il refuse de démarrer plutôt que de servir un flux peut-être suspect.
		journal_ecrire(NIVEAU_ERR, "Protobuf API: state file %s unreadable (%s%s%lu), refusing to start", chemin,
			       err.texte, err.ligne > 0 ? ", line " : "", err.ligne > 0 ? err.ligne : 0UL);
		(void)fprintf(stderr, "caster : API Protobuf : fichier d'état %s illisible (%s), démarrage refusé\n", chemin,
			err.texte);
		free(chemin);
		free(a);
		return false;
	}
	a->chemin_etat = chemin;
	s->api_pb = a;
	if (absent) {
		// Premier démarrage, ou fichier effacé : dit fort, car un arrêt d'urgence posé avant est
		// alors oublié (contrat § 5.3).
		journal_ecrire(NIVEAU_WARNING, "Protobuf API: state file %s absent, starting with no quarantine and no emergency stop",
			       chemin);
	} else {
		journal_ecrire(NIVEAU_INFO, "Protobuf API: %zu quarantine(s), %zu emergency stop(s)",
			       a->etat.listes[API_QUARANTAINE].nb, a->etat.listes[API_ARRET].nb);
	}
	if (a->etat.revision_hub != 0) {
		// Révision donnée par le hub avant ce démarrage : relue (contrat § 6.1). Rien sans elle.
		journal_ecrire(NIVEAU_INFO, "Protobuf API: hub revision %llu in force%s",
			       (unsigned long long)a->etat.revision_hub,
			       a->etat.modifie_localement ? " (locally modified)" : "");
	}
	return true;
}

void apipb_arreter(struct service *s)
{
	struct apipb_service *a = s->api_pb;
	if (a == nullptr) {
		return;
	}
	api_etat_liberer(&a->etat);
	free(a->chemin_etat);
	free(a);
	s->api_pb = nullptr;
}

[[nodiscard]] bool apipb_quarantaine(const struct service *s, const char *montage)
{
	return s->api_pb != nullptr && api_etat_contient(&s->api_pb->etat, API_QUARANTAINE, montage);
}

[[nodiscard]] bool apipb_arret_urgence(const struct service *s, const char *montage)
{
	return s->api_pb != nullptr && api_etat_contient(&s->api_pb->etat, API_ARRET, montage);
}

void apipb_noter_revision(struct service *s, enum api_origine origine, enum api_resultat resultat,
			const struct bilan_rechargement *b)
{
	if (s->api_pb == nullptr) {
		return;
	}
	struct timespec ts;
	(void)clock_gettime(CLOCK_REALTIME, &ts);
	struct api_revision r = {
		.revision = s->revision,
		.heure_ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000,
		.origine = origine,
		.resultat = resultat,
		.revision_hub = s->api_pb->etat.revision_hub,
	};
	if (b != nullptr) {
		r.ajoutes = b->ajoutes > UINT32_MAX ? UINT32_MAX : (uint32_t)b->ajoutes;
		r.retires = b->retires > UINT32_MAX ? UINT32_MAX : (uint32_t)b->retires;
		// Toutes les entrées gardées tiennent : le journal ne coupe rien.
		static_assert(API_GARDES_MAX == sizeof b->gardes / sizeof b->gardes[0], "journal des révisions : autant de fichiers gardés que le bilan");
		r.nb_gardes = b->nb_gardes < API_GARDES_MAX ? b->nb_gardes : API_GARDES_MAX;
		for (size_t k = 0; k < r.nb_gardes; k++) {
			r.gardes[k] = b->gardes[k];
		}
	}
	api_journal_noter(&s->api_pb->journal, &r);
}

// ---------------------------------------------------------------------------------------------
// Requête HTTP.

// Client sur la machine même (contrat § 2) : le pair est 127.0.0.0/8 ou ::1, la connexion ne
// vient pas d'une écoute `proxy_protocol`, aucune ligne PROXY n'a été lue, et la requête ne
// porte aucun en-tête de relais (X-Forwarded-For, Forwarded, X-Real-IP, ni l'en-tête configuré
// par trusted_http_ip_header), de confiance ou non. Écoute en clair ou en TLS : même règle (le
// TLS des écoutes, étape 9, ne l'ouvre pas aux autres machines ; décision laissée au
// propriétaire, admin-protobuf.md § 2).
[[nodiscard]] static bool locale(const struct connexion *c)
{
	if (!c->pair_local || c->proxy_protocol || c->proxy_vu || c->xff_vu || c->requete.relais_vu) {
		return false;
	}
	static const unsigned char boucle6[16] = {[15] = 1};
	return (c->client.famille == AF_INET && c->client.octets[0] == 127) ||
	       (c->client.famille == AF_INET6 && memcmp(c->client.octets, boucle6, 16) == 0);
}

static void refuser(struct connexion *c, int code, const char *pourquoi)
{
	journal_ecrire(NIVEAU_INFO, "%s Protobuf API: %d (%s)", c->prefixe, code, pourquoi);
	admin_repondre(c, code, false);
}

static void executer(struct connexion *c);

[[nodiscard]] bool apipb_requete(struct connexion *c, const char *chemin, bool *flux)
{
	struct service *s = c->service;
	*flux = false;
	if (s->api_pb == nullptr || strcmp(chemin, CHEMIN) != 0) {
		return false; // éteinte, ou autre chemin : rien ne change
	}
	struct http_requete *r = &c->requete;
	c->adm = true; // compté comme connexion d'administration (métriques)
	if (c->no_adm) {
		// Comme l'API JSON (admin-api.md § 1) : même réponse, même ligne.
		journal_ecrire(NIVEAU_INFO, "%s administration API refused on this listener", c->prefixe);
		admin_repondre(c, 404, false);
		return true;
	}
	if (!locale(c)) {
		refuser(c, 403, "only from this machine");
		return true;
	}
	if (strcmp(r->methode, "POST") != 0) {
		refuser(c, 405, "POST expected");
		return true;
	}
	if (strchr(r->uri, '?') != nullptr) {
		// Jamais d'identifiants dans l'adresse : une adresse avec paramètres est refusée avant
		// tout contrôle (rien n'en est lu ni écrit).
		refuser(c, 400, "no parameters allowed");
		return true;
	}
	// Compte d'administration : le contrôle de l'API JSON, en-tête seulement (admin_controler,
	// api.c) ; aucun autre chemin d'authentification ici.
	bool defi;
	int code = admin_controler(c, &defi);
	if (code != 0) {
		admin_repondre(c, code, defi);
		return true;
	}
	if (!r->type_vu || !r->type_protobuf) {
		refuser(c, 415, "Content-Type: application/x-protobuf expected");
		return true;
	}
	if (r->chunked || !r->longueur_vue) {
		refuser(c, 411, "Content-Length expected");
		return true;
	}
	if (r->content_length < 0 || r->content_length > API_REQUETE_MAX) {
		refuser(c, 413, "body too large");
		return true;
	}
	c->apipb_attendu = (size_t)r->content_length;
	c->apipb_lu = 0;
	c->apipb_corps = malloc(c->apipb_attendu > 0 ? c->apipb_attendu : 1);
	if (c->apipb_corps == nullptr) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		admin_repondre(c, 503, false);
		return true;
	}
	c->etat = CNX_API_PB;
	if (c->apipb_attendu == 0) {
		executer(c);
		return true;
	}
	*flux = true;
	return true;
}

[[nodiscard]] bool apipb_lire(struct connexion *c)
{
	struct evbuffer *e = bufferevent_get_input(c->bev);
	size_t dispo = evbuffer_get_length(e);
	size_t reste = c->apipb_attendu - c->apipb_lu;
	size_t n = dispo < reste ? dispo : reste;
	if (n > 0) {
		if (evbuffer_remove(e, c->apipb_corps + c->apipb_lu, n) != (int)n) {
			connexion_fermer(c);
			return false;
		}
		c->apipb_lu += n;
	}
	if (c->apipb_lu < c->apipb_attendu) {
		return true;
	}
	executer(c);
	return false;
}

// ---------------------------------------------------------------------------------------------
// Opérations.

// Remplace l'état servi par `nouveau`, une fois le fichier écrit. Faux (état servi inchangé,
// `nouveau` libéré) si le fichier n'a pas pu être remplacé. `prefixe` : connexion en tête des
// lignes de journal, ou vide (hors d'une requête) ; `suite` : ce que l'échec entraîne.
[[nodiscard]] static bool enregistrer_pour(struct service *s, const char *prefixe, struct api_etat *nouveau,
					   const char *suite)
{
	const char *sep = prefixe[0] != '\0' ? " " : "";
	struct apipb_service *a = s->api_pb;
	struct erreur err;
	if (!api_etat_ecrire(a->chemin_etat, nouveau, &err)) {
		journal_ecrire(NIVEAU_ERR, "%s%sProtobuf API: can't write state file %s (%s), %s", prefixe, sep,
			       a->chemin_etat, err.texte, suite);
		api_etat_liberer(nouveau);
		return false;
	}
	if (erreur_presente(&err)) {
		journal_ecrire(NIVEAU_WARNING, "%s%sProtobuf API: state file written, but %s", prefixe, sep, err.texte);
	}
	api_etat_liberer(&a->etat);
	a->etat = *nouveau;
	*nouveau = (struct api_etat){};
	return true;
}

[[nodiscard]] static bool enregistrer(struct connexion *c, struct api_etat *nouveau)
{
	return enregistrer_pour(c->service, c->prefixe, nouveau, "nothing changed");
}

[[nodiscard]] uint64_t apipb_revision_hub(const struct service *s, bool *modifie_localement)
{
	if (modifie_localement != nullptr) {
		*modifie_localement = s->api_pb != nullptr && s->api_pb->etat.modifie_localement;
	}
	return s->api_pb != nullptr ? s->api_pb->etat.revision_hub : 0;
}

void apipb_suite_rechargement(struct service *s, struct demande_hub *h, bool complet)
{
	struct apipb_service *a = s->api_pb;
	if (a == nullptr) {
		return;
	}
	unsigned long long demandee = h != nullptr ? (unsigned long long)h->revision : 0;
	unsigned long long en_vigueur = (unsigned long long)a->etat.revision_hub;
	bool a_noter = en_vigueur != 0 && !a->etat.modifie_localement; // drapeau à lever si rien n'est adopté
	if (h != nullptr && complet) {
		if (a->etat.revision_hub == h->revision && !a->etat.modifie_localement) {
			h->adoptee = true; // la même révision, renvoyée : déjà dans le fichier d'état
			return;
		}
		// Écrite dans le fichier d'état avant d'être servie en mémoire.
		struct api_etat nouveau;
		if (api_etat_copier(&a->etat, &nouveau)) {
			nouveau.revision_hub = h->revision;
			nouveau.modifie_localement = false;
			if (enregistrer_pour(s, "", &nouveau, "configuration reloaded, hub revision not adopted")) {
				h->adoptee = true;
				journal_ecrire(NIVEAU_INFO, "Protobuf API: hub revision %llu in force", demandee);
				return;
			}
		} else {
			journal_ecrire(NIVEAU_ERR, "out of memory");
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
		}
		// Le fichier d'état ne s'écrit pas : pas de seconde écriture pour le drapeau, levé en
		// mémoire seulement (il dit vrai jusqu'au prochain démarrage, contrat § 6.1).
		h->etat_non_ecrit = true;
		if (a_noter) {
			a->etat.modifie_localement = true;
			journal_ecrire(NIVEAU_ERR, "Protobuf API: hub revision %llu not adopted (state file not written), hub revision %llu marked as locally modified in memory only",
				       demandee, en_vigueur);
		} else {
			journal_ecrire(NIVEAU_ERR, "Protobuf API: hub revision %llu not adopted (state file not written)", demandee);
		}
		return;
	}
	// Configuration rechargée sans que la révision du hub soit adoptée : hors du hub (SIGHUP, API
	// JSON, appliquer_revision sans revision_hub), ou révision du hub appliquée en partie. La
	// révision du hub en vigueur, s'il y en a une, ne décrit plus ce qui est servi.
	if (!a_noter) {
		return;
	}
	if (h != nullptr) {
		journal_ecrire(NIVEAU_WARNING, "Protobuf API: hub revision %llu applied in part only, hub revision %llu marked as locally modified",
			       demandee, en_vigueur);
	} else {
		journal_ecrire(NIVEAU_WARNING, "Protobuf API: configuration reloaded outside the hub, hub revision %llu marked as locally modified",
			       en_vigueur);
	}
	struct api_etat nouveau;
	if (api_etat_copier(&a->etat, &nouveau)) {
		nouveau.modifie_localement = true;
		if (enregistrer_pour(s, "", &nouveau, "locally modified flag kept in memory only")) {
			return;
		}
	} else {
		journal_ecrire(NIVEAU_ERR, "out of memory");
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
	}
	// Fichier d'état non écrit : le drapeau est levé en mémoire quand même (il dit vrai jusqu'au
	// prochain démarrage ; ligne ERR ci-dessus).
	a->etat.modifie_localement = true;
}

// Point de montage virtuel : ligne STR virtuelle (NEAR, NEAR4…) ou `vbs_mountpoint`. Il n'a pas
// de source : une quarantaine ou un arrêt n'y voudrait rien dire (contrat § 4).
[[nodiscard]] static bool virtuel(const struct service *s, const char *montage)
{
	for (size_t k = 0; k < s->cfg.nb_vbs; k++) {
		if (strcmp(s->cfg.vbs[k].vbs_mountpoint, montage) == 0) {
			return true;
		}
	}
	const struct str_entree *e = sourcetable_chercher(&s->fichiers.sourcetable, montage);
	return e != nullptr && e->virtuel;
}

// Quarantaine ou arrêt d'urgence posé ou levé. Rend le statut ; `*coupes` : rovers coupés.
[[nodiscard]] static enum api_statut changer(struct connexion *c, const struct api_demande *d, uint32_t *coupes)
{
	struct service *s = c->service;
	enum api_liste l = d->operation == API_OP_QUARANTAINE ? API_QUARANTAINE : API_ARRET;
	*coupes = 0;
	if (d->active && virtuel(s, d->montage)) {
		journal_ecrire(NIVEAU_INFO, "%s Protobuf API: %s is a virtual mountpoint (no source), refused", c->prefixe,
			       d->montage);
		return API_STATUT_MONTAGE_VIRTUEL;
	}
	struct api_etat nouveau;
	if (!api_etat_copier(&s->api_pb->etat, &nouveau)) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		return API_STATUT_ETAT_NON_ECRIT;
	}
	enum api_changement ch = api_etat_changer(&nouveau, l, d->montage, d->active);
	if (ch != API_CHANGE) {
		api_etat_liberer(&nouveau);
		switch (ch) {
		case API_DEJA:
			return API_STATUT_DEJA_FAIT;
		case API_PLEIN:
			return API_STATUT_PLEIN;
		default:
			journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
			return API_STATUT_ETAT_NON_ECRIT;
		}
	}
	if (!enregistrer(c, &nouveau)) {
		return API_STATUT_ETAT_NON_ECRIT;
	}
	struct base_vivante *b = base_chercher(s, d->montage);
	const char *raison;
	size_t n = 0;
	if (l == API_QUARANTAINE) {
		raison = d->active ? "quarantaine_posee" : "quarantaine_levee";
		if (d->active && b != nullptr && b->source != nullptr) {
			// La source est coupée : ses rovers le sont aussi (ceux d'un point de montage virtuel
			// vont vers une autre base), comme pour une source partie.
			for (const struct connexion *r = b->abonnes; r != nullptr; r = r->abo_suivante) {
				n += r->virtuel ? 0 : 1;
			}
			struct connexion *src = b->source;
			journal_ecrire(NIVEAU_INFO, "%s Protobuf API: quarantine of %s, source %s dropped", c->prefixe,
				       d->montage, src->prefixe);
			fin_raison(src, "quarantaine");
			connexion_fermer(src); // base retirée, abonnés coupés (base_retirer)
		} else {
			journal_ecrire(NIVEAU_INFO, "%s Protobuf API: quarantine of %s %s", c->prefixe, d->montage,
				       d->active ? "set" : "lifted");
		}
	} else {
		raison = d->active ? "arret_urgence_pose" : "arret_urgence_leve";
		if (b != nullptr && d->active) {
			n = base_arreter(s, b);
		} else if (b != nullptr) {
			b->arret_urgence = false;
			near_invalider(s);
			table_servie_oublier(s);
		}
		journal_ecrire(NIVEAU_INFO, "%s Protobuf API: emergency stop of %s %s (%zu rover(s) dropped)", c->prefixe,
			       d->montage, d->active ? "set" : "lifted", n);
	}
	*coupes = n > UINT32_MAX ? UINT32_MAX : (uint32_t)n;
	evenements_admin(c, raison, d->montage, (int64_t)*coupes, EVT_ABSENT);
	return API_STATUT_OK;
}

// appliquer_revision avec une révision du hub (contrat § 6.1) : contrôle préalable sans rien
// changer, puis rechargement ; la révision n'est adoptée que si tout a été appliqué.
static void appliquer_hub(struct connexion *c, const struct api_demande *d, struct api_reponse *r)
{
	struct service *s = c->service;
	unsigned long long n = (unsigned long long)d->revision_hub;
	struct demande_hub h = {.revision = d->revision_hub};
	r->avec_resultat = true;
	if (!service_verifier_revision(s, &h.refus)) {
		r->resultat = API_RESULTAT_REFUSE;
		r->statut = API_STATUT_REVISION_INCOHERENTE;
		journal_ecrire(NIVEAU_ERR, "%s Protobuf API: hub revision %llu refused as a whole (%zu file(s) in error), nothing changed",
			       c->prefixe, n, h.refus.nb);
		evenements_rechargement(s, "rechargement_refuse", nullptr);
		apipb_noter_revision(s, API_ORIGINE_API, API_RESULTAT_REFUSE, nullptr);
	} else {
		r->resultat = service_recharger_pb(s, &h);
		if (r->resultat == API_RESULTAT_REFUSE) {
			// caster.yaml changé entre le contrôle et le rechargement : tout est gardé.
			r->statut = API_STATUT_RECHARGEMENT_REFUSE;
			return;
		}
		journal_ecrire(NIVEAU_INFO, "%s Protobuf API: configuration revision %llu applied", c->prefixe,
			       (unsigned long long)s->revision);
		evenements_admin(c, "revision_appliquee", nullptr, EVT_ABSENT,
				 s->revision > INT64_MAX ? INT64_MAX : (int64_t)s->revision);
		if (h.adoptee) {
			return;
		}
		if (h.etat_non_ecrit) {
			r->statut = API_STATUT_ETAT_NON_ECRIT;
			return;
		}
		r->statut = API_STATUT_REVISION_INCOHERENTE;
		journal_ecrire(NIVEAU_ERR, "%s Protobuf API: hub revision %llu applied in part only (%zu file(s) in error), not adopted",
			       c->prefixe, n, h.refus.nb);
	}
	r->refus = h.refus;
}

static void executer(struct connexion *c)
{
	struct service *s = c->service;
	struct api_demande d;
	enum api_lecture l = api_pb_lire(c->apipb_corps, c->apipb_attendu, &d);
	free(c->apipb_corps);
	c->apipb_corps = nullptr;
	if (l != API_LU) {
		static const char *const POURQUOI[] = {
			[API_ILLISIBLE] = "unreadable message",
			[API_BUDGET] = "message needs too much memory to decode",
			[API_NON_CANONIQUE] = "non-canonical message",
			[API_SANS_OPERATION] = "no operation",
			[API_NOM_REFUSE] = "mountpoint name refused",
			[API_REVISION_HUB_REFUSEE] = "hub revision above 2^53 - 1",
		};
		refuser(c, 400, POURQUOI[l]);
		return;
	}
	struct api_reponse r = {.statut = API_STATUT_OK};
	switch (d.operation) {
	case API_OP_LIRE_ETAT:
		r.etat = &s->api_pb->etat;
		r.journal = &s->api_pb->journal;
		break;
	case API_OP_QUARANTAINE:
	case API_OP_ARRET:
		r.statut = changer(c, &d, &r.rovers_coupes);
		break;
	case API_OP_REVISION:
		if (d.demarrage_attendu != s->api_pb->demarrage) {
			journal_ecrire(NIVEAU_INFO, "%s Protobuf API: another start of the caster expected, nothing done",
				       c->prefixe);
			r.statut = API_STATUT_REVISION_PERIMEE;
			break;
		}
		if (d.revision_attendue != s->revision) {
			journal_ecrire(NIVEAU_INFO, "%s Protobuf API: revision %llu expected, current is %llu, nothing done",
				       c->prefixe, (unsigned long long)d.revision_attendue, (unsigned long long)s->revision);
			r.statut = API_STATUT_REVISION_PERIMEE;
			break;
		}
		if (d.revision_hub != 0) {
			appliquer_hub(c, &d, &r);
			break;
		}
		r.avec_resultat = true;
		r.resultat = service_recharger_pb(s, nullptr);
		if (r.resultat == API_RESULTAT_REFUSE) {
			r.statut = API_STATUT_RECHARGEMENT_REFUSE;
		} else {
			journal_ecrire(NIVEAU_INFO, "%s Protobuf API: configuration revision %llu applied", c->prefixe,
				       (unsigned long long)s->revision);
			evenements_admin(c, "revision_appliquee", nullptr, EVT_ABSENT,
					 s->revision > INT64_MAX ? INT64_MAX : (int64_t)s->revision);
		}
		break;
	}
	r.revision = s->revision;
	r.demarrage = s->api_pb->demarrage;
	r.revision_hub = s->api_pb->etat.revision_hub;
	uint8_t *corps;
	size_t n;
	if (!api_pb_ecrire(&r, &corps, &n)) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		admin_repondre(c, 503, false);
		return;
	}
	admin_envoyer(c, TYPE, (char *)corps, n);
}
