/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Pont de Rover de RTK Community pour Android (espace-rover/rover-android, lib.rs) en C : la partie
 * sans JNI (`Bridge`), essayée sur l'ordinateur ; les fonctions `Java_…` de rv_android_jni.c
 * n'en sont que l'enveloppe.
 *
 * Le cœur (rover-core en C, c_port/rover) tourne sur sa propre boucle libevent, dans un fil à lui
 * (le moteur tokio du Rust) ; chaque appel du pont y est porté et attendu. La liaison avec le
 * récepteur vient de la plateforme : une paire de sockets locales tient lieu du `duplex` de tokio
 * (côté cœur remis à la tâche de liaison, côté plateforme écrit par `feed` et lu par un fil qui
 * remplit la file des corrections, 256 morceaux au plus, le reste compté comme abandonné).
 *
 * Erreurs : texte de `format!("{e:#}")` d'anyhow. Jamais de secret dedans : la configuration ne
 * porte que des chemins. */
#ifndef RV_ANDROID_H
#define RV_ANDROID_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "../../engine/src/ge_text.h"

typedef struct rva_bridge rva_bridge;

/* `Bridge::start` : nullptr et le message dans err en cas d'échec. */
[[nodiscard]] rva_bridge *rva_start(const char *config_json, size_t n, const char *dir, ge_ds *err);
/* `attach` : une liaison vient de s'ouvrir côté plateforme. */
[[nodiscard]] bool rva_attach(rva_bridge *b, ge_ds *err);
/* `feed` : octets lus du récepteur. */
[[nodiscard]] bool rva_feed(rva_bridge *b, const uint8_t *p, size_t n, ge_ds *err);
/* `drain` : corrections (malloc, *out) ; faux s'il n'y en a pas dans le délai. */
[[nodiscard]] bool rva_drain(rva_bridge *b, int64_t timeout_ms, uint8_t **out, size_t *n);
/* `detach` : la liaison s'est fermée côté plateforme. */
void rva_detach(rva_bridge *b);
/* `status` et `position` : JSON (malloc). */
[[nodiscard]] char *rva_status(rva_bridge *b);
[[nodiscard]] char *rva_position(rva_bridge *b);
/* `stop` : arrête le cœur et libère le pont. */
void rva_stop(rva_bridge *b);

/* `releve_call` : session de relevé commune, indépendante du rover (malloc). */
[[nodiscard]] char *rva_releve(const char *req, size_t n, size_t *len);

/* Libère l'état commun (session de relevé, dernière erreur, grilles, libevent), comme à la fin
 * du processus : pour les essais sous valgrind, aucun rover ne doit plus tourner, et la
 * bibliothèque n'est plus utilisable ensuite. */
void rva_shutdown(void);

/* Dernière erreur (`LAST_ERROR`), copiée (malloc). */
void rva_set_error(const char *msg, size_t n);
[[nodiscard]] char *rva_last_error(size_t *len);

/* Chaînes de Java : UTF-8 modifié (GetStringUTFChars) vers UTF-8 comme `JavaStr` → `String`
 * (cesu8::from_java_cesu8, ou lecture « lossy » des octets si invalide), et l'inverse
 * (`to_java_cesu8`). */
void rva_from_mutf8(const char *p, size_t n, ge_ds *out);
void rva_to_mutf8(const char *p, size_t n, ge_ds *out);

#endif
