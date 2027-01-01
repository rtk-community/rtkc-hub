/*
 * Courriel : construction du message comme lettre 0.11.26 (alerts::send_mail du hub Rust) et
 * envoi SMTP. Voir mail.c (sous-ensemble d'adresses repris).
 */
#ifndef MH_MAIL_H
#define MH_MAIL_H

#include <stddef.h>
#include <time.h>

#include "buf.h"
#include "compat.h"
#include "config.h"

typedef struct {
	char *name; /* nom affiché (UTF-8), ou nullptr ; alloué */
	size_t name_len;
	char email[320]; /* « local@domaine » */
} mh_mailbox;

/* Mailbox::from_str (sous-ensemble) : 0, ou -1 si la forme n'est pas reprise ou est invalide. */
NODISCARD int mh_mailbox_parse(const char *s, size_t n, mh_mailbox *mb);
void mh_mailbox_free(mh_mailbox *mb);

/* Message::builder().from().to().subject().body() avec la date `now` : octets du message (en-têtes,
 * ligne vide, corps codé) ajoutés à `out`. Fonction pure : fuzzée et comparée à l'oracle. */
NODISCARD int mh_mail_build(const mh_mailbox *from, const mh_mailbox *to, const char *subject,
			    size_t sl, const char *body, size_t bl, time_t now, mh_buf *out);

/* Lecture des réponses du serveur SMTP (lettre 0.11.26, fonctions pures, fuzzées) :
 * ligne finie par CRLF (parse_line) : 0, le code, la position et la longueur du texte, `last`
 * pour la dernière ligne ; -1 si illisible ;
 * EHLO (ServerInfo::from_response) : textes des lignes (pointeurs et longueurs, UTF-8 valide),
 * 0 et les extensions reconnues, -1 sans nom de serveur ;
 * défi de AUTH LOGIN (texte de la première ligne) : 1 (utilisateur), 2 (mot de passe),
 * -1 (non reconnu). */
enum { MH_SMTP_STARTTLS = 1, MH_SMTP_AUTH_PLAIN = 2, MH_SMTP_AUTH_LOGIN = 4 };
NODISCARD int mh_smtp_parse_line(const char *line, size_t n, int *code, size_t *text_at, size_t *text_len,
				 bool *last);
NODISCARD int mh_smtp_ehlo(const char *const *lines, const size_t *lens, size_t n, unsigned *feat);
NODISCARD int mh_smtp_login_challenge(const char *first_line, size_t n);

/* from_connection_url (lettre 0.11.26) sur SMTP_URL, sans rien ouvrir : 0 si le hub C reprend
 * l'URL, avec le mode TLS (MH_SMTP_TLS_*), le port et le nom de l'EHLO ; -1 sinon (refusée par
 * lettre, ou forme non reprise par le C). Identifiants lus puis effacés. Pour les essais. */
enum { MH_SMTP_TLS_NONE, MH_SMTP_TLS_OPPORTUNISTIC, MH_SMTP_TLS_REQUIRED, MH_SMTP_TLS_WRAPPER };
NODISCARD int mh_smtp_url_check(const char *url, int *tls, unsigned *port, char hello[static 256]);

/* Propre au hub C, pour l'alerte du démarrage. SMTP_URL vers un serveur non local, sans « tls=required »
 * ni « smtps:// » : MH_SMTP_CLAIR_REFUSE si l'adresse porte un mot de passe (STARTTLS exigé d'office),
 * MH_SMTP_CLAIR_OUI si les courriels partent en clair ou le peuvent (« tls=none », ou pas de mot de
 * passe) ; MH_SMTP_CLAIR_NON sinon. */
enum { MH_SMTP_CLAIR_NON, MH_SMTP_CLAIR_OUI, MH_SMTP_CLAIR_REFUSE };
NODISCARD int mh_smtp_clair(const char *url);

/* alerts::send_mail : 1 si SMTP_URL/SMTP_FROM manquent (rien à faire), 0 si envoyé, -1 sinon
 * (journalisé ; jamais l'URL ni le mot de passe). */
int mh_mail_send(const mh_config *cfg, const char *to, const char *subject, const char *body);

/* Pourquoi un envoi a échoué, sans transmettre le dialogue : identifiants refusés (535), destinataire refusé
 * pour de bon (réponse 5xx à « RCPT »), ou autre chose (à réessayer). */
typedef enum { MH_MAIL_AUTRE, MH_MAIL_REFUS_IDENTIFICATION, MH_MAIL_REFUS_DESTINATAIRE } mh_mail_refus;
/* Notification du réseau en UTF-8. */
int mh_mail_alerte(const mh_config *cfg, const char *to_addr, const char *subject, const char *body,
		   mh_mail_refus *refus);

#endif
