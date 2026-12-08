// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du module des événements (docs/contrats/evenements.md) : vecteurs du contrat (§ 6),
// forme JSON et ordre des champs, raisons fermées, bornes, dates et âge de la clé, fichier des
// clés (texte, droits, création), prise Unix (connexion, envoi, prise absente, pleine, fermée,
// dossier aux mauvais droits, programme d'en face d'un autre utilisateur quand l'essai tourne
// en root). Clés d'essai visiblement factices (0x11…, 0x22…).

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "evt/evt.h"
#include "evt/prise.h"
#include "harnais.h"

static const char EXEMPLE[] =
	"{\"v\":1,\"type\":\"rover.connect\",\"caster\":\"essai\",\"instance\":\"0123456789abcdef\",\"seq\":42,"
	"\"heure\":\"2026-12-01T10:00:00.123Z\",\"source_module\":\"ntrip\",\"reason_code\":\"rover_abonne\","
	"\"connexion\":7,\"montage\":\"BASE1\",\"protocole\":\"ntrip2\","
	"\"adresse\":\"7db054c4a216821261558fe529298e5d33a8d3d5e54d420de5d3d52d8bd79521\","
	"\"compte\":\"74e3e2b66c5afc1e25acd7623561b738233bf21c1c7df9102deb0240ed32acd3\",\"cle\":\"20261201\","
	"\"preuve\":\"a2013d471d48a1bcbcf5793441fb8440543c7eabd904d142a7bd66bdb241453a\"}";

static void contexte_essai(struct evt_contexte *x)
{
	*x = (struct evt_contexte){};
	snprintf(x->caster, sizeof x->caster, "essai");
	snprintf(x->instance, sizeof x->instance, "0123456789abcdef");
	memset(x->cles.pseudonymes, 0x11, EVT_CLE_OCTETS);
	memset(x->cles.preuve, 0x22, EVT_CLE_OCTETS);
	memcpy(x->cles.date, "20261201", 9);
}

[[nodiscard]] static struct adresse ip(const char *t)
{
	struct adresse a = {};
	if (!adresse_lire(t, &a)) {
		ECHEC("adresse d'essai illisible");
	}
	return a;
}

static void essai_vecteurs(void)
{
	struct evt_contexte x;
	contexte_essai(&x);
	char h[EVT_HEX + 1];
	char t[ADRESSE_TEXTE_MAX];
	struct adresse a = ip("192.0.2.10");
	evt_adresse_texte(&a, t, sizeof t);
	VERIFIE_CHAINES(t, "192.0.2.10");
	evt_empreinte(&x.cles, "adresse", t, strlen(t), h);
	VERIFIE_CHAINES(h, "7db054c4a216821261558fe529298e5d33a8d3d5e54d420de5d3d52d8bd79521");
	a = ip("2001:0db8:0:0::1");
	evt_adresse_texte(&a, t, sizeof t);
	VERIFIE_CHAINES(t, "2001:db8::1");
	evt_empreinte(&x.cles, "adresse", t, strlen(t), h);
	VERIFIE_CHAINES(h, "c170b4e56f03f1040a670ca8d856e3dc0541bf20f6120a574c3a6c153154dd75");
	evt_empreinte(&x.cles, "compte", "alice", 5, h);
	VERIFIE_CHAINES(h, "74e3e2b66c5afc1e25acd7623561b738233bf21c1c7df9102deb0240ed32acd3");
	// IPv4 vue en IPv6 : même texte, donc même empreinte que l'IPv4.
	a = ip("::ffff:192.0.2.10");
	evt_adresse_texte(&a, t, sizeof t);
	VERIFIE_CHAINES(t, "192.0.2.10");
	// HMAC préparé une fois (chemin du service) : mêmes empreintes, appels répétés compris.
	struct evt_hmac hm;
	VERIFIE(evt_hmac_preparer(&hm, &x.cles));
	for (int k = 0; k < 3; k++) {
		evt_empreinte_preparee(&hm, "adresse", "192.0.2.10", 10, h);
		VERIFIE_CHAINES(h, "7db054c4a216821261558fe529298e5d33a8d3d5e54d420de5d3d52d8bd79521");
		evt_empreinte_preparee(&hm, "compte", "alice", 5, h);
		VERIFIE_CHAINES(h, "74e3e2b66c5afc1e25acd7623561b738233bf21c1c7df9102deb0240ed32acd3");
	}
	evt_hmac_liberer(&hm);
	// Étiquettes séparées : « adresse » et « compte » ne donnent pas la même empreinte.
	char h2[EVT_HEX + 1];
	evt_empreinte(&x.cles, "adresse", "alice", 5, h2);
	VERIFIE(strcmp(h, h2) != 0);
}

static void essai_exemple(void)
{
	struct evt_contexte x;
	contexte_essai(&x);
	x.seq = 41;
	char a[EVT_HEX + 1];
	char k[EVT_HEX + 1];
	evt_empreinte(&x.cles, "adresse", "192.0.2.10", 10, a);
	evt_empreinte(&x.cles, "compte", "alice", 5, k);
	struct evt e;
	evt_preparer(&e, EVT_ROVER_CONNECT, EVT_MOD_NTRIP, "rover_abonne");
	// Remplis dans le désordre : l'ordre écrit est celui du contrat.
	e.compte = k;
	e.adresse = a;
	e.protocole = "ntrip2";
	e.montage = "BASE1";
	e.connexion = 7;
	char m[EVT_TAILLE_MAX];
	size_t n;
	VERIFIE(evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, sizeof m, &n));
	VERIFIE_ENTIERS(n, strlen(EXEMPLE));
	VERIFIE(n == strlen(EXEMPLE) && memcmp(m, EXEMPLE, n) == 0);
	VERIFIE_ENTIERS(x.seq, 42);
}

// Position de `"nom":` dans le message (ou -1).
[[nodiscard]] static long position(const char *m, const char *nom)
{
	char motif[64];
	snprintf(motif, sizeof motif, "\"%s\":", nom);
	const char *p = strstr(m, motif);
	return p != nullptr ? (long)(p - m) : -1;
}

static void essai_ordre_et_bornes(void)
{
	struct evt_contexte x;
	contexte_essai(&x);
	char hex[EVT_HEX + 1];
	memset(hex, 'f', EVT_HEX);
	hex[EVT_HEX] = '\0';
	// Pire cas : tous les champs, montage de 300 octets tous échappés (coupé à 128 octets).
	char montage[301];
	memset(montage, 0xff, 300);
	montage[300] = '\0';
	struct evt e;
	evt_preparer(&e, EVT_ROVER_DISCONNECT, EVT_MOD_NTRIP, "retard");
	e.connexion = (INT64_C(1) << 53) - 1;
	e.role = "rover";
	e.montage = montage;
	e.protocole = "ntrip2";
	e.chunked = 1;
	e.adresse = hex;
	e.compte = hex;
	e.duree_ms = e.octets_recus = e.octets_envoyes = e.rovers_coupes = e.connexion;
	e.duree_s = e.echecs = e.revision = e.jetes = e.connexion;
	e.fin = "2026-12-01T10:00:00.123Z";
	const char *gardes[] = {"sourcetable", "source.auth", "host.auth", "blocklist", "rover_auth"};
	for (size_t k = 0; k < 5; k++) {
		e.fichiers_gardes[k] = gardes[k];
	}
	e.nb_fichiers_gardes = 5;
	e.montages_ajoutes = e.montages_retires = e.nombre = e.connexion;
	e.periode = "2026-12-01T10:00:00.000Z";
	e.resolution = 2;
	e.lat = "-33.86";
	e.lon = "-70.76";
	e.statut = 401;
	e.crochet = "filtre_rtcm";
	e.cause = "plafond_instructions";
	e.revision_hub = e.connexion;
	char m[EVT_TAILLE_MAX + 1];
	size_t n;
	VERIFIE(evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, EVT_TAILLE_MAX, &n));
	VERIFIE(n <= EVT_TAILLE_MAX);
	m[n] = '\0';
	static const char *const ORDRE[] = {
		"v",	       "type",		 "caster",	    "instance",	    "seq",	      "heure",
		"source_module", "reason_code",	 "connexion",	    "role",	    "montage",	      "protocole",
		"chunked",     "adresse",	 "compte",	    "duree_ms",	    "octets_recus",   "octets_envoyes",
		"rovers_coupes", "duree_s",	 "echecs",	    "fin",	    "revision",	      "jetes",
		"fichiers_gardes", "montages_ajoutes", "montages_retires", "periode", "resolution", "lat",
		"lon",	       "nombre",	 "statut",	    "crochet",	    "cause",	      "revision_hub", "cle",
		"preuve"};
	long avant = -1;
	for (size_t k = 0; k < sizeof ORDRE / sizeof ORDRE[0]; k++) {
		long p = position(m, ORDRE[k]);
		VERIFIE(p > avant);
		avant = p;
	}
	// Montage coupé à 128 octets, chacun écrit ÿ : JSON tout ASCII.
	const char *p = strstr(m, "\"montage\":\"");
	VERIFIE(p != nullptr);
	if (p != nullptr) {
		p += strlen("\"montage\":\"");
		const char *f = strchr(p, '"');
		VERIFIE(f != nullptr && f - p == (ptrdiff_t)128 * 6);
	}
	for (size_t k = 0; k < n; k++) {
		VERIFIE((unsigned char)m[k] >= 0x20 && (unsigned char)m[k] < 0x7f);
	}
	// Trop petit : refusé, sans écrire au-delà.
	VERIFIE(!evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, 100, &n));
	VERIFIE_ENTIERS(n, 0);
}

static void essai_echappement(void)
{
	struct evt_contexte x;
	contexte_essai(&x);
	struct evt e;
	evt_preparer(&e, EVT_ACCES_REFUS, EVT_MOD_ACCES, "montage_pris");
	e.role = "source";
	e.montage = "A\"B\\C\r\n\x01\x7f";
	char m[EVT_TAILLE_MAX + 1];
	size_t n;
	VERIFIE(evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, EVT_TAILLE_MAX, &n));
	m[n] = '\0';
	VERIFIE(strstr(m, "\"montage\":\"A\\u0022B\\u005cC\\u000d\\u000a\\u0001\\u007f\"") != nullptr);
}

static void essai_refus_et_seq(void)
{
	struct evt_contexte x;
	contexte_essai(&x);
	char m[EVT_TAILLE_MAX];
	size_t n;
	struct evt e;
	// Raison hors liste du type : refusé, mais le numéro est pris (trou visible).
	evt_preparer(&e, EVT_SOURCE_UP, EVT_MOD_NTRIP, "rover_abonne");
	VERIFIE(!evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, sizeof m, &n));
	VERIFIE_ENTIERS(x.seq, 1);
	evt_preparer(&e, EVT_SOURCE_UP, EVT_MOD_NTRIP, "source_acceptee");
	e.adresse = "127.0.0.1"; // jamais une adresse en clair : seulement 64 chiffres hexadécimaux
	VERIFIE(!evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, sizeof m, &n));
	evt_preparer(&e, EVT_SOURCE_UP, EVT_MOD_NTRIP, "source_acceptee");
	e.connexion = INT64_C(1) << 53; // au-delà de 2^53 - 1
	VERIFIE(!evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, sizeof m, &n));
	evt_preparer(&e, EVT_SOURCE_UP, EVT_MOD_NTRIP, "source_acceptee");
	VERIFIE(!evt_ecrire(&x, &e, "mauvaise heure", m, sizeof m, &n));
	VERIFIE(evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, sizeof m, &n));
	VERIFIE_ENTIERS(x.seq, 5);
	snprintf(x.caster, sizeof x.caster, "Majuscule");
	VERIFIE(!evt_ecrire(&x, &e, "2026-12-01T10:00:00.123Z", m, sizeof m, &n));
}

static void essai_raisons(void)
{
	// Listes du contrat (§ 4), type par type.
	static const struct {
		enum evt_type t;
		const char *r;
	} ADMISES[] = {
		{EVT_SOURCE_UP, "source_acceptee"},       {EVT_SOURCE_DOWN, "fin_lue"},
		{EVT_SOURCE_DOWN, "erreur_connexion"},     {EVT_SOURCE_DOWN, "delai_lecture"},
		{EVT_SOURCE_DOWN, "chunked_illisible"},    {EVT_SOURCE_DOWN, "memoire"},
		{EVT_SOURCE_DOWN, "arret"},               {EVT_SOURCE_DOWN, "autre"},
		{EVT_SOURCE_DOWN, "coupure_admin"},       {EVT_ROVER_DISCONNECT, "coupure_admin"},
		{EVT_SOURCE_DOWN, "adresse_bloquee"},     {EVT_ROVER_DISCONNECT, "adresse_bloquee"},
		{EVT_ROVER_CONNECT, "rover_abonne"},      {EVT_ROVER_DISCONNECT, "fin_lue"},
		{EVT_ROVER_DISCONNECT, "erreur_connexion"}, {EVT_ROVER_DISCONNECT, "inactif"},
		{EVT_ROVER_DISCONNECT, "retard"},         {EVT_ROVER_DISCONNECT, "source_partie"},
		{EVT_ROVER_DISCONNECT, "plus_autorise"},  {EVT_ROVER_DISCONNECT, "gga_trop_longue"},
		{EVT_ROVER_DISCONNECT, "memoire"},        {EVT_ROVER_DISCONNECT, "arret"},
		{EVT_ROVER_DISCONNECT, "autre"},          {EVT_ACCES_REFUS, "sans_identifiants"},
		{EVT_ACCES_REFUS, "authorization_illisible"}, {EVT_ACCES_REFUS, "mot_de_passe_faux"},
		{EVT_ACCES_REFUS, "compte_desactive"},    {EVT_ACCES_REFUS, "sans_droit"},
		{EVT_ACCES_REFUS, "plafond_sessions"},    {EVT_ACCES_REFUS, "montage_pris"},
		{EVT_ACCES_REFUS, "quota_adresse"},       {EVT_ACCES_BAN, "echecs_repetes"},
		{EVT_ACCES_UNBAN, "fin_duree"},           {EVT_ACCES_UNBAN, "reglage"},
		{EVT_CONFIG_REVISION, "prise_connectee"}, {EVT_CONFIG_REVISION, "rechargement"},
		{EVT_CONFIG_REVISION, "rechargement_partiel"}, {EVT_CONFIG_REVISION, "rechargement_refuse"},
		{EVT_ALERTE, "max_clients"},              {EVT_ALERTE, "table_bans_pleine"},
		{EVT_ALERTE, "descripteurs"},             {EVT_ALERTE, "memoire"},
		{EVT_ALERTE, "cle_changee"},		  {EVT_ALERTE, "tls_poignee"},
		{EVT_ROVERS_TOTAUX, "totaux_periode"},
		{EVT_ROVER_BASCULE, "base_plus_proche"},	  {EVT_ROVER_BASCULE, "base_ecartee"},
		{EVT_ROVER_BASCULE, "vbs"},		  {EVT_ROVER_BASCULE, "vbs_repli"},
		{EVT_ROVER_BASCULE, "vbs_sortie"},
	};
	for (size_t k = 0; k < sizeof ADMISES / sizeof ADMISES[0]; k++) {
		VERIFIE(evt_raison_admise(ADMISES[k].t, ADMISES[k].r));
	}
	VERIFIE(!evt_raison_admise(EVT_SOURCE_UP, "fin_lue"));
	VERIFIE(!evt_raison_admise(EVT_ALERTE, ""));
	VERIFIE(!evt_raison_admise(EVT_NB_TYPES, "fin_lue"));
	// Relais amont (docs/extensions/relais-amont.md § 5).
	VERIFIE(evt_raison_admise(EVT_RELAIS_REFUS, "statut_refuse"));
	VERIFIE(evt_raison_admise(EVT_RELAIS_REFUS, "montage_inconnu"));
	VERIFIE(evt_raison_admise(EVT_RELAIS_REFUS, "reponse_illisible"));
	VERIFIE(!evt_raison_admise(EVT_RELAIS_REFUS, "autre"));
	VERIFIE(evt_raison_admise(EVT_SOURCE_UP, "relais_connecte"));
	VERIFIE(evt_raison_admise(EVT_SOURCE_DOWN, "relais_retire"));
	VERIFIE_CHAINES(evt_nom_type(EVT_RELAIS_REFUS), "relais.refus");
	VERIFIE(!evt_raison_admise(EVT_ALERTE, nullptr));
	VERIFIE_CHAINES(evt_nom_type(EVT_CONFIG_REVISION), "config.revision");
	VERIFIE(evt_nom_type(EVT_NB_TYPES) == nullptr);
	// Modules WebAssembly (modules-externes.md § 4) : deux types, module « wasm », mêmes raisons.
	VERIFIE_CHAINES(evt_nom_type(EVT_WASM_REGLE), "wasm.regle");
	VERIFIE_CHAINES(evt_nom_type(EVT_WASM_FILTRE), "wasm.filtre");
	VERIFIE_CHAINES(evt_nom_module(EVT_MOD_WASM), "wasm");
	static const char *const WASM[] = {"piege", "plafond_instructions", "sortie_refusee", "entree_trop_longue",
					   "module_absent", "memoire"};
	for (size_t k = 0; k < sizeof WASM / sizeof WASM[0]; k++) {
		VERIFIE(evt_raison_admise(EVT_WASM_REGLE, WASM[k]));
		VERIFIE(evt_raison_admise(EVT_WASM_FILTRE, WASM[k]));
	}
	VERIFIE(!evt_raison_admise(EVT_WASM_REGLE, "autre"));
	VERIFIE(evt_raison_admise(EVT_ACCES_REFUS, "regle_wasm"));
	VERIFIE(evt_raison_admise(EVT_ALERTE, "wasm_erreurs"));
	VERIFIE(evt_raison_admise(EVT_ALERTE, "wasm_mis_de_cote"));
	VERIFIE(evt_raison_admise(EVT_WASM_REGLE, "mis_de_cote"));
	VERIFIE(evt_raison_admise(EVT_WASM_FILTRE, "mis_de_cote"));
}

static void essai_noms(void)
{
	VERIFIE(evt_nom_valide("essai"));
	VERIFIE(evt_nom_valide("crtk_1-a"));
	VERIFIE(evt_nom_valide("abcdefghijklmnopqrstuvwxyz012345"));   // 32
	VERIFIE(!evt_nom_valide("abcdefghijklmnopqrstuvwxyz0123456")); // 33
	VERIFIE(!evt_nom_valide(""));
	VERIFIE(!evt_nom_valide("a.b"));
	VERIFIE(!evt_nom_valide("a*"));
	VERIFIE(!evt_nom_valide("A"));
	VERIFIE(!evt_nom_valide(nullptr));
}

static void essai_dates(void)
{
	int64_t j = -1;
	VERIFIE(evt_jours("19700101", &j) && j == 0);
	VERIFIE(evt_jours("20261201", &j) && j == 20788);
	VERIFIE(evt_jours("20240229", &j));
	VERIFIE(evt_jours("20000229", &j));
	VERIFIE(!evt_jours("19000229", &j));
	VERIFIE(!evt_jours("20230229", &j));
	VERIFIE(!evt_jours("20261301", &j));
	VERIFIE(!evt_jours("20261200", &j));
	VERIFIE(!evt_jours("20260431", &j));
	VERIFIE(!evt_jours("19691231", &j));
	VERIFIE(!evt_jours("2026120", &j));
	VERIFIE(!evt_jours("2026-12-", &j));
	char d[9];
	for (int64_t k = 0; k < 2932897; k += 997) {
		evt_date(k, d);
		VERIFIE(evt_jours(d, &j) && j == k);
	}
	evt_date(2932896, d);
	VERIFIE_CHAINES(d, "99991231");
	evt_date(20788, d);
	VERIFIE_CHAINES(d, "20261201");
	// Âge de la clé : 181 jours non, 182 oui ; date future ou illisible : jamais.
	VERIFIE(!evt_cle_a_changer("20261201", 20788 + 181));
	VERIFIE(evt_cle_a_changer("20261201", 20788 + 182));
	VERIFIE(!evt_cle_a_changer("20261201", 20788 - 1));
	VERIFIE(!evt_cle_a_changer("2026xx01", 30000));
	char h[EVT_HEURE_TAILLE];
	evt_heure(0, h);
	VERIFIE_ENTIERS(strlen(h), EVT_HEURE_TAILLE - 1);
	VERIFIE(h[4] == '-' && h[10] == 'T' && h[19] == '.' && h[23] == 'Z');
}

static const char CLES_ESSAI[] =
	"caster-evt-1 20261201 1111111111111111111111111111111111111111111111111111111111111111 "
	"2222222222222222222222222222222222222222222222222222222222222222\n";

static void essai_cles_texte(void)
{
	struct evt_cles c;
	struct erreur err;
	VERIFIE(evt_cles_lire_texte(CLES_ESSAI, strlen(CLES_ESSAI), &c, &err));
	VERIFIE_CHAINES(c.date, "20261201");
	VERIFIE(c.pseudonymes[0] == 0x11 && c.pseudonymes[31] == 0x11 && c.preuve[0] == 0x22 && c.preuve[31] == 0x22);
	char t[sizeof CLES_ESSAI + 8];
	// Sans fin de ligne, avec un octet de plus, avec \r\n : refusés (une seule forme admise).
	VERIFIE(!evt_cles_lire_texte(CLES_ESSAI, strlen(CLES_ESSAI) - 1, &c, &err));
	VERIFIE(erreur_presente(&err));
	snprintf(t, sizeof t, "%sx", CLES_ESSAI);
	VERIFIE(!evt_cles_lire_texte(t, strlen(t), &c, &err));
	snprintf(t, sizeof t, "%s", CLES_ESSAI);
	t[strlen(t) - 1] = '\r';
	VERIFIE(!evt_cles_lire_texte(t, strlen(t), &c, &err));
	// Majuscules, en-tête, date, séparateur.
	snprintf(t, sizeof t, "%s", CLES_ESSAI);
	t[30] = 'A';
	VERIFIE(!evt_cles_lire_texte(t, strlen(t), &c, &err));
	VERIFIE(c.pseudonymes[0] == 0 && c.date[0] == '\0'); // effacé après un refus
	snprintf(t, sizeof t, "%s", CLES_ESSAI);
	t[11] = '2';
	VERIFIE(!evt_cles_lire_texte(t, strlen(t), &c, &err));
	snprintf(t, sizeof t, "%s", CLES_ESSAI);
	t[17] = '1'; // mois 13 : « 20261301 »
	t[18] = '3';
	VERIFIE(!evt_cles_lire_texte(t, strlen(t), &c, &err));
	snprintf(t, sizeof t, "%s", CLES_ESSAI);
	t[21] = '\t';
	VERIFIE(!evt_cles_lire_texte(t, strlen(t), &c, &err));
	// Le message ne recopie jamais le contenu.
	VERIFIE(strstr(err.texte, "1111") == nullptr);
	VERIFIE(!evt_cles_lire_texte("", 0, &c, &err));
}

static char dossier[64];

static void chemin_essai(char *sortie, size_t n, const char *nom)
{
	int l = snprintf(sortie, n, "%s/%s", dossier, nom);
	bool entier = l >= 0 && (size_t)l < n;
	VERIFIE(entier); // chemin d'essai entier
	if (!entier) {
		sortie[0] = '\0';
	}
}

static void essai_cles_fichier(void)
{
	char f[512];
	chemin_essai(f, sizeof f, "cles");
	struct evt_cles c;
	struct evt_cles d;
	struct erreur err;
	bool absent = false;
	(void)unlink(f);
	VERIFIE(!evt_cles_lire(f, &c, &absent, &err));
	VERIFIE(absent);
	VERIFIE(evt_cles_creer(f, "20261201", &c, &err));
	VERIFIE(!erreur_presente(&err)); // dossier synchronisé : aucune remarque
	struct stat st;
	VERIFIE(stat(f, &st) == 0 && (st.st_mode & 0777) == 0600 && st.st_uid == geteuid() && st.st_size == 152);
	VERIFIE(evt_cles_lire(f, &d, &absent, &err));
	VERIFIE(!absent);
	VERIFIE(memcmp(&c, &d, sizeof c) == 0);
	VERIFIE(memcmp(c.pseudonymes, c.preuve, EVT_CLE_OCTETS) != 0); // deux clés indépendantes
	// Une seconde création remplace : autres clés.
	VERIFIE(evt_cles_creer(f, "20270601", &d, &err));
	VERIFIE(memcmp(c.pseudonymes, d.pseudonymes, EVT_CLE_OCTETS) != 0);
	VERIFIE_CHAINES(d.date, "20270601");
	char tmp[600];
	snprintf(tmp, sizeof tmp, "%s.tmp", f);
	VERIFIE(access(tmp, F_OK) != 0); // aucun fichier temporaire laissé
	// Droits trop larges : refusé.
	VERIFIE(chmod(f, 0640) == 0);
	VERIFIE(!evt_cles_lire(f, &c, &absent, &err));
	VERIFIE(!absent && strstr(err.texte, "droits") != nullptr);
	VERIFIE(chmod(f, 0600) == 0);
	// Lien symbolique : refusé (O_NOFOLLOW).
	char lien[512];
	chemin_essai(lien, sizeof lien, "lien");
	(void)unlink(lien);
	VERIFIE(symlink(f, lien) == 0);
	VERIFIE(!evt_cles_lire(lien, &c, &absent, &err));
	VERIFIE(unlink(lien) == 0);
	// Dossier, fichier trop gros : refusés.
	VERIFIE(!evt_cles_lire(dossier, &c, &absent, &err));
	char gros[512];
	chemin_essai(gros, sizeof gros, "gros");
	int fd = open(gros, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	VERIFIE(fd >= 0);
	if (fd >= 0) {
		char z[300] = {};
		VERIFIE(write(fd, z, sizeof z) == (ssize_t)sizeof z);
		close(fd);
	}
	VERIFIE(!evt_cles_lire(gros, &c, &absent, &err));
	VERIFIE(unlink(gros) == 0);
	// Date illisible, dossier absent : création refusée.
	VERIFIE(!evt_cles_creer(f, "2026", &c, &err));
	VERIFIE(!evt_cles_creer("/inexistant-caster-essai/cles", "20261201", &c, &err));
	VERIFIE(unlink(f) == 0);
	evt_cles_effacer(&c);
	evt_cles_effacer(&d);
}

// Écoute SOCK_SEQPACKET de l'essai dans `chemin`.
[[nodiscard]] static int ecouter(const char *chemin)
{
	(void)unlink(chemin);
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	bool court = strlen(chemin) < sizeof a.sun_path;
	VERIFIE(court); // chemin d'essai assez court pour une prise Unix
	if (!court) {
		return -1;
	}
	memcpy(a.sun_path, chemin, strlen(chemin) + 1);
	int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	bool ok = fd >= 0 && bind(fd, (const struct sockaddr *)&a, sizeof a) == 0 && listen(fd, 4) == 0;
	VERIFIE(ok); // écoute de l'essai
	if (!ok) {
		if (fd >= 0) {
			close(fd);
		}
		return -1;
	}
	return fd;
}

static void essai_prise(void)
{
	char p[100];
	chemin_essai(p, sizeof p, "prise");
	struct evt_prise pr;
	VERIFIE(!evt_prise_init(&pr, ""));
	char long_[200];
	memset(long_, 'a', sizeof long_ - 1);
	long_[sizeof long_ - 1] = '\0';
	VERIFIE(!evt_prise_init(&pr, long_));
	VERIFIE(evt_prise_init(&pr, p));
	// Prise absente : rien n'attend, l'événement est jeté et compté.
	(void)unlink(p);
	VERIFIE(!evt_prise_essayer(&pr, 1));
	VERIFIE(!evt_prise_connectee(&pr));
	VERIFIE(!evt_prise_envoyer(&pr, "x", 1));
	VERIFIE_ENTIERS(pr.jetes, 1);
	VERIFIE_ENTIERS(pr.jetes_raison[EVT_JET_NON_CONNECTEE], 1);
	VERIFIE_ENTIERS(evt_prise_en_attente(&pr), 0); // pas connectée
	// Jetés avant la prise : leur raison, une raison hors liste comptée « invalide ».
	evt_prise_jeter(&pr, EVT_JET_MEMOIRE);
	evt_prise_jeter(&pr, EVT_JET_INVALIDE);
	evt_prise_jeter(&pr, EVT_JETS);
	VERIFIE_ENTIERS(pr.jetes_raison[EVT_JET_MEMOIRE], 1);
	VERIFIE_ENTIERS(pr.jetes_raison[EVT_JET_INVALIDE], 2);
	VERIFIE_ENTIERS(pr.jetes_total, 4);
	int l = ecouter(p);
	if (l < 0) {
		return;
	}
	VERIFIE(evt_prise_essayer(&pr, 2));
	VERIFIE(evt_prise_connectee(&pr));
	VERIFIE(!evt_prise_essayer(&pr, 3)); // déjà connectée
	int s = accept(l, nullptr, nullptr);
	VERIFIE(s >= 0);
	if (s < 0) {
		close(l);
		return;
	}
	VERIFIE_ENTIERS(evt_prise_en_attente(&pr), 0); // connectée, rien en file
	VERIFIE(evt_prise_envoyer(&pr, "{\"a\":1}", 7));
	VERIFIE(evt_prise_envoyer(&pr, "{\"b\":22}", 8));
	VERIFIE(evt_prise_en_attente(&pr) >= 15); // pas encore lus : en file (comptés par le noyau)
	char r[64];
	// Un message par lecture, jamais collés.
	VERIFIE(recv(s, r, sizeof r, 0) == 7 && memcmp(r, "{\"a\":1}", 7) == 0);
	VERIFIE(recv(s, r, sizeof r, 0) == 8 && memcmp(r, "{\"b\":22}", 8) == 0);
	VERIFIE_ENTIERS(evt_prise_en_attente(&pr), 0); // lus : la file est vide
	evt_prise_remettre_jetes(&pr);
	VERIFIE_ENTIERS(pr.jetes, 0);
	// Pleine : l'envoi ne bloque pas, le message est jeté, la prise reste connectée.
	int petit = 4096;
	(void)setsockopt(s, SOL_SOCKET, SO_RCVBUF, &petit, sizeof petit);
	char gros[1500];
	memset(gros, 'g', sizeof gros);
	uint64_t ok = 0;
	for (int k = 0; k < 100000 && pr.jetes == 0; k++) {
		ok += evt_prise_envoyer(&pr, gros, sizeof gros);
	}
	VERIFIE(pr.jetes > 0);
	VERIFIE(ok > 0);
	VERIFIE(evt_prise_connectee(&pr));
	VERIFIE_ENTIERS(pr.jetes_raison[EVT_JET_PLEINE], pr.jetes);
	VERIFIE(evt_prise_en_attente(&pr) >= ok * sizeof gros); // la file pleine se voit
	uint64_t erreurs = pr.jetes_raison[EVT_JET_ERREUR];
	// Fermée en face : l'envoi suivant le voit, la prise est fermée, sans signal (MSG_NOSIGNAL).
	close(s);
	VERIFIE(!evt_prise_envoyer(&pr, "x", 1));
	VERIFIE(!evt_prise_connectee(&pr));
	VERIFIE_ENTIERS(pr.jetes_raison[EVT_JET_ERREUR], erreurs + 1);
	VERIFIE_ENTIERS(evt_prise_en_attente(&pr), 0);
	// Reconnexion.
	VERIFIE(evt_prise_essayer(&pr, 4));
	s = accept(l, nullptr, nullptr);
	VERIFIE(s >= 0);
	VERIFIE(evt_prise_envoyer(&pr, "y", 1));
	evt_prise_fermer(&pr);
	if (s >= 0) {
		close(s);
	}
	close(l);
	// Dossier aux droits trop larges : pas de connexion.
	VERIFIE(chmod(dossier, 0755) == 0);
	l = ecouter(p);
	VERIFIE(evt_prise_init(&pr, p));
	VERIFIE(!evt_prise_essayer(&pr, 5));
	VERIFIE(chmod(dossier, 0700) == 0);
	VERIFIE(l >= 0 && evt_prise_essayer(&pr, 6));
	evt_prise_fermer(&pr);
	if (l >= 0) {
		close(l);
	}
	VERIFIE(unlink(p) == 0);
}

// Programme d'en face sous un autre utilisateur : refusé. Demande root (changer d'utilisateur) :
// la CI le joue avec sudo ; sans root, l'essai le dit et ne vérifie que le reste.
static void essai_pair_etranger(void)
{
	if (geteuid() != 0) {
		printf("   (pair étranger : sauté, l'essai ne tourne pas en root ; la CI le joue avec sudo)\n");
		return;
	}
	char p[100];
	chemin_essai(p, sizeof p, "prise-etrangere");
	(void)unlink(p);
	int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	memcpy(a.sun_path, p, strlen(p) + 1);
	bool lie = fd >= 0 && bind(fd, (const struct sockaddr *)&a, sizeof a) == 0;
	VERIFIE(lie);
	int tube[2] = {-1, -1};
	bool tube_ok = pipe(tube) == 0;
	VERIFIE(tube_ok);
	if (!lie || !tube_ok) {
		for (int k = 0; k < 2; k++) {
			if (tube[k] >= 0) {
				close(tube[k]);
			}
		}
		if (fd >= 0) {
			close(fd);
		}
		return;
	}
	pid_t f = fork();
	if (f == 0) {
		// SO_PEERCRED donne l'identité au moment de listen() : celle de « nobody ».
		char o = 'x';
		if (setgid(65534) != 0 || setuid(65534) != 0 || listen(fd, 4) != 0 || write(tube[1], &o, 1) != 1) {
			_exit(1);
		}
		pause();
		_exit(0);
	}
	char o;
	VERIFIE(read(tube[0], &o, 1) == 1);
	struct evt_prise pr;
	VERIFIE(evt_prise_init(&pr, p));
	VERIFIE(!evt_prise_essayer(&pr, 1));
	VERIFIE(!evt_prise_connectee(&pr));
	kill(f, SIGKILL);
	int etat;
	(void)waitpid(f, &etat, 0);
	close(fd);
	close(tube[0]);
	close(tube[1]);
	VERIFIE(unlink(p) == 0);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	snprintf(dossier, sizeof dossier, "/tmp/caster-essai-evt-XXXXXX");
	if (mkdtemp(dossier) == nullptr) {
		perror("mkdtemp");
		return 1;
	}
	ESSAI(essai_vecteurs);
	ESSAI(essai_exemple);
	ESSAI(essai_ordre_et_bornes);
	ESSAI(essai_echappement);
	ESSAI(essai_refus_et_seq);
	ESSAI(essai_raisons);
	ESSAI(essai_noms);
	ESSAI(essai_dates);
	ESSAI(essai_cles_texte);
	ESSAI(essai_cles_fichier);
	ESSAI(essai_prise);
	ESSAI(essai_pair_etranger);
	(void)rmdir(dossier);
	return harnais_bilan();
}
