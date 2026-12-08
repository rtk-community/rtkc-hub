// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Écriture des événements dans ClickHouse, partie sans réseau (docs/extensions/clickhouse.md).

#define _POSIX_C_SOURCE 200809L

#include "stats/lot.h"

#include <arpa/inet.h>
#include <openssl/crypto.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char HEX[] = "0123456789abcdef";

// ---------------------------------------------------------------------------------------------
// Adresse, noms.

[[nodiscard]] static bool lettre_chiffre(char o)
{
	return (o >= 'a' && o <= 'z') || (o >= 'A' && o <= 'Z') || (o >= '0' && o <= '9');
}

[[nodiscard]] bool ch_url_lire(const char *texte, struct ch_url *u, struct erreur *err)
{
	static const char SCHEMA[] = "http://";
	*u = (struct ch_url){.port = CH_PORT_DEFAUT};
	erreur_effacer(err);
	if (texte == nullptr) {
		erreur_fixer(err, 0, "adresse absente");
		return false;
	}
	if (strncmp(texte, "https://", 8) == 0) {
		erreur_fixer(err, 0, "« https » n'est pas encore pris en charge : « http://hôte:port » attendu");
		return false;
	}
	if (strncmp(texte, SCHEMA, sizeof SCHEMA - 1) != 0) {
		erreur_fixer(err, 0, "« http://hôte:port » attendu");
		return false;
	}
	if (strpbrk(texte, "@?#") != nullptr) {
		erreur_fixer(err, 0, "ni identifiants (« @ »), ni paramètres (« ? »), ni fragment (« # ») dans l'adresse");
		return false;
	}
	const char *p = texte + sizeof SCHEMA - 1;
	const char *fin_hote;
	const char *suite;
	if (*p == '[') {
		fin_hote = strchr(p, ']');
		if (fin_hote == nullptr) {
			erreur_fixer(err, 0, "adresse IPv6 sans « ] »");
			return false;
		}
		size_t n = (size_t)(fin_hote - p - 1);
		unsigned char octets[16];
		if (n == 0 || n > CH_HOTE_MAX) {
			erreur_fixer(err, 0, "adresse IPv6 illisible");
			return false;
		}
		memcpy(u->hote, p + 1, n);
		u->hote[n] = '\0';
		if (inet_pton(AF_INET6, u->hote, octets) != 1) {
			*u = (struct ch_url){.port = CH_PORT_DEFAUT};
			erreur_fixer(err, 0, "adresse IPv6 illisible");
			return false;
		}
		u->ipv6 = true;
		suite = fin_hote + 1;
	} else {
		size_t n = strcspn(p, ":/");
		if (n == 0 || n > CH_HOTE_MAX) {
			erreur_fixer(err, 0, "nom d'hôte vide ou trop long");
			return false;
		}
		for (size_t k = 0; k < n; k++) {
			if (!lettre_chiffre(p[k]) && p[k] != '.' && p[k] != '-') {
				erreur_fixer(err, 0, "nom d'hôte : lettres, chiffres, « . » et « - » attendus");
				return false;
			}
		}
		memcpy(u->hote, p, n);
		u->hote[n] = '\0';
		suite = p + n;
	}
	if (*suite == ':') {
		suite++;
		unsigned long port = 0;
		size_t n = 0;
		while (suite[n] >= '0' && suite[n] <= '9' && n < 6) {
			port = port * 10 + (unsigned long)(suite[n] - '0');
			n++;
		}
		if (n == 0 || n > 5 || port < 1 || port > 65535) {
			*u = (struct ch_url){.port = CH_PORT_DEFAUT};
			erreur_fixer(err, 0, "port : 1 à 65 535 attendu");
			return false;
		}
		u->port = (uint16_t)port;
		suite += n;
	}
	if (*suite == '\0') {
		u->chemin[0] = '/';
		u->chemin[1] = '\0';
		return true;
	}
	size_t n = strlen(suite);
	if (*suite != '/' || n > CH_CHEMIN_MAX) {
		*u = (struct ch_url){.port = CH_PORT_DEFAUT};
		erreur_fixer(err, 0, "chemin : « / » attendu après l'hôte et le port, %d octets au plus", CH_CHEMIN_MAX);
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		char o = suite[k];
		if (!lettre_chiffre(o) && o != '/' && o != '-' && o != '.' && o != '_' && o != '~') {
			*u = (struct ch_url){.port = CH_PORT_DEFAUT};
			erreur_fixer(err, 0, "chemin : lettres, chiffres et « / - . _ ~ » attendus");
			return false;
		}
	}
	memcpy(u->chemin, suite, n + 1);
	return true;
}

[[nodiscard]] bool ch_nom_valide(const char *nom)
{
	size_t n = nom != nullptr ? strlen(nom) : 0;
	if (n == 0 || n > CH_NOM_MAX || (nom[0] >= '0' && nom[0] <= '9')) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		if (!lettre_chiffre(nom[k]) && nom[k] != '_') {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool ch_utilisateur_valide(const char *nom)
{
	size_t n = nom != nullptr ? strlen(nom) : 0;
	if (n == 0 || n > CH_UTILISATEUR_MAX) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		char o = nom[k];
		if (!lettre_chiffre(o) && o != '_' && o != '.' && o != '@' && o != '-') {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool ch_mot_de_passe_lire(const char *texte, size_t n, char *sortie, struct erreur *err)
{
	erreur_effacer(err);
	OPENSSL_cleanse(sortie, CH_MOT_DE_PASSE_MAX + 1);
	size_t l = 0;
	while (l < n && texte[l] != '\n') {
		l++;
	}
	size_t apres = l < n ? l + 1 : n; // fin de ligne comprise
	if (apres != n) {
		erreur_fixer(err, 0, "une seule ligne attendue");
		return false;
	}
	if (l > 0 && texte[l - 1] == '\r') {
		l--;
	}
	if (l == 0) {
		erreur_fixer(err, 0, "mot de passe vide");
		return false;
	}
	if (l > CH_MOT_DE_PASSE_MAX) {
		erreur_fixer(err, 0, "mot de passe trop long (%d octets au plus)", CH_MOT_DE_PASSE_MAX);
		return false;
	}
	for (size_t k = 0; k < l; k++) {
		unsigned char o = (unsigned char)texte[k];
		if (o < 0x21 || o > 0x7e) {
			erreur_fixer(err, 0, "mot de passe : caractères ASCII visibles seulement (ni espace ni contrôle)");
			return false;
		}
	}
	memcpy(sortie, texte, l);
	sortie[l] = '\0';
	return true;
}

// ---------------------------------------------------------------------------------------------
// Échappements.

[[nodiscard]] bool ch_json_chaine(const char *t, size_t n, char *sortie, size_t taille, size_t *ecrit)
{
	size_t k = 0;
	*ecrit = 0;
	if (taille < 2) {
		return false;
	}
	sortie[k++] = '"';
	for (size_t i = 0; i < n; i++) {
		unsigned char o = (unsigned char)t[i];
		char u[6];
		size_t m;
		if (o == '"' || o == '\\') {
			u[0] = '\\';
			u[1] = (char)o;
			m = 2;
		} else if (o < 0x20 || o > 0x7e) {
			u[0] = '\\';
			u[1] = 'u';
			u[2] = '0';
			u[3] = '0';
			u[4] = HEX[o >> 4];
			u[5] = HEX[o & 15];
			m = 6;
		} else {
			u[0] = (char)o;
			m = 1;
		}
		if (taille - k < m + 1) { // la place du guillemet final reste
			return false;
		}
		memcpy(sortie + k, u, m);
		k += m;
	}
	sortie[k++] = '"';
	*ecrit = k;
	return true;
}

[[nodiscard]] bool ch_url_coder(const char *t, char *sortie, size_t taille)
{
	size_t k = 0;
	for (const char *p = t; *p != '\0'; p++) {
		char o = *p;
		if (lettre_chiffre(o) || o == '-' || o == '.' || o == '_' || o == '~') {
			if (taille - k < 2) {
				return false;
			}
			sortie[k++] = o;
		} else {
			if (taille - k < 4) {
				return false;
			}
			unsigned char b = (unsigned char)o;
			sortie[k++] = '%';
			sortie[k++] = "0123456789ABCDEF"[b >> 4];
			sortie[k++] = "0123456789ABCDEF"[b & 15];
		}
	}
	if (taille - k < 1) {
		return false;
	}
	sortie[k] = '\0';
	return true;
}

[[nodiscard]] bool ch_ligne(const char *evt, size_t n, char *sortie, size_t taille, size_t *ecrit)
{
	static const char DEBUT[] = "{\"brut\":";
	*ecrit = 0;
	if (n < 2 || evt[0] != '{' || evt[n - 1] != '}') {
		return false;
	}
	// Une fin de ligne (ou tout octet de contrôle) couperait la ligne JSONEachRow : refusée. Les
	// événements du contrat n'en ont jamais (octets hors 0x20-0x7E écrits \u00XX).
	for (size_t k = 0; k < n; k++) {
		if ((unsigned char)evt[k] < 0x20) {
			return false;
		}
	}
	size_t k = sizeof DEBUT - 1;
	if (taille < k) {
		return false;
	}
	memcpy(sortie, DEBUT, k);
	size_t m;
	if (!ch_json_chaine(evt, n, sortie + k, taille - k, &m)) {
		return false;
	}
	k += m;
	// Reste de l'objet : « ,<champs>} », ou « } » seul pour un objet vide.
	bool vide = n == 2;
	size_t reste = vide ? 1 : n; // « , » + n - 1 octets
	size_t fin;
	if (ckd_add(&fin, k, reste) || ckd_add(&fin, fin, 1) || fin > taille) {
		return false;
	}
	if (vide) {
		sortie[k++] = '}';
	} else {
		sortie[k++] = ',';
		memcpy(sortie + k, evt + 1, n - 1);
		k += n - 1;
	}
	sortie[k++] = '\n';
	*ecrit = k;
	return true;
}

// ---------------------------------------------------------------------------------------------
// File.

[[nodiscard]] bool ch_file_init(struct ch_file *f, size_t max)
{
	*f = (struct ch_file){};
	if (max == 0) {
		return false;
	}
	f->e = calloc(max, sizeof *f->e);
	if (f->e == nullptr) {
		return false;
	}
	f->max = max;
	return true;
}

void ch_file_liberer(struct ch_file *f)
{
	for (size_t k = 0; k < f->nb; k++) {
		free(f->e[(f->debut + k) % f->max].texte);
	}
	free(f->e);
	*f = (struct ch_file){};
}

static void retirer_tete(struct ch_file *f)
{
	free(f->e[f->debut].texte);
	f->e[f->debut] = (struct ch_entree){};
	f->debut = (f->debut + 1) % f->max;
	f->nb--;
}

[[nodiscard]] size_t ch_file_ajouter(struct ch_file *f, const char *texte, size_t n)
{
	if (f->max == 0) {
		f->jetes++;
		return 1;
	}
	char *copie = malloc(n > 0 ? n : 1);
	if (copie == nullptr) {
		f->jetes++;
		return 1;
	}
	memcpy(copie, texte, n);
	size_t jetes = 0;
	if (f->nb == f->max) {
		retirer_tete(f); // la plus ancienne : les événements récents comptent plus
		f->jetes++;
		jetes = 1;
	}
	f->e[(f->debut + f->nb) % f->max] = (struct ch_entree){.texte = copie, .n = n};
	f->nb++;
	return jetes;
}

[[nodiscard]] bool ch_lot_former(struct ch_file *f, size_t lot_max, size_t octets_max, char **corps, size_t *n,
				 size_t *nb)
{
	*corps = nullptr;
	*n = 0;
	*nb = 0;
	if (f->nb == 0 || lot_max == 0) {
		return true;
	}
	// Taille juste : chaque ligne tient en 3 × n + 16 octets pour un texte ASCII visible, et en
	// 7 × n + 16 dans tous les cas (ch_ligne) ; le tampon est pris à cette borne.
	size_t prises = 0;
	size_t total = 0;
	while (prises < f->nb && prises < lot_max) {
		const struct ch_entree *e = &f->e[(f->debut + prises) % f->max];
		size_t borne;
		if (ckd_mul(&borne, e->n, (size_t)7) || ckd_add(&borne, borne, (size_t)16)) {
			break;
		}
		size_t t;
		if (ckd_add(&t, total, borne) || (prises > 0 && t > octets_max)) {
			break;
		}
		total = t;
		prises++;
	}
	if (prises == 0) {
		return true;
	}
	char *b = malloc(total);
	if (b == nullptr) {
		return false;
	}
	size_t k = 0;
	size_t lignes = 0;
	for (size_t i = 0; i < prises; i++) {
		const struct ch_entree *e = &f->e[f->debut];
		size_t m;
		if (ch_ligne(e->texte, e->n, b + k, total - k, &m)) {
			k += m;
			lignes++;
		} else {
			f->jetes++; // pas un objet JSON d'une ligne : ne devrait pas arriver
		}
		retirer_tete(f);
	}
	if (lignes == 0) {
		free(b);
		return true;
	}
	*corps = b;
	*n = k;
	*nb = lignes;
	return true;
}

void ch_extrait(const char *t, size_t n, char *sortie, size_t taille)
{
	size_t k = 0;
	for (; k < n && k + 1 < taille; k++) {
		unsigned char o = (unsigned char)t[k];
		sortie[k] = (char)(o >= 0x20 && o <= 0x7e ? o : '?');
	}
	sortie[k] = '\0';
}

// ---------------------------------------------------------------------------------------------
// SQL.

[[nodiscard]] bool ch_sql_insert(const char *base, const char *table, char *sortie, size_t taille)
{
	if (!ch_nom_valide(base) || !ch_nom_valide(table)) {
		return false;
	}
	int l = snprintf(sortie, taille, "INSERT INTO `%s`.`%s` FORMAT JSONEachRow", base, table);
	return l > 0 && (size_t)l < taille;
}

// Colonnes : celles du contrat des événements (§ 3), dans son ordre, puis `brut`. Un champ absent
// d'un événement prend la valeur NULL (ou la liste vide).
static const char COLONNES[] =
	"  v UInt8,\n"
	"  type LowCardinality(String),\n"
	"  caster LowCardinality(String),\n"
	"  instance FixedString(16),\n"
	"  seq UInt64,\n"
	"  heure DateTime64(3, 'UTC'),\n"
	"  source_module LowCardinality(String),\n"
	"  reason_code LowCardinality(String),\n"
	"  connexion Nullable(UInt64),\n"
	"  role LowCardinality(Nullable(String)),\n"
	"  montage Nullable(String),\n"
	"  protocole LowCardinality(Nullable(String)),\n"
	"  chunked Nullable(Bool),\n"
	"  adresse Nullable(FixedString(64)),\n"
	"  compte Nullable(FixedString(64)),\n"
	"  duree_ms Nullable(UInt64),\n"
	"  octets_recus Nullable(UInt64),\n"
	"  octets_envoyes Nullable(UInt64),\n"
	"  rovers_coupes Nullable(UInt64),\n"
	"  duree_s Nullable(UInt64),\n"
	"  echecs Nullable(UInt64),\n"
	"  fin Nullable(DateTime64(3, 'UTC')),\n"
	"  revision Nullable(UInt64),\n"
	"  jetes Nullable(UInt64),\n"
	"  fichiers_gardes Array(String),\n"
	"  montages_ajoutes Nullable(UInt64),\n"
	"  montages_retires Nullable(UInt64),\n"
	"  periode Nullable(DateTime64(3, 'UTC')),\n"
	"  resolution Nullable(UInt8),\n"
	"  lat Nullable(String),\n"
	"  lon Nullable(String),\n"
	"  nombre Nullable(UInt64),\n"
	"  cle FixedString(8),\n"
	"  preuve FixedString(64),\n"
	"  brut String\n";

// Ligne TTL posée par le caster (CREATE TABLE et ALTER TABLE … MODIFY TTL).
#define EXPRESSION_TTL "toDateTime(heure) + INTERVAL %lld DAY DELETE"

[[nodiscard]] char *ch_sql_creer(const char *base, const char *table, int64_t ttl_jours)
{
	if (!ch_nom_valide(base) || !ch_nom_valide(table) || ttl_jours < 0 || ttl_jours > CH_TTL_MAX_JOURS) {
		return nullptr;
	}
	char ttl[sizeof "TTL " EXPRESSION_TTL "\n" + 24] = "";
	if (ttl_jours > 0) {
		int l = snprintf(ttl, sizeof ttl, "TTL " EXPRESSION_TTL "\n", (long long)ttl_jours);
		if (l < 0 || (size_t)l >= sizeof ttl) {
			return nullptr;
		}
	}
#define MODELE_CREER                                                                               \
	"CREATE TABLE IF NOT EXISTS `%s`.`%s`\n(\n%s)\n"                                            \
	"ENGINE = MergeTree\n"                                                                     \
	"PARTITION BY toYYYYMMDD(heure)\n"                                                         \
	"ORDER BY (type, heure)\n"                                                                 \
	"%s"                                                                                       \
	"SETTINGS non_replicated_deduplication_window = %d"
	size_t taille = sizeof MODELE_CREER + sizeof COLONNES + sizeof ttl + (size_t)2 * CH_NOM_MAX + 16;
	char *t = malloc(taille);
	if (t == nullptr) {
		return nullptr;
	}
	int l = snprintf(t, taille, MODELE_CREER, base, table, COLONNES, ttl, (int)CH_DEDUP_FENETRE);
	if (l < 0 || (size_t)l >= taille) {
		free(t);
		return nullptr;
	}
	return t;
#undef MODELE_CREER
}

// ---------------------------------------------------------------------------------------------
// Durée de vie d'une table existante.

[[nodiscard]] char *ch_sql_ttl_lire(const char *base, const char *table)
{
	if (!ch_nom_valide(base) || !ch_nom_valide(table)) {
		return nullptr;
	}
	// create_table_query est le texte normalisé par ClickHouse, sur une ligne : « INTERVAL 182
	// DAY » y devient « toIntervalDay(182) » ; les deux formes sont reconnues. Les « \\ » sont
	// ceux d'une chaîne SQL : l'expression rationnelle reçoit « \( ».
#define MODELE_TTL                                                                                 \
	"SELECT position(create_table_query, ' TTL ') > 0, extract(create_table_query, "            \
	"'TTL toDateTime\\\\(heure\\\\) \\\\+ (?:toIntervalDay\\\\(|INTERVAL )(\\\\d+)') "              \
	"FROM system.tables WHERE database = '%s' AND name = '%s' FORMAT TabSeparated"
	size_t taille = sizeof MODELE_TTL + (size_t)2 * CH_NOM_MAX;
	char *t = malloc(taille);
	if (t == nullptr) {
		return nullptr;
	}
	int l = snprintf(t, taille, MODELE_TTL, base, table);
	if (l < 0 || (size_t)l >= taille) {
		free(t);
		return nullptr;
	}
	return t;
#undef MODELE_TTL
}

[[nodiscard]] bool ch_ttl_comparer(const char *texte, size_t n, int64_t ttl_jours, enum ch_ttl_action *action)
{
	*action = CH_TTL_GARDER;
	if (ttl_jours < 0 || ttl_jours > CH_TTL_MAX_JOURS) {
		return false;
	}
	if (n == 0) {
		return true; // aucune ligne : la table n'existe pas (CREATE refusé), rien à modifier
	}
	if (texte[n - 1] == '\n') {
		n--; // une seule ligne attendue, fin de ligne finale admise
	}
	if (n < 2 || (texte[0] != '0' && texte[0] != '1') || texte[1] != '\t') {
		return false;
	}
	bool a_ttl = texte[0] == '1';
	uint64_t jours = 0;
	size_t chiffres = n - 2;
	for (size_t k = 2; k < n; k++) {
		if (texte[k] < '0' || texte[k] > '9' || ckd_mul(&jours, jours, 10) ||
		    ckd_add(&jours, jours, (uint64_t)(texte[k] - '0'))) {
			return false; // autre caractère (deuxième ligne comprise), ou nombre trop grand
		}
	}
	if (chiffres > 0 && !a_ttl) {
		return false; // un nombre de jours sans ligne TTL : incohérent
	}
	if (ttl_jours == 0) {
		*action = a_ttl ? CH_TTL_RETIRER : CH_TTL_GARDER;
	} else {
		*action = chiffres > 0 && jours == (uint64_t)ttl_jours ? CH_TTL_GARDER : CH_TTL_MODIFIER;
	}
	return true;
}

[[nodiscard]] bool ch_sql_ttl(const char *base, const char *table, int64_t ttl_jours, char *sortie, size_t taille)
{
	if (!ch_nom_valide(base) || !ch_nom_valide(table) || ttl_jours < 0 || ttl_jours > CH_TTL_MAX_JOURS) {
		return false;
	}
	int l = ttl_jours == 0 ? snprintf(sortie, taille, "ALTER TABLE `%s`.`%s` REMOVE TTL", base, table)
			       : snprintf(sortie, taille, "ALTER TABLE `%s`.`%s` MODIFY TTL " EXPRESSION_TTL, base, table,
					  (long long)ttl_jours);
	return l > 0 && (size_t)l < taille;
}

// ---------------------------------------------------------------------------------------------
// Déduplication des lots réessayés.

// Première occurrence de `motif` dans les `n` octets de `t` (sans octet nul final), ou nullptr.
[[nodiscard]] static const char *chercher(const char *t, size_t n, const char *motif)
{
	size_t m = strlen(motif);
	for (size_t k = 0; m <= n && k <= n - m; k++) {
		if (memcmp(t + k, motif, m) == 0) {
			return t + k;
		}
	}
	return nullptr;
}

// Champs `instance` (16 chiffres hexadécimaux) et `seq` d'une ligne JSONEachRow : cherchés hors
// de la colonne `brut`, où leurs guillemets sont échappés (« \" ») et ne peuvent donc pas répondre.
[[nodiscard]] static bool champs_ligne(const char *l, size_t n, char instance[17], uint64_t *seq)
{
	static const char INSTANCE[] = ",\"instance\":\"";
	static const char SEQ[] = ",\"seq\":";
	const char *p = chercher(l, n, INSTANCE);
	if (p == nullptr) {
		return false;
	}
	size_t k = (size_t)(p - l) + sizeof INSTANCE - 1;
	if (n - k < 17 || l[k + 16] != '"') {
		return false;
	}
	for (size_t i = 0; i < 16; i++) {
		char o = l[k + i];
		if (!((o >= '0' && o <= '9') || (o >= 'a' && o <= 'f'))) {
			return false;
		}
		instance[i] = o;
	}
	instance[16] = '\0';
	p = chercher(l, n, SEQ);
	if (p == nullptr) {
		return false;
	}
	k = (size_t)(p - l) + sizeof SEQ - 1;
	uint64_t v = 0;
	size_t chiffres = 0;
	while (k < n && l[k] >= '0' && l[k] <= '9') {
		if (ckd_mul(&v, v, 10) || ckd_add(&v, v, (uint64_t)(l[k] - '0'))) {
			return false;
		}
		k++;
		chiffres++;
	}
	*seq = v;
	return chiffres > 0;
}

[[nodiscard]] bool ch_lot_jeton(const char *lot, size_t n, char *jeton, size_t taille)
{
	if (lot == nullptr || n < 2 || lot[n - 1] != '\n' || taille == 0) {
		return false;
	}
	const char *fin = memchr(lot, '\n', n);
	size_t n1 = (size_t)(fin - lot);
	size_t debut = n - 1;
	while (debut > 0 && lot[debut - 1] != '\n') {
		debut--;
	}
	char i1[17];
	char i2[17];
	uint64_t s1;
	uint64_t s2;
	if (!champs_ligne(lot, n1, i1, &s1) || !champs_ligne(lot + debut, n - 1 - debut, i2, &s2) ||
	    strcmp(i1, i2) != 0) {
		return false;
	}
	int l = snprintf(jeton, taille, "%s-%llu-%llu", i1, (unsigned long long)s1, (unsigned long long)s2);
	return l > 0 && (size_t)l < taille;
}

// ---------------------------------------------------------------------------------------------
// Contrôle de taille.

[[nodiscard]] static bool id_valide(const char *id, size_t n)
{
	if (n == 0 || n > CH_PARTITION_MAX) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		char o = id[k];
		if (!((o >= '0' && o <= '9') || (o >= 'a' && o <= 'z') || o == '_')) {
			return false;
		}
	}
	return true;
}

// Jour AAAAMMJJ d'une partition journalière, 0 si l'identifiant n'en est pas un.
[[nodiscard]] static uint32_t jour_partition(const char *id)
{
	if (strlen(id) != 8) {
		return 0;
	}
	uint32_t v = 0;
	for (size_t k = 0; k < 8; k++) {
		if (id[k] < '0' || id[k] > '9') {
			return 0;
		}
		v = v * 10 + (uint32_t)(id[k] - '0');
	}
	return v;
}

[[nodiscard]] static int comparer_partitions(const void *a, const void *b)
{
	return strcmp(((const struct ch_partition *)a)->id, ((const struct ch_partition *)b)->id);
}

[[nodiscard]] bool ch_menage_choisir(const char *texte, size_t n, uint64_t plafond, uint32_t aujourdhui,
				     struct ch_partition *choix, size_t max, size_t *nb, uint64_t *total,
				     uint64_t *apres)
{
	*nb = 0;
	*total = 0;
	*apres = 0;
	struct ch_partition *p = calloc(CH_PARTITIONS_MAX, sizeof *p);
	if (p == nullptr) {
		return false;
	}
	size_t np = 0;
	uint32_t plus_recent = 0;
	size_t k = 0;
	bool ok = true;
	while (ok && k < n) {
		const char *l = texte + k;
		const char *fin = memchr(l, '\n', n - k);
		size_t lg = fin != nullptr ? (size_t)(fin - l) : n - k;
		k += lg + (fin != nullptr ? 1 : 0);
		if (lg == 0) {
			continue;
		}
		const char *tab = memchr(l, '\t', lg);
		size_t li = tab != nullptr ? (size_t)(tab - l) : 0;
		if (tab == nullptr || np == CH_PARTITIONS_MAX || !id_valide(l, li) || li + 1 == lg) {
			ok = false;
			break;
		}
		uint64_t v = 0;
		for (size_t i = li + 1; ok && i < lg; i++) {
			ok = l[i] >= '0' && l[i] <= '9' && !ckd_mul(&v, v, 10) && !ckd_add(&v, v, (uint64_t)(l[i] - '0'));
		}
		if (!ok || ckd_add(total, *total, v)) {
			ok = false;
			break;
		}
		memcpy(p[np].id, l, li);
		p[np].id[li] = '\0';
		p[np].octets = v;
		uint32_t j = jour_partition(p[np].id);
		plus_recent = j > plus_recent ? j : plus_recent;
		np++;
	}
	if (!ok) {
		*total = 0;
		free(p);
		return false;
	}
	qsort(p, np, sizeof *p, comparer_partitions);
	for (size_t i = 1; i < np; i++) {
		if (strcmp(p[i - 1].id, p[i].id) == 0) {
			*total = 0; // une partition deux fois : réponse mal formée (GROUP BY partition_id)
			free(p);
			return false;
		}
	}
	*apres = *total;
	for (size_t i = 0; i < np && *apres > plafond && *nb < max; i++) {
		uint32_t j = jour_partition(p[i].id);
		if (j == 0 || j >= aujourdhui || j == plus_recent) {
			continue; // pas un jour, aujourd'hui (ou plus tard), ou la plus récente : gardée
		}
		choix[(*nb)++] = p[i];
		*apres -= p[i].octets;
	}
	free(p);
	return true;
}

[[nodiscard]] char *ch_sql_parts(const char *base, const char *table)
{
	if (!ch_nom_valide(base) || !ch_nom_valide(table)) {
		return nullptr;
	}
#define MODELE_PARTS                                                                               \
	"SELECT partition_id, sum(bytes_on_disk) FROM system.parts WHERE active AND database = '%s' " \
	"AND table = '%s' GROUP BY partition_id ORDER BY partition_id FORMAT TabSeparated"
	size_t taille = sizeof MODELE_PARTS + (size_t)2 * CH_NOM_MAX;
	char *t = malloc(taille);
	if (t == nullptr) {
		return nullptr;
	}
	int l = snprintf(t, taille, MODELE_PARTS, base, table);
	if (l < 0 || (size_t)l >= taille) {
		free(t);
		return nullptr;
	}
	return t;
#undef MODELE_PARTS
}

[[nodiscard]] bool ch_sql_jeter(const char *base, const char *table, const char *id, char *sortie, size_t taille)
{
	if (!ch_nom_valide(base) || !ch_nom_valide(table) || id == nullptr || !id_valide(id, strlen(id))) {
		return false;
	}
	int l = snprintf(sortie, taille, "ALTER TABLE `%s`.`%s` DROP PARTITION ID '%s'", base, table, id);
	return l > 0 && (size_t)l < taille;
}
