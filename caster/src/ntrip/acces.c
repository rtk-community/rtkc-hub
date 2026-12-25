// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Extensions d'accès du service (absentes de l'actuel, docs/extensions/acces.md) : contrôle des
// rovers par comptes (objectif 1 de docs/conception.md), bannissement progressif des adresses
// qui se trompent d'identifiants, plafond global de connexions (objectif 3). Désactivé ou sans
// effet par défaut sur ce que le banc compare : sans `rover_auth_file`, les rovers sont servis
// comme par l'actuel ; le bannissement ne s'enclenche qu'au 5ᵉ échec en une minute.

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include <openssl/crypto.h>

#include "acces/comptes.h"
#include "journal/journal.h"
#include "ntrip/interne.h"

enum {
	MESURE_MAX = 65536,       // limite au-delà de laquelle la part du caster n'est pas comptée
	// Marge : ce que le caster ouvre en passant (un fichier relu à la fois au rechargement ; la
	// résolution du nom d'un hôte VBS : /etc/hosts, socket DNS : 2), 1 place pour l'accept() qui
	// refuse une connexion au plafond, 2 de sûreté. Les journaux, eux, ne sont ouverts qu'au
	// démarrage (pas rouverts au rechargement).
	MARGE_DESCRIPTEURS = 6,
	BANS_CASES = 4096,
	SESSIONS_CASES = 1024,
	PURGE_TOURS = 60, // purge des bannissements toutes les 60 s
	TEXTE_JOURNAL = 4 * COMPTES_NOM_MAX + 8,
};

[[nodiscard]] static struct ban_reglage reglage_de(const struct caster_config *cfg)
{
	return (struct ban_reglage){
		.echecs = (uint32_t)cfg->ban_failures,
		.fenetre = cfg->ban_window,
		.premiere = cfg->ban_duration,
		.maximum = cfg->ban_max_duration,
	};
}

static void fermer_tous(const int *fds, size_t n)
{
	for (size_t k = 0; k < n; k++) {
		evutil_closesocket(fds[k]);
	}
}

static void minuterie_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct service *s = arg;
	int64_t t = service_millisecondes();
	int fds[GARDES_MAX];
	fermer_tous(fds, gardes_expirer(&s->gardes, t, fds));
	if (++s->tours_minuterie >= PURGE_TOURS) {
		s->tours_minuterie = 0;
		ban_purger(&s->bans, t);
	}
}

// Connexion entrante d'une adresse que la blocklist bloque (quota 0) ? Les connexions sortantes
// (VBS, relais amont) vont vers des hôtes de caster.yaml : jamais coupées ici. Un hôte VBS
// exempté du quota ne l'est pas non plus (comme à l'ouverture).
[[nodiscard]] static bool bloquee(const struct service *s, const struct connexion *c)
{
	return c->etat != CNX_VBS && c->etat != CNX_AMONT &&
	       blocklist_quota(&s->fichiers.blocklist, c->client.famille, c->client.octets) == 0 &&
	       !service_exemptee(s, &c->client);
}

// Première connexion marquée (rovers d'abord si `rovers`), ou nul.
[[nodiscard]] static struct connexion *premiere_marquee(const struct service *s, bool rovers)
{
	for (struct connexion *c = s->connexions; c != nullptr; c = c->suivante) {
		if (c->a_couper && (!rovers || c->etat == CNX_ROVER || (c->etat == CNX_FERMETURE && c->flux_rover))) {
			return c;
		}
	}
	return nullptr;
}

// Tour de boucle qui suit un rechargement (blocklist_drop_on_reload). Différé : la connexion de
// l'API qui a demandé le rechargement est encore en cours d'usage pendant celui-ci.
// Une passe marque les connexions à couper (un seul calcul de quota par connexion). Puis elles
// sont fermées, les rovers d'abord (un rover de l'adresse bloquée garde la raison
// adresse_bloquee, même abonné à une source bloquée), puis le reste. Fermer une source coupe
// ses rovers et peut en libérer d'autres : on cherche la marquée suivante depuis le début de
// la liste (un simple test de booléen ; chaque fermeture en retire une, la boucle finit).
static void coupe_bloquees_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct service *s = arg;
	if (!s->cfg.blocklist_drop_on_reload || s->arret) {
		return; // éteinte entre-temps (rechargement suivant), ou arrêt en cours
	}
	// Adresse du hub (hub_addresses) : jamais coupée, même bloquée (règle du propriétaire du
	// 06/12/2026, auth.md § 4.3) ; une ligne WARNING par connexion gardée le dit.
	size_t gardees = 0;
	for (struct connexion *c = s->connexions; c != nullptr; c = c->suivante) {
		c->a_couper = bloquee(s, c);
		if (c->a_couper && service_hub(s, &c->client)) {
			c->a_couper = false;
			gardees++;
			journal_ecrire(NIVEAU_WARNING,
				       "%s hub address (hub_addresses) blocked by the blocklist after reload, "
				       "connection kept",
				       c->prefixe);
		}
	}
	if (gardees > 0) {
		journal_ecrire(NIVEAU_WARNING,
			       "blocklist: %zu connection(s) of the hub kept although its address is blocked "
			       "(hub_addresses: the blocklist is not applied to it)",
			       gardees);
	}
	size_t n = 0;
	for (int tour = 0; tour < 2; tour++) {
		struct connexion *c;
		while ((c = premiere_marquee(s, tour == 0)) != nullptr) {
			journal_ecrire(NIVEAU_INFO, "%s address blocked by the blocklist after reload, dropping",
				       c->prefixe);
			c->a_couper = false;
			fin_raison(c, "adresse_bloquee");
			base_desabonner(c);
			connexion_fermer(c);
			n++;
		}
	}
	if (n > 0) {
		journal_ecrire(NIVEAU_INFO, "blocklist: %zu connection(s) of blocked addresses dropped after reload", n);
	}
}

[[nodiscard]] bool acces_init(struct service *s)
{
	// Limite de descripteurs portée au maximum permis (plafond global automatique ci-dessous).
	struct rlimit l;
	if (getrlimit(RLIMIT_NOFILE, &l) == 0 && l.rlim_cur < l.rlim_max) {
		rlim_t voulu = l.rlim_max == RLIM_INFINITY || l.rlim_max > (rlim_t)1048576 ? (rlim_t)1048576 : l.rlim_max;
		if (voulu > l.rlim_cur) {
			l.rlim_cur = voulu;
			(void)setrlimit(RLIMIT_NOFILE, &l);
		}
	}
	gardes_init(&s->gardes, GARDES_MAX);
	struct ban_reglage r = reglage_de(&s->cfg);
	if (!ban_init(&s->bans, BANS_CASES, BAN_ENTREES_MAX, &r) || !sessions_init(&s->sessions, SESSIONS_CASES)) {
		return false;
	}
	s->minuterie_acces = event_new(s->base, -1, EV_PERSIST, minuterie_cb, s);
	struct timeval seconde = {.tv_sec = 1};
	if (s->minuterie_acces == nullptr || event_add(s->minuterie_acces, &seconde) != 0) {
		return false;
	}
	s->coupe_bloquees = event_new(s->base, -1, 0, coupe_bloquees_cb, s);
	if (s->coupe_bloquees == nullptr) {
		return false;
	}
	// Réglages (plafond, budget des gardes) : acces_regler(), appelé par le service une fois ses
	// écoutes et ses signaux en place (sinon la mesure de sa part serait fausse, et ses
	// avertissements écrits deux fois).
	return true;
}

void acces_liberer(struct service *s)
{
	int fds[GARDES_MAX];
	size_t n = gardes_vider(&s->gardes, fds);
	if (n > 0) {
		journal_ecrire(NIVEAU_INFO, "Closing %zu held connection(s) of banned addresses", n);
	}
	fermer_tous(fds, n);
	if (s->coupe_bloquees != nullptr) {
		event_free(s->coupe_bloquees);
		s->coupe_bloquees = nullptr;
	}
	if (s->minuterie_acces != nullptr) {
		event_free(s->minuterie_acces);
		s->minuterie_acces = nullptr;
	}
	ban_liberer(&s->bans);
	sessions_liberer(&s->sessions);
}

// Descripteurs tenus par le caster hors clients et gardes, marge comprise (acces_regler). Comptés
// un à un (fcntl) jusqu'à la limite ; au-delà de MESURE_MAX, la limite laisse de toute façon une
// large place : estimation fixe (64 + une par écoute).
[[nodiscard]] static size_t descripteurs_ouverts(uint64_t limite)
{
	size_t ouverts = 0;
	for (int fd = 0; (uint64_t)fd < limite; fd++) {
		ouverts += fcntl(fd, F_GETFD) != -1;
	}
	return ouverts;
}

[[nodiscard]] bool acces_place_pour_une_ecoute(const struct service *s, bool dans_la_marge)
{
	struct rlimit l;
	if (getrlimit(RLIMIT_NOFILE, &l) != 0 || l.rlim_cur == RLIM_INFINITY || l.rlim_cur > MESURE_MAX) {
		return true; // limite inconnue ou très large : la place ne manque pas
	}
	// La prise des événements, pas encore connectée, prendra un descripteur : compté d'avance.
	size_t ouverts = descripteurs_ouverts((uint64_t)l.rlim_cur) + evenements_reserve(s);
	// Une écoute de plus doit laisser intacte la marge (dont l'accept() qui refuse), sauf
	// `dans_la_marge` : un descripteur libre suffit.
	return (uint64_t)ouverts + 1 + (dans_la_marge ? 0 : MARGE_DESCRIPTEURS) <= (uint64_t)l.rlim_cur;
}

[[nodiscard]] static size_t descripteurs_propres(const struct service *s, uint64_t limite)
{
	if (limite == 0 || limite > MESURE_MAX) {
		return 64 + s->nb_ecoutes;
	}
	size_t ouverts = descripteurs_ouverts(limite);
	size_t autres = s->nb_connexions + s->gardes.nb;
	return (ouverts > autres ? ouverts - autres : 0) + MARGE_DESCRIPTEURS + evenements_reserve(s);
}

void acces_regler(struct service *s)
{
	struct ban_reglage r = reglage_de(&s->cfg);
	ban_regler(&s->bans, &r);
	// Limite de descripteurs partagée entre le caster, les gardes et les clients (gardes_budget),
	// sans jamais la dépasser : la part du caster est **mesurée** (descripteurs ouverts maintenant,
	// moins les clients et les gardes : sortie standard, journaux, écoutes, libevent…), plus une
	// marge pour ce qu'il ouvre en passant (un fichier relu au rechargement, la résolution d'un nom)
	// et une place libre pour l'accept() qui refuse une connexion au plafond.
	struct rlimit l;
	uint64_t limite = getrlimit(RLIMIT_NOFILE, &l) == 0 && l.rlim_cur != RLIM_INFINITY ? (uint64_t)l.rlim_cur : 0;
	size_t propres = descripteurs_propres(s, limite);
	size_t budget_gardes;
	size_t automatique;
	gardes_budget(limite, propres, &budget_gardes, &automatique);
	gardes_regler(&s->gardes, budget_gardes);
	if (limite > 0 && limite <= propres + 1) {
		journal_ecrire(NIVEAU_WARNING, "file descriptor limit %llu too low (%zu used by the caster itself)",
			       (unsigned long long)limite, propres);
	}
	if (s->cfg.max_clients > 0) {
		s->max_clients = (size_t)s->cfg.max_clients;
		if (automatique > 0 && s->max_clients > automatique) {
			journal_ecrire(NIVEAU_WARNING,
				       "max_clients (%zu) above the file descriptor limit (%zu usable): connections may fail",
				       s->max_clients, automatique);
		}
	} else {
		s->max_clients = automatique;
	}
}

[[nodiscard]] bool acces_banni(struct service *s, const struct adresse *a)
{
	return ban_actif(&s->bans, a, service_millisecondes(), nullptr);
}

void acces_retenir(struct service *s, evutil_socket_t fd, const struct adresse *a)
{
	// Une seule connexion gardée par clé de bannissement (/64 en IPv6) : la plus récente. Un
	// client qui abandonne et se reconnecte retrouve une connexion muette (il ne boucle pas plus
	// vite) ; la précédente est fermée et sa place rendue. Budget plein : fermée aussitôt.
	int a_fermer;
	int refuse;
	gardes_ajouter(&s->gardes, fd, a, service_millisecondes(), &a_fermer, &refuse);
	if (a_fermer >= 0) {
		evutil_closesocket(a_fermer);
	}
	if (refuse >= 0) {
		evutil_closesocket(refuse);
	}
}

[[nodiscard]] bool acces_plafond(struct service *s)
{
	// Les connexions gardées des adresses bannies ne comptent pas : elles ont leur budget à part
	// (gardes_budget) et ne peuvent pas priver de place les clients légitimes.
	if (s->max_clients == 0 || s->nb_connexions < s->max_clients) {
		return false;
	}
	s->nb_trop++;
	// Chaque refus est compté (métriques, événements : evenements_alerte limite elle-même ses
	// événements à un par seconde et cumule les cas) ; seule la ligne de journal est limitée.
	evenements_alerte(s, ALERTE_MAX_CLIENTS, 1);
	time_t t = service_secondes();
	if (t != s->dernier_trop) {
		journal_ecrire(NIVEAU_WARNING, "too many connections (max %zu), %lu connection(s) dropped", s->max_clients,
			       s->nb_trop);
		s->dernier_trop = t;
		s->nb_trop = 0;
	}
	return true;
}

void acces_echec(struct connexion *c)
{
	struct service *s = c->service;
	int64_t d = ban_echec(&s->bans, &c->client, service_millisecondes());
	if (d > 0) {
		journal_ecrire(NIVEAU_WARNING, "%s banned for %lld seconds after %lld failed authentications", c->prefixe,
			       (long long)d, (long long)s->cfg.ban_failures);
		evenements_ban(c, d, s->cfg.ban_failures);
	}
	// Table pleine d'adresses bannies : échec non suivi. Une ligne par minute au plus.
	if (ban_plein(&s->bans)) {
		time_t t = service_secondes();
		if (s->dernier_plein == 0 || t - s->dernier_plein >= 60) {
			journal_ecrire(NIVEAU_WARNING, "ban table full (%d addresses): failure not tracked", BAN_ENTREES_MAX);
			evenements_alerte(s, ALERTE_TABLE_BANS, 1);
			s->dernier_plein = t;
		}
	}
	// Table pleine sous pression : une adresse avec des échecs récents a été oubliée. Une ligne par
	// minute au plus (un attaquant aux adresses innombrables ne remplit pas le journal).
	if (ban_evince_actif(&s->bans)) {
		time_t t = service_secondes();
		if (s->dernier_evince == 0 || t - s->dernier_evince >= 60) {
			journal_ecrire(NIVEAU_WARNING,
				       "ban table full (%d addresses): an address with recent failures was forgotten",
				       BAN_ENTREES_MAX);
			s->dernier_evince = t;
		}
	}
}

[[nodiscard]] static bool noter_compte(struct connexion *c, const struct compte *e, const char *montage)
{
	c->compte = strdup(e->nom);
	c->montage_compte = strdup(montage);
	c->empreinte_compte = strdup(e->empreinte.texte);
	return c->compte != nullptr && c->montage_compte != nullptr && c->empreinte_compte != nullptr;
}

// Point de montage demandé, pour le journal (écart voulu, journaux.md § 2). Si l'adresse
// demandée contenait un « @ » (ou « %40 ») : identifiants collés dans le chemin, le nom n'est
// jamais écrit en clair, connu ou non. Le dernier « @ » est dans le nom (« /nom:mdp@hôte/BASE ») :
// tout ce qui le précède devient « *** » ; il est après le « ? » (« /nom:début@reste?suite@hôte »,
// nom coupé au « ? ») : le nom entier devient « *** » (relecture de la PR 48 : plus de demi-masque,
// et un nom connu « alice:secret » n'est plus écrit). Sans « @ », un nom inconnu du caster qui
// contient « : » ou « %3A » est masqué entier (début d'identifiants) ; un nom connu reste écrit.
// « taille » vaut au moins 4 (« *** » et le nul final) : seul appel, tampon de taille fixe.
static void montage_pour_journal(const struct connexion *c, const char *montage, char *sortie, size_t taille)
{
	const char *arobase = c->arobase_chemin == CHEMIN_AROBASE_AVANT_PARAMETRES ? service_dernier_arobase(montage)
										   : nullptr;
	bool cache = c->arobase_chemin != CHEMIN_SANS_AROBASE ||
		     (service_montage_suspect(montage) && !service_montage_connu(c->service, montage));
	if (!cache) {
		journal_echapper(montage, strlen(montage), sortie, taille);
		return;
	}
	memcpy(sortie, "***", 4);
	if (arobase != nullptr) {
		journal_echapper(arobase, strlen(arobase), sortie + 3, taille - 3);
	}
}

[[nodiscard]] int acces_rover(struct connexion *c, const char *montage)
{
	struct service *s = c->service;
	const struct table_comptes *t = &s->fichiers.rover_auth;
	char me[COMPTES_MONTAGE_MAX * 4 + 8];
	montage_pour_journal(c, montage, me, sizeof me);
	// Identifiants dans l'adresse : le point de montage n'est pas publié, connu ou non.
	const char *mp = c->arobase_chemin == CHEMIN_SANS_AROBASE ? montage : nullptr;
	const char *auth = c->requete.authorization;
	if (auth == nullptr) {
		journal_ecrire(NIVEAU_INFO, "%s rover without credentials for %s, refused", c->prefixe, me);
		evenements_refus(s, c->id, &c->client, "rover", mp, nullptr, 0, "sans_identifiants");
		return 401;
	}
	char *u;
	char *p;
	size_t lp;
	if (!http_basic_decoder(auth, &u, &p, &lp)) {
		journal_ecrire(NIVEAU_INFO, "%s Can't decode Authorization", c->prefixe);
		evenements_refus(s, c->id, &c->client, "rover", mp, nullptr, 0, "authorization_illisible");
		return 401;
	}
	const struct compte *e;
	enum comptes_verdict v = comptes_verifier(t, u, p, lp, montage, &e);
	http_identifiants_liberer(u, p, lp);
	if (v == COMPTES_REFUSE) {
		// Le nom n'est pas écrit : ce pourrait être un mot de passe tapé au mauvais endroit.
		journal_ecrire(NIVEAU_INFO, "%s rover authentication failed for %s", c->prefixe, me);
		evenements_refus(s, c->id, &c->client, "rover", mp, nullptr, 0, "mot_de_passe_faux");
		acces_echec(c);
		return 401;
	}
	char ne[TEXTE_JOURNAL];
	journal_echapper(e->nom, strlen(e->nom), ne, sizeof ne);
	// Compte désactivé ou sans droit : compté comme un échec aussi. Sinon le compteur du
	// bannissement dirait, à qui essaie des mots de passe en lot, si le lot contenait le bon.
	if (v == COMPTES_DESACTIVE) {
		journal_ecrire(NIVEAU_INFO, "%s rover account %s is disabled, refused", c->prefixe, ne);
		evenements_refus(s, c->id, &c->client, "rover", mp, e->nom, strlen(e->nom), "compte_desactive");
		acces_echec(c);
		return 401;
	}
	if (v == COMPTES_SANS_DROIT) {
		journal_ecrire(NIVEAU_INFO, "%s rover account %s has no right on %s, refused", c->prefixe, ne, me);
		evenements_refus(s, c->id, &c->client, "rover", mp, e->nom, strlen(e->nom), "sans_droit");
		acces_echec(c);
		return 401;
	}
	uint32_t n = sessions_nombre(&s->sessions, e->nom);
	if (e->sessions_max >= 0 && n >= (uint32_t)e->sessions_max) {
		journal_ecrire(NIVEAU_INFO, "%s rover account %s: session limit reached (%u), refused", c->prefixe, ne,
			       (unsigned int)n);
		evenements_refus(s, c->id, &c->client, "rover", mp, e->nom, strlen(e->nom), "plafond_sessions");
		return 403;
	}
	if (!noter_compte(c, e, montage)) {
		journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		return 403;
	}
	journal_ecrire(NIVEAU_INFO, "%s rover account %s accepted for %s", c->prefixe, ne, me);
	return 0;
}

[[nodiscard]] bool acces_session_ouvrir(struct connexion *c)
{
	if (c->compte != nullptr && !c->session_comptee) {
		c->session_comptee = sessions_ajouter(&c->service->sessions, c->compte);
		return c->session_comptee; // mémoire épuisée : session refusée (jamais hors plafond)
	}
	return true;
}

void acces_session_rendre(struct connexion *c)
{
	if (c->session_comptee) {
		sessions_retirer(&c->service->sessions, c->compte);
		c->session_comptee = false;
	}
}

void acces_session_fermer(struct connexion *c)
{
	acces_session_rendre(c);
	free(c->compte);
	if (c->montage_compte != nullptr) {
		// Copie du chemin demandé : elle peut porter des identifiants (« /nom:motdepasse@hôte/BASE »).
		OPENSSL_cleanse(c->montage_compte, strlen(c->montage_compte));
	}
	free(c->montage_compte);
	free(c->empreinte_compte);
	c->compte = nullptr;
	c->montage_compte = nullptr;
	c->empreinte_compte = nullptr;
}

[[nodiscard]] const struct compte *acces_compte(const struct service *s, const struct connexion *c)
{
	const struct compte *e = c->compte != nullptr ? comptes_chercher(&s->fichiers.rover_auth, c->compte) : nullptr;
	return e != nullptr && e->sessions_max != 0 && strcmp(e->empreinte.texte, c->empreinte_compte) == 0 ? e : nullptr;
}

// Le fichier des comptes (rechargé) admettrait-il encore cette session ?
[[nodiscard]] static bool encore_admise(const struct service *s, const struct connexion *c)
{
	const struct table_comptes *t = &s->fichiers.rover_auth;
	// Point de montage public (ligne « public ») : la session reste, avec ou sans compte.
	if (c->montage_compte != nullptr && comptes_public(t, c->montage_compte)) {
		return true;
	}
	// Sans compte : session ouverte avant le contrôle, ou point de montage plus public.
	const struct compte *e = acces_compte(s, c);
	return e != nullptr && comptes_droit(t, e, c->montage_compte);
}

void acces_revalider(struct service *s)
{
	if (s->fichiers.chemin_rover_auth == nullptr) {
		return; // contrôle désactivé : toutes les sessions restent
	}
	struct connexion *c = s->connexions;
	while (c != nullptr) {
		struct connexion *suivante = c->suivante;
		// Rover servi, ou rover en train de vider sa file avant de fermer (fin de sa source) : son
		// reste de flux n'est plus envoyé si le fichier ne l'admet plus.
		bool rover = c->etat == CNX_ROVER || (c->etat == CNX_FERMETURE && c->flux_rover);
		if (rover && !encore_admise(s, c)) {
			journal_ecrire(NIVEAU_INFO, "%s rover session no longer allowed after reload, dropping", c->prefixe);
			fin_raison(c, "plus_autorise");
			base_desabonner(c);
			connexion_fermer(c);
		}
		c = suivante;
	}
}

void acces_couper_bloquees(struct service *s)
{
	if (s->cfg.blocklist_drop_on_reload && s->coupe_bloquees != nullptr) {
		event_active(s->coupe_bloquees, EV_TIMEOUT, 1);
	}
}
