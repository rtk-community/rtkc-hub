// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Service NTRIP : écoutes, signaux, rechargement, arrêt. Textes du journal comme l'actuel
// (docs/contrats/journaux.md).

#define _POSIX_C_SOURCE 200809L

#include "ntrip/service.h"

#include <arpa/inet.h>
#include <errno.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "commun/fichier.h"
#include "config/fichiers.h"
#include "journal/journal.h"
#include "ntrip/interne.h"

enum {
	QUOTAS_CASES = 4096,
	BASES_CASES = 1024,
};

[[nodiscard]] bool service_mandataire(const struct service *s, const struct adresse *a)
{
	for (size_t k = 0; k < s->nb_mandataires; k++) {
		if (prefixe_contient(&s->mandataires[k], a)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool service_hub(const struct service *s, const struct adresse *a)
{
	for (size_t k = 0; k < s->nb_hub; k++) {
		if (prefixe_contient(&s->hub[k], a)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool service_exemptee(const struct service *s, const struct adresse *a)
{
	for (size_t k = 0; k < s->nb_exemptees; k++) {
		if (adresse_egale(&s->exemptees[k], a)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool service_montage_connu(struct service *s, const char *montage)
{
	return montage[0] != '\0' && (sourcetable_chercher(&s->fichiers.sourcetable, montage) != nullptr ||
				       auth_chercher(&s->fichiers.source_auth, montage) != nullptr ||
				       base_chercher(s, montage) != nullptr);
}

[[nodiscard]] const char *service_dernier_arobase(const char *texte)
{
	const char *dernier = nullptr;
	for (const char *p = texte; *p != '\0'; p++) {
		// « %25 » (« % » encodé) peut cacher un « %40 » encodé deux fois (« %2540 ») : pris pour un
		// « @ » lui aussi (relecture de la PR 48).
		if (*p == '@' || (p[0] == '%' && ((p[1] == '4' && p[2] == '0') || (p[1] == '2' && p[2] == '5')))) {
			dernier = p;
		}
	}
	return dernier;
}

[[nodiscard]] bool service_montage_suspect(const char *montage)
{
	if (strpbrk(montage, "@:") != nullptr) {
		return true;
	}
	for (const char *p = strchr(montage, '%'); p != nullptr; p = strchr(p + 1, '%')) {
		if ((p[1] == '4' && p[2] == '0') || (p[1] == '3' && (p[2] == 'a' || p[2] == 'A')) ||
		    (p[1] == '2' && p[2] == '5')) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] time_t service_secondes(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
		return time(nullptr);
	}
	return t.tv_sec;
}

[[nodiscard]] int64_t service_millisecondes(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
		return (int64_t)time(nullptr) * 1000;
	}
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

[[nodiscard]] int64_t service_unix_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_REALTIME, &t) != 0) {
		return (int64_t)time(nullptr) * 1000;
	}
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

[[nodiscard]] static long delai(int64_t v)
{
	return v <= 0 || v > 86400 ? DEFAUT_DELAI_S : (long)v;
}

static void regler_delais(struct service *s)
{
	s->delai_lecture = delai(s->cfg.ntripsrv_default_read_timeout);
	s->delai_source = delai(s->cfg.source_read_timeout);
	s->delai_inactif = delai(s->cfg.idle_max_delay);
	s->delai_ecriture = delai(s->cfg.ntripsrv_default_write_timeout);
}

// Liste de préfixes de la clé `cle` (trusted_http_proxy, hub_addresses), déjà vérifiée par
// config.c. `dire` faux (contrôle préalable d'une révision du hub) : sans les lignes WARNING, que le
// rechargement écrira.
[[nodiscard]] static bool lire_prefixes(char *const *textes, size_t nb_textes, const char *cle, const char *conseil,
					struct prefixe **sortie, size_t *nb, bool dire)
{
	*sortie = nullptr;
	*nb = 0;
	if (nb_textes == 0) {
		return true;
	}
	struct prefixe *p = calloc(nb_textes, sizeof *p);
	if (p == nullptr) {
		return false;
	}
	size_t n = 0;
	for (size_t k = 0; k < nb_textes; k++) {
		if (prefixe_lire(textes[k], &p[n])) {
			if (dire && prefixe_ipv6_court(p[n].famille, p[n].octets, p[n].longueur)) {
				journal_ecrire(NIVEAU_WARNING,
					       "%s entry %zu: IPv6 prefix shorter than /96 does not cover IPv4 "
					       "peers (::ffff:a.b.c.d is compared as IPv4: add %s)",
					       cle, k + 1, conseil);
			}
			n++;
		} else if (dire) {
			journal_ecrire(NIVEAU_WARNING, "%s entry %zu ignored (unreadable prefix)", cle, k + 1);
		}
	}
	*sortie = p;
	*nb = n;
	return true;
}

// Mandataires de confiance (trusted_http_proxy) et adresses du hub (hub_addresses, auth.md § 4.3).
// Faux : mémoire épuisée, rien n'est rendu.
[[nodiscard]] static bool lire_mandataires(const struct caster_config *cfg, struct prefixe **mandataires,
					   size_t *nb_mandataires, struct prefixe **hub, size_t *nb_hub, bool dire)
{
	if (!lire_prefixes(cfg->trusted_http_proxy, cfg->nb_trusted_http_proxy, "trusted_http_proxy",
			   "0.0.0.0/0 or the IPv4 addresses", mandataires, nb_mandataires, dire)) {
		return false;
	}
	if (!lire_prefixes(cfg->hub_addresses, cfg->nb_hub_addresses, "hub_addresses", "the IPv4 addresses of the hub",
			   hub, nb_hub, dire)) {
		free(*mandataires);
		*mandataires = nullptr;
		*nb_mandataires = 0;
		return false;
	}
	return true;
}

// Au démarrage et à chaque rechargement (auth.md § 4.3), lignes WARNING : coupure allumée, API
// Protobuf en service (valeur du démarrage), sans adresse du hub ; adresse du hub que la liste de
// blocage limite (règle trouvée pour l'adresse de début de l'élément), qui ne lui est pas appliquée.
static void avertir_hub(const struct service *s)
{
	const struct caster_config *cfg = &s->cfg;
	if (cfg->blocklist_drop_on_reload && cfg->protobuf_api && cfg->nb_hub_addresses == 0) {
		journal_ecrire(NIVEAU_WARNING,
			       "blocklist_drop_on_reload is on without hub_addresses: a blocklist entry covering the "
			       "hub address would also drop the hub connection (docs/contrats/auth.md 4.3)");
	}
	for (size_t k = 0; k < cfg->nb_hub_addresses; k++) {
		struct prefixe p;
		if (!prefixe_lire(cfg->hub_addresses[k], &p)) {
			continue; // déjà dit par lire_prefixes
		}
		int32_t q = blocklist_quota(&s->fichiers.blocklist, p.famille, p.octets);
		if (q >= 0) {
			journal_ecrire(NIVEAU_WARNING,
				       "blocklist: hub address %s (hub_addresses) is limited by the blocklist (max %d), "
				       "the blocklist is not applied to it",
				       cfg->hub_addresses[k], (int)q);
		}
	}
}

// Règles IPv6 de moins de /96 de la liste de blocage qui contiennent ::ffff:0.0.0.0/96 : dites
// au chargement (10 au plus), elles ne s'appliquent pas aux IPv4 écrites en IPv6 (auth.md § 4).
static void avertir_blocklist(const struct blocklist *b)
{
	size_t vues = 0;
	for (size_t k = 0; k < b->nb; k++) {
		const struct regle_blocage *r = &b->regles[k];
		if (!prefixe_ipv6_court(r->famille, r->adresse, r->longueur)) {
			continue;
		}
		if (++vues <= 10) {
			journal_ecrire(NIVEAU_WARNING,
				       "blocklist line %lu: IPv6 prefix shorter than /96 does not cover IPv4 addresses "
				       "(::ffff:a.b.c.d is compared as IPv4: add a rule for 0.0.0.0/0 or the IPv4 addresses)",
				       r->numero);
		}
	}
	if (vues > 10) {
		journal_ecrire(NIVEAU_WARNING, "blocklist: %zu more IPv6 prefixes shorter than /96", vues - 10);
	}
}

static void accepter_cb(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int longueur, void *arg)
{
	(void)l;
	connexion_accepter(arg, fd, sa, longueur);
}

static void reprise_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct ecoute *e = arg;
	if (evconnlistener_enable(e->auditeur) != 0) {
		journal_ecrire(NIVEAU_ERR, "Can't resume listener %s", e->nom);
	}
}

// Erreur d'accept(). Plus de descripteur ou de mémoire (EMFILE, ENFILE, ENOBUFS, ENOMEM) :
// l'écoute est suspendue une seconde, sinon elle serait signalée prête sans fin (boucle à 100 %
// et journal rempli, une ligne par tour).
static void erreur_ecoute_cb(struct evconnlistener *l, void *arg)
{
	(void)l;
	struct ecoute *e = arg;
	int err = EVUTIL_SOCKET_ERROR();
	journal_ecrire(NIVEAU_ERR, "Error on listener %s: %s", e->nom, strerror(err));
	if (err == EMFILE || err == ENFILE || err == ENOBUFS || err == ENOMEM) {
		evenements_alerte(e->service, ALERTE_DESCRIPTEURS, 1);
		struct timeval seconde = {.tv_sec = 1};
		if (e->reprise != nullptr && evconnlistener_disable(e->auditeur) == 0 &&
		    event_add(e->reprise, &seconde) == 0) {
			journal_ecrire(NIVEAU_ERR, "Listener %s paused for 1 second", e->nom);
		}
	}
}

// Clé privée lisible par le groupe ou les autres : avertissement (le caster sert quand même).
static void avertir_droits_cle(const struct cfg_listen *l, unsigned int droits)
{
	if (droits != 0) {
		journal_ecrire(NIVEAU_WARNING, "TLS private key of listener %s port %u is readable by group or others (mode %03o)",
			       l->ip, (unsigned int)l->port, droits);
	}
}

[[nodiscard]] static struct ecoute *ouvrir_ecoute(struct service *s, const struct cfg_listen *l)
{
	struct adresse a;
	if (!adresse_lire(l->ip, &a)) {
		journal_ecrire(NIVEAU_ERR, "Can't open listener on line %lu: unreadable address", l->ligne);
		return nullptr;
	}
	a.port = l->port;
	// Écoute TLS : contexte d'abord (certificat illisible : écoute non ouverte, message clair).
	SSL_CTX *tls = nullptr;
	if (l->tls) {
		char *en_cause = nullptr;
		struct erreur err;
		unsigned int droits = 0;
		tls = fichiers_tls(s->chemin_config, l, &en_cause, &err, &droits);
		avertir_droits_cle(l, droits);
		if (tls == nullptr) {
			journal_ecrire(NIVEAU_ERR, "Can't open TLS listener %s port %u: %s: %s", l->ip, (unsigned int)l->port,
				       en_cause != nullptr ? en_cause : "caster.yaml", err.texte);
			fprintf(stderr, "caster : écoute TLS %s port %u : %s : %s\n", l->ip, (unsigned int)l->port,
				en_cause != nullptr ? en_cause : "caster.yaml", err.texte);
			free(en_cause);
			return nullptr;
		}
	}
	struct ecoute *e = calloc(1, sizeof *e);
	if (e == nullptr) {
		SSL_CTX_free(tls);
		return nullptr;
	}
	e->service = s;
	e->tls = tls;
	snprintf(e->ip, sizeof e->ip, "%s", l->ip);
	e->port = l->port;
	e->proxy_protocol = l->proxy_protocol;
	e->no_adm = l->no_adm;
	e->numero = ++s->ecoutes_numero;
	adresse_ecrire(&a, e->nom, sizeof e->nom);
	struct sockaddr_storage ss = {};
	socklen_t lss;
	if (a.famille == AF_INET) {
		struct sockaddr_in s4 = {.sin_family = AF_INET, .sin_port = htons(l->port)};
		memcpy(&s4.sin_addr, a.octets, 4);
		memcpy(&ss, &s4, sizeof s4);
		lss = sizeof s4;
	} else {
		struct sockaddr_in6 s6 = {.sin6_family = AF_INET6, .sin6_port = htons(l->port)};
		memcpy(&s6.sin6_addr, a.octets, 16);
		memcpy(&ss, &s6, sizeof s6);
		lss = sizeof s6;
	}
	evutil_socket_t fd = socket(a.famille, SOCK_STREAM, 0);
	if (fd < 0) {
		journal_ecrire(NIVEAU_ERR, "Can't open listener %s: %s", e->nom, strerror(errno));
		SSL_CTX_free(e->tls);
		free(e);
		return nullptr;
	}
	int un = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &un, sizeof un);
	if (a.famille == AF_INET6) {
		// « :: » n'écoute qu'en IPv6 : « 0.0.0.0 » peut écouter sur le même port.
		// Un échec est dit (rien ne le montrait) : l'écoute accepterait aussi l'IPv4 (adresses
		// « ::ffff:a.b.c.d », ramenées à l'IPv4 à l'entrée) et « 0.0.0.0 » au même port échouerait.
		if (setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &un, sizeof un) != 0) {
			journal_ecrire(NIVEAU_WARNING, "Listener %s: can't set IPV6_V6ONLY: %s", e->nom, strerror(errno));
		}
	}
	if (evutil_make_socket_nonblocking(fd) != 0 || evutil_make_socket_closeonexec(fd) != 0 ||
	    bind(fd, (struct sockaddr *)&ss, lss) != 0) {
		journal_ecrire(NIVEAU_ERR, "Can't open listener %s: %s", e->nom, strerror(errno));
		evutil_closesocket(fd);
		SSL_CTX_free(e->tls);
		free(e);
		return nullptr;
	}
	int file = l->queue_size > 0 && l->queue_size <= 1000000 ? (int)l->queue_size : 2000;
	e->auditeur = evconnlistener_new(s->base, accepter_cb, e, LEV_OPT_CLOSE_ON_FREE | LEV_OPT_CLOSE_ON_EXEC, file, fd);
	if (e->auditeur == nullptr) {
		journal_ecrire(NIVEAU_ERR, "Can't open listener %s: %s", e->nom, strerror(errno));
		evutil_closesocket(fd);
		SSL_CTX_free(e->tls);
		free(e);
		return nullptr;
	}
	evconnlistener_set_error_cb(e->auditeur, erreur_ecoute_cb);
	e->reprise = evtimer_new(s->base, reprise_cb, e);
	journal_ecrire(NIVEAU_INFO, "Opening listener %s%s", e->nom, e->tls != nullptr ? " (TLS)" : "");
	return e;
}

static void fermer_ecoute(struct ecoute *e)
{
	journal_ecrire(NIVEAU_INFO, "Closing listener %s", e->nom);
	if (e->reprise != nullptr) {
		event_free(e->reprise);
	}
	evconnlistener_free(e->auditeur);
	SSL_CTX_free(e->tls); // les connexions TLS ouvertes gardent leur référence au contexte
	free(e);
}

// Même écoute : même port et même adresse, comparée une fois lue (« ::1 » et « 0:0::1 » : la
// même ; config_meme_adresse, comme le refus des doublons au chargement).
[[nodiscard]] static bool meme_ecoute(const struct ecoute *e, const struct cfg_listen *l)
{
	return e->port == l->port && config_meme_adresse(e->ip, l->ip);
}

// Écoute gardée au rechargement : son TLS suit la nouvelle configuration. Certificat et clé
// relus à chaque rechargement (renouvellement) ; les connexions ouvertes gardent l'ancien. Faux
// si l'écoute ne peut pas servir comme demandé : TLS demandé, certificat illisible et aucun
// ancien à garder.
[[nodiscard]] static bool suivre_tls(struct service *s, struct ecoute *e, const struct cfg_listen *l,
				     struct bilan_rechargement *b)
{
	if (!l->tls) {
		if (e->tls != nullptr) {
			journal_ecrire(NIVEAU_INFO, "Listener %s: TLS turned off", e->nom);
		}
		SSL_CTX_free(e->tls);
		e->tls = nullptr;
		return true;
	}
	char *en_cause = nullptr;
	struct erreur err;
	unsigned int droits = 0;
	SSL_CTX *ctx = fichiers_tls(s->chemin_config, l, &en_cause, &err, &droits);
	avertir_droits_cle(l, droits);
	if (ctx == nullptr) {
		const char *f = en_cause != nullptr ? en_cause : "caster.yaml";
		if (e->tls != nullptr) {
			journal_ecrire(NIVEAU_ERR, "Can't reload TLS certificate of listener %s (%s: %s), keeping the previous one",
				       e->nom, f, err.texte);
			bilan_garder(b, "certificat_tls");
		} else {
			journal_ecrire(NIVEAU_ERR, "Can't turn TLS on for listener %s (%s: %s)", e->nom, f, err.texte);
		}
		free(en_cause);
		return e->tls != nullptr;
	}
	journal_ecrire(NIVEAU_INFO, "Listener %s: TLS certificate %s", e->nom, e->tls != nullptr ? "reloaded" : "loaded");
	SSL_CTX_free(e->tls);
	e->tls = ctx;
	return true;
}

enum { ECOUTE_A_FAIRE, ECOUTE_FAITE, ECOUTE_EN_ATTENTE };

// Ouvre une écoute nouvelle s'il reste la marge de descripteurs, sinon une ligne au journal.
[[nodiscard]] static struct ecoute *ouvrir_si_place(struct service *s, const struct cfg_listen *l, bool dans_la_marge)
{
	if (!acces_place_pour_une_ecoute(s, dans_la_marge)) {
		journal_ecrire(NIVEAU_ERR, "Listener %s port %u not opened: file descriptor limit reached", l->ip,
			       (unsigned int)l->port);
		return nullptr;
	}
	return ouvrir_ecoute(s, l);
}

// Ouvre les écoutes de `cfg` ; garde (« Reusing ») celles déjà ouvertes sur la même adresse et
// le même port, ferme les autres. Faux si une écoute nouvelle ne s'ouvre pas.
//
// Plafond de descripteurs (relectures des PR 7 et 8) : une écoute nouvelle n'est ouverte que s'il
// reste la marge, comptée sur les descripteurs vraiment ouverts. Les écoutes retirées par la
// nouvelle configuration ne sont fermées qu'au besoin, une à une, pour faire la place des écoutes
// nouvelles restées en attente, et seulement une fois une écoute de la nouvelle configuration
// ouverte. Si aucune ne l'est à la fin, les anciennes restent ouvertes.
[[nodiscard]] static bool ouvrir_ecoutes(struct service *s, const struct caster_config *cfg, struct bilan_rechargement *b)
{
	size_t nb = cfg->nb_listen > 0 ? cfg->nb_listen : 1;
	struct ecoute **nouvelles = calloc(nb, sizeof *nouvelles);
	unsigned char *etat = calloc(nb, 1);
	if (nouvelles == nullptr || etat == nullptr) {
		free(nouvelles);
		free(etat);
		return false;
	}
	size_t n = 0; // écoutes de la nouvelle configuration ouvertes (gardées ou nouvelles)
	bool ok = true;
	// 1. Écoutes gardées.
	for (size_t k = 0; k < cfg->nb_listen; k++) {
		const struct cfg_listen *l = &cfg->listen[k];
		for (size_t j = 0; j < s->nb_ecoutes; j++) {
			struct ecoute *v = s->ecoutes[j];
			if (v != nullptr && meme_ecoute(v, l)) {
				if (!suivre_tls(s, v, l, b)) {
					// TLS demandé sans certificat lisible ni ancien certificat (fichier changé
					// après la vérification de recharger) : l'écoute est fermée tout de suite,
					// jamais servie en clair à la place, même si aucune autre ne s'ouvre.
					fermer_ecoute(v);
					s->ecoutes[j] = nullptr;
					etat[k] = ECOUTE_FAITE;
					ok = false;
					break;
				}
				s->ecoutes[j] = nullptr;
				v->proxy_protocol = l->proxy_protocol;
				v->no_adm = l->no_adm;
				journal_ecrire(NIVEAU_INFO, "Reusing listener %s", v->nom);
				nouvelles[k] = v;
				etat[k] = ECOUTE_FAITE;
				n++;
				break;
			}
		}
	}
	// 2. Écoutes nouvelles, tant que la marge le permet ; les autres attendent.
	size_t attente = 0;
	for (size_t k = 0; k < cfg->nb_listen; k++) {
		if (etat[k] != ECOUTE_A_FAIRE) {
			continue;
		}
		if (!acces_place_pour_une_ecoute(s, false)) {
			etat[k] = ECOUTE_EN_ATTENTE;
			attente++;
			continue;
		}
		etat[k] = ECOUTE_FAITE;
		nouvelles[k] = ouvrir_ecoute(s, &cfg->listen[k]);
		n += nouvelles[k] != nullptr;
		ok = ok && nouvelles[k] != nullptr;
	}
	// 3. Écoutes en attente : place faite en fermant, une à une, les écoutes retirées.
	size_t anciennes = 0; // écoutes retirées encore ouvertes
	for (size_t j = 0; j < s->nb_ecoutes; j++) {
		anciennes += s->ecoutes[j] != nullptr;
	}
	for (size_t k = 0, j = 0; k < cfg->nb_listen && attente > 0; k++) {
		if (etat[k] != ECOUTE_EN_ATTENTE) {
			continue;
		}
		attente--;
		// Une écoute retirée n'est fermée qu'une fois une écoute de la nouvelle configuration
		// ouverte (sinon, si l'ouverture échouait, le caster resterait sans écoute). Avant
		// cela, la première écoute nouvelle prend un descripteur de la marge, un instant :
		// le rechargement est synchrone (aucun accept pendant ce temps), et la marge est
		// rendue dès qu'une écoute retirée est fermée.
		while (n > 0 && j < s->nb_ecoutes && !acces_place_pour_une_ecoute(s, false)) {
			if (s->ecoutes[j] != nullptr) {
				fermer_ecoute(s->ecoutes[j]);
				s->ecoutes[j] = nullptr;
				anciennes--;
			}
			j++;
		}
		// Dans la marge seulement si une écoute retirée la rendra (rechargement) : au
		// démarrage, rien ne serait fermé ensuite, la marge serait perdue.
		nouvelles[k] = ouvrir_si_place(s, &cfg->listen[k], n == 0 && anciennes > 0);
		n += nouvelles[k] != nullptr;
		ok = ok && nouvelles[k] != nullptr;
	}
	free(etat);
	// Jamais aucune écoute à la fin d'un rechargement si l'ancienne configuration en avait : les
	// anciennes restent alors ouvertes (le caster reste joignable, l'erreur est dite au journal).
	if (n == 0 && anciennes > 0) {
		journal_ecrire(NIVEAU_ERR, "No new listener could be opened, keeping the previous listeners");
		free(nouvelles);
		size_t m = 0;
		for (size_t j = 0; j < s->nb_ecoutes; j++) {
			if (s->ecoutes[j] != nullptr) {
				s->ecoutes[m++] = s->ecoutes[j];
			}
		}
		s->nb_ecoutes = m;
		return false;
	}
	for (size_t j = 0; j < s->nb_ecoutes; j++) {
		if (s->ecoutes[j] != nullptr) {
			fermer_ecoute(s->ecoutes[j]);
		}
	}
	free(s->ecoutes);
	size_t m = 0;
	for (size_t k = 0; k < cfg->nb_listen; k++) {
		if (nouvelles[k] != nullptr) {
			nouvelles[m++] = nouvelles[k];
		}
	}
	s->ecoutes = nouvelles;
	s->nb_ecoutes = m;
	return ok;
}

static void fermer_ecoutes(struct service *s)
{
	for (size_t j = 0; j < s->nb_ecoutes; j++) {
		fermer_ecoute(s->ecoutes[j]);
	}
	free(s->ecoutes);
	s->ecoutes = nullptr;
	s->nb_ecoutes = 0;
}

// Fonctions non encore servies : lues dans caster.yaml, ignorées en service (une ligne au
// démarrage sur la sortie d'erreur).
static void annoncer_ignores(const struct caster_config *cfg)
{
	if (cfg->nb_proxy > 0) {
		fprintf(stderr, "caster : %zu proxy amont lu(s), non servi(s) à cette étape\n", cfg->nb_proxy);
	}
	if (cfg->nb_syslog > 0 || cfg->nb_graylog > 0) {
		fprintf(stderr, "caster : syslog et graylog lus, non servis à cette étape\n");
	}
	// L'API d'administration (`/adm/…`) est servie depuis l'étape 7 (api.c, admin.c) : plus de
	// ligne ici (l'ancienne, « non servie à cette étape », était devenue fausse).
}

// Diff des points de montage entre deux sourcetables (journal de l'actuel au rechargement),
// compté dans le bilan des événements.
static void journaliser_diff(const struct sourcetable *ancienne, const struct sourcetable *nouvelle,
			     struct bilan_rechargement *b)
{
	for (size_t k = 0; k < nouvelle->nb_str; k++) {
		if (sourcetable_chercher(ancienne, nouvelle->str[k].mountpoint) == nullptr) {
			journal_ecrire(NIVEAU_INFO, "LOCAL:0 Added source %s", nouvelle->str[k].mountpoint);
			b->ajoutes++;
		}
	}
	for (size_t k = 0; k < ancienne->nb_str; k++) {
		if (sourcetable_chercher(nouvelle, ancienne->str[k].mountpoint) == nullptr) {
			journal_ecrire(NIVEAU_INFO, "LOCAL:0 Removed source %s", ancienne->str[k].mountpoint);
			b->retires++;
		}
	}
}

void bilan_garder(struct bilan_rechargement *b, const char *nom)
{
	for (size_t k = 0; k < b->nb_gardes; k++) {
		if (strcmp(b->gardes[k], nom) == 0) {
			return; // un nom une seule fois (plusieurs écoutes TLS)
		}
	}
	if (b->nb_gardes < sizeof b->gardes / sizeof b->gardes[0]) {
		b->gardes[b->nb_gardes++] = nom;
	}
}

// Recharge un fichier : en cas d'échec, l'ancienne version est gardée (écart voulu : l'actuel
// perd les identifiants des sources avec un source.auth invalide, auth.md § 3.4).
// Noms des fichiers dans les lignes « Reloading » et « Removing » : la valeur de caster.yaml,
// telle qu'écrite, comme l'actuel (« Reloading ./d/st.dat », mesuré le 02/12/2026).
[[nodiscard]] static const char *nom_sourcetable(const struct caster_config *cfg)
{
	return cfg->sourcetable_file != nullptr ? cfg->sourcetable_file : "sourcetable.dat";
}

[[nodiscard]] static const char *nom_host_auth(const struct caster_config *cfg)
{
	return cfg->host_auth_file != nullptr ? cfg->host_auth_file : "host.auth";
}

[[nodiscard]] static const char *nom_source_auth(const struct caster_config *cfg)
{
	return cfg->source_auth_file != nullptr ? cfg->source_auth_file : "source.auth";
}

static void recharger_fichiers(struct service *s, const struct caster_config *cfg, struct bilan_rechargement *b)
{
	struct erreur err;
	char *chemin;

	journal_ecrire(NIVEAU_INFO, "Reloading %s", nom_sourcetable(cfg));
	chemin = cfg->sourcetable_file != nullptr ? fichier_chemin(s->chemin_config, cfg->sourcetable_file) : nullptr;
	struct sourcetable st = {};
	if (cfg->sourcetable_file != nullptr && chemin == nullptr) {
		journal_ecrire(NIVEAU_ERR, "Can't reload sourcetable.dat: out of memory, keeping the previous one");
		bilan_garder(b, "sourcetable");
	} else if (chemin != nullptr && !sourcetable_lire_fichier(chemin, &st, &err)) {
		journal_ecrire(NIVEAU_ERR, "Can't parse line %lu in sourcetable, keeping the previous one (%s)", err.ligne,
			       err.texte);
		bilan_garder(b, "sourcetable");
	} else {
		journal_ecrire(NIVEAU_INFO, "Removing %s", nom_sourcetable(cfg));
		journaliser_diff(&s->fichiers.sourcetable, &st, b);
		table_servie_oublier(s); // avant de libérer les lignes : le corps en cache est une copie, refaite à la demande
		sourcetable_liberer(&s->fichiers.sourcetable);
		s->fichiers.sourcetable = st;
		free(s->fichiers.chemin_sourcetable);
		s->fichiers.chemin_sourcetable = chemin;
		chemin = nullptr;
	}
	free(chemin);

	journal_ecrire(NIVEAU_INFO, "Reloading %s and %s", nom_host_auth(cfg), nom_source_auth(cfg));
	struct {
		const char *cle;
		const char *nom;
		struct table_auth *table;
		char **chemin_garde;
	} auths[2] = {{cfg->host_auth_file, "host.auth", &s->fichiers.host_auth, &s->fichiers.chemin_host_auth},
		      {cfg->source_auth_file, "source.auth", &s->fichiers.source_auth, &s->fichiers.chemin_source_auth}};
	for (size_t k = 0; k < 2; k++) {
		chemin = auths[k].cle != nullptr ? fichier_chemin(s->chemin_config, auths[k].cle) : nullptr;
		struct table_auth t = {};
		if (auths[k].cle != nullptr && chemin == nullptr) {
			journal_ecrire(NIVEAU_ERR, "Can't read %s: out of memory, keeping the previous one", auths[k].nom);
			bilan_garder(b, auths[k].nom);
		} else if (chemin != nullptr && !auth_lire_fichier(chemin, &t, &err)) {
			journal_ecrire(NIVEAU_ERR, "Can't read or parse %s, keeping the previous one (line %lu: %s)",
				       auths[k].nom, err.ligne, err.texte);
			bilan_garder(b, auths[k].nom);
		} else {
			auth_liberer(auths[k].table);
			*auths[k].table = t;
			free(*auths[k].chemin_garde);
			*auths[k].chemin_garde = chemin;
			chemin = nullptr;
		}
		free(chemin);
	}

	journal_ecrire(NIVEAU_INFO, "Reloading blocklist");
	chemin = cfg->blocklist_file != nullptr ? fichier_chemin(s->chemin_config, cfg->blocklist_file) : nullptr;
	struct blocklist bl = {};
	if (cfg->blocklist_file != nullptr && chemin == nullptr) {
		journal_ecrire(NIVEAU_ERR, "Can't read blocklist: out of memory, keeping the previous one");
		bilan_garder(b, "blocklist");
	} else if (chemin != nullptr && !blocklist_lire_fichier(chemin, &bl, &err)) {
		journal_ecrire(NIVEAU_ERR, "Can't read or parse blocklist, keeping the previous one (line %lu: %s)", err.ligne,
			       err.texte);
		bilan_garder(b, "blocklist");
	} else {
		blocklist_liberer(&s->fichiers.blocklist);
		s->fichiers.blocklist = bl;
		avertir_blocklist(&s->fichiers.blocklist);
		free(s->fichiers.chemin_blocklist);
		s->fichiers.chemin_blocklist = chemin;
		chemin = nullptr;
	}
	free(chemin);

	// Comptes des rovers (extension) : ligne de journal seulement si la clé est présente (rien de
	// plus que l'actuel sinon). Fichier invalide : l'ancien est gardé, comme les autres.
	chemin = cfg->rover_auth_file != nullptr ? fichier_chemin(s->chemin_config, cfg->rover_auth_file) : nullptr;
	struct table_comptes rc = {};
	if (cfg->rover_auth_file != nullptr) {
		journal_ecrire(NIVEAU_INFO, "Reloading rover accounts");
	}
	if (cfg->rover_auth_file != nullptr && chemin == nullptr) {
		journal_ecrire(NIVEAU_ERR, "Can't read rover accounts: out of memory, keeping the previous ones");
		bilan_garder(b, "rover_auth");
	} else if (chemin != nullptr && !comptes_lire_fichier(chemin, &rc, &err)) {
		journal_ecrire(NIVEAU_ERR, "Can't read or parse rover accounts, keeping the previous ones (line %lu: %s)",
			       err.ligne, err.texte);
		bilan_garder(b, "rover_auth");
	} else {
		comptes_liberer(&s->fichiers.rover_auth);
		s->fichiers.rover_auth = rc;
		free(s->fichiers.chemin_rover_auth);
		s->fichiers.chemin_rover_auth = chemin;
		chemin = nullptr;
	}
	free(chemin);
}

[[nodiscard]] static bool meme_texte(const char *a, const char *b)
{
	return (a == nullptr && b == nullptr) || (a != nullptr && b != nullptr && strcmp(a, b) == 0);
}

// Après le rechargement des écoutes : une connexion déjà ouverte prend le `no_adm` de son écoute
// tel qu'il est maintenant (avant : celui de son arrivée, et une écoute passée à `no_adm: true`
// servait encore /adm/ aux connexions ouvertes). Écoute retirée de la configuration : plus
// d'administration sur ses connexions.
static void suivre_ecoutes(struct service *s)
{
	for (struct connexion *c = s->connexions; c != nullptr; c = c->suivante) {
		bool trouvee = false;
		for (size_t j = 0; j < s->nb_ecoutes && !trouvee; j++) {
			const struct ecoute *e = s->ecoutes[j];
			if (e != nullptr && e->numero == c->ecoute) {
				c->no_adm = e->no_adm;
				trouvee = true;
			}
		}
		if (!trouvee) {
			c->no_adm = true;
		}
	}
}

// Vrai si chaque écoute TLS de `cfg` qui n'a pas de certificat à garder (écoute nouvelle, ou
// ouverte en clair) a un certificat lisible ; sinon ligne ERR et faux.
[[nodiscard]] static bool tls_verifier(struct service *s, const struct caster_config *cfg)
{
	for (size_t k = 0; k < cfg->nb_listen; k++) {
		const struct cfg_listen *l = &cfg->listen[k];
		if (!l->tls) {
			continue;
		}
		bool garde_un = false;
		for (size_t j = 0; j < s->nb_ecoutes; j++) {
			const struct ecoute *v = s->ecoutes[j];
			garde_un = garde_un || (v != nullptr && v->tls != nullptr && meme_ecoute(v, l));
		}
		if (garde_un) {
			continue;
		}
		char *en_cause = nullptr;
		struct erreur err;
		SSL_CTX *ctx = fichiers_tls(s->chemin_config, l, &en_cause, &err, nullptr);
		if (ctx == nullptr) {
			journal_ecrire(NIVEAU_ERR, "Can't reload configuration: TLS listener %s port %u: %s: %s, keeping the previous one",
				       l->ip, (unsigned int)l->port, en_cause != nullptr ? en_cause : "caster.yaml", err.texte);
			free(en_cause);
			return false;
		}
		SSL_CTX_free(ctx);
	}
	return true;
}

// Un fichier du contrôle préalable en défaut : noté, une ligne ERR.
static void refuser_fichier(struct api_refus *r, const char *nom, const struct erreur *err)
{
	api_refus_noter(r, nom);
	if (err == nullptr) {
		journal_ecrire(NIVEAU_ERR, "Hub revision check: %s refused (out of memory)", nom);
	} else {
		journal_ecrire(NIVEAU_ERR, "Hub revision check: %s refused (line %lu: %s)", nom, err->ligne, err->texte);
	}
}

[[nodiscard]] bool service_verifier_revision(struct service *s, struct api_refus *r)
{
	*r = (struct api_refus){};
	struct caster_config cfg;
	struct erreur err;
	if (!config_lire_fichier(s->chemin_config, &cfg, &err)) {
		refuser_fichier(r, "caster.yaml", &err);
		return false;
	}
	struct prefixe *mandataires;
	size_t nb_mandataires;
	struct prefixe *hub;
	size_t nb_hub;
	if (!lire_mandataires(&cfg, &mandataires, &nb_mandataires, &hub, &nb_hub, false)) {
		refuser_fichier(r, "caster.yaml", nullptr);
		config_liberer(&cfg);
		return false;
	}
	free(mandataires);
	free(hub);
	// Certificats TLS : tous relus, même ceux d'une écoute qui garderait l'ancien (un rechargement
	// le garderait, et la révision ne serait appliquée qu'en partie).
	for (size_t k = 0; k < cfg.nb_listen; k++) {
		const struct cfg_listen *l = &cfg.listen[k];
		if (!l->tls) {
			continue;
		}
		char *en_cause = nullptr;
		SSL_CTX *ctx = fichiers_tls(s->chemin_config, l, &en_cause, &err, nullptr);
		if (ctx == nullptr) {
			api_refus_noter(r, "certificat_tls");
			journal_ecrire(NIVEAU_ERR, "Hub revision check: TLS listener %s port %u refused (%s: %s)", l->ip,
				       (unsigned int)l->port, en_cause != nullptr ? en_cause : "caster.yaml", err.texte);
		}
		free(en_cause);
		SSL_CTX_free(ctx);
	}
	char *chemin;
	if (cfg.sourcetable_file != nullptr) {
		struct sourcetable st = {};
		chemin = fichier_chemin(s->chemin_config, cfg.sourcetable_file);
		if (chemin == nullptr) {
			refuser_fichier(r, "sourcetable", nullptr);
		} else if (!sourcetable_lire_fichier(chemin, &st, &err)) {
			refuser_fichier(r, "sourcetable", &err);
		} else {
			sourcetable_liberer(&st);
		}
		free(chemin);
	}
	const struct {
		const char *cle;
		const char *nom;
	} auths[2] = {{cfg.host_auth_file, "host.auth"}, {cfg.source_auth_file, "source.auth"}};
	for (size_t k = 0; k < 2; k++) {
		if (auths[k].cle == nullptr) {
			continue;
		}
		struct table_auth t = {};
		chemin = fichier_chemin(s->chemin_config, auths[k].cle);
		if (chemin == nullptr) {
			refuser_fichier(r, auths[k].nom, nullptr);
		} else if (!auth_lire_fichier(chemin, &t, &err)) {
			refuser_fichier(r, auths[k].nom, &err);
		} else {
			auth_liberer(&t);
		}
		free(chemin);
	}
	if (cfg.blocklist_file != nullptr) {
		struct blocklist bl = {};
		chemin = fichier_chemin(s->chemin_config, cfg.blocklist_file);
		if (chemin == nullptr) {
			refuser_fichier(r, "blocklist", nullptr);
		} else if (!blocklist_lire_fichier(chemin, &bl, &err)) {
			refuser_fichier(r, "blocklist", &err);
		} else {
			blocklist_liberer(&bl);
		}
		free(chemin);
	}
	if (cfg.rover_auth_file != nullptr) {
		struct table_comptes rc = {};
		chemin = fichier_chemin(s->chemin_config, cfg.rover_auth_file);
		if (chemin == nullptr) {
			refuser_fichier(r, "rover_auth", nullptr);
		} else if (!comptes_lire_fichier(chemin, &rc, &err)) {
			refuser_fichier(r, "rover_auth", &err);
		} else {
			comptes_liberer(&rc);
		}
		free(chemin);
	}
	bool regle;
	bool filtres;
	wasm_verifier(s, &cfg, &regle, &filtres);
	if (!regle) {
		api_refus_noter(r, "wasm_regle");
	}
	if (!filtres) {
		api_refus_noter(r, "wasm_filtre");
	}
	config_liberer(&cfg);
	return r->nb == 0;
}

// Rechargement (SIGHUP, API JSON, API Protobuf), noté au journal des révisions de l'API Protobuf.
// `h` : demande du hub (appliquer_revision avec revision_hub), sinon nul.
[[nodiscard]] static enum api_resultat recharger(struct service *s, enum api_origine origine, struct demande_hub *h)
{
	// Par l'API JSON, l'actuel ne l'écrit pas (banc 05 : les lignes des fichiers, oui).
	if (origine != API_ORIGINE_API_JSON) {
		journal_ecrire(NIVEAU_INFO, "Reloading configuration");
	}
	struct caster_config cfg;
	struct erreur err;
	if (!config_lire_fichier(s->chemin_config, &cfg, &err)) {
		journal_ecrire(NIVEAU_ERR, "Can't parse configuration from %s", s->chemin_config);
		fprintf(stderr, "%s:%lu: erreur : %s (configuration précédente gardée)\n", s->chemin_config, err.ligne,
			err.texte);
		evenements_rechargement(s, "rechargement_refuse", nullptr);
		apipb_noter_revision(s, origine, API_RESULTAT_REFUSE, nullptr);
		return API_RESULTAT_REFUSE;
	}
	struct prefixe *mandataires;
	size_t nb_mandataires;
	struct prefixe *hub;
	size_t nb_hub;
	if (!lire_mandataires(&cfg, &mandataires, &nb_mandataires, &hub, &nb_hub, true)) {
		journal_ecrire(NIVEAU_ERR, "Can't reload configuration: out of memory");
		config_liberer(&cfg);
		evenements_rechargement(s, "rechargement_refuse", nullptr);
		apipb_noter_revision(s, origine, API_RESULTAT_REFUSE, nullptr);
		return API_RESULTAT_REFUSE;
	}
	// Écoute TLS sans certificat à garder (nouvelle, ou en clair jusqu'ici) dont le certificat est
	// illisible : rechargement refusé en entier, tout reste comme avant (jamais une écoute que la
	// configuration veut en TLS servie en clair). Avant les clés gardées ci-dessous, qui passent
	// de s->cfg à cfg : refusé ici, s->cfg reste entier.
	if (!tls_verifier(s, &cfg)) {
		config_liberer(&cfg);
		free(mandataires);
		free(hub);
		evenements_rechargement(s, "rechargement_refuse", nullptr);
		apipb_noter_revision(s, origine, API_RESULTAT_REFUSE, nullptr);
		return API_RESULTAT_REFUSE;
	}
	// Les clés des événements ne sont lues qu'au démarrage (contrat des événements, § 1).
	if (!meme_texte(cfg.events_socket, s->cfg.events_socket) ||
	    !meme_texte(cfg.events_key_file, s->cfg.events_key_file) ||
	    !meme_texte(cfg.events_name, s->cfg.events_name) || !meme_texte(cfg.events_gelf, s->cfg.events_gelf) ||
	    config_periode_totaux(&cfg) != config_periode_totaux(&s->cfg)) {
		journal_ecrire(NIVEAU_WARNING, "events_* keys changed: restart the caster to apply them");
		// Gardées telles qu'au démarrage, pour que le prochain rechargement compare encore à elles.
		char **garder[4][2] = {{&cfg.events_socket, &s->cfg.events_socket},
				       {&cfg.events_key_file, &s->cfg.events_key_file},
				       {&cfg.events_name, &s->cfg.events_name},
				       {&cfg.events_gelf, &s->cfg.events_gelf}};
		for (size_t k = 0; k < 4; k++) {
			free(*garder[k][0]);
			*garder[k][0] = *garder[k][1];
			*garder[k][1] = nullptr;
		}
		cfg.events_totals_period = s->cfg.events_totals_period;
		cfg.essai_events_totals_period = s->cfg.essai_events_totals_period;
	}
	// De même pour l'API Protobuf (admin-protobuf.md § 1) : allumée ou non, et son fichier d'état,
	// tels qu'au démarrage.
	if (cfg.protobuf_api != s->cfg.protobuf_api ||
	    !meme_texte(cfg.protobuf_api_state_file, s->cfg.protobuf_api_state_file)) {
		journal_ecrire(NIVEAU_WARNING, "protobuf_api keys changed: restart the caster to apply them");
		free(cfg.protobuf_api_state_file);
		cfg.protobuf_api_state_file = s->cfg.protobuf_api_state_file;
		s->cfg.protobuf_api_state_file = nullptr;
		cfg.protobuf_api = s->cfg.protobuf_api;
	}
	// Chemins des journaux : ouverts au démarrage seulement (caster-yaml.md) ; gardés tels qu'au
	// démarrage, pour que le prochain rechargement compare encore à eux.
	if (!meme_texte(cfg.log, s->cfg.log) || !meme_texte(cfg.access_log, s->cfg.access_log)) {
		journal_ecrire(NIVEAU_WARNING, "log or access_log path changed: restart the caster to apply it");
		char **garder[2][2] = {{&cfg.log, &s->cfg.log}, {&cfg.access_log, &s->cfg.access_log}};
		for (size_t k = 0; k < 2; k++) {
			free(*garder[k][0]);
			*garder[k][0] = *garder[k][1];
			*garder[k][1] = nullptr;
		}
	}
	// Les clés de ClickHouse aussi (docs/extensions/clickhouse.md § 2) : gardées telles qu'au
	// démarrage, pour que le prochain rechargement compare encore à elles. Sauf la durée de vie
	// et le plafond de taille, appliqués au client en marche (après le changement de cfg).
	if (evenements_clickhouse_change(s, &cfg)) {
		journal_ecrire(NIVEAU_WARNING, "clickhouse_* keys changed: restart the caster to apply them");
		char **garder[5][2] = {{&cfg.clickhouse_url, &s->cfg.clickhouse_url},
				       {&cfg.clickhouse_database, &s->cfg.clickhouse_database},
				       {&cfg.clickhouse_table, &s->cfg.clickhouse_table},
				       {&cfg.clickhouse_user, &s->cfg.clickhouse_user},
				       {&cfg.clickhouse_password_file, &s->cfg.clickhouse_password_file}};
		for (size_t k = 0; k < 5; k++) {
			free(*garder[k][0]);
			*garder[k][0] = *garder[k][1];
			*garder[k][1] = nullptr;
		}
		cfg.clickhouse_queue_max = s->cfg.clickhouse_queue_max;
		cfg.clickhouse_batch_max = s->cfg.clickhouse_batch_max;
		cfg.clickhouse_flush_ms = s->cfg.clickhouse_flush_ms;
		cfg.clickhouse_timeout = s->cfg.clickhouse_timeout;
		cfg.clickhouse_max_attempts = s->cfg.clickhouse_max_attempts;
	}
	bool durees_ch = cfg.clickhouse_ttl_days != s->cfg.clickhouse_ttl_days ||
			 cfg.clickhouse_max_mb != s->cfg.clickhouse_max_mb;
	struct bilan_rechargement bilan = {};
	bool ecoutes = ouvrir_ecoutes(s, &cfg, &bilan);
	if (!ecoutes) {
		journal_ecrire(NIVEAU_ERR, "Some listeners could not be opened");
	}
	suivre_ecoutes(s);
	recharger_fichiers(s, &cfg, &bilan);
	near_invalider(s); // no-near, SSR, positions, points de montage : les candidates changent
	free(s->mandataires);
	s->mandataires = mandataires;
	s->nb_mandataires = nb_mandataires;
	free(s->hub);
	s->hub = hub;
	s->nb_hub = nb_hub;
	struct caster_config ancienne = s->cfg;
	s->cfg = cfg;
	bool filtres = filtres_regler(s);
	if (!filtres) {
		// Mémoire : les filtres précédents restent (les rovers nouveaux les prennent).
		journal_ecrire(NIVEAU_ERR, "Can't reload rtcm_filter: out of memory");
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
	}
	wasm_regler(s, &bilan); // modules relus ; illisible : le précédent gardé (bilan)
	config_liberer(&ancienne);
	// Adresses des casters VBS et leur exemption du quota : un nom est résolu par un fil à part,
	// jamais dans la boucle (les connexions ouvertes gardent leurs adresses).
	vbs_regler(s, false);
	regler_delais(s);
	amont_regler(s); // relais amont ajoutés, retirés ou changés
	journal_niveau(s->cfg.log_level);
	bases_regler_brut(s); // flux bruts ajoutés ou retirés : appliqués tout de suite
	historique_regler(s); // avant acces_regler : un fichier ouvert est compté dans la part du caster
	acces_regler(s);
	avertir_hub(s); // protobuf_api tel qu'au démarrage (remis ci-dessus), liste de blocage relue
	acces_revalider(s);
	acces_couper_bloquees(s);
	// Rovers NEAR et VBS envoyés hors des bases PPP-RTK. Après acces_revalider, qui coupe tout de suite ;
	// les adresses bloquées ne sont coupées qu'au tour suivant de la boucle : leurs rovers sont déplacés
	// puis coupés, sans danger.
	near_regler_ppp(s);
	near_regler(s); // bases mises de côté ou réservées, droits retirés
	evenements_reglage(s);
	if (durees_ch) {
		evenements_clickhouse_regler(s);
	}
	s->revision++;
	// Révision du hub : adoptée seulement si tout a été appliqué (aucun fichier gardé, tous les
	// modules WebAssembly configurés chargés, même sans précédent à garder, toutes les écoutes
	// ouvertes, filtres RTCM réglés). Avant l'événement et le journal des révisions, qui la
	// montrent. Hors du hub, rien de ceci ne change le résultat ni les fichiers gardés.
	if (h != nullptr) {
		for (size_t k = 0; k < bilan.nb_gardes; k++) {
			api_refus_noter(&h->refus, bilan.gardes[k]);
		}
		if (bilan.wasm_regle_absente) {
			api_refus_noter(&h->refus, "wasm_regle");
		}
		if (bilan.wasm_filtre_absent) {
			api_refus_noter(&h->refus, "wasm_filtre");
		}
		if (!ecoutes || !filtres) {
			// Ses écoutes (`listen`) n'ont pas toutes pu être ouvertes, ou ses filtres
			// (`rtcm_filter`) n'ont pas pu être réglés (mémoire).
			api_refus_noter(&h->refus, "caster.yaml");
		}
	}
	apipb_suite_rechargement(s, h, h != nullptr && h->refus.nb == 0);
	evenements_rechargement(s, bilan.nb_gardes > 0 ? "rechargement_partiel" : "rechargement", &bilan);
	enum api_resultat r = bilan.nb_gardes > 0 ? API_RESULTAT_PARTIEL : API_RESULTAT_COMPLET;
	apipb_noter_revision(s, origine, r, &bilan);
	return r;
}

[[nodiscard]] bool service_recharger(struct service *s, bool par_api)
{
	return recharger(s, par_api ? API_ORIGINE_API_JSON : API_ORIGINE_SIGNAL, nullptr) != API_RESULTAT_REFUSE;
}

[[nodiscard]] enum api_resultat service_recharger_pb(struct service *s, struct demande_hub *h)
{
	return recharger(s, API_ORIGINE_API, h);
}

static void signal_cb(evutil_socket_t numero, short quoi, void *arg)
{
	(void)quoi;
	struct service *s = arg;
	if (numero == SIGHUP) {
		(void)service_recharger(s, false);
		return;
	}
	journal_ecrire(NIVEAU_INFO, "Caught %s signal; exiting.", numero == SIGINT ? "SIGINT" : "SIGTERM");
	journal_ecrire(NIVEAU_INFO, "Stopping caster");
	event_base_loopbreak(s->base);
}

// Jour local « AAAA-MM-JJ » de `t` moins `jours` jours (calcul à midi : hors des changements
// d'heure). Faux si l'heure locale est illisible.
[[nodiscard]] static bool jour_local(time_t t, int64_t jours, char sortie[static 11])
{
	struct tm tm;
	if (localtime_r(&t, &tm) == nullptr) {
		return false;
	}
	tm.tm_hour = 12;
	tm.tm_min = 0;
	tm.tm_sec = 0;
	tm.tm_isdst = -1;
	tm.tm_mday -= (int)jours; // 36 500 au plus (caster.yaml)
	time_t m = mktime(&tm);
	if (m == (time_t)-1 || localtime_r(&m, &tm) == nullptr) {
		return false;
	}
	return strftime(sortie, 11, "%Y-%m-%d", &tm) == 10;
}

// Lendemain de `jour` (« AAAA-MM-JJ »), calculé à midi. Faux si `jour` est illisible.
[[nodiscard]] static bool lendemain(const char *jour, char sortie[static 11])
{
	// « AAAA-MM-JJ » lu chiffre à chiffre (aucune conversion qui puisse échouer en silence).
	int v[8];
	static const size_t pos[8] = {0, 1, 2, 3, 5, 6, 8, 9};
	if (strlen(jour) != 10 || jour[4] != '-' || jour[7] != '-') {
		return false;
	}
	for (size_t k = 0; k < 8; k++) {
		char c = jour[pos[k]];
		if (c < '0' || c > '9') {
			return false;
		}
		v[k] = c - '0';
	}
	int a = ((v[0] * 10 + v[1]) * 10 + v[2]) * 10 + v[3];
	int m = v[4] * 10 + v[5];
	int j = v[6] * 10 + v[7];
	struct tm tm = {.tm_year = a - 1900, .tm_mon = m - 1, .tm_mday = j + 1, .tm_hour = 12, .tm_isdst = -1};
	time_t t = mktime(&tm);
	return t != (time_t)-1 && localtime_r(&t, &tm) != nullptr && strftime(sortie, 11, "%Y-%m-%d", &tm) == 10;
}

// Efface les journaux pour qu'aucune ligne ne dépasse `log_retention_days` jours (0 : rien).
// Un fichier daté du jour J porte des lignes écrites dès J à 0 h ; la purge suivante n'a lieu
// qu'un jour plus tard. Sont donc gardés les fichiers datés d'aujourd'hui − (N − 2) ou après :
// le plus vieux gardé a N − 2 jours pleins, N − 1 à la purge suivante, jamais N (décision du
// propriétaire du 05/12/2026 : l'âge maximal est strictement la valeur réglée ; avant, le
// fichier d'aujourd'hui − N était gardé et une ligne pouvait vivre N + 1 jours). N = 1 garde
// comme N = 2 (la limite ne dépasse jamais aujourd'hui, comme pour l'historique) : seul le
// journal courant reste, ses lignes vivent jusqu'à la rotation suivante.
static void journaux_purger(const struct service *s)
{
	char limite[11];
	char recent[11];
	time_t maintenant = time(nullptr);
	int64_t jours = s->cfg.log_retention_days >= 2 ? s->cfg.log_retention_days - 2 : 0;
	if (s->cfg.log_retention_days == 0 || !jour_local(maintenant, jours, limite) ||
	    !jour_local(maintenant, 2, recent)) {
		return;
	}
	size_t echecs;
	bool refuse;
	size_t n = journal_purger(limite, recent, &echecs, &refuse);
	if (refuse) {
		journal_ecrire(NIVEAU_WARNING, "Log files: no recent dated file, old files kept (clock may be wrong)");
	}
	if (n > 0) {
		journal_ecrire(NIVEAU_INFO, "Log files: %zu file(s) older than %lld days removed", n,
			       (long long)s->cfg.log_retention_days);
	}
	if (echecs > 0) {
		journal_ecrire(NIVEAU_WARNING, "Log files: %zu old file(s) could not be removed", echecs);
	}
	if (s->cfg.log_max_mb > 0) {
		n = journal_plafonner((uint64_t)s->cfg.log_max_mb * 1024U * 1024U, &echecs);
		if (n > 0) {
			journal_ecrire(NIVEAU_INFO, "Log files: %zu oldest file(s) removed to stay under %lld MB", n,
				       (long long)s->cfg.log_max_mb);
		}
		if (echecs > 0) {
			journal_ecrire(NIVEAU_WARNING, "Log files: %zu file(s) over the size cap could not be removed", echecs);
		}
	}
}

// Chaque minute : réouverture retentée si elle a été refusée ; au changement de jour local, les journaux sont renommés « nom.JOUR » (le jour
// qui finit) et rouverts, puis les plus anciens effacés.
static void journaux_cb(evutil_socket_t, short, void *arg)
{
	struct service *s = arg;
	// Réouverture refusée à la rotation (WARNING « Log rotation failed » écrit alors, une fois) :
	// retentée chaque minute, en silence, jusqu'à ce qu'elle réussisse.
	if (journal_reessayer() == JOURNAL_REOUVERTS) {
		journal_ecrire(NIVEAU_INFO, "Log files reopened after a failed rotation");
	}
	char jour[11];
	if (!jour_local(time(nullptr), 0, jour) || strcmp(jour, s->journal_jour) == 0) {
		return;
	}
	char fini[11];
	memcpy(fini, s->journal_jour, sizeof fini);
	memcpy(s->journal_jour, jour, sizeof jour);
	// Seul le passage au lendemain fait tourner les journaux. Un saut d'horloge (en arrière, en
	// avant, démarrage en 1970 sans horloge sauvegardée) est seulement noté : les lignes restent
	// dans le fichier courant, qui prendra le nom du jour au prochain vrai minuit.
	char suivant[11];
	if (s->cfg.log_retention_days == 0 || !lendemain(fini, suivant) || strcmp(suivant, jour) != 0) {
		return;
	}
	struct erreur err;
	if (journal_tourner(fini, &err)) {
		journal_ecrire(NIVEAU_INFO, "Log files rotated, previous day kept with suffix .%s", fini);
	} else {
		journal_ecrire(NIVEAU_WARNING, "Log rotation failed: %s", err.texte);
	}
	journaux_purger(s);
}

[[nodiscard]] static char *chemin_journal(const char *config, const char *nom, bool *ok)
{
	if (nom == nullptr) {
		return nullptr;
	}
	char *c = fichier_chemin(config, nom);
	if (c == nullptr) {
		*ok = false;
	}
	return c;
}

static void liberer(struct service *s)
{
	s->arret = true;
	while (s->connexions != nullptr) {
		connexion_fermer(s->connexions);
	}
	evenements_arreter(s); // après les connexions : leurs fins sont publiées (raison « arret »)
	historique_arreter(s); // de même : leurs lignes sont écrites
	apipb_arreter(s);
	near_liberer(s);
	if (s->near_minuterie != nullptr) {
		event_free(s->near_minuterie);
	}
	vbs_liberer(s);
	amont_liberer(s);
	filtres_liberer(s);
	wasm_service_liberer(s);
	table_servie_oublier(s);
	fermer_ecoutes(s);
	acces_liberer(s);
	for (size_t k = 0; k < sizeof s->signaux / sizeof s->signaux[0]; k++) {
		if (s->signaux[k] != nullptr) {
			event_free(s->signaux[k]);
		}
	}
	if (s->journaux_minute != nullptr) {
		event_free(s->journaux_minute);
	}
	if (s->base != nullptr) {
		event_base_free(s->base);
	}
	quotas_liberer(&s->quotas);
	free(s->bases);
	free(s->mandataires);
	free(s->hub);
	free(s->exemptees);
	fichiers_liberer(&s->fichiers);
	config_liberer(&s->cfg);
	free(s->chemin_config);
	journal_fermer();
	free(s);
	libevent_global_shutdown();
}

[[nodiscard]] int service_executer(const char *chemin_config, struct caster_config *cfg,
				   struct caster_fichiers *fichiers)
{
	struct sigaction ign = {.sa_handler = SIG_IGN};
	sigemptyset(&ign.sa_mask);
	(void)sigaction(SIGPIPE, &ign, nullptr);

	struct service *s = calloc(1, sizeof *s);
	if (s == nullptr) {
		fprintf(stderr, "caster : mémoire épuisée\n");
		config_liberer(cfg);
		fichiers_liberer(fichiers);
		return 1;
	}
	s->cfg = *cfg;
	s->fichiers = *fichiers;
	*cfg = (struct caster_config){};
	*fichiers = (struct caster_fichiers){};
	s->code_sortie = 1;
	s->chemin_config = strdup(chemin_config);
	bool ok = s->chemin_config != nullptr;
	char *jg = ok ? chemin_journal(chemin_config, s->cfg.log, &ok) : nullptr;
	char *ja = ok ? chemin_journal(chemin_config, s->cfg.access_log, &ok) : nullptr;
	struct erreur err;
	if (!ok) {
		fprintf(stderr, "caster : mémoire épuisée\n");
	} else if (!journal_ouvrir(jg, ja, s->cfg.log_level, &err)) {
		fprintf(stderr, "caster : %s\n", err.texte);
		ok = false;
	}
	free(jg);
	free(ja);
	if (!ok) {
		liberer(s);
		return 1;
	}
	// Rattrapage (journaux.md § 6) : un journal laissé d'un jour passé, caster arrêté à minuit,
	// prend son nom daté avant la première ligne de ce démarrage.
	char jour_rattrape[11];
	struct erreur err_rattrape = {};
	bool rattrape = s->cfg.log_retention_days == 0 || !jour_local(time(nullptr), 0, jour_rattrape) ||
			journal_rattraper(jour_rattrape, &err_rattrape);
	regler_delais(s);
	annoncer_ignores(&s->cfg);
	// Lignes de l'actuel au démarrage : les fichiers ont été lus par main().
	journal_ecrire(NIVEAU_INFO, "Reloading %s", nom_sourcetable(&s->cfg));
	if (!rattrape) {
		journal_ecrire(NIVEAU_WARNING, "Log rotation failed: %s", err_rattrape.texte);
	}
	journal_ecrire(NIVEAU_INFO, "Reloading %s and %s", nom_host_auth(&s->cfg), nom_source_auth(&s->cfg));
	journal_ecrire(NIVEAU_INFO, "Reloading blocklist");
	avertir_blocklist(&s->fichiers.blocklist);
	if (s->cfg.rover_auth_file != nullptr) {
		journal_ecrire(NIVEAU_INFO, "Reloading rover accounts"); // extension : seulement si la clé est là
	}
	s->debut_ms = service_millisecondes();
	s->debut_unix = time(nullptr);
	s->debut_unix_ms = service_unix_ms();
	s->bases = calloc(BASES_CASES, sizeof *s->bases);
	s->nb_cases_bases = BASES_CASES;
	s->base = event_base_new();
	ok = s->bases != nullptr && s->base != nullptr && quotas_init(&s->quotas, QUOTAS_CASES) && acces_init(s) &&
	     lire_mandataires(&s->cfg, &s->mandataires, &s->nb_mandataires, &s->hub, &s->nb_hub, true) && amont_jeton(s);
	if (ok) {
		avertir_hub(s);
		vbs_regler(s, true); // avant la boucle : résolution sur place, exemptions du quota
		ok = filtres_regler(s);
	}
	if (!ok) {
		fprintf(stderr, "caster : initialisation impossible (mémoire)\n");
		liberer(s);
		return 1;
	}
	// API Protobuf : fichier d'état lu avant d'ouvrir les écoutes ; illisible, le caster ne démarre
	// pas (admin-protobuf.md § 5.3 : lecture prudente, décision du propriétaire attendue).
	if (!apipb_demarrer(s)) {
		liberer(s);
		return 1;
	}
	struct bilan_rechargement bilan_demarrage = {};
	if (!ouvrir_ecoutes(s, &s->cfg, &bilan_demarrage) || s->nb_ecoutes == 0) {
		fprintf(stderr, "caster : écoute impossible (voir le journal)\n");
		liberer(s);
		return 1;
	}
	const int numeros[3] = {SIGTERM, SIGINT, SIGHUP};
	for (size_t k = 0; k < 3; k++) {
		s->signaux[k] = evsignal_new(s->base, numeros[k], signal_cb, s);
		if (s->signaux[k] == nullptr || event_add(s->signaux[k], nullptr) != 0) {
			fprintf(stderr, "caster : signaux impossibles à installer\n");
			liberer(s);
			return 1;
		}
	}
	// Signaux bloqués depuis le début de main() : débloqués maintenant que leurs gestionnaires
	// sont là (un signal reçu entre-temps est servi par la boucle, pas par l'action par défaut).
	sigset_t bloques;
	sigemptyset(&bloques);
	for (size_t k = 0; k < 3; k++) {
		sigaddset(&bloques, numeros[k]);
	}
	if (sigprocmask(SIG_UNBLOCK, &bloques, nullptr) != 0) {
		fprintf(stderr, "caster : signaux impossibles à débloquer\n");
		liberer(s);
		return 1;
	}
	// Rotation et effacement des journaux (journaux.md § 6) : effacement dès le démarrage.
	if (!jour_local(time(nullptr), 0, s->journal_jour)) {
		s->journal_jour[0] = '\0';
	}
	const struct timeval minute = {60, 0};
	s->journaux_minute = event_new(s->base, -1, EV_PERSIST, journaux_cb, s);
	if (s->journaux_minute == nullptr || event_add(s->journaux_minute, &minute) != 0) {
		journal_ecrire(NIVEAU_WARNING, "Log rotation disabled: can't arm its timer");
	}
	journaux_purger(s);
	historique_regler(s);   // avant la mesure : le fichier ouvert y est compté
	evenements_demarrer(s); // avant la mesure : la prise, connectée ou non, y est comptée
	wasm_regler(s, nullptr); // après les événements : un module refusé y est publié
	acces_regler(s); // part du caster mesurée maintenant : écoutes et signaux en place
	amont_regler(s); // relais amont : premiers essais dans la boucle
	if (event_base_dispatch(s->base) < 0) {
		journal_ecrire(NIVEAU_ERR, "event loop failed");
	} else {
		s->code_sortie = 0;
	}
	int code = s->code_sortie;
	liberer(s);
	return code;
}
