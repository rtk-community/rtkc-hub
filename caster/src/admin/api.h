// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// API d'administration JSON du caster actuel (docs/contrats/admin-api.md § 1 à § 3) : ce que le
// hub lit (`crates/hub/src/mapi.rs`, `poller.rs`). Ici, les fonctions pures : lecture des
// paramètres de l'adresse et du corps (sans décodage, comme l'actuel), écriture du JSON à
// partir d'un état déjà relevé (forme de l'actuel : `{ "clé": valeur, … }`, réels en « %.17g »),
// position géographique d'une trame 1005/1006, champs d'une GGA. Le relevé dans l'état du
// service, l'accès et l'aiguillage sont dans src/ntrip/api.c. Essais : tests/test_api.c ;
// fuzz : fuzz/fuzz_api.c.

#ifndef CASTER_ADMIN_API_H
#define CASTER_ADMIN_API_H

#include <stddef.h>
#include <stdint.h>

enum {
	API_IP_MAX = 64,          // adresse IPv4 ou IPv6 écrite (sans port)
	API_UTC_MAX = 16,         // champ « heure » d'une GGA gardé (octets, nul compris)
	API_TYPES_MAX = 64,       // types RTCM distincts comptés par base (les suivants : ignorés)
	API_CORPS_MAX = 64 * 1024 * 1024, // octets d'une réponse : au-delà, refusée (mémoire)
};

// Paramètre `nom` d'un texte « a=1&b=2 » (`n` octets) : le premier « nom=… » trouvé. La valeur
// n'est **pas décodée** (« %2D » et « + » restent tels quels, comme l'actuel : admin-api.md § 1) ;
// elle pointe dans `texte` (`*lv` octets, sans nul final). Un élément sans « = » ne compte pas.
// Faux si absent.
[[nodiscard]] bool api_parametre(const char *texte, size_t n, const char *nom, const char **valeur, size_t *lv);

// Identifiant de connexion de `drop` : chiffres décimaux seulement (1 à 20), sans dépassement.
// Faux sinon (« abc », vide, « 3x », « -1 », « 99999999999999999999 »).
[[nodiscard]] bool api_identifiant(const char *v, size_t n, uint64_t *id);

// Champs d'une GGA déjà reconnue valide (gga_lire) gardés pour `/net` (admin-api.md § 2.1).
struct api_gga {
	char utc[API_UTC_MAX]; // champ 1, tel qu'écrit (coupé à API_UTC_MAX - 1 octets)
	int64_t qualite;       // champ 6
	int64_t satellites;    // champ 7
	float hdop;            // champ 8
	float altitude;        // champ 9
	bool age_lu;           // champ 13 (âge des corrections) présent
	float age;
};

// Lit les champs ci-dessus de `ligne` (`n` octets, sans fin de ligne). Un champ vide ou illisible
// vaut 0.
void api_gga_champs(const char *ligne, size_t n, struct api_gga *g);

// Position d'une trame RTCM 1005 ou 1006 entière (en-tête et CRC compris).
struct api_position {
	int64_t x, y, z;   // ECEF, dixièmes de millimètre (DF025-DF027)
	double lat, lon;   // degrés (WGS 84)
	double alt;        // hauteur sur l'ellipsoïde, mètres
};

// Faux si la trame n'est pas une 1005/1006 assez longue.
[[nodiscard]] bool api_position_trame(const unsigned char *trame, size_t n, struct api_position *p);

// ECEF (mètres) vers latitude, longitude (degrés) et hauteur (mètres), WGS 84, par itération
// (dix tours). Formule qui redonne à l'octet près la hauteur écrite par l'actuel (banc 06 a2).
void api_ecef_geo(double x, double y, double z, double *lat, double *lon, double *alt);

// ---- État relevé (src/ntrip/api.c), écrit par les fonctions ci-dessous.

struct api_tcp {
	uint32_t rtt, rttvar, snd_mss, rcv_mss, last_data_recv, rcv_wnd;
};

// Une connexion de `/net` (admin-api.md § 2.1). Un texte nul : champ absent.
struct api_connexion {
	uint64_t id;
	const char *type;          // « source », « client », « adm »
	char local_ip[API_IP_MAX];
	uint16_t local_port;
	char ip[API_IP_MAX];
	uint16_t port;
	uint64_t recus;
	uint64_t envoyes;
	bool joker;                // source acceptée par l'entrée « * »
	const char *montage;       // source, client
	const char *user_agent;
	const char *compte;        // `user` : compte accepté par le contrôle des rovers, sinon nom annoncé
	bool client;               // écrit « source_virtual »
	bool virtuel;
	const char *montage_servi; // « virtual_mountpoint »
	bool distance_lue;
	float distance_km;
	bool position;
	float lat, lon;
	const char *gga;           // dernière GGA valide (ligne), ou nullptr
	uint64_t gga_nb, gga_faux;
	int64_t gga_ms;            // heure de la dernière GGA valide (ms Unix)
	bool vbs;                  // rover d'un point de montage VBS : objet « vbs »
	bool vbs_actif;
	int64_t vbs_attache_s;
	int64_t vbs_reessai_s;
	bool tcp_lu;
	struct api_tcp tcp;
	int64_t debut_ms;          // ouverture (ms Unix)
};

// Une base vivante (`/rtcm`, `/livesources`).
struct api_compte_type {
	uint16_t type;
	uint64_t nb;
};

struct api_base {
	const char *nom;
	uint64_t paquets;
	uint64_t octets;
	int64_t dernier_paquet_s;            // secondes Unix ; < 0 : aucun paquet
	const struct api_compte_type *types; // dans l'ordre où chaque type est vu la première fois
	size_t nb_types;
	bool position;
	struct api_position pos;
	int64_t position_ms;                 // réception de la trame de position (ms Unix)
	size_t abonnes;
};

// Une ligne STR de `/sourcetables` (table LOCAL).
struct api_str {
	const char *nom;
	const char *ligne; // telle qu'écrite, sans fin de ligne
	double lat, lon;
	bool virtuel;
};

// Tampon de sortie : les fonctions d'écriture rendent faux si la mémoire manque ou si le corps
// dépasse API_CORPS_MAX (rien à libérer ; errno : ENOMEM ou EFBIG). Corps alloué dans `*corps` (`*n` octets, suivi d'un
// nul non compté), à libérer par free.

// `{ "2": { … }, "3": { … } }` : connexions dans l'ordre donné (croissant).
[[nodiscard]] bool api_ecrire_net(const struct api_connexion *c, size_t nb, char **corps, size_t *n);
// `{ "BASE1": { "types": "…", … } }`.
[[nodiscard]] bool api_ecrire_rtcm(const struct api_base *b, size_t nb, char **corps, size_t *n);
// `[ { "host": "LOCAL", …, "mountpoints": { … } } ]`.
[[nodiscard]] bool api_ecrire_tables(const struct api_str *s, size_t nb, char **corps, size_t *n);
// `{ "LOCAL": { "hostname": …, "serial": …, … "livesources": { … } } }`.
[[nodiscard]] bool api_ecrire_sources(const char *machine, uint64_t serie, int64_t debut_ms, const struct api_base *b,
				      size_t nb, char **corps, size_t *n);

// Réel à la manière de l'actuel : « %.17g », « .0 » ajouté à un entier (« 46.0 ») ; non fini :
// « null » (écart : l'actuel écrirait un JSON invalide). `sortie` : 32 octets au moins.
void api_reel(double v, char *sortie, size_t n);

#endif
