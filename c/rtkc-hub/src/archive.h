/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Archive RTCM des bases locales et production de RINEX (crates/hub/src/archive.rs : safe_mount,
 * hours, read_hour, build). L'archive est écrite par le contrôle qualité : un fichier par base et
 * par heure UTC, `<dossier>/<base>/AAAAMMJJ/HH.rtcm3`, compressé en `HH.rtcm3.gz` une fois clos.
 * La conversion décode les observations MSM et les éphémérides (port C de gnss-engine :
 * ge_feeder) et écrit un RINEX 3.04 d'observations et de navigation (ge_write_rinex_*).
 */
#ifndef MH_ARCHIVE_H
#define MH_ARCHIVE_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "gnss_codec/gc_sat.h"

/* safe_mount : nom de base sûr pour un chemin (1 à 64 octets ASCII alphanumériques, _ ou -). */
NODISCARD bool mh_archive_safe_mount(const char *mp, size_t n);

/* Un fichier horaire : chemin (alloué) et début de l'heure (secondes Unix). */
typedef struct {
	char *path;
	int64_t hour;
} mh_arch_hour;

/* hours(dir, mp, from, to) : fichiers des heures de [from, to] (from tronqué à l'heure), dans
 * l'ordre, `HH.rtcm3` ou à défaut `HH.rtcm3.gz`. 0 (tableau alloué, mh_archive_hours_free), -1
 * (mémoire). */
NODISCARD int mh_archive_hours(const char *dir, const char *mp, int64_t from_s, int64_t to_s, mh_arch_hour **out,
			       size_t *n);
void mh_archive_hours_free(mh_arch_hour *h, size_t n);

/* read_hour : octets d'une heure (compressée ou non ; un fichier compressé entre la recherche et
 * la lecture est relu sous sa nouvelle forme). 0, ou -1 et le texte de l'erreur d'entrée-sortie
 * du Rust (« No such file or directory (os error 2) », erreurs de flate2) dans `err`. */
NODISCARD int mh_archive_read_hour(const char *path, mh_buf *out, char *err, size_t el);

/* archive::Request */
typedef struct {
	const char *mountpoint;
	int64_t from_ms, to_ms; /* timestamp_millis() */
	double interval_s;
	gc_constellation systems[8];
	size_t nsystems;
	bool has_xyz;
	double xyz[3];
	const char *antenna_type; /* déjà « trim_end » */
	double antenna_height_m;
	const char *receiver_type;
} mh_arch_request;

/* archive::Product */
typedef struct {
	char *obs, *nav; /* textes alloués */
	size_t obs_len, nav_len;
	size_t epochs, expected, ephemerides;
	double interval_s; /* pas observé après sélection */
	int64_t (*gaps)[2]; /* [début, fin] en millisecondes Unix */
	size_t ngaps;
} mh_arch_product;

/* build(files, request) : 0, ou -1 et le texte de l'erreur (lecture d'une heure, mémoire). */
NODISCARD int mh_archive_build(const mh_arch_hour *files, size_t nfiles, const mh_arch_request *r, mh_arch_product *p,
			       char *err, size_t el);
void mh_arch_product_free(mh_arch_product *p);

/* ------------------------------------------------------------------ écriture (archive_w.c) */

/* Message d'avertissement (tracing::warn! du Rust, texte exact). */
typedef void (*mh_arch_warn_fn)(void *ctx, const char *msg);

/* Le Rust s'arrête en erreur (« panic ») : débordement de Duration ou de Horodate. Dans gnss_qc,
 * la passe horaire tourne dans spawn_blocking(…).unwrap_or((0, (0, 0))) : rien n'est compté ni
 * écrit au journal, ce qui a déjà été fait reste fait. */
#define MH_ARCH_PANIC 1

/* Rappel d'avertissement qui écrit au journal (src/archive_log.c, programmes du hub). */
void mh_archive_log_warn(void *ctx, const char *msg);

/* Archiver : fichier de l'heure courante ouvert en ajout (créé avec ses dossiers). */
typedef struct {
	char *dir, *mp;
	char *cur; /* chemin du dernier fichier écrit, ou nullptr */
	int fd;
	uint64_t bytes, errors;
} mh_archiver;

/* Archiver::new : faux (None) si le nom n'est pas sûr (ou mémoire). */
NODISCARD bool mh_archiver_new(mh_archiver *a, const char *dir, const char *mp);
void mh_archiver_free(mh_archiver *a);
/* push(data, now) ; `now_s` : secondes Unix de l'instant. Avertit « archive MP : erreur » à la
 * 1re, 101e, … erreur d'ouverture ou d'écriture. */
void mh_archiver_push(mh_archiver *a, const void *data, size_t n, int64_t now_s, mh_arch_warn_fn fn, void *ctx);

/* Ferme le fichier de l'heure ; un push de la même heure le rouvre en ajout. */
void mh_archiver_fermer(mh_archiver *a);
/* Fin d'une connexion : ferme le fichier de l'heure et retient son nom. */
void mh_archiver_quitter(mh_archiver *a);
/* Vrai si le dernier fichier écrit, ouvert ou quitté, a été effacé du disque (rien ne doit plus y
 * être écrit). Compressé, il n'est pas effacé. */
NODISCARD bool mh_archiver_effacee(const mh_archiver *a);

/* purge(dir, days, now) : jours AAAAMMJJ antérieurs à now − days effacés ; 0 (nombre dans
 * *removed) ou MH_ARCH_PANIC. */
NODISCARD int mh_archive_purge(const char *dir, int64_t days, int64_t now_s, size_t *removed);
/* compress_closed(dir, now) : heures closes depuis plus de 2 h compressées en HH.rtcm3.gz (gzip
 * identique à flate2) ; 0, MH_ARCH_PANIC (ce qui a été compressé l'est), -1 (mémoire). */
NODISCARD int mh_archive_compress_closed(const char *dir, int64_t now_s, size_t *count, uint64_t *saved,
					 mh_arch_warn_fn fn, void *ctx);

/* to_utc(Epoch) : millisecondes Unix arrondies (Utc.timestamp_millis_opt(round(s·1000))). */
int64_t mh_archive_epoch_ms(double unix_s);

#endif
