// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Page des métriques au format texte de Prometheus 0.0.4 (docs/contrats/metrics.md). Fonctions
// pures : le service tient les compteurs (struct metriques_compteurs, augmentés une fois par
// événement, jamais par octet ni par rover) et remplit un état instantané (struct
// metriques_etat) au moment de la demande ; metriques_ecrire en tire le texte.

#ifndef CASTER_ADMIN_METRIQUES_H
#define CASTER_ADMIN_METRIQUES_H

#include <stddef.h>
#include <stdint.h>

// Types de connexion (étiquette `type`, contrat § 4.1).
enum metriques_type {
	MX_SOURCE,
	MX_CLIENT,
	MX_ADM,
	MX_VBS,
	MX_AUTRE,
	MX_TYPES,
};

enum {
	MX_FINS_SOURCE = 10,  // contrat § 4.2, « autre » en dernier
	MX_FINS_CLIENT = 12,
	MX_REFUS = 11,       // § 4.3
	MX_CODES = 10,       // codes HTTP d'erreur, « other » en dernier
	MX_ALERTES = 8,      // § 4.4, dans l'ordre de enum alerte (src/ntrip/interne.h)
	MX_BASCULES = 6,     // § 4.5
	MX_JETS = 6,         // § 4.6, dans l'ordre de enum evt_jet (src/evt/prise.h)
	MX_REFUS_AMONT = 4,  // § 4.7, « autre » en dernier
	MX_WASM_CROCHETS = 2, // § 4.8, dans l'ordre de enum wasm_crochet (src/wasm/moteur.h)
	MX_WASM_ERREURS = 6,  // § 4.8, dans l'ordre de enum wasm_erreur
	MX_WASM_TRAMES = 3,   // § 4.8
};

// Trames vues par un filtre WebAssembly (caster_wasm_filter_frames_total).
enum metriques_wasm_trame {
	MX_WASM_INCHANGEE, // envoyée telle quelle (module qui la rend identique, ou en erreur)
	MX_WASM_CHANGEE,   // remplacée par la trame rendue par le module
	MX_WASM_RETIREE,   // retirée du flux par le module
};

// Compteurs cumulés depuis le démarrage.
struct metriques_compteurs {
	uint64_t fermees[MX_TYPES];
	uint64_t fins_source[MX_FINS_SOURCE];
	uint64_t fins_client[MX_FINS_CLIENT];
	// Octets des connexions déjà fermées (ceux des ouvertes sont dans l'état instantané).
	uint64_t recus_source;
	uint64_t envoyes_client;
	uint64_t recus_vbs;
	uint64_t envoyes_vbs;
	uint64_t refus[MX_REFUS];
	uint64_t erreurs_http[MX_CODES];
	uint64_t bans;
	uint64_t alertes[MX_ALERTES];
	uint64_t bascules[MX_BASCULES];
	// Historique des connexions (CSV) : lignes écrites, lignes perdues (gardés au rechargement).
	uint64_t historique_lignes;
	uint64_t historique_erreurs;
	uint64_t acceptees; // connexions acceptées par les écoutes (§ 3.4)
	uint64_t bannies;   // connexions d'adresses bannies, fermées sans réponse (§ 3.4)
	uint64_t refus_amont[MX_REFUS_AMONT]; // relais amont refusés par l'amont (§ 4.7)
	// Modules WebAssembly (§ 3.5) : appels, erreurs par crochet et par raison, trames filtrées.
	uint64_t wasm_appels[MX_WASM_CROCHETS];
	uint64_t wasm_erreurs[MX_WASM_CROCHETS][MX_WASM_ERREURS];
	uint64_t wasm_trames[MX_WASM_TRAMES];
};

// Une connexion se ferme : son type, sa raison de fin (source et client ; nullptr : « autre ») et
// ses octets (reçus, envoyés).
void metriques_fin(struct metriques_compteurs *m, enum metriques_type type, const char *raison, uint64_t recus,
		   uint64_t envoyes);
// Un refus d'accès (raison de acces.refus) ; une raison inconnue compte dans « autre ».
void metriques_refus(struct metriques_compteurs *m, const char *raison);
// Une réponse d'erreur HTTP de code `code`.
void metriques_erreur_http(struct metriques_compteurs *m, int code);
// `nombre` cas d'alerte de rang `quoi` (enum alerte) ; un rang hors liste est ignoré.
void metriques_alerte(struct metriques_compteurs *m, unsigned int quoi, uint64_t nombre);
// Un bannissement prononcé.
void metriques_ban(struct metriques_compteurs *m);
// Un rover d'un point de montage virtuel change de base (raison de rover.bascule).
void metriques_bascule(struct metriques_compteurs *m, const char *raison);
// Un relais amont refusé par l'amont (raison de relais.refus) ; une raison inconnue compte dans
// « autre ».
void metriques_refus_amont(struct metriques_compteurs *m, const char *raison);
// Une connexion acceptée par une écoute (avant tout contrôle).
void metriques_acceptee(struct metriques_compteurs *m);
// Une connexion d'une adresse bannie, fermée sans réponse.
void metriques_bannie(struct metriques_compteurs *m);
// Modules WebAssembly : un appel du crochet `crochet` (enum wasm_crochet), une erreur `erreur`
// (enum wasm_erreur), une trame vue par un filtre. Un rang hors liste est ignoré.
void metriques_wasm_appel(struct metriques_compteurs *m, unsigned int crochet);
void metriques_wasm_erreur(struct metriques_compteurs *m, unsigned int crochet, unsigned int erreur);
void metriques_wasm_trame(struct metriques_compteurs *m, enum metriques_wasm_trame t);

// Une base vivante.
struct metriques_montage {
	const char *nom;         // point de montage, tel quel (échappé à l'écriture)
	uint64_t clients;
	uint64_t paquets;
	uint64_t octets;
	int64_t age_s;           // secondes depuis le dernier paquet ; < 0 : aucun paquet encore
};

// État instantané, rempli par le service au moment de la demande.
struct metriques_etat {
	int64_t uptime_s;
	int64_t debut_unix;
	uint64_t ouvertes[MX_TYPES];
	uint64_t virtuels_base;
	uint64_t virtuels_vbs;
	uint64_t virtuels_attente;
	uint64_t vbs_sortantes;
	// Octets des connexions encore ouvertes.
	uint64_t recus_source;
	uint64_t envoyes_client;
	uint64_t recus_vbs;
	uint64_t envoyes_vbs;
	uint64_t bans_suivis;
	uint64_t quotas_suivis;
	uint64_t max_clients;
	uint64_t rechargements;
	uint64_t revision_hub;   // révision donnée par le hub, en vigueur (0 : aucune)
	bool modifie_localement; // rechargé hors du hub depuis cette révision
	bool evt_actif;
	bool evt_connectee;
	uint64_t evt_envoyes;
	uint64_t evt_jetes;
	uint64_t gelf_envoyes;       // sortie GELF des événements (events_gelf)
	uint64_t gelf_jetes;
	uint64_t evt_jetes_raison[MX_JETS]; // evt_jetes réparti par raison (§ 4.6)
	uint64_t evt_en_attente;            // octets dans la file d'envoi de la prise (noyau)
	// Écriture ClickHouse (docs/extensions/clickhouse.md § 5).
	bool ch_actif;
	bool ch_joignable;
	uint64_t ch_file;
	uint64_t ch_inseres;
	uint64_t ch_jetes;
	uint64_t ch_echecs;
	uint64_t ch_abandons;
	uint64_t ch_partitions;
	// Modules WebAssembly configurés : chargés, absents (refusés ou illisibles), par crochet.
	uint64_t wasm_actifs[MX_WASM_CROCHETS];
	uint64_t wasm_absents[MX_WASM_CROCHETS];
	uint64_t wasm_ecartes[MX_WASM_CROCHETS]; // mis de côté après wasm_disable_after_errors erreurs de suite
	struct metriques_montage *montages; // triés par metriques_ecrire (ordre des octets du nom)
	size_t nb_montages;
};

// Écrit la page entière. Alloué (*sortie, à libérer par free, *longueur octets, sans octet nul
// final) ; faux si la mémoire manque (rien n'est alors alloué). Trie e->montages.
[[nodiscard]] bool metriques_ecrire(struct metriques_etat *e, const struct metriques_compteurs *m, char **sortie,
				    size_t *longueur);

// Valeur d'étiquette échappée (contrat § 2), sans les guillemets, terminée par un octet nul ;
// *longueur reçoit sa longueur. Faux si `n` est trop petit (sortie alors vide si n > 0). Une
// sortie de 5 × strlen(valeur) + 1 octets suffit toujours.
[[nodiscard]] bool metriques_echapper(const char *valeur, char *sortie, size_t n, size_t *longueur);

#endif
