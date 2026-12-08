// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Événements du service (docs/contrats/evenements.md) : construits ici à partir de l'état des
// connexions, écrits sur la prise par evt/prise.c (`events_socket`), envoyés en GELF par
// evt/gelf.c (`events_gelf`) et mis en file vers ClickHouse par stats/clickhouse.c
// (`clickhouse_url`). Sans ces trois clés, s->evt est nul et
// chaque fonction ne fait rien : le service se comporte exactement comme sans ce module.
// Rien ici n'attend : une prise absente ou pleine jette l'événement (compté) ; la file vers
// ClickHouse est bornée (la plus ancienne entrée jetée, comptée).

#define _POSIX_C_SOURCE 200809L

#include <event2/event.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "commun/fichier.h"
#include "evt/evt.h"
#include "evt/gelf.h"
#include "evt/prise.h"
#include "evt/totaux.h"
#include "journal/journal.h"
#include "stats/clickhouse.h"
#include "stats/lot.h"
#include "ntrip/interne.h"

enum {
	TOURS_DEBANS = 10,      // fin des bannissements vue toutes les 10 s au plus (contrat § 4.5)
	TOURS_CLES = 3600,      // âge de la clé vu toutes les heures (contrat § 5.4)
	TOTAUX_PAR_SECONDE = 100, // rovers.totaux écrits au plus par seconde (la prise n'est pas noyée)
};

static const char *const RAISONS_ALERTE[EVENEMENTS_ALERTES] = {
	[ALERTE_MAX_CLIENTS] = "max_clients",
	[ALERTE_TABLE_BANS] = "table_bans_pleine",
	[ALERTE_DESCRIPTEURS] = "descripteurs",
	[ALERTE_MEMOIRE] = "memoire",
	[ALERTE_CLE] = "cle_changee",
	[ALERTE_TLS] = "tls_poignee",
	[ALERTE_WASM] = "wasm_erreurs",
	[ALERTE_WASM_ECART] = "wasm_mis_de_cote",
};

struct ban_attente {
	struct adresse adresse;
	int64_t fin_ms; // horloge monotone
};

struct evenements {
	struct evt_contexte x;
	struct evt_hmac hmac;     // HMAC des pseudonymes préparé une fois par clé
	bool hmac_pret;
	bool avec_prise;          // events_socket posée (sinon : GELF seul, prise jamais ouverte)
	bool avec_gelf;           // events_gelf posée
	struct evt_prise prise;
	struct gelf gelf;         // events_gelf (docs/extensions/historique-gelf.md § 2)
	struct clickhouse *ch;    // clickhouse_url donnée et client prêt ; nul sinon
	struct event *minuterie;
	unsigned int tours;
	char *chemin_cles;
	struct ban_attente *bans; // bannissements dont la fin n'a pas encore été publiée
	size_t nb_bans;
	size_t cap_bans;
	time_t alerte_derniere[EVENEMENTS_ALERTES];
	uint64_t alerte_compte[EVENEMENTS_ALERTES];
	time_t wasm_derniere[WASM_CROCHETS][WASM_ERREURS];
	uint64_t wasm_compte[WASM_CROCHETS][WASM_ERREURS];
	// Totaux de rovers (contrat § 4.7).
	struct totaux totaux;
	int64_t periode_s;           // durée d'une période (events_totals_period)
	struct totaux_case *a_ecrire; // cases de la période finie, écrites peu à peu
	size_t nb_a_ecrire;
	size_t deja_ecrites;
	char periode_ecrite[EVT_HEURE_TAILLE];
};

// ---------------------------------------------------------------------------------------------

[[nodiscard]] static int64_t unix_ms(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_REALTIME, &t) != 0) {
		return 0;
	}
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Événement perdu pour la prise (jeté avant d'être écrit) : compté seulement si la prise existe
// (caster_events_dropped_total : pertes de la prise ; GELF seul, il reste à 0).
static void jeter_prise(struct evenements *v, enum evt_jet raison)
{
	if (v->avec_prise) {
		evt_prise_jeter(&v->prise, raison);
	}
}

// Événement perdu pour la sortie GELF aussi (jeté avant d'être écrit).
static void jeter_gelf(struct evenements *v)
{
	if (v->avec_gelf) {
		v->gelf.jetes++;
	}
}

// Écrit l'événement sur la prise, et l'envoie en GELF ; vrai s'il est parti sur la prise (sinon
// jeté et compté). Ni l'une ni l'autre n'attend.
[[nodiscard]] static bool emettre(struct service *s, const struct evt *e)
{
	struct evenements *v = s->evt;
	char heure[EVT_HEURE_TAILLE];
	evt_heure(0, heure);
	char m[EVT_TAILLE_MAX];
	size_t n;
	if (!evt_ecrire(&v->x, e, heure, m, sizeof m, &n)) {
		jeter_prise(v, EVT_JET_INVALIDE); // ne devrait pas arriver : champs bornés, raisons fixes
		jeter_gelf(v);
		return false;
	}
	clickhouse_ajouter(v->ch, m, n); // file bornée, jamais d'attente (sans effet si nul)
	if (v->avec_gelf) {
		(void)gelf_envoyer(&v->gelf, m, n, v->x.caster, unix_ms()); // jeté : compté par gelf
	}
	return v->avec_prise && evt_prise_envoyer(&v->prise, m, n);
}

// Événement jeté avant d'être écrit (mémoire, retard) : son numéro est pris quand même, pour que
// les trous de `seq` correspondent toujours aux événements jetés (contrat § 3).
static void jeter(struct evenements *v, enum evt_jet raison)
{
	v->x.seq++;
	jeter_prise(v, raison);
	jeter_gelf(v);
}

static void empreinte_adresse(const struct evenements *v, const struct adresse *a, char hex[EVT_HEX + 1])
{
	char t[ADRESSE_TEXTE_MAX];
	evt_adresse_texte(a, t, sizeof t);
	if (v->hmac_pret) {
		evt_empreinte_preparee(&v->hmac, "adresse", t, strlen(t), hex);
	} else {
		evt_empreinte(&v->x.cles, "adresse", t, strlen(t), hex);
	}
}

static void empreinte_compte(const struct evenements *v, const char *nom, size_t n, char hex[EVT_HEX + 1])
{
	if (v->hmac_pret) {
		evt_empreinte_preparee(&v->hmac, "compte", nom, n, hex);
	} else {
		evt_empreinte(&v->x.cles, "compte", nom, n, hex);
	}
}

// HMAC des pseudonymes préparé avec la clé en cours (démarrage, changement de clé). En cas
// d'échec (mémoire), chaque empreinte le prépare elle-même : plus lent, même résultat.
static void preparer_hmac(struct evenements *v)
{
	if (v->hmac_pret) {
		evt_hmac_liberer(&v->hmac);
	}
	v->hmac_pret = evt_hmac_preparer(&v->hmac, &v->x.cles);
}

static void dire_dossier(const struct erreur *err)
{
	if (erreur_presente(err)) {
		journal_ecrire(NIVEAU_WARNING, "Events: key file written, but %s", err->texte);
	}
}

[[nodiscard]] static int64_t depuis(int64_t debut_ms)
{
	int64_t d = service_millisecondes() - debut_ms;
	return d > 0 ? d : 0;
}

[[nodiscard]] static bool meme_texte_evt(const char *a, const char *b)
{
	return (a == nullptr && b == nullptr) || (a != nullptr && b != nullptr && strcmp(a, b) == 0);
}

[[nodiscard]] static int64_t entier(uint64_t v)
{
	return v > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)v;
}

// Révision du hub en vigueur (config.revision) : absente sans elle. L'API refuse tout numéro
// au-delà de 2⁵³ − 1 (API_REVISION_HUB_MAX) ; un fichier d'état écrit à la main peut en porter un
// plus grand (jusqu'à 2⁶⁴ − 1) : un événement ne porte pas d'entier au-delà de 2⁵³ − 1 (contrat
// § 3), il est donc plafonné à cette valeur.
[[nodiscard]] static int64_t revision_hub(const struct service *s)
{
	uint64_t v = apipb_revision_hub(s, nullptr);
	if (v == 0) {
		return EVT_ABSENT;
	}
	return v > (UINT64_C(1) << 53) - 1 ? (INT64_C(1) << 53) - 1 : (int64_t)v;
}

// ---------------------------------------------------------------------------------------------
// Prise, clés, minuterie.

static void prise_connectee(struct service *s)
{
	struct evenements *v = s->evt;
	struct evt e;
	evt_preparer(&e, EVT_CONFIG_REVISION, EVT_MOD_EVT, "prise_connectee");
	e.revision = entier(s->revision);
	e.revision_hub = revision_hub(s);
	e.jetes = entier(v->prise.jetes);
	// Remis à zéro seulement si ce message est parti : sinon les jetés (lui compris) restent
	// comptés pour la connexion suivante.
	if (emettre(s, &e)) {
		evt_prise_remettre_jetes(&v->prise);
	}
}

static void changer_cle(struct service *s)
{
	struct evenements *v = s->evt;
	char date[9];
	evt_date(evt_jour(), date);
	struct evt_cles nouvelles;
	struct erreur err;
	if (!evt_cles_creer(v->chemin_cles, date, &nouvelles, &err)) {
		journal_ecrire(NIVEAU_ERR, "Events: can't change the key (%s), keeping the current one", err.texte);
		return;
	}
	evt_cles_effacer(&v->x.cles);
	v->x.cles = nouvelles;
	evt_cles_effacer(&nouvelles);
	preparer_hmac(v);
	journal_ecrire(NIVEAU_INFO, "Events: key changed");
	dire_dossier(&err);
	evenements_alerte(s, ALERTE_CLE, 1);
}

static void voir_debans(struct service *s, bool tous, const char *raison)
{
	struct evenements *v = s->evt;
	int64_t t = service_millisecondes();
	size_t k = 0;
	while (k < v->nb_bans) {
		if (!tous && v->bans[k].fin_ms > t) {
			k++;
			continue;
		}
		char a[EVT_HEX + 1];
		empreinte_adresse(v, &v->bans[k].adresse, a);
		struct evt e;
		evt_preparer(&e, EVT_ACCES_UNBAN, EVT_MOD_ACCES, raison);
		e.adresse = a;
		(void)emettre(s, &e);
		v->bans[k] = v->bans[--v->nb_bans];
	}
}

[[nodiscard]] static int64_t maintenant_utc(void)
{
	time_t t = time(nullptr);
	return t > 0 ? (int64_t)t : 0;
}

// Heure UTC « AAAA-MM-JJTHH:MM:SS.000Z » d'un instant en secondes depuis 1970.
static void heure_de(int64_t secondes, char heure[EVT_HEURE_TAILLE])
{
	time_t t = (time_t)secondes;
	struct tm tm;
	if (gmtime_r(&t, &tm) == nullptr || strftime(heure, EVT_HEURE_TAILLE, "%Y-%m-%dT%H:%M:%S.000Z", &tm) == 0) {
		static const char ZERO[] = "1970-01-01T00:00:00.000Z";
		static_assert(sizeof ZERO == EVT_HEURE_TAILLE);
		memcpy(heure, ZERO, sizeof ZERO);
	}
}

// Fin d'une période : les cases à publier sont calculées, puis écrites peu à peu.
static void finir_periode(struct service *s, int64_t nouvelle)
{
	struct evenements *v = s->evt;
	if (v->totaux.debordes > 0) {
		journal_ecrire(NIVEAU_WARNING, "Events: rover totals incomplete for this period (%llu entries not kept)",
			       (unsigned long long)v->totaux.debordes);
	}
	struct totaux_case *cases;
	size_t nb;
	char debut[EVT_HEURE_TAILLE];
	heure_de(v->totaux.periode * v->periode_s, debut);
	if (!totaux_calculer(&v->totaux, nouvelle, &cases, &nb)) {
		journal_ecrire(NIVEAU_ERR, "Events: out of memory, rover totals of this period dropped");
	} else if (nb > 0) {
		// Une période précédente pas encore écrite (période très courte) : ce qui reste est jeté
		// et compté, plutôt que de mélanger deux périodes.
		for (size_t k = v->deja_ecrites; k < v->nb_a_ecrire; k++) {
			jeter(v, EVT_JET_RETARD);
		}
		free(v->a_ecrire);
		v->a_ecrire = cases;
		v->nb_a_ecrire = nb;
		v->deja_ecrites = 0;
		memcpy(v->periode_ecrite, debut, sizeof debut);
	}
}

static void ecrire_totaux(struct service *s)
{
	struct evenements *v = s->evt;
	for (int k = 0; k < TOTAUX_PAR_SECONDE && v->deja_ecrites < v->nb_a_ecrire; k++) {
		const struct totaux_case *c = &v->a_ecrire[v->deja_ecrites++];
		char lat[16];
		char lon[16];
		totaux_texte(c->clat, c->precision, lat, sizeof lat);
		totaux_texte(c->clon, c->precision, lon, sizeof lon);
		struct evt e;
		evt_preparer(&e, EVT_ROVERS_TOTAUX, EVT_MOD_EVT, "totaux_periode");
		e.periode = v->periode_ecrite;
		e.resolution = c->precision;
		e.lat = lat;
		e.lon = lon;
		e.nombre = c->nombre;
		(void)emettre(s, &e);
	}
	if (v->deja_ecrites == v->nb_a_ecrire && v->a_ecrire != nullptr) {
		free(v->a_ecrire);
		v->a_ecrire = nullptr;
		v->nb_a_ecrire = 0;
		v->deja_ecrites = 0;
	}
}

void evenements_gga(struct connexion *c, const char *ligne, size_t n)
{
	struct evenements *v = c->service->evt;
	int32_t clat;
	int32_t clon;
	if (v == nullptr || !totaux_gga(ligne, n, &clat, &clon)) {
		return;
	}
	// Période déjà finie, pas encore calculée (la minuterie le fait au plus 1 s plus tard, hors du
	// chemin de lecture des rovers) : cette GGA n'est pas comptée (jamais dans la mauvaise période ;
	// le rover compte à sa GGA suivante). Horloge qui recule : comptée dans la période en cours.
	if (totaux_periode_finie(&v->totaux, maintenant_utc() / v->periode_s)) {
		return;
	}
	// Compte authentifié s'il y en a un (`compte` n'est posé qu'après un contrôle réussi du fichier
	// des comptes), sinon l'adresse : contrat § 4.7.
	totaux_ajouter(&v->totaux, clat, clon, totaux_identite(c->compte, &c->client));
}

static void minuterie_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	struct service *s = arg;
	struct evenements *v = s->evt;
	v->tours++;
	if (v->avec_prise && evt_prise_essayer(&v->prise, service_secondes())) {
		prise_connectee(s);
	}
	if (v->tours % TOURS_DEBANS == 0) {
		voir_debans(s, false, "fin_duree");
	}
	if (v->tours % TOURS_CLES == 0 && evt_cle_a_changer(v->x.cles.date, evt_jour())) {
		changer_cle(s);
	}
	// Une période ne finit que vers l'avant : une horloge qui recule ne republie rien (§ 4.7).
	int64_t p = maintenant_utc() / v->periode_s;
	if (totaux_periode_finie(&v->totaux, p)) {
		finir_periode(s, p);
	}
	ecrire_totaux(s);
}

static void liberer_evt(struct evenements *v)
{
	if (v->minuterie != nullptr) {
		event_free(v->minuterie);
	}
	evt_prise_fermer(&v->prise);
	if (v->avec_gelf) {
		gelf_fermer(&v->gelf);
	}
	clickhouse_liberer(v->ch);
	if (v->hmac_pret) {
		evt_hmac_liberer(&v->hmac);
	}
	evt_cles_effacer(&v->x.cles);
	free(v->chemin_cles);
	free(v->bans);
	totaux_liberer(&v->totaux);
	free(v->a_ecrire);
	free(v);
}

// Durée de vie hors de la règle des 6 mois (note des modules § 7.1) : dite au journal.
static void dire_duree_clickhouse(int64_t ttl_jours)
{
	if (ttl_jours == 0) {
		journal_ecrire(NIVEAU_NOTICE, "ClickHouse: clickhouse_ttl_days is 0, rows are never deleted by age");
	} else if (ttl_jours > CH_TTL_DEFAUT_JOURS) {
		journal_ecrire(NIVEAU_NOTICE, "ClickHouse: clickhouse_ttl_days is %lld, over the %d days (6 months) rule",
			       (long long)ttl_jours, (int)CH_TTL_DEFAUT_JOURS);
	}
}

// Client ClickHouse (docs/extensions/clickhouse.md). Une erreur (mot de passe illisible,
// mémoire) l'éteint, avec une ligne ERR ; les événements continuent vers la prise.
static void demarrer_clickhouse(struct service *s)
{
	const struct caster_config *cfg = &s->cfg;
	struct evenements *v = s->evt;
	if (cfg->clickhouse_url == nullptr) {
		return;
	}
	char mdp[CH_MOT_DE_PASSE_MAX + 1] = "";
	struct erreur err;
	if (cfg->clickhouse_password_file != nullptr) {
		char *chemin = fichier_chemin(s->chemin_config, cfg->clickhouse_password_file);
		char *texte = nullptr;
		size_t n = 0;
		bool lu = chemin != nullptr && fichier_lire(chemin, CH_MOT_DE_PASSE_MAX + 2, &texte, &n, &err);
		if (chemin == nullptr) {
			erreur_fixer(&err, 0, "mémoire épuisée");
		} else if (!lu) {
			// Le message de fichier_lire recopie le chemin : la clé est secrète (chemin compris).
			erreur_fixer(&err, 0, "fichier absent, illisible ou trop gros");
		}
		lu = lu && ch_mot_de_passe_lire(texte, n, mdp, &err);
		fichier_liberer(texte, n);
		free(chemin);
		if (!lu) {
			// Le message dit pourquoi, sans jamais recopier le contenu du fichier.
			journal_ecrire(NIVEAU_ERR, "ClickHouse: password file refused (%s), ClickHouse disabled", err.texte);
			OPENSSL_cleanse(mdp, sizeof mdp);
			return;
		}
	}
	struct clickhouse_reglage r = {
		.url = cfg->clickhouse_url,
		.base = cfg->clickhouse_database != nullptr ? cfg->clickhouse_database : "caster",
		.table = cfg->clickhouse_table != nullptr ? cfg->clickhouse_table : "evenements",
		.utilisateur = cfg->clickhouse_user,
		.mot_de_passe = mdp[0] != '\0' ? mdp : nullptr,
		.file_max = (size_t)cfg->clickhouse_queue_max,
		.lot_max = (size_t)cfg->clickhouse_batch_max,
		.intervalle_ms = cfg->clickhouse_flush_ms,
		.delai_s = cfg->clickhouse_timeout,
		.ttl_jours = cfg->clickhouse_ttl_days,
		.essais_max = (uint32_t)cfg->clickhouse_max_attempts,
		.plafond_mo = cfg->clickhouse_max_mb,
	};
	v->ch = clickhouse_creer(s->base, &r, &err);
	OPENSSL_cleanse(mdp, sizeof mdp);
	if (v->ch == nullptr) {
		journal_ecrire(NIVEAU_ERR, "ClickHouse: can't start (%s), ClickHouse disabled", err.texte);
		return;
	}
	journal_ecrire(NIVEAU_INFO, "ClickHouse: writing events to table %s.%s", r.base, r.table);
	dire_duree_clickhouse(cfg->clickhouse_ttl_days);
}

void evenements_demarrer(struct service *s)
{
	const struct caster_config *cfg = &s->cfg;
	if (cfg->events_socket == nullptr && cfg->events_gelf == nullptr && cfg->clickhouse_url == nullptr) {
		return; // module éteint : rien, pas même une ligne de journal
	}
	struct evenements *v = calloc(1, sizeof *v);
	char *prise = cfg->events_socket != nullptr ? fichier_chemin(s->chemin_config, cfg->events_socket) : nullptr;
	if (v == nullptr || (cfg->events_socket != nullptr && prise == nullptr)) {
		journal_ecrire(NIVEAU_ERR, "Events: out of memory, events disabled");
		free(prise);
		free(v);
		return;
	}
	v->prise.fd = -1; // jamais ouverte sans events_socket (GELF seul)
	v->gelf.fd = -1;
	v->chemin_cles = fichier_chemin(s->chemin_config, cfg->events_key_file);
	bool ok = v->chemin_cles != nullptr;
	if (ok && prise != nullptr) {
		v->avec_prise = evt_prise_init(&v->prise, prise);
		if (!v->avec_prise) {
			journal_ecrire(NIVEAU_ERR, "Events: socket path empty or longer than %d bytes, events disabled",
				       EVT_PRISE_CHEMIN_MAX);
			ok = false;
		}
	}
	free(prise);
	if (ok && cfg->events_gelf != nullptr) {
		struct erreur err;
		v->avec_gelf = gelf_ouvrir(&v->gelf, cfg->events_gelf, &err);
		if (v->avec_gelf) {
			journal_ecrire(NIVEAU_INFO, "Events: GELF output to %s (UDP)", v->gelf.texte);
		} else {
			// La prise ou ClickHouse, s'ils sont là, servent encore : seule la sortie GELF est éteinte.
			journal_ecrire(NIVEAU_ERR, "Events: GELF output disabled (%s)", err.texte);
			ok = v->avec_prise || cfg->clickhouse_url != nullptr;
		}
	}
	if (ok) {
		struct erreur err;
		bool absent = false;
		if (!evt_cles_lire(v->chemin_cles, &v->x.cles, &absent, &err)) {
			if (absent) {
				char date[9];
				evt_date(evt_jour(), date);
				if (evt_cles_creer(v->chemin_cles, date, &v->x.cles, &err)) {
					journal_ecrire(NIVEAU_INFO, "Events: key file created");
					dire_dossier(&err);
				} else {
					journal_ecrire(NIVEAU_ERR, "Events: key file can't be created (%s), events disabled",
						       err.texte);
					ok = false;
				}
			} else {
				journal_ecrire(NIVEAU_ERR, "Events: key file refused (%s), events disabled", err.texte);
				ok = false;
			}
		}
	}
	unsigned char hasard[8];
	if (ok && RAND_bytes(hasard, sizeof hasard) != 1) {
		journal_ecrire(NIVEAU_ERR, "Events: no random source, events disabled");
		ok = false;
	}
	if (ok) {
		snprintf(v->x.caster, sizeof v->x.caster, "%s", cfg->events_name);
		static const char HEX[] = "0123456789abcdef";
		for (size_t k = 0; k < sizeof hasard; k++) {
			v->x.instance[2 * k] = HEX[hasard[k] >> 4];
			v->x.instance[2 * k + 1] = HEX[hasard[k] & 15];
		}
		v->x.instance[16] = '\0';
		v->minuterie = event_new(s->base, -1, EV_PERSIST, minuterie_cb, s);
		struct timeval seconde = {.tv_sec = 1};
		if (v->minuterie == nullptr || event_add(v->minuterie, &seconde) != 0) {
			journal_ecrire(NIVEAU_ERR, "Events: out of memory, events disabled");
			ok = false;
		}
	}
	if (!ok) {
		liberer_evt(v);
		return;
	}
	s->evt = v;
	preparer_hmac(v);
	v->periode_s = config_periode_totaux(cfg);
	totaux_init(&v->totaux, TOTAUX_ROVERS_MAX, maintenant_utc() / v->periode_s);
	demarrer_clickhouse(s);
	// La prise d'abord : l'alerte d'un changement de clé au démarrage peut ainsi être publiée.
	if (v->avec_prise && evt_prise_essayer(&v->prise, service_secondes())) {
		prise_connectee(s);
	}
	if (evt_cle_a_changer(v->x.cles.date, evt_jour())) {
		changer_cle(s);
	}
}

void evenements_arreter(struct service *s)
{
	if (s->evt != nullptr) {
		liberer_evt(s->evt);
		s->evt = nullptr;
	}
}

[[nodiscard]] size_t evenements_reserve(const struct service *s)
{
	if (s->evt == nullptr) {
		return 0;
	}
	// La prise pas encore connectée, et ClickHouse : sa connexion (une seule à la fois), plus les
	// prises UDP d'evdns quand l'hôte est un nom.
	size_t n = s->evt->avec_prise && !evt_prise_connectee(&s->evt->prise) ? 1 : 0;
	return n + clickhouse_descripteurs(s->evt->ch);
}

// ---------------------------------------------------------------------------------------------
// Événements.

void evenements_source_up(struct connexion *c, bool ntrip2, bool chunked)
{
	struct service *s = c->service;
	if (s->evt == nullptr || c->base == nullptr) {
		return;
	}
	c->debut_ms = service_millisecondes();
	char a[EVT_HEX + 1];
	empreinte_adresse(s->evt, &c->client, a);
	struct evt e;
	// Relais amont : sa propre raison ; jamais de compte (ses identifiants ne sortent pas du caster).
	evt_preparer(&e, EVT_SOURCE_UP, EVT_MOD_NTRIP, c->amont != nullptr ? "relais_connecte" : "source_acceptee");
	e.connexion = entier(c->id);
	e.montage = c->base->mountpoint;
	e.protocole = ntrip2 ? "ntrip2" : "ntrip1";
	e.chunked = chunked ? 1 : 0;
	e.adresse = a;
	e.compte = c->evt_compte[0] != '\0' ? c->evt_compte : nullptr;
	(void)emettre(s, &e);
}

void evenements_relais_refus(struct connexion *c, const char *montage, const char *raison, int statut,
			     unsigned int echecs)
{
	struct service *s = c->service;
	metriques_refus_amont(&s->metriques, raison); // même module des événements éteint
	if (s->evt == nullptr) {
		return;
	}
	char a[EVT_HEX + 1];
	empreinte_adresse(s->evt, &c->client, a);
	struct evt e;
	evt_preparer(&e, EVT_RELAIS_REFUS, EVT_MOD_NTRIP, raison);
	e.connexion = entier(c->id);
	e.montage = montage;
	e.adresse = a;
	e.echecs = (int64_t)echecs;
	if (statut > 0) {
		e.statut = statut;
	}
	(void)emettre(s, &e);
}

void evenements_source_down(struct connexion *c, const char *montage, size_t rovers_coupes)
{
	struct service *s = c->service;
	if (s->evt == nullptr) {
		return;
	}
	char a[EVT_HEX + 1];
	empreinte_adresse(s->evt, &c->client, a);
	struct evt e;
	evt_preparer(&e, EVT_SOURCE_DOWN, EVT_MOD_NTRIP,
		     s->arret ? "arret" : (c->raison_fin != nullptr ? c->raison_fin : "autre"));
	e.connexion = entier(c->id);
	e.montage = montage;
	e.adresse = a;
	e.compte = c->evt_compte[0] != '\0' ? c->evt_compte : nullptr;
	e.duree_ms = depuis(c->debut_ms);
	e.octets_recus = entier(c->octets);
	e.rovers_coupes = entier(rovers_coupes);
	(void)emettre(s, &e);
}

void evenements_rover_connect(struct connexion *c, const char *montage, bool ntrip2)
{
	struct service *s = c->service;
	if (s->evt == nullptr) {
		return;
	}
	c->montage_evt = strdup(montage);
	if (c->montage_evt == nullptr) {
		jeter(s->evt, EVT_JET_MEMOIRE);
		return;
	}
	c->evt_rover = true;
	c->debut_ms = service_millisecondes();
	char a[EVT_HEX + 1];
	char k[EVT_HEX + 1];
	empreinte_adresse(s->evt, &c->client, a);
	struct evt e;
	evt_preparer(&e, EVT_ROVER_CONNECT, EVT_MOD_NTRIP, "rover_abonne");
	e.connexion = entier(c->id);
	e.montage = montage;
	e.protocole = ntrip2 ? "ntrip2" : "ntrip1";
	e.adresse = a;
	if (c->compte != nullptr) {
		empreinte_compte(s->evt, c->compte, strlen(c->compte), k);
		e.compte = k;
	}
	(void)emettre(s, &e);
}

void evenements_rover_disconnect(struct connexion *c)
{
	struct service *s = c->service;
	if (!c->evt_rover) {
		return;
	}
	c->evt_rover = false;
	if (s->evt != nullptr) {
		char a[EVT_HEX + 1];
		char k[EVT_HEX + 1];
		empreinte_adresse(s->evt, &c->client, a);
		struct evt e;
		evt_preparer(&e, EVT_ROVER_DISCONNECT, EVT_MOD_NTRIP,
			     s->arret ? "arret" : (c->raison_fin != nullptr ? c->raison_fin : "autre"));
		e.connexion = entier(c->id);
		e.montage = c->montage_evt;
		e.adresse = a;
		if (c->compte != nullptr) {
			empreinte_compte(s->evt, c->compte, strlen(c->compte), k);
			e.compte = k;
		}
		e.duree_ms = depuis(c->debut_ms);
		e.octets_envoyes = entier(c->octets);
		(void)emettre(s, &e);
	}
	free(c->montage_evt);
	c->montage_evt = nullptr;
}

void evenements_rover_bascule(struct connexion *c, const char *raison)
{
	struct service *s = c->service;
	if (s->evt == nullptr || !c->evt_rover) {
		return;
	}
	char a[EVT_HEX + 1];
	char k[EVT_HEX + 1];
	empreinte_adresse(s->evt, &c->client, a);
	struct evt e;
	evt_preparer(&e, EVT_ROVER_BASCULE, EVT_MOD_NTRIP, raison);
	e.connexion = entier(c->id);
	e.montage = c->montage_evt;
	e.adresse = a;
	if (c->compte != nullptr) {
		empreinte_compte(s->evt, c->compte, strlen(c->compte), k);
		e.compte = k;
	}
	(void)emettre(s, &e);
}

void evenements_refus(struct service *s, uint64_t id, const struct adresse *client, const char *role,
		      const char *montage, const char *compte, size_t lcompte, const char *raison)
{
	metriques_refus(&s->metriques, raison); // même module des événements éteint
	if (s->evt == nullptr) {
		return;
	}
	// Refus avant toute authentification : le mot écrit à la place du point de montage vient d'un
	// inconnu. Il n'est publié que s'il est connu du caster : sinon ce peut être un mot de passe
	// mal placé (« SOURCE /MOUNT motdepasse », mots à l'envers : relecture du 02/12/2026), ou un
	// texte choisi pour tromper un lecteur (contrat § 4.4).
	// Après authentification aussi, un point de montage inconnu qui contient « @ » peut porter des
	// identifiants collés dans le chemin (« /nom:motdepasse@hôte/BASE ») : il n'est pas publié ;
	// de même s'il contient « : » (« /nom:motde?passe@hôte/BASE », coupé au « ? », donne
	// « nom:motde » : suite du masquage, 03/12/2026), tels quels ou encodés (« %3A », « %40 »).
	// Un nom refusé à une source (montage_pris) n'est publié que s'il est connu : un nom que le
	// joker n'admet pas (décision du propriétaire du 03/12/2026) reste un texte choisi par le client.
	if (montage != nullptr &&
	    ((compte == nullptr &&
	      (strcmp(raison, "sans_identifiants") == 0 || strcmp(raison, "authorization_illisible") == 0 ||
	       strcmp(raison, "mot_de_passe_faux") == 0)) ||
	     strcmp(raison, "montage_pris") == 0 || service_montage_suspect(montage)) &&
	    !service_montage_connu(s, montage)) {
		montage = nullptr;
	}
	char a[EVT_HEX + 1];
	char k[EVT_HEX + 1];
	empreinte_adresse(s->evt, client, a);
	struct evt e;
	evt_preparer(&e, EVT_ACCES_REFUS, EVT_MOD_ACCES, raison);
	e.connexion = entier(id);
	e.role = role;
	e.montage = montage;
	e.adresse = a;
	if (compte != nullptr) {
		empreinte_compte(s->evt, compte, lcompte, k);
		e.compte = k;
	}
	(void)emettre(s, &e);
}

void evenements_noter_compte_source(struct connexion *c, const char *nom, size_t n)
{
	if (c->service->evt != nullptr && nom != nullptr) {
		empreinte_compte(c->service->evt, nom, n, c->evt_compte);
	}
}

void evenements_ban(struct connexion *c, int64_t duree_s, int64_t echecs)
{
	struct service *s = c->service;
	struct evenements *v = s->evt;
	if (v == nullptr) {
		metriques_ban(&s->metriques); // même module des événements éteint
		return;
	}
	// Les bannissements précédents de la même clé (l'adresse, ou son /64 en IPv6 : ban_cle, ce que
	// la table des bannissements bannit), pas encore clos par un acces.unban. Fini : sa fin
	// d'abord. Pas fini (la table des bannissements a oublié la clé sous pression, puis elle
	// échoue de nouveau) : il n'est pas clos avant la fin du nouveau, qui le prolonge (contrat
	// § 4.5). Même adresse : un seul acces.unban clôt les deux. Autre adresse du même /64 : chacun
	// garde le sien, publiés ensemble à la plus tardive des fins (comparées par adresse, la fin
	// d'un bannissement du /64 était publiée alors que le /64 restait banni).
	struct adresse cle;
	ban_cle(&c->client, &cle);
	int64_t maintenant = service_millisecondes();
	int64_t fin_ms = maintenant + duree_s * 1000;
	for (size_t k = 0; k < v->nb_bans; k++) {
		struct adresse ck;
		ban_cle(&v->bans[k].adresse, &ck);
		if (adresse_egale(&ck, &cle) && v->bans[k].fin_ms > maintenant && v->bans[k].fin_ms > fin_ms) {
			fin_ms = v->bans[k].fin_ms; // l'unique fin, la plus tardive : jamais avancée
		}
	}
	size_t k = 0;
	while (k < v->nb_bans) {
		struct adresse ck;
		ban_cle(&v->bans[k].adresse, &ck);
		if (!adresse_egale(&ck, &cle)) {
			k++;
		} else if (v->bans[k].fin_ms <= maintenant) {
			char a[EVT_HEX + 1];
			empreinte_adresse(v, &v->bans[k].adresse, a);
			struct evt e;
			evt_preparer(&e, EVT_ACCES_UNBAN, EVT_MOD_ACCES, "fin_duree");
			e.adresse = a;
			(void)emettre(s, &e);
			v->bans[k] = v->bans[--v->nb_bans];
		} else if (adresse_egale(&v->bans[k].adresse, &c->client)) {
			v->bans[k] = v->bans[--v->nb_bans]; // prolongé par le nouveau
		} else {
			v->bans[k].fin_ms = fin_ms; // autre adresse du /64 : close avec le nouveau
			k++;
		}
	}
	int64_t ms = duree_s * 1000;
	if (v->nb_bans == v->cap_bans && v->cap_bans < BAN_ENTREES_MAX) {
		size_t cap = v->cap_bans == 0 ? 16 : v->cap_bans * 2;
		if (cap > BAN_ENTREES_MAX) {
			cap = BAN_ENTREES_MAX;
		}
		struct ban_attente *b = realloc(v->bans, cap * sizeof *b);
		if (b != nullptr) {
			v->bans = b;
			v->cap_bans = cap;
		}
	}
	if (v->nb_bans < v->cap_bans) {
		// L'unique acces.unban part à la plus tardive des fins : un nouveau bannissement plus court
		// (réglage changé au rechargement) ne clôt pas l'ancien avant son heure.
		v->bans[v->nb_bans++] = (struct ban_attente){.adresse = c->client, .fin_ms = fin_ms};
	}
	// Sinon (mémoire, ou plus de BAN_ENTREES_MAX bannissements en cours) : la fin ne sera pas
	// publiée ; la table des bannissements elle-même ne dépasse pas cette taille.
	char a[EVT_HEX + 1];
	char fin[EVT_HEURE_TAILLE];
	empreinte_adresse(v, &c->client, a);
	evt_heure(ms, fin);
	struct evt e;
	evt_preparer(&e, EVT_ACCES_BAN, EVT_MOD_ACCES, "echecs_repetes");
	e.adresse = a;
	e.duree_s = duree_s;
	e.echecs = echecs;
	e.fin = fin;
	(void)emettre(s, &e);
	metriques_ban(&s->metriques);
}

void evenements_reglage(struct service *s)
{
	if (s->evt != nullptr && s->cfg.ban_failures == 0) {
		voir_debans(s, true, "reglage"); // bannissement désactivé : tout est oublié (ban_regler)
	}
}

void evenements_rechargement(struct service *s, const char *raison, const struct bilan_rechargement *b)
{
	if (s->evt == nullptr) {
		return;
	}
	struct evt e;
	evt_preparer(&e, EVT_CONFIG_REVISION, EVT_MOD_CONFIG, raison);
	e.revision = entier(s->revision);
	if (b != nullptr) {
		for (size_t k = 0; k < b->nb_gardes && k < EVT_GARDES_MAX; k++) {
			e.fichiers_gardes[k] = b->gardes[k];
		}
		e.nb_fichiers_gardes = b->nb_gardes < EVT_GARDES_MAX ? b->nb_gardes : EVT_GARDES_MAX;
		e.montages_ajoutes = entier(b->ajoutes);
		e.montages_retires = entier(b->retires);
		e.revision_hub = revision_hub(s); // rechargement accepté (jamais sur un refus)
	}
	(void)emettre(s, &e);
}

static void alerter(struct service *s, enum alerte quoi, uint64_t nombre, const char *crochet, const char *cause)
{
	struct evenements *v = s->evt;
	metriques_alerte(&s->metriques, (unsigned int)quoi, nombre); // même module des événements éteint
	if (v == nullptr || (unsigned int)quoi >= EVENEMENTS_ALERTES) {
		return;
	}
	v->alerte_compte[quoi] += nombre;
	time_t t = service_secondes();
	if (v->alerte_derniere[quoi] != 0 && v->alerte_derniere[quoi] == t) {
		return; // une par seconde et par raison au plus ; les cas suivants sont comptés
	}
	v->alerte_derniere[quoi] = t;
	enum evt_module m = quoi == ALERTE_MAX_CLIENTS || quoi == ALERTE_TABLE_BANS ? EVT_MOD_ACCES
			    : quoi == ALERTE_CLE					    ? EVT_MOD_EVT
			    : quoi == ALERTE_WASM || quoi == ALERTE_WASM_ECART ? EVT_MOD_WASM
											    : EVT_MOD_NTRIP;
	struct evt e;
	evt_preparer(&e, EVT_ALERTE, m, RAISONS_ALERTE[quoi]);
	e.nombre = entier(v->alerte_compte[quoi]);
	e.crochet = crochet;
	e.cause = cause;
	v->alerte_compte[quoi] = 0;
	(void)emettre(s, &e);
}

void evenements_alerte(struct service *s, enum alerte quoi, uint64_t nombre)
{
	alerter(s, quoi, nombre, nullptr, nullptr);
}

void evenements_alerte_wasm(struct service *s, enum alerte quoi, enum wasm_crochet k, enum wasm_erreur r)
{
	alerter(s, quoi, 1, wasm_nom_crochet(k), wasm_nom_erreur(r));
}

void evenements_wasm(struct service *s, enum wasm_crochet k, enum wasm_erreur r, int64_t connexion,
		     const char *montage)
{
	struct evenements *v = s->evt;
	if (v == nullptr || (unsigned int)k >= WASM_CROCHETS || (unsigned int)r >= WASM_ERREURS) {
		return;
	}
	v->wasm_compte[k][r]++;
	time_t t = service_secondes();
	if (v->wasm_derniere[k][r] != 0 && v->wasm_derniere[k][r] == t) {
		return; // une par seconde au plus (un filtre voit chaque trame) ; les suivantes sont comptées
	}
	v->wasm_derniere[k][r] = t;
	struct evt e;
	evt_preparer(&e, k == WASM_REGLE ? EVT_WASM_REGLE : EVT_WASM_FILTRE, EVT_MOD_WASM, wasm_nom_erreur(r));
	e.connexion = connexion;
	e.montage = montage;
	e.nombre = entier(v->wasm_compte[k][r]);
	v->wasm_compte[k][r] = 0;
	(void)emettre(s, &e);
}

void evenements_wasm_ecart(struct service *s, enum wasm_crochet k, const char *montage, uint64_t nombre)
{
	if (s->evt == nullptr) {
		return;
	}
	struct evt e;
	evt_preparer(&e, k == WASM_REGLE ? EVT_WASM_REGLE : EVT_WASM_FILTRE, EVT_MOD_WASM, "mis_de_cote");
	e.montage = montage;
	e.nombre = entier(nombre);
	(void)emettre(s, &e);
}

void evenements_clickhouse(const struct service *s, bool *actif, struct clickhouse_compteurs *k)
{
	const struct evenements *v = s->evt;
	*actif = v != nullptr && v->ch != nullptr;
	clickhouse_compteurs(v != nullptr ? v->ch : nullptr, k);
}

[[nodiscard]] bool evenements_clickhouse_change(const struct service *s, const struct caster_config *cfg)
{
	const struct caster_config *a = &s->cfg;
	return !meme_texte_evt(a->clickhouse_url, cfg->clickhouse_url) ||
	       !meme_texte_evt(a->clickhouse_database, cfg->clickhouse_database) ||
	       !meme_texte_evt(a->clickhouse_table, cfg->clickhouse_table) ||
	       !meme_texte_evt(a->clickhouse_user, cfg->clickhouse_user) ||
	       !meme_texte_evt(a->clickhouse_password_file, cfg->clickhouse_password_file) ||
	       a->clickhouse_queue_max != cfg->clickhouse_queue_max || a->clickhouse_batch_max != cfg->clickhouse_batch_max ||
	       a->clickhouse_flush_ms != cfg->clickhouse_flush_ms || a->clickhouse_timeout != cfg->clickhouse_timeout ||
	       a->clickhouse_max_attempts != cfg->clickhouse_max_attempts;
}

void evenements_clickhouse_regler(struct service *s)
{
	struct evenements *v = s->evt;
	const struct caster_config *cfg = &s->cfg;
	if (v == nullptr || v->ch == nullptr) {
		return; // éteint : les valeurs serviront au prochain démarrage
	}
	if (!clickhouse_regler(v->ch, cfg->clickhouse_ttl_days, cfg->clickhouse_max_mb)) {
		return; // ne devrait pas arriver : bornes vérifiées à la lecture
	}
	journal_ecrire(NIVEAU_INFO, "ClickHouse: reloaded clickhouse_ttl_days %lld, clickhouse_max_mb %lld",
		       (long long)cfg->clickhouse_ttl_days, (long long)cfg->clickhouse_max_mb);
	dire_duree_clickhouse(cfg->clickhouse_ttl_days);
}

static_assert((int)EVT_JETS == (int)MX_JETS, "raisons des événements jetés : même liste que la page");

void evenements_compteurs(const struct service *s, struct metriques_etat *e)
{
	const struct evenements *v = s->evt;
	e->evt_actif = v != nullptr;
	if (v == nullptr) {
		return;
	}
	e->evt_connectee = evt_prise_connectee(&v->prise);
	e->evt_envoyes = v->prise.envoyes_total;
	e->evt_jetes = v->prise.jetes_total;
	for (size_t k = 0; k < EVT_JETS; k++) {
		e->evt_jetes_raison[k] = v->prise.jetes_raison[k];
	}
	e->evt_en_attente = evt_prise_en_attente(&v->prise);
}

void evenements_gelf_compteurs(const struct service *s, uint64_t *envoyes, uint64_t *jetes)
{
	const struct evenements *v = s->evt;
	bool g = v != nullptr && v->avec_gelf;
	*envoyes = g ? v->gelf.envoyes : 0;
	*jetes = g ? v->gelf.jetes : 0;
}

void evenements_admin(struct connexion *c, const char *raison, const char *montage, int64_t rovers_coupes,
		      int64_t revision)
{
	struct service *s = c->service;
	if (s->evt == nullptr) {
		return;
	}
	// Le compte qui a agi : le compte d'administration (contrôlé juste avant), en empreinte.
	char a[EVT_HEX + 1];
	char k[EVT_HEX + 1];
	empreinte_adresse(s->evt, &c->client, a);
	const char *admin = s->cfg.admin_user != nullptr ? s->cfg.admin_user : "";
	empreinte_compte(s->evt, admin, strlen(admin), k);
	struct evt e;
	evt_preparer(&e, EVT_ADMIN_ACTION, EVT_MOD_API, raison);
	e.connexion = entier(c->id);
	e.montage = montage;
	e.adresse = a;
	e.compte = k;
	e.rovers_coupes = rovers_coupes;
	e.revision = revision;
	(void)emettre(s, &e);
}
