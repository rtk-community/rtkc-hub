/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Client NTRIP v2 du hub (crates/ntrip : Client::connect, Client::read), pour l'inspection d'un
 * flux (ops::inspect) : requête « GET /<mp> », lecture de l'en-tête (ICY 200, SOURCETABLE 200,
 * HTTP/1.x, refus NTRIP 1), corps brut ou « chunked », mêmes délais (connexion 10 s, en-têtes
 * 15 s) et mêmes messages d'erreur (NtripError affiché). Réseau par libevent (une event_base par
 * connexion, tournée dans le fil de travail) ; résolution du nom par getaddrinfo, comme
 * TcpStream::connect. TLS (rover de contrôle par l'adresse publique) : OpenSSL sur des BIO
 * mémoire, en-têtes d'enregistrement contrôlés comme le deframer de rustls et erreurs écrites
 * comme rustls (voir ntrip.c) ; autorités du système au lieu des webpki-roots.
 *
 * La lecture de l'en-tête et du corps travaille sur une evbuffer (fonctions pures : fuzzées).
 */
#ifndef MH_NTRIP_H
#define MH_NTRIP_H

#include <event2/buffer.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

typedef struct mh_ntrip mh_ntrip;

/* ntrip::Endpoint (host, port, identifiants, agent). */
typedef struct {
	const char *host;
	uint16_t port;
	const char *user;     /* nullptr : None */
	const char *password; /* nullptr : pas d'Authorization */
	const char *agent;
	/* Abandon demandé par un autre fil (relais arrêté : JoinHandle::abort du Rust) ; nullptr si
	 * jamais. Vérifié au moins toutes les 200 ms pendant une attente. */
	const _Atomic bool *cancel;
	/* Endpoint::with_tls : NTRIP sur TLS, certificat du caster vérifié (autorités du système à la
	 * place des webpki-roots du Rust ; `ca_file` ajoute une autorité, pour les essais). */
	bool tls;
	const char *ca_file;
	/* Échéance globale de la connexion (horloge monotone, ms ; 0 : aucune) : le
	 * tokio::time::timeout qui entoure Client::connect chez l'appelant. Atteinte : *timed_out. */
	int64_t deadline_ms;
} mh_ntrip_ep;

/* Client::connect(ep, mp, V2, None) : connexion ouverte, ou nullptr et le message (NtripError
 * affiché) dans err. */
NODISCARD mh_ntrip *mh_ntrip_connect(const mh_ntrip_ep *ep, const char *mp, char *err, size_t el);
/* Client::connect(ep, mp, V2, gga) : GGA contrôlée (« la GGA ») après les autres champs, envoyée
 * en en-tête « Ntrip-GGA » puis, l'en-tête de réponse accepté, comme une phrase (send_gga).
 * *timed_out (si non nul) : échéance ep->deadline_ms atteinte. */
NODISCARD mh_ntrip *mh_ntrip_connect_gga(const mh_ntrip_ep *ep, const char *mp, const char *gga, bool *timed_out,
					 char *err, size_t el);
/* Client::send_gga : phrase (trim_end, puis CR LF) écrite entièrement. 0, ou -1 et l'erreur. */
NODISCARD int mh_ntrip_send_gga(mh_ntrip *c, const char *gga, char *err, size_t el);
/* Client::read sous un délai : 1 et *n octets lus ; 0 fin de flux ; 2 délai écoulé (avant tout
 * octet) ; -1 et l'erreur. `deadline_ms` : horloge monotone. */
NODISCARD int mh_ntrip_read(mh_ntrip *c, uint8_t *buf, size_t cap, int64_t deadline_ms, size_t *n, char *err,
			    size_t el);
void mh_ntrip_close(mh_ntrip *c);
/* Vrai si l'échange a été abandonné (ep->cancel). */
NODISCARD bool mh_ntrip_cancelled(const mh_ntrip *c);

/* Source::connect(ep, mp, V2) : « POST /<mp> » avec Basic et corps « chunked » ; même lecture de
 * l'en-tête que le client, refus par status_error (sans contrôle de sourcetable). Connexion
 * ouverte, ou nullptr et le message (NtripError affiché) dans err. */
NODISCARD mh_ntrip *mh_ntrip_source_connect(const mh_ntrip_ep *ep, const char *mp, char *err, size_t el);
/* Source::send : un bloc « <taille hex>\r\n<octets>\r\n » (rien pour un envoi vide), écrit
 * entièrement (write_all). 0, ou -1 et l'erreur du système (« Broken pipe (os error 32) »). */
NODISCARD int mh_ntrip_source_send(mh_ntrip *c, const uint8_t *data, size_t n, char *err, size_t el);

/* ---- lecture pure (essais, fuzzing) ---- */
typedef struct {
	int status;
	bool chunked, sourcetable, icy_pending;
} mh_ntrip_head;
/* read_head sur les octets reçus `in` (fin de flux si `eof`) : 1 en-tête complet (consommé),
 * 0 il faut plus d'octets, -1 et l'erreur. */
NODISCARD int mh_ntrip_head_step(struct evbuffer *in, bool eof, mh_ntrip_head *h, char *err, size_t el);
/* Erreur de statut (status_error) et refus de Client::connect après l'en-tête : 0 si accepté. */
NODISCARD int mh_ntrip_head_check(const mh_ntrip_head *h, const char *mp, char *err, size_t el);

typedef struct {
	bool chunked, done;
	size_t remaining;
	mh_buf line; /* ligne de taille de bloc en cours (lecture reprenable) */
	int icy;     /* octets de la ligne vide d'un ICY 200 encore attendus */
} mh_ntrip_body;
/* Client::read sur `in` : 1 et *n octets, 0 fin de flux, 2 il faut plus d'octets, -1 erreur. */
NODISCARD int mh_ntrip_body_step(mh_ntrip_body *b, struct evbuffer *in, bool eof, uint8_t *buf, size_t cap,
				 size_t *n, char *err, size_t el);

#endif
