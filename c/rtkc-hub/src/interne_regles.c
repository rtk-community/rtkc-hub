/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Table des sortes d'alertes de l'IA interne (interne_regles.h). Ni base de données, ni horloge.
 */
#include <string.h>

#include "interne_regles.h"

#include "mh_common.h"

/* RX : la même ligne, avec des champs en plus. */
#define R(f, fam, l, c) \
	{.forme = f, .famille = MH_ITN_F_##fam, .lien = MH_ITN_L_##l, .classe = MH_ITN_C_##c}
#define RX(f, fam, l, c, ...) \
	{.forme = f, .famille = MH_ITN_F_##fam, .lien = MH_ITN_L_##l, .classe = MH_ITN_C_##c, __VA_ARGS__}
#define RESTE .vie = MH_ITN_V_RESTE
#define JOURNAL .vie = MH_ITN_V_JOURNAL

/* Même ordre que l'annexe du protocole. Une ligne plus précise que l'annexe (un seul conteneur, un seul
 * défaut commun) garde la famille de la ligne générale. */
static const mh_interne_regle REGLES[] = {
	RX("base:silent:*", MUETTE, SILENCE, ROVERS, .retard_s = 60),
	RX("regle:muette:*", MUETTE, SILENCE, ROVERS, .retard_s = 1800),
	RX("qc:unreachable:*", MUETTE, SILENCE, ROVERS, .retard_s = 60),
	RX("watch:silent:*", MUETTE, SILENCE, ROVERS, .retard_s = 600),
	RX("fleet:hub.silent", MUETTE, COMMUNE, ROVERS, .cible = MH_ITN_L_SILENCE, .suit_caster = true),
	RX("bases:silence", MUETTE, COMMUNE, ROVERS, .cible = MH_ITN_L_SILENCE, .suit_caster = true),
	R("caster:down", CASTER, CASTER, ROVERS),
	R("caster:fichier_refuse", CASTER, SEULE, RISQUE),
	R("caster:taille_fichiers", CASTER, SEULE, RISQUE),
	R("caster:lot_incomplet", CASTER, SEULE, RISQUE),
	R("qc:latency:*", FLUX, FLUX, DEGRADE),
	RX("watch:network:*", FLUX, FLUX, DEGRADE, .verdict = true),
	R("base:unstable:*", FLUX, FLUX, DEGRADE),
	R("fleet:flux.*", FLUX, COMMUNE, DEGRADE),
	RX("fleet:flux.latency", FLUX, COMMUNE, DEGRADE, .cible = MH_ITN_L_FLUX),
	R("qc:crc:*", MATERIEL, MATERIEL, DEGRADE),
	R("qc:score:*", MATERIEL, MATERIEL, DEGRADE),
	R("qc:duplicate:*", MATERIEL, DOUBLON, DEGRADE),
	RX("watch:equipment:*", MATERIEL, MATERIEL, DEGRADE, .verdict = true),
	R("osnma:*", MATERIEL, MATERIEL, DEGRADE),
	R("station:recording:*", MATERIEL, SEULE, RISQUE),
	R("receiver:update:*", MATERIEL, RECEPTEUR, ADMIN),
	R("receiver:update-stalled:*", MATERIEL, RECEPTEUR, ADMIN),
	R("decipede:pps:*", MATERIEL, MATERIEL, DEGRADE),
	R("fleet:materiel.*", MATERIEL, COMMUNE, DEGRADE),
	RX("fleet:materiel.equipment", MATERIEL, COMMUNE, DEGRADE, .cible = MH_ITN_L_MATERIEL),
	R("fleet:signal.*", MATERIEL, COMMUNE, DEGRADE),
	RX("fleet:signal.sats", MATERIEL, COMMUNE, DEGRADE, .cible = MH_ITN_L_MATERIEL),
	RX("watch:moved:*", POSITION, POSITION, DEGRADE, .verdict = true),
	R("watch:declared:*", POSITION, POSITION, DEGRADE),
	RX("watch:action:*", POSITION, POSITION, DEGRADE, RESTE, .perime = MH_ITN_P_RETABLIE),
	R("ppp:offset:*", POSITION, POSITION, DEGRADE),
	R("rtk:motion:*", POSITION, POSITION, DEGRADE),
	R("hybrid:inconsistent:*", POSITION, POSITION, DEGRADE),
	R("qc:position:*", POSITION, POSITION, DEGRADE),
	R("near:antennes", POSITION, ANTENNES, DEGRADE),
	RX("fleet:position", POSITION, COMMUNE, DEGRADE, .cible = MH_ITN_L_POSITION),
	RX("decipede:tilt:*", POSITION, POSITION, DEGRADE, RESTE, .perime = MH_ITN_P_POSITION),
	R("bench:spread:*", POSITION, SEULE, ADMIN),
	R("adoption:*", POSITION, POSITION, DEGRADE),
	RX("base:state:*", POSITION, JOURNAL, ADMIN, JOURNAL),
	RX("network:adopt:*", POSITION, JOURNAL, ADMIN, JOURNAL),
	RX("hub:qc_stalled", SERVEUR, SERVICE, RISQUE, .demarrage = true),
	RX("hub:transform_stalled", SERVEUR, SERVICE, RISQUE, .demarrage = true),
	R("hub:poller", SERVEUR, SEULE, RISQUE),
	R("hub:archives", SERVEUR, SEULE, RISQUE),
	R("host:agent", SERVEUR, SEULE, RISQUE),
	RX("host:disk", SERVEUR, SEULE, RISQUE, .jumelle = "host:storage:fill"),
	R("host:reserve:*", SERVEUR, SEULE, RISQUE),
	R("host:disk_missing:*", SERVEUR, SEULE, RISQUE),
	R("host:archive_days:*", SERVEUR, SEULE, RISQUE),
	R("host:mem", SERVEUR, SEULE, RISQUE),
	RX("host:temp", SERVEUR, SEULE, RISQUE, .jumelle = "host:throttled"),
	R("host:throttled", SERVEUR, SEULE, RISQUE),
	R("host:container:*", SERVEUR, SERVICE, RISQUE),
	RX("host:container:caster", SERVEUR, SERVICE, ROVERS, .jumelle = "caster:down"),
	RX("host:container:qc", SERVEUR, SERVICE, RISQUE, .jumelle = "hub:qc_stalled"),
	RX("host:container:transform", SERVEUR, SERVICE, RISQUE, .jumelle = "hub:transform_stalled"),
	RX("host:container:frontal", SERVEUR, SERVICE, RISQUE, .jumelle = "frontal:down"),
	R("host:storage:*", SERVEUR, SEULE, RISQUE),
	R("host:backup:offsite", SERVEUR, SEULE, RISQUE),
	R("frontal:down", SERVEUR, SERVICE, RISQUE),
	R("frontal:cert:*", SERVEUR, SEULE, RISQUE),
	R("dns-repartition:*", SERVEUR, DNS, RISQUE),
	R("ssr:source:*", CORRECTIONS, CORRECTIONS, DEGRADE),
	R("ssr:failover:*", CORRECTIONS, CORRECTIONS, DEGRADE),
	RX("ssr:publish", CORRECTIONS, CORRECTIONS, DEGRADE, .suit_caster = true),
	R("ssr:crs:*", CORRECTIONS, SEULE, DEGRADE),
	RX("ginan:silent", CORRECTIONS, CORRECTIONS, DEGRADE, .retard_s = 1800),
	RX("ppp:silent:*", CORRECTIONS, CORRECTIONS, DEGRADE, .retard_s = 1800),
	R("transform:*", CORRECTIONS, SEULE, DEGRADE),
	RX("service:probe:*", CORRECTIONS, SEULE, ROVERS, .suit_caster = true),
	RX("vbs:probe:silent:*", CORRECTIONS, SEULE, ROVERS, .suit_caster = true),
	R("pairing:*", DEMANDES, SEULE, ADMIN),
	RX("pairing-auto:*", DEMANDES, SEULE, ADMIN, .perime = MH_ITN_P_VALIDEE),
	RX("base:register:*", DEMANDES, SEULE, ADMIN, RESTE, .perime = MH_ITN_P_VALIDEE),
	R("survey-request:*", DEMANDES, SEULE, ADMIN),
	R("update-offer:*", DEMANDES, SEULE, ADMIN),
	R("agent:proposal:*", DEMANDES, SEULE, ADMIN),
	R("vpn:outside:*", DEMANDES, SEULE, ADMIN),
	R("privacy:rovers", DEMANDES, SEULE, ADMIN),
	RX("securite:connexion:ip:*", SECURITE, SECURITE, RISQUE, RESTE, .repete = true),
	RX("securite:connexion:compte:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:leurre:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:pare-feu:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:admin-nouvelle-adresse:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:admin:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:version-station:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:pair-wireguard:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:reinitialisation:*", SECURITE, SECURITE, RISQUE, RESTE),
	RX("securite:reinitialisation-locale:*", SECURITE, SECURITE, RISQUE, RESTE),
	R("securite:demarrage:courriel-*", SECURITE, SECURITE, RISQUE),
	RX("securite:demarrage:*", SECURITE, SECURITE, RISQUE, RESTE),
};
/* Sortes absentes de la table. Leur classe dépend du niveau (mh_interne_classe_de). */
static const mh_interne_regle INCONNUE = R("?", AUTRE, SEULE, DEGRADE);
static const mh_interne_regle SECURITE_INCONNUE = R("securite:?", SECURITE, SECURITE, RISQUE);

/* Longueur de la forme si elle décrit cette clé, 0 sinon. « x:* » demande au moins un octet après « x: ». */
static size_t accord(const char *forme, const char *cle)
{
	size_t n = strlen(forme);
	if (forme[n - 1] != '*')
		return strcmp(forme, cle) ? 0 : n;
	return !strncmp(forme, cle, n - 1) && cle[n - 1] ? n : 0;
}

const mh_interne_regle *mh_interne_regle_de(const char *cle)
{
	const mh_interne_regle *r = nullptr;
	size_t mieux = 0;
	for (size_t i = 0; i < sizeof REGLES / sizeof *REGLES; i++) {
		size_t n = accord(REGLES[i].forme, cle);
		if (n > mieux) {
			mieux = n;
			r = &REGLES[i];
		}
	}
	if (r)
		return r;
	return strncmp(cle, "securite:", 9) ? &INCONNUE : &SECURITE_INCONNUE;
}

bool mh_interne_regle_connue(const mh_interne_regle *r)
{
	return r != &INCONNUE && r != &SECURITE_INCONNUE;
}

const mh_interne_regle *mh_interne_regles(size_t *n)
{
	*n = sizeof REGLES / sizeof *REGLES;
	return REGLES;
}

mh_interne_niveau mh_interne_niveau_de(const char *niveau)
{
	if (!strcmp(niveau, "critical"))
		return MH_ITN_N_CRITICAL;
	return strcmp(niveau, "info") ? MH_ITN_N_WARNING : MH_ITN_N_INFO;
}

mh_interne_classe mh_interne_classe_de(const mh_interne_regle *r, mh_interne_niveau n)
{
	/* Une alerte que la table ne connaît pas : seul son niveau parle. */
	if (r == &INCONNUE)
		return n == MH_ITN_N_CRITICAL ? MH_ITN_C_RISQUE : n == MH_ITN_N_WARNING ? MH_ITN_C_DEGRADE : MH_ITN_C_ADMIN;
	/* La sonde d'un service : « critical » si elle ne reçoit rien, « warning » si elle reçoit mal. */
	if (!strcmp(r->forme, "service:probe:*") && n != MH_ITN_N_CRITICAL)
		return MH_ITN_C_DEGRADE;
	return r->classe;
}

const char *mh_interne_famille_str(mh_interne_famille f)
{
	static const char *const T[MH_ITN_FAMILLES] = {"muette",      "caster",	  "flux",     "materiel", "position",
						       "serveur", "corrections", "demandes", "securite", "autre"};
	return (unsigned)f < MH_ITN_FAMILLES ? T[f] : "?";
}

const char *mh_interne_classe_str(mh_interne_classe c)
{
	static const char *const T[MH_ITN_CLASSES] = {"rovers", "risque", "degrade", "admin"};
	return (unsigned)c < MH_ITN_CLASSES ? T[c] : "?";
}

const char *mh_interne_niveau_str(mh_interne_niveau n)
{
	static const char *const T[MH_ITN_NIVEAUX] = {"info", "warning", "critical"};
	return (unsigned)n < MH_ITN_NIVEAUX ? T[n] : "?";
}
