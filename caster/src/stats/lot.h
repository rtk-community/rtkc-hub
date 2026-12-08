// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Écriture des événements dans ClickHouse (docs/extensions/clickhouse.md) : partie sans réseau,
// essayée seule (tests/test_clickhouse.c). Adresse du serveur, noms de base et de table, file
// bornée des événements (la plus ancienne entrée jetée quand elle est pleine), lots au format
// JSONEachRow, échappements JSON et URL, texte du CREATE TABLE. Le client HTTP (libevent) est
// dans stats/clickhouse.c.

#ifndef CASTER_STATS_LOT_H
#define CASTER_STATS_LOT_H

#include <stddef.h>
#include <stdint.h>

#include "commun/erreur.h"

enum {
	CH_HOTE_MAX = 253,          // nom DNS, ou adresse IPv6 sans crochets
	CH_CHEMIN_MAX = 255,        // chemin de l'adresse (« / » par défaut)
	CH_NOM_MAX = 64,            // base, table
	CH_UTILISATEUR_MAX = 64,
	CH_MOT_DE_PASSE_MAX = 256,  // octets du mot de passe (fichier : une ligne)
	CH_PORT_DEFAUT = 8123,
	CH_LOT_OCTETS_MAX = 8 << 20, // corps d'un INSERT : un lot s'arrête avant ce plafond
	CH_TTL_DEFAUT_JOURS = 182,  // 6 mois (note des modules § 7.1, décision du 04/12/2026)
	CH_TTL_MAX_JOURS = 36500,   // 100 ans ; 0 : aucun effacement
	CH_PLAFOND_MAX_MO = 1 << 20, // 1 Tio ; 0 : pas de plafond
	CH_DEDUP_FENETRE = 1000,    // non_replicated_deduplication_window du CREATE TABLE
	CH_JETON_MAX = 64,          // jeton de déduplication d'un lot
	CH_PARTITION_MAX = 64,      // octets d'un identifiant de partition
	CH_PARTITIONS_MAX = 4096,   // partitions lues au plus dans system.parts
	CH_JETER_MAX = 64,          // partitions jetées au plus par contrôle de taille
};

// Adresse « http://hôte[:port][/chemin] ».
struct ch_url {
	char hote[CH_HOTE_MAX + 1]; // sans crochets pour une adresse IPv6
	bool ipv6;
	uint16_t port;
	char chemin[CH_CHEMIN_MAX + 1]; // commence par « / »
};

// Lit l'adresse : schéma « http » seul (minuscules), hôte (nom a-z A-Z 0-9 « . » « - », IPv4, ou
// IPv6 entre crochets), port 1 à 65 535 (8123 par défaut), chemin facultatif fait de caractères
// sûrs (lettres, chiffres, « / - . _ ~ »). Refusés : identifiants dans l'adresse (« @ »),
// paramètres (« ? »), fragment (« # »), « https » (TLS pas encore pris en charge).
// Le message d'erreur ne recopie pas l'adresse.
[[nodiscard]] bool ch_url_lire(const char *texte, struct ch_url *u, struct erreur *err);

// Nom de base ou de table : [A-Za-z_][A-Za-z0-9_]*, 1 à CH_NOM_MAX caractères.
[[nodiscard]] bool ch_nom_valide(const char *nom);

// Nom d'utilisateur : 1 à CH_UTILISATEUR_MAX caractères [A-Za-z0-9_.@-].
[[nodiscard]] bool ch_utilisateur_valide(const char *nom);

// Mot de passe tiré du texte d'un fichier : la première ligne (fin « \n » ou « \r\n » retirée),
// rien après elle ; 1 à CH_MOT_DE_PASSE_MAX octets, de 0x21 à 0x7E (pas d'espace ni de caractère
// de contrôle : il part dans un en-tête HTTP). `sortie` (CH_MOT_DE_PASSE_MAX + 1 octets) reçoit
// le mot de passe, terminé par un octet nul ; effacée en cas d'échec. Le message d'erreur ne
// recopie rien du fichier.
[[nodiscard]] bool ch_mot_de_passe_lire(const char *texte, size_t n, char *sortie, struct erreur *err);

// Écrit `t` (`n` octets) en chaîne JSON, guillemets compris : « " » et « \ » précédés de « \ »,
// octets hors de 0x20-0x7E écrits \u00XX. Faux si `taille` ne suffit pas (6 × n + 2 suffit
// toujours) ; `*ecrit` reçoit la longueur.
[[nodiscard]] bool ch_json_chaine(const char *t, size_t n, char *sortie, size_t taille, size_t *ecrit);

// Encodage d'un paramètre d'adresse (RFC 3986) : tout sauf A-Z a-z 0-9 « - . _ ~ » écrit %XX.
// Faux si `taille` ne suffit pas (3 × strlen + 1 suffit toujours) ; sortie terminée par un nul.
[[nodiscard]] bool ch_url_coder(const char *t, char *sortie, size_t taille);

// Ligne JSONEachRow d'un événement (objet JSON compact `evt`, `n` octets, « { … } ») :
// « {"brut":"<événement échappé>", <champs de l'événement>}\n ». La colonne `brut` garde
// l'événement octet pour octet (sa preuve se vérifie encore), les autres colonnes en sont lues
// par ClickHouse. Faux si `evt` n'est pas un objet, contient un octet de contrôle (une fin de
// ligne couperait la ligne), ou si `taille` ne suffit pas (3 × n + 16 suffit pour un texte ASCII
// visible, comme tout événement du contrat ; 7 × n + 16 dans tous les cas).
[[nodiscard]] bool ch_ligne(const char *evt, size_t n, char *sortie, size_t taille, size_t *ecrit);

// File bornée des événements en attente (copies).
struct ch_entree {
	char *texte;
	size_t n;
};
struct ch_file {
	struct ch_entree *e; // anneau de `max` cases
	size_t max;
	size_t debut;
	size_t nb;
	uint64_t jetes; // entrées jetées depuis le début (file pleine, mémoire)
};

// Faux si la mémoire manque, ou si max est 0.
[[nodiscard]] bool ch_file_init(struct ch_file *f, size_t max);
void ch_file_liberer(struct ch_file *f);

// Copie l'événement en fin de file. File pleine : la plus ancienne entrée est jetée et comptée.
// Mémoire épuisée : l'événement est jeté et compté. Rend le nombre d'entrées jetées par cet appel
// (0 ou 1).
[[nodiscard]] size_t ch_file_ajouter(struct ch_file *f, const char *texte, size_t n);

// Lot : retire de la tête de la file au plus `lot_max` événements, et au plus ce qui tient en
// `octets_max` octets de lignes (au moins un événement s'il y en a), et écrit leurs lignes dans
// un tampon alloué (*corps, à libérer par free ; *n octets ; *nb événements). Un événement dont
// la ligne ne peut pas s'écrire (pas un objet) est jeté et compté. File vide : vrai, *corps nul.
// Faux si la mémoire manque (rien n'est alors retiré).
[[nodiscard]] bool ch_lot_former(struct ch_file *f, size_t lot_max, size_t octets_max, char **corps, size_t *n,
				 size_t *nb);

// Extrait d'une réponse du serveur pour le journal : au plus `taille` - 1 octets, octets hors de
// 0x20-0x7E écrits « ? » (une réponse ne peut ni couper ni colorer une ligne de journal), terminé
// par un octet nul. `taille` ≥ 1.
void ch_extrait(const char *t, size_t n, char *sortie, size_t taille);

// Texte de l'INSERT, « INSERT INTO `base`.`table` FORMAT JSONEachRow ». Faux si trop long.
[[nodiscard]] bool ch_sql_insert(const char *base, const char *table, char *sortie, size_t taille);

// Jeton de déduplication d'un lot (`insert_deduplication_token`) : « instance-premier-dernier »,
// tirés des champs `instance` (16 chiffres hexadécimaux) et `seq` de la première et de la
// dernière ligne du lot (hors colonne `brut`). Le même lot réessayé a le même jeton ; deux vies
// du caster ont deux instances. Faux si ces champs manquent ou si `taille` ne suffit pas.
[[nodiscard]] bool ch_lot_jeton(const char *lot, size_t n, char *jeton, size_t taille);

// Partition de la table (contrôle de taille, docs/extensions/clickhouse.md § 4).
struct ch_partition {
	char id[CH_PARTITION_MAX + 1];
	uint64_t octets;
};

// Lit la réponse TabSeparated du SELECT de ch_sql_parts (« identifiant TAB octets » par ligne)
// et choisit les partitions à jeter, des plus anciennes aux plus récentes, jusqu'à ce que le total
// tienne sous `plafond` octets. Seules sont candidates les partitions d'un jour (identifiant de 8
// chiffres AAAAMMJJ) antérieures à `aujourdhui` (AAAAMMJJ, UTC), jamais la plus récente de la
// table. `max` choix au plus. Rend le total lu et le total après les choix. Faux si la réponse
// est mal formée, identifiant en double compris (rien n'est alors jeté).
[[nodiscard]] bool ch_menage_choisir(const char *texte, size_t n, uint64_t plafond, uint32_t aujourdhui,
				     struct ch_partition *choix, size_t max, size_t *nb, uint64_t *total,
				     uint64_t *apres);

// SELECT des partitions actives de la table et de leur taille sur disque (system.parts). nullptr si
// la mémoire manque. À libérer par free.
[[nodiscard]] char *ch_sql_parts(const char *base, const char *table);

// « ALTER TABLE `base`.`table` DROP PARTITION ID 'id' » ; faux si `id` n'est pas fait de
// chiffres, de lettres minuscules et de « _ », ou si `taille` ne suffit pas.
[[nodiscard]] bool ch_sql_jeter(const char *base, const char *table, const char *id, char *sortie, size_t taille);

// Texte du CREATE TABLE IF NOT EXISTS (docs/extensions/clickhouse.md § 4), durée de vie
// `ttl_jours` (1 à CH_TTL_MAX_JOURS ; 0 : pas de ligne TTL, rien n'est effacé). Alloué (à
// libérer par free) ; nul si la mémoire manque ou si un argument est refusé. Partitions par jour
// (contrôle de taille), déduplication des INSERT réessayés (`non_replicated_deduplication_window`).
[[nodiscard]] char *ch_sql_creer(const char *base, const char *table, int64_t ttl_jours);

// Durée de vie d'une table existante (docs/extensions/clickhouse.md § 4) : SELECT qui lit, dans
// system.tables, si la table a une ligne TTL et, si elle a la forme posée par le caster, son
// nombre de jours (« a TAB jours », TabSeparated ; aucune ligne si la table n'existe pas). nullptr
// si la mémoire manque ou si un nom est refusé. À libérer par free.
[[nodiscard]] char *ch_sql_ttl_lire(const char *base, const char *table);

enum ch_ttl_action {
	CH_TTL_GARDER,   // déjà la durée voulue (ou table absente)
	CH_TTL_MODIFIER, // ALTER TABLE … MODIFY TTL
	CH_TTL_RETIRER,  // ALTER TABLE … REMOVE TTL (ttl_jours = 0)
};

// Lit la réponse du SELECT de ch_sql_ttl_lire et dit quoi faire pour que la table ait la durée
// `ttl_jours` (0 : aucune). Réponse vide : table absente, rien à faire. Une ligne TTL d'une autre
// forme que celle du caster est remplacée. Faux si la réponse est mal formée (rien n'est fait).
[[nodiscard]] bool ch_ttl_comparer(const char *texte, size_t n, int64_t ttl_jours, enum ch_ttl_action *action);

// « ALTER TABLE `base`.`table` MODIFY TTL toDateTime(heure) + INTERVAL <n> DAY DELETE » (ttl_jours
// de 1 à CH_TTL_MAX_JOURS) ou « ALTER TABLE `base`.`table` REMOVE TTL » (0). Faux si un argument est
// refusé ou si `taille` ne suffit pas.
[[nodiscard]] bool ch_sql_ttl(const char *base, const char *table, int64_t ttl_jours, char *sortie, size_t taille);

#endif
