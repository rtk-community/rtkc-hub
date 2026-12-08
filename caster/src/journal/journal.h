// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Journaux du caster (docs/contrats/journaux.md) : journal général (`log:`) et journal d'accès
// (`access_log:`). Chaque ligne commence par l'heure locale « AAAA-MM-JJ HH:MM:SS.mmm » ; elle
// est écrite d'un seul write(2) en ajout (O_APPEND). Règle (objectif 4) : aucun mot de passe,
// aucun en-tête Authorization, à aucun niveau ; les appelants ne passent jamais ces valeurs.

#ifndef CASTER_JOURNAL_JOURNAL_H
#define CASTER_JOURNAL_JOURNAL_H

#include <stdint.h>

#include "commun/erreur.h"
#include "config/config.h"

enum { JOURNAL_LIGNE_MAX = 2048 }; // octets d'une ligne écrite (au-delà : tronquée)

// Ouvre les journaux (chemins déjà résolus ; nullptr : journal général sur la sortie d'erreur,
// pas de journal d'accès). Rappelable (rechargement) : les anciens descripteurs sont fermés après
// l'ouverture réussie des nouveaux.
[[nodiscard]] bool journal_ouvrir(const char *chemin_general, const char *chemin_acces,
				  enum niveau_journal niveau, struct erreur *err);

// Change le niveau du journal général.
void journal_niveau(enum niveau_journal niveau);

// Vrai si un message de ce niveau serait écrit.
[[nodiscard]] bool journal_actif(enum niveau_journal niveau);

void journal_fermer(void);

// Rotation quotidienne (journaux.md § 6, décision du propriétaire du 29/11/2026) : chaque journal
// ouvert dans un fichier est renommé « chemin.JOUR » (JOUR : « AAAA-MM-JJ », le jour qui finit),
// puis rouvert sous son nom. Seul un fichier ordinaire est renommé (un lien ou un fichier spécial,
// /dev/stdout par exemple, reste tel quel). Un fichier « chemin.JOUR » qui existe déjà n'est
// jamais écrasé : ce journal-là n'est pas renommé et continue. Faux (message dans `err`) si un
// renommage ou la réouverture échoue ; les journaux restent alors écrits (ancien descripteur,
// donc dans le fichier déjà renommé jusqu'à la rotation suivante).
[[nodiscard]] bool journal_tourner(const char *jour, struct erreur *err);

// Rattrapage au démarrage : un journal non vide dont la dernière écriture date d'un jour avant
// `aujourdhui` (« AAAA-MM-JJ ») est renommé « chemin.JOUR » sous le jour de cette écriture, puis
// rouvert ; les mêmes règles que journal_tourner s'appliquent. À appeler avant d'écrire.
[[nodiscard]] bool journal_rattraper(const char *aujourdhui, struct erreur *err);

// Réouverture refusée après une rotation ou un rattrapage (plus de descripteur libre, dossier
// plein ou interdit) : les lignes continuent dans le fichier renommé. À appeler chaque minute :
// rend JOURNAL_REOUVERTURE_RIEN s'il n'y a rien à rouvrir, JOURNAL_REOUVERTS si les journaux
// viennent d'être rouverts sous leurs noms, JOURNAL_REOUVERTURE_REFUSEE si c'est encore refusé.
enum journal_reouverture { JOURNAL_REOUVERTURE_RIEN, JOURNAL_REOUVERTS, JOURNAL_REOUVERTURE_REFUSEE };
[[nodiscard]] enum journal_reouverture journal_reessayer(void);

// Efface, à côté de chaque journal ouvert dans un fichier, les fichiers ordinaires nommés
// exactement « nom.AAAA-MM-JJ » (chiffres) dont la date est avant `limite` (« AAAA-MM-JJ »,
// comparaison de textes). Rien d'autre n'est touché (liens, dossiers, autres noms). Rend le
// nombre de fichiers effacés ; `echecs` reçoit le nombre d'effacements refusés. Garde contre une
// horloge fausse (en avance) : à côté d'un journal où aucun fichier n'est daté de `recent` ou
// après, rien n'est effacé et `refuse` passe à vrai.
[[nodiscard]] size_t journal_purger(const char *limite, const char *recent, size_t *echecs, bool *refuse);

// Plafond de taille : si les journaux ouverts et leurs fichiers « nom.AAAA-MM-JJ » (ordinaires,
// noms exacts) pèsent plus de `max_octets`, les fichiers datés les plus anciens sont effacés
// jusqu'à repasser dessous ; le journal courant n'est jamais effacé. Rend le nombre de fichiers
// effacés ; `echecs` reçoit le nombre d'effacements refusés.
[[nodiscard]] size_t journal_plafonner(uint64_t max_octets, size_t *echecs);

// Copie `n` octets de `source` dans `sortie` (taille `taille`, terminée par un octet nul) en
// écrivant « \xNN » les octets de contrôle (dont « \r » et la tabulation), DEL, « \ » et « " »,
// ainsi que tout octet de 0x80 ou plus qui n'appartient pas à un caractère UTF-8 valide, et les
// commandes C1 (U+0080 à U+009F), les séparateurs U+2028 et U+2029 et les contrôles
// bidirectionnels (U+061C, U+200E, U+200F, U+202A à U+202E, U+2066 à U+2069) : un client ne peut
// ni forger une ligne de journal, ni y glisser une séquence qu'un terminal exécuterait, ni
// retourner l'ordre d'affichage d'une ligne. Un autre caractère UTF-8 valide est copié tel quel,
// jamais coupé. Tronqué à la taille de `sortie`.
void journal_echapper(const char *source, size_t n, char *sortie, size_t taille);

// Journal général, au niveau donné.
[[gnu::format(printf, 2, 3)]] void journal_ecrire(enum niveau_journal niveau, const char *format, ...);

// Journal d'accès.
[[gnu::format(printf, 1, 2)]] void journal_acces(const char *format, ...);

#endif
