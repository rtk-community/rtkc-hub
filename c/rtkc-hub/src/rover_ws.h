/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Passerelle WebSocket des rovers (api/rover_ws.rs, contrat R5) : session d'un rover, dans le fil
 * réseau (libevent). La route (routes_rover_ws.c, fil de travail) valide la demande, consomme le
 * ticket et réserve la place ; le serveur (server.c) confie la connexion, une fois la réponse 101
 * envoyée, à mh_rws_start.
 *
 * Déroulé (fonction `session` du Rust) : GGA attendue 10 s pour NEAR et VBS ; client NTRIP v1
 * vers le caster (10 s pour se connecter, 15 s pour la ligne d'état) ; trames RTCM 3 entières
 * relayées une par message binaire ; GGA du rover relayées (une par seconde au plus) ; pour une
 * session d'appareil, contrôle toutes les 5 s (révocation, événements R7 poussés en texte).
 * Fermeture avec une raison JSON {"code", "error"}.
 */
#ifndef MH_ROVER_WS_H
#define MH_ROVER_WS_H

#include <event2/bufferevent.h>
#include <event2/event.h>

#include "app.h"
#include "compat.h"

#define MH_RWS_SUBPROTOCOL "ntrip.v2.rtkc"
#define MH_RWS_MAX_MESSAGE 4096

/* Paramètres d'une session acceptée (alloués par la route, pris par la session). */
typedef struct mh_rws_params {
	char mount[65];
	bool needs_gga;
	char device[13]; /* vide : session publique */
} mh_rws_params;

typedef struct mh_rws mh_rws;

/* Démarre la session sur la connexion du rover (prend `client` et `p`). `on_end(arg)` est
 * appelé à la fin (la connexion du rover est alors libérée par la session). Rend la session, ou
 * nullptr si elle n'a pas pu démarrer (tout est alors libéré et on_end n'est pas appelé). */
mh_rws *mh_rws_start(mh_app *app, struct event_base *base, struct bufferevent *client, mh_rws_params *p,
		     void (*on_end)(void *arg), void *arg);
/* Arrêt du programme : session abandonnée sans trame de fermeture (comme l'arrêt du Rust). */
void mh_rws_abort(mh_rws *s);

/* Ligne d'état du caster (read_line, UTF-8 valide), décision de `session` : table des
 * sources ou « 404 » (4404), « 401 » (4401), ni « ICY 200 » ni « 200 » (1011 caster_refused),
 * réponse ICY (flux tout de suite) ou HTTP (en-têtes à lire). */
typedef enum {
	MH_RWS_UNKNOWN_MOUNT,
	MH_RWS_UNAUTHORIZED,
	MH_RWS_REFUSED,
	MH_RWS_ICY,
	MH_RWS_HTTP,
} mh_rws_status_kind;
mh_rws_status_kind mh_rws_status(const char *line, size_t n);

/* accept_gga : phrase GGA valide (somme de contrôle obligatoire) normalisée avec CRLF dans
 * out[0..*out_len] (au plus 122 octets) ; faux sinon. */
NODISCARD bool mh_rws_accept_gga(const char *text, size_t n, char out[124], size_t *out_len);

#endif
