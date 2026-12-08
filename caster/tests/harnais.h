// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Petit harnais d'essais, sans bibliothèque extérieure. Chaque programme d'essai appelle
// ESSAI(fonction) pour chaque essai puis rend harnais_bilan().

#ifndef CASTER_TESTS_HARNAIS_H
#define CASTER_TESTS_HARNAIS_H

#include <stddef.h>

void harnais_verifier(bool condition, const char *texte, const char *fichier, int ligne);
void harnais_verifier_chaines(const char *obtenu, const char *attendu, const char *texte,
			      const char *fichier, int ligne);
void harnais_verifier_entiers(long long obtenu, long long attendu, const char *texte,
			      const char *fichier, int ligne);
void harnais_lancer(const char *nom, void (*essai)(void));
[[nodiscard]] int harnais_bilan(void);

// Lit un fichier entier (au plus 4 Mio) ; à libérer par free(). Échec : l'essai échoue.
[[nodiscard]] char *harnais_lire_fichier(const char *chemin, size_t *taille);

#define VERIFIE(c) harnais_verifier((c), #c, __FILE__, __LINE__)
// Échec sans condition, avec son texte (un texte nié, « !"…" », est refusé par clang 23 :
// -Wstring-conversion).
#define ECHEC(texte) harnais_verifier(false, (texte), __FILE__, __LINE__)
#define VERIFIE_CHAINES(a, b) harnais_verifier_chaines((a), (b), #a " == " #b, __FILE__, __LINE__)
#define VERIFIE_ENTIERS(a, b)                                                                      \
	harnais_verifier_entiers((long long)(a), (long long)(b), #a " == " #b, __FILE__, __LINE__)
#define ESSAI(f) harnais_lancer(#f, f)

#endif
