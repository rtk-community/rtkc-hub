// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Chargement de `caster.yaml` : arbre YAML (yaml.c) -> struct caster_config typée.
// Chaque section est décrite par une table de champs (clé, type, place dans la structure,
// bornes, obligatoire) ; une clé inconnue donne un avertissement, pas une erreur.

#define _POSIX_C_SOURCE 200809L

#include "config/config.h"

#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

#include "commun/fichier.h"
#include "commun/nombre.h"
#include "config/yaml.h"
#include "admin/historique.h"
#include "evt/evt.h"
#include "evt/gelf.h"
#include "stats/lot.h"

struct chargeur {
	struct caster_config *cfg;
	struct erreur *err;
};

enum type_champ {
	T_TEXTE,       // texte non vide (chemins, URI)
	T_HOTE,        // nom d'hôte ou adresse IP
	T_IP,          // adresse IPv4 ou IPv6 littérale
	T_MOUNTPOINT,  // nom de point de montage
	T_ENTETE_HTTP, // nom d'en-tête HTTP
	T_UTILISATEUR, // nom de compte (sans « : »)
	T_FACILITE,    // facilité syslog
	T_ENTIER,      // int64_t borné
	T_PORT,        // uint16_t de 1 à 65535
	T_BOOLEEN,     // bool
	T_REEL,        // double fini borné
	T_NIVEAU,      // enum niveau_journal
	T_CONVERSION,  // enum conversion_rtcm
	T_TYPES_RTCM,  // struct types_rtcm
	T_SPECIAL,     // traité par la fonction `special`
};

// Membres rangés du plus grand au plus petit (moins de remplissage : clang-analyzer
// optin.performance.Padding) ; les tableaux sont écrits avec des noms de membres.
struct champ {
	const char *cle;
	size_t decalage;
	int64_t min;
	int64_t max;
	bool (*special)(struct chargeur *ch, const struct yaml_paire *p, void *base);
	enum type_champ type;
	bool obligatoire;
};

struct section {
	const char *nom;
	const struct champ *champs;
	size_t nb_champs;
	size_t taille;
	void (*defauts)(void *element, unsigned long ligne);
	bool (*verifier)(struct chargeur *ch, void *element);
	void (*liberer)(void *element);
};

// ---------------------------------------------------------------------------------------------
// Messages

[[gnu::format(printf, 3, 4)]] [[nodiscard]] static bool avertir(struct chargeur *ch, unsigned long ligne,
								  const char *format, ...)
{
	struct caster_config *cfg = ch->cfg;
	char texte[ERREUR_TEXTE_MAX];
	va_list ap;

	if (cfg->nb_avertissements >= CONFIG_AVERTISSEMENTS_MAX) {
		return true;
	}
	if (cfg->nb_avertissements == CONFIG_AVERTISSEMENTS_MAX - 1) {
		snprintf(texte, sizeof texte, "autres avertissements omis");
	} else {
		char message[ERREUR_TEXTE_MAX - 32];
		va_start(ap, format);
		int n = vsnprintf(message, sizeof message, format, ap);
		va_end(ap);
		if (n < 0) {
			message[0] = '\0';
		}
		utf8_retirer_coupure(message);
		snprintf(texte, sizeof texte, "ligne %lu : %s", ligne, message);
		utf8_retirer_coupure(texte);
	}
	if (cfg->avertissements == nullptr) {
		cfg->avertissements = calloc(CONFIG_AVERTISSEMENTS_MAX, sizeof *cfg->avertissements);
		if (cfg->avertissements == nullptr) {
			erreur_fixer(ch->err, ligne, "mémoire épuisée");
			return false;
		}
	}
	char *copie = strdup(texte);
	if (copie == nullptr) {
		erreur_fixer(ch->err, ligne, "mémoire épuisée");
		return false;
	}
	cfg->avertissements[cfg->nb_avertissements++] = copie;
	return true;
}

// « section.clé » ou « clé » pour la racine.
static void nommer(char *sortie, size_t taille, const char *section, const char *cle)
{
	if (section[0] == '\0') {
		snprintf(sortie, taille, "%s", cle);
	} else {
		snprintf(sortie, taille, "%s.%s", section, cle);
	}
}

// ---------------------------------------------------------------------------------------------
// Conversions et vérifications de valeurs

[[nodiscard]] static bool est_alnum(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Booléens : true/false, et aussi yes/no et on/off (casse indifférente), que l'actuel accepte
// (docs/contrats/defauts.md). Toute autre valeur est refusée : l'actuel lit « n », « 2 », « ~ »
// ou une valeur vide comme vrai, ce caster les refuse (écart voulu).
[[nodiscard]] static bool lire_booleen(const char *t, bool *sortie)
{
	static const char *const VRAI[] = { "true", "yes", "on" };
	static const char *const FAUX[] = { "false", "no", "off" };
	for (size_t k = 0; k < sizeof VRAI / sizeof VRAI[0]; k++) {
		if (strcasecmp(t, VRAI[k]) == 0) {
			*sortie = true;
			return true;
		}
		if (strcasecmp(t, FAUX[k]) == 0) {
			*sortie = false;
			return true;
		}
	}
	return false;
}

static const char *const NOMS_NIVEAUX[] = {
	[NIVEAU_EMERG] = "EMERG",   [NIVEAU_ALERT] = "ALERT", [NIVEAU_CRIT] = "CRIT",
	[NIVEAU_ERR] = "ERR",       [NIVEAU_WARNING] = "WARNING", [NIVEAU_NOTICE] = "NOTICE",
	[NIVEAU_INFO] = "INFO",     [NIVEAU_DEBUG] = "DEBUG", [NIVEAU_EDEBUG] = "EDEBUG",
};

[[nodiscard]] const char *config_nom_niveau(enum niveau_journal niveau)
{
	if ((size_t)niveau < sizeof NOMS_NIVEAUX / sizeof NOMS_NIVEAUX[0]) {
		return NOMS_NIVEAUX[niveau];
	}
	return "?";
}

[[nodiscard]] static bool lire_niveau(const char *t, enum niveau_journal *sortie)
{
	for (size_t k = 0; k < sizeof NOMS_NIVEAUX / sizeof NOMS_NIVEAUX[0]; k++) {
		if (strcasecmp(t, NOMS_NIVEAUX[k]) == 0) {
			*sortie = (enum niveau_journal)k;
			return true;
		}
	}
	return false;
}

static const char *const FACILITES[] = {
	"kern",   "user",   "mail",   "daemon", "auth",   "syslog", "lpr",    "news",
	"uucp",   "cron",   "authpriv", "ftp",  "local0", "local1", "local2", "local3",
	"local4", "local5", "local6", "local7",
};

[[nodiscard]] static bool facilite_valide(const char *t)
{
	for (size_t k = 0; k < sizeof FACILITES / sizeof FACILITES[0]; k++) {
		if (strcasecmp(t, FACILITES[k]) == 0) {
			return true;
		}
	}
	return false;
}

static const char *const CONVERSIONS[] = {
	[CONVERSION_MSM7_3] = "msm7_3",
	[CONVERSION_MSM7_4] = "msm7_4",
};

// Adresse IPv4 ou IPv6 littérale ; avec `prefixe`, « /longueur » est admis.
[[nodiscard]] static bool adresse_valide(const char *t, bool prefixe)
{
	char adresse[INET6_ADDRSTRLEN + 1];
	unsigned char octets[sizeof(struct in6_addr)];
	const char *barre = strchr(t, '/');
	size_t n = barre != nullptr ? (size_t)(barre - t) : strlen(t);
	int maximum;

	if (n == 0 || n >= sizeof adresse || (barre != nullptr && !prefixe)) {
		return false;
	}
	memcpy(adresse, t, n);
	adresse[n] = '\0';
	if (inet_pton(AF_INET, adresse, octets) == 1) {
		maximum = 32;
	} else if (inet_pton(AF_INET6, adresse, octets) == 1) {
		maximum = 128;
	} else {
		return false;
	}
	if (barre == nullptr) {
		return true;
	}
	int64_t longueur;
	const char *p = barre + 1;
	if (*p == '\0' || strlen(p) > 3 || *p == '+' || *p == '-' || nombre_lire_entier(p, &longueur) != NOMBRE_OK) {
		return false;
	}
	return longueur >= 0 && longueur <= maximum;
}

[[nodiscard]] bool config_meme_adresse(const char *a, const char *b)
{
	unsigned char oa[sizeof(struct in6_addr)] = {};
	unsigned char ob[sizeof(struct in6_addr)] = {};
	int fa = inet_pton(AF_INET, a, oa) == 1 ? AF_INET : (inet_pton(AF_INET6, a, oa) == 1 ? AF_INET6 : 0);
	int fb = inet_pton(AF_INET, b, ob) == 1 ? AF_INET : (inet_pton(AF_INET6, b, ob) == 1 ? AF_INET6 : 0);
	if (fa == 0 || fb == 0) {
		return strcmp(a, b) == 0;
	}
	return fa == fb && memcmp(oa, ob, sizeof oa) == 0;
}

[[nodiscard]] static bool hote_valide(const char *t)
{
	size_t n = strlen(t);
	if (n == 0 || n > 253) {
		return false;
	}
	for (const char *p = t; *p != '\0'; p++) {
		if (!est_alnum(*p) && strchr(".-_:", *p) == nullptr) {
			return false;
		}
	}
	return true;
}

// Même règle que le hub (crates/hub/src/castercfg.rs, valid_mountpoint).
[[nodiscard]] static bool mountpoint_valide(const char *t)
{
	size_t n = strlen(t);
	if (n == 0 || n > 100) {
		return false;
	}
	for (const char *p = t; *p != '\0'; p++) {
		if (!est_alnum(*p) && strchr("_-.", *p) == nullptr) {
			return false;
		}
	}
	return true;
}

// Nom d'en-tête HTTP (« token » de la RFC 9110).
[[nodiscard]] static bool entete_valide(const char *t)
{
	size_t n = strlen(t);
	if (n == 0 || n > 64) {
		return false;
	}
	for (const char *p = t; *p != '\0'; p++) {
		if (!est_alnum(*p) && strchr("!#$%&'*+-.^_`|~", *p) == nullptr) {
			return false;
		}
	}
	return true;
}

// Types RTCM : « 1005,1006, 1008 » (texte) ou séquence d'entiers ; chacun de 1 à 4095.
[[nodiscard]] static bool lire_types_rtcm(struct chargeur *ch, const struct yaml_paire *p, const char *nom,
					  struct types_rtcm *sortie)
{
	const struct yaml_noeud *v = p->valeur;
	size_t capacite;
	uint16_t *types;
	size_t nb = 0;

	if (v->genre == YAML_SCALAIRE) {
		capacite = 1;
		for (const char *q = v->texte; *q != '\0'; q++) {
			capacite += *q == ',';
		}
	} else if (v->genre == YAML_SEQUENCE) {
		capacite = v->nb_elements;
	} else {
		erreur_fixer(ch->err, p->ligne, "« %s » : liste de types RTCM attendue", nom);
		return false;
	}
	if (capacite == 0) {
		*sortie = (struct types_rtcm){};
		return true;
	}
	types = calloc(capacite, sizeof *types);
	if (types == nullptr) {
		erreur_fixer(ch->err, p->ligne, "mémoire épuisée");
		return false;
	}
	for (size_t k = 0; k < capacite; k++) {
		char morceau[16];
		const char *debut;
		size_t longueur;
		unsigned long ligne = p->ligne;
		if (v->genre == YAML_SCALAIRE) {
			// k-ième morceau entre virgules, blancs retirés.
			const char *q = v->texte;
			for (size_t s = 0; s < k; s++) {
				q = strchr(q, ',') + 1;
			}
			const char *f = strchr(q, ',');
			if (f == nullptr) {
				f = q + strlen(q);
			}
			while (q < f && (*q == ' ' || *q == '\t')) {
				q++;
			}
			while (f > q && (f[-1] == ' ' || f[-1] == '\t')) {
				f--;
			}
			debut = q;
			longueur = (size_t)(f - q);
		} else {
			const struct yaml_noeud *e = v->elements[k];
			ligne = e->ligne;
			if (e->genre != YAML_SCALAIRE) {
				erreur_fixer(ch->err, ligne, "« %s » : type RTCM attendu", nom);
				goto echec;
			}
			debut = e->texte;
			longueur = e->longueur;
		}
		int64_t type;
		if (longueur == 0 || longueur >= sizeof morceau) {
			erreur_fixer(ch->err, ligne, "« %s » : élément %zu : type RTCM vide ou trop long", nom,
				     k + 1);
			goto echec;
		}
		memcpy(morceau, debut, longueur);
		morceau[longueur] = '\0';
		if (nombre_lire_entier(morceau, &type) != NOMBRE_OK || type < 1 || type > 4095) {
			erreur_fixer(ch->err, ligne, "« %s » : élément %zu : type RTCM (1 à 4095) attendu", nom,
				     k + 1);
			goto echec;
		}
		types[nb++] = (uint16_t)type;
	}
	*sortie = (struct types_rtcm){ .types = types, .nb = nb };
	return true;
echec:
	free(types);
	return false;
}

[[nodiscard]] static bool dupliquer(struct chargeur *ch, unsigned long ligne, const char *texte, char **sortie)
{
	*sortie = strdup(texte);
	if (*sortie == nullptr) {
		erreur_fixer(ch->err, ligne, "mémoire épuisée");
		return false;
	}
	return true;
}

// Convertit la valeur d'une clé connue selon son type et l'écrit dans `base`.
[[nodiscard]] static bool convertir(struct chargeur *ch, const struct champ *c, const struct yaml_paire *p,
				    const char *section, void *base)
{
	const struct yaml_noeud *v = p->valeur;
	char nom[128];
	void *dest = (char *)base + c->decalage;

	nommer(nom, sizeof nom, section, c->cle);
	if (c->type == T_TYPES_RTCM) {
		struct types_rtcm *liste = dest;
		if (!lire_types_rtcm(ch, p, nom, liste)) {
			return false;
		}
		if (c->obligatoire && liste->nb == 0) {
			erreur_fixer(ch->err, p->ligne, "« %s » : liste vide, au moins un type RTCM attendu", nom);
			return false;
		}
		return true;
	}
	if (v->genre != YAML_SCALAIRE) {
		erreur_fixer(ch->err, p->ligne, "« %s » : valeur simple attendue", nom);
		return false;
	}
	const char *t = v->texte;
	switch (c->type) {
	case T_TEXTE:
	case T_HOTE:
	case T_IP:
	case T_MOUNTPOINT:
	case T_ENTETE_HTTP:
	case T_UTILISATEUR:
	case T_FACILITE: {
		const char *attendu = nullptr;
		if (t[0] == '\0') {
			attendu = "une valeur non vide";
		} else if (c->type == T_HOTE && !hote_valide(t)) {
			attendu = "un nom d'hôte ou une adresse IP";
		} else if (c->type == T_IP && !adresse_valide(t, false)) {
			attendu = "une adresse IPv4 ou IPv6";
		} else if (c->type == T_MOUNTPOINT && !mountpoint_valide(t)) {
			attendu = "un point de montage (lettres, chiffres, _ - ., 100 au plus)";
		} else if (c->type == T_ENTETE_HTTP && !entete_valide(t)) {
			attendu = "un nom d'en-tête HTTP";
		} else if (c->type == T_UTILISATEUR && strchr(t, ':') != nullptr) {
			attendu = "un nom de compte sans « : »";
		} else if (c->type == T_FACILITE && !facilite_valide(t)) {
			attendu = "une facilité syslog (daemon, local0 à local7…)";
		}
		if (attendu != nullptr) {
			erreur_fixer(ch->err, p->ligne, "« %s » : %s attendu(e)", nom, attendu);
			return false;
		}
		return dupliquer(ch, p->ligne, t, dest);
	}
	case T_ENTIER:
	case T_PORT: {
		int64_t x;
		enum lecture_nombre r = nombre_lire_entier(t, &x);
		if (r != NOMBRE_OK) {
			erreur_fixer(ch->err, p->ligne, "« %s » : %s", nom,
				     r == NOMBRE_HORS_LIMITES ? "nombre hors limites" : "nombre entier attendu");
			return false;
		}
		if (x < c->min || x > c->max) {
			erreur_fixer(ch->err, p->ligne, "« %s » : valeur hors des bornes (%lld à %lld)", nom,
				     (long long)c->min, (long long)c->max);
			return false;
		}
		if (c->type == T_PORT) {
			*(uint16_t *)dest = (uint16_t)x;
		} else {
			*(int64_t *)dest = x;
		}
		return true;
	}
	case T_REEL: {
		double x;
		enum lecture_nombre r = nombre_lire_reel(t, &x);
		if (r != NOMBRE_OK) {
			erreur_fixer(ch->err, p->ligne, "« %s » : %s", nom,
				     r == NOMBRE_HORS_LIMITES ? "nombre hors limites" : "nombre attendu");
			return false;
		}
		if (x < (double)c->min || x > (double)c->max) {
			erreur_fixer(ch->err, p->ligne, "« %s » : valeur hors des bornes (%lld à %lld)", nom,
				     (long long)c->min, (long long)c->max);
			return false;
		}
		*(double *)dest = x;
		return true;
	}
	case T_BOOLEEN:
		if (!lire_booleen(t, dest)) {
			erreur_fixer(ch->err, p->ligne, "« %s » : booléen attendu (true ou false)", nom);
			return false;
		}
		return true;
	case T_NIVEAU:
		if (!lire_niveau(t, dest)) {
			erreur_fixer(ch->err, p->ligne,
				     "« %s » : niveau inconnu (EMERG ALERT CRIT ERR WARNING NOTICE "
				     "INFO DEBUG EDEBUG)",
				     nom);
			return false;
		}
		return true;
	case T_CONVERSION:
		for (size_t k = 0; k < sizeof CONVERSIONS / sizeof CONVERSIONS[0]; k++) {
			if (strcmp(t, CONVERSIONS[k]) == 0) {
				*(enum conversion_rtcm *)dest = (enum conversion_rtcm)k;
				return true;
			}
		}
		erreur_fixer(ch->err, p->ligne, "« %s » : msm7_3 ou msm7_4 attendu", nom);
		return false;
	case T_TYPES_RTCM:
	case T_SPECIAL:
		break;
	}
	erreur_fixer(ch->err, p->ligne, "« %s » : type interne inconnu", nom);
	return false;
}

// Champs d'une table au plus (masque des clés vues d'appliquer).
enum { CHAMPS_MAX = 128 };

// Applique une table de champs à une correspondance.
[[nodiscard]] static bool appliquer(struct chargeur *ch, const struct yaml_noeud *n, const char *section,
				    const struct champ *champs, size_t nb_champs, void *base)
{
	// Clés vues, un bit par champ (CHAMPS_MAX au plus par table : static_assert plus bas).
	uint64_t vus[CHAMPS_MAX / 64] = {};

	if (n->genre != YAML_CORRESPONDANCE) {
		if (section[0] == '\0') {
			erreur_fixer(ch->err, n->ligne,
				     "la configuration doit être une suite de lignes « clé: valeur »");
		} else {
			erreur_fixer(ch->err, n->ligne, "« %s » : élément « clé: valeur » attendu", section);
		}
		return false;
	}
	for (size_t k = 0; k < n->nb_paires; k++) {
		const struct yaml_paire *p = &n->paires[k];
		size_t i = 0;
		while (i < nb_champs && strcmp(champs[i].cle, p->cle) != 0) {
			i++;
		}
		if (i == nb_champs) {
			char nom[128];
			nommer(nom, sizeof nom, section, p->cle);
			if (!avertir(ch, p->ligne, "clé inconnue « %s », ignorée", nom)) {
				return false;
			}
			continue;
		}
		const struct champ *c = &champs[i];
		if (c->type == T_SPECIAL) {
			if (!c->special(ch, p, base)) {
				return false;
			}
		} else if (p->valeur->genre == YAML_NUL) {
			continue; // « clé: » sans valeur : comme absente
		} else if (!convertir(ch, c, p, section, base)) {
			return false;
		}
		if (i < CHAMPS_MAX) {
			vus[i / 64] |= UINT64_C(1) << (i % 64);
		}
	}
	for (size_t i = 0; i < nb_champs && i < CHAMPS_MAX; i++) {
		if (champs[i].obligatoire && (vus[i / 64] & (UINT64_C(1) << (i % 64))) == 0) {
			char nom[128];
			nommer(nom, sizeof nom, section, champs[i].cle);
			erreur_fixer(ch->err, n->ligne, "clé « %s » obligatoire", nom);
			return false;
		}
	}
	return true;
}

// Séquence d'éléments « clé: valeur » d'une même section.
[[nodiscard]] static bool lire_sections(struct chargeur *ch, const struct yaml_paire *p, const struct section *s,
					void **tableau, size_t *nb)
{
	const struct yaml_noeud *v = p->valeur;
	char *t;

	*tableau = nullptr;
	*nb = 0;
	if (v->genre == YAML_NUL) {
		return true;
	}
	if (v->genre != YAML_SEQUENCE) {
		erreur_fixer(ch->err, p->ligne,
			     "« %s » : liste attendue (éléments « - clé: valeur » sur les lignes suivantes)",
			     s->nom);
		return false;
	}
	if (v->nb_elements == 0) {
		return true;
	}
	t = calloc(v->nb_elements, s->taille);
	if (t == nullptr) {
		erreur_fixer(ch->err, p->ligne, "mémoire épuisée");
		return false;
	}
	for (size_t k = 0; k < v->nb_elements; k++) {
		void *element = t + k * s->taille;
		s->defauts(element, v->elements[k]->ligne);
		*nb = k + 1;
		if (!appliquer(ch, v->elements[k], s->nom, s->champs, s->nb_champs, element) ||
		    (s->verifier != nullptr && !s->verifier(ch, element))) {
			for (size_t i = 0; i < *nb; i++) {
				s->liberer(t + i * s->taille);
			}
			free(t);
			*nb = 0;
			return false;
		}
	}
	*tableau = t;
	return true;
}

// ---------------------------------------------------------------------------------------------
// Sections

#define CHAMP(structure, membre, type_champ, mini, maxi, oblig)                                    \
	{ .cle = #membre, .type = (type_champ), .decalage = offsetof(structure, membre), .min = (mini), \
	  .max = (maxi), .obligatoire = (oblig), .special = nullptr }
#define SPECIAL(nom_cle, fonction)                                                                 \
	{ .cle = (nom_cle), .type = T_SPECIAL, .decalage = 0, .min = 0, .max = 0, .obligatoire = false, \
	  .special = (fonction) }
#define NB(tableau) (sizeof(tableau) / sizeof((tableau)[0]))

#define JOUR INT64_C(86400)
#define MIO (INT64_C(1) << 20)
#define GIO (INT64_C(1) << 30)
#define DEMI_TOUR_KM INT64_C(20040)
#define HYSTERESIS_MAX_M INT64_C(10000000)

// listen ---------------------------------------------------------------------------------------

static const struct champ CHAMPS_LISTEN[] = {
	CHAMP(struct cfg_listen, ip, T_IP, 0, 0, true),
	CHAMP(struct cfg_listen, port, T_PORT, 1, 65535, false),
	CHAMP(struct cfg_listen, tls, T_BOOLEEN, 0, 0, false),
	CHAMP(struct cfg_listen, tls_full_certificate_chain, T_TEXTE, 0, 0, false),
	CHAMP(struct cfg_listen, tls_private_key, T_TEXTE, 0, 0, false),
	CHAMP(struct cfg_listen, tls_min_version, T_TEXTE, 0, 0, false),
	CHAMP(struct cfg_listen, no_adm, T_BOOLEEN, 0, 0, false),
	CHAMP(struct cfg_listen, proxy_protocol, T_BOOLEEN, 0, 0, false),
	CHAMP(struct cfg_listen, queue_size, T_ENTIER, 1, 1000000, false),
};

static void defauts_listen(void *e, unsigned long ligne)
{
	*(struct cfg_listen *)e = (struct cfg_listen){ .ligne = ligne, .port = 2101, .queue_size = 2000 };
}

[[nodiscard]] static bool verifier_listen(struct chargeur *ch, void *e)
{
	struct cfg_listen *l = e;
	if (l->tls && (l->tls_full_certificate_chain == nullptr || l->tls_private_key == nullptr)) {
		erreur_fixer(ch->err, l->ligne,
			     "écoute TLS : « tls_full_certificate_chain » et « tls_private_key » obligatoires");
		return false;
	}
	if (!l->tls && (l->tls_full_certificate_chain != nullptr || l->tls_private_key != nullptr)) {
		if (!avertir(ch, l->ligne, "certificat TLS donné mais « tls » n'est pas true : ignoré")) {
			return false;
		}
	}
	if (l->tls_min_version != nullptr && strcmp(l->tls_min_version, "1.2") != 0 &&
	    strcmp(l->tls_min_version, "1.3") != 0) {
		erreur_fixer(ch->err, l->ligne, "« listen.tls_min_version » : « 1.2 » ou « 1.3 » attendu");
		return false;
	}
	// Ligne PROXY puis TLS (frontal qui ne déchiffre pas) : pas encore lu (étape 9, limite écrite
	// dans caster-yaml.md) ; refusé plutôt que mal servi.
	if (l->tls && l->proxy_protocol) {
		erreur_fixer(ch->err, l->ligne,
			     "écoute TLS : « proxy_protocol » non admis avec « tls » (frontal TLS : écoute sans TLS)");
		return false;
	}
	return true;
}

static void liberer_listen(void *e)
{
	struct cfg_listen *l = e;
	free(l->ip);
	free(l->tls_full_certificate_chain);
	free(l->tls_private_key);
	free(l->tls_min_version);
}

static const struct section SECTION_LISTEN = {
	"listen", CHAMPS_LISTEN, NB(CHAMPS_LISTEN), sizeof(struct cfg_listen),
	defauts_listen, verifier_listen, liberer_listen,
};

// proxy ----------------------------------------------------------------------------------------

static const struct champ CHAMPS_PROXY[] = {
	CHAMP(struct cfg_proxy, host, T_HOTE, 0, 0, true),
	CHAMP(struct cfg_proxy, port, T_PORT, 1, 65535, true),
	CHAMP(struct cfg_proxy, table_refresh_delay, T_ENTIER, 1, 7 * 86400, true),
	CHAMP(struct cfg_proxy, filter_file, T_TEXTE, 0, 0, false),
};

static void defauts_proxy(void *e, unsigned long ligne)
{
	// port et table_refresh_delay : obligatoires, comme pour l'actuel (docs/contrats/defauts.md).
	*(struct cfg_proxy *)e = (struct cfg_proxy){ .ligne = ligne };
}

static void liberer_proxy(void *e)
{
	struct cfg_proxy *p = e;
	free(p->host);
	free(p->filter_file);
}

static const struct section SECTION_PROXY = {
	"proxy", CHAMPS_PROXY, NB(CHAMPS_PROXY), sizeof(struct cfg_proxy),
	defauts_proxy, nullptr, liberer_proxy,
};

// vbs ------------------------------------------------------------------------------------------

static const struct champ CHAMPS_VBS[] = {
	CHAMP(struct cfg_vbs, host, T_HOTE, 0, 0, true),
	CHAMP(struct cfg_vbs, port, T_PORT, 1, 65535, false),
	CHAMP(struct cfg_vbs, vbs_min_km, T_REEL, 0, DEMI_TOUR_KM, true),
	CHAMP(struct cfg_vbs, vbs_max_km, T_REEL, 0, DEMI_TOUR_KM, true),
	CHAMP(struct cfg_vbs, hysteresis_m, T_REEL, 0, HYSTERESIS_MAX_M, false),
	CHAMP(struct cfg_vbs, vbs_mountpoint, T_MOUNTPOINT, 0, 0, true),
	// Décision du propriétaire du 10/12/2026 (ntrip.md § 6.1) : 60 s par défaut, de 30 s à 1 h.
	CHAMP(struct cfg_vbs, retry_delay, T_ENTIER, 30, 3600, false),
};

static void defauts_vbs(void *e, unsigned long ligne)
{
	// port absent : 2101, comme l'actuel (docs/contrats/defauts.md).
	// retry_delay absent : 60 s (ntrip.md § 6.1).
	*(struct cfg_vbs *)e = (struct cfg_vbs){ .ligne = ligne, .port = 2101, .hysteresis_m = 500.0, .retry_delay = 60 };
}

[[nodiscard]] static bool verifier_vbs(struct chargeur *ch, void *e)
{
	struct cfg_vbs *v = e;
	if (v->vbs_min_km > v->vbs_max_km) {
		erreur_fixer(ch->err, v->ligne, "vbs : vbs_min_km dépasse vbs_max_km");
		return false;
	}
	return true;
}

static void liberer_vbs(void *e)
{
	struct cfg_vbs *v = e;
	free(v->host);
	free(v->vbs_mountpoint);
}

static const struct section SECTION_VBS = {
	"vbs", CHAMPS_VBS, NB(CHAMPS_VBS), sizeof(struct cfg_vbs), defauts_vbs, verifier_vbs, liberer_vbs,
};

// relay (extension, docs/extensions/relais-amont.md) ------------------------------------------

enum { RELAIS_MAX = 256 };

static const struct champ CHAMPS_RELAY[] = {
	CHAMP(struct cfg_relay, host, T_HOTE, 0, 0, true),
	CHAMP(struct cfg_relay, port, T_PORT, 1, 65535, false),
	CHAMP(struct cfg_relay, mountpoint, T_MOUNTPOINT, 0, 0, true),
	CHAMP(struct cfg_relay, local_mountpoint, T_MOUNTPOINT, 0, 0, true),
	CHAMP(struct cfg_relay, credentials_file, T_TEXTE, 0, 0, false),
	CHAMP(struct cfg_relay, ntrip_version, T_ENTIER, 1, 2, false),
	CHAMP(struct cfg_relay, gga_latitude, T_REEL, -90, 90, false),
	CHAMP(struct cfg_relay, gga_longitude, T_REEL, -180, 180, false),
	CHAMP(struct cfg_relay, gga_altitude, T_REEL, -99999, 99999, false),
	CHAMP(struct cfg_relay, gga_period, T_ENTIER, 1, 3600, false),
	CHAMP(struct cfg_relay, retry_delay_min, T_ENTIER, 1, JOUR, false),
	CHAMP(struct cfg_relay, retry_delay_max, T_ENTIER, 1, JOUR, false),
	CHAMP(struct cfg_relay, silence_timeout, T_ENTIER, 1, JOUR, false),
};

static void defauts_relay(void *e, unsigned long ligne)
{
	*(struct cfg_relay *)e = (struct cfg_relay){
		.ligne = ligne,
		.port = 2101,
		.ntrip_version = 2,
		.gga_latitude = NAN,
		.gga_longitude = NAN,
		.gga_altitude = 0.0,
		.gga_period = 10,
		.retry_delay_min = 2,
		.retry_delay_max = 120,
		.silence_timeout = 60,
	};
}

[[nodiscard]] static bool verifier_relay(struct chargeur *ch, void *e)
{
	struct cfg_relay *r = e;
	if (isnan(r->gga_latitude) != isnan(r->gga_longitude)) {
		erreur_fixer(ch->err, r->ligne, "relay : « gga_latitude » et « gga_longitude » vont ensemble");
		return false;
	}
	if (r->retry_delay_min > r->retry_delay_max) {
		erreur_fixer(ch->err, r->ligne, "relay : « retry_delay_min » plus grand que « retry_delay_max »");
		return false;
	}
	if (r->credentials_file != nullptr && r->credentials_file[0] == '\0') {
		erreur_fixer(ch->err, r->ligne, "relay : « credentials_file » : chemin vide");
		return false;
	}
	return true;
}

static void liberer_relay(void *e)
{
	struct cfg_relay *r = e;
	free(r->host);
	free(r->mountpoint);
	free(r->local_mountpoint);
	free(r->credentials_file);
}

static const struct section SECTION_RELAY = {
	"relay", CHAMPS_RELAY, NB(CHAMPS_RELAY), sizeof(struct cfg_relay), defauts_relay, verifier_relay, liberer_relay,
};

// wasm_rtcm_filter (docs/extensions/modules-externes.md § 4) ---------------------------------

// 64 chiffres hexadécimaux (empreinte SHA-256), toute casse.
[[nodiscard]] static bool sha256_valide(const char *t)
{
	size_t n = 0;
	for (; t[n] != '\0'; n++) {
		char c = t[n];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
			return false;
		}
	}
	return n == 64;
}

static const struct champ CHAMPS_WASM_FILTRE[] = {
	CHAMP(struct cfg_wasm_filtre, file, T_TEXTE, 0, 0, true),
	CHAMP(struct cfg_wasm_filtre, sha256, T_TEXTE, 0, 0, true),
	CHAMP(struct cfg_wasm_filtre, apply, T_MOUNTPOINT, 0, 0, true),
	CHAMP(struct cfg_wasm_filtre, max_instructions, T_ENTIER, CONFIG_WASM_INSTRUCTIONS_MIN,
	      CONFIG_WASM_INSTRUCTIONS_MAX, false),
	CHAMP(struct cfg_wasm_filtre, max_memory_pages, T_ENTIER, 1, CONFIG_WASM_PAGES_MAX, false),
};

static void defauts_wasm_filtre(void *e, unsigned long ligne)
{
	*(struct cfg_wasm_filtre *)e = (struct cfg_wasm_filtre){
		.ligne = ligne,
		.max_instructions = CONFIG_WASM_INSTRUCTIONS_DEFAUT,
		.max_memory_pages = CONFIG_WASM_PAGES_DEFAUT,
	};
}

[[nodiscard]] static bool verifier_wasm_filtre(struct chargeur *ch, void *e)
{
	const struct cfg_wasm_filtre *f = e;
	if (!sha256_valide(f->sha256)) {
		erreur_fixer(ch->err, f->ligne, "wasm_rtcm_filter : « sha256 » : 64 chiffres hexadécimaux attendus");
		return false;
	}
	return true;
}

static void liberer_wasm_filtre(void *e)
{
	struct cfg_wasm_filtre *f = e;
	free(f->file);
	free(f->sha256);
	free(f->apply);
}

static const struct section SECTION_WASM_FILTRE = {
	"wasm_rtcm_filter", CHAMPS_WASM_FILTRE, NB(CHAMPS_WASM_FILTRE), sizeof(struct cfg_wasm_filtre),
	defauts_wasm_filtre, verifier_wasm_filtre, liberer_wasm_filtre,
};

// L'hôte désigne-t-il cette machine par l'adresse de bouclage (127.0.0.0/8, ::1,
// ::ffff:127.x.y.z) ou le nom « localhost » (et ses sous-noms) ?
[[nodiscard]] static bool hote_bouclage(const char *h)
{
	size_t n = strlen(h);
	static const char suffixe[] = ".localhost";
	if (strcasecmp(h, "localhost") == 0 ||
	    (n > sizeof suffixe - 1 && strcasecmp(h + n - (sizeof suffixe - 1), suffixe) == 0)) {
		return true;
	}
	unsigned char o[sizeof(struct in6_addr)];
	if (inet_pton(AF_INET, h, o) == 1) {
		return o[0] == 127;
	}
	if (inet_pton(AF_INET6, h, o) != 1) {
		return false;
	}
	static const unsigned char un[16] = {[15] = 1};
	static const unsigned char ffff[12] = {[10] = 0xff, [11] = 0xff};
	return memcmp(o, un, 16) == 0 || (memcmp(o, ffff, 12) == 0 && o[12] == 127);
}

// Adresse d'écoute « toutes les adresses » (0.0.0.0, ::) ?
[[nodiscard]] static bool ip_toutes(const char *ip)
{
	return config_meme_adresse(ip, "0.0.0.0") || config_meme_adresse(ip, "::");
}

// Le relais vise-t-il une écoute de ce caster (boucle) ? Même port, et même adresse, ou une
// adresse de bouclage vers une écoute sur toutes les adresses ou sur le bouclage. Un nom qui
// désigne cette machine sans être « localhost » n'est pas vu ici : le jeton de la requête
// (AMONT_ENTETE_JETON) le voit au premier essai.
[[nodiscard]] static bool relais_vers_soi(const struct caster_config *cfg, const struct cfg_relay *r)
{
	for (size_t k = 0; k < cfg->nb_listen; k++) {
		const struct cfg_listen *l = &cfg->listen[k];
		if (l->port != r->port) {
			continue;
		}
		if (config_meme_adresse(r->host, l->ip) ||
		    (hote_bouclage(r->host) && (ip_toutes(l->ip) || hote_bouclage(l->ip)))) {
			return true;
		}
	}
	return false;
}

// syslog ---------------------------------------------------------------------------------------

static const struct champ CHAMPS_SYSLOG[] = {
	CHAMP(struct cfg_syslog, facility, T_FACILITE, 0, 0, true),
	CHAMP(struct cfg_syslog, log_level, T_NIVEAU, 0, 0, false),
};

static void defauts_syslog(void *e, unsigned long ligne)
{
	*(struct cfg_syslog *)e = (struct cfg_syslog){ .ligne = ligne, .log_level = NIVEAU_INFO };
}

static void liberer_syslog(void *e)
{
	free(((struct cfg_syslog *)e)->facility);
}

static const struct section SECTION_SYSLOG = {
	"syslog", CHAMPS_SYSLOG, NB(CHAMPS_SYSLOG), sizeof(struct cfg_syslog),
	defauts_syslog, nullptr, liberer_syslog,
};

// graylog --------------------------------------------------------------------------------------

static const struct champ CHAMPS_GRAYLOG[] = {
	CHAMP(struct cfg_graylog, host, T_HOTE, 0, 0, true),
	CHAMP(struct cfg_graylog, port, T_PORT, 1, 65535, true),
	CHAMP(struct cfg_graylog, uri, T_TEXTE, 0, 0, false),
	CHAMP(struct cfg_graylog, tls, T_BOOLEEN, 0, 0, false),
	CHAMP(struct cfg_graylog, log_level, T_NIVEAU, 0, 0, false),
	CHAMP(struct cfg_graylog, retry_delay, T_ENTIER, 0, 86400, false),
	CHAMP(struct cfg_graylog, queue_max_size, T_ENTIER, 0, GIO, false),
	CHAMP(struct cfg_graylog, drainfile, T_TEXTE, 0, 0, false),
	CHAMP(struct cfg_graylog, bulk_max_size, T_ENTIER, 0, GIO, false),
	CHAMP(struct cfg_graylog, authorization, T_TEXTE, 0, 0, false),
};

static void defauts_graylog(void *e, unsigned long ligne)
{
	*(struct cfg_graylog *)e = (struct cfg_graylog){
		.ligne = ligne,
		.log_level = NIVEAU_INFO,
		.retry_delay = CONFIG_NON_FIXE,
		.queue_max_size = CONFIG_NON_FIXE,
		.bulk_max_size = CONFIG_NON_FIXE,
	};
}

static void liberer_graylog(void *e)
{
	struct cfg_graylog *g = e;
	free(g->host);
	free(g->uri);
	free(g->drainfile);
	if (g->authorization != nullptr) {
		OPENSSL_cleanse(g->authorization, strlen(g->authorization));
		free(g->authorization);
	}
}

static const struct section SECTION_GRAYLOG = {
	"graylog", CHAMPS_GRAYLOG, NB(CHAMPS_GRAYLOG), sizeof(struct cfg_graylog),
	defauts_graylog, nullptr, liberer_graylog,
};

// rtcm_filter et convert -----------------------------------------------------------------------

static const struct champ CHAMPS_CONVERT[] = {
	CHAMP(struct cfg_convert, types, T_TYPES_RTCM, 0, 0, true),
	CHAMP(struct cfg_convert, conversion, T_CONVERSION, 0, 0, true),
};

static void defauts_convert(void *e, unsigned long ligne)
{
	*(struct cfg_convert *)e = (struct cfg_convert){ .ligne = ligne };
}

static void liberer_convert(void *e)
{
	free(((struct cfg_convert *)e)->types.types);
}

static const struct section SECTION_CONVERT = {
	"rtcm_filter.convert", CHAMPS_CONVERT, NB(CHAMPS_CONVERT), sizeof(struct cfg_convert),
	defauts_convert, nullptr, liberer_convert,
};

[[nodiscard]] static bool special_convert(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct cfg_rtcm_filter *f = base;
	void *t;
	size_t n;
	if (!lire_sections(ch, p, &SECTION_CONVERT, &t, &n)) {
		return false;
	}
	f->convert = t;
	f->nb_convert = n;
	return true;
}

static const struct champ CHAMPS_RTCM_FILTER[] = {
	CHAMP(struct cfg_rtcm_filter, apply, T_MOUNTPOINT, 0, 0, true),
	CHAMP(struct cfg_rtcm_filter, pass, T_TYPES_RTCM, 0, 0, false),
	SPECIAL("convert", special_convert),
};

static void defauts_rtcm_filter(void *e, unsigned long ligne)
{
	*(struct cfg_rtcm_filter *)e = (struct cfg_rtcm_filter){ .ligne = ligne };
}

static void liberer_rtcm_filter(void *e)
{
	struct cfg_rtcm_filter *f = e;
	free(f->apply);
	free(f->pass.types);
	for (size_t k = 0; k < f->nb_convert; k++) {
		liberer_convert(&f->convert[k]);
	}
	free(f->convert);
}

static const struct section SECTION_RTCM_FILTER = {
	"rtcm_filter", CHAMPS_RTCM_FILTER, NB(CHAMPS_RTCM_FILTER), sizeof(struct cfg_rtcm_filter),
	defauts_rtcm_filter, nullptr, liberer_rtcm_filter,
};

// Racine ---------------------------------------------------------------------------------------

[[nodiscard]] static bool special_listen(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_LISTEN, &t, &cfg->nb_listen)) {
		return false;
	}
	cfg->listen = t;
	return true;
}

[[nodiscard]] static bool special_proxy(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_PROXY, &t, &cfg->nb_proxy)) {
		return false;
	}
	cfg->proxy = t;
	return true;
}

[[nodiscard]] static bool special_vbs(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_VBS, &t, &cfg->nb_vbs)) {
		return false;
	}
	cfg->vbs = t;
	return true;
}

[[nodiscard]] static bool special_relay(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_RELAY, &t, &cfg->nb_relay)) {
		return false;
	}
	cfg->relay = t;
	return true;
}

[[nodiscard]] static bool special_syslog(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_SYSLOG, &t, &cfg->nb_syslog)) {
		return false;
	}
	cfg->syslog = t;
	return true;
}

[[nodiscard]] static bool special_graylog(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_GRAYLOG, &t, &cfg->nb_graylog)) {
		return false;
	}
	cfg->graylog = t;
	return true;
}

[[nodiscard]] static bool special_wasm_filtre(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_WASM_FILTRE, &t, &cfg->nb_wasm_rtcm_filter)) {
		return false;
	}
	cfg->wasm_rtcm_filter = t;
	return true;
}

[[nodiscard]] static bool special_rtcm_filter(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	void *t;
	if (!lire_sections(ch, p, &SECTION_RTCM_FILTER, &t, &cfg->nb_rtcm_filter)) {
		return false;
	}
	cfg->rtcm_filter = t;
	return true;
}

// Liste d'adresses ou de préfixes, en bloc ou en ligne (`[ "127.0.0.1" ]`), pour la clé `cle`.
[[nodiscard]] static bool lire_adresses(struct chargeur *ch, const struct yaml_paire *p, const char *cle,
					char ***tableau, size_t *nb)
{
	const struct yaml_noeud *v = p->valeur;

	if (v->genre == YAML_NUL) {
		return true;
	}
	if (v->genre != YAML_SEQUENCE) {
		erreur_fixer(ch->err, p->ligne, "« %s » : liste d'adresses attendue", cle);
		return false;
	}
	if (v->nb_elements == 0) {
		return true;
	}
	*tableau = calloc(v->nb_elements, sizeof **tableau);
	if (*tableau == nullptr) {
		erreur_fixer(ch->err, p->ligne, "mémoire épuisée");
		return false;
	}
	for (size_t k = 0; k < v->nb_elements; k++) {
		const struct yaml_noeud *e = v->elements[k];
		if (e->genre != YAML_SCALAIRE || !adresse_valide(e->texte, true)) {
			erreur_fixer(ch->err, e->ligne, "« %s » : adresse IP ou préfixe (a.b.c.d/n) attendu", cle);
			return false;
		}
		if (!dupliquer(ch, e->ligne, e->texte, &(*tableau)[k])) {
			return false;
		}
		*nb = k + 1;
	}
	return true;
}

[[nodiscard]] static bool special_trusted_http_proxy(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	return lire_adresses(ch, p, "trusted_http_proxy", &cfg->trusted_http_proxy, &cfg->nb_trusted_http_proxy);
}

// Liste de noms de points de montage (`cle`), chacun une seule fois.
[[nodiscard]] static bool lire_montages(struct chargeur *ch, const struct yaml_paire *p, const char *cle,
					char ***tableau, size_t *nb)
{
	const struct yaml_noeud *v = p->valeur;

	if (v->genre == YAML_NUL) {
		return true;
	}
	if (v->genre != YAML_SEQUENCE) {
		erreur_fixer(ch->err, p->ligne, "« %s » : liste de points de montage attendue", cle);
		return false;
	}
	if (v->nb_elements == 0) {
		return true;
	}
	*tableau = calloc(v->nb_elements, sizeof **tableau);
	if (*tableau == nullptr) {
		erreur_fixer(ch->err, p->ligne, "mémoire épuisée");
		return false;
	}
	for (size_t k = 0; k < v->nb_elements; k++) {
		const struct yaml_noeud *e = v->elements[k];
		if (e->genre != YAML_SCALAIRE || !mountpoint_valide(e->texte)) {
			erreur_fixer(ch->err, e->ligne,
				     "« %s » : point de montage (lettres, chiffres, _ - ., 100 au plus) attendu", cle);
			return false;
		}
		for (size_t j = 0; j < k; j++) {
			if (strcmp((*tableau)[j], e->texte) == 0) {
				erreur_fixer(ch->err, e->ligne, "« %s » : « %s » écrit deux fois", cle, e->texte);
				return false;
			}
		}
		if (!dupliquer(ch, e->ligne, e->texte, &(*tableau)[k])) {
			return false;
		}
		*nb = k + 1;
	}
	return true;
}

// Extension : points de montage relayés en flux brut (docs/contrats/ntrip.md § 7.1).
[[nodiscard]] static bool special_raw_mountpoints(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	return lire_montages(ch, p, "raw_mountpoints", &cfg->raw_mountpoints, &cfg->nb_raw_mountpoints);
}

// Extension : points de montage PPP-RTK, écartés de NEAR et du VBS (docs/contrats/ntrip.md § 2.3).
[[nodiscard]] static bool special_ppp_rtk_mountpoints(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	return lire_montages(ch, p, "ppp_rtk_mountpoints", &cfg->ppp_rtk_mountpoints, &cfg->nb_ppp_rtk_mountpoints);
}

// Extension : adresses du hub qui pilote ce caster (docs/contrats/auth.md § 4.3).
[[nodiscard]] static bool special_hub_addresses(struct chargeur *ch, const struct yaml_paire *p, void *base)
{
	struct caster_config *cfg = base;
	return lire_adresses(ch, p, "hub_addresses", &cfg->hub_addresses, &cfg->nb_hub_addresses);
}

static const struct champ CHAMPS_RACINE[] = {
	SPECIAL("listen", special_listen),
	SPECIAL("proxy", special_proxy),
	SPECIAL("vbs", special_vbs),
	SPECIAL("syslog", special_syslog),
	SPECIAL("graylog", special_graylog),
	SPECIAL("rtcm_filter", special_rtcm_filter),
	SPECIAL("relay", special_relay), // extension (docs/extensions/relais-amont.md)
	SPECIAL("trusted_http_proxy", special_trusted_http_proxy),
	CHAMP(struct caster_config, trusted_http_ip_header, T_ENTETE_HTTP, 0, 0, false),
	CHAMP(struct caster_config, host_auth_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, blocklist_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, blocklist_drop_on_reload, T_BOOLEEN, 0, 0, false),
	SPECIAL("hub_addresses", special_hub_addresses), // extension (auth.md § 4.3)
	SPECIAL("raw_mountpoints", special_raw_mountpoints), // extension (ntrip.md § 7.1)
	SPECIAL("ppp_rtk_mountpoints", special_ppp_rtk_mountpoints), // extension (ntrip.md § 2.3)
	CHAMP(struct caster_config, source_auth_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, sourcetable_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, access_log, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, log, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, log_level, T_NIVEAU, 0, 0, false),
	CHAMP(struct caster_config, log_retention_days, T_ENTIER, 0, 36500, false),
	CHAMP(struct caster_config, log_max_mb, T_ENTIER, 0, 1048576, false),
	CHAMP(struct caster_config, hysteresis_m, T_REEL, 0, HYSTERESIS_MAX_M, false),
	CHAMP(struct caster_config, near_respect_rights, T_BOOLEEN, 0, 0, false), // extension (ntrip.md § 2.3)
	CHAMP(struct caster_config, backlog_socket, T_ENTIER, 1, GIO, false),
	CHAMP(struct caster_config, backlog_evbuffer, T_ENTIER, 1, GIO, false),
	CHAMP(struct caster_config, admin_user, T_UTILISATEUR, 0, 0, false),
	CHAMP(struct caster_config, virtual_api, T_BOOLEEN, 0, 0, false),
	// API d'administration JSON (admin-api.md § 1) : forme des identifiants.
	CHAMP(struct caster_config, admin_header_auth, T_BOOLEEN, 0, 0, false),
	CHAMP(struct caster_config, admin_url_credentials, T_BOOLEEN, 0, 0, false),
	CHAMP(struct caster_config, ntripsrv_default_read_timeout, T_ENTIER, 0, JOUR, false),
	CHAMP(struct caster_config, ntripsrv_default_write_timeout, T_ENTIER, 0, JOUR, false),
	CHAMP(struct caster_config, ntripcli_default_read_timeout, T_ENTIER, 0, JOUR, false),
	CHAMP(struct caster_config, ntripcli_default_write_timeout, T_ENTIER, 0, JOUR, false),
	CHAMP(struct caster_config, source_read_timeout, T_ENTIER, 0, JOUR, false),
	CHAMP(struct caster_config, idle_max_delay, T_ENTIER, 0, JOUR, false),
	CHAMP(struct caster_config, http_content_length_max, T_ENTIER, 0, GIO, false),
	CHAMP(struct caster_config, http_header_max_size, T_ENTIER, 1, MIO, false),
	// Extensions (docs/extensions/acces.md).
	CHAMP(struct caster_config, rover_auth_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, ban_failures, T_ENTIER, 0, 1000, false),
	CHAMP(struct caster_config, ban_window, T_ENTIER, 1, JOUR, false),
	CHAMP(struct caster_config, ban_duration, T_ENTIER, 1, JOUR, false),
	CHAMP(struct caster_config, ban_max_duration, T_ENTIER, 1, 30 * JOUR, false),
	CHAMP(struct caster_config, max_clients, T_ENTIER, 0, 10000000, false),
	// Noms admis par le joker (auth.md § 3.1) ; 100 : taille d'un nom de point de montage (règle du
	// hub, comme vbs_mountpoint).
	CHAMP(struct caster_config, mountpoint_name_min, T_ENTIER, 1, 100, false),
	CHAMP(struct caster_config, mountpoint_name_max, T_ENTIER, 1, 100, false),
	// Page des métriques (docs/contrats/metrics.md).
	CHAMP(struct caster_config, metrics, T_BOOLEEN, 0, 0, false),
	// Événements (docs/contrats/evenements.md).
	CHAMP(struct caster_config, events_socket, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, events_key_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, events_name, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, events_totals_period, T_ENTIER, 3600, JOUR, false),
	CHAMP(struct caster_config, events_gelf, T_TEXTE, 0, 0, false),
	// Historique des connexions (docs/extensions/historique-gelf.md).
	CHAMP(struct caster_config, history_csv, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, history_retention_days, T_ENTIER, 0, HISTORIQUE_RETENTION_MAX, false),
	CHAMP(struct caster_config, history_max_mb, T_ENTIER, 0, HISTORIQUE_PLAFOND_MAX, false),
	// API d'administration en Protobuf (docs/contrats/admin-protobuf.md).
	CHAMP(struct caster_config, protobuf_api, T_BOOLEEN, 0, 0, false),
	CHAMP(struct caster_config, protobuf_api_state_file, T_TEXTE, 0, 0, false),
#ifdef CASTER_ESSAIS
	CHAMP(struct caster_config, essai_events_totals_period, T_ENTIER, 10, 3599, false),
#endif
	// ClickHouse (docs/extensions/clickhouse.md).
	CHAMP(struct caster_config, clickhouse_url, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, clickhouse_database, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, clickhouse_table, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, clickhouse_user, T_TEXTE, 0, 0, false),
	// Secret : chemin et contenu jamais recopiés (journal, résumé de --check, événements, métriques).
	CHAMP(struct caster_config, clickhouse_password_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, clickhouse_queue_max, T_ENTIER, 10, 1000000, false),
	CHAMP(struct caster_config, clickhouse_batch_max, T_ENTIER, 1, 10000, false),
	CHAMP(struct caster_config, clickhouse_flush_ms, T_ENTIER, 100, 60000, false),
	CHAMP(struct caster_config, clickhouse_timeout, T_ENTIER, 1, 120, false),
	CHAMP(struct caster_config, clickhouse_ttl_days, T_ENTIER, 0, CH_TTL_MAX_JOURS, false),
	CHAMP(struct caster_config, clickhouse_max_attempts, T_ENTIER, 1, 1000, false),
	CHAMP(struct caster_config, clickhouse_max_mb, T_ENTIER, 0, CH_PLAFOND_MAX_MO, false),
	// Modules WebAssembly (docs/extensions/modules-externes.md § 4).
	CHAMP(struct caster_config, wasm_access_rule_file, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, wasm_access_rule_sha256, T_TEXTE, 0, 0, false),
	CHAMP(struct caster_config, wasm_access_rule_max_instructions, T_ENTIER, CONFIG_WASM_INSTRUCTIONS_MIN,
	      CONFIG_WASM_INSTRUCTIONS_MAX, false),
	CHAMP(struct caster_config, wasm_access_rule_max_memory_pages, T_ENTIER, 1, CONFIG_WASM_PAGES_MAX, false),
	SPECIAL("wasm_rtcm_filter", special_wasm_filtre),
	CHAMP(struct caster_config, wasm_alert_errors, T_ENTIER, 1, 1000000, false),
	CHAMP(struct caster_config, wasm_alert_window, T_ENTIER, 1, JOUR, false),
	CHAMP(struct caster_config, wasm_disable_after_errors, T_ENTIER, 0, 1000000, false),
};

static_assert(NB(CHAMPS_RACINE) <= CHAMPS_MAX, "masque des clés vues : CHAMPS_MAX bits");

static void defauts_racine(struct caster_config *cfg)
{
	*cfg = (struct caster_config){
		.log_level = NIVEAU_INFO,
		.hysteresis_m = 500.0,
		.backlog_socket = 114688,
		.backlog_evbuffer = 16384,
		// Défauts mesurés sur l'actuel (docs/contrats/defauts.md).
		.ntripsrv_default_read_timeout = 60,
		.ntripsrv_default_write_timeout = CONFIG_NON_FIXE,
		// Connexions sortantes (VBS) : défauts de l'actuel non mesurés ; 60 s comme les autres.
		.ntripcli_default_read_timeout = 60,
		.ntripcli_default_write_timeout = 60,
		.source_read_timeout = 60,
		.idle_max_delay = 60,
		.http_content_length_max = 4000000,
		.http_header_max_size = 8192,
		// Extensions : bannissement après 5 échecs en 1 min, 1 min puis doublé jusqu'à 1 h.
		.ban_failures = 5,
		.ban_window = 60,
		.ban_duration = 60,
		.ban_max_duration = 3600,
		.max_clients = 0,
		.mountpoint_name_min = 3,
		.mountpoint_name_max = 5,
		.events_totals_period = 3600,
		.history_retention_days = 182,
		.history_max_mb = 1024,
		.log_retention_days = 182, // décision du propriétaire du 04/12/2026 : 6 mois
		.log_max_mb = 1024,        // même décision : les plus anciens effacés au-delà
		// Identifiants de l'API d'administration dans l'adresse ou le corps : acceptés, comme
		// l'actuel (le hub les envoie ainsi) ; `false` les refuse (admin-api.md § 1).
		.admin_url_credentials = true,
		.clickhouse_queue_max = 20000,
		.clickhouse_batch_max = 1000,
		.clickhouse_flush_ms = 5000,
		.clickhouse_timeout = 10,
		.clickhouse_ttl_days = CH_TTL_DEFAUT_JOURS,
		.clickhouse_max_attempts = 10,
		.clickhouse_max_mb = 1024,
		.wasm_access_rule_max_instructions = CONFIG_WASM_INSTRUCTIONS_DEFAUT,
		.wasm_access_rule_max_memory_pages = CONFIG_WASM_PAGES_DEFAUT,
		.wasm_alert_errors = 10,
		.wasm_alert_window = 60,
		.wasm_disable_after_errors = 20,
	};
}

// Textes de la racine qui prennent un défaut quand la clé est absente (posés par verifier_racine).
static const struct {
	const char *cle;
	const char *valeur;
	size_t decalage;
} TEXTES_PAR_DEFAUT[] = {
	// Sans admin_user, l'actuel prend le compte « admin » de source.auth (defauts.md).
	{ .cle = "admin_user", .valeur = "admin", .decalage = offsetof(struct caster_config, admin_user) },
};

[[nodiscard]] int64_t config_periode_totaux(const struct caster_config *cfg)
{
	return cfg->essai_events_totals_period > 0 ? cfg->essai_events_totals_period : cfg->events_totals_period;
}

// Clés clickhouse_* (docs/extensions/clickhouse.md § 2). Les messages ne recopient ni l'adresse
// ni le nom d'utilisateur.
[[nodiscard]] static bool verifier_clickhouse(struct chargeur *ch, unsigned long ligne)
{
	struct caster_config *cfg = ch->cfg;
	if (cfg->clickhouse_url == nullptr) {
		if (cfg->clickhouse_database != nullptr || cfg->clickhouse_table != nullptr ||
		    cfg->clickhouse_user != nullptr || cfg->clickhouse_password_file != nullptr) {
			erreur_fixer(ch->err, ligne, "les clés « clickhouse_* » demandent « clickhouse_url »");
			return false;
		}
		return true;
	}
	struct ch_url u;
	struct erreur e;
	if (!ch_url_lire(cfg->clickhouse_url, &u, &e)) {
		erreur_fixer(ch->err, ligne, "« clickhouse_url » : %s", e.texte);
		return false;
	}
	if ((cfg->clickhouse_database != nullptr && !ch_nom_valide(cfg->clickhouse_database)) ||
	    (cfg->clickhouse_table != nullptr && !ch_nom_valide(cfg->clickhouse_table))) {
		erreur_fixer(ch->err, ligne,
			     "« clickhouse_database », « clickhouse_table » : 1 à 64 caractères A-Z, a-z, 0-9, « _ », "
			     "pas de chiffre en tête");
		return false;
	}
	if (cfg->clickhouse_user != nullptr && !ch_utilisateur_valide(cfg->clickhouse_user)) {
		erreur_fixer(ch->err, ligne, "« clickhouse_user » : 1 à 64 caractères A-Z, a-z, 0-9, « _ . @ - »");
		return false;
	}
	if (cfg->clickhouse_password_file != nullptr && cfg->clickhouse_user == nullptr) {
		erreur_fixer(ch->err, ligne, "« clickhouse_password_file » demande « clickhouse_user »");
		return false;
	}
	return true;
}

// Clés wasm_* (docs/contrats/caster-yaml.md § Modules WebAssembly).
[[nodiscard]] static bool verifier_wasm(struct chargeur *ch, unsigned long ligne)
{
	struct caster_config *cfg = ch->cfg;
	if ((cfg->wasm_access_rule_file == nullptr) != (cfg->wasm_access_rule_sha256 == nullptr)) {
		erreur_fixer(ch->err, ligne, "« wasm_access_rule_file » et « wasm_access_rule_sha256 » vont ensemble");
		return false;
	}
	if (cfg->wasm_access_rule_sha256 != nullptr && !sha256_valide(cfg->wasm_access_rule_sha256)) {
		erreur_fixer(ch->err, ligne, "« wasm_access_rule_sha256 » : 64 chiffres hexadécimaux attendus");
		return false;
	}
	if (cfg->nb_wasm_rtcm_filter > CONFIG_WASM_FILTRES_MAX) {
		erreur_fixer(ch->err, cfg->wasm_rtcm_filter[CONFIG_WASM_FILTRES_MAX].ligne,
			     "wasm_rtcm_filter : %d éléments au plus", CONFIG_WASM_FILTRES_MAX);
		return false;
	}
	for (size_t i = 0; i < cfg->nb_wasm_rtcm_filter; i++) {
		for (size_t j = 0; j < i; j++) {
			if (strcmp(cfg->wasm_rtcm_filter[i].apply, cfg->wasm_rtcm_filter[j].apply) == 0) {
				erreur_fixer(ch->err, cfg->wasm_rtcm_filter[i].ligne,
					     "wasm_rtcm_filter : même point de montage que l'élément ligne %lu",
					     cfg->wasm_rtcm_filter[j].ligne);
				return false;
			}
		}
		// Un flux brut n'a pas de trames : le module ne verrait jamais rien.
		for (size_t j = 0; j < cfg->nb_raw_mountpoints; j++) {
			if (strcmp(cfg->wasm_rtcm_filter[i].apply, cfg->raw_mountpoints[j]) == 0) {
				erreur_fixer(ch->err, cfg->wasm_rtcm_filter[i].ligne,
					     "wasm_rtcm_filter : « %s » est dans raw_mountpoints (flux brut, sans trames RTCM)",
					     cfg->raw_mountpoints[j]);
				return false;
			}
		}
	}
	return true;
}

[[nodiscard]] static bool verifier_racine(struct chargeur *ch, unsigned long ligne)
{
	struct caster_config *cfg = ch->cfg;

	// Textes absents qui prennent un défaut (TEXTES_PAR_DEFAUT, rendus aussi par la description).
	for (size_t k = 0; k < NB(TEXTES_PAR_DEFAUT); k++) {
		void *place = (char *)cfg + TEXTES_PAR_DEFAUT[k].decalage;
		char **champ = place;
		if (*champ == nullptr && !dupliquer(ch, ligne, TEXTES_PAR_DEFAUT[k].valeur, champ)) {
			return false;
		}
	}

	if (cfg->ban_duration > cfg->ban_max_duration) {
		erreur_fixer(ch->err, ligne, "« ban_duration » plus grand que « ban_max_duration »");
		return false;
	}
	if (!cfg->admin_url_credentials && !cfg->admin_header_auth) {
		erreur_fixer(ch->err, ligne,
			     "« admin_url_credentials: false » demande « admin_header_auth: true » (sinon l'API "
			     "d'administration n'a plus aucun accès)");
		return false;
	}
	if (cfg->mountpoint_name_min > cfg->mountpoint_name_max) {
		erreur_fixer(ch->err, ligne, "« mountpoint_name_min » plus grand que « mountpoint_name_max »");
		return false;
	}
	bool evenements = cfg->events_socket != nullptr || cfg->events_gelf != nullptr || cfg->clickhouse_url != nullptr;
	if (!evenements && (cfg->events_key_file != nullptr || cfg->events_name != nullptr)) {
		erreur_fixer(ch->err, ligne,
			     "« events_key_file » et « events_name » demandent « events_socket », « events_gelf » ou "
			     "« clickhouse_url »");
		return false;
	}
	if (evenements && (cfg->events_key_file == nullptr || cfg->events_name == nullptr)) {
		erreur_fixer(ch->err, ligne, "« %s » demande « events_key_file » et « events_name »",
			     cfg->events_socket != nullptr ? "events_socket"
			     : cfg->events_gelf != nullptr ? "events_gelf"
							   : "clickhouse_url");
		return false;
	}
	if ((cfg->events_socket != nullptr && cfg->events_socket[0] == '\0') ||
	    (evenements && cfg->events_key_file[0] == '\0')) {
		erreur_fixer(ch->err, ligne, "« events_socket » et « events_key_file » : chemin vide");
		return false;
	}
	if (cfg->protobuf_api_state_file != nullptr && !cfg->protobuf_api) {
		erreur_fixer(ch->err, ligne, "« protobuf_api_state_file » demande « protobuf_api: true »");
		return false;
	}
	if (cfg->protobuf_api && (cfg->protobuf_api_state_file == nullptr || cfg->protobuf_api_state_file[0] == '\0')) {
		erreur_fixer(ch->err, ligne, "« protobuf_api » demande « protobuf_api_state_file » (chemin non vide)");
		return false;
	}
	if (cfg->history_csv != nullptr &&
	    (cfg->history_csv[0] == '\0' || cfg->history_csv[strlen(cfg->history_csv) - 1] == '/')) {
		erreur_fixer(ch->err, ligne, "« history_csv » : hors format (chemin de fichier attendu, pas un dossier)");
		return false;
	}
	if (cfg->events_gelf != nullptr) {
		struct sockaddr_storage sa;
		socklen_t lg;
		if (!gelf_adresse_lire(cfg->events_gelf, &sa, &lg)) {
			erreur_fixer(ch->err, ligne,
				     "« events_gelf » : adresse IP littérale et port attendus (« 127.0.0.1:12201 », "
				     "« [::1]:12201 »)");
			return false;
		}
	}
	if (!verifier_clickhouse(ch, ligne)) {
		return false;
	}
	if (!verifier_wasm(ch, ligne)) {
		return false;
	}
	if (cfg->events_name != nullptr && !evt_nom_valide(cfg->events_name)) {
		erreur_fixer(ch->err, ligne, "« events_name » : 1 à 32 caractères a-z, 0-9, « _ », « - » attendus");
		return false;
	}
	if (cfg->nb_listen == 0) {
		erreur_fixer(ch->err, ligne, "aucune écoute : la clé « listen » est obligatoire");
		return false;
	}
	for (size_t i = 0; i < cfg->nb_listen; i++) {
		for (size_t j = 0; j < i; j++) {
			if (cfg->listen[i].port == cfg->listen[j].port &&
			    config_meme_adresse(cfg->listen[i].ip, cfg->listen[j].ip)) {
				erreur_fixer(ch->err, cfg->listen[i].ligne,
					     "écoute en double : même adresse et même port que ligne %lu",
					     cfg->listen[j].ligne);
				return false;
			}
		}
	}
	for (size_t i = 0; i < cfg->nb_vbs; i++) {
		for (size_t j = 0; j < i; j++) {
			if (strcmp(cfg->vbs[i].vbs_mountpoint, cfg->vbs[j].vbs_mountpoint) == 0) {
				erreur_fixer(ch->err, cfg->vbs[i].ligne,
					     "vbs : même point de montage que l'élément ligne %lu", cfg->vbs[j].ligne);
				return false;
			}
		}
	}
	if (cfg->nb_relay > RELAIS_MAX) {
		erreur_fixer(ch->err, cfg->relay[RELAIS_MAX].ligne, "relay : %d éléments au plus", RELAIS_MAX);
		return false;
	}
	for (size_t i = 0; i < cfg->nb_relay; i++) {
		const struct cfg_relay *r = &cfg->relay[i];
		for (size_t j = 0; j < i; j++) {
			if (strcmp(r->local_mountpoint, cfg->relay[j].local_mountpoint) == 0) {
				erreur_fixer(ch->err, r->ligne, "relay : même « local_mountpoint » que l'élément ligne %lu",
					     cfg->relay[j].ligne);
				return false;
			}
		}
		for (size_t j = 0; j < cfg->nb_vbs; j++) {
			if (strcmp(r->local_mountpoint, cfg->vbs[j].vbs_mountpoint) == 0) {
				erreur_fixer(ch->err, r->ligne, "relay : « local_mountpoint » est le point de montage VBS ligne %lu",
					     cfg->vbs[j].ligne);
				return false;
			}
		}
		if (relais_vers_soi(cfg, r)) {
			erreur_fixer(ch->err, r->ligne, "relay : l'amont est une écoute de ce caster (boucle refusée)");
			return false;
		}
	}
	// Un point de montage VBS est virtuel : il ne porte aucun flux PPP-RTK.
	for (size_t i = 0; i < cfg->nb_vbs; i++) {
		for (size_t j = 0; j < cfg->nb_ppp_rtk_mountpoints; j++) {
			if (strcmp(cfg->vbs[i].vbs_mountpoint, cfg->ppp_rtk_mountpoints[j]) == 0) {
				erreur_fixer(ch->err, cfg->vbs[i].ligne,
					     "vbs : « %s » est dans ppp_rtk_mountpoints (un point de montage VBS est virtuel)",
					     cfg->ppp_rtk_mountpoints[j]);
				return false;
			}
		}
	}
	for (size_t i = 0; i < cfg->nb_rtcm_filter; i++) {
		for (size_t j = 0; j < i; j++) {
			if (strcmp(cfg->rtcm_filter[i].apply, cfg->rtcm_filter[j].apply) == 0) {
				erreur_fixer(ch->err, cfg->rtcm_filter[i].ligne,
					     "rtcm_filter : même point de montage que l'élément ligne %lu",
					     cfg->rtcm_filter[j].ligne);
				return false;
			}
		}
		// Un flux brut n'est pas découpé en trames : un filtre RTCM n'y laisserait rien passer.
		for (size_t j = 0; j < cfg->nb_raw_mountpoints; j++) {
			if (strcmp(cfg->rtcm_filter[i].apply, cfg->raw_mountpoints[j]) == 0) {
				erreur_fixer(ch->err, cfg->rtcm_filter[i].ligne,
					     "rtcm_filter : « %s » est dans raw_mountpoints (flux brut, sans trames RTCM)",
					     cfg->raw_mountpoints[j]);
				return false;
			}
		}
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Description des clés (schéma des réglages, src/config/schema.c). Tout est lu dans les tables
// ci-dessus et dans les fonctions de défauts : une clé ajoutée à une table est décrite d'office.

// Sections décrites après la racine, dans l'ordre de la lecture.
static const struct section *const SECTIONS_DECRITES[] = {
	&SECTION_LISTEN, &SECTION_PROXY, &SECTION_VBS, &SECTION_SYSLOG, &SECTION_GRAYLOG,
	&SECTION_RTCM_FILTER, &SECTION_CONVERT, &SECTION_RELAY, &SECTION_WASM_FILTRE,
};

// Un élément de n'importe quelle section, pour y poser ses défauts.
union element_defauts {
	struct caster_config racine;
	struct cfg_listen listen;
	struct cfg_proxy proxy;
	struct cfg_vbs vbs;
	struct cfg_syslog journal_systeme;
	struct cfg_graylog graylog;
	struct cfg_rtcm_filter rtcm_filter;
	struct cfg_convert convert;
	struct cfg_relay relay;
	struct cfg_wasm_filtre wasm_filtre;
};

[[nodiscard]] static enum config_genre genre_de(enum type_champ type)
{
	switch (type) {
	case T_TEXTE:
		return CONFIG_GENRE_TEXTE;
	case T_HOTE:
		return CONFIG_GENRE_HOTE;
	case T_IP:
		return CONFIG_GENRE_IP;
	case T_MOUNTPOINT:
		return CONFIG_GENRE_MOUNTPOINT;
	case T_ENTETE_HTTP:
		return CONFIG_GENRE_ENTETE_HTTP;
	case T_UTILISATEUR:
		return CONFIG_GENRE_UTILISATEUR;
	case T_FACILITE:
		return CONFIG_GENRE_FACILITE;
	case T_ENTIER:
		return CONFIG_GENRE_ENTIER;
	case T_PORT:
		return CONFIG_GENRE_PORT;
	case T_BOOLEEN:
		return CONFIG_GENRE_BOOLEEN;
	case T_REEL:
		return CONFIG_GENRE_REEL;
	case T_NIVEAU:
		return CONFIG_GENRE_NIVEAU;
	case T_CONVERSION:
		return CONFIG_GENRE_CONVERSION;
	case T_TYPES_RTCM:
		return CONFIG_GENRE_TYPES_RTCM;
	case T_SPECIAL:
		break;
	}
	return CONFIG_GENRE_INCONNU;
}

// Clé lue par une fonction (`special`) : liste d'éléments d'une section décrite, liste
// d'adresses, ou genre inconnu (la description échoue alors : schema.c le refuse).
static void decrire_special(const char *section, const struct champ *c, struct config_cle *sortie)
{
	char nom[128];
	nommer(nom, sizeof nom, section, c->cle);
	for (size_t k = 0; k < NB(SECTIONS_DECRITES); k++) {
		if (strcmp(SECTIONS_DECRITES[k]->nom, nom) == 0) {
			sortie->genre = CONFIG_GENRE_SECTIONS;
			sortie->sous_section = SECTIONS_DECRITES[k]->nom;
			return;
		}
	}
	if (c->special == special_raw_mountpoints || c->special == special_ppp_rtk_mountpoints) {
		sortie->genre = CONFIG_GENRE_MOUNTPOINTS;
		return;
	}
	sortie->genre = c->special == special_trusted_http_proxy || c->special == special_hub_addresses
				? CONFIG_GENRE_ADRESSES
				: CONFIG_GENRE_INCONNU;
}

// Défaut d'un champ, lu dans un élément où la fonction de défauts de sa section a écrit.
static void decrire_defaut(const struct champ *c, const unsigned char *base, bool racine, struct config_cle *sortie)
{
	const unsigned char *v = base + c->decalage;
	switch (c->type) {
	case T_TEXTE:
	case T_HOTE:
	case T_IP:
	case T_MOUNTPOINT:
	case T_ENTETE_HTTP:
	case T_UTILISATEUR:
	case T_FACILITE: {
		const char *t;
		memcpy(&t, v, sizeof t);
		for (size_t k = 0; racine && t == nullptr && k < NB(TEXTES_PAR_DEFAUT); k++) {
			if (strcmp(TEXTES_PAR_DEFAUT[k].cle, c->cle) == 0) {
				t = TEXTES_PAR_DEFAUT[k].valeur;
			}
		}
		sortie->defaut_texte = t; // jamais une copie : les défauts sont des textes fixes
		sortie->a_defaut = t != nullptr;
		return;
	}
	case T_ENTIER: {
		int64_t x;
		memcpy(&x, v, sizeof x);
		sortie->non_fixe = x == CONFIG_NON_FIXE;
		sortie->a_defaut = !sortie->non_fixe;
		sortie->defaut_entier = x;
		return;
	}
	case T_PORT: {
		uint16_t x;
		memcpy(&x, v, sizeof x);
		sortie->a_defaut = x != 0;
		sortie->defaut_entier = x;
		return;
	}
	case T_REEL:
		memcpy(&sortie->defaut_reel, v, sizeof sortie->defaut_reel);
		// NaN : absence qui a un sens propre (relay.gga_latitude : pas de GGA), pas de défaut.
		sortie->a_defaut = !isnan(sortie->defaut_reel);
		return;
	case T_BOOLEEN:
		memcpy(&sortie->defaut_booleen, v, sizeof sortie->defaut_booleen);
		sortie->a_defaut = true;
		return;
	case T_NIVEAU: {
		enum niveau_journal n;
		memcpy(&n, v, sizeof n);
		sortie->defaut_texte = config_nom_niveau(n);
		sortie->a_defaut = true;
		return;
	}
	case T_CONVERSION: {
		enum conversion_rtcm n;
		memcpy(&n, v, sizeof n);
		sortie->defaut_texte = (size_t)n < NB(CONVERSIONS) ? CONVERSIONS[n] : nullptr;
		sortie->a_defaut = sortie->defaut_texte != nullptr;
		return;
	}
	case T_TYPES_RTCM:
	case T_SPECIAL:
		return; // listes : vides par défaut
	}
}

[[nodiscard]] bool config_decrire_cle(size_t indice, struct config_cle *sortie)
{
	size_t n = 0;
	for (size_t s = 0; s <= NB(SECTIONS_DECRITES); s++) {
		const struct section *sec = s == 0 ? nullptr : SECTIONS_DECRITES[s - 1];
		const struct champ *champs = sec == nullptr ? CHAMPS_RACINE : sec->champs;
		size_t nb = sec == nullptr ? NB(CHAMPS_RACINE) : sec->nb_champs;
		for (size_t i = 0; i < nb; i++) {
			const struct champ *c = &champs[i];
			if (strncmp(c->cle, "essai_", 6) == 0 || n++ != indice) {
				continue;
			}
			const char *section = sec == nullptr ? "" : sec->nom;
			*sortie = (struct config_cle){
				.section = section,
				.cle = c->cle,
				.min = c->min,
				.max = c->max,
				.obligatoire = c->obligatoire,
				.genre = genre_de(c->type),
			};
			if (c->type == T_SPECIAL) {
				decrire_special(section, c, sortie);
				return true;
			}
			if (c->obligatoire) {
				return true; // pas de défaut : la clé doit être écrite
			}
			union element_defauts d = {};
			if (sec == nullptr) {
				defauts_racine(&d.racine);
			} else {
				sec->defauts(&d, 0);
			}
			decrire_defaut(c, (const unsigned char *)&d, sec == nullptr, sortie);
			return true;
		}
	}
	return false;
}

[[nodiscard]] const char *const *config_valeurs_permises(enum config_genre genre, size_t *nb, bool *casse_libre)
{
	// Casse : strcasecmp dans facilite_valide et lire_niveau, strcmp pour les conversions.
	*casse_libre = genre == CONFIG_GENRE_FACILITE || genre == CONFIG_GENRE_NIVEAU;
	switch (genre) {
	case CONFIG_GENRE_FACILITE:
		*nb = NB(FACILITES);
		return FACILITES;
	case CONFIG_GENRE_NIVEAU:
		*nb = NB(NOMS_NIVEAUX);
		return NOMS_NIVEAUX;
	case CONFIG_GENRE_CONVERSION:
		*nb = NB(CONVERSIONS);
		return CONVERSIONS;
	default:
		*nb = 0;
		return nullptr;
	}
}

// ---------------------------------------------------------------------------------------------

void config_liberer(struct caster_config *cfg)
{
	for (size_t k = 0; k < cfg->nb_listen; k++) {
		liberer_listen(&cfg->listen[k]);
	}
	free(cfg->listen);
	for (size_t k = 0; k < cfg->nb_proxy; k++) {
		liberer_proxy(&cfg->proxy[k]);
	}
	free(cfg->proxy);
	for (size_t k = 0; k < cfg->nb_vbs; k++) {
		liberer_vbs(&cfg->vbs[k]);
	}
	free(cfg->vbs);
	for (size_t k = 0; k < cfg->nb_syslog; k++) {
		liberer_syslog(&cfg->syslog[k]);
	}
	free(cfg->syslog);
	for (size_t k = 0; k < cfg->nb_graylog; k++) {
		liberer_graylog(&cfg->graylog[k]);
	}
	free(cfg->graylog);
	for (size_t k = 0; k < cfg->nb_rtcm_filter; k++) {
		liberer_rtcm_filter(&cfg->rtcm_filter[k]);
	}
	free(cfg->rtcm_filter);
	for (size_t k = 0; k < cfg->nb_relay; k++) {
		liberer_relay(&cfg->relay[k]);
	}
	free(cfg->relay);
	for (size_t k = 0; k < cfg->nb_wasm_rtcm_filter; k++) {
		liberer_wasm_filtre(&cfg->wasm_rtcm_filter[k]);
	}
	free(cfg->wasm_rtcm_filter);
	free(cfg->wasm_access_rule_file);
	free(cfg->wasm_access_rule_sha256);
	// trusted_http_proxy et hub_addresses sont remplis dans l'ordre : les cases au-delà de nb
	// sont nulles.
	if (cfg->raw_mountpoints != nullptr) {
		for (size_t k = 0; k < cfg->nb_raw_mountpoints; k++) {
			free(cfg->raw_mountpoints[k]);
		}
		free(cfg->raw_mountpoints);
	}
	if (cfg->ppp_rtk_mountpoints != nullptr) {
		for (size_t k = 0; k < cfg->nb_ppp_rtk_mountpoints; k++) {
			free(cfg->ppp_rtk_mountpoints[k]);
		}
		free(cfg->ppp_rtk_mountpoints);
	}
	if (cfg->hub_addresses != nullptr) {
		for (size_t k = 0; k < cfg->nb_hub_addresses; k++) {
			free(cfg->hub_addresses[k]);
		}
		free(cfg->hub_addresses);
	}
	if (cfg->trusted_http_proxy != nullptr) {
		for (size_t k = 0; k < cfg->nb_trusted_http_proxy; k++) {
			free(cfg->trusted_http_proxy[k]);
		}
		free(cfg->trusted_http_proxy);
	}
	free(cfg->trusted_http_ip_header);
	free(cfg->host_auth_file);
	free(cfg->blocklist_file);
	free(cfg->source_auth_file);
	free(cfg->sourcetable_file);
	free(cfg->access_log);
	free(cfg->log);
	free(cfg->admin_user);
	free(cfg->rover_auth_file);
	free(cfg->events_socket);
	free(cfg->events_key_file);
	free(cfg->protobuf_api_state_file);
	free(cfg->events_name);
	free(cfg->events_gelf);
	free(cfg->history_csv);
	free(cfg->clickhouse_url);
	free(cfg->clickhouse_database);
	free(cfg->clickhouse_table);
	free(cfg->clickhouse_user);
	free(cfg->clickhouse_password_file);
	for (size_t k = 0; k < cfg->nb_avertissements; k++) {
		free(cfg->avertissements[k]);
	}
	free(cfg->avertissements);
	*cfg = (struct caster_config){};
}

[[nodiscard]] bool config_lire_texte(const char *texte, size_t taille, struct caster_config *cfg, struct erreur *err)
{
	struct chargeur ch = { .cfg = cfg, .err = err };

	defauts_racine(cfg);
	erreur_effacer(err);
	struct yaml_noeud *racine = yaml_lire(texte, taille, err);
	if (racine == nullptr) {
		config_liberer(cfg);
		return false;
	}
	bool ok;
	if (racine->genre == YAML_NUL) {
		erreur_fixer(err, 0, "configuration vide");
		ok = false;
	} else {
		ok = appliquer(&ch, racine, "", CHAMPS_RACINE, NB(CHAMPS_RACINE), cfg) &&
		     verifier_racine(&ch, racine->ligne);
	}
	yaml_liberer(racine);
	if (!ok) {
		config_liberer(cfg);
	}
	return ok;
}

[[nodiscard]] bool config_lire_fichier(const char *chemin, struct caster_config *cfg, struct erreur *err)
{
	*cfg = (struct caster_config){};
	erreur_effacer(err);

	char *tampon;
	size_t lu;
	if (!fichier_lire(chemin, YAML_TAILLE_MAX, &tampon, &lu, err)) {
		return false;
	}
	bool ok = config_lire_texte(tampon, lu, cfg, err);
	fichier_liberer(tampon, lu);
	return ok;
}

// ---------------------------------------------------------------------------------------------
// Résumé

[[nodiscard]] static const char *ou_rien(const char *t)
{
	return t != nullptr ? t : "(non fixé)";
}

static void ecrire_entier(FILE *f, const char *nom, int64_t v, const char *unite)
{
	if (v == CONFIG_NON_FIXE) {
		fprintf(f, "  %s : (non fixé)\n", nom);
	} else {
		fprintf(f, "  %s : %lld%s\n", nom, (long long)v, unite);
	}
}

void config_resumer(const struct caster_config *cfg, FILE *f)
{
	fprintf(f, "Écoutes : %zu\n", cfg->nb_listen);
	for (size_t k = 0; k < cfg->nb_listen; k++) {
		const struct cfg_listen *l = &cfg->listen[k];
		bool v6 = strchr(l->ip, ':') != nullptr;
		const char *tls = "";
		if (l->tls) {
			tls = l->tls_min_version != nullptr && strcmp(l->tls_min_version, "1.3") == 0 ? ", TLS 1.3 au moins"
												       : ", TLS 1.2 au moins";
		}
		fprintf(f, "  - %s%s%s:%u, file %lld%s%s%s\n", v6 ? "[" : "", l->ip, v6 ? "]" : "",
			(unsigned)l->port, (long long)l->queue_size, tls,
			l->no_adm ? ", sans administration" : "", l->proxy_protocol ? ", ligne PROXY v1 exigée" : "");
	}
	for (size_t k = 0; k < cfg->nb_proxy; k++) {
		const struct cfg_proxy *p = &cfg->proxy[k];
		fprintf(f, "Caster amont : %s:%u, sourcetable toutes les %lld s%s%s\n", p->host,
			(unsigned)p->port, (long long)p->table_refresh_delay, p->filter_file ? ", filtre " : "",
			p->filter_file ? p->filter_file : "");
	}
	for (size_t k = 0; k < cfg->nb_vbs; k++) {
		const struct cfg_vbs *v = &cfg->vbs[k];
		fprintf(f, "VBS : « %s » vers %s:%u, de %g à %g km, hystérésis %g m, nouvel essai après %lld s\n",
			v->vbs_mountpoint, v->host, (unsigned)v->port, v->vbs_min_km, v->vbs_max_km, v->hysteresis_m,
			(long long)v->retry_delay);
	}
	for (size_t k = 0; k < cfg->nb_rtcm_filter; k++) {
		const struct cfg_rtcm_filter *r = &cfg->rtcm_filter[k];
		fprintf(f, "Filtre RTCM sur « %s » : %zu type(s) gardé(s), %zu conversion(s)\n", r->apply,
			r->pass.nb, r->nb_convert);
	}
	for (size_t k = 0; k < cfg->nb_relay; k++) {
		const struct cfg_relay *r = &cfg->relay[k];
		// Jamais les identifiants : le chemin de leur fichier seulement.
		(void)fprintf(f, "Relais amont : « %s » depuis %s:%u/%s, NTRIP %lld, identifiants %s%s, GGA %s, essais de %lld à %lld s, silence %lld s\n",
			r->local_mountpoint, r->host, (unsigned)r->port, r->mountpoint, (long long)r->ntrip_version,
			r->credentials_file != nullptr ? "dans " : "absents", r->credentials_file != nullptr ? r->credentials_file : "",
			isnan(r->gga_latitude) ? "non" : "oui", (long long)r->retry_delay_min, (long long)r->retry_delay_max,
			(long long)r->silence_timeout);
	}
	if (cfg->wasm_access_rule_file != nullptr) {
		(void)fprintf(f, "Règle d'accès WebAssembly : %s, %lld instructions, %lld page(s) de 64 Kio\n",
			cfg->wasm_access_rule_file, (long long)cfg->wasm_access_rule_max_instructions,
			(long long)cfg->wasm_access_rule_max_memory_pages);
	}
	for (size_t k = 0; k < cfg->nb_wasm_rtcm_filter; k++) {
		const struct cfg_wasm_filtre *w = &cfg->wasm_rtcm_filter[k];
		(void)fprintf(f, "Filtre RTCM WebAssembly sur « %s » : %s, %lld instructions, %lld page(s) de 64 Kio\n", w->apply,
			w->file, (long long)w->max_instructions, (long long)w->max_memory_pages);
	}
	for (size_t k = 0; k < cfg->nb_syslog; k++) {
		fprintf(f, "Syslog : %s, niveau %s\n", cfg->syslog[k].facility,
			config_nom_niveau(cfg->syslog[k].log_level));
	}
	for (size_t k = 0; k < cfg->nb_graylog; k++) {
		const struct cfg_graylog *g = &cfg->graylog[k];
		fprintf(f, "Graylog : %s:%u%s%s, niveau %s, jeton %s\n", g->host, (unsigned)g->port,
			g->uri ? g->uri : "", g->tls ? " (TLS)" : "", config_nom_niveau(g->log_level),
			g->authorization ? "défini" : "absent");
	}
	if (cfg->nb_trusted_http_proxy > 0) {
		fprintf(f, "Mandataires de confiance :");
		for (size_t k = 0; k < cfg->nb_trusted_http_proxy; k++) {
			fprintf(f, " %s", cfg->trusted_http_proxy[k]);
		}
		fprintf(f, " (en-tête %s)\n", ou_rien(cfg->trusted_http_ip_header));
	}
	fprintf(f, "Fichiers :\n");
	fprintf(f, "  sourcetable : %s\n", ou_rien(cfg->sourcetable_file));
	fprintf(f, "  source.auth : %s\n", ou_rien(cfg->source_auth_file));
	fprintf(f, "  host.auth : %s\n", ou_rien(cfg->host_auth_file));
	fprintf(f, "  blocklist : %s\n", ou_rien(cfg->blocklist_file));
	fprintf(f, "Journaux : accès %s, général %s, niveau %s\n", ou_rien(cfg->access_log), ou_rien(cfg->log),
		config_nom_niveau(cfg->log_level));
	fprintf(f, "Réglages :\n");
	fprintf(f, "  hysteresis_m : %g\n", cfg->hysteresis_m);
	ecrire_entier(f, "backlog_socket", cfg->backlog_socket, " octets");
	ecrire_entier(f, "backlog_evbuffer", cfg->backlog_evbuffer, " octets");
	ecrire_entier(f, "ntripsrv_default_read_timeout", cfg->ntripsrv_default_read_timeout, " s");
	ecrire_entier(f, "ntripsrv_default_write_timeout", cfg->ntripsrv_default_write_timeout, " s");
	ecrire_entier(f, "ntripcli_default_read_timeout", cfg->ntripcli_default_read_timeout, " s");
	ecrire_entier(f, "ntripcli_default_write_timeout", cfg->ntripcli_default_write_timeout, " s");
	ecrire_entier(f, "source_read_timeout", cfg->source_read_timeout, " s");
	ecrire_entier(f, "idle_max_delay", cfg->idle_max_delay, " s");
	ecrire_entier(f, "http_content_length_max", cfg->http_content_length_max, " octets");
	ecrire_entier(f, "http_header_max_size", cfg->http_header_max_size, " octets");
	fprintf(f, "Administration : compte %s\n", ou_rien(cfg->admin_user));
	if (cfg->virtual_api) {
		fprintf(f, "  points de montage virtuels : état servi sur /adm/api/v1/virtual (compte d'administration)\n");
	}
	if (cfg->admin_header_auth) {
		fprintf(f, "  API JSON : identifiants aussi en en-tête Authorization (Basic, Bearer)\n");
	}
	if (!cfg->admin_url_credentials) {
		fprintf(f, "  API JSON : identifiants dans l'adresse ou le corps refusés\n");
	}
	fprintf(f, "Extensions (absentes de l'actuel) :\n");
	if (cfg->rover_auth_file != nullptr) {
		fprintf(f, "  comptes des rovers : %s (contrôle des rovers actif)\n", cfg->rover_auth_file);
	} else {
		fprintf(f, "  comptes des rovers : (non fixé : rovers servis sans contrôle, comme l'actuel)\n");
	}
	if (cfg->near_respect_rights) {
		(void)fprintf(f, "  NEAR : choix parmi les seules bases permises au rover%s\n",
			      cfg->rover_auth_file != nullptr ? "" : " (sans effet : aucun compte des rovers)");
	}
	if (cfg->blocklist_drop_on_reload) {
		(void)fprintf(f, "  liste de blocage : connexions ouvertes d'une adresse bloquée coupées au rechargement\n");
	}
	if (cfg->nb_hub_addresses > 0) {
		(void)fprintf(f, "  adresses du hub (jamais coupées par la liste de blocage) :");
		for (size_t k = 0; k < cfg->nb_hub_addresses; k++) {
			(void)fprintf(f, " %s", cfg->hub_addresses[k]);
		}
		(void)fprintf(f, "\n");
	}
	if (cfg->nb_raw_mountpoints > 0) {
		(void)fprintf(f, "  flux bruts (relayés tels quels, sans découpage RTCM) :");
		for (size_t k = 0; k < cfg->nb_raw_mountpoints; k++) {
			(void)fprintf(f, " %s", cfg->raw_mountpoints[k]);
		}
		(void)fprintf(f, "\n");
	}
	if (cfg->nb_ppp_rtk_mountpoints > 0) {
		(void)fprintf(f, "  PPP-RTK (jamais servis par NEAR ni par le VBS) :");
		for (size_t k = 0; k < cfg->nb_ppp_rtk_mountpoints; k++) {
			(void)fprintf(f, " %s", cfg->ppp_rtk_mountpoints[k]);
		}
		(void)fprintf(f, "\n");
	}
	if (cfg->ban_failures == 0) {
		fprintf(f, "  bannissement : désactivé\n");
	} else {
		fprintf(f, "  bannissement : après %lld échec(s) en %lld s, %lld s puis doublé jusqu'à %lld s\n",
			(long long)cfg->ban_failures, (long long)cfg->ban_window, (long long)cfg->ban_duration,
			(long long)cfg->ban_max_duration);
	}
	if (cfg->log_retention_days == 0) {
		(void)fprintf(f, "  journaux : ni rotation ni effacement\n");
	} else {
		(void)fprintf(f, "  journaux : un fichier par jour, %lld jour(s) au plus", (long long)cfg->log_retention_days);
		if (cfg->log_max_mb > 0) {
			(void)fprintf(f, ", %lld Mio au plus", (long long)cfg->log_max_mb);
		}
		(void)fprintf(f, "\n");
	}
	(void)fprintf(f, "  noms admis par le joker : A-Z et 0-9, %lld à %lld caractère(s)\n",
		(long long)cfg->mountpoint_name_min, (long long)cfg->mountpoint_name_max);
	if (cfg->max_clients == 0) {
		fprintf(f, "  max_clients : d'après la limite de descripteurs du processus\n");
	} else {
		fprintf(f, "  max_clients : %lld\n", (long long)cfg->max_clients);
	}
	if (cfg->metrics) {
		fprintf(f, "  métriques : servies sur /adm/api/v1/metrics (compte d'administration)\n");
	}
	if (cfg->events_socket != nullptr) {
		fprintf(f, "  événements : prise %s, clés %s, nom %s\n", cfg->events_socket, cfg->events_key_file,
			cfg->events_name);
	}
	if (cfg->events_gelf != nullptr) {
		fprintf(f, "  événements en GELF (UDP) : %s, clés %s, nom %s\n", cfg->events_gelf, cfg->events_key_file,
			cfg->events_name);
	}
	if (cfg->history_csv != nullptr) {
		if (cfg->history_retention_days > 0) {
			fprintf(f, "  historique des connexions (CSV) : %s, un fichier par jour, %lld jour(s) au plus\n",
				cfg->history_csv, (long long)cfg->history_retention_days);
		} else {
			fprintf(f, "  historique des connexions (CSV) : %s, un seul fichier, jamais effacé\n", cfg->history_csv);
		}
		if (cfg->history_max_mb > 0) {
			fprintf(f, "  historique : plafond %lld Mio (fichiers datés les plus vieux effacés au-delà)\n",
				(long long)cfg->history_max_mb);
		}
	}
	if (cfg->clickhouse_url != nullptr) {
		if (cfg->events_socket == nullptr && cfg->events_gelf == nullptr) {
			(void)fprintf(f, "  événements : clés %s, nom %s (sans prise)\n", cfg->events_key_file, cfg->events_name);
		}
		(void)fprintf(f, "  ClickHouse : %s, table %s.%s, utilisateur %s, mot de passe %s\n", cfg->clickhouse_url,
			cfg->clickhouse_database != nullptr ? cfg->clickhouse_database : "caster",
			cfg->clickhouse_table != nullptr ? cfg->clickhouse_table : "evenements",
			cfg->clickhouse_user != nullptr ? cfg->clickhouse_user : "(aucun)",
			cfg->clickhouse_password_file != nullptr ? "lu dans un fichier" : "(aucun)");
		(void)fprintf(f, "  ClickHouse : file %lld, lots de %lld au plus, toutes les %lld ms au plus, délai %lld s, "
			   "%lld essais par lot au plus\n",
			(long long)cfg->clickhouse_queue_max, (long long)cfg->clickhouse_batch_max,
			(long long)cfg->clickhouse_flush_ms, (long long)cfg->clickhouse_timeout,
			(long long)cfg->clickhouse_max_attempts);
		if (cfg->clickhouse_ttl_days > 0) {
			(void)fprintf(f, "  ClickHouse : durée de vie %lld jours\n", (long long)cfg->clickhouse_ttl_days);
		} else {
			(void)fprintf(f, "  ClickHouse : aucune durée de vie, rien n'est effacé par l'âge\n");
		}
		if (cfg->clickhouse_max_mb > 0) {
			(void)fprintf(f, "  ClickHouse : plafond de %lld Mio, plus vieux jours jetés au-delà\n",
				      (long long)cfg->clickhouse_max_mb);
		} else {
			(void)fprintf(f, "  ClickHouse : pas de plafond de taille\n");
		}
	}
	if (cfg->protobuf_api) {
		(void)fprintf(f, "  API Protobuf : servie sur /adm/api/pb/v1 (compte d'administration, 127.0.0.1 et ::1), état %s\n",
			cfg->protobuf_api_state_file);
	}
}
