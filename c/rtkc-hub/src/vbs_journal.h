/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durée du journal de vbsd, réglée dans le back-office (PROPRE AU HUB C ; ROUTES_C_SEUL de
 * tools/routes_rust.py, le hub Rust répond 404).
 *
 * Le journal de vbsd écrit en clair la position des rovers (≈ 11 m) et des coordonnées du
 * document de référence (AGENTS.md § 5, RGPD). vbsd n'est pas modifié : son conteneur
 * (deploy/vbsd/entrypoint.sh et journal.sh) range ce qu'il écrit dans un fichier par jour
 * (UTC), vbsd-AAAA-MM-JJ.log, au lieu du journal Docker, et efface les fichiers plus vieux que la
 * durée lue dans « journal.conf » (dossier des fichiers de vbsd, VBS_CONFIG_DIR) : une ligne
 * « jours=N », N de 1 à 182 (jour en cours compris), 0 = désactivé (rien d'écrit, tout effacé).
 * Fichier absent ou illisible : désactivé.
 *
 * Désactivé par défaut (AGENTS.md § 5 : rien de personnel gardé au-delà du strict nécessaire) :
 * l'administrateur peut l'activer (1 à 182 jours, 7 proposés) ; c'est journalisé, avec le rappel
 * de l'indiquer dans la politique de confidentialité de l'installation ; le désactiver efface ce
 * qui a été gardé.
 *
 * Le hub écrit ce fichier (atomiquement, par renommage) à chaque changement du réglage et au
 * démarrage ; il ne lit jamais le contenu du journal, seulement le nom, la taille et le nombre de
 * ses fichiers (VBS_JOURNAL_DIR, par défaut /var/log/vbsd, monté en lecture seule).
 *
 * Écrit en salle blanche à partir de la fiche d'interface de vbsd, sans lecture du code de vbsd.
 */
#ifndef MH_VBS_JOURNAL_H
#define MH_VBS_JOURNAL_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#define MH_VBSJ_CLE "vbs:journal"
#define MH_VBSJ_CONF "journal.conf"

enum {
	MH_VBSJ_DEFAUT_JOURS = 0,   /* réglage absent ou illisible : désactivé */
	MH_VBSJ_JOURS_PROPOSES = 7, /* durée proposée quand on l'active */
	MH_VBSJ_MAX_JOURS = 182,
	MH_VBSJ_REGLAGE_MAX = 256, /* octets de la valeur du réglage, au plus */
	MH_VBSJ_CONF_MAX = 4096,   /* octets lus de journal.conf, au plus */
};

/* Réglage enregistré (table settings) : {"enabled": bool, "days": 1..182}. */
typedef struct {
	bool enabled;
	int days;
} mh_vbsj_reglage;

/* Valeur de la table settings ; false si elle est illisible (rien n'est alors écrit dans `r`). */
NODISCARD bool mh_vbsj_reglage_lire(const char *txt, size_t n, mh_vbsj_reglage *r);
/* Jours gardés que le conteneur doit appliquer : 0 si désactivé, sinon days. */
int mh_vbsj_jours(const mh_vbsj_reglage *r);

/* Lecture de journal.conf comme le fait journal.sh (journal_jours) : première ligne de la forme
 * exacte « jours=N » ; N sans zéro en tête, 0 à 182 ; sinon (ou aucune ligne) 0, désactivé. */
int mh_vbsj_conf_lire(const char *txt, size_t n);
/* Texte de journal.conf pour `jours` (0 à 182) : « jours=N\n ». */
void mh_vbsj_conf_texte(int jours, char out[16]);
/* journal.conf du dossier `dir` : 1 présent (`*jours` lu), 0 absent, -1 illisible (errno). */
NODISCARD int mh_vbsj_conf_etat(const char *dir, int *jours);
/* Écrit journal.conf (fichier temporaire puis renommage, 0644) s'il diffère : 1 écrit, 0 déjà à
 * jour, -1 erreur (texte dans err). Crée le dossier s'il manque (un seul niveau). */
NODISCARD int mh_vbsj_conf_ecrire(const char *dir, int jours, char *err, size_t el);

/* Nom d'un fichier du journal : « vbsd-AAAA-MM-JJ.log » (chiffres seulement, comme journal.sh) ;
 * `*date` = AAAAMMJJ. */
NODISCARD bool mh_vbsj_nom_date(const char *nom, int *date);
/* Premier jour gardé (AAAAMMJJ, UTC) pour `jours` à l'instant `now_s` : aujourd'hui moins
 * (jours - 1) jours ; 0 jour : 99999999 (rien n'est gardé). */
int mh_vbsj_limite(int64_t now_s, int jours);

/* Fichiers du journal dans le dossier : nombre, octets, plus ancien et plus récent jour, et ceux
 * que la durée `jours` à l'instant `now_s` fait effacer (la purge du conteneur passe toutes les
 * 30 s au plus). */
typedef struct {
	int64_t files, bytes, beyond;
	int oldest, newest; /* AAAAMMJJ, 0 sans fichier */
} mh_vbsj_inventaire;
/* 0 lu ; -1 dossier illisible (errno). */
NODISCARD int mh_vbsj_inventaire_lire(const char *dir, int jours, int64_t now_s, mh_vbsj_inventaire *inv);

#endif
