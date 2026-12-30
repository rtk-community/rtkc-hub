/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster modifiables depuis Réseau › Caster, PROPRE AU HUB C : partie sans base ni
 * réseau (analysable par fuzz). Les routes sont dans routes_castreg.c, la lecture en base dans
 * castreg_db.c.
 *
 * Réglages et qui les applique :
 *   ports            ports d'écoute du caster : « 2101 », « 443 » (chiffré), « both ». Le hub
 *                    réécrit SEULEMENT le bloc balisé (MH_CASTREG_DEBUT … MH_CASTREG_FIN) du
 *                    fichier caster.yaml nommé par HUB_CASTER_YAML ; le caster le lit à son
 *                    prochain redémarrage (rien ne prouve qu'il relise ses écouteurs au rechargement).
 *   certificate      certificat du port chiffré : « file » (fichier fourni, date d'expiration lue
 *                    ici) ; « auto » (certificat de production automatique) reste éteint.
 *   ntrip_versions   versions NTRIP acceptées : aucune clé connue du caster ne les règle ; la
 *                    valeur en service (« all » : 1.0 et 2.0) vient de notre documentation.
 *   wrong_passwords  mots de passe faux aux connexions des comptes du hub (POST /api/v1/auth/login) :
 *                    « never », « progressive » (verrou progressif d'origine), « block_15min_10 ».
 *   mfa              double authentification des administrateurs, actions critiques : « optional », « staff »
 *                    (obligatoire pour les administrateurs et les opérateurs).
 *   silent_source_s  seuil de l'alerte « aucune source connectée » des bases locales (mh-poller),
 *                    30 ou 60 s ; aussi le délai de la coupure ci-dessous.
 *   silent_source_action  « signal » (défaut : le hub signale, ne coupe rien) ou « cut » : mh-poller
 *                    coupe (API d'administration du caster, /drop) la session d'une source locale
 *                    qui n'a rien envoyé depuis ce délai. « cut » n'est permis que si le hub est
 *                    lancé avec HUB_CASTER_COUPURE_AUTO=1 (accord du propriétaire : coupe des flux
 *                    réels) ; sans elle, mh-poller ne coupe jamais, quel que soit le réglage.
 *   log_detail       « off » (défaut), « 24h » ou « always » : le caster écrit à part l'adresse entière et la
 *                    position exacte des rovers (caster/docs/contrats/journaux.md § 4 ter). « 24h », pour un
 *                    dépannage, est gardé comme une date de fin (« log_detail_until ») ; « always »
 *                    (« log_detail ») reste jusqu'à ce que l'administrateur change, chaque ligne 30 jours au
 *                    plus. Changer de choix efface ce qui a été gardé. Valeur inconnue (hub plus récent) :
 *                    « off ».
 *   gps_l2_correction  « off » (défaut) ou « on » : le caster n'envoie plus aux rovers le signal GPS L2
 *                    P(Y) des bases UM980 en présence de L2C (caster/docs/contrats/ntrip.md § 2.2).
 * Gardés en base dans settings, clé « caster:reglages » (objet JSON, champs absents = défaut).
 */
#ifndef MH_CASTREG_REGLAGES_H
#define MH_CASTREG_REGLAGES_H

#include <jansson.h>
#include <stddef.h>
#include <time.h>

#include "buf.h"
#include "compat.h"

#define MH_CASTREG_CLE "caster:reglages"
#define MH_CASTREG_CLE_RECHARGE "caster:dernier_rechargement"
#define MH_DETAIL_PERMANENT_NOM "always"
/* Une ligne si le journal détaillé est allumé : MH_DETAIL_PERMANENT_NOM, ou la date de fin des 24 h. Une
 * date passée, ou à plus de 24 h 05 (valeur écrite à la main), ne l'allume pas : cinq minutes sont admises
 * entre l'horloge du hub, qui écrit la date, et celle de la base, qui la compare. */
#define MH_CASTREG_DETAIL_SQL                                                                                          \
	"SELECT COALESCE(value->>'log_detail', value->>'log_detail_until')"                                            \
	" FROM settings, (SELECT now() AT TIME ZONE 'UTC' AS t) h"                                                     \
	" WHERE key = 'caster:reglages' AND CASE WHEN value->'log_detail' IS NOT NULL"                                 \
	" THEN value->'log_detail' = '\"" MH_DETAIL_PERMANENT_NOM "\"'"                                                \
	" ELSE (value->>'log_detail_until') COLLATE \"C\""                                                             \
	" BETWEEN to_char(t, 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"')"                                                     \
	" AND to_char(t + interval '24 hours 5 minutes', 'YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"') END"
/* Une ligne si la correction GPS L2 est allumée. */
#define MH_CASTREG_L2_SQL "SELECT 1 FROM settings WHERE key = 'caster:reglages' AND value->'gps_l2_correction' = '\"on\"'"
/* Balises du bloc géré par le hub dans caster.yaml (lignes entières, blancs de fin permis). */
#define MH_CASTREG_DEBUT "# début : géré par le hub"
#define MH_CASTREG_FIN "# fin : géré par le hub"

typedef enum { MH_PORTS_INCONNU = -1, MH_PORTS_2101 = 0, MH_PORTS_443, MH_PORTS_DEUX } mh_ports;
typedef enum { MH_MDP_DEFAUT = -1, MH_MDP_JAMAIS = 0, MH_MDP_PROGRESSIF, MH_MDP_15MIN_10 } mh_mdp;
typedef enum { MH_MFA_DEFAUT = -1, MH_MFA_PERMIS = 0, MH_MFA_OPERATEURS } mh_mfa;
typedef enum { MH_MUETTE_SIGNALER = 0, MH_MUETTE_COUPER } mh_muette_action;
typedef enum { MH_DETAIL_ETEINT = 0, MH_DETAIL_24H, MH_DETAIL_PERMANENT } mh_detail;

/* Valeurs gardées en base (absentes : -1 ou 0). */
typedef struct {
	mh_mdp mots_de_passe;
	mh_mfa mfa;
	int muette_s;         /* 30 ou 60 ; 0 : variable ALERT_SILENT_AFTER_S */
	mh_muette_action muette_action;
	char ports_ecrit[32]; /* date du dernier bloc écrit dans caster.yaml, ou "" */
	mh_detail detail;     /* journal détaillé ; 24 h : seulement jusqu'à detail_fin (MH_CASTREG_DETAIL_SQL) */
	char detail_fin[32];  /* fin des 24 h, ou "" */
	bool l2;              /* option de retrait GPS L2 P(Y) des bases UM980 */
} mh_castreg_reglages;

/* Changements demandés par PUT /api/v1/caster/settings (champ absent : rien à changer). */
typedef struct {
	bool a_ports, a_certificat, a_versions, a_mdp, a_mfa, a_muette, a_action, a_detail, a_l2;
	mh_ports ports;
	bool certificat_auto;
	bool versions_toutes;
	mh_mdp mots_de_passe;
	mh_mfa mfa;
	int muette_s;
	mh_muette_action action;
	mh_detail detail;
	bool l2;
} mh_castreg_changement;

/* Noms des valeurs dans l'API (« both », « never »…), ou nullptr. */
const char *mh_castreg_ports_nom(mh_ports p);
const char *mh_castreg_mdp_nom(mh_mdp m);
const char *mh_castreg_mfa_nom(mh_mfa m);
const char *mh_castreg_action_nom(mh_muette_action a);
const char *mh_castreg_detail_nom(mh_detail d);
const char *mh_castreg_l2_nom(bool allumee);

/* Valeur gardée (texte JSON de settings.value). Faux si le texte n'est pas un objet JSON ; un
 * champ inconnu ou une valeur hors liste est ignoré (valeur par défaut). */
NODISCARD bool mh_castreg_reglages_lire(const char *texte, size_t n, mh_castreg_reglages *r);
/* Forme gardée en base : objet neuf, ou nullptr (mémoire). */
json_t *mh_castreg_reglages_json(const mh_castreg_reglages *r);

/* Corps de PUT : objet non vide, seulement les clés connues, valeurs de la liste. 0, ou -1 et un
 * message (français, pour la réponse 400) dans err. */
NODISCARD int mh_castreg_put_analyser(const json_t *corps, mh_castreg_changement *ch, char *err, size_t el);

/* Bloc balisé de caster.yaml.
 * mh_castreg_bloc_trouver : position du contenu entre les balises (après la ligne de début,
 * jusqu'au début de la ligne de fin). 0, ou -1 : balise absente, en double, ou dans le désordre. */
NODISCARD int mh_castreg_bloc_trouver(const char *texte, size_t n, size_t *debut, size_t *fin);
/* Ports d'écoute en service d'après le contenu du bloc (lignes « - port: N » non commentées, et
 * « tls: true ») : 2101 sans écouteur chiffré, écouteur chiffré sans 2101, les deux ; sinon
 * MH_PORTS_INCONNU. */
mh_ports mh_castreg_bloc_ports(const char *bloc, size_t n);
/* Contenu du bloc pour un choix (liste « listen: » entière) ; tls_dir : dossier des fichiers
 * fullchain.pem et privkey.pem vus par le caster. */
void mh_castreg_bloc_ecrire(mh_ports p, const char *tls_dir, mh_buf *out);
/* Texte entier avec le bloc remplacé. 0, ou -1 et la raison dans err (balises). */
NODISCARD int mh_castreg_bloc_remplacer(const char *texte, size_t n, const char *bloc, size_t bn, mh_buf *out,
					char *err, size_t el);

/* Écriture atomique de `chemin` (fichier temporaire du même dossier, fsync, rename), après une
 * copie de l'ancien contenu dans « chemin.precedent » (écrite de la même façon). Mêmes droits
 * que l'ancien fichier. 0, ou -1 et la raison dans err. */
NODISCARD int mh_castreg_ecrire_fichier(const char *chemin, const char *ancien, size_t an, const char *neuf,
					size_t nn, char *err, size_t el);
/* Le hub peut-il réécrire `chemin` comme mh_castreg_ecrire_fichier (fichier ET dossier inscriptibles
 * par l'utilisateur qui tourne : renommage, copie « .precedent ») ? Faux si l'un des deux ne l'est pas. */
NODISCARD bool mh_castreg_inscriptible(const char *chemin);
/* Lit un fichier entier (au plus 1 Mio) : texte neuf terminé par un nul, ou nullptr. */
char *mh_castreg_lire_fichier(const char *chemin, size_t *n);

/* Date d'expiration (notAfter) du premier certificat PEM du fichier. 0, ou -1 et la raison. */
NODISCARD int mh_castreg_cert_expire(const char *chemin, time_t *quand, char *err, size_t el);

#endif
