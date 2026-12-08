// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de sourcetable-filter.json (docs/contrats/sourcetable.md, § filtre), dont tous les
// fichiers réels connus. Mots de passe d'essai factices. À lancer depuis la racine du dépôt.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>

#include "harnais.h"
#include "table/filtre.h"

#define FAB "tests/donnees/fabriquees/"

[[nodiscard]] static bool charger(const char *chemin, struct filtre *f)
{
	struct erreur err;
	bool ok = filtre_lire_fichier(chemin, f, &err);
	if (!ok) {
		fprintf(stderr, "    %s:%lu:%lu: %s\n", chemin, err.ligne, err.colonne, err.texte);
	}
	return ok;
}

[[nodiscard]] static bool lire(const char *texte, struct filtre *f)
{
	struct erreur err;
	bool ok = filtre_lire_texte(texte, strlen(texte), f, &err);
	if (!ok) {
		fprintf(stderr, "    %lu:%lu: %s\n", err.ligne, err.colonne, err.texte);
	}
	return ok;
}

// Action pour un point de montage : 'g' garder, 'r' retirer (nullptr : garder).
[[nodiscard]] static char action(const struct filtre *f, const char *mp)
{
	const struct filtre_regle *r = filtre_regle(f, mp);
	return r == nullptr || r->action == FILTRE_GARDER ? 'g' : 'r';
}

static void essai_fichiers_reels(void)
{
	struct filtre f;
	// Jeux fabriqués pour ce dépôt (mots de passe factices).
	VERIFIE(charger(FAB "filtre-identifiants.json", &f));
	VERIFIE_ENTIERS(f.nb, 3);
	VERIFIE(action(&f, "LYON1") == 'g' && action(&f, "GRE2") == 'g' && action(&f, "VIENN") == 'r');
	VERIFIE(action(&f, "AUTRE") == 'g'); // sans « * » : gardé
	const struct filtre_regle *r = filtre_regle(&f, "LYON1");
	VERIFIE(r != nullptr && r->utilisateur != nullptr && strcmp(r->utilisateur, "relais-lyon") == 0);
	VERIFIE(r != nullptr && r->mot_de_passe != nullptr && strcmp(r->mot_de_passe, "mdp-essai-filtre") == 0);
	VERIFIE(r != nullptr && r->longueur_mdp == 16);
	r = filtre_regle(&f, "GRE2");
	VERIFIE(r != nullptr && r->utilisateur == nullptr && r->mot_de_passe == nullptr);
	VERIFIE_ENTIERS(f.avertissements.nb, 0);
	filtre_liberer(&f);

	VERIFIE(charger(FAB "filtre-vide.json", &f));
	VERIFIE_ENTIERS(f.nb, 0);
	VERIFIE(action(&f, "X") == 'g');
	filtre_liberer(&f);

	VERIFIE(charger(FAB "filtre-joker.json", &f));
	VERIFIE_ENTIERS(f.nb, 3);
	VERIFIE(action(&f, "AMONT1") == 'g' && action(&f, "AMONT2") == 'g' && action(&f, "AMONT3") == 'r');
	r = filtre_regle(&f, "AMONT2");
	VERIFIE(r != nullptr && r->utilisateur != nullptr && strcmp(r->utilisateur, "u-amont2") == 0);
	filtre_liberer(&f);
}

// Règles observées sur l'actuel (sondes p11 et p12, docs/contrats/sourcetable.md).
static void essai_regles(void)
{
	struct filtre f;
	// Sans « * » : ce qui n'est pas nommé est gardé.
	VERIFIE(lire("{\"sources\": {\"BASE2\": {\"action\": \"drop\"}}}", &f));
	VERIFIE(action(&f, "BASE2") == 'r' && action(&f, "BASE1") == 'g');
	filtre_liberer(&f);
	// Règle nommée avant « * », quel que soit l'ordre.
	VERIFIE(lire("{\"sources\": {\"*\": {\"action\": \"keep\"}, \"BASE2\": {\"action\": \"drop\"}}}", &f));
	VERIFIE(action(&f, "BASE2") == 'r' && action(&f, "AUTRE") == 'g');
	filtre_liberer(&f);
	// Action inconnue : retirée (avertissement) ; action absente : gardée.
	VERIFIE(lire("{\"sources\": {\"A\": {\"action\": \"zap\"}, \"B\": {\"user\": \"u\"}}}", &f));
	VERIFIE(action(&f, "A") == 'r' && action(&f, "B") == 'g');
	VERIFIE_ENTIERS(f.avertissements.nb, 1);
	filtre_liberer(&f);
	// Sans « sources », objet vide, clés inconnues : aucune règle, rien de refusé.
	VERIFIE(lire("{\"description\": \"x\"}", &f));
	VERIFIE_ENTIERS(f.nb, 0);
	filtre_liberer(&f);
	VERIFIE(lire("{}", &f));
	filtre_liberer(&f);
	VERIFIE(lire("{\"sources\": {\"B\": {\"action\": \"drop\", \"zz\": 1}}, \"autre\": 2}", &f));
	VERIFIE(action(&f, "B") == 'r');
	filtre_liberer(&f);
}

static void refuse_n(const char *texte, const char *fragment, const char *fichier, int ligne_source)
{
	struct filtre f;
	struct erreur err;
	bool ok = filtre_lire_texte(texte, strlen(texte), &f, &err);
	harnais_verifier(!ok, "filtre refusé", fichier, ligne_source);
	if (ok) {
		filtre_liberer(&f);
		return;
	}
	bool trouve = strstr(err.texte, fragment) != nullptr;
	harnais_verifier(trouve, fragment, fichier, ligne_source);
	if (!trouve) {
		fprintf(stderr, "    message : %s\n", err.texte);
	}
	harnais_verifier(strstr(err.texte, "SECRET") == nullptr, "aucune valeur dans le message", fichier,
			 ligne_source);
	harnais_verifier(f.regles == nullptr && f.nb == 0, "vide après échec", fichier, ligne_source);
}

#define REFUSE(t, fragment) refuse_n((t), (fragment), __FILE__, __LINE__)

static void essai_refus(void)
{
	// L'actuel s'arrête sur un JSON invalide (« Can't load Json »).
	REFUSE("{ pas du json SECRET", "JSON invalide");
	REFUSE("{\"sources\": {\"A\": {\"password\": \"SECRET\"}}", "JSON invalide");
	REFUSE("", "JSON invalide");
	// Refus propres à ce caster (non observés sur l'actuel) : formes inattendues.
	REFUSE("[1, 2]", "objet JSON attendu");
	REFUSE("{\"sources\": [\"SECRET\"]}", "« sources » doit être un objet");
	REFUSE("{\"sources\": {\"A\": \"SECRET\"}}", "entrée n° 1 : objet attendu");
	REFUSE("{\"sources\": {\"A\": {\"action\": 1}}}", "« action » doit être une chaîne");
	REFUSE("{\"sources\": {\"A\": {\"user\": 5}}}", "« user » doit être une chaîne");
	REFUSE("{\"sources\": {\"A\": {}, \"B\": {\"password\": [\"SECRET\"]}}}", "entrée n° 2 : « password »");
	REFUSE("{\"sources\": {\"\": {}}}", "nom de point de montage vide");
	REFUSE("{\"sources\": {\"A\": {}, \"A\": {}}}", "clé en double");
	struct erreur err;
	struct filtre f;
	VERIFIE(!filtre_lire_texte("{\n\"a\": SECRET}", 15, &f, &err));
	VERIFIE_ENTIERS(err.ligne, 2);
	VERIFIE(!filtre_lire_texte("{}", (size_t)FILTRE_TAILLE_MAX + 1, &f, &err));
	VERIFIE(!filtre_lire_fichier("tests/donnees/absent.json", &f, &err));
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	filtre_initialiser();
	ESSAI(essai_fichiers_reels);
	ESSAI(essai_regles);
	ESSAI(essai_refus);
	return harnais_bilan();
}
