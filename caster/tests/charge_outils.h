// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Fonctions pures du générateur de charge NTRIP (tests/charge_ntrip.c, docs/banc-charge.md) :
// trames RTCM marquées (source, numéro, heure d'envoi), découpage d'un flux reçu, histogramme
// des latences, phrases GGA, positions des bases, lecture de /proc. Sans réseau ni libevent :
// essayées par tests/test_charge.c.

#ifndef CASTER_TESTS_CHARGE_OUTILS_H
#define CASTER_TESTS_CHARGE_OUTILS_H

#include <stddef.h>
#include <stdint.h>

// Marque écrite dans chaque trame après les 12 bits du type : « CH », identifiant de la source,
// numéro de trame (par source, de 1 en 1), heure d'envoi (ns, CLOCK_MONOTONIC de l'outil).
enum {
	CHARGE_MARQUE_OCTETS = 2 + 2 + 4 + 4 + 8,   // type + « CH » + source + numéro + heure
	CHARGE_TRAME_MAX = 3 + 1023 + 3,            // en-tête, charge utile maximale, CRC
	CHARGE_VBS_ID = 0x40000000,                 // identifiants des flux du caster VBS simulé
};

struct charge_marque {
	uint32_t source;
	uint32_t numero;
	uint64_t heure_ns;
};

// CRC-24Q des trames RTCM 3.
[[nodiscard]] uint32_t charge_crc24q(const uint8_t *p, size_t n);

// Écrit dans t (CHARGE_TRAME_MAX octets au moins) une trame RTCM 3 de type `type` dont la charge
// utile fait `charge` octets (CHARGE_MARQUE_OCTETS à 1023) : marque puis octets de remplissage
// tirés du numéro. Rend la longueur de la trame, 0 si `charge` est hors bornes.
[[nodiscard]] size_t charge_trame(uint8_t *t, uint16_t type, size_t charge, const struct charge_marque *m);

// Découpage d'un flux reçu (règles de docs/contrats/ntrip.md § 2.2) : rend CHARGE_BESOIN s'il
// faut plus d'octets, CHARGE_TRAME pour une trame entière de *lu octets en tête (CRC juste :
// *crc_juste), CHARGE_HORS pour *lu octets avant le prochain 0xD3 (texte hors trame). Une trame
// au CRC faux rend CHARGE_TRAME, *crc_juste faux, et *lu va jusqu'au prochain 0xD3 qu'elle
// contient (recalage : un faux début de trame n'avale pas la vraie qui suit), sinon jusqu'à sa fin.
enum charge_decoupe { CHARGE_BESOIN, CHARGE_TRAME, CHARGE_HORS };
[[nodiscard]] enum charge_decoupe charge_decouper(const uint8_t *p, size_t n, size_t *lu, bool *crc_juste);

// Type et marque d'une trame entière (CRC déjà vérifié) ; faux si elle n'en porte pas.
[[nodiscard]] bool charge_lire_marque(const uint8_t *t, size_t n, uint16_t *type, struct charge_marque *m);

// Suivi des trames reçues par un rover : une suite de numéros par source servie. Un numéro qui
// saute compte les trames manquantes (trous) ; une trame manquante qui arrive plus tard (64
// numéros de retard au plus) sort des trous et compte en retard : jamais perte et retard à la
// fois ; une trame déjà reçue compte en double ; plus de 64 numéros en arrière : en retard,
// la perte comptée reste (au pire, une trame comptée deux fois). Un changement de source, une
// bascule ; une source autre que celle attendue (`attendue` faux), une « autre base » (une fois
// par changement). Les pertes de fin (trames envoyées après la dernière reçue) se comptent à la
// fin par charge_pertes_fin.
struct charge_suivi {
	bool a_source;
	uint32_t source;
	uint32_t dernier;
	uint64_t vus;        // bit k : numéro dernier − k reçu (k < 64)
};
struct charge_bilan {
	uint64_t trous, retards, doubles, bascules, autre_base;
};
void charge_suivre(struct charge_suivi *s, const struct charge_marque *m, bool attendue, struct charge_bilan *b);
// Trames que la source du suivi a envoyées après la dernière reçue (`dernier_envoye` : son
// dernier numéro) ; 0 sans source.
[[nodiscard]] uint64_t charge_pertes_fin(const struct charge_suivi *s, uint32_t dernier_envoye);

// Fin des en-têtes d'une réponse NTRIP en tête de p. CHARGE_REPONSE_BESOIN : il faut plus
// d'octets ; CHARGE_REPONSE_REFUS : statut autre que 200 ; CHARGE_REPONSE_OK : *fin octets
// d'en-tête à retirer, *chunked si `Transfer-Encoding: chunked` (NTRIP 2, casse indifférente).
// NTRIP 1 : « ICY 200 OK\r\n », suivi d'une ligne vide ou directement des données ; si rien ne
// suit encore, *ligne_vide_possible dit qu'un « \r\n » arrivé ensuite est la ligne vide et non
// des données (le rover NEAR attend l'en-tête avant d'envoyer sa GGA : pas d'attente ici).
// Statut et en-têtes NTRIP 2 lus jusqu'à « \r\n\r\n ».
enum charge_reponse { CHARGE_REPONSE_BESOIN, CHARGE_REPONSE_OK, CHARGE_REPONSE_REFUS };
[[nodiscard]] enum charge_reponse charge_fin_entete(const uint8_t *p, size_t n, size_t *fin, bool *chunked,
						     bool *ligne_vide_possible);

// Décodage chunked (HTTP/1.1) d'un flux, par morceaux : ce qui est lu de `in` (n octets, lus en
// entier) est écrit dans `out` (n octets de place au moins), *nout octets. Rend 0, 1 à la fin
// (morceau de taille 0 lu), -1 sur une erreur (taille illisible ou de plus de 2^24 octets, fin de
// ligne absente après une taille ou des données).
enum { CHARGE_CHUNK_MAX = 1 << 24 };
struct charge_chunk {
	int etat;
	uint32_t reste;
	bool chiffre;
};
[[nodiscard]] int charge_dechunk(struct charge_chunk *c, const uint8_t *in, size_t n, uint8_t *out, size_t *nout);

// Position lue dans le chemin « /lat/lon/alt… » d'une requête VBS ; faux si illisible.
[[nodiscard]] bool charge_chemin_vbs(const uint8_t *p, size_t n, double *lat, double *lon);

// Histogramme de durées en microsecondes : 64 cases par puissance de 2 (erreur relative
// inférieure à 1,6 %) jusqu'à 2^41 µs (25 jours ; au-delà, dernière case) ; maximum exact.
enum { CHARGE_HISTO_CASES = 64 * 36 };
struct charge_histo {
	uint64_t cases[CHARGE_HISTO_CASES];
	uint64_t n;
	uint64_t max;
	uint64_t somme;
};
void charge_histo_ajouter(struct charge_histo *h, uint64_t us);
void charge_histo_fusionner(struct charge_histo *dest, const struct charge_histo *h);
// Quantile q (0 à 1) en µs : borne haute de la case qui le contient (jamais au-delà du maximum) ;
// 0 si l'histogramme est vide.
[[nodiscard]] uint64_t charge_histo_quantile(const struct charge_histo *h, double q);
[[nodiscard]] size_t charge_histo_case(uint64_t us);

// Position de la base i sur N : grille carrée de 36° à 60° N et de 10° O à 30° E, au milieu de
// chaque case. Avec N ≤ 10 000, deux bases sont à 0,24° de latitude au moins (26 km) et à
// 22 km au moins l'une de l'autre.
void charge_position_base(uint32_t i, uint32_t n, double *lat, double *lon);

// Phrase GGA complète, somme comprise, sans fin de ligne ; rend sa longueur, 0 si elle ne tient
// pas dans t.
[[nodiscard]] size_t charge_gga(char *t, size_t cap, double lat, double lon, double alt);

// Vrai pour une adresse IP littérale de bouclage (127.0.0.0/8, ::1, ::ffff:127.x.y.z).
[[nodiscard]] bool charge_adresse_boucle(const char *ip);

// Temps processeur (utime + stime, en tops d'horloge) lu dans le contenu de /proc/PID/stat.
[[nodiscard]] bool charge_stat_cpu(const char *stat, uint64_t *tops);
// Valeur en Kio d'un champ de /proc/PID/status (« VmRSS », « VmHWM »…) ; faux s'il manque.
[[nodiscard]] bool charge_status_kio(const char *status, const char *champ, uint64_t *kio);

#endif
