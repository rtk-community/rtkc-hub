// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Format des événements, empreintes et fichier des clés (docs/contrats/evenements.md).

#define _POSIX_C_SOURCE 200809L

#include "evt/evt.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <stdckdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char *const NOMS_TYPES[EVT_NB_TYPES] = {
	[EVT_SOURCE_UP] = "source.up",
	[EVT_SOURCE_DOWN] = "source.down",
	[EVT_ROVER_CONNECT] = "rover.connect",
	[EVT_ROVER_DISCONNECT] = "rover.disconnect",
	[EVT_ACCES_REFUS] = "acces.refus",
	[EVT_ACCES_BAN] = "acces.ban",
	[EVT_ACCES_UNBAN] = "acces.unban",
	[EVT_CONFIG_REVISION] = "config.revision",
	[EVT_ALERTE] = "alerte",
	[EVT_ROVERS_TOTAUX] = "rovers.totaux",
	[EVT_ROVER_BASCULE] = "rover.bascule",
	[EVT_RELAIS_REFUS] = "relais.refus",
	[EVT_ADMIN_ACTION] = "admin.action",
	[EVT_WASM_REGLE] = "wasm.regle",
	[EVT_WASM_FILTRE] = "wasm.filtre",
};

// Raisons admises par type (contrat § 4), listes terminées par nullptr.
static const char *const R_SOURCE_UP[] = {"source_acceptee", "relais_connecte", nullptr};
static const char *const R_SOURCE_DOWN[] = {"fin_lue", "erreur_connexion", "delai_lecture", "chunked_illisible",
					    "memoire", "arret", "quarantaine", "relais_retire", "coupure_admin",
					    "adresse_bloquee", "autre", nullptr};
static const char *const R_ROVER_CONNECT[] = {"rover_abonne", nullptr};
static const char *const R_ROVER_DISCONNECT[] = {"fin_lue", "erreur_connexion", "inactif", "retard",
						 "source_partie", "plus_autorise", "gga_trop_longue", "memoire",
						 "arret", "arret_urgence", "coupure_admin", "adresse_bloquee", "autre",
						 nullptr};
static const char *const R_ACCES_REFUS[] = {"sans_identifiants", "authorization_illisible", "mot_de_passe_faux",
					    "compte_desactive", "sans_droit", "plafond_sessions", "montage_pris",
					    "quota_adresse", "quarantaine", "regle_wasm", nullptr};
static const char *const R_ACCES_BAN[] = {"echecs_repetes", nullptr};
static const char *const R_ACCES_UNBAN[] = {"fin_duree", "reglage", nullptr};
static const char *const R_CONFIG_REVISION[] = {"prise_connectee", "rechargement", "rechargement_partiel",
						"rechargement_refuse", nullptr};
static const char *const R_ALERTE[] = {"max_clients", "table_bans_pleine", "descripteurs", "memoire",
				       "cle_changee", "tls_poignee", "wasm_erreurs",
				       "wasm_mis_de_cote", nullptr};
static const char *const R_ROVERS_TOTAUX[] = {"totaux_periode", nullptr};
static const char *const R_ROVER_BASCULE[] = {"base_plus_proche", "base_ecartee", "vbs", "vbs_repli", "vbs_sortie",
					      nullptr};
static const char *const R_RELAIS_REFUS[] = {"statut_refuse", "montage_inconnu", "reponse_illisible", nullptr};
static const char *const R_ADMIN_ACTION[] = {"quarantaine_posee", "quarantaine_levee", "arret_urgence_pose",
					     "arret_urgence_leve", "revision_appliquee", nullptr};
// Erreurs d'un module WebAssembly (liste de src/wasm/moteur.h, wasm_nom_erreur).
static const char *const R_WASM[] = {"piege", "plafond_instructions", "sortie_refusee", "entree_trop_longue",
				     "module_absent", "memoire", "mis_de_cote", nullptr};

static const char *const *const RAISONS[EVT_NB_TYPES] = {
	[EVT_SOURCE_UP] = R_SOURCE_UP,
	[EVT_SOURCE_DOWN] = R_SOURCE_DOWN,
	[EVT_ROVER_CONNECT] = R_ROVER_CONNECT,
	[EVT_ROVER_DISCONNECT] = R_ROVER_DISCONNECT,
	[EVT_ACCES_REFUS] = R_ACCES_REFUS,
	[EVT_ACCES_BAN] = R_ACCES_BAN,
	[EVT_ACCES_UNBAN] = R_ACCES_UNBAN,
	[EVT_CONFIG_REVISION] = R_CONFIG_REVISION,
	[EVT_ALERTE] = R_ALERTE,
	[EVT_ROVERS_TOTAUX] = R_ROVERS_TOTAUX,
	[EVT_ROVER_BASCULE] = R_ROVER_BASCULE,
	[EVT_RELAIS_REFUS] = R_RELAIS_REFUS,
	[EVT_ADMIN_ACTION] = R_ADMIN_ACTION,
	[EVT_WASM_REGLE] = R_WASM,
	[EVT_WASM_FILTRE] = R_WASM,
};

[[nodiscard]] const char *evt_nom_type(enum evt_type t)
{
	return (unsigned int)t < EVT_NB_TYPES ? NOMS_TYPES[t] : nullptr;
}

[[nodiscard]] const char *evt_nom_module(enum evt_module m)
{
	switch (m) {
	case EVT_MOD_NTRIP:
		return "ntrip";
	case EVT_MOD_ACCES:
		return "acces";
	case EVT_MOD_CONFIG:
		return "config";
	case EVT_MOD_EVT:
		return "evt";
	case EVT_MOD_API:
		return "api";
	case EVT_MOD_WASM:
		return "wasm";
	}
	return nullptr;
}

[[nodiscard]] bool evt_raison_admise(enum evt_type t, const char *raison)
{
	if ((unsigned int)t >= EVT_NB_TYPES || raison == nullptr) {
		return false;
	}
	for (const char *const *r = RAISONS[t]; *r != nullptr; r++) {
		if (strcmp(*r, raison) == 0) {
			return true;
		}
	}
	return false;
}

void evt_preparer(struct evt *e, enum evt_type type, enum evt_module module, const char *raison)
{
	*e = (struct evt){
		.type = type,
		.module = module,
		.raison = raison,
		.connexion = EVT_ABSENT,
		.chunked = -1,
		.duree_ms = EVT_ABSENT,
		.octets_recus = EVT_ABSENT,
		.octets_envoyes = EVT_ABSENT,
		.rovers_coupes = EVT_ABSENT,
		.duree_s = EVT_ABSENT,
		.echecs = EVT_ABSENT,
		.revision = EVT_ABSENT,
		.jetes = EVT_ABSENT,
		.montages_ajoutes = EVT_ABSENT,
		.montages_retires = EVT_ABSENT,
		.resolution = EVT_ABSENT,
		.nombre = EVT_ABSENT,
		.statut = EVT_ABSENT,
		.revision_hub = EVT_ABSENT,
	};
}

// ---------------------------------------------------------------------------------------------
// Écriture JSON bornée.

struct sortie {
	char *p;
	size_t taille;
	size_t n;
	bool trop;
};

static void ajouter(struct sortie *s, const char *octets, size_t n)
{
	size_t fin;
	if (s->trop || ckd_add(&fin, s->n, n) || fin > s->taille) {
		s->trop = true;
		return;
	}
	memcpy(s->p + s->n, octets, n);
	s->n = fin;
}

static void ajouter_texte(struct sortie *s, const char *t)
{
	ajouter(s, t, strlen(t));
}

// Chaîne JSON : octets hors de 0x20-0x7E, « " » et « \ » écrits \u00XX (contrat § 3).
static void ajouter_chaine(struct sortie *s, const char *t, size_t n)
{
	static const char HEX[] = "0123456789abcdef";
	ajouter(s, "\"", 1);
	for (size_t k = 0; k < n; k++) {
		unsigned char o = (unsigned char)t[k];
		if (o < 0x20 || o > 0x7e || o == '"' || o == '\\') {
			char u[6] = {'\\', 'u', '0', '0', HEX[o >> 4], HEX[o & 15]};
			ajouter(s, u, sizeof u);
		} else {
			ajouter(s, (const char *)&o, 1);
		}
	}
	ajouter(s, "\"", 1);
}

static void champ_texte(struct sortie *s, const char *nom, const char *valeur, size_t max)
{
	if (valeur == nullptr) {
		return;
	}
	size_t n = strlen(valeur);
	ajouter(s, ",\"", 2);
	ajouter_texte(s, nom);
	ajouter(s, "\":", 2);
	ajouter_chaine(s, valeur, n < max ? n : max);
}

static void champ_entier(struct sortie *s, const char *nom, int64_t v)
{
	if (v < 0) {
		return;
	}
	char t[64]; // nom le plus long (« montages_ajoutes ») et 2^53 - 1 : 36 octets
	int l = snprintf(t, sizeof t, ",\"%s\":%lld", nom, (long long)v);
	if (l < 0 || (size_t)l >= sizeof t) {
		s->trop = true;
		return;
	}
	ajouter(s, t, (size_t)l);
}

[[nodiscard]] static bool hex64(const char *t)
{
	if (t == nullptr || strlen(t) != EVT_HEX) {
		return false;
	}
	for (size_t k = 0; k < EVT_HEX; k++) {
		if (!((t[k] >= '0' && t[k] <= '9') || (t[k] >= 'a' && t[k] <= 'f'))) {
			return false;
		}
	}
	return true;
}

static void en_hex(const unsigned char *o, size_t n, char *hex)
{
	static const char HEX[] = "0123456789abcdef";
	for (size_t k = 0; k < n; k++) {
		hex[2 * k] = HEX[o[k] >> 4];
		hex[2 * k + 1] = HEX[o[k] & 15];
	}
	hex[2 * n] = '\0';
}

// Nombres : entiers de 0 à 2^53 - 1 (contrat § 3).
enum : int64_t { ENTIER_MAX = (INT64_C(1) << 53) - 1 };

[[nodiscard]] static bool entier_admis(int64_t v)
{
	return v == EVT_ABSENT || (v >= 0 && v <= ENTIER_MAX);
}

[[nodiscard]] static bool entiers_admis(const struct evt *e)
{
	const int64_t v[] = {e->connexion, e->duree_ms, e->octets_recus, e->octets_envoyes, e->rovers_coupes,
			     e->duree_s,   e->echecs,   e->revision,     e->jetes,          e->montages_ajoutes,
			     e->montages_retires, e->resolution, e->nombre, e->revision_hub};
	for (size_t k = 0; k < sizeof v / sizeof v[0]; k++) {
		if (!entier_admis(v[k])) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool evt_ecrire(struct evt_contexte *x, const struct evt *e, const char *heure, char *sortie,
			      size_t taille, size_t *n)
{
	uint64_t seq = ++x->seq;
	*n = 0;
	const char *type = evt_nom_type(e->type);
	const char *module = evt_nom_module(e->module);
	if (type == nullptr || module == nullptr || !evt_raison_admise(e->type, e->raison) ||
	    !evt_nom_valide(x->caster) || strlen(x->instance) != 16 || heure == nullptr ||
	    strlen(heure) != EVT_HEURE_TAILLE - 1 || (e->adresse != nullptr && !hex64(e->adresse)) ||
	    (e->compte != nullptr && !hex64(e->compte)) || e->nb_fichiers_gardes > EVT_GARDES_MAX ||
	    !entiers_admis(e) || (e->fin != nullptr && strlen(e->fin) != EVT_HEURE_TAILLE - 1) ||
	    (e->periode != nullptr && strlen(e->periode) != EVT_HEURE_TAILLE - 1)) {
		return false;
	}
	struct sortie s = {.p = sortie, .taille = taille};
	char t[256];
	int l = snprintf(t, sizeof t, "{\"v\":1,\"type\":\"%s\",\"caster\":\"%s\",\"instance\":\"%s\",\"seq\":%llu",
			 type, x->caster, x->instance, (unsigned long long)seq);
	if (l < 0 || (size_t)l >= sizeof t) {
		return false;
	}
	ajouter(&s, t, (size_t)l);
	champ_texte(&s, "heure", heure, EVT_HEURE_TAILLE);
	champ_texte(&s, "source_module", module, 16);
	champ_texte(&s, "reason_code", e->raison, 64);
	// Champs propres, toujours dans l'ordre du tableau du contrat (§ 3).
	champ_entier(&s, "connexion", e->connexion);
	champ_texte(&s, "role", e->role, 16);
	champ_texte(&s, "montage", e->montage, EVT_MONTAGE_MAX);
	champ_texte(&s, "protocole", e->protocole, 16);
	if (e->chunked >= 0) {
		ajouter_texte(&s, e->chunked ? ",\"chunked\":true" : ",\"chunked\":false");
	}
	champ_texte(&s, "adresse", e->adresse, EVT_HEX);
	champ_texte(&s, "compte", e->compte, EVT_HEX);
	champ_entier(&s, "duree_ms", e->duree_ms);
	champ_entier(&s, "octets_recus", e->octets_recus);
	champ_entier(&s, "octets_envoyes", e->octets_envoyes);
	champ_entier(&s, "rovers_coupes", e->rovers_coupes);
	champ_entier(&s, "duree_s", e->duree_s);
	champ_entier(&s, "echecs", e->echecs);
	champ_texte(&s, "fin", e->fin, EVT_HEURE_TAILLE);
	champ_entier(&s, "revision", e->revision);
	champ_entier(&s, "jetes", e->jetes);
	if (e->nb_fichiers_gardes > 0) {
		ajouter_texte(&s, ",\"fichiers_gardes\":[");
		for (size_t k = 0; k < e->nb_fichiers_gardes; k++) {
			if (k > 0) {
				ajouter(&s, ",", 1);
			}
			const char *f = e->fichiers_gardes[k] != nullptr ? e->fichiers_gardes[k] : "";
			ajouter_chaine(&s, f, strlen(f));
		}
		ajouter(&s, "]", 1);
	}
	champ_entier(&s, "montages_ajoutes", e->montages_ajoutes);
	champ_entier(&s, "montages_retires", e->montages_retires);
	champ_texte(&s, "periode", e->periode, EVT_HEURE_TAILLE);
	champ_entier(&s, "resolution", e->resolution);
	champ_texte(&s, "lat", e->lat, 16);
	champ_texte(&s, "lon", e->lon, 16);
	champ_entier(&s, "nombre", e->nombre);
	champ_entier(&s, "statut", e->statut);
	champ_texte(&s, "crochet", e->crochet, 16);
	champ_texte(&s, "cause", e->cause, 32);
	champ_entier(&s, "revision_hub", e->revision_hub);
	champ_texte(&s, "cle", x->cles.date, 8);
	if (s.trop) {
		return false;
	}
	// Preuve : HMAC-SHA-256(clé de preuve, tout ce qui précède) (contrat § 5.3).
	unsigned char mac[EVP_MAX_MD_SIZE];
	unsigned int lmac = 0;
	if (HMAC(EVP_sha256(), x->cles.preuve, EVT_CLE_OCTETS, (const unsigned char *)sortie, s.n, mac, &lmac) ==
		    nullptr ||
	    lmac != 32) {
		return false;
	}
	char hex[EVT_HEX + 1];
	en_hex(mac, 32, hex);
	ajouter_texte(&s, ",\"preuve\":\"");
	ajouter(&s, hex, EVT_HEX);
	ajouter(&s, "\"}", 2);
	if (s.trop) {
		return false;
	}
	*n = s.n;
	return true;
}

// ---------------------------------------------------------------------------------------------
// Empreintes.

[[nodiscard]] bool evt_hmac_preparer(struct evt_hmac *h, const struct evt_cles *c)
{
	*h = (struct evt_hmac){};
	char digest[] = "SHA256";
	OSSL_PARAM p[] = {OSSL_PARAM_construct_utf8_string("digest", digest, 0), OSSL_PARAM_construct_end()};
	h->mac = EVP_MAC_fetch(nullptr, "HMAC", nullptr);
	h->ctx = h->mac != nullptr ? EVP_MAC_CTX_new(h->mac) : nullptr;
	if (h->ctx == nullptr || EVP_MAC_init(h->ctx, c->pseudonymes, EVT_CLE_OCTETS, p) != 1) {
		evt_hmac_liberer(h);
		return false;
	}
	return true;
}

void evt_hmac_liberer(struct evt_hmac *h)
{
	EVP_MAC_CTX_free(h->ctx); // libcrypto efface la clé qu'il garde
	EVP_MAC_free(h->mac);
	*h = (struct evt_hmac){};
}

void evt_empreinte_preparee(const struct evt_hmac *h, const char *etiquette, const void *valeur, size_t n,
			    char hex[EVT_HEX + 1])
{
	unsigned char mac[EVP_MAX_MD_SIZE];
	size_t lu = 0;
	EVP_MAC_CTX *ctx = h->ctx != nullptr ? EVP_MAC_CTX_dup(h->ctx) : nullptr;
	bool ok = ctx != nullptr && EVP_MAC_update(ctx, (const unsigned char *)etiquette, strlen(etiquette)) == 1 &&
		  EVP_MAC_update(ctx, (const unsigned char *)"", 1) == 1 && EVP_MAC_update(ctx, valeur, n) == 1 &&
		  EVP_MAC_final(ctx, mac, &lu, sizeof mac) == 1 && lu == 32;
	EVP_MAC_CTX_free(ctx);
	if (!ok) {
		// Ne devrait pas arriver (mémoire) : une empreinte nulle, jamais la valeur.
		memset(hex, '0', EVT_HEX);
		hex[EVT_HEX] = '\0';
		return;
	}
	en_hex(mac, 32, hex);
	OPENSSL_cleanse(mac, sizeof mac);
}

void evt_empreinte(const struct evt_cles *c, const char *etiquette, const void *valeur, size_t n,
		   char hex[EVT_HEX + 1])
{
	struct evt_hmac h;
	if (!evt_hmac_preparer(&h, c)) {
		memset(hex, '0', EVT_HEX);
		hex[EVT_HEX] = '\0';
		return;
	}
	evt_empreinte_preparee(&h, etiquette, valeur, n, hex);
	evt_hmac_liberer(&h);
}

void evt_adresse_texte(const struct adresse *a, char *sortie, size_t n)
{
	static const unsigned char V4_EN_V6[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	if (n == 0) {
		return;
	}
	char t[ADRESSE_TEXTE_MAX];
	const char *r = nullptr;
	if (a->famille == AF_INET) {
		r = inet_ntop(AF_INET, a->octets, t, sizeof t);
	} else if (a->famille == AF_INET6 && memcmp(a->octets, V4_EN_V6, sizeof V4_EN_V6) == 0) {
		r = inet_ntop(AF_INET, a->octets + 12, t, sizeof t);
	} else if (a->famille == AF_INET6) {
		r = inet_ntop(AF_INET6, a->octets, t, sizeof t);
	}
	snprintf(sortie, n, "%s", r != nullptr ? t : "?");
}

[[nodiscard]] bool evt_nom_valide(const char *nom)
{
	size_t n = nom != nullptr ? strlen(nom) : 0;
	if (n == 0 || n > EVT_NOM_MAX) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		char o = nom[k];
		if (!((o >= 'a' && o <= 'z') || (o >= '0' && o <= '9') || o == '_' || o == '-')) {
			return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Dates (calendrier grégorien, jours depuis 1970-01-01 ; sans timegm, hors POSIX.1-2008).

// Écrit `n` chiffres décimaux de `v` (déjà dans les bornes) à partir de `p`.
static void chiffres(char *p, unsigned int v, size_t n)
{
	for (size_t k = n; k > 0; k--) {
		p[k - 1] = (char)('0' + v % 10);
		v /= 10;
	}
}

[[nodiscard]] static int64_t jours_depuis_civil(int64_t a, unsigned int m, unsigned int j)
{
	a -= m <= 2;
	int64_t ere = (a >= 0 ? a : a - 399) / 400;
	int64_t ae = a - ere * 400;
	int64_t ja = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + j - 1;
	int64_t je = ae * 365 + ae / 4 - ae / 100 + ja;
	return ere * 146097 + je - 719468;
}

[[nodiscard]] static bool bissextile(int64_t a)
{
	return (a % 4 == 0 && a % 100 != 0) || a % 400 == 0;
}

[[nodiscard]] bool evt_jours(const char *date, int64_t *jours)
{
	if (date == nullptr || strlen(date) != 8) {
		return false;
	}
	unsigned int v[8];
	for (size_t k = 0; k < 8; k++) {
		if (date[k] < '0' || date[k] > '9') {
			return false;
		}
		v[k] = (unsigned int)(date[k] - '0');
	}
	int64_t a = v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3];
	unsigned int m = v[4] * 10 + v[5];
	unsigned int j = v[6] * 10 + v[7];
	static const unsigned int LONGUEURS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (a < 1970 || m < 1 || m > 12 || j < 1) {
		return false;
	}
	unsigned int max = LONGUEURS[m - 1] + (m == 2 && bissextile(a) ? 1 : 0);
	if (j > max) {
		return false;
	}
	*jours = jours_depuis_civil(a, m, j);
	return true;
}

void evt_date(int64_t jours, char date[9])
{
	if (jours < 0) {
		jours = 0;
	}
	if (jours > 2932896) {
		jours = 2932896;
	}
	int64_t z = jours + 719468;
	int64_t ere = z / 146097;
	int64_t je = z - ere * 146097;
	int64_t ae = (je - je / 1460 + je / 36524 - je / 146096) / 365;
	int64_t a = ae + ere * 400;
	int64_t ja = je - (365 * ae + ae / 4 - ae / 100);
	int64_t mp = (5 * ja + 2) / 153;
	int64_t j = ja - (153 * mp + 2) / 5 + 1;
	int64_t m = mp < 10 ? mp + 3 : mp - 9;
	a += m <= 2;
	chiffres(date, (unsigned int)a, 4);
	chiffres(date + 4, (unsigned int)m, 2);
	chiffres(date + 6, (unsigned int)j, 2);
	date[8] = '\0';
}

[[nodiscard]] bool evt_cle_a_changer(const char *date, int64_t aujourdhui)
{
	int64_t j;
	if (!evt_jours(date, &j) || aujourdhui < j) {
		return false;
	}
	return aujourdhui - j >= EVT_AGE_CLE_JOURS;
}

void evt_heure(int64_t decalage_ms, char heure[EVT_HEURE_TAILLE])
{
	struct timespec t;
	if (clock_gettime(CLOCK_REALTIME, &t) != 0) {
		t = (struct timespec){.tv_sec = time(nullptr)};
	}
	int64_t ms = (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
	int64_t decale;
	if (decalage_ms > 0 && !ckd_add(&decale, ms, decalage_ms)) {
		ms = decale;
	}
	time_t s = (time_t)(ms / 1000);
	struct tm tm;
	if (gmtime_r(&s, &tm) == nullptr) {
		snprintf(heure, EVT_HEURE_TAILLE, "1970-01-01T00:00:00.000Z");
		return;
	}
	// « AAAA-MM-JJTHH:MM:SS.mmmZ », champs déjà bornés par gmtime_r.
	memcpy(heure, "0000-00-00T00:00:00.000Z", EVT_HEURE_TAILLE);
	chiffres(heure, (unsigned int)((tm.tm_year + 1900) % 10000), 4);
	chiffres(heure + 5, (unsigned int)(tm.tm_mon + 1) % 100, 2);
	chiffres(heure + 8, (unsigned int)tm.tm_mday % 100, 2);
	chiffres(heure + 11, (unsigned int)tm.tm_hour % 100, 2);
	chiffres(heure + 14, (unsigned int)tm.tm_min % 100, 2);
	chiffres(heure + 17, (unsigned int)tm.tm_sec % 100, 2);
	chiffres(heure + 20, (unsigned int)(ms % 1000), 3);
}

[[nodiscard]] int64_t evt_jour(void)
{
	time_t t = time(nullptr);
	return t > 0 ? (int64_t)t / 86400 : 0;
}

// ---------------------------------------------------------------------------------------------
// Fichier des clés.

void evt_cles_effacer(struct evt_cles *c)
{
	OPENSSL_cleanse(c, sizeof *c);
}

[[nodiscard]] static bool lire_hex(const char *t, unsigned char *octets, size_t n)
{
	for (size_t k = 0; k < n; k++) {
		unsigned int v = 0;
		for (size_t i = 0; i < 2; i++) {
			char o = t[2 * k + i];
			unsigned int d;
			if (o >= '0' && o <= '9') {
				d = (unsigned int)(o - '0');
			} else if (o >= 'a' && o <= 'f') {
				d = (unsigned int)(o - 'a' + 10);
			} else {
				return false;
			}
			v = v * 16 + d;
		}
		octets[k] = (unsigned char)v;
	}
	return true;
}

static const char ENTETE_CLES[] = "caster-evt-1 ";

[[nodiscard]] bool evt_cles_lire_texte(const char *texte, size_t n, struct evt_cles *c, struct erreur *err)
{
	evt_cles_effacer(c);
	erreur_effacer(err);
	// « caster-evt-1 » et une espace (13) + date (8) + espace + 64 + espace + 64 + « \n » = 152 octets.
	const size_t attendu = sizeof ENTETE_CLES - 1 + 8 + 1 + EVT_HEX + 1 + EVT_HEX + 1;
	if (n != attendu) {
		erreur_fixer(err, 0, "taille inattendue (une ligne terminée par une fin de ligne attendue)");
		return false;
	}
	if (memcmp(texte, ENTETE_CLES, sizeof ENTETE_CLES - 1) != 0) {
		erreur_fixer(err, 1, "en-tête « caster-evt-1 » attendu");
		return false;
	}
	const char *p = texte + sizeof ENTETE_CLES - 1;
	char date[9];
	memcpy(date, p, 8);
	date[8] = '\0';
	int64_t j;
	if (!evt_jours(date, &j) || p[8] != ' ' || p[9 + EVT_HEX] != ' ' || p[10 + 2 * EVT_HEX] != '\n') {
		erreur_fixer(err, 1, "date ou séparateurs illisibles");
		return false;
	}
	if (!lire_hex(p + 9, c->pseudonymes, EVT_CLE_OCTETS) || !lire_hex(p + 10 + EVT_HEX, c->preuve, EVT_CLE_OCTETS)) {
		evt_cles_effacer(c);
		erreur_fixer(err, 1, "clé illisible (64 chiffres hexadécimaux minuscules attendus)");
		return false;
	}
	memcpy(c->date, date, sizeof date);
	return true;
}

[[nodiscard]] bool evt_cles_lire(const char *chemin, struct evt_cles *c, bool *absent, struct erreur *err)
{
	evt_cles_effacer(c);
	erreur_effacer(err);
	if (absent != nullptr) {
		*absent = false;
	}
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ENOENT && absent != nullptr) {
			*absent = true;
		}
		erreur_fixer(err, 0, "ouverture impossible : %s", strerror(errno));
		return false;
	}
	struct stat st;
	char tampon[EVT_FICHIER_CLES_MAX + 1];
	bool ok = false;
	ssize_t lu = 0;
	if (fstat(fd, &st) != 0) {
		erreur_fixer(err, 0, "fstat impossible : %s", strerror(errno));
	} else if (!S_ISREG(st.st_mode)) {
		erreur_fixer(err, 0, "pas un fichier ordinaire");
	} else if (st.st_uid != geteuid()) {
		erreur_fixer(err, 0, "n'appartient pas à l'utilisateur du caster");
	} else if ((st.st_mode & 077) != 0) {
		erreur_fixer(err, 0, "droits trop larges (0600 attendu)");
	} else if (st.st_size < 0 || st.st_size > EVT_FICHIER_CLES_MAX) {
		erreur_fixer(err, 0, "fichier trop gros");
	} else {
		size_t total = 0;
		for (;;) {
			lu = read(fd, tampon + total, sizeof tampon - total);
			if (lu < 0 && errno == EINTR) {
				continue;
			}
			if (lu <= 0) {
				break;
			}
			total += (size_t)lu;
			if (total == sizeof tampon) {
				break;
			}
		}
		if (lu < 0) {
			erreur_fixer(err, 0, "lecture impossible : %s", strerror(errno));
		} else if (total > EVT_FICHIER_CLES_MAX) {
			erreur_fixer(err, 0, "fichier trop gros");
		} else {
			ok = evt_cles_lire_texte(tampon, total, c, err);
		}
	}
	OPENSSL_cleanse(tampon, sizeof tampon);
	close(fd);
	return ok;
}

[[nodiscard]] static bool ecrire_tout(int fd, const char *octets, size_t n)
{
	while (n > 0) {
		ssize_t e = write(fd, octets, n);
		if (e < 0 && errno == EINTR) {
			continue;
		}
		if (e <= 0) {
			return false;
		}
		octets += e;
		n -= (size_t)e;
	}
	return true;
}

// Dossier d'un chemin (« . » sans « / »).
static void dossier_de(const char *chemin, char *dossier, size_t n)
{
	const char *b = strrchr(chemin, '/');
	if (b == nullptr) {
		snprintf(dossier, n, ".");
	} else if (b == chemin) {
		snprintf(dossier, n, "/");
	} else {
		snprintf(dossier, n, "%.*s", (int)(b - chemin), chemin);
	}
}

[[nodiscard]] bool evt_cles_creer(const char *chemin, const char *date, struct evt_cles *c, struct erreur *err)
{
	evt_cles_effacer(c);
	erreur_effacer(err);
	int64_t j;
	if (!evt_jours(date, &j)) {
		erreur_fixer(err, 0, "date illisible");
		return false;
	}
	char tmp[4096];
	int l = snprintf(tmp, sizeof tmp, "%s.tmp", chemin);
	if (l < 0 || (size_t)l >= sizeof tmp) {
		erreur_fixer(err, 0, "chemin trop long");
		return false;
	}
	if (RAND_bytes(c->pseudonymes, EVT_CLE_OCTETS) != 1 || RAND_bytes(c->preuve, EVT_CLE_OCTETS) != 1) {
		evt_cles_effacer(c);
		erreur_fixer(err, 0, "tirage aléatoire impossible");
		return false;
	}
	memcpy(c->date, date, 9);
	char texte[EVT_FICHIER_CLES_MAX + 1];
	char hp[EVT_HEX + 1];
	char hq[EVT_HEX + 1];
	en_hex(c->pseudonymes, EVT_CLE_OCTETS, hp);
	en_hex(c->preuve, EVT_CLE_OCTETS, hq);
	l = snprintf(texte, sizeof texte, "%s%s %s %s\n", ENTETE_CLES, date, hp, hq);
	OPENSSL_cleanse(hp, sizeof hp);
	OPENSSL_cleanse(hq, sizeof hq);
	bool ok = false;
	(void)unlink(tmp); // reste d'une écriture interrompue
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		erreur_fixer(err, 0, "création impossible : %s", strerror(errno));
	} else {
		bool ecrit = l > 0 && ecrire_tout(fd, texte, (size_t)l) && fsync(fd) == 0;
		int e = errno;
		if (close(fd) != 0) {
			ecrit = false;
		}
		if (!ecrit) {
			erreur_fixer(err, 0, "écriture impossible : %s", strerror(e));
			(void)unlink(tmp);
		} else if (rename(tmp, chemin) != 0) {
			erreur_fixer(err, 0, "renommage impossible : %s", strerror(errno));
			(void)unlink(tmp);
		} else {
			ok = true;
			char d[4096];
			dossier_de(chemin, d, sizeof d);
			int fdd = open(d, O_RDONLY | O_CLOEXEC);
			if (fdd < 0 || fsync(fdd) != 0) {
				// Fichier en place, clés justes : seul le renommage pourrait ne pas survivre à une
				// coupure de courant. Dit à l'appelant, qui l'écrit au journal.
				erreur_fixer(err, 0, "dossier non synchronisé : %s", strerror(errno));
			}
			if (fdd >= 0) {
				close(fdd);
			}
		}
	}
	OPENSSL_cleanse(texte, sizeof texte);
	if (!ok) {
		evt_cles_effacer(c);
	}
	return ok;
}
