// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Modules WebAssembly du caster (docs/extensions/modules-externes.md § 4 ; moteur WAMR 2.4.6,
// docs/extensions/wasm-moteur.md). Adaptateur entre le caster et le moteur, sans rien du service :
// lecture et contrôle d'un module, instance bornée, appel des deux points d'accroche, relecture
// et vérification de ce que le module rend. Le moteur n'est démarré que si un module est
// configuré (wasm_moteur_demarrer) : sans clé wasm_* dans caster.yaml, rien de ceci ne tourne.
//
// Ce qu'un module doit être (contrat : docs/contrats/caster-yaml.md § Modules WebAssembly) :
//  - aucun import (ni fonction, ni mémoire, ni table, ni globale de l'hôte), aucune fonction de
//    démarrage, une mémoire au plus, de `pages_max` pages au départ au plus ;
//  - règle d'accès : exporte `regle_tampon` () -> i32 (adresse d'un tampon de WASM_TAMPON
//    octets dans sa mémoire) et `acces` (i32 lc, i32 lm, i32 li) -> i32. Le caster écrit dans
//    le tampon le compte (lc octets, vide sans compte), puis le point de montage demandé (lm),
//    puis l'adresse IP du client en texte (li) ; `acces` rend 1 (rien à redire) ou 0 (refus
//    ajouté). Toute autre valeur est une erreur ;
//  - filtre RTCM : exporte `filtre_tampon` () -> i32 (même tampon) et `filtre` (i32 n) -> i32.
//    Le caster écrit une trame RTCM 3 entière (CRC juste) de n octets ; `filtre` rend 0 (trame
//    retirée du flux) ou la longueur de la trame à envoyer, réécrite en place dans le tampon.
//    Cette trame est revérifiée (une trame, longueur dans les bornes RTCM, bits réservés nuls,
//    CRC-24Q juste) ; toute autre valeur, ou une trame fausse, est une erreur.
// Une erreur ne coûte jamais que l'avis du module : le cœur garde sa décision (règle) ou envoie
// la trame d'origine (filtre). Après un piège ou un plafond atteint, l'instance est refaite
// (état du module remis à neuf) avant l'appel suivant.

#ifndef CASTER_WASM_MOTEUR_H
#define CASTER_WASM_MOTEUR_H

#include <stddef.h>
#include <stdint.h>

#include "commun/erreur.h"
#include "rtcm/decoupe.h"

enum {
	WASM_FICHIER_MAX = 1 << 20, // octets d'un module au plus (fichier lu)
	WASM_TAMPON = 2048,         // tampon d'échange : une trame RTCM fait 1 029 octets au plus
	WASM_PILE = 16384,          // pile de l'interprète par instance (octets)
	WASM_TABLE_MAX = 1024,      // éléments de la table de fonctions au départ, au plus
	WASM_LOCALES_MAX = 10000,   // variables locales d'une fonction, au plus
};

// Mémoire du moteur (lecteur, instances, piles ; pas les mémoires des modules, plafonnées à part
// par pages_max) : réservoir borné, toute demande au-delà est refusée (module refusé, ou
// instance impossible). 64 Mio : voir wasm-moteur.md § 8.
#define WASM_RESERVOIR ((size_t)64 << 20)

enum wasm_crochet {
	WASM_REGLE,  // règle d'accès des rovers
	WASM_FILTRE, // filtre RTCM d'un point de montage
	WASM_CROCHETS,
};

// Erreurs d'un module (liste fermée : événements wasm.*, métriques, docs/contrats/evenements.md).
enum wasm_erreur {
	WASM_ERR_PIEGE,     // piège du module (accès hors de sa mémoire, division par zéro, pile…)
	WASM_ERR_PLAFOND,   // plafond d'instructions atteint
	WASM_ERR_SORTIE,    // valeur rendue ou trame rendue refusée
	WASM_ERR_ENTREE,    // entrée trop longue pour le tampon (règle : compte, montage, adresse)
	WASM_ERR_ABSENT,    // module illisible, refusé ou absent (chargement)
	WASM_ERR_MEMOIRE,   // mémoire du caster épuisée (instance impossible à refaire)
	WASM_ERREURS,
};

struct wasm_bornes {
	uint32_t pages_max;    // mémoire du module, pages de 64 Kio (1 au moins)
	uint32_t instructions; // plafond par appel, remis avant chaque appel
};

struct wasm_module;

// Démarre le moteur (une fois par processus ; sans effet ensuite). Faux s'il ne démarre pas.
[[nodiscard]] bool wasm_moteur_demarrer(void);
// Le moteur est-il démarré ?
[[nodiscard]] bool wasm_moteur_en_marche(void);
// Arrête le moteur s'il a démarré ; aucun module ne doit rester.
void wasm_moteur_arreter(void);
// Mémoire du moteur prise maintenant et au plus haut depuis le démarrage (octets demandés).
void wasm_moteur_memoire(size_t *utilise, size_t *pic);

// Examen du module avant le moteur (en-tête, sections) : refuse import, fonction de démarrage,
// export hors de la liste fermée (fonctions regle_tampon, acces, filtre_tampon, filtre ; mémoire
// memory : WAMR appellerait sans compteur __wasm_call_ctors, __post_instantiate…), plus d'une mémoire, mémoire de départ vide ou trop grande, table de départ trop grande,
// nombre d'éléments d'une section plus grand qu'elle, fonction de plus de WASM_LOCALES_MAX
// variables locales. `err` dit pourquoi.
[[nodiscard]] bool wasm_examiner(const uint8_t *octets, size_t n, uint32_t pages_max, struct erreur *err);

// Lit, valide (lecteur complet du moteur), contrôle et instancie un module pour `crochet`.
// Copie les octets. nullptr et `err` en cas de refus. Le moteur doit être démarré.
[[nodiscard]] struct wasm_module *wasm_charger(enum wasm_crochet crochet, const uint8_t *octets, size_t n,
					       const struct wasm_bornes *bornes, struct erreur *err);
void wasm_liberer(struct wasm_module *m);

// Règle d'accès : vrai si l'appel a donné un avis (*refus : vrai si le module ajoute un refus) ;
// faux en cas d'erreur (*e), le module n'a alors rien dit.
[[nodiscard]] bool wasm_regle_appeler(struct wasm_module *m, const char *compte, size_t lc, const char *montage,
				      size_t lm, const char *adresse, size_t li, bool *refus, enum wasm_erreur *e);

// Filtre RTCM : `trame` de n octets (trame entière au CRC juste). Vrai si le module a rendu un
// avis : *ns vaut 0 (trame retirée) ou la longueur de la trame vérifiée copiée dans `sortie` ;
// faux en cas d'erreur (*e) : la trame d'origine part.
[[nodiscard]] bool wasm_filtre_appeler(struct wasm_module *m, const uint8_t *trame, size_t n,
				       uint8_t sortie[RTCM_TRAME_MAX], size_t *ns, enum wasm_erreur *e);

// Trame RTCM 3 seule et juste : en-tête D3, 6 bits réservés nuls, longueur annoncée = n - 6,
// CRC-24Q juste ; n de 6 à RTCM_TRAME_MAX.
[[nodiscard]] bool wasm_trame_valide(const uint8_t *t, size_t n);

// Noms de la liste fermée (événements, métriques).
[[nodiscard]] const char *wasm_nom_erreur(enum wasm_erreur e);
[[nodiscard]] const char *wasm_nom_crochet(enum wasm_crochet c);

#endif
