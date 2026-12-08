// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la partie sans réseau de l'écriture ClickHouse (src/stats/lot.c,
// docs/extensions/clickhouse.md) : adresse, noms, mot de passe, échappements JSON et URL, ligne
// JSONEachRow (événement gardé octet pour octet), file bornée (la plus ancienne jetée et comptée),
// lots (taille en événements et en octets), texte du CREATE TABLE (durée de vie), jeton de
// déduplication d'un lot, choix des partitions à jeter au-delà du plafond de taille.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harnais.h"
#include "stats/lot.h"

static void essai_url(void)
{
	struct ch_url u;
	struct erreur err;
	VERIFIE(ch_url_lire("http://127.0.0.1", &u, &err));
	VERIFIE_CHAINES(u.hote, "127.0.0.1");
	VERIFIE_ENTIERS(u.port, 8123);
	VERIFIE_CHAINES(u.chemin, "/");
	VERIFIE(!u.ipv6);
	VERIFIE(ch_url_lire("http://ch.exemple-1.invalid:9000/a/b_c", &u, &err));
	VERIFIE_CHAINES(u.hote, "ch.exemple-1.invalid");
	VERIFIE_ENTIERS(u.port, 9000);
	VERIFIE_CHAINES(u.chemin, "/a/b_c");
	VERIFIE(ch_url_lire("http://[::1]:65535", &u, &err));
	VERIFIE_CHAINES(u.hote, "::1");
	VERIFIE(u.ipv6);
	VERIFIE_ENTIERS(u.port, 65535);
	VERIFIE(ch_url_lire("http://h/", &u, &err));
	VERIFIE_CHAINES(u.chemin, "/");
	const char *refusees[] = {
		"",
		"https://h",
		"HTTP://h",
		"ftp://h",
		"http://",
		"http://:8123",
		"http://h:",
		"http://h:0",
		"http://h:65536",
		"http://h:123456",
		"http://h:80x",
		"http://u:p@h",
		"http://h/?query=DROP",
		"http://h/#x",
		"http://h x",
		"http://h_1",
		"http://[::1",
		"http://[]",
		"http://[zz::1]",
		"http://[::1]x",
		"http://h/a b",
		"http://h/%41",
		"http://h/a\"b",
		"http://h\r\nX: y",
	};
	for (size_t k = 0; k < sizeof refusees / sizeof refusees[0]; k++) {
		bool lu = ch_url_lire(refusees[k], &u, &err);
		if (lu) {
			(void)fprintf(stderr, "adresse admise à tort : %s\n", refusees[k]);
		}
		VERIFIE(!lu);
		VERIFIE(erreur_presente(&err));
		// Le message ne recopie jamais l'adresse (elle pourrait porter un secret).
		VERIFIE(refusees[k][0] == '\0' || strstr(err.texte, refusees[k]) == nullptr);
	}
	VERIFIE(!ch_url_lire(nullptr, &u, &err));
	// Hôte de 253 octets admis, 254 refusé ; chemin de 255 admis, 256 refusé.
	char t[600];
	memcpy(t, "http://", 7);
	memset(t + 7, 'a', 253);
	t[260] = '\0';
	VERIFIE(ch_url_lire(t, &u, &err));
	memset(t + 7, 'a', 254);
	t[261] = '\0';
	VERIFIE(!ch_url_lire(t, &u, &err));
	memcpy(t, "http://h/", 9);
	memset(t + 9, 'b', 254);
	t[263] = '\0';
	VERIFIE(ch_url_lire(t, &u, &err));
	memset(t + 9, 'b', 255);
	t[264] = '\0';
	VERIFIE(!ch_url_lire(t, &u, &err));
}

static void essai_noms(void)
{
	VERIFIE(ch_nom_valide("caster"));
	VERIFIE(ch_nom_valide("_a1"));
	VERIFIE(ch_nom_valide("Evenements_2026"));
	VERIFIE(!ch_nom_valide(""));
	VERIFIE(!ch_nom_valide(nullptr));
	VERIFIE(!ch_nom_valide("1a"));
	VERIFIE(!ch_nom_valide("a-b"));
	VERIFIE(!ch_nom_valide("a.b"));
	VERIFIE(!ch_nom_valide("a`b"));
	VERIFIE(!ch_nom_valide("a b"));
	char n[CH_NOM_MAX + 2];
	memset(n, 'x', CH_NOM_MAX);
	n[CH_NOM_MAX] = '\0';
	VERIFIE(ch_nom_valide(n));
	n[CH_NOM_MAX] = 'x';
	n[CH_NOM_MAX + 1] = '\0';
	VERIFIE(!ch_nom_valide(n));
	VERIFIE(ch_utilisateur_valide("caster.ecrivain-1@site_a"));
	VERIFIE(!ch_utilisateur_valide(""));
	VERIFIE(!ch_utilisateur_valide("a b"));
	VERIFIE(!ch_utilisateur_valide("a:b"));
	VERIFIE(!ch_utilisateur_valide("a\r\nX-Inject: 1"));
}

static void essai_mot_de_passe(void)
{
	char m[CH_MOT_DE_PASSE_MAX + 1];
	struct erreur err;
	VERIFIE(ch_mot_de_passe_lire("mdp-essai\n", 10, m, &err));
	VERIFIE_CHAINES(m, "mdp-essai");
	VERIFIE(ch_mot_de_passe_lire("mdp-essai\r\n", 11, m, &err));
	VERIFIE_CHAINES(m, "mdp-essai");
	VERIFIE(ch_mot_de_passe_lire("mdp-essai", 9, m, &err));
	VERIFIE_CHAINES(m, "mdp-essai");
	// Refusés, sans recopier le contenu dans le message.
	const char *refuses[] = {"", "\n", "\r\n", "mdp essai\n", "mdp\tessai", "mdp\n\n", "mdp\nautre\n",
				 "mdp\x01", "mdp\x7f", "m\xc3\xa9p"};
	for (size_t k = 0; k < sizeof refuses / sizeof refuses[0]; k++) {
		VERIFIE(!ch_mot_de_passe_lire(refuses[k], strlen(refuses[k]), m, &err));
		VERIFIE(erreur_presente(&err));
		VERIFIE(strstr(err.texte, "mdp") == nullptr);
		VERIFIE_CHAINES(m, ""); // rien gardé
	}
	char t[CH_MOT_DE_PASSE_MAX + 2];
	memset(t, 'p', sizeof t);
	VERIFIE(ch_mot_de_passe_lire(t, CH_MOT_DE_PASSE_MAX, m, &err));
	VERIFIE_ENTIERS(strlen(m), CH_MOT_DE_PASSE_MAX);
	VERIFIE(!ch_mot_de_passe_lire(t, CH_MOT_DE_PASSE_MAX + 1, m, &err));
}

static void essai_echappements(void)
{
	char s[128];
	size_t n;
	VERIFIE(ch_json_chaine("abc", 3, s, sizeof s, &n));
	VERIFIE_ENTIERS(n, 5);
	VERIFIE(memcmp(s, "\"abc\"", 5) == 0);
	// « " » et « \ » précédés de « \ » ; contrôle, DEL et octets hauts en \u00XX.
	const char e[] = "a\"b\\c\n\x01\x7f\xff/";
	VERIFIE(ch_json_chaine(e, sizeof e - 1, s, sizeof s, &n));
	const char attendu[] = "\"a\\\"b\\\\c\\u000a\\u0001\\u007f\\u00ff/\"";
	VERIFIE_ENTIERS(n, sizeof attendu - 1);
	VERIFIE(memcmp(s, attendu, n) == 0);
	// Octet nul au milieu : écrit, jamais une fin de chaîne.
	VERIFIE(ch_json_chaine("a\0b", 3, s, sizeof s, &n));
	VERIFIE(memcmp(s, "\"a\\u0000b\"", n) == 0 && n == 10);
	// Place juste : 2 + longueur échappée ; un octet de moins refusé.
	VERIFIE(ch_json_chaine("\"", 1, s, 4, &n));
	VERIFIE(!ch_json_chaine("\"", 1, s, 3, &n));
	VERIFIE(!ch_json_chaine("", 0, s, 1, &n));
	VERIFIE(ch_json_chaine("", 0, s, 2, &n) && n == 2);
	// Pire cas : 6 × n + 2.
	char pire[10];
	memset(pire, 0x01, sizeof pire);
	VERIFIE(ch_json_chaine(pire, sizeof pire, s, 6 * sizeof pire + 2, &n));
	VERIFIE_ENTIERS(n, 62);
	VERIFIE(!ch_json_chaine(pire, sizeof pire, s, 6 * sizeof pire + 1, &n));

	// URL : tout sauf A-Z a-z 0-9 - . _ ~ encodé (« ` », espace, « & », « = », « % »).
	VERIFIE(ch_url_coder("INSERT INTO `a`.`b` FORMAT JSONEachRow", s, sizeof s));
	VERIFIE_CHAINES(s, "INSERT%20INTO%20%60a%60.%60b%60%20FORMAT%20JSONEachRow");
	VERIFIE(ch_url_coder("a&b=c%d~e_f-g\xc3\xa9", s, sizeof s));
	VERIFIE_CHAINES(s, "a%26b%3Dc%25d~e_f-g%C3%A9");
	VERIFIE(ch_url_coder("", s, 1) && s[0] == '\0');
	VERIFIE(ch_url_coder(" ", s, 4));
	VERIFIE(!ch_url_coder(" ", s, 3));
	VERIFIE(!ch_url_coder("ab", s, 2));

	// Extrait d'une réponse pour le journal : borné, sans fin de ligne ni octet de contrôle.
	ch_extrait("Code: 60.\r\nDB::Exception\x1b[31m", 29, s, sizeof s);
	VERIFIE_CHAINES(s, "Code: 60.??DB::Exception?[31m");
	ch_extrait("abcdef", 6, s, 4);
	VERIFIE_CHAINES(s, "abc");
	ch_extrait("abc", 3, s, 1);
	VERIFIE_CHAINES(s, "");
}

static const char EVT1[] = "{\"v\":1,\"type\":\"acces.refus\",\"seq\":1,\"montage\":\"A\\u0022B\",\"preuve\":\"00\"}";

static void essai_ligne(void)
{
	char s[512];
	size_t n;
	VERIFIE(ch_ligne(EVT1, sizeof EVT1 - 1, s, sizeof s, &n));
	const char attendu[] = "{\"brut\":\"{\\\"v\\\":1,\\\"type\\\":\\\"acces.refus\\\",\\\"seq\\\":1,\\\"montage\\\":"
			       "\\\"A\\\\u0022B\\\",\\\"preuve\\\":\\\"00\\\"}\",\"v\":1,\"type\":\"acces.refus\",\"seq\":1,"
			       "\"montage\":\"A\\u0022B\",\"preuve\":\"00\"}\n";
	VERIFIE_ENTIERS(n, sizeof attendu - 1);
	VERIFIE(memcmp(s, attendu, n) == 0);
	// Une seule fin de ligne, en dernier : une ligne JSONEachRow.
	VERIFIE(memchr(s, '\n', n - 1) == nullptr && s[n - 1] == '\n');
	// Borne : 3 × n + 16 suffit pour un texte ASCII visible.
	VERIFIE(ch_ligne(EVT1, sizeof EVT1 - 1, s, 3 * (sizeof EVT1 - 1) + 16, &n));
	VERIFIE(!ch_ligne(EVT1, sizeof EVT1 - 1, s, n - 1, &n));
	// Objet vide.
	VERIFIE(ch_ligne("{}", 2, s, sizeof s, &n));
	VERIFIE(n == 14 && memcmp(s, "{\"brut\":\"{}\"}\n", 14) == 0);
	// Refusés : pas un objet, fin de ligne ou contrôle dedans (couperait la ligne).
	VERIFIE(!ch_ligne("", 0, s, sizeof s, &n));
	VERIFIE(!ch_ligne("{", 1, s, sizeof s, &n));
	VERIFIE(!ch_ligne("[1]", 3, s, sizeof s, &n));
	VERIFIE(!ch_ligne("{\"a\":1}\n", 8, s, sizeof s, &n));
	VERIFIE(!ch_ligne("{\"a\":\"\n\"}", 9, s, sizeof s, &n));
	VERIFIE(!ch_ligne("{\"a\":\"\t\"}", 9, s, sizeof s, &n));
	VERIFIE_ENTIERS(n, 0);
}

[[nodiscard]] static bool ajouter(struct ch_file *f, int seq)
{
	char t[64];
	int l = snprintf(t, sizeof t, "{\"seq\":%d}", seq);
	return ch_file_ajouter(f, t, (size_t)l) == 1;
}

// Numéros des lignes d'un lot, dans l'ordre.
[[nodiscard]] static size_t numeros(const char *corps, size_t n, int *seq, size_t max)
{
	size_t k = 0;
	const char *p = corps;
	const char *fin = corps + n;
	while (p < fin && k < max) {
		const char *l = memchr(p, '\n', (size_t)(fin - p));
		if (l == nullptr) {
			break;
		}
		const char *q = strstr(p, ",\"seq\":");
		seq[k++] = q != nullptr && q < l ? (int)strtol(q + 7, nullptr, 10) : -1;
		p = l + 1;
	}
	return k;
}

static void essai_file_et_lots(void)
{
	struct ch_file f;
	VERIFIE(!ch_file_init(&f, 0));
	VERIFIE(ch_file_init(&f, 4));
	char *corps;
	size_t n;
	size_t nb;
	// File vide : pas de lot.
	VERIFIE(ch_lot_former(&f, 10, CH_LOT_OCTETS_MAX, &corps, &n, &nb));
	VERIFIE(corps == nullptr && n == 0 && nb == 0);
	// Six ajouts dans une file de quatre : les deux plus anciens jetés et comptés.
	for (int k = 1; k <= 4; k++) {
		VERIFIE(!ajouter(&f, k));
	}
	VERIFIE(ajouter(&f, 5));
	VERIFIE(ajouter(&f, 6));
	VERIFIE_ENTIERS(f.nb, 4);
	VERIFIE_ENTIERS(f.jetes, 2);
	// Lot de 3 au plus : 3, 4, 5, dans l'ordre ; puis 6.
	int seq[16] = {0};
	VERIFIE(ch_lot_former(&f, 3, CH_LOT_OCTETS_MAX, &corps, &n, &nb));
	VERIFIE_ENTIERS(nb, 3);
	VERIFIE_ENTIERS(numeros(corps, n, seq, 16), 3);
	VERIFIE(seq[0] == 3 && seq[1] == 4 && seq[2] == 5);
	free(corps);
	VERIFIE_ENTIERS(f.nb, 1);
	// L'anneau tourne : ajouts après retraits, ordre gardé.
	VERIFIE(!ajouter(&f, 7));
	VERIFIE(!ajouter(&f, 8));
	VERIFIE(ch_lot_former(&f, 10, CH_LOT_OCTETS_MAX, &corps, &n, &nb));
	VERIFIE_ENTIERS(nb, 3);
	VERIFIE_ENTIERS(numeros(corps, n, seq, 16), 3);
	VERIFIE(seq[0] == 6 && seq[1] == 7 && seq[2] == 8);
	free(corps);
	VERIFIE_ENTIERS(f.nb, 0);
	// Plafond en octets : chaque ligne compte au plus 7 × n + 16 ; un lot en prend au moins une.
	for (int k = 10; k < 14; k++) {
		VERIFIE(!ajouter(&f, k));
	}
	size_t un = 7 * strlen("{\"seq\":10}") + 16;
	VERIFIE(ch_lot_former(&f, 10, 2 * un, &corps, &n, &nb));
	VERIFIE_ENTIERS(nb, 2);
	free(corps);
	VERIFIE(ch_lot_former(&f, 10, 1, &corps, &n, &nb));
	VERIFIE_ENTIERS(nb, 1);
	free(corps);
	// Une entrée qui n'est pas un objet est jetée et comptée, les autres partent.
	VERIFIE(ch_file_ajouter(&f, "pas un objet", 12) == 0);
	VERIFIE(!ajouter(&f, 20));
	uint64_t avant = f.jetes;
	VERIFIE(ch_lot_former(&f, 10, CH_LOT_OCTETS_MAX, &corps, &n, &nb));
	VERIFIE_ENTIERS(nb, 2);
	VERIFIE_ENTIERS(f.jetes, avant + 1);
	VERIFIE_ENTIERS(numeros(corps, n, seq, 16), 2);
	VERIFIE(seq[0] == 13 && seq[1] == 20);
	free(corps);
	// Lot fait seulement d'entrées refusées : rien à envoyer.
	VERIFIE(ch_file_ajouter(&f, "x", 1) == 0);
	VERIFIE(ch_lot_former(&f, 10, CH_LOT_OCTETS_MAX, &corps, &n, &nb));
	VERIFIE(corps == nullptr && nb == 0 && f.nb == 0);
	// Libération avec des entrées encore en file (ASan, valgrind : aucune fuite).
	VERIFIE(!ajouter(&f, 30));
	ch_file_liberer(&f);
	VERIFIE(f.e == nullptr && f.nb == 0);
}

static void essai_sql(void)
{
	char s[256];
	VERIFIE(ch_sql_insert("caster", "evenements", s, sizeof s));
	VERIFIE_CHAINES(s, "INSERT INTO `caster`.`evenements` FORMAT JSONEachRow");
	VERIFIE(!ch_sql_insert("a`", "b", s, sizeof s));
	VERIFIE(!ch_sql_insert("a", "b", s, 10));
	char *c = ch_sql_creer("caster", "evenements", 182);
	VERIFIE(c != nullptr);
	if (c != nullptr) {
		static const char TETE[] = "CREATE TABLE IF NOT EXISTS `caster`.`evenements`\n(\n";
		VERIFIE(strncmp(c, TETE, sizeof TETE - 1) == 0);
		VERIFIE(strstr(c, "TTL toDateTime(heure) + INTERVAL 182 DAY DELETE") != nullptr);
		VERIFIE(strstr(c, "ENGINE = MergeTree") != nullptr);
		// Un jour par partition (contrôle de taille) ; INSERT réessayés dédupliqués.
		VERIFIE(strstr(c, "PARTITION BY toYYYYMMDD(heure)\n") != nullptr);
		VERIFIE(strstr(c, "SETTINGS non_replicated_deduplication_window = 1000") != nullptr);
		VERIFIE(strstr(c, "  brut String\n") != nullptr);
		VERIFIE(strstr(c, "  preuve FixedString(64),\n") != nullptr);
		// Une colonne par champ du contrat des événements (§ 3).
		const char *champs[] = {"v", "type", "caster", "instance", "seq", "heure", "source_module",
					"reason_code", "connexion", "role", "montage", "protocole", "chunked", "adresse",
					"compte", "duree_ms", "octets_recus", "octets_envoyes", "rovers_coupes",
					"duree_s", "echecs", "fin", "revision", "jetes", "fichiers_gardes",
					"montages_ajoutes", "montages_retires", "periode", "resolution", "lat", "lon",
					"nombre", "cle", "preuve"};
		for (size_t k = 0; k < sizeof champs / sizeof champs[0]; k++) {
			char m[64];
			(void)snprintf(m, sizeof m, "\n  %s ", champs[k]);
			VERIFIE(strstr(c, m) != nullptr);
		}
		free(c);
	}
	c = ch_sql_creer("caster", "evenements", 1);
	VERIFIE(c != nullptr && strstr(c, "INTERVAL 1 DAY") != nullptr);
	free(c);
	c = ch_sql_creer("caster", "evenements", 36500);
	VERIFIE(c != nullptr && strstr(c, "\nTTL toDateTime(heure) + INTERVAL 36500 DAY DELETE\nSETTINGS ") != nullptr);
	free(c);
	// 0 : aucune ligne TTL, le reste identique.
	c = ch_sql_creer("caster", "evenements", 0);
	VERIFIE(c != nullptr);
	if (c != nullptr) {
		VERIFIE(strstr(c, "TTL") == nullptr);
		VERIFIE(strstr(c, "ORDER BY (type, heure)\nSETTINGS non_replicated_deduplication_window = 1000") != nullptr);
		VERIFIE(strstr(c, "PARTITION BY toYYYYMMDD(heure)\n") != nullptr);
		free(c);
	}
	VERIFIE(ch_sql_creer("caster", "evenements", -1) == nullptr);
	VERIFIE(ch_sql_creer("caster", "evenements", 36501) == nullptr);
	VERIFIE(ch_sql_creer("caster", "e;DROP", 30) == nullptr);
}

// Durée de vie d'une table existante : SELECT, décision, ALTER.
static void essai_ttl(void)
{
	char *s = ch_sql_ttl_lire("caster", "evenements");
	VERIFIE(s != nullptr);
	if (s != nullptr) {
		// Les « \\ » d'une chaîne SQL : l'expression rationnelle (re2) reçoit « \( ».
		VERIFIE_CHAINES(s, "SELECT position(create_table_query, ' TTL ') > 0, extract(create_table_query, "
				   "'TTL toDateTime\\\\(heure\\\\) \\\\+ (?:toIntervalDay\\\\(|INTERVAL )(\\\\d+)') FROM "
				   "system.tables WHERE database = 'caster' AND name = 'evenements' FORMAT TabSeparated");
		free(s);
	}
	VERIFIE(ch_sql_ttl_lire("a'b", "t") == nullptr);
	VERIFIE(ch_sql_ttl_lire("a", "t`") == nullptr);

	enum ch_ttl_action a;
	struct {
		const char *reponse;
		int64_t ttl;
		enum ch_ttl_action attendu;
	} cas[] = {
		{"", 182, CH_TTL_GARDER},            // table absente
		{"", 0, CH_TTL_GARDER},
		{"1\t182\n", 182, CH_TTL_GARDER},   // déjà la bonne durée
		{"1\t182", 182, CH_TTL_GARDER},      // sans fin de ligne
		{"1\t182\n", 30, CH_TTL_MODIFIER},  // autre durée
		{"1\t1820\n", 182, CH_TTL_MODIFIER},
		{"1\t18\n", 182, CH_TTL_MODIFIER},
		{"1\t\n", 182, CH_TTL_MODIFIER},    // ligne TTL d'une autre forme : remplacée
		{"0\t\n", 182, CH_TTL_MODIFIER},    // pas de ligne TTL : posée
		{"0\t\n", 0, CH_TTL_GARDER},        // aucune voulue, aucune là
		{"1\t182\n", 0, CH_TTL_RETIRER},    // aucune voulue : retirée
		{"1\t\n", 0, CH_TTL_RETIRER},
		{"1\t36500\n", 36500, CH_TTL_GARDER},
	};
	for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
		a = CH_TTL_RETIRER;
		VERIFIE(ch_ttl_comparer(cas[k].reponse, strlen(cas[k].reponse), cas[k].ttl, &a));
		VERIFIE_ENTIERS(a, cas[k].attendu);
	}
	// Mal formées, ou réglage hors des bornes : rien n'est fait.
	const char *mauvaises[] = {"Ok.\n", "2\t182\n", "1 182\n", "1\t18a\n", "1\t182\n1\t182\n",
				   "0\t182\n", "1\t99999999999999999999\n", "1\n", "\n", "1\t182\r\n"};
	for (size_t k = 0; k < sizeof mauvaises / sizeof mauvaises[0]; k++) {
		a = CH_TTL_RETIRER;
		VERIFIE(!ch_ttl_comparer(mauvaises[k], strlen(mauvaises[k]), 182, &a));
		VERIFIE_ENTIERS(a, CH_TTL_GARDER);
	}
	VERIFIE(!ch_ttl_comparer("1\t182\n", 6, -1, &a));
	VERIFIE(!ch_ttl_comparer("1\t182\n", 6, 36501, &a));

	char d[256];
	VERIFIE(ch_sql_ttl("caster", "evenements", 90, d, sizeof d));
	VERIFIE_CHAINES(d, "ALTER TABLE `caster`.`evenements` MODIFY TTL toDateTime(heure) + INTERVAL 90 DAY DELETE");
	VERIFIE(ch_sql_ttl("caster", "evenements", 0, d, sizeof d));
	VERIFIE_CHAINES(d, "ALTER TABLE `caster`.`evenements` REMOVE TTL");
	VERIFIE(!ch_sql_ttl("caster", "evenements", -1, d, sizeof d));
	VERIFIE(!ch_sql_ttl("caster", "evenements", 36501, d, sizeof d));
	VERIFIE(!ch_sql_ttl("caster", "e;DROP", 30, d, sizeof d));
	VERIFIE(!ch_sql_ttl("caster", "evenements", 90, d, 40));
}

// Ligne JSONEachRow d'un événement du contrat : `brut` d'abord (guillemets échappés), puis les champs.
[[nodiscard]] static size_t ligne_evt(char *s, size_t taille, const char *instance, unsigned int seq)
{
	char e[256];
	int l = snprintf(e, sizeof e, "{\"v\":1,\"type\":\"acces.refus\",\"caster\":\"c\",\"instance\":\"%s\",\"seq\":%u}",
			 instance, seq);
	size_t m = 0;
	if (l <= 0 || !ch_ligne(e, (size_t)l, s, taille, &m)) {
		return 0;
	}
	return m;
}

static void essai_jeton(void)
{
	static const char I[] = "0123456789abcdef";
	char lot[2048];
	size_t n = 0;
	for (unsigned int s = 41; s <= 45; s++) {
		n += ligne_evt(lot + n, sizeof lot - n, I, s);
	}
	char j[CH_JETON_MAX + 1];
	VERIFIE(ch_lot_jeton(lot, n, j, sizeof j));
	VERIFIE_CHAINES(j, "0123456789abcdef-41-45");
	// Un seul événement : premier et dernier confondus.
	size_t m = ligne_evt(lot, sizeof lot, I, 7);
	VERIFIE(ch_lot_jeton(lot, m, j, sizeof j));
	VERIFIE_CHAINES(j, "0123456789abcdef-7-7");
	// Refus : tampon trop petit, champs absents, instance mal formée, deux instances.
	VERIFIE(!ch_lot_jeton(lot, m, j, 10));
	static const char SANS[] = "{\"brut\":\"{\\\"instance\\\":\\\"0123456789abcdef\\\",\\\"seq\\\":3}\"}\n";
	VERIFIE(!ch_lot_jeton(SANS, sizeof SANS - 1, j, sizeof j)); // seulement dans `brut`
	m = ligne_evt(lot, sizeof lot, "0123456789ABCDEF", 7);
	VERIFIE(!ch_lot_jeton(lot, m, j, sizeof j));
	m = ligne_evt(lot, sizeof lot, I, 1);
	m += ligne_evt(lot + m, sizeof lot - m, "fedcba9876543210", 2);
	VERIFIE(!ch_lot_jeton(lot, m, j, sizeof j));
	VERIFIE(!ch_lot_jeton(lot, m - 1, j, sizeof j)); // sans saut de ligne final
	VERIFIE(!ch_lot_jeton("", 0, j, sizeof j));
}

static void essai_menage(void)
{
	struct ch_partition p[CH_JETER_MAX];
	size_t nb;
	uint64_t total;
	uint64_t apres;
	// 3,5 Mo dont 2 Mo aujourd'hui ; plafond 1 Mio : les trois jours anciens partent, jamais
	// aujourd'hui (le total reste au-dessus du plafond).
	static const char R1[] = "20261201\t600000\n20261130\t600000\n20261202\t300000\n20261204\t2000000\n";
	VERIFIE(ch_menage_choisir(R1, sizeof R1 - 1, 1 << 20, 20261204, p, CH_JETER_MAX, &nb, &total, &apres));
	VERIFIE_ENTIERS(nb, 3);
	VERIFIE_ENTIERS(total, 3500000);
	VERIFIE_ENTIERS(apres, 2000000);
	if (nb == 3) {
		VERIFIE_CHAINES(p[0].id, "20261130");
		VERIFIE_CHAINES(p[1].id, "20261201");
		VERIFIE_CHAINES(p[2].id, "20261202");
	}
	// Plafond 3 000 000 : un seul jour suffit (le plus ancien).
	VERIFIE(ch_menage_choisir(R1, sizeof R1 - 1, 3000000, 20261204, p, CH_JETER_MAX, &nb, &total, &apres));
	VERIFIE(nb == 1 && strcmp(p[0].id, "20261130") == 0 && apres == 2900000);
	// Sous le plafond : rien.
	VERIFIE(ch_menage_choisir(R1, sizeof R1 - 1, 4000000, 20261204, p, CH_JETER_MAX, &nb, &total, &apres));
	VERIFIE_ENTIERS(nb, 0);
	// `max` choix au plus.
	VERIFIE(ch_menage_choisir(R1, sizeof R1 - 1, 0, 20261204, p, 2, &nb, &total, &apres));
	VERIFIE_ENTIERS(nb, 2);
	// La plus récente est gardée même si elle est d'hier (horloge du serveur en retard).
	static const char R2[] = "20261201\t500\n20261203\t500\n";
	VERIFIE(ch_menage_choisir(R2, sizeof R2 - 1, 0, 20261204, p, CH_JETER_MAX, &nb, &total, &apres));
	VERIFIE(nb == 1 && strcmp(p[0].id, "20261201") == 0);
	// Partitions qui ne sont pas des jours (table d'avant, mois) : jamais jetées.
	static const char R3[] = "202611\t9000\nall\t9000\n20261204\t1\n";
	VERIFIE(ch_menage_choisir(R3, sizeof R3 - 1, 0, 20261205, p, CH_JETER_MAX, &nb, &total, &apres));
	VERIFIE_ENTIERS(nb, 0);
	VERIFIE_ENTIERS(total, 18001);
	// Réponse vide, sans saut de ligne final : acceptées.
	VERIFIE(ch_menage_choisir("", 0, 0, 20261204, p, CH_JETER_MAX, &nb, &total, &apres) && nb == 0);
	static const char R4[] = "20261201\t5\n20261202\t5";
	VERIFIE(ch_menage_choisir(R4, sizeof R4 - 1, 0, 20261204, p, CH_JETER_MAX, &nb, &total, &apres) && nb == 1);
	// Mal formées : rien n'est jeté.
	const char *mauvaises[] = {"20261201 5\n", "20261201\t\n", "20261201\t5x\n", "2026'1201\t5\n",
				   "\t5\n", "20261201\t99999999999999999999\n",
				   "20261201\t18446744073709551615\n20261202\t1\n", "20261201\t1\n20261201\t1\n"};
	for (size_t k = 0; k < sizeof mauvaises / sizeof mauvaises[0]; k++) {
		VERIFIE(!ch_menage_choisir(mauvaises[k], strlen(mauvaises[k]), 0, 20261204, p, CH_JETER_MAX, &nb, &total,
					   &apres));
		VERIFIE_ENTIERS(nb, 0);
	}
	// Textes SQL.
	char *s = ch_sql_parts("caster", "evenements");
	VERIFIE(s != nullptr);
	if (s != nullptr) {
		VERIFIE_CHAINES(s, "SELECT partition_id, sum(bytes_on_disk) FROM system.parts WHERE active AND "
				   "database = 'caster' AND table = 'evenements' GROUP BY partition_id ORDER BY "
				   "partition_id FORMAT TabSeparated");
		free(s);
	}
	VERIFIE(ch_sql_parts("a'b", "t") == nullptr);
	char d[256];
	VERIFIE(ch_sql_jeter("caster", "evenements", "20261130", d, sizeof d));
	VERIFIE_CHAINES(d, "ALTER TABLE `caster`.`evenements` DROP PARTITION ID '20261130'");
	VERIFIE(!ch_sql_jeter("caster", "evenements", "2026'", d, sizeof d));
	VERIFIE(!ch_sql_jeter("caster", "evenements", "", d, sizeof d));
	VERIFIE(!ch_sql_jeter("caster", "evenements", "20261130", d, 20));
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_url);
	ESSAI(essai_noms);
	ESSAI(essai_mot_de_passe);
	ESSAI(essai_echappements);
	ESSAI(essai_ligne);
	ESSAI(essai_file_et_lots);
	ESSAI(essai_sql);
	ESSAI(essai_ttl);
	ESSAI(essai_jeton);
	ESSAI(essai_menage);
	return harnais_bilan();
}
