/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS (décision du propriétaire du 14/12/2026) : client HTTP GET borné pour les produits
 * publics (SINEX-TRO de l'EPN, indice Kp de la NOAA), PROPRE AU HUB C. Même socle que le POST des
 * notifications (notify.c : libevent, OpenSSL, certificat et nom vérifiés par les autorités du
 * système, TLS 1.2 au moins) : tête de réponse bornée (MH_HTTPC_MAX_HEAD), corps borné, délai
 * sans rien recevoir et durée totale bornés, aucune redirection suivie, aucun identifiant dans l'adresse (refusée).
 */
#ifndef MH_METEO_HTTP_H
#define MH_METEO_HTTP_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* Adresse acceptable : http:// ou https://, hôte non vide, port 1 à 65535, sans identifiants
 * (« user:pass@ »), sans fragment, 1 024 caractères au plus, ASCII imprimable sans espace. */
NODISCARD bool mh_meteo_url_ok(const char *url);
/* GET : 0 et le statut HTTP si une réponse complète est arrivée (corps de `max_body` octets au
 * plus, gardé dans `resp`, initialisé par l'appelant), -1 sinon (adresse refusée, injoignable,
 * délai dépassé, réponse trop grosse). */
NODISCARD int mh_meteo_get(const char *url, int timeout_s, size_t max_body, int *status, mh_buf *resp);

/* Variante avec UN en-tête de plus (clé d'API : nom et valeur, jamais journalisés par ce fichier) et
 * le Retry-After de la réponse en secondes (-1 si absent ou illisible, 86 400 au plus ; nullptr permis). L'en-tête
 * est refusé (-1) s'il contient autre chose que des caractères de jeton (nom) ou de l'ASCII
 * imprimable sans espace (valeur, 1 024 octets au plus). */
NODISCARD int mh_meteo_get_ex(const char *url, const char *ent_nom, const char *ent_valeur, int timeout_s,
			      size_t max_body, int *status, int *retry_after, mh_buf *resp);
/* En-têtes de quota de la source, quand elle en donne (observés sur Open-Meteo le 16/12/2026 :
 * X-RateLimit-Cost « 1.0 », -Limit « 600.0 », -Remaining « 598.0 », -Reset (secondes Unix), -Window
 * « 60 » ; absents chez d'autres sources, et on ne s'en passe jamais : chaque champ est facultatif). */
typedef struct {
	bool a_cout, a_limite, a_restant, a_reset, a_fenetre;
	double cout, limite, restant;
	int64_t reset;     /* secondes Unix (UTC) de la prochaine remise à zéro de la fenêtre */
	int64_t fenetre_s; /* durée de la fenêtre en secondes */
} mh_meteo_quota;
/* Comme mh_meteo_get_ex, et rend aussi les en-têtes de quota lus (`q` nullptr permis). Un en-tête absent
 * ou illisible laisse son champ absent : jamais de valeur inventée. */
NODISCARD int mh_meteo_get_q(const char *url, const char *ent_nom, const char *ent_valeur, int timeout_s,
			     size_t max_body, int *status, int *retry_after, mh_meteo_quota *q, mh_buf *resp);
/* Comme mh_meteo_get_q, avec deux délais séparés : `inactivite_s` sans rien recevoir, `duree_s` pour la
 * requête entière. Les autres fonctions appliquent `timeout_s` aux deux. */
NODISCARD int mh_meteo_get_borne(const char *url, const char *ent_nom, const char *ent_valeur, int inactivite_s,
				 int duree_s, size_t max_body, int *status, int *retry_after, mh_meteo_quota *q,
				 mh_buf *resp);
NODISCARD bool mh_meteo_entete_ok(const char *nom, const char *valeur);

#endif
