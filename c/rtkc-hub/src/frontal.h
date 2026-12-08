/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Surveillance du frontal public (crates/hub/src/frontal.rs, contrat des rovers R12) : le
 * certificat servi sur 443 pour chaque nom public (PUBLIC_API_NAME, PUBLIC_NTRIP_NAME) est lu
 * sans être vérifié, et deux alertes en suivent :
 *   - « frontal:cert:<nom> » : échéance à moins de 21 jours (avertissement), à moins de 7 jours
 *     ou dépassée (critique), ou certificat provisoire autosigné encore servi une heure après le
 *     démarrage (avertissement) ;
 *   - « frontal:down » : aucun nom lu (frontal injoignable).
 * Premier passage 5 minutes après le démarrage, puis toutes les 15 minutes pendant la première
 * heure, toutes les 6 heures ensuite. HUB_FRONTAL_CHECK vide ou absent : rien n'est surveillé.
 *
 * La lecture du certificat reproduit le client du Rust (std::net + rustls, vérificateur qui
 * accepte tout) : mêmes refus, mêmes messages d'erreur (`{e:#}` d'anyhow) pour les cas courants
 * (adresse, connexion, nom, enregistrements TLS invalides, alertes, fin de flux, délais).
 */
#ifndef MH_FRONTAL_H
#define MH_FRONTAL_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

struct mh_db_pool;

#define MH_FRONTAL_WARN_DAYS 21
#define MH_FRONTAL_CRIT_DAYS 7
#define MH_FRONTAL_GRACE_S 3600

/* `CertInfo`. */
typedef struct {
	int64_t not_after_unix;
	char *issuer; /* peut contenir des octets nuls : longueurs ci-dessous */
	char *subject;
	size_t issuer_len, subject_len;
	bool self_signed; /* émetteur = sujet (texte) */
} mh_frontal_cert;

void mh_frontal_cert_free(mh_frontal_cert *c);

/* `targets()` : vrai si le frontal est surveillé ; `addr` et `names` (au plus 2) alloués. */
NODISCARD bool mh_frontal_targets(char **addr, char *names[2], size_t *n);

/* `peer_cert(addr, name)` : 0 et le certificat, -1 et le message de l'erreur (`{e:#}`) dans `err`,
 * -2 si `stop` est posé pendant l'échange. */
NODISCARD int mh_frontal_peer_cert(const char *addr, const char *name, const atomic_bool *stop,
				   mh_frontal_cert *out, mh_buf *err);

/* Certificat DER lu comme frontal.rs le lit (échéance, émetteur et sujet en texte). 0 ou -1. */
NODISCARD int mh_frontal_cert_from_der(const unsigned char *der, size_t n, mh_frontal_cert *out);

/* `verdict` : niveau (« warning », « critical ») et message dans `msg`, ou nullptr. */
const char *mh_frontal_verdict(const mh_frontal_cert *c, int64_t now, bool late, mh_buf *msg);

/* Display de X509Name (x509-parser 0.18.1) d'un nom au format DER : 0, ou -1 si le DER n'est pas
 * un nom (ce que x509-parser refuserait à la lecture du certificat). */
NODISCARD int mh_frontal_name_string(const unsigned char *der, size_t n, mh_buf *out);

/* `check_once` : un passage (lectures, alertes). Vrai si `stop` l'a interrompu. */
bool mh_frontal_check_once(struct mh_db_pool *pool, const char *addr, char *const *names, size_t n, bool late,
			   const atomic_bool *stop);

/* `spawn` : fil de surveillance (rien si le frontal n'est pas surveillé) ; `stop` l'arrête. */
NODISCARD int mh_frontal_start(struct mh_db_pool *pool);
void mh_frontal_stop(void);

/* Pour le fuzzing et les essais : enregistrements reçus passés au deframer de rustls ; 0, ou -1
 * et le message de rustls dans `err` (ou un message vide si rien n'est refusé) ; `out` (ou nullptr)
 * reçoit ce qui est remis à OpenSSL. */
typedef struct {
	uint8_t hdr[5];
	size_t have, left;
	bool any;
	bool alert_rec; /* enregistrement d'alerte en clair en cours (gardé, jamais remis tel quel) */
	size_t alen;
	uint8_t alert[2];
	size_t nalert;
	bool bad;
	char err[128];
} mh_frontal_deframer;
void mh_frontal_deframe(mh_frontal_deframer *d, const uint8_t *p, size_t n, mh_buf *out);

/* Lecture de l'adresse comme `ToSocketAddrs for str` (sans résolution si c'est une adresse) :
 * pour le fuzzing ; 0 et l'adresse (IP:port) dans `out`, ou -1 et le message. */
NODISCARD int mh_frontal_parse_addr(const char *addr, char *out, size_t on, mh_buf *err);

#endif
