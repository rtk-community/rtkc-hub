/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Adresse d'une IA saisie par un administrateur (page « Assistant IA », propre au hub C) : forme de
 * l'adresse, puis contrôle de chaque adresse IP au moment de la connexion.
 *
 *   - IA du réseau local : http ou https, adresses privées seulement (10/8, 172.16/12, 192.168/16,
 *     fc00::/7) ; jamais le hub lui-même, son réseau de conteneurs, son caster ni sa base ;
 *   - autre fournisseur : https, adresses publiques seulement.
 * Toujours refusés : boucle locale, lien local et métadonnées des hébergeurs (169.254/16, fe80::/10,
 * fd00:ec2::254), 100.64/10, multidiffusion, IPv4 cachées dans une IPv6, noms sans point.
 */
#ifndef MH_AI_ADRESSE_H
#define MH_AI_ADRESSE_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "config.h"

typedef struct {
	char base[1100];    /* forme unique, sans « / » final */
	char origine[300];  /* schéma://hôte:port, port toujours écrit : à quoi la clé est liée */
	char hote[256];     /* minuscules, IPv6 sans crochets */
	uint16_t port;
	bool http;	    /* en clair */
} mh_ai_adresse;

/* Analyse l'adresse ; un chemin vide devient « /v1 » (usage de toutes les IA compatibles), « /chat/
 * completions » final est retiré. nullptr et `out` rempli, ou le code de la raison : « vide »,
 * « forme », « identifiant », « https » (http hors du réseau local), « publique » (adresse IP
 * publique pour le réseau local), « privee » (l'inverse), « interdite ». `essai` : admet 127.0.0.1. */
NODISCARD const char *mh_ai_adresse_analyser(const char *s, size_t n, bool reseau, bool essai, mh_ai_adresse *out);
/* Adresse figée d'un fournisseur connu (ou réglée sur le serveur) : mêmes champs, sans contrôle de forme
 * au-delà de ce que libevent sait lire. Faux si elle ne se lit pas. */
NODISCARD bool mh_ai_adresse_fixe(const char *url, mh_ai_adresse *out);

/* Ajoute à `out` une adresse telle que le hub Rust l'écrivait (url::Url) : protocole et hôte en
 * minuscules, port par défaut retiré, chemin « / » s'il manque ; une adresse illisible reste telle
 * quelle. Suffisant pour les adresses http(s)://hôte[:port]/chemin du hub. */
void mh_ai_url_afficher(const char *url, mh_buf *out);

/* Ce que le filtre doit savoir. */
typedef struct {
	bool reseau;	/* IA du réseau local, sinon publique */
	bool essai;	/* 127.0.0.1 admis (essais) */
	mh_netlist hub; /* adresses et réseaux du hub lui-même */
} mh_ai_filtre;
/* Filtre de mh_http_demander (arg : mh_ai_filtre). */
NODISCARD bool mh_ai_ip_permise(const unsigned char *ip, size_t len, void *arg);

/* Une interface du hub : son adresse est refusée ; son réseau entier l'est aussi si le hub est dans un
 * conteneur, ou si c'est un réseau de conteneurs vu depuis le serveur. Faux si la mémoire manque. */
NODISCARD bool mh_ai_interface(mh_netlist *l, const char *nom, const unsigned char *ip, size_t len, unsigned prefixe,
			       bool conteneur);
/* Remplit `f->hub` : interfaces du hub, caster et base réglés sur le serveur. -1 si illisible : tout
 * est alors refusé. À libérer : mh_netlist_free(&f->hub). */
NODISCARD int mh_ai_reseaux_du_hub(const mh_config *cfg, mh_ai_filtre *f);

#endif
