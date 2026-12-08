// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture des fichiers de l'ancien caster **avec ses règles à lui**, telles que les contrats les
// décrivent (docs/contrats/auth.md § 1 et § 4, sourcetable.md § 1), pour savoir ce que l'ancien
// en faisait ; conversion de la blocklist ; comparaison avec ce que le nouveau caster lit du
// nouveau dossier (ses propres lecteurs). Rien n'est tiré du code de l'ancien caster.
//
// Les mots de passe lus sont effacés à la libération et ne sont jamais écrits nulle part : ils
// ne servent qu'à la comparaison en mémoire (temps constant).

#ifndef CASTER_REPRISE_ANCIEN_H
#define CASTER_REPRISE_ANCIEN_H

#include <stddef.h>
#include <stdint.h>

#include "acces/auth.h"
#include "acces/blocklist.h"
#include "reprise/rapport.h"
#include "table/sourcetable.h"

// --- source.auth, host.auth (auth.md § 1) -------------------------------------------------

struct ancien_compte {
	char *cle;
	char *utilisateur;
	char *mdp; // secret
	size_t longueur_mdp;
	unsigned long ligne;
	unsigned long ligne_gagnante; // ligne de la première entrée de même clé (elle-même si première)
};

struct anciens_comptes {
	struct ancien_compte *c;
	size_t nb;
	unsigned long *lignes_refusees; // lignes qui n'ont pas trois champs (l'ancien refuse le fichier)
	size_t nb_refusees;
};

// Lit `n` octets. Faux seulement si la mémoire manque (`a` est alors vide).
[[nodiscard]] bool ancien_auth_lire(const char *texte, size_t n, struct anciens_comptes *a);
void anciens_comptes_liberer(struct anciens_comptes *a);

// --- blocklist (auth.md § 4 et § 4.1) -------------------------------------------------------

enum ancien_effet {
	REGLE_APPLIQUEE,      // lue telle quelle
	REGLE_SANS_EFFET,     // ignorée en silence par l'ancien (adresse, longueur, bits d'hôte, quota)
	REGLE_QUOTA_RELU,     // quota écrit autrement que lu par l'ancien (« -2 », « 1x »…)
};

struct ancienne_regle {
	int famille;               // AF_INET, AF_INET6 (« ::ffff:a.b.c.d » ramenée à l'IPv4)
	unsigned char adresse[16];
	unsigned int longueur;
	int32_t quota;             // tel que l'ancien le lit
	enum ancien_effet effet;
	const char *raison;        // pour REGLE_SANS_EFFET et REGLE_QUOTA_RELU
	unsigned long ligne;
	bool ecrasee;              // une ligne plus loin a le même préfixe (la dernière l'emporte)
	bool ecrite_ffff;          // écrite « ::ffff:a.b.c.d[/n] » : l'ancien ne l'appliquait pas aux clients IPv4
	unsigned long ecrasee_par; // si ecrasee : ligne de la règle qui l'emporte dans le nouveau
	bool ecrasee_sens_change;  // si ecrasee : l'une écrite « ::ffff: », l'autre non (deux règles dans l'ancien)
};

struct ancienne_blocklist {
	struct ancienne_regle *r;  // lignes utiles, dans l'ordre du fichier
	size_t nb;
	unsigned long ligne_refusee; // 0, ou la première ligne qui n'a pas deux champs (l'ancien refuse le fichier)
};

[[nodiscard]] bool ancienne_blocklist_lire(const char *texte, size_t n, struct ancienne_blocklist *b);
void ancienne_blocklist_liberer(struct ancienne_blocklist *b);

// Texte pour le nouveau caster, au même sens : une règle sans effet chez l'ancien est mise en
// commentaire, un quota relu est écrit comme l'ancien le lisait ; chaque changement est précédé
// d'une ligne « # reprise : … ». Le reste est recopié octet pour octet (fins de ligne comprises).
// Rend nullptr si la mémoire manque ; à libérer par free().
[[nodiscard]] char *ancienne_blocklist_convertir(const char *texte, size_t n, const struct ancienne_blocklist *b,
						 size_t *taille);

// --- sourcetable.dat (sourcetable.md § 1) ---------------------------------------------------

struct ancienne_ligne {
	const char *d; // dans le texte lu (pas de copie)
	size_t n;
	unsigned long ligne;
	char *mountpoint; // STR seulement (champ 2), sinon nullptr
};

struct ancienne_table {
	struct ancienne_ligne *entete;
	size_t nb_entete;
	struct ancienne_ligne *str;
	size_t nb_str;
	unsigned long ligne_refusee; // 0, ou une ligne qui fait refuser le fichier à l'ancien
	const char *raison;
};

// `texte` doit rester valide tant que `t` sert.
[[nodiscard]] bool ancienne_table_lire(const char *texte, size_t n, struct ancienne_table *t);
void ancienne_table_liberer(struct ancienne_table *t);

// --- comparaisons -------------------------------------------------------------------------

// Chaque compte de l'ancien (`a`), cherché dans la table lue par le nouveau caster (`nouveau`,
// nullptr si le fichier est refusé) : même utilisateur et même mot de passe ; plus les comptes du
// nouveau qui ne sont pas dans l'ancien. `rubrique` : « compte source.auth »…
void comparer_comptes(const struct anciens_comptes *a, const struct table_auth *nouveau, const char *rubrique,
		      struct reprise_rapport *r);

void comparer_blocklist(const struct ancienne_blocklist *a, const struct blocklist *nouveau,
			struct reprise_rapport *r);

void comparer_table(const struct ancienne_table *a, const struct sourcetable *nouveau, struct reprise_rapport *r);

// Lignes que le nouveau caster refuse, une par une (chaque ligne lue seule par son lecteur) :
// sert à toutes les nommer quand le fichier entier est refusé (le lecteur s'arrête à la
// première). `genre` : 's' sourcetable, 'a' fichier d'identifiants, 'b' blocklist.
void lignes_refusees(const char *texte, size_t n, char genre, const char *rubrique, struct reprise_rapport *r);

#endif
